# ESP32Klipper

> **開発中です。** SKR Pico の実機と組み合わせて確かめたのは、AtomS3R と ESP32-S3-LCD2.8 です。どちらもペンプロッタ（pochitron2）に名刺の G-code を描けています。CYD、CoreS3、JC3248W535 は、仮想 MCU（Mac 上のプロセス）相手の試験しかしていません。設定項目・API・ファイル構成は予告なく変わります。

<img src="img/1_全体像.jpeg" width="640" alt="ESP32-S3-LCD2.8 でペンプロッタに名刺を描いているところ">

ESP32-S3-LCD2.8（左）から SKR Pico を動かし、pochitron2（右）で名刺を描いているところ

Klipper のホスト（本家では Raspberry Pi 上の Python）を ESP32 に移植した、ペンプロッタ用のコントローラです。3D プリンタへの対応も進めています（計画は [docs/design.md](docs/design.md) の 14 章）。CYD（ESP32-2432S028R）、M5Stack CoreS3、Guition JC3248W535、M5Stack AtomS3R、ESP32-S3-LCD2.8（自作の ESP32_LCD ボード）のどれかが printer.cfg と G-code を読み、Klipper 純正ファームの MCU（SKR Pico など）を UART で動かします。Raspberry Pi は要りません。

開発の経緯と試験結果は [docs/development.md](docs/development.md)、設計は [docs/design.md](docs/design.md) にあります。

## 機能

### ボードごとの違い

| | CYD（ESP32-2432S028R） | M5Stack CoreS3 | Guition JC3248W535 | M5Stack AtomS3R | ESP32-S3-LCD2.8（自作の ESP32_LCD） |
| --- | --- | --- | --- | --- | --- |
| CPU・メモリ | ESP32、PSRAM なし、Flash 4MB | ESP32-S3、PSRAM 8MB、Flash 16MB | ESP32-S3、PSRAM 8MB、Flash 16MB | ESP32-S3、PSRAM 8MB、Flash 8MB | ESP32-S3、PSRAM 8MB、Flash 16MB |
| 本体の画面 | 2.8" 320×240 タッチ | 2.0" 320×240 タッチ | 3.5" 480×320 タッチ | 0.85" 128×128、ボタン 1 個（タッチなし） | 2.8" 320×240 タッチ（MSP2807） |
| 本体での操作 | タッチ画面の UI | タッチ画面の UI | タッチ画面の UI（大きい画面用の配置） | 状態の表示とボタン（下の表） | タッチ画面の UI |
| WiFi・Mainsail・Moonraker 互換 API | **なし** | あり | あり | あり | あり |
| 本体での WiFi の設定 | なし | System → WiFi、QR コード | System → WiFi、QR コード | QR コード（設定用アクセスポイント） | System → WiFi、QR コード |
| SD カード（printer.cfg と G-code） | microSD | microSD | microSD | **なし** | 標準サイズの SD |
| カードが無いとき | 内蔵ストレージの printer.cfg と G-code | 内蔵ストレージ（Mainsail から書き換え可） | 内蔵ストレージ（Mainsail から書き換え可） | 内蔵ストレージだけ（Mainsail から書き換え可） | 内蔵ストレージ（Mainsail から書き換え可） |
| ステップの先送り（`buffer_time_high`） | 0.4 秒（メモリに合わせて短く） | 1.0 秒（本家と同じ） | 1.0 秒 | 1.0 秒 | 1.0 秒 |
| MCU との接続 | UART2（TX=GPIO27、RX=GPIO22） | UART（ピンは printer.cfg の `[mcu] serial` で指定） | UART（同左） | UART（同左） | UART（Grove J5：TX=IO15、RX=IO16） |
| 実機での確認 | 画面・タッチ、仮想 MCU で印刷 | 画面・タッチ、WiFi、microSD、Mainsail、仮想 MCU で印刷 | 画面・タッチ、microSD、Mainsail、仮想 MCU で印刷・一時停止 | 画面、ボタン、Mainsail、**SKR Pico の実機で印刷** | 画面・タッチ、WiFi、SD カードの認識、**SKR Pico の実機で印刷** |

<img src="img/6_ESP32_Board.jpeg" width="400" alt="ESP32-S3-LCD2.8 の液晶モジュールとベースボード">

ESP32-S3-LCD2.8：液晶モジュール MSP2807（上。SD カードを挿した状態）と、裏に重ねるベースボード ESP32_LCD（下）。SKR Pico は右端の Grove 端子 J5（UART）につなぐ。写真では基板の小さい文字が正しく読めないので、ピン番号は表と `config/lcd28_printer.cfg` を見てください

### 起動画面

電源を入れるとすぐ、「Pochitron2」のロゴ（pochitron2 の名刺と同じ書体）、ESP32Klipper のバージョン（`git describe`）、いま進めている手順を出します。その間に、裏でストレージ、WiFi、printer.cfg、MCU、Klippy の順に起動を進め、準備ができるとフェードアウトします。どこかの手順で失敗すると、手順ごとの状態の一覧に切り替わり、画面に残ります（タップかボタンで閉じる）。

### タッチ画面（CYD、CoreS3、JC3248W535、ESP32-S3-LCD2.8）

5 つのタブがあります。JC3248W535 は 480×320 の画面に合わせて、文字とボタンを大きくした配置になります。

- **Status**：状態、ファイル名、進み具合、残り時間。印刷中は速度の増減（M220）、一時停止・再開、中止。終わった後は Reprint で同じファイルをもう一度印刷
- **Files**：ファイルを選んで印刷。一番上の行に保存先（SD card か Internal＝内蔵ストレージ）とファイル数が出る。フォルダはタップで開く（一番上の `..` で戻る）。リモコン（ESP32KlipperRemocon の JC3248W535、ESP32-2432S032C）では、ファイルをタップするとメニュー（印刷・コピー・削除）が出る
- **Move**：XY の移動（移動量を選ぶ）、原点復帰、ペンの上げ下げ、モータ OFF
- **Macros**：`[gcode_macro]` を実行（`_` で始まるものと PAUSE / RESUME / CANCEL_PRINT は出さない）
- **System**：状態、メモリ、IP アドレス、E-stop（M112）、Restart（MCU と本体を再起動）。ESP32-S3 のボードは WiFi の設定も

| Status（印刷中） | Files |
| --- | --- |
| <img src="img/2_Status.jpeg" width="400" alt="Status タブ"> | <img src="img/3_Files.jpeg" width="400" alt="Files タブ"> |
| **Move** | **System** |
| <img src="img/4_Move.jpeg" width="400" alt="Move タブ"> | <img src="img/5_System.jpeg" width="400" alt="System タブ"> |

写真は ESP32-S3-LCD2.8。Files の写真は、保存先の表示（SD card / Internal）を足す前のものです。

### AtomS3R の画面とボタン

画面には状態、IP アドレス（設定用アクセスポイントのときはその名前とパスワード）、ファイル名、進み具合、位置を出します。設定用アクセスポイントが開いている間は、顔の代わりに WiFi 設定用の QR コードを出します（押すと 10 秒間、状態の表示）。待機中はスタックちゃん（m5stack-avatar）風の顔を出し、まばたきと呼吸をします。ボタンを押している間は口が開き、画面下のバーが伸びます。

| 状態 | 押す | 長押し（1.5 秒） |
| --- | --- | --- |
| 印刷中 | 一時停止 | 中止 |
| 一時停止中 | 再開 | 中止 |
| 待機中 | 状態を 10 秒表示 | — |
| シャットダウン | — | 再起動（`FIRMWARE_RESTART`） |

**印刷ボタン（G7・G8）**：G7 と G8 に、GND との間でボタンをつなぎます（内部でプルアップ）。待機中に 1 秒長押しすると、printer.cfg でそのボタンに割り当てたファイルを印刷します。押している間は画面下のバーが伸びます。待機中の画面の下の行に、割り当て（`G7: akbrobot_card  G8: square`）を出します。

```
[gcode_macro _BUTTON]
variable_g7_file: "akbrobot_card.gcode"
variable_g8_file: "square.gcode"
gcode:
```

既定の `akbrobot_card.gcode` と `square.gcode` は、ストレージのイメージ（初回用のファイル）に入っているので、書き込んだ直後から使えます。ほかのファイル（[pochitron2](https://github.com/pokibon3/pochitron2) の `gcodes/` にある名刺の `card_opt.gcode` など）にするときは、本体にアップロードしてから、ここのファイル名を書き換えます。`""` にすると、そのボタンでは印刷しません。動かしている間に `SET_GCODE_VARIABLE MACRO=_BUTTON VARIABLE=g7_file VALUE='"name.gcode"'` で変えることもできます。画面のボタンの長押しの時間は `M5Stack AtomS3R board → Button hold time` で変えられます。

### Mainsail（ESP32-S3 のボード）

`http://<IP>/` で Mainsail が開きます。Moonraker は使わず、本体が Moonraker 互換 API（WebSocket と HTTP）を出します。ファイルのアップロード・印刷・一時停止・中止、コンソール、printer.cfg の編集、ジョブ履歴、Mainsail の設定の保存が使えます。Web カメラ・更新管理などの API は空の結果を返します。温度のグラフの履歴は、本家の Moonraker と同じく 1 秒ごとに 1200 個（20 分）まで持ちます。HTTP と WebSocket の同時接続は合わせて 13 本までです（ブラウザ 1 つで最大 7 本ほど使います）。

### 本家 Klipper との違い

ホスト側（klippy）を C++ で書き直しています。動きの計算（trapq、itersolve、stepcompress、Input Shaper）は本家の C コードを改造せずに使っているので、同じ printer.cfg から同じステップが出ます。MCU は Klipper 純正のファームのままです。

**星取表**（○ 使える、△ 一部だけ、× 無い）

| 区分 | 機能 | 本家 Klipper | ESP32Klipper | 備考 |
| --- | --- | :-: | :-: | --- |
| 動作環境 | Raspberry Pi などの Linux なしで動く | × | ○ | ホストは ESP32 の上の C++ |
| | MCU のファーム | ○ | ○ | Klipper 純正のまま |
| | 複数の MCU、`[mcu host]` | ○ | × | |
| | ステップ生成の速さ | ○ | △ | 1 ステップ約 15µs（ESP32-S3 は倍精度の小数をソフトウェアで計算する）。AtomS3R で、XY 150 mm/s・入力シェーパー・プレッシャーアドバンスありの 3D 印刷の G-code が平均 19%、最大 32%。シェーパーとプレッシャーアドバンスの両方を使って 250 mm/s を出すと追いつかない（`Timer too close`） |
| 動きの計算 | trapq、itersolve、stepcompress | ○ | ○ | 本家の C コードを改造せずに使う |
| | 運動学 `corexy`、`cartesian`、`corexz`、`hybrid_corexy` | ○ | ○ | `hybrid_corexy` の `[dual_carriage]` は無い |
| | その他の運動学（delta、polar など） | ○ | × | |
| | Input Shaper | ○ | ○ | 本家と同じ形（`2hump_ei` `3hump_ei` と引数つきも）と `SET_INPUT_SHAPER`。共振測定は無い |
| | 共振測定（加速度センサー、`TEST_RESONANCES`、`SHAPER_CALIBRATE`） | ○ | × | |
| | 円弧（G2/G3、`[gcode_arcs]`） | ○ | ○ | 本家と同じく `[gcode_arcs]` があるときだけ。G17/G18/G19 も |
| | `gear_ratio` | ○ | ○ | |
| ステッパー | TMC2209・TMC2208（UART） | ○ | ○ | `SET_TMC_CURRENT`、`SET_TMC_FIELD`、`INIT_TMC`、`DUMP_TMC` |
| | ほかの TMC（2130、2240、5160） | ○ | × | |
| | センサレス原点復帰（`diag_pin`） | ○ | ○ | |
| | TMC の位相オフセットの追跡、StallGuard の連続取得 | ○ | × | |
| | 原点復帰（G28、`[homing_override]`） | ○ | ○ | |
| | `[safe_z_home]` | ○ | × | |
| | `[force_move]`（`FORCE_MOVE`、`STEPPER_BUZZ`）、`SET_STEPPER_ENABLE` | ○ | ○ | 本家と同じく `FORCE_MOVE`・`SET_KINEMATIC_POSITION` は `enable_force_move: True` のときだけ |
| | ピンの二重使用の確認、共有 `enable_pin`、`[duplicate_pin_override]` | ○ | ○ | 同じエンドストップピンの共有は無い |
| ペン・出力 | `[output_pin]`、`[pwm_tool]` | ○ | ○ | `hardware_pwm`、`[pwm_tool]` の `maximum_mcu_duration` も |
| | `[servo]` | ○ | ○ | `SET_SERVO` |
| | `[fan]`、`[heater_fan]` | ○ | ○ | M106/M107。`hardware_pwm`、`enable_pin`、`kick_start_time` など。回転数（`tachometer_pin`）は無い |
| | `[neopixel]` | ○ | × | |
| 3D プリンター | 押出機の動き（`[extruder]`、プレッシャーアドバンス） | ○ | △ | E 軸、`SET_PRESSURE_ADVANCE`、`SET_EXTRUDER_ROTATION_DISTANCE`。押出機は1台だけ |
| | ヒーター、温度 | ○ | △ | `[extruder]` のヒーター、`[heater_bed]`、`[heater_generic]`、`[temperature_sensor]`、`[verify_heater]`（加熱が遅いと停止）、`[thermistor]`、`[adc_temperature]`。PID とウォーターマーク制御、`min_extrude_temp`、`PID_CALIBRATE`（`SAVE_CONFIG` で保存。`WRITE_FILE` は無い）。センサーは ADC のもの（サーミスタ、AD595 など、PT100/PT1000 のアンプ）だけで、SPI・I2C のもの（MAX31865 など）は無い。`[temperature_fan]`、`[controller_fan]` はまだ |
| | `[bed_mesh]`、プローブ、Z の傾き補正 | ○ | × | |
| G-code・マクロ | 移動・状態の基本の G-code（G0/G1/G4/G28/G90/G91/G92、M114 など） | ○ | ○ | 一覧は下の表 |
| | `[gcode_macro]`（Jinja2） | ○ | △ | 必要な部分だけ C++ で実装。`{% macro %}`、`{% include %}` は無い |
| | `SET_GCODE_VARIABLE`、`SAVE_GCODE_STATE`、`RESTORE_GCODE_STATE` | ○ | ○ | |
| | `[delayed_gcode]` | ○ | ○ | `UPDATE_DELAYED_GCODE` |
| | M117/M118、`RESPOND`、`STATUS`、`HELP` | ○ | ○ | 本家と同じく M117・M73・`SET_DISPLAY_TEXT` は `[display_status]`、M118・`RESPOND` は `[respond]` があるときだけ。`ECHO`・M110 も |
| | `RESTART`、`FIRMWARE_RESTART` | ○ | ○ | |
| | 非常停止（M112） | ○ | ○ | |
| | `SET_GCODE_OFFSET`（印刷中の Z の微調整など） | ○ | ○ | |
| | `[firmware_retraction]`（G10/G11） | ○ | ○ | `SET_RETRACTION`、`GET_RETRACTION` |
| | `[exclude_object]` | ○ | ○ | 印刷中に 1 つだけ取り消す。Moonraker がファイルに印を足す処理は無いので、スライサーで `EXCLUDE_OBJECT` を出す設定にする |
| 設定ファイル | printer.cfg | ○ | ○ | 知らないセクションは警告して読み飛ばす（本家はエラー） |
| | `[include]` | ○ | ○ | `*`・`?`・`[a-z]` も。printer.cfg と同じ場所（内部ストレージか SD カード）から読む |
| | `SAVE_CONFIG` | ○ | ○ | 本家と同じく printer.cfg の終わりの `#*#` の欄に書き、古いファイルを `printer-日時.cfg` に残して再起動する。ESP32 は時計が合っていない（1970 年から数える）ので、名前がぶつかると `_2` などを付ける |
| ファイル印刷 | `[virtual_sdcard]`（M20〜M27、`SDCARD_PRINT_FILE`） | ○ | ○ | |
| | `[pause_resume]`、`[print_stats]`、`CANCEL_PRINT` | ○ | ○ | |
| | `[idle_timeout]`（待機が続くとモーターを止める） | ○ | ○ | 本家と同じく常に有効（既定 600 秒で `M84`）。`SET_IDLE_TIMEOUT` |
| Web・画面 | Moonraker の API | △ | ○ | 本家は別のプログラム（Moonraker）。ここは本体が互換 API を出す。Web カメラ・更新管理は空の結果。HTTP と WebSocket の同時接続は合わせて 13 本まで（超えると一番使われていないものを切る） |
| | `system_stats` | ○ | ○ | 本家の項目に加えて `stepgen_time`（ステップ生成の待ち時間）と、ESP32 では `cpu`（タスクごと・コアごとの実行時間、ステッパーごとのステップ生成時間） |
| | Mainsail | ○ | ○ | ESP32-S3 のボード |
| | 本体の画面 | △ | ○ | 本家は `[display]` の LCD か別の KlipperScreen。ここはタッチ画面（CYD、CoreS3、JC3248W535）と AtomS3R の画面、起動画面 |
| | WiFi の設定ページ、アクセスポイント | × | ○ | 本家は Linux の設定 |

**printer.cfg のセクション**

| 区分 | セクション |
| --- | --- |
| 使える | `[include]`、`[mcu]`、`[printer]`（`corexy`・`cartesian`・`corexz`・`hybrid_corexy`）、`[stepper_x/y/z]`、`[tmc2209 …]`（UART、センサレス原点復帰の `diag_pin` 含む）・`[tmc2208 …]`、`[homing_override]`、`[input_shaper]`、`[firmware_retraction]`、`[exclude_object]`、`[extruder]`、`[heater_bed]`、`[heater_generic …]`、`[temperature_sensor …]`、`[verify_heater …]`、`[thermistor …]`、`[adc_temperature …]`、`[pwm_tool …]`・`[output_pin …]`・`[servo …]`（ペン）、`[fan]`、`[heater_fan …]`、`[gcode_macro …]`、`[virtual_sdcard]`、`[pause_resume]`、`[print_stats]` |
| 読み飛ばす | 上記以外（`[neopixel]`、`[safe_z_home]`、`[extruder1]`、`[temperature_fan]`、`[bed_mesh]` など）。起動時に「not supported yet」と警告して動き続ける |
| 無いもの | 加速度センサー（`[adxl345]` など）と共振測定、`[mcu host]`、複数の MCU |

**G-code コマンド**

| 区分 | コマンド |
| --- | --- |
| 移動 | G0、G1、G4、G28、G90、G91、G92、G20/G21、M82/M83、M400、M204、M220、M221、`SET_GCODE_OFFSET`、`SET_VELOCITY_LIMIT`、`SET_KINEMATIC_POSITION`（`[force_move]`）、G2/G3・G17/G18/G19（`[gcode_arcs]`） |
| 状態 | M114、M119、`GET_POSITION`、`QUERY_ENDSTOPS` |
| モータ・ペン・ファン | M18、M84、`SET_STEPPER_ENABLE`、`STEPPER_BUZZ`、`FORCE_MOVE`（`[force_move]`）、`SET_PIN`、`SET_SERVO`、M106、M107（`[fan]`）、`SET_TMC_CURRENT`、`SET_TMC_FIELD`、`INIT_TMC`、`DUMP_TMC` |
| ファイル実行 | M20、M21、M23〜M27、`SDCARD_PRINT_FILE`、`SDCARD_RESET_FILE`、`PAUSE`、`RESUME`、`CANCEL_PRINT`、`CLEAR_PAUSE`、`SET_PRINT_STATS_INFO` |
| マクロ | `[gcode_macro]` の命令、`SET_GCODE_VARIABLE`、`SAVE_GCODE_STATE`、`RESTORE_GCODE_STATE`、`rename_existing` |
| メッセージ・状態 | M117、M73、`SET_DISPLAY_TEXT`（`[display_status]`）、M118、`RESPOND`（`[respond]`）、`STATUS`、`HELP`、`ECHO`、M110 |
| スライサー | G10、G11、`SET_RETRACTION`、`GET_RETRACTION`（`[firmware_retraction]`）、`EXCLUDE_OBJECT`、`EXCLUDE_OBJECT_DEFINE`、`EXCLUDE_OBJECT_START`、`EXCLUDE_OBJECT_END`（`[exclude_object]`） |
| 温度 | M104、M109、M140、M190、M105、`SET_HEATER_TEMPERATURE`、`TEMPERATURE_WAIT`、`TURN_OFF_HEATERS`、`PID_CALIBRATE` |
| 非常停止・再起動 | M112、`RESTART`、`FIRMWARE_RESTART`、`SAVE_CONFIG` |
| 何もしない | 本家と同じく、ヒーターやファンが無いときの M104 S0・M140 S0・M107・M106 S0、M105、M21（それ以外の M104・M140・M106 は「Unknown command」と返す） |

**マクロ（Jinja2）**：本家は Python の Jinja2 を使いますが、ここでは必要な部分だけを C++ で実装しています。`{% if/elif/else %}`、`{% for %}`（`loop.*`）、`{% set %}`、コメント、空白制御、Python と同じ演算と文字列の書式、`printer.*`、`params`、よく使うフィルタ（`default`、`float`、`int`、`round`、`lower`、`upper`、`length`、`join`、`min`、`max` など）。マクロの定義、`{% macro %}`、`{% include %}` などは使えません。

**そのほかの違い**

- 本家は G-code ファイルを 8KB ずつ読んで行の一覧を作りますが、ここでは 1KB ずつ読んで 1 行ずつ処理します（メモリ節約）。
- CYD はメモリが少ないため、ステップの先送り・移動履歴・先読みを短くしています（計算結果は同じ。本家の値で計算したものと一致することを確認済み）。
- 本家は G-code の解析とマクロの展開に Python を使いますが、ここでは C++ です。CYD では 1 行あたり平均 7.5ms で処理します。
- ステップの生成は本家と同じく、`steppersync.c` がステッパーごとにスレッドを作って並べて計算します。ESP32 では FreeRTOS のタスク（優先度 5、コアには固定しない）になり、2 つのコアに分かれて動きます。タスクの名前はステッパーの名前です。
- Mainsail に出る Klipper のバージョンは `v0.13.0-esp32klipper` で固定です。ESP32Klipper 自体のバージョンは起動画面に出します。
- API の JSON の文字列に UTF-8 として正しくないバイトがあると、U+FFFD に置き換えます（WebSocket では正しくない UTF-8 があるとブラウザが接続を切るため）。

### 未対応

- Input Shaper の共振測定（`TEST_RESONANCES`、`SHAPER_CALIBRATE`）。`[input_shaper]` に値を書けば使える
- TMC の位相オフセットの追跡、StallGuard の連続取得
- 描画中のプレビュー、日本語表示
- 3D プリンタの機能の一部（プローブ、ベッドメッシュなど）。対応の計画は `docs/design.md` の第 14 章

## 使い方

### 用意するもの

- ESP-IDF v5.4.2（`. ~/esp/esp-idf-v5.4.2/export.sh`）
- Klipper 本家のソース：`git clone --depth 1 https://github.com/Klipper3d/klipper.git third_party/klipper`
- ESP32-S3 のボードのみ：Mainsail のリリース zip を `build/mainsail` に展開しておく

### ビルド済みファームを書き込む（AtomS3R）

AtomS3R 用は、Mac か Windows があれば、ビルドせずに書き込めます。ESP-IDF は要りません。ほかのボードは次の節の手順でビルドします。

#### 1. ファイルをダウンロードする

[Releases（v1.2.0）](https://github.com/pokibon3/ESP32Klipper/releases/tag/v1.2.0) の「Assets」から、どちらかを「ダウンロード」フォルダに保存します。

| ファイル | 用途 |
| --- | --- |
| `esp32klipper-v1.2.0-atoms3r-full.bin` | **初回用**。ファーム、Mainsail、printer.cfg、G-code の例を全部含む。**本体の WiFi 設定とファイルは消える** |
| `esp32klipper-v1.2.0-atoms3r-app.bin` | **更新用**。ファームだけ。本体の設定とファイルは残る（すでに AtomS3R 版の ESP32Klipper が入っている本体に使う） |

#### 2. 環境を用意する（最初の 1 回だけ）

必要なのは Python と、書き込みツールの [esptool](https://github.com/espressif/esptool) だけです。

**Mac**（ターミナル）

```sh
xcode-select --install      # Python 3 が入る。「already installed」と出たらそのまま次へ
python3 -m venv ~/esptool   # esptool 専用の環境を作る
~/esptool/bin/python -m pip install esptool
```

`xcode-select` で画面が出たら、インストールが終わってから次の行に進みます。

**Windows 10 / 11**（PowerShell）

```powershell
winget install Python.Python.3.13
```

終わったら PowerShell を開き直して、次を実行します。

```powershell
py -m pip install esptool
```

`winget` が使えないときは [python.org](https://www.python.org/downloads/windows/) のインストーラで Python を入れます。USB のドライバは Windows に入っているものを使うので、追加のインストールは要りません。

#### 3. ポートを調べる

AtomS3R を USB ケーブル（充電専用でないもの）でつなぎます。

- **Mac**：`ls /dev/cu.usbmodem*` で出た名前
- **Windows**：デバイスマネージャーの「ポート (COM と LPT)」にある「USB シリアル デバイス (COM3)」などの番号

複数あるときは、抜き差しして増減するものが AtomS3R です。

#### 4. 書き込む

`/dev/cu.usbmodemXXXX` と `COM3` は、調べたポートに置き換えます。

**Mac**

```sh
cd ~/Downloads
# 初回
~/esptool/bin/python -m esptool --chip esp32s3 -p /dev/cu.usbmodemXXXX write_flash 0x0 esp32klipper-v1.2.0-atoms3r-full.bin
# 更新
~/esptool/bin/python -m esptool --chip esp32s3 -p /dev/cu.usbmodemXXXX write_flash 0x10000 esp32klipper-v1.2.0-atoms3r-app.bin
```

**Windows**

```powershell
cd ~\Downloads
# 初回
py -m esptool --chip esp32s3 -p COM3 write_flash 0x0 esp32klipper-v1.2.0-atoms3r-full.bin
# 更新
py -m esptool --chip esp32s3 -p COM3 write_flash 0x10000 esp32klipper-v1.2.0-atoms3r-app.bin
```

初回用と更新用では、書き込む位置（`0x0` と `0x10000`）が違います。`Hash of data verified.` と出れば成功です。

- **つながらないとき**：AtomS3R のリセットボタンを、中の緑の LED が光るまで 2 秒ほど長押ししてから離し（書き込みモード）、もう一度実行します。ポートの名前が変わることがあるので、3 をやり直します
- **画面が変わらないとき**：書き込みの後、リセットボタンを 1 回押します

#### 5. 書き込んだ後

初回は、書き込んだ後に画面の QR コードから WiFi を設定します（下の「WiFi の設定」）。入っている printer.cfg は `config/atoms3r_printer.cfg` です。動かす前に、可動範囲、`rotation_distance`、モータ電流などを自分の機械に合わせて直してください。

- 印刷ボタン（G7・G8）の初期設定は `card_opt.gcode` と `pochitron2_card.gcode` で、どちらも初回用に入っています（元のファイルは [pochitron2](https://github.com/pokibon3/pochitron2) の `gcodes/`）。更新用では本体の printer.cfg とファイルが残ります
- 初回用を書き込むと、本体のアクセスポイントのパスワードも変わります。前につないだスマホやリモコンは、新しいパスワードでつなぎ直してください

### ビルドと書き込み

最初に内蔵ストレージの中身（Mainsail、printer.cfg、G-code）を作ります。`PLOTTER_FLASH_FS=1` を付けて書き込むと、ファームと一緒に書き込みます（本体のファイルは置き換わります）。2 回目からは `app-flash` でファームだけ書き込みます。

```sh
. ~/esp/esp-idf-v5.4.2/export.sh

# CoreS3
python3 tools/make_plotter_fs.py --config <printer.cfg>
cd apps/plotter
idf.py -B ../../build/plotter_s3 set-target esp32s3
idf.py -B ../../build/plotter_s3 menuconfig       # Plotter → WiFi SSID / password（後から画面でも設定できる）
PLOTTER_FLASH_FS=1 idf.py -B ../../build/plotter_s3 -p /dev/cu.usbmodemXXXX flash

# JC3248W535（ボードの設定 sdkconfig.jc3248 を足す。ストレージの作り方は CoreS3 と同じ）
cd apps/plotter
idf.py -B ../../build/plotter_jc3248 -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.jc3248" set-target esp32s3
idf.py -B ../../build/plotter_jc3248 menuconfig   # WiFi
PLOTTER_FLASH_FS=1 idf.py -B ../../build/plotter_jc3248 -p /dev/cu.usbmodemXXXX flash

# ESP32-S3-LCD2.8（自作の ESP32_LCD ボード＋MSP2807。ボードの設定 sdkconfig.lcd28 を足す）
python3 tools/make_plotter_fs.py --config config/lcd28_printer.cfg
cd apps/plotter
idf.py -B ../../build/plotter_lcd28 -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.lcd28" set-target esp32s3
idf.py -B ../../build/plotter_lcd28 menuconfig    # WiFi
PLOTTER_FLASH_FS=1 idf.py -B ../../build/plotter_lcd28 -p /dev/cu.usbmodemXXXX flash

# AtomS3R（Flash 8MB 用）。ボタンで印刷するファイルの既定（akbrobot_card.gcode と square.gcode）はストレージに入る。
# ほかの G-code（pochitron2 のリポジトリの gcodes/ にある名刺など）は --gcode で入れるか、後で Mainsail からアップロードする
python3 tools/make_plotter_fs.py --config <printer.cfg> --gcode <pochitron2>/gcodes/card_opt.gcode --gcode <pochitron2>/gcodes/card_opt_mama.gcode
cd apps/plotter
idf.py -B ../../build/plotter_atoms3r -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.atoms3r" set-target esp32s3
idf.py -B ../../build/plotter_atoms3r menuconfig  # WiFi、ボタンのファイル
PLOTTER_FLASH_FS=1 idf.py -B ../../build/plotter_atoms3r -p /dev/cu.usbmodemXXXX flash

# CYD
python3 tools/make_plotter_fs.py --no-www --config <printer.cfg> --out build/plotter_fs_cyd
cd apps/plotter
idf.py -B ../../build/plotter_cyd set-target esp32
PLOTTER_FLASH_FS=1 idf.py -B ../../build/plotter_cyd -p /dev/cu.usbserial-XXXX flash
```

`PLOTTER_FLASH_FS` は `set-target`（初回の構成）のときに読まれます。ビルド用のフォルダを作った後で付ける場合は `PLOTTER_FLASH_FS=1 idf.py -B <フォルダ> reconfigure` をしてから書き込みます。

Mainsail の横に Web ページ（pochitron2 の描画アプリ `penplot.html` など）を足すときは、ストレージを書き込み直さずに、アップロードの `root=www` で置けます。ほかのファイルは変わりません。置いたページは `http://<IP>/<名前>` で開きます。

```sh
curl -F "root=www" -F "file=@penplot.html" http://<IP>/server/files/upload
```

ストレージごと書き込むと、あとから置いたページは消えます。はじめから入れておくには、イメージを作るときに `--page` で指定します（複数可）。

```sh
python3 tools/make_plotter_fs.py --config <printer.cfg> --page <PenPlotterApp>/web/pochitron2/penplot.html
```

menuconfig の `Plotter` で主に設定するもの：WiFi（ESP32-S3 のボード）、MCU のポート（空なら printer.cfg の `[mcu] serial`）、起動時に自動で印刷するファイル、AtomS3R のボタンで印刷するファイル。ボードごとの設定は次のメニューにあります。

| メニュー | 内容 |
| --- | --- |
| `CYD board (ESP32-2432S028R)` | 画面の種類（ILI9341 / ST7789）、向き、タッチの補正 |
| `Guition JC3248W535 board` | 画面の向き（90° / 270°）、色の反転 |
| `ESP32-S3-LCD2.8 board` | 上下反転、色、SPI の速さ、タッチの補正 |
| `M5Stack AtomS3R board` | 画面の種類（自動 / ST7735S / GC9107。製造時期で違い、自動は ID で見分ける）、上下反転、明るさ、長押しの時間 |

### SKR Pico のファーム

SKR Pico には Klipper 本家の MCU ファームを無改造で書き込みます。ビルド済みの `klipper.uf2` を [Releases](https://github.com/pokibon3/ESP32Klipper/releases/tag/skr-pico-klipper-29d4ec2) に置いてあります（UART0 の GPIO1/GPIO0、250000 baud、ブートローダなし）。

1. 12V の電源を切った状態で、SKR Pico の USB Power ピン（USB-C の横、2 ピン）と BOOT ピン（2 ピン）にジャンパを挿す。USB Power のジャンパが無いと、USB から SKR Pico に電源が入らない
2. USB-C を PC につなぎ、Reset ボタンを押す（書き込みモードで起動する）
3. PC に現れる `RPI-RP2` ドライブ（Mac は Finder、Windows はエクスプローラー）へ `klipper.uf2` をコピーする。SKR Pico は自動で再起動し、BOOT のジャンパが挿さったままなので、ドライブはいったん消えてからまた現れる。また現れれば書き込みは終わり
4. USB ケーブルを抜き、BOOT と USB Power のジャンパを外す

ピンとボタンの位置は、BIGTREETECH の SKR Pico の説明書（BTT SKR Pico V1.0 Instruction Manual）の「Firmware update method」の写真にあります。

PC とは USB でつなぎます。Mac も Windows も、追加のソフトやドライバは要りません。

自分でビルドするときの設定は [docs/design.md](docs/design.md) の「MCU ファームウェア（SKR Pico）」にあります。

### printer.cfg

`config/skr_pico_corexy_penplotter.cfg` が SKR Pico + CoreXY ペンプロッタの例です。`[mcu] serial` は `uart:<UART 番号>:<TX の GPIO>:<RX の GPIO>` で書きます（例：CYD は `uart:2:27:22`）。

### SD カード

| 置き場所 | 内容 |
| --- | --- |
| カードの一番上の `printer.cfg` | 内蔵の printer.cfg の代わりに使う |
| `/gcodes`（無ければ一番上） | 印刷する G-code |

カードが無ければ内蔵ストレージを使います。CoreS3、JC3248W535、ESP32-S3-LCD2.8 では Mainsail からのアップロードと設定の編集もカードに入ります。AtomS3R にはカードが無いので、いつも内蔵ストレージ（約 5.7MB。Mainsail が約 2.8MB を使い、残りが G-code と設定）を使います。

### WiFi の設定（ESP32-S3 のボード）

接続先は本体に保存されます。保存した接続先が無ければ menuconfig の値を使います。

**スマホで設定（QR コード）**

1. WiFi につながらないと、本体が設定用アクセスポイント `ESP32Klipper-XXXX` を開き、画面に QR コードを出す（CoreS3、JC3248W535、ESP32-S3-LCD2.8 は自動で開くページ、AtomS3R は顔の代わり）
2. スマホのカメラで QR コードを読むと、そのアクセスポイントにつながる
3. つながると設定ページ（`http://192.168.4.1/wifi`）が自動で開く（キャプティブポータル、iPhone で確認）。開かないときは画面が 2 つ目の QR コード（設定ページの URL）に変わるので、それを読む
4. 一覧から WiFi を選んでパスワードを入れる。つながると 1 分後にアクセスポイントは閉じる（開いたままにもできる。下記）

起動時は、まず保存した WiFi を数秒探します。見つからなければ（本体を持ち出したとき）、次の起動までアクセスポイントモードと同じ動き（下記）になります。保存はしないので、家に戻って起動すればまた家の WiFi につながります。

設定用アクセスポイントは、保存した WiFi が無いとき（すぐ）、起動から 20 秒つながらないとき、動作中に 10 回続けて失敗したときに出ます。開いている間も保存した WiFi へは 30 秒ごとにつなぎ直しを試します。前につながったチャンネルを覚えていて、アクセスポイントにスマホがいる間はそのチャンネルだけを探すので、つなぎ直しでスマホが切れません。WiFi につながった後の QR コードは Mainsail の URL です。

**ほかの方法**

| 方法 | 手順 |
| --- | --- |
| 画面（CoreS3、JC3248W535、ESP32-S3-LCD2.8） | System → WiFi → 一覧から選び、画面のキーボードでパスワードを入力。**QR** ボタンで QR コードのページ |
| ブラウザ（接続中） | `http://<IP>/wifi` |

**WiFi 設定のリセット**

- 画面（AtomS3R はボタンを兼ねた画面）を押したまま電源を入れ、そのまま押し続ける。赤いバーが伸び、5 秒で保存した WiFi を消して設定用アクセスポイントが開く。途中で離せば何も変わらない
- 電源を入れてから画面が出るまで 1 秒ほどかかるので、合わせて 6 秒以上押す。AtomS3R を Grove で MCU とつないでいるとそちらから電源が来るので、Grove も外して電源を切ってから行う
- 画面からは System → WiFi → 一覧の一番下の **Forget saved WiFi**
- 消した後は menuconfig の WiFi も使わない（次に設定するまで設定用アクセスポイント）

**アクセスポイントを開いたままにする**：家の WiFi につながった後もアクセスポイントを閉じず、ルーター経由（`http://<IP>/`）とアクセスポイント経由（`http://192.168.4.1/`）の両方で Mainsail を使えます。スマホやリモコン（下記）を本体に直接つなぐときに使います。

- 切り替え：`/wifi` ページの **Keep this access point open**（戻すときは **Close this access point after joining**）。再起動しても保たれる
- 既定値は menuconfig の `Keep the access point open after joining`（`PLOTTER_AP_KEEP_OPEN`）。ページで選んだほうが優先
- アクセスポイントの名前は menuconfig の `Access point name`（`PLOTTER_AP_NAME`）で変えられる（空なら `ESP32Klipper-XXXX`）
- 家の WiFi につながった後は、設定ページは自動で開かない（キャプティブポータルは設定前だけ）
- アクセスポイントのチャンネルは家の WiFi と同じになる

**リモコン**：本体のアクセスポイント（名前 `pochitron2`、`http://192.168.4.1`）につないで本体を操作するリモコン（M5StickS3、JC3248W535、ESP32-2432S032C）は、別のリポジトリ [ESP32KlipperRemocon](https://github.com/pokibon3/ESP32KlipperRemocon) に移しました。JC3248W535 と ESP32-2432S032C のリモコンは、このリポジトリのタッチ画面（`components/ui`）とボードの部品（`components/jc3248_board`、`components/cyd_board`）をサブモジュールとして使います。本体側は上のとおり名前を合わせてアクセスポイントを開いたままにします。

ビルド済みファームでは、アクセスポイントの名前が `ESP32Klipper-XXXX` で、WiFi につながると閉じるので、リモコンは最初は本体を見つけられません。次のようにつなぎます。

1. `http://<IP>/wifi` を開き、「Keep this access point open」を押す
2. 同じページを開き直し、「AP 名前 / pass パスワード」を確かめる
3. タッチ画面のリモコンの System → WiFi でその名前を選び、パスワードを入れる（保存される）

M5StickS3 のリモコンは名前が `pochitron2` に固定なので、本体を menuconfig の `PLOTTER_AP_NAME="pochitron2"` でビルドするか、リモコンのプログラムの名前を直します。

**アクセスポイントモード**：本体が自分の WiFi（`ESP32Klipper-XXXX`）になり、ルーターなしでスマホや PC をつないで `http://192.168.4.1/` で Mainsail を使えます。

- 切り替え：System → WiFi の **AP mode**（戻すときは **Use WiFi**）、または `/wifi` ページの「Use as access point」（AtomS3R はこちらだけ）。再起動しても保たれる
- パスワード：本体ごとに 8 文字を自動で作り、WiFi 画面と System タブに表示（menuconfig の `Setup access point password` で固定もできる）
- 同時に 4 台までつなげる
- スマホが「インターネットなし」で離れる場合は「このまま接続」を選ぶ

### SKR Pico なしで試す（仮想 MCU）

Klipper 本家の MCU コードを Mac 上で動かす「仮想 MCU」を相手に、印刷まで試せます。MCU との通信は本体の USB を共用し、Mac の `tools/sim_bridge.py` が仮想 MCU に中継します。

1. 準備：`python3 tools/sim_mcu/build.py`（pyserial が要る。ESP-IDF の Python 環境には入っている）
2. 仮想 MCU 用にビルドする。`sdkconfig.sim` は MCU のポートを USB にし、起動後に `square.gcode` を自動で印刷し、原点復帰の DIAG を仮想 MCU に入れさせる
   ```sh
   cd apps/plotter
   idf.py -B ../../build/plotter_s3_sim -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.sim" set-target esp32s3
   idf.py -B ../../build/plotter_s3_sim menuconfig      # WiFi
   PLOTTER_FLASH_FS=1 idf.py -B ../../build/plotter_s3_sim -p /dev/cu.usbmodemXXXX flash
   cd ../..
   ```
   CYD は `build/plotter_cyd_sim`、`set-target esp32` で同じようにします。JC3248W535、ESP32-S3-LCD2.8、AtomS3R はボードの設定の後に足します（例：`SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.atoms3r;sdkconfig.sim"`）。
3. 中継を起動する（本体をリセットしてからつなぐ）
   ```sh
   python3 tools/sim_bridge.py /dev/cu.usbmodemXXXX --log build/plotter_s3_result.txt --timeout 7200 --trace build/sim_trace.bin
   ```
   - `--timeout` 秒で終わる（既定 600 秒）。`--trace` は描いた内容の記録
   - 本体が再起動すると（画面の Restart も）中継は終わるので、起動し直す
   - 起動時のログは `--log` のファイルに入る。つながった後のログは `http://<IP>/server/files/klippy.log`（ESP32-S3 のボード）
4. 使う：Mainsail（`http://<IP>/`）や画面から印刷する。curl でも送れる
   ```sh
   curl -F "file=@gcodes/square.gcode" http://<IP>/server/files/upload
   curl -X POST "http://<IP>/printer/print/start?filename=square.gcode"
   ```

### 描いた内容を見る（`tools/plot_view.py`）

仮想 MCU の記録（`--trace`）から、ペンを下ろした線を復元します。printer.cfg からステップのピン、`rotation_distance`、キネマティクス、ペンのピンを読みます。Python の標準ライブラリだけで動きます。

```sh
# ブラウザでリアルタイムに見る → http://localhost:8770/
python3 tools/plot_view.py build/sim_trace.bin --cfg <printer.cfg> --serve 8770
# PNG と SVG にする
python3 tools/plot_view.py build/sim_trace.bin --cfg <printer.cfg> --png build/plot.png --svg build/plot.svg
```

- 用紙の範囲、ペンを下ろした線、ヘッドの位置（赤 = ペンが下）を 0.2 秒ごとに更新します
- Clear ボタンでそれまでの線を消します。中継を起動し直すと最初から描き直します
- 原点復帰のたびに、その軸を `position_endstop` に合わせます

## ソースの構成

| パス | 内容 |
| --- | --- |
| `apps/plotter/` | プロッタのファーム（全ボード） |
| `components/klippy/` | printer.cfg、G-code、キネマティクス、TMC2209、原点復帰、マクロ、SD 実行 |
| `components/klippy_lite/` | `toolhead.py` と `motion_queuing.py` の C++ 移植 |
| `components/chelper/` | 本家の chelper（C）を ESP-IDF と Mac でビルドする層 |
| `components/mcu_link/` | MCU との通信（本家の `serialqueue.c` + C++ 移植） |
| `components/moonraker/` | Moonraker 互換 API |
| `components/ui/` | タッチ画面の UI と AtomS3R の小さい画面（LVGL 8.4） |
| `components/cyd_board/`、`components/cores3_board/`、`components/jc3248_board/`、`components/lcd28_board/`、`components/atoms3r_board/` | 各ボードの画面・タッチ・ボタン・SD |
| `config/` | printer.cfg の例（SKR Pico + CoreXY、Fraxinus0pen ペンプロッタ） |
| `gcodes/` | G-code の例（`square`、`circle_test`、`spiral_20mm`、`akbrobot_card`。ストレージに入れる例はこの中から）。pochitron2 用の G-code（名刺、クリスマスカード、3DBenchy など）と、それを作るスクリプトは [pochitron2](https://github.com/pokibon3/pochitron2) の `gcodes/`、`tools/card/` |
| `tools/` | 仮想 MCU、中継、描画ビューア、ストレージ作成 |
| `host/` | 同じコードの Mac 版（試験用） |

## ライセンス

GPLv3（Klipper のコードを含むため）。
