// LIXIL電動シャッター(BLE) <-> Matter（Alexa・Google Home）ブリッジ
// シリアルモニタ(115200bps, 改行あり)で help と打つとコマンド一覧
#include <Arduino.h>
#include <NimBLEDevice.h>
#include <Preferences.h>
#include <WiFi.h>
#include <Wire.h>
#include <esp_heap_caps.h>
#include <nvs.h>
#include <time.h>

#include <atomic>
#include <map>
#include <vector>

#include "auto_close.h"
#include "commands.h"
#include "config.h"
#include "matter_link.h"
#include "position.h"
#include "protocol.h"
#include "touch_ui.h"

using lixil::State;

static_assert(SHUTTER_COUNT >= 1 && SHUTTER_COUNT <= 2, "SHUTTER_COUNTは1か2にする");
static const char* const ADDR_KEYS[] = {"addr", "addr2"};  // 1台目は1台版と同じキー（登録を引き継ぐため）
static const char* const TYPE_KEYS[] = {"type", "type2"};
static const char* const TIME_KEYS[] = {"timeDone", "timeDone2"};
static const char* const DARK_KEYS[] = {"darkDone", "darkDone2"};

struct Job {
  Op op;
  uint8_t index = 0;
  Trigger trigger = Trigger::None;
};
struct Result {
  enum Phase : uint8_t { Started, Done } phase;  // Started: 開閉の指令を送り、動き始めた
  Op op;
  uint8_t index;
  Trigger trigger;
  bool ok;
  bool sent;  // 開閉の指令を実際に送ったか
  State state;
};

// BLEタスクが使うシャッターごとの状態（atomicのもの以外は、他のタスクから触らない）
struct Shutter {
  uint8_t index = 0;
  NimBLEClient* client = nullptr;
  NimBLERemoteCharacteristic* writeChr = nullptr;
  std::atomic<bool> ready{false};
  uint8_t tag = 0;
  SemaphoreHandle_t statusArrived = nullptr;
  std::atomic<State> lastState{State::Unknown};
  std::atomic<bool> registered{false};
  // 開閉の指令を送り、動き終わるのを待っている間の情報
  bool moving = false;
  Job move{Op::Stop};
  uint32_t moveStart = 0;
  // 接続の維持
  uint32_t lastUse = 0;
  uint32_t nextRetry = 0;
  uint32_t backoff = 5000;
};

// メイン側が使うシャッターごとの状態
static const AutoCloseConfig AUTO_CLOSE_CONFIG{
    CLOSE_AT_ENABLED ? CLOSE_AT_HOUR * 60 + CLOSE_AT_MINUTE : -1,
    CATCH_UP_MIN,
    LIGHT_SENSOR_ENABLED,
    DARK_LUX,
    DARK_HOLD_MIN * 60000UL,
    DARK_FROM_HOUR * 60,
};
struct Control {
  AutoClose autoClose{AUTO_CLOSE_CONFIG};
  bool tried = false;
  uint32_t lastTry = 0;
  Position position{(TRAVEL_SEC > 5 ? TRAVEL_SEC - 5 : TRAVEL_SEC) * 1000UL};  // TRAVEL_SECは余裕の5秒を含む
  std::atomic<uint8_t> pending{0};  // 受け付けたが、まだ始まっていない開閉・停止の数
  bool failed = false;
  State seen = State::Unknown;  // positionに反映済みの状態
};

static QueueHandle_t jobs;     // loop -> BLEタスク
static QueueHandle_t results;  // BLEタスク -> loop
static Preferences prefs;
static Shutter shutters[SHUTTER_COUNT];
static Control controls[SHUTTER_COUNT];

// ============================ BLEタスク ============================
// NimBLEの呼び出しはブロックするため、専用タスクからだけ行う

static bool writeFrame(Shutter& s, const lixil::Frame& f) {
  return s.writeChr && s.writeChr->writeValue(f.data(), f.size(), s.writeChr->canWrite());
}

static bool jobWaiting() { return uxQueueMessagesWaiting(jobs) > 0; }

// 状態を問い合わせる。応答が来ること自体が「ペアリングが有効」の証拠になる
static State queryStatus(Shutter& s, bool interruptible) {
  xSemaphoreTake(s.statusArrived, 0);
  s.tag = lixil::nextTag(s.tag);
  if (!writeFrame(s, lixil::makeFrame(lixil::KEY_RELEASE, lixil::CODE_STATUS, s.tag))) return State::Unknown;
  for (uint32_t start = millis(); millis() - start < 3000;) {
    if (xSemaphoreTake(s.statusArrived, pdMS_TO_TICKS(50))) return s.lastState;
    if (interruptible && jobWaiting()) break;
  }
  return State::Unknown;
}

static bool pressKey(Shutter& s, uint8_t code) {
  s.tag = lixil::nextTag(s.tag);
  if (!writeFrame(s, lixil::makeFrame(lixil::KEY_PRESS, code, s.tag))) return false;
  delay(100);
  writeFrame(s, lixil::makeFrame(lixil::KEY_RELEASE, code, s.tag));
  return true;
}

static void dropLink(Shutter& s) {
  s.ready = false;
  s.writeChr = nullptr;
  if (s.client && s.client->isConnected()) {
    s.client->disconnect();
    for (int i = 0; i < 40 && s.client->isConnected(); i++) delay(50);
  }
}

static bool openLink(Shutter& s, const NimBLEAddress& addr, uint32_t timeoutMs) {
  dropLink(s);
  const int no = s.index + 1;
  if (!s.client) s.client = NimBLEDevice::createClient();
  if (!s.client) {
    Serial.printf("[BLE %d] 接続用のメモリを確保できません\n", no);
    return false;
  }
  s.client->setConnectTimeout(timeoutMs);
  s.client->setConnectRetries(5);  // 接続の確立に失敗(574)したときの再試行。初期値の2回では足りないことがある
  Serial.printf("[BLE %d] %s に接続中\n", no, addr.toString().c_str());
  if (!s.client->connect(addr)) {
    Serial.printf("[BLE %d] 接続失敗 (%d)。距離と、My Windowアプリが接続中でないかを確認\n", no,
                  s.client->getLastError());
    return false;
  }
  // 暗号化されていないリンクでは、書き込みが成功扱いでもシャッターは動かない
  if (!s.client->secureConnection()) {
    Serial.printf("[BLE %d] 暗号化に失敗。リモコンでペアリングモードにして pair をやり直してください\n", no);
    dropLink(s);
    return false;
  }
  NimBLERemoteService* svc = s.client->getService(lixil::SERVICE_UUID);
  NimBLERemoteCharacteristic* ntf = svc ? svc->getCharacteristic(lixil::NOTIFY_UUID) : nullptr;
  s.writeChr = svc ? svc->getCharacteristic(lixil::WRITE_UUID) : nullptr;
  if (!ntf || !s.writeChr) {
    Serial.printf("[BLE %d] 想定したサービスがありません。別方式の機種の可能性があります\n", no);
    dropLink(s);
    return false;
  }
  auto onNotify = [&s](NimBLERemoteCharacteristic*, uint8_t* data, size_t len, bool) {
    const State st = lixil::parseStatus(data, len);
    if (st == State::Unknown) return;
    if (st != s.lastState) Serial.printf("[BLE %d] 状態: %s\n", s.index + 1, lixil::name(st));
    s.lastState = st;
    xSemaphoreGive(s.statusArrived);
  };
  if (!ntf->subscribe(true, onNotify) || queryStatus(s, false) == State::Unknown) {
    Serial.printf("[BLE %d] 状態の応答がありません。ペアリングが無効になっている可能性があります\n", no);
    dropLink(s);
    return false;
  }
  s.ready = true;
  Serial.printf("[BLE %d] 準備完了。現在の状態: %s / 電波 %d dBm\n", no, lixil::name(s.lastState), s.client->getRssi());
  return true;
}

static NimBLEAddress savedAddress(const Shutter& s) {
  String addr = prefs.getString(ADDR_KEYS[s.index], "");
  return NimBLEAddress(std::string(addr.c_str()), prefs.getUChar(TYPE_KEYS[s.index], 0));
}

static bool ensureReady(Shutter& s, uint32_t timeoutMs) {
  if (s.ready && s.client->isConnected()) return true;
  s.ready = false;
  if (!s.registered) {
    Serial.printf("[BLE %d] 未登録です。先に pair %d を実行してください\n", s.index + 1, s.index + 1);
    return false;
  }
  return openLink(s, savedAddress(s), timeoutMs);
}

static void doScan() {
  Serial.println("[BLE] 5秒間スキャンします");
  NimBLEScanResults found = NimBLEDevice::getScan()->getResults(5000, false);
  int hits = 0;
  for (int i = 0; i < found.getCount(); i++) {
    const NimBLEAdvertisedDevice* d = found.getDevice(i);
    if (!d->isAdvertisingService(NimBLEUUID(lixil::SERVICE_UUID))) continue;
    std::string m = d->getManufacturerData();
    Serial.printf("  %s  RSSI %d  名前 '%s'  %s\n", d->getAddress().toString().c_str(), d->getRSSI(),
                  d->getName().c_str(),
                  lixil::isPairingMode((const uint8_t*)m.data(), m.size()) ? "★ペアリングモード" : "");
    hits++;
  }
  Serial.printf("[BLE] 全%d台中、対応シャッターは%d台\n", found.getCount(), hits);
  NimBLEDevice::getScan()->clearResults();
}

// 受信だけを60秒間行い、シャッターらしい機器の広告データを、内容が変わるたびに表示する（接続はしない）
static void doDiag() {
  Serial.println("[診断] 60秒間受信します。10秒たったら、リモコンのペアリングボタンを押し続け、1回目に小さく動いたら(約5秒)すぐ離してください");
  std::map<std::string, std::vector<uint8_t>> seen;
  const uint32_t start = millis();
  while (millis() - start < 60000) {
    const bool baseline = millis() - start < 9000;  // 最初の数回は、元から周囲にある機器を覚えるだけ
    NimBLEScanResults found = NimBLEDevice::getScan()->getResults(3000, false);
    for (int i = 0; i < found.getCount(); i++) {
      const NimBLEAdvertisedDevice* d = found.getDevice(i);
      std::string m = d->getManufacturerData();
      const bool service = d->isAdvertisingService(NimBLEUUID(lixil::SERVICE_UUID));
      const bool company = m.size() >= 2 && (uint8_t)m[0] == 0xFF && (uint8_t)m[1] == 0xFF;
      const std::string addr = d->getAddress().toString();
      auto it = seen.find(addr);
      const bool isNew = it == seen.end();
      if (!isNew && it->second == d->getPayload()) continue;
      seen[addr] = d->getPayload();
      const bool appeared = isNew && !baseline && d->isConnectable() && d->getRSSI() >= -75;
      if (!service && !company && !appeared) continue;
      Serial.printf("  %2u秒 %s RSSI %d %s%s データ", (unsigned)((millis() - start) / 1000), addr.c_str(), d->getRSSI(),
                    service ? "[シャッター]" : company ? "[会社IDのみ一致]" : "[新しく出現]",
                    lixil::isPairingMode((const uint8_t*)m.data(), m.size()) ? "★ペアリングモード" : "");
      for (uint8_t b : d->getPayload()) Serial.printf(" %02X", b);
      Serial.println();
    }
    NimBLEDevice::getScan()->clearResults();
  }
  Serial.println("[診断] 終了");
}

static bool doPair(Shutter& s) {
  dropLink(s);
  const int no = s.index + 1;
  Serial.printf("[BLE %d] 60秒以内に、%d台目のリモコンのペアリングボタンを押し続け、"
                "1回目に小さく動いたら(約5秒)すぐ離してください\n", no, no);
  NimBLEAddress target{};  // {} がないと未初期化の値が入る
  bool haveTarget = false, warned = false;
  for (uint32_t start = millis(); !haveTarget && millis() - start < 60000;) {
    NimBLEScanResults found = NimBLEDevice::getScan()->getResults(3000, false);
    int best = -999;
    for (int i = 0; i < found.getCount(); i++) {
      const NimBLEAdvertisedDevice* d = found.getDevice(i);
      std::string m = d->getManufacturerData();
      if (!d->isAdvertisingService(NimBLEUUID(lixil::SERVICE_UUID)) ||
          !lixil::isPairingMode((const uint8_t*)m.data(), m.size()))
        continue;
      bool taken = false;  // 同じシャッターを2つの番号に登録しない
      for (const Shutter& o : shutters) {
        if (&o == &s || !o.registered || !(savedAddress(o) == d->getAddress())) continue;
        taken = true;
        if (!warned) Serial.printf("[BLE %d] これは%d台目として登録済みのシャッターです。もう一方のリモコンを使ってください\n", no, o.index + 1);
        warned = true;
      }
      if (taken || d->getRSSI() <= best) continue;
      best = d->getRSSI();
      target = d->getAddress();
      haveTarget = true;
    }
    NimBLEDevice::getScan()->clearResults();
  }
  if (!haveTarget) {
    Serial.printf("[BLE %d] ペアリングモードのシャッターが見つかりません。2分待ってからやり直してください\n", no);
    return false;
  }
  NimBLEDevice::deleteBond(target);
  if (!openLink(s, target, 10000)) return false;
  NimBLEAddress id = s.client->getConnInfo().getIdAddress();
  if (s.registered && !(savedAddress(s) == id)) NimBLEDevice::deleteBond(savedAddress(s));
  prefs.putString(ADDR_KEYS[s.index], id.toString().c_str());
  prefs.putUChar(TYPE_KEYS[s.index], id.getType());
  s.registered = true;
  Serial.printf("[BLE %d] %s を登録しました\n", no, id.toString().c_str());
  return true;
}

static void sendResult(const Shutter& s, const Job& job, bool ok, bool sent) {
  Result r{Result::Done, job.op, s.index, job.trigger, ok, sent, s.ready ? s.lastState.load() : State::Unknown};
  xQueueSend(results, &r, pdMS_TO_TICKS(100));
}

// 動作の確認待ちをやめる。自動閉鎖だった場合は「実行済み」だけ記録させる
static void cancelMove(Shutter& s) {
  if (!s.moving) return;
  s.moving = false;
  if (s.move.trigger != Trigger::None) sendResult(s, Job{Op::Stop, s.index, s.move.trigger}, false, true);
}

// 指令を送るところまで行う。結果は動き終わる頃に finishMove で確認するので、その間も他のシャッターを操作できる
static void startMove(Shutter& s, const Job& job) {
  if (!ensureReady(s, 10000) && (!s.registered || !ensureReady(s, 10000))) return sendResult(s, job, false, false);

  if (job.trigger != Trigger::None) {  // 自動閉鎖: すでに閉（または採風）なら何もしない
    State st = queryStatus(s, false);
    if (st == State::Closed || st == State::Vent) return sendResult(s, job, true, false);
  }
  if (!pressKey(s, job.op == Op::Open ? lixil::CODE_OPEN : lixil::CODE_CLOSE)) {
    dropLink(s);
    return sendResult(s, job, false, false);
  }
  s.moving = true;
  s.move = job;
  s.moveStart = millis();
  Result r{Result::Started, job.op, s.index, job.trigger, true, true, State::Unknown};
  xQueueSend(results, &r, pdMS_TO_TICKS(100));
}

// 動作中でも「閉」と応答する個体の報告があるため、動作時間が過ぎてから判定する
static void finishMove(Shutter& s) {
  if (!s.moving || millis() - s.moveStart < TRAVEL_SEC * 1000UL) return;
  State st = ensureReady(s, 5000) ? queryStatus(s, true) : State::Unknown;
  if (st == State::Unknown && jobWaiting()) return;  // 先に次の指令を処理し、あとで確認し直す
  s.moving = false;
  s.lastUse = millis();
  sendResult(s, s.move, st == (s.move.op == Op::Open ? State::Open : State::Closed), true);
}

// 接続を保ち、リモコン操作による状態の変化を拾う
static void maintain(Shutter& s) {
  if (s.moving) return;
  if (!HOLD_CONNECTION) {
    if (s.ready && millis() - s.lastUse > 30000) dropLink(s);
    return;
  }
  if (s.ready && s.client->isConnected()) {
    s.backoff = 5000;
    if (millis() - s.lastUse <= 60000) return;
    s.lastUse = millis();
    if (queryStatus(s, true) != State::Unknown) sendResult(s, Job{Op::Status, s.index}, true, false);
    else if (!jobWaiting()) dropLink(s);
  } else if (s.registered && (int32_t)(millis() - s.nextRetry) >= 0) {
    // 再接続中は指令を処理できないので、どれかが動いている間は始めない（stopを遅らせないため）
    for (const Shutter& o : shutters)
      if (o.moving) return;
    if (ensureReady(s, 5000)) {
      s.lastUse = millis();
      sendResult(s, Job{Op::Status, s.index}, true, false);
    } else {
      s.nextRetry = millis() + s.backoff;
      s.backoff = min<uint32_t>(s.backoff * 2, 300000);
    }
  }
}

static void runJob(const Job& job) {
  Shutter& s = shutters[job.index];
  if (job.op != Op::Scan && job.op != Op::Diag && job.op != Op::Status) cancelMove(s);
  bool ok = false;
  switch (job.op) {
    case Op::Open:
    case Op::Close:
      startMove(s, job);
      s.lastUse = millis();
      return;  // 結果は finishMove で送る
    case Op::Stop: ok = ensureReady(s, 10000) && pressKey(s, lixil::CODE_STOP); break;
    case Op::Status:
      ok = ensureReady(s, 10000) && queryStatus(s, false) != State::Unknown;
      if (ok) Serial.printf("[BLE %d] 状態: %s / 電波 %d dBm\n", s.index + 1, lixil::name(s.lastState), s.client->getRssi());
      break;
    case Op::Scan: doScan(); return;
    case Op::Diag: doDiag(); return;
    case Op::Pair: ok = doPair(s); break;
    case Op::Drop:  // 切断後もペアリングが残る機種かどうかの確認用
      dropLink(s);
      delay(3000);
      ok = ensureReady(s, 10000);
      Serial.printf("[BLE %d] %s\n", s.index + 1,
                    ok ? "再接続に成功。ペアリングは保持されています"
                       : "再接続に失敗。HOLD_CONNECTIONは1のままにしてください");
      break;
    case Op::Forget:
      dropLink(s);
      if (s.registered) NimBLEDevice::deleteBond(savedAddress(s));
      prefs.remove(ADDR_KEYS[s.index]);
      prefs.remove(TYPE_KEYS[s.index]);
      s.registered = false;
      s.lastState = State::Unknown;
      ok = true;
      break;
  }
  s.lastUse = millis();
  sendResult(s, job, ok, false);
}

static void bleTask(void*) {
  NimBLEDevice::init("shutter-bridge");
  NimBLEDevice::setSecurityAuth(true, false, true);  // ボンディングあり・Just Works
  NimBLEDevice::setSecurityIOCap(BLE_HS_IO_NO_INPUT_OUTPUT);
  NimBLEDevice::getScan()->setActiveScan(true);

  for (;;) {
    Job job;
    if (xQueueReceive(jobs, &job, pdMS_TO_TICKS(200))) {
      runJob(job);
      continue;
    }
    for (Shutter& s : shutters) {
      if (jobWaiting()) break;
      finishMove(s);
      maintain(s);
    }
  }
}

// ============================ メイン側 ============================

static bool isMotionOp(Op op) { return op == Op::Open || op == Op::Close || op == Op::Stop; }

// どのタスクから呼んでもよい
static bool submit(Op op, uint8_t index, Trigger t) {
  Job j{op, index, t};
  if (isMotionOp(op)) controls[index].pending++;
  if (xQueueSend(jobs, &j, 0) == pdTRUE) return true;
  if (isMotionOp(op)) controls[index].pending--;
  Serial.println("[指令] 処理が混み合っているため受け付けられません");
  return false;
}

// ---- Matter（Matterのタスクから呼ばれる）----
static bool remoteMove(uint8_t index, bool open) {
  if (open && !ALLOW_REMOTE_OPEN) {
    Serial.println("[Matter] 「開ける」は設定で禁止されています");
    return false;
  }
  if (!shutters[index].registered) {
    Serial.printf("[Matter] シャッター%dは未登録です\n", index + 1);
    return false;
  }
  Serial.printf("[Matter] シャッター%d: %s\n", index + 1, open ? "開ける" : "閉める");
  return submit(open ? Op::Open : Op::Close, index, Trigger::None);
}

static bool remoteStop(uint8_t index) {
  if (!shutters[index].registered) return false;
  Serial.printf("[Matter] シャッター%d: 停止\n", index + 1);
  return submit(Op::Stop, index, Trigger::None);
}

// リモコンでの操作など、こちらの指令によらない変化を反映する
static void observeShutters() {
  for (uint8_t i = 0; i < SHUTTER_COUNT; i++) {
    Control& c = controls[i];
    const State st = shutters[i].lastState;
    if (st == c.seen || c.pending || c.position.motion() != Position::Idle) continue;
    c.seen = st;
    c.position.observe(st);
  }
}

static void updateMatter() {
  if (!matterlink::started()) {
    if (!WiFi.isConnected()) return;
    Serial.println("[Matter] 開始します");
    matterlink::begin(SHUTTER_COUNT, {remoteMove, remoteStop});
    Serial.printf("[Matter] 登録済みのホーム: %u\n", matterlink::homes());
  }
  static uint32_t last = 0;
  if (millis() - last < 1000) return;
  last = millis();
  for (uint8_t i = 0; i < SHUTTER_COUNT; i++) {
    Control& c = controls[i];
    matterlink::update(i, c.position.percent(millis()), c.position.motion(), c.pending > 0);
  }
}

static float readLux() {
  if (!LIGHT_SENSOR_ENABLED) return -1;
  if (Wire.requestFrom(BH1750_ADDR, 2) != 2) {  // 抜けていたら初期化し直す
    Wire.beginTransmission(BH1750_ADDR);
    Wire.write(0x10);  // 連続・高分解能モード
    Wire.endTransmission();
    return -1;
  }
  uint16_t raw = Wire.read() << 8;
  raw |= Wire.read();
  return raw / 1.2f;
}

static bool localNow(struct tm& t, int32_t& day) {
  if (!getLocalTime(&t, 0)) return false;
  day = t.tm_year * 366 + t.tm_yday;
  return true;
}

static void checkAutoClose() {
  static uint32_t lastPoll = 0;
  if (millis() - lastPoll < 1000) return;
  lastPoll = millis();
  struct tm t;
  int32_t day;
  if (!localNow(t, day)) return;  // 時刻が合うまでは自動で動かさない
  const float lux = readLux();
  for (uint8_t i = 0; i < SHUTTER_COUNT; i++) {
    if (!shutters[i].registered) continue;
    Control& c = controls[i];
    Trigger trig = c.autoClose.poll(day, t.tm_hour * 60 + t.tm_min, lux, millis());
    if (trig == Trigger::None) continue;
    if (c.tried && millis() - c.lastTry < 120000) continue;  // 接続できないときだけ2分ごとに再試行
    c.tried = true;
    c.lastTry = millis();
    Serial.printf("[自動] %sなったので、シャッター%dを閉めます\n", trig == Trigger::Time ? "設定時刻に" : "暗く", i + 1);
    submit(Op::Close, i, trig);
  }
}

static void handleResult(const Result& r) {
  Control& c = controls[r.index];
  const uint32_t now = millis();
  if (r.phase == Result::Started) {
    if (c.pending) c.pending--;
    c.failed = false;
    c.position.start(r.op == Op::Open, now);
    return;
  }
  const bool move = r.op == Op::Open || r.op == Op::Close;
  // 自動閉鎖を中断した知らせ(sent)は、submitした指令の結果ではないので数えない
  if ((move && !r.sent) || (r.op == Op::Stop && !r.sent)) {
    if (c.pending) c.pending--;
  }
  if (move && r.sent) {
    c.position.finish(r.state, now);
  } else {
    if (r.op != Op::Status) c.position.stop(now);  // 失敗も含め、BLE側はもう動作を追っていない
    if (r.op != Op::Stop) c.position.observe(r.state);
  }
  c.seen = shutters[r.index].lastState;
  if (move || r.op == Op::Stop) c.failed = !r.ok && !(r.op == Op::Stop && r.sent);

  if (r.op != Op::Status || !r.ok)
    Serial.printf("[結果] シャッター%d: %s / 状態: %s\n", r.index + 1, r.ok ? "成功" : "失敗", lixil::name(r.state));

  struct tm t;
  int32_t day = -1;
  bool haveTime = localNow(t, day);
  // 指令を送った後は、障害物で反転しても再試行しない。挟み込み検知を繰り返させないため
  if ((r.ok || r.sent) && r.trigger != Trigger::None && haveTime) {
    c.autoClose.markDone(r.trigger, day);
    prefs.putInt(TIME_KEYS[r.index], c.autoClose.timeDoneDay);
    prefs.putInt(DARK_KEYS[r.index], c.autoClose.darkDoneDay);
  }
}

static void printInfo() {
  struct tm t;
  int32_t day;
  if (localNow(t, day)) Serial.printf("時刻 %02d:%02d\n", t.tm_hour, t.tm_min);
  else Serial.println("時刻 未同期");
  nvs_stats_t nvs{};
  nvs_get_stats(nullptr, &nvs);
  Serial.printf("照度 %.0f lx (負数は無効/読み取り失敗)\nWi-Fi %s / Matter %s（登録済みのホーム %u）\n", readLux(),
                WiFi.isConnected() ? "接続" : "未接続", matterlink::started() ? "動作中" : "停止中", matterlink::homes());
  Serial.printf("空きメモリ %u（最小 %u） / 保存領域の空き %u/%u\n", (unsigned)ESP.getFreeHeap(),
                (unsigned)ESP.getMinFreeHeap(), (unsigned)nvs.free_entries, (unsigned)nvs.total_entries);
  Serial.printf("内蔵の連続した空き %u / 外付けの空き %u\n",
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT), (unsigned)ESP.getFreePsram());
  const int at = controls[0].autoClose.cfg.closeAtMin;
  if (at < 0) Serial.println("時刻で閉める OFF");
  else Serial.printf("時刻で閉める ON %02d:%02d\n", at / 60, at % 60);
  for (const Shutter& s : shutters)
    Serial.printf("シャッター%d: %s / 最後の状態: %s\n", s.index + 1, s.registered ? "登録済み" : "未登録",
                  lixil::name(s.lastState));
}

static void startPairing() {
  if (!matterlink::started()) {
    Serial.println("[Matter] まだ動いていません。secrets.h のWi-Fi設定を確認してください");
    return;
  }
  matterlink::openPairing();
  Serial.printf("[Matter] 5分間ペアリングを受け付けます。設定コード: %s\n", matterlink::manualCode().c_str());
}

#if IS_CORE2
static bool autoCloseOn = CLOSE_AT_ENABLED;
static int closeAtMin = CLOSE_AT_HOUR * 60 + CLOSE_AT_MINUTE;
static void uiSubmit(Op op, int first, int last) {
  for (int i = first; i <= last; i++)
    if (shutters[i].registered) submit(op, i, Trigger::None);
}

static void setAutoClose(bool on, int minute) {
  autoCloseOn = on;
  closeAtMin = minute;
  prefs.putBool("autoOn", on);
  prefs.putInt("autoAt", minute);
  struct tm t;
  int32_t day = -1;
  const int now = localNow(t, day) ? t.tm_hour * 60 + t.tm_min : -1;  // 時計が合っていなければ、過ぎたかどうかは判定しない
  for (uint8_t i = 0; i < SHUTTER_COUNT; i++) {
    AutoClose& a = controls[i].autoClose;
    a.setCloseAt(on ? minute : -1, day, now);
    prefs.putInt(TIME_KEYS[i], a.timeDoneDay);
  }
  Serial.printf("[自動] 時刻で閉める: %s %02d:%02d\n", on ? "ON" : "OFF", minute / 60, minute % 60);
}

static void updateScreen() {
  ui::ShutterView v[SHUTTER_COUNT];
  for (uint8_t i = 0; i < SHUTTER_COUNT; i++) {
    Control& c = controls[i];
    v[i] = {shutters[i].registered,           shutters[i].ready, c.pending > 0, c.failed,
            c.position.percent(millis()), c.position.motion()};
  }
  static ui::SystemView sys{};
  static uint32_t last = 0;
  if (!last || millis() - last > 500) {
    last = millis();
    struct tm t;
    int32_t day;
    if (localNow(t, day)) snprintf(sys.time, sizeof(sys.time), "%02d:%02d", t.tm_hour, t.tm_min);
    else strcpy(sys.time, "--:--");
    sys.wifiConfigured = strlen(WIFI_SSID) > 0;
    sys.wifi = WiFi.isConnected();
    sys.matter = matterlink::started();
    sys.homes = matterlink::homes();
    sys.pairing = matterlink::pairingOpen();
  }
  sys.autoClose = autoCloseOn;
  sys.closeAtMin = closeAtMin;
  ui::tick(v, sys);
}
#endif

static void handleSerial() {
  static String line;
  while (Serial.available()) {
    char ch = Serial.read();
    if (ch != '\n' && ch != '\r') {
      line += ch;
      continue;
    }
    line.trim();
    if (line == "info") {
      printInfo();
    } else if (line == "matter pair") {
      startPairing();
    } else if (line == "matter reset") {
      matterlink::removeAll();
      Serial.println("[Matter] ホームの登録をすべて消しました（シャッターの登録はそのまま）");
    } else if (line.length()) {
      const Command c = parseCommand(line.c_str(), SHUTTER_COUNT);
      if (c.result == Command::Ok) {
        for (int i = c.first; i <= c.last; i++) submit(c.op, i, Trigger::None);
      } else if (c.result == Command::NeedsTarget) {
        Serial.printf("どのシャッターかを番号で指定してください。例: %s 1\n", line.c_str());
      } else {
        Serial.println("使えるコマンド:\n"
                       "  open / close + 番号か all    例: close 1、close all\n"
                       "  stop / status                番号を省略すると全台\n"
                       "  pair / drop / forget + 番号  例: pair 2\n"
                       "  scan  diag  info\n"
                       "  matter pair                  Alexa・Googleへの追加を5分間受け付ける\n"
                       "  matter reset                 Alexa・Googleの登録をすべて消す");
      }
    }
    line = "";
  }
}

void setup() {
  Serial.begin(115200);
#ifdef BOARD_HAS_PSRAM
  heap_caps_malloc_extmem_enable(512);  // 512バイトを超える確保は外付けメモリから。内蔵メモリをWi-FiとBluetoothに残す
#endif
  prefs.begin("shutter");
#if IS_CORE2  // 画面で変えた設定があれば、config.h の初期値より優先する
  autoCloseOn = prefs.getBool("autoOn", autoCloseOn);
  closeAtMin = prefs.getInt("autoAt", closeAtMin);
  for (Control& c : controls) c.autoClose.cfg.closeAtMin = autoCloseOn ? closeAtMin : -1;
#endif
  for (uint8_t i = 0; i < SHUTTER_COUNT; i++) {
    shutters[i].index = i;
    shutters[i].tag = esp_random() % 100;
    shutters[i].statusArrived = xSemaphoreCreateBinary();
    shutters[i].registered = prefs.isKey(ADDR_KEYS[i]);
    controls[i].autoClose.timeDoneDay = prefs.getInt(TIME_KEYS[i], -1);
    controls[i].autoClose.darkDoneDay = prefs.getInt(DARK_KEYS[i], -1);
  }

  jobs = xQueueCreate(8, sizeof(Job));
  results = xQueueCreate(16, sizeof(Result));
#if IS_CORE2
  ui::begin({uiSubmit, startPairing, setAutoClose});
  ui::enablePortA();
#endif
  if (LIGHT_SENSOR_ENABLED) Wire.begin(I2C_SDA, I2C_SCL);

  if (strlen(WIFI_SSID)) {
    // 注意: BLEと併用するときに WiFi.setSleep(false) を呼ぶと異常終了する
    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(true);
    WiFi.enableIPv6(true);  // MatterはIPv6で通信する
    WiFi.begin(WIFI_SSID, WIFI_PASS);
    configTzTime("JST-9", "ntp.nict.jp", "time.google.com");
  }
  xTaskCreate(bleTask, "ble", 8192, nullptr, 1, nullptr);
  Serial.println("\n起動しました。help でコマンド一覧");
}

void loop() {
  handleSerial();
  checkAutoClose();
  Result r;
  while (xQueueReceive(results, &r, 0)) handleResult(r);
  observeShutters();
  if (strlen(WIFI_SSID)) updateMatter();
#if IS_CORE2
  updateScreen();
#endif
  delay(5);
}
