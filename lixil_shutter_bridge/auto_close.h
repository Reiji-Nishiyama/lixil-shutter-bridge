// 「時刻」と「暗さ」による自動閉鎖の判定（ハードウェア非依存部分）
#pragma once
#include <stdint.h>

enum class Trigger : uint8_t { None, Time, Dark };

struct AutoCloseConfig {
  int closeAtMin;        // 閉める時刻（0時からの分）。負数で無効
  int catchUpMin;        // この分数までは遅れても実行（停電復帰・通信失敗時の再試行）
  bool darkEnabled;
  float darkLux;         // これ未満を「暗い」とみなす
  uint32_t darkHoldMs;   // 暗さがこの時間続いたら閉める
  int darkFromMin;       // この時刻より前は暗くても閉めない（雨雲対策）
};

struct AutoClose {
  AutoCloseConfig cfg;
  // 各トリガーは1日1回だけ。手動で開け直したら、その日は同じ理由では閉めない。
  int32_t timeDoneDay = -1;
  int32_t darkDoneDay = -1;

  explicit AutoClose(const AutoCloseConfig& c) : cfg(c) {}

  // day: 日ごとに変わる番号 / minute: 0時からの分 / lux: 負数なら測定不可
  Trigger poll(int32_t day, int minute, float lux, uint32_t nowMs) {
    if (cfg.closeAtMin >= 0 && timeDoneDay != day && minute >= cfg.closeAtMin &&
        minute < cfg.closeAtMin + cfg.catchUpMin)
      return Trigger::Time;

    if (!cfg.darkEnabled || lux < 0 || lux >= cfg.darkLux || minute < cfg.darkFromMin) {
      dark_ = false;
      return Trigger::None;
    }
    if (!dark_) {
      dark_ = true;
      darkSince_ = nowMs;
    }
    if (darkDoneDay != day && nowMs - darkSince_ >= cfg.darkHoldMs) return Trigger::Dark;
    return Trigger::None;
  }

  // 画面から時刻を変える。負数で無効。
  // 過ぎた時刻にしたときは翌日から働かせる（変えた直後に突然閉まるのを防ぐ）。これからの時刻なら、今日もう一度働く
  void setCloseAt(int closeAtMin, int32_t day, int minute) {
    if (closeAtMin == cfg.closeAtMin) return;
    cfg.closeAtMin = closeAtMin;
    if (closeAtMin >= 0) timeDoneDay = closeAtMin <= minute ? day : -1;
  }

  void markDone(Trigger t, int32_t day) {
    if (t == Trigger::Time) timeDoneDay = day;
    if (t == Trigger::Dark) darkDoneDay = day;
  }

 private:
  bool dark_ = false;
  uint32_t darkSince_ = 0;
};
