# LIXIL電動シャッター × Matter ブリッジ（ESP32 / M5Stack Core2）

ESP32がスマホアプリ「My Window」の代わりにBluetoothでシャッターを操作し、Matter対応の「シャッター」としてAlexaやGoogle Homeにつなぎます。家のWi-Fiの中だけで通信し、このブリッジ用のクラウドサービスは使いません。M5Stack Core2では、タッチ画面でも操作できます。1台で2台までのシャッターを担当します。

通信仕様は下記の公開実装に基づくもので、LIXILの公式情報ではありません。Matterの認証は受けていない、個人の開発用デバイスです。

**確認状況（Core2）:** 2台のペアリング、タッチ画面での操作、Wi-Fiの設定、画面で設定した時刻の自動閉鎖、Alexa（Matter）からの開閉と停止を確認済みです。Google Homeは未検証です。

## 準備

1. `lixil_shutter_bridge/secrets.example.h` を同じ場所に `secrets.h` という名前でコピーし、Wi-Fi（2.4GHz）の情報を書く。`secrets.h` はGitの管理対象外。空のままでも、Bluetoothと画面だけで動く
2. 台数、画面に出す名前、自動で閉める時刻などは `config.h` で変える

## 書き込み（PlatformIO）

WindowsとCore2の場合:

```powershell
powershell -ExecutionPolicy Bypass -File tools\flash.ps1 -Port COM5
```

それ以外は `pio run -e core2 -t upload`（ESP32-WROOM系は `-e esp32dev`、M5Stack Basic/Grayは `-e m5stack`）。

**どちらの方法でも、書き込みの直前にシャッターの登録情報を自動で保存します。保存できなければ書き込みません。** 保存先は `~/lixil-shutter-bridge-backup` です。このファイルにはシャッターの鍵とWi-Fiの情報が入るので、公開しないでください。

| したいこと | コマンド |
| --- | --- |
| バックアップだけ | `tools\flash.ps1 -BackupOnly` |
| 登録情報を書き戻す | `tools\flash.ps1 -Restore <ファイル>` |

シリアルモニタを開いたままだと、バックアップも書き込みもできません。

## シャッターの登録

シリアルモニタ（115200bps、改行あり）で操作します。

1. `scan` でシャッターが見えることを確認する
2. `pair 1` を実行し、1台目のリモコンのペアリングボタンを押し続ける。**1回目に小さく動いたら（約5秒）すぐ離す**。10秒押すと「Life Assist2」用の別のモードに入る。失敗したら2分待つ
3. シャッターが見える場所で `close 1` → `stop` → `open 1` を試す。2台目も `pair 2` から同様に行う
4. `drop 1`、`drop 2` で再接続を確かめる。「再接続に失敗」なら、停電などで切れるたびに `pair` が必要

## タッチ画面（Core2）

- 「開ける」「閉める」は指を離したときに動く。ずらして離せば取り消せる。「停止」は触れた瞬間に動く
- ボタンに触れると短く振動する（`config.h` の `VIBRATE_MS`、`VIBRATE_MV` で長さと強さを変えられる。`VIBRATE_MS` を0にすると止まる）
- 60秒触らないと消灯する。消灯中の最初のタッチは、画面をつけるだけ
- 「設定」でWi-FiとMatterの状態を確かめ、自動閉鎖の変更とペアリングができる

## AlexaやGoogle Homeへの追加

シャッターの登録と `secrets.h` の設定を済ませ、スマホを同じWi-Fiにつないでから行います。

1. 画面の「設定」→「ペアリング」（またはシリアルで `matter pair`）。5分間受け付け、QRコードと設定コードを表示する
2. **Alexa**: Alexaアプリでデバイスを追加し、Matterを選んで読み取る。Matter対応のEchoが必要。未認証デバイスの確認が出たら続行する
3. **Google Home**: 先に [Google Home Developer Console](https://console.home.google.com/) でプロジェクトとMatter統合を作り、ベンダーID `0xFFF1`、製品ID `0x8000` を登録する。Google Homeアプリと同じアカウントを使う。登録しないと、未認証デバイスは追加できない。Matter対応のNestなどのハブが必要
4. 2つ目のサービスに追加するときも、1からやり直す

Alexaでの使い方:

- 本体と、シャッターごとの「ブラインド」が表示される（2台なら3つ）。開閉できるのはブラインドだけ。本体は「M5Stack」、ブラインドは部屋の名前など、区別できる名前に変える。本体は削除しない
- 「（名前）を開けて」「（名前）を閉めて」「（名前）を停めて」で操作する。「停めて」は途中の位置の指定として届くため、動作中に届いた途中の位置は停止として扱う
- まとめて閉めるには、定型アクションで2台を閉める動作を登録する

途中の位置（30%など）は指定できません。動作中と途中停止の位置は、`TRAVEL_SEC` からの推定値です。設定コードは開発用の共通の値なので、ペアリングは使うときだけ受け付けてください。Matterに1つも登録していない間は、起動後もしばらく受け付けます。

## 自動閉鎖

- Wi-Fiを設定すると働き、**初期値では毎日19:00に、登録した全シャッターを閉める**。Core2では画面の「設定」でON/OFFと時刻を変えられる（再起動や書き込みをしても残る）。ほかの機種では `config.h` の `CLOSE_AT_*` で変える
- 画面で、すでに過ぎた時刻に変えたときや、過ぎてからONにしたときは、翌日から働く
- 照度センサー（BH1750）でも閉められる。Core2はPort A（赤）にDLight Unitを挿し、`LIGHT_SENSOR_ENABLED` を1にする
- 「時刻」と「暗さ」は、シャッターごとにそれぞれ1日1回だけ働く。手で開け直しても、その日は同じ理由では閉めない
- シャッターに接続できないときは2分ごとに再試行する。閉める指令を送った後は、障害物で反転しても再試行しない
- インターネットで時刻が合うまでは働かない

## テスト

`g++ -std=c++17 -Wall -Wextra -o test_logic test/test_logic.cpp && ./test_logic`

## 出典

- https://github.com/nogic1008/ha_lixil_shutter （MIT）
- https://github.com/drselump14/lixil-shutter-addon （MIT）
