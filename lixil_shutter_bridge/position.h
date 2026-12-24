// 動作時間からシャッターの位置を推定する（ハードウェア非依存部分）
// シャッターは「開・閉・採風」しか知らせないため、動作中と途中停止の位置は推定値になる
#pragma once
#include <stdint.h>

#include "protocol.h"

class Position {
 public:
  enum Motion : uint8_t { Idle, Opening, Closing };
  static constexpr uint8_t OPEN = 0, VENT = 99, CLOSED = 100;  // 閉まっている割合(%)。Matterと同じ向き

  explicit Position(uint32_t travelMs) : travelMs_(travelMs) {}

  Motion motion() const { return motion_; }

  uint8_t percent(uint32_t now) const {
    if (motion_ == Idle) return percent_;
    const uint32_t elapsed = now - startMs_;
    const int moved = elapsed >= travelMs_ ? 100 : (int)((uint64_t)elapsed * 100 / travelMs_);
    const int p = motion_ == Closing ? percent_ + moved : percent_ - moved;
    return p < 1 ? 1 : p > 98 ? 98 : p;  // 両端は、シャッターからの応答で確かめてから報告する
  }

  void start(bool open, uint32_t now) {
    percent_ = percent(now);
    motion_ = open ? Opening : Closing;
    startMs_ = now;
  }

  void stop(uint32_t now) {
    percent_ = percent(now);
    motion_ = Idle;
  }

  // 動作が終わったときの応答
  void finish(lixil::State s, uint32_t now) {
    stop(now);
    if (s != lixil::State::Unknown) percent_ = percentOf(s);
  }

  // 止まっている間の応答。途中で止まっていても「開」と応答するので、その場合は推定値を保つ
  void observe(lixil::State s) {
    if (motion_ != Idle || s == lixil::State::Unknown) return;
    if (s != lixil::State::Open || percent_ >= VENT) percent_ = percentOf(s);
  }

 private:
  static uint8_t percentOf(lixil::State s) {
    return s == lixil::State::Closed ? CLOSED : s == lixil::State::Vent ? VENT : OPEN;
  }
  uint32_t travelMs_;
  uint32_t startMs_ = 0;
  uint8_t percent_ = OPEN;
  Motion motion_ = Idle;
};
