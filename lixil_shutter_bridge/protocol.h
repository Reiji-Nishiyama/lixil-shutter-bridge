// LIXIL MyWindow系シャッターのBLEプロトコル（ハードウェア非依存部分）
// 出典: github.com/nogic1008/ha_lixil_shutter, github.com/drselump14/lixil-shutter-addon (いずれもMIT)
#pragma once
#include <stddef.h>
#include <stdint.h>

#include <array>

namespace lixil {

constexpr const char* SERVICE_UUID = "2141e110-213a-11e6-b67b-9e71128cae77";
constexpr const char* NOTIFY_UUID = "2141e111-213a-11e6-b67b-9e71128cae77";
constexpr const char* WRITE_UUID = "2141e112-213a-11e6-b67b-9e71128cae77";

constexpr uint8_t KEY_PRESS = 0x01;
constexpr uint8_t KEY_RELEASE = 0x03;  // 状態要求にも使う

constexpr uint8_t CODE_OPEN = 0x03;
constexpr uint8_t CODE_CLOSE = 0x04;
constexpr uint8_t CODE_STOP = 0x05;
constexpr uint8_t CODE_STATUS = 0x0B;

// [キー状態, キーコード, サブコード, タグ]
// タグは0〜99の通し番号。直前と同じ値だと無視されるとの報告があるため毎回進める。
using Frame = std::array<uint8_t, 4>;
inline Frame makeFrame(uint8_t keyState, uint8_t code, uint8_t tag, uint8_t sub = 0) {
  return Frame{keyState, code, sub, tag};
}
inline uint8_t nextTag(uint8_t tag) { return (tag + 1) % 100; }

enum class State : uint8_t { Unknown, Open, Closed, Vent };

inline const char* name(State s) {
  switch (s) {
    case State::Open: return "開";
    case State::Closed: return "閉";
    case State::Vent: return "採風";
    default: return "不明";
  }
}

// 6バイト以上の通知は状態通知ではない
inline State parseStatus(const uint8_t* d, size_t len) {
  if (len < 3 || len >= 6) return State::Unknown;
  if (d[2] & 0x04) return State::Vent;
  return (d[2] & 0x08) ? State::Closed : State::Open;
}

// Manufacturer Data（先頭2バイトは会社ID 0xFFFF）からペアリングモードを判定
inline bool isPairingMode(const uint8_t* d, size_t len) {
  return len >= 4 && d[0] == 0xFF && d[1] == 0xFF && (d[3] & 0x80);
}

}  // namespace lixil
