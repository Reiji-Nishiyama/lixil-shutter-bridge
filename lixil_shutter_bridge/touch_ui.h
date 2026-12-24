// Core2のタッチ画面。loop() と同じタスクから使う
#pragma once
#include <Arduino.h>

#include "commands.h"
#include "position.h"

namespace ui {

struct ShutterView {
  bool registered;
  bool connected;
  bool pending;  // 指令を送る途中
  bool failed;   // 直前の開閉を確認できなかった
  uint8_t percent;
  Position::Motion motion;
};
struct SystemView {
  char time[6];
  bool wifiConfigured;
  bool wifi;
  bool matter;
  uint8_t homes;
  bool pairing;
  bool autoClose;   // 時刻で閉める機能がONか
  int closeAtMin;   // 閉める時刻（0時からの分）
};
struct Actions {
  void (*shutter)(Op op, int first, int last);
  void (*startPairing)();
  void (*setAutoClose)(bool on, int closeAtMin);
};

void begin(const Actions& actions);
void enablePortA();  // Port A（赤い端子）への5V出力をオンにする
void tick(const ShutterView* shutters, const SystemView& system);

}  // namespace ui
