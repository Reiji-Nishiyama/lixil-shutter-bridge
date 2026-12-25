#pragma once
// Wi-Fiなどの秘密情報は secrets.h に書く（secrets.example.h をコピーして作る。Gitの管理対象外）
#if __has_include("secrets.h")
#include "secrets.h"
#else
#include "secrets.example.h"
#endif

// ---- Matter（Alexa・Google Homeとの連携。Wi-Fiを設定すると働く）----
// 0にすると、Alexa・Googleからは「閉める」と「停止」だけを受け付ける
#define ALLOW_REMOTE_OPEN 1

// ---- シャッター ----
#define SHUTTER_COUNT 2              // 1か2
#define SHUTTER_NAME_1 "シャッター1" // 画面に出す名前（全角6文字くらいまで）
#define SHUTTER_NAME_2 "シャッター2"
// 全開から全閉までの実測秒数＋5秒程度（2台で違うときは遅いほう）
#define TRAVEL_SEC 40
// 1: BLE接続を張り続ける（推奨。ただしMy Windowアプリは同時に使えない）
// 0: 操作のたびに接続し、30秒後に切断する（dropコマンドで再接続できた機種のみ）
#define HOLD_CONNECTION 1

// ---- タッチ画面（Core2だけ）----
#define SCREEN_OFF_SEC 60     // 最後に触ってから消灯するまでの秒数。0なら消さない
#define SCREEN_BRIGHTNESS 110 // 1〜255
#define VIBRATE_MS 40         // ボタンに触れたときに振動する長さ(ミリ秒)。0なら振動しない
#define VIBRATE_MV 2700       // 振動の強さ(モーターの電圧mV)。1800〜3300

// ---- 時刻で閉める（登録した全シャッター。Wi-Fiを設定すると働く）----
// ON/OFFと時刻は初期値。Core2では画面の「設定」で変えられ、変えた後は画面の設定が優先される
#define CLOSE_AT_ENABLED 1
#define CLOSE_AT_HOUR 15
#define CLOSE_AT_MINUTE 0
#define CATCH_UP_MIN 60

// ---- 暗くなったら閉める（BH1750照度センサー。M5StackのDLight Unitも同じIC）----
#define LIGHT_SENSOR_ENABLED 0
#if defined(ARDUINO_M5STACK_Core2) || defined(ARDUINO_M5STACK_CORE2)
#define IS_CORE2 1
#define I2C_SDA 32 // Core2のPort A（赤い端子）
#define I2C_SCL 33
#else
#define IS_CORE2 0
#define I2C_SDA 21
#define I2C_SCL 22
#endif
#define BH1750_ADDR 0x23
#define DARK_LUX 50.0f
#define DARK_HOLD_MIN 10
#define DARK_FROM_HOUR 15
