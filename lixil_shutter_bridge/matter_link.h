// Matter（Alexa・Google Homeなど）との接続
#pragma once
#include <Arduino.h>

#include "position.h"

namespace matterlink {

// Matterのタスクから呼ばれる。待たずにすぐ戻ること。受け付けないときはfalseを返す
struct Actions {
  bool (*move)(uint8_t index, bool open);
  bool (*stop)(uint8_t index);
};

void begin(uint8_t count, const Actions& actions);  // Wi-Fiにつながってから1回だけ呼ぶ
bool started();
uint8_t homes();     // 登録済みのホーム（Alexa・Googleなど）の数
bool pairingOpen();  // ペアリングを受け付け中か
void openPairing();  // 5分間、ペアリングを受け付ける
void removeAll();    // 全ホームの登録を消す（シャッターの登録は消さない）
String manualCode();
String qrPayload();

// シャッターの位置と動きを知らせる。pending: 指令を受け付けたが、まだ動き始めていない
void update(uint8_t index, uint8_t closedPercent, Position::Motion motion, bool pending);

}  // namespace matterlink
