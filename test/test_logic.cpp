#include <cassert>
#include <cstdio>
#include "../lixil_shutter_bridge/auto_close.h"
#include "../lixil_shutter_bridge/commands.h"
#include "../lixil_shutter_bridge/position.h"
#include "../lixil_shutter_bridge/protocol.h"
using namespace lixil;
int main() {
  assert((makeFrame(KEY_PRESS, CODE_CLOSE, 7) == Frame{1, 4, 0, 7}));
  assert((makeFrame(KEY_RELEASE, CODE_STATUS, 9) == Frame{3, 0x0B, 0, 9}));
  assert(nextTag(99) == 0);
  uint8_t o[] = {0, 0, 0x10}, c[] = {0, 0, 0x18}, v[] = {0, 0, 0x0C}, l[6] = {0, 0, 8};
  assert(parseStatus(o, 3) == State::Open && parseStatus(c, 3) == State::Closed);
  assert(parseStatus(v, 3) == State::Vent && parseStatus(l, 6) == State::Unknown && parseStatus(o, 2) == State::Unknown);
  uint8_t p[] = {0xFF, 0xFF, 1, 0x80}, n[] = {0xFF, 0xFF, 1, 0}, x[] = {0x4C, 0, 1, 0x80};
  assert(isPairingMode(p, 4) && !isPairingMode(n, 4) && !isPairingMode(x, 4) && !isPairingMode(p, 3));

  AutoCloseConfig cfg{19 * 60, 60, true, 50, 600000, 15 * 60};
  { AutoClose a(cfg);  // 時刻: 失敗中は出続け、完了後は翌日まで出ない。窓を過ぎたら出ない
    assert(a.poll(1, 1139, 500, 0) == Trigger::None);
    assert(a.poll(1, 1140, 500, 0) == Trigger::Time && a.poll(1, 1199, 500, 0) == Trigger::Time);
    assert(a.poll(1, 1200, 500, 0) == Trigger::None);
    a.markDone(Trigger::Time, 1);
    assert(a.poll(1, 1141, 500, 0) == Trigger::None && a.poll(2, 1140, 500, 0) == Trigger::Time); }
  { AutoClose a(cfg);  // 暗さ: 継続時間・早い時刻・一瞬の明るさ・センサー異常・millis桁あふれ
    assert(a.poll(1, 899, 1, 0) == Trigger::None && a.poll(1, 900, 1, 700000) == Trigger::None);
    assert(a.poll(1, 905, 1, 1299999) == Trigger::None && a.poll(1, 910, 1, 1300000) == Trigger::Dark);
    a.markDone(Trigger::Dark, 1);
    assert(a.poll(1, 911, 1, 1400000) == Trigger::None && a.poll(1, 1140, 1, 1400000) == Trigger::Time);
    AutoClose b(cfg);
    b.poll(1, 900, 1, 0); b.poll(1, 901, 80, 300000);
    assert(b.poll(1, 910, 1, 600001) == Trigger::None);
    b.poll(1, 911, -1, 700000);
    assert(b.poll(1, 912, 1, 1300001) == Trigger::None);
    AutoClose d(cfg);
    d.poll(1, 900, 1, 0xFFFFFF00u);
    assert(d.poll(1, 910, 1, 600000u - 0x100u) == Trigger::Dark); }
  { AutoClose a(cfg);  // 時刻の変更: 過ぎた時刻なら翌日から、これからの時刻なら今日も働く。無効にもできる
    a.setCloseAt(1100, 1, 1110);
    assert(a.poll(1, 1110, 500, 0) == Trigger::None && a.poll(2, 1100, 500, 0) == Trigger::Time);
    a.markDone(Trigger::Time, 2);
    a.setCloseAt(1200, 2, 1110);
    assert(a.poll(2, 1199, 500, 0) == Trigger::None && a.poll(2, 1200, 500, 0) == Trigger::Time);
    a.markDone(Trigger::Time, 2);
    a.setCloseAt(1200, 2, 1201);
    assert(a.poll(2, 1202, 500, 0) == Trigger::None);
    a.setCloseAt(-1, 2, 1201);
    assert(a.poll(3, 1200, 500, 0) == Trigger::None);
    a.setCloseAt(1200, 3, 1210);  // 過ぎてからONにしても、その日は閉めない
    assert(a.poll(3, 1210, 500, 0) == Trigger::None && a.poll(4, 1200, 500, 0) == Trigger::Time); }
  { cfg.closeAtMin = -1; cfg.darkEnabled = false; AutoClose a(cfg);
    assert(a.poll(1, 1140, 0, 9999999) == Trigger::None); }
  {  // コマンド: 番号・all・省略・誤入力
    auto is = [](const char* l, int n, Command::Result r, Op op, int first, int last) {
      Command c = parseCommand(l, n);
      return c.result == r && (r != Command::Ok || (c.op == op && c.first == first && c.last == last));
    };
    assert(is("close 1", 2, Command::Ok, Op::Close, 0, 0) && is("open 2", 2, Command::Ok, Op::Open, 1, 1));
    assert(is("close all", 2, Command::Ok, Op::Close, 0, 1) && is("stop", 2, Command::Ok, Op::Stop, 0, 1));
    assert(is("stop 2", 2, Command::Ok, Op::Stop, 1, 1) && is("scan", 2, Command::Ok, Op::Scan, 0, 0));
    assert(is("close", 2, Command::NeedsTarget, Op::Close, 0, 0) && is("pair", 2, Command::NeedsTarget, Op::Pair, 0, 0));
    assert(is("pair all", 2, Command::BadTarget, Op::Pair, 0, 0) && is("close 3", 2, Command::BadTarget, Op::Close, 0, 0));
    assert(is("close 0", 2, Command::BadTarget, Op::Close, 0, 0) && is("close 12", 2, Command::BadTarget, Op::Close, 0, 0));
    assert(is("close 1 2", 2, Command::BadTarget, Op::Close, 0, 0) && is("help", 2, Command::Unknown, Op::Stop, 0, 0));
    assert(is("close", 1, Command::Ok, Op::Close, 0, 0) && is("pair", 1, Command::Ok, Op::Pair, 0, 0));
  }
  {  // 位置: 動作中は両端を報告しない・途中停止・反転・手動操作・millis桁あふれ
    Position a(10000);
    a.observe(State::Closed);
    assert(a.percent(0) == 100);
    a.start(true, 0xFFFFFFF0u);
    assert(a.motion() == Position::Opening && a.percent(0xFFFFFFF0u) == 98 && a.percent(5000 - 16) == 50);
    assert(a.percent(60000) == 1);
    a.observe(State::Closed);  // 動作中の応答は使わない
    assert(a.percent(5000 - 16) == 50);
    a.stop(5000 - 16);
    a.observe(State::Open);  // 途中で止まっていても「開」と応答する
    assert(a.motion() == Position::Idle && a.percent(99999) == 50);
    a.start(false, 100000);
    assert(a.percent(102000) == 70);
    a.start(true, 102000);  // 動作中に逆向きの指令
    assert(a.percent(104000) == 50);
    a.finish(State::Open, 120000);
    assert(a.percent(120000) == 0 && a.motion() == Position::Idle);
    a.observe(State::Vent);
    assert(a.percent(0) == 99);
    a.observe(State::Open);
    assert(a.percent(0) == 0);
    a.start(false, 0);
    a.finish(State::Unknown, 3000);  // 応答がなければ推定値のまま
    assert(a.percent(0) == 30);
  }
  puts("OK");
}
