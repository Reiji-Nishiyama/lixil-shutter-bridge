#include "touch_ui.h"

#include "config.h"

#if IS_CORE2
#include <M5GFX.h>

#include "matter_link.h"

namespace {

M5GFX lcd;
ui::Actions actions;
const char* const NAMES[] = {SHUTTER_NAME_1, SHUTTER_NAME_2};

constexpr int W = 320, HEADER_H = 28, FOOTER_Y = 210;
constexpr uint32_t BG = 0x101418u, TEXT = 0xFFFFFFu, DIM = 0x9AA4AEu, WARN = 0xFFB347u;
constexpr uint32_t C_OPEN = 0x1F6FB5u, C_STOP = 0xB3392Fu, C_CLOSE = 0x3D4C5Cu, C_OFF = 0x22282Eu, C_PRESSED = 0xE0E6ECu;

struct Button {
  int x, y, w, h;
  const char* label;
  uint32_t color;
  Op op;
  int first, last;
  enum Kind : uint8_t { Shutter, Settings, Back, Pair, AutoToggle, AutoTime } kind;
  bool enabled;
  int delta = 0;  // AutoTime: 増減する分数
};
constexpr int MAX_BUTTONS = 3 * SHUTTER_COUNT + 6;
Button buttons[MAX_BUTTONS];
int buttonCount = 0;

enum class Page : uint8_t { Main, Settings, Pairing } page = Page::Main;
ui::SystemView sys{};
bool redrawAll = true;
bool awake = true;
uint32_t lastTouch = 0;
int pressed = -1;
bool ignoreUntilRelease = false;
String drawnHeader, drawnSettings, drawnAuto, drawnState[SHUTTER_COUNT];
bool drawnEnabled[SHUTTER_COUNT];

void text(const char* s, int x, int y, uint32_t color, const lgfx::IFont* font, lgfx::textdatum_t datum, uint32_t bg = BG) {
  lcd.setFont(font);
  lcd.setTextDatum(datum);
  lcd.setTextColor(color, bg);
  lcd.drawString(s, x, y);
}

void drawButton(const Button& b, bool down) {
  const uint32_t bg = !b.enabled ? C_OFF : down ? C_PRESSED : b.color;
  lcd.fillRoundRect(b.x, b.y, b.w, b.h, 6, bg);
  text(b.label, b.x + b.w / 2, b.y + b.h / 2, !b.enabled ? DIM : down ? BG : TEXT,
       b.h >= 34 ? &fonts::lgfxJapanGothicP_24 : &fonts::lgfxJapanGothicP_16, lgfx::middle_center, bg);
}

void add(const Button& b) {
  if (buttonCount < MAX_BUTTONS) buttons[buttonCount++] = b;
}

void layout() {
  buttonCount = 0;
  if (page != Page::Main) {
    add({4, FOOTER_Y - 6, 150, 34, "戻る", C_CLOSE, Op::Status, 0, 0, Button::Back, true});
    add({166, FOOTER_Y - 6, 150, 34, "ペアリング", C_OPEN, Op::Status, 0, 0, Button::Pair, true});
    if (page == Page::Pairing) return;
    add({4, 112, 44, 40, "－", C_CLOSE, Op::Status, 0, 0, Button::AutoTime, true, -60});
    add({112, 112, 44, 40, "＋", C_CLOSE, Op::Status, 0, 0, Button::AutoTime, true, 60});
    add({164, 112, 44, 40, "－", C_CLOSE, Op::Status, 0, 0, Button::AutoTime, true, -5});
    add({272, 112, 44, 40, "＋", C_CLOSE, Op::Status, 0, 0, Button::AutoTime, true, 5});
    add({196, 64, 120, 40, sys.autoClose ? "ON" : "OFF", sys.autoClose ? C_OPEN : C_CLOSE, Op::Status, 0, 0,
         Button::AutoToggle, true});
    return;
  }
  const int colW = W / SHUTTER_COUNT;
  for (int i = 0; i < SHUTTER_COUNT; i++) {
    const int x = i * colW + 4, w = colW - 8;
    add({x, 80, w, 40, "開ける", C_OPEN, Op::Open, i, i, Button::Shutter, true});
    add({x, 123, w, 40, "停止", C_STOP, Op::Stop, i, i, Button::Shutter, true});
    add({x, 166, w, 40, "閉める", C_CLOSE, Op::Close, i, i, Button::Shutter, true});
  }
  add({4, FOOTER_Y, 101, 28, "全部開ける", C_OPEN, Op::Open, 0, SHUTTER_COUNT - 1, Button::Shutter, true});
  add({109, FOOTER_Y, 102, 28, "全部停止", C_STOP, Op::Stop, 0, SHUTTER_COUNT - 1, Button::Shutter, true});
  add({215, FOOTER_Y, 101, 28, "全部閉める", C_CLOSE, Op::Close, 0, SHUTTER_COUNT - 1, Button::Shutter, true});
  add({240, 0, 80, HEADER_H, "設定", BG, Op::Status, 0, 0, Button::Settings, true});
}

// 画面の下の丸印（y=240以上）は、すぐ上のボタンとして扱う
int hit(int x, int y) {
  if (y >= 240) y = FOOTER_Y + 10;
  for (int i = 0; i < buttonCount; i++) {
    const Button& b = buttons[i];
    if (x >= b.x - 2 && x < b.x + b.w + 2 && y >= b.y - 1 && y < b.y + b.h + 2) return b.enabled ? i : -1;
  }
  return -1;
}

void run(const Button& b) {
  switch (b.kind) {
    case Button::Shutter: actions.shutter(b.op, b.first, b.last); break;
    case Button::Pair:
      actions.startPairing();
      page = Page::Pairing;
      redrawAll = true;
      break;
    case Button::Settings: page = Page::Settings; redrawAll = true; break;
    case Button::Back:
      page = page == Page::Pairing ? Page::Settings : Page::Main;
      redrawAll = true;
      break;
    case Button::AutoToggle: actions.setAutoClose(!sys.autoClose, sys.closeAtMin); break;
    case Button::AutoTime: {  // 時と分は別々に回す（59分の次は同じ時の0分）
      int h = sys.closeAtMin / 60, m = sys.closeAtMin % 60;
      if (b.delta % 60 == 0) h = (h + b.delta / 60 + 24) % 24;
      else m = (m + b.delta + 60) % 60;
      actions.setAutoClose(sys.autoClose, h * 60 + m);
      break;
    }
  }
}

// 画面と同じ電源IC(AXP192)をI2Cで操作する。レジスタはM5Stack公式ライブラリ(M5Core2)と同じ
constexpr int AXP_BUS = 1, AXP_ADDR = 0x34, AXP_FREQ = 400000;
bool hasAxp = false;
bool vibrating = false;
uint32_t vibrateStart = 0;

void axpWrite(uint8_t reg, uint8_t bits, uint8_t keepMask) {  // keepMaskのビットは元の値を残す
  lgfx::i2c::writeRegister8(AXP_BUS, AXP_ADDR, reg, bits, keepMask, AXP_FREQ);
}

// 振動モーターはLDO3につながっている
void motor(bool on) {
  if (!hasAxp) return;
  axpWrite(0x12, on ? 0x08 : 0x00, 0xF7);
  vibrating = on;
}

void vibrate() {
  if (VIBRATE_MS <= 0) return;
  vibrateStart = millis();
  motor(true);
}

void wake(bool on) {
  awake = on;
  lcd.setBrightness(on ? SCREEN_BRIGHTNESS : 0);
}

void handleTouch() {
  lgfx::touch_point_t p;
  const bool touching = lcd.getTouch(&p, 1) > 0;
  if (touching) lastTouch = millis();
  if (ignoreUntilRelease) {
    if (!touching) ignoreUntilRelease = false;
    return;
  }
  if (touching && !awake) {  // 消灯中の最初のタッチは、画面をつけるだけ
    wake(true);
    ignoreUntilRelease = true;
    return;
  }
  static int lastX = 0, lastY = 0;
  if (touching) {
    lastX = p.x;
    lastY = p.y;
    if (pressed >= 0) return;
    pressed = hit(p.x, p.y);
    if (pressed < 0) {
      ignoreUntilRelease = true;  // ボタンの外から滑らせて入っても反応させない
      return;
    }
    vibrate();
    drawButton(buttons[pressed], true);
    if (buttons[pressed].kind == Button::Shutter && buttons[pressed].op == Op::Stop) run(buttons[pressed]);  // 停止は触れた瞬間に
  } else if (pressed >= 0) {
    const Button b = buttons[pressed];
    const bool inside = hit(lastX, lastY) == pressed;  // 指をずらして離せば取り消せる
    drawButton(b, false);
    pressed = -1;
    if (inside && !(b.kind == Button::Shutter && b.op == Op::Stop)) run(b);
  }
}

void drawHeader(const ui::SystemView& s) {
  const char* net = !s.wifiConfigured ? "Wi-Fi未設定" : !s.wifi ? "Wi-Fi切断" : s.homes ? "Matter接続" : "Matter未登録";
  const String line = String(s.time) + "  " + net;
  if (line == drawnHeader) return;
  drawnHeader = line;
  lcd.fillRect(0, 0, 238, HEADER_H, BG);
  text(line.c_str(), 6, HEADER_H / 2, s.wifiConfigured && !s.wifi ? WARN : DIM, &fonts::lgfxJapanGothicP_16, lgfx::middle_left);
}

void drawShutter(int i, const ui::ShutterView& v) {
  char st[40];
  uint32_t color = TEXT;
  if (!v.registered) { strcpy(st, "未登録"); color = DIM; }
  else if (v.pending) strcpy(st, "送信中…");
  else if (v.motion != Position::Idle) strcpy(st, v.motion == Position::Opening ? "開けています" : "閉めています");
  else if (!v.connected) { strcpy(st, "接続なし"); color = WARN; }
  else if (v.failed) { strcpy(st, "要確認"); color = WARN; }
  else if (v.percent == Position::OPEN) strcpy(st, "開");
  else if (v.percent == Position::CLOSED) strcpy(st, "閉");
  else if (v.percent == Position::VENT) strcpy(st, "採風");
  else strcpy(st, "途中で停止");

  if (drawnState[i] != st) {
    drawnState[i] = st;
    const int colW = W / SHUTTER_COUNT, x = i * colW;
    lcd.fillRect(x, HEADER_H, colW, 80 - HEADER_H - 1, BG);
    text(NAMES[i], x + colW / 2, 38, DIM, &fonts::lgfxJapanGothicP_16, lgfx::middle_center);
    text(st, x + colW / 2, 62, color, &fonts::lgfxJapanGothicP_24, lgfx::middle_center);
  }
  if (drawnEnabled[i] != v.registered) {
    drawnEnabled[i] = v.registered;
    for (int k = 0; k < 3; k++) {
      buttons[i * 3 + k].enabled = v.registered;
      drawButton(buttons[i * 3 + k], false);
    }
  }
}

void drawSettings(const ui::SystemView& s) {
  const auto* f = &fonts::lgfxJapanGothicP_16;
  const String autoKey = String(s.autoClose) + "/" + s.closeAtMin + "/" + s.time;
  if (autoKey != drawnAuto) {
    drawnAuto = autoKey;
    Button& toggle = buttons[buttonCount - 1];
    toggle.label = s.autoClose ? "ON" : "OFF";
    toggle.color = s.autoClose ? C_OPEN : C_CLOSE;
    drawButton(toggle, false);
    text("自動で閉める", 8, 84, TEXT, &fonts::lgfxJapanGothicP_24, lgfx::middle_left);
    char v[12];
    lcd.fillRect(49, 112, 62, 40, BG);
    lcd.fillRect(209, 112, 62, 40, BG);
    snprintf(v, sizeof(v), "%d時", s.closeAtMin / 60);
    text(v, 80, 132, s.autoClose ? TEXT : DIM, &fonts::lgfxJapanGothicP_24, lgfx::middle_center);
    snprintf(v, sizeof(v), "%02d分", s.closeAtMin % 60);
    text(v, 240, 132, s.autoClose ? TEXT : DIM, &fonts::lgfxJapanGothicP_24, lgfx::middle_center);
    lcd.fillRect(0, 160, W, 36, BG);
    const bool noClock = s.time[0] == '-';
    text(!s.autoClose ? "時刻では閉めません" : noClock ? "時計が合うまでは働きません" : "毎日、登録した全シャッターを閉めます", 8, 178,
         s.autoClose && noClock ? WARN : DIM, f, lgfx::middle_left);
  }
  const String key = String(s.wifiConfigured) + s.wifi + s.matter + s.homes;
  if (key == drawnSettings) return;
  drawnSettings = key;
  lcd.fillRect(0, 0, W, 56, BG);
  text(!s.wifiConfigured ? "Wi-Fi: 未設定（secrets.h）" : s.wifi ? "Wi-Fi: 接続" : "Wi-Fi: 切断", 8, 8, TEXT, f, lgfx::top_left);
  char line[48];
  snprintf(line, sizeof(line), s.matter ? "Matter: 登録済みのホーム %u" : "Matter: 停止中", s.homes);
  text(line, 8, 32, TEXT, f, lgfx::top_left);
}

void drawPairing(const ui::SystemView& s) {
  const String key = String(s.matter) + s.homes + s.pairing;
  if (key == drawnSettings) return;
  drawnSettings = key;
  const auto* f = &fonts::lgfxJapanGothicP_16;
  lcd.fillRect(0, 0, W, FOOTER_Y - 8, BG);
  char line[48];
  snprintf(line, sizeof(line), "Matter: 登録済みのホーム %u", s.homes);
  text(line, 8, 16, TEXT, f, lgfx::top_left);
  if (!s.matter) {
    text("Wi-Fiにつながっていません", 8, 70, WARN, f, lgfx::top_left);
    return;
  }
  if (!s.pairing) {
    text("今は受け付けていません", 8, 70, TEXT, f, lgfx::top_left);
    text("「ペアリング」を押すと5分間受け付けます", 8, 94, DIM, f, lgfx::top_left);
    return;
  }
  lcd.fillRect(8, 58, 138, 138, TEXT);  // QRコードには白い余白が必要
  lcd.qrcode(matterlink::qrPayload().c_str(), 14, 64, 126, 1);
  String c = matterlink::manualCode();
  text("受付中", 160, 66, WARN, &fonts::lgfxJapanGothicP_24, lgfx::top_left);
  text("設定コード", 160, 104, DIM, f, lgfx::top_left);
  text((c.substring(0, 4) + "-" + c.substring(4, 7)).c_str(), 160, 126, TEXT, &fonts::lgfxJapanGothicP_24, lgfx::top_left);
  text(("-" + c.substring(7)).c_str(), 160, 154, TEXT, &fonts::lgfxJapanGothicP_24, lgfx::top_left);
}

}  // namespace

namespace ui {

void begin(const Actions& a) {
  actions = a;
  lcd.begin();
  if (lcd.width() < lcd.height()) lcd.setRotation(lcd.getRotation() ^ 1);
  const auto id = lgfx::i2c::readRegister8(AXP_BUS, AXP_ADDR, 0x03, AXP_FREQ);
  hasAxp = id.has_value() && id.value() == 0x03;
  if (hasAxp) {
    motor(false);  // 振動中にリセットされても、電源ICは出力を保つので止める
    // 下位4ビットがモーターの電圧。上位4ビットは画面の電源なので変えない
    axpWrite(0x28, (constrain(VIBRATE_MV, 1800, 3300) - 1800) / 100, 0xF0);
  }
  wake(true);
  lastTouch = millis();
}

// レジスタの値はM5Stack公式ライブラリ(M5Core2)と同じ。画面の電源と同じAXP192を、M5GFXのI2C経由で操作する
void enablePortA() {
  if (!hasAxp) {
    Serial.println("[電源] AXP192が見つかりません。Port Aの5V設定を省略します");
    return;
  }
  axpWrite(0x91, 0xF0, 0x0F);  // 外部5Vの逆流を防いでから
  axpWrite(0x90, 0x02, 0xF8);
  axpWrite(0x12, 0x40, 0xFF);
}

void tick(const ShutterView* shutters, const SystemView& system) {
  sys = system;
  if (vibrating && millis() - vibrateStart >= VIBRATE_MS) motor(false);
  static uint32_t last = 0;
  if (millis() - last < 20) return;
  last = millis();

  handleTouch();
  if (awake && SCREEN_OFF_SEC > 0 && pressed < 0 && millis() - lastTouch > SCREEN_OFF_SEC * 1000UL) {
    wake(false);
    page = Page::Main;
    redrawAll = true;
  }
  if (redrawAll) {
    redrawAll = false;
    layout();
    drawnHeader = drawnSettings = drawnAuto = "";
    for (int i = 0; i < SHUTTER_COUNT; i++) {
      drawnState[i] = "";
      drawnEnabled[i] = true;
    }
    lcd.fillScreen(BG);
    for (int i = 0; i < buttonCount; i++) drawButton(buttons[i], false);
  }
  if (pressed >= 0) return;  // 押している間に、押した表示を上書きしない
  if (page == Page::Settings) return drawSettings(system);
  if (page == Page::Pairing) return drawPairing(system);
  drawHeader(system);
  for (int i = 0; i < SHUTTER_COUNT; i++) drawShutter(i, shutters[i]);
}

}  // namespace ui
#endif
