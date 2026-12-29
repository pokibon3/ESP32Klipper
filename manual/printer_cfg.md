# ESP32Klipper printer.cfg 解説

ESP32Klipper（ESP32 で動く Klipper ホスト）の printer.cfg の書き方をまとめた資料です。本家 Klipper の printer.cfg との違い、使えないもの、制限を中心に説明します。

- 対象：ESP32Klipper のプロッタ用ファーム（`apps/plotter`）。AtomS3R、CoreS3、CYD、JC3248W535、ESP32-S3-LCD2.8 のどれにも当てはまります
- MCU：SKR Pico など、本家 Klipper のファームを書いたボード（MCU 側は本家のまま）
- 記載の基準：2026 年 12 月 17 日時点のソース（`components/klippy/`）

## 1. 概要

ESP32Klipper は、Raspberry Pi で動く Klipper のホスト（klippy）を C++ に移植し、ESP32 の上で動かすものです。printer.cfg の書式とオプション名は本家と同じで、ペンプロッタに必要な範囲の機能を移植しています。

本家との一番大きな違いは、**移植していないセクションやオプションがあってもエラーにならず、警告を出して読み飛ばす**ことです。本家の printer.cfg（ヒーターや押し出し機の設定を含むもの）もそのまま読めますが、書いた設定が効いているとは限りません。起動ログの警告を必ず確認してください（[7 章](#7-警告とエラーの確かめ方)）。

## 2. ファイルの置き場所

| 場所 | 内容 |
| --- | --- |
| `/data/config/printer.cfg` | 内蔵ストレージ（FAT）。通常はここを読みます |
| SD カードの一番上の `printer.cfg` | SD カードのあるボード（microSD：CYD、CoreS3、JC3248W535、標準サイズの SD：ESP32-S3-LCD2.8）で、カードにこのファイルがあれば内蔵のものの代わりに使います |
| ファームに組み込みの見本 | どちらにも無いときは `config/skr_pico_corexy_penplotter.cfg` の内容を使い、`/data/config/printer.cfg` に書き出します |

- Mainsail の設定エディタ（`config` ルート）で直接編集できます。保存したら `FIRMWARE_RESTART` か `RESTART` で読み直します
- HTTP でも読み書きできます：`/server/files/config/printer.cfg`（取得）、`/server/files/upload`（`root=config` で送信）
- 書き込みイメージを作るときは `tools/make_plotter_fs.py --config <ファイル>` で入れるファイルを選びます

リポジトリの例は `config/` にあります。

| ファイル | 内容 |
| --- | --- |
| `skr_pico_corexy_penplotter.cfg` | 標準の設定（SKR Pico + CoreXY、ソレノイドのペン。pochitron2 で調整済み。G7・G8 の印刷ボタンの割り当て付き）。ファームの見本。`serial` は AtomS3R 用 |
| `atoms3r_printer.cfg` | AtomS3R 用。標準の設定と同じ内容 |
| `lcd28_printer.cfg` | ESP32-S3-LCD2.8 用。標準の設定と同じ内容で、`serial` が Grove J5 |
| `atoms3r_printer_device.cfg` | 以前 AtomS3R 本体で使っていた設定の写し（2026-12-20） |
| `fraxinus0pen_penplotter.cfg` | 元にした機体 Fraxinus0pen の本家 Klipper 用の設定 |

## 3. 書式（本家と同じところ・違うところ）

本家と同じ：

- INI 形式。`[セクション]` の下に `オプション: 値`（`=` でも可）
- オプション名は大文字小文字を区別しません（`driver_SGTHRS` と `driver_sgthrs` は同じ）
- `#` と `;` で始まる行はコメント。値の後ろのコメントは、直前に空白があれば取り除きます
- 字下げした行は前の値の続き（`gcode:` の複数行など）
- 同じセクションが2回出てきたら1つにまとめ、後の値で上書きします
- 末尾の `#*# <---- SAVE_CONFIG ---->` ブロックを読み、中の値は本文より優先します（例：`[input_shaper]` の値）

違うところ：

| 項目 | 本家 | ESP32Klipper |
| --- | --- | --- |
| `[include ファイル名]` | 使える | **使えません**。読み込みエラーになります。1つのファイルにまとめてください |
| 知らないセクション | エラーで停止 | 警告して読み飛ばす |
| 対応セクションの知らないオプション | エラーで停止 | 警告して読み飛ばす |
| `SAVE_CONFIG` コマンド | 使える | ありません。`#*#` ブロックは読むだけで、書き換えは手で行います |

## 4. 使えるセクション

### 4.1 一覧

| セクション | 状況 | 補足 |
| --- | --- | --- |
| `[mcu]` | 対応 | `serial` の書き方が本家と違います（4.2） |
| `[printer]` | 対応 | `kinematics` は `corexy`・`cartesian`・`corexz`・`hybrid_corexy` |
| `[stepper_x]` `[stepper_y]` `[stepper_z]` | 対応 | 3つとも必須 |
| `[tmc2209 stepper_*]` | 対応 | UART（ソフトウェア）接続。センサレス原点復帰も可 |
| `[tmc2208 stepper_*]` | 対応 | UART（ソフトウェア）接続。センサレス原点復帰は無い（本家と同じ） |
| `[output_pin 名前]` | 対応 | ソフトウェア PWM として動かします |
| `[pwm_tool 名前]` | 対応 | ペンのソレノイドに使います |
| `[gcode_macro 名前]` | 対応 | Jinja2 は一部だけ（6 章） |
| `[homing_override]` | 対応 | |
| `[input_shaper]` | 対応 | 共振の測定は無い |
| `[virtual_sdcard]` | 対応 | `path` は無視（保存先はボードで決まる） |
| `[pause_resume]` | 対応 | |
| `[print_stats]` | 対応 | オプションなし |
| `[display_status]` | 対応 | M117・M73・`SET_DISPLAY_TEXT` |
| `[respond]` | 対応 | M118・`RESPOND` |
| `[idle_timeout]` | 対応 | 本家と同じく、書かなくても有効（既定 600 秒で `M84`）。`SET_IDLE_TIMEOUT` |
| `[delayed_gcode 名前]` | 対応 | `UPDATE_DELAYED_GCODE` |
| `[gcode_arcs]` | 対応 | G2・G3（G17・G18・G19） |
| `[fan]` | 対応 | M106・M107。回転数（`tachometer_pin`）は使えません |
| `[servo 名前]` | 対応 | `SET_SERVO` |
| `[force_move]` | 対応 | `enable_force_move: True` で `FORCE_MOVE`・`SET_KINEMATIC_POSITION`（本家と同じ） |
| `[duplicate_pin_override]` | 対応 | `pins` に書いたピンは何か所でも使える |
| `[extruder]` | 一部 | 押出機の動きとプレッシャーアドバンス（4.11）。ヒーターはまだ無い |
| 上記以外 | 未対応 | 警告して読み飛ばします（8 章） |

### 4.2 `[mcu]`

| オプション | 説明 |
| --- | --- |
| `serial` | MCU とつなぐポート。**ESP32 の書き方**：`uart:<UART番号>:<TX の GPIO>:<RX の GPIO>`、または `usbjtag`（ESP32-S3 の USB。仮想 MCU の試験用） |
| `baud` | 既定 250000。MCU 側のファームと合わせます |
| `restart_method` | 読みますが使いません |

`serial` の例：

```ini
[mcu]
serial: uart:1:2:1      # AtomS3R: Grove、UART1 TX=G2、RX=G1
#serial: uart:1:15:16   # ESP32-S3-LCD2.8: Grove J5、UART1 TX=IO15、RX=IO16
#serial: uart:2:27:22   # CYD: UART2 TX=GPIO27、RX=GPIO22
#serial: uart:1:17:18   # CoreS3: Port C、UART1 TX=GPIO17、RX=GPIO18
```

- 本家の `/dev/serial/by-id/...` や `canbus_uuid` は使えません
- `serial` の後ろのコメントは取り除いて読みます
- MCU は1つだけです。`[mcu 名前]`（2台目の MCU、`[mcu host]` など）は使えません。ステッパーのピンは `[mcu]` のピンでなければなりません

### 4.3 `[printer]`

| オプション | 既定 | 説明 |
| --- | --- | --- |
| `kinematics` | （必須） | `corexy`・`cartesian`・`corexz`・`hybrid_corexy`（`[dual_carriage]` は使えません） |
| `max_velocity` | （必須） | mm/s |
| `max_accel` | （必須） | mm/s² |
| `minimum_cruise_ratio` | 0.5 | |
| `square_corner_velocity` | 5 | mm/s |
| `max_z_velocity` | max_velocity | |
| `max_z_accel` | max_accel | |

`max_velocity` は ESP32 の処理能力で上限が決まります（[9 章](#9-制限事項)）。

### 4.4 `[stepper_x]` `[stepper_y]` `[stepper_z]`

使えるオプション：`step_pin` `dir_pin` `enable_pin` `microsteps` `rotation_distance` `full_steps_per_rotation` `step_pulse_duration` `endstop_pin` `position_endstop` `position_min` `position_max` `homing_speed` `second_homing_speed` `homing_retract_speed` `homing_retract_dist` `homing_positive_dir`

- 既定値と範囲の確認は本家と同じです
- `gear_ratio`（`80:20, 3:1` のような書き方）も本家と同じに使えます
- 3軸とも `endstop_pin` が必須です（本家と同じ）。Z を使わない機体でも `[stepper_z]` が要ります
- `endstop_pin` には実際のピン（`^!gpio25` など）か、TMC2209 の仮想エンドストップ（`tmc2209_stepper_x:virtual_endstop`）を書けます
- 本家の `[stepper_x1]` のような同じ軸の2台目のモーターは使えません
- 同じピンを2か所に書くと、本家と同じく `pin ... used multiple times in config` のエラーになります。共有できるのは、ステッパーの `enable_pin` と TMC の `uart_pin`・`tx_pin` です（本家と同じ）。ほかに共有したいピンは `[duplicate_pin_override]` の `pins` に書きます

### 4.5 `[tmc2209 stepper_*]`

使えるオプション：`uart_pin` `tx_pin` `uart_address` `run_current` `hold_current` `sense_resistor` `interpolate` `stealthchop_threshold` `coolstep_threshold` `diag_pin`、レジスタの値 `driver_*`（`driver_TOFF` `driver_HSTRT` `driver_HEND` `driver_TBL` `driver_SEMIN` `driver_SEUP` `driver_SEMAX` `driver_SEDN` `driver_SEIMIN` `driver_IHOLDDELAY` `driver_PWM_OFS` `driver_PWM_GRAD` `driver_PWM_FREQ` `driver_PWM_AUTOSCALE` `driver_PWM_AUTOGRAD` `driver_FREEWHEEL` `driver_PWM_REG` `driver_PWM_LIM` `driver_TPOWERDOWN` `driver_SGTHRS` `driver_MULTISTEP_FILT`）

- レジスタの値の計算は本家と同じです（実機のレジスタで一致を確認済み）
- 複数のドライバーで同じ `uart_pin` を共有し、`uart_address` で分けられます
- `select_pins`（アナログスイッチでの切り替え）は使えません
- TMC2208 は `[tmc2208 stepper_*]` に書きます。オプションは TMC2209 から `uart_address`（1台ごとに別の UART）、`diag_pin`、`coolstep_threshold`、`driver_SGTHRS`、`driver_SE*` を除いたものです（本家と同じ）。仮想エンドストップはありません
- TMC2209・TMC2208 以外のドライバー（`[tmc2130]` `[tmc5160]` など）は使えません
- センサレス原点復帰：`diag_pin` を書き、`endstop_pin: tmc2209_stepper_x:virtual_endstop` にします。感度は `driver_SGTHRS` で、機体ごとに調整が必要です

### 4.6 `[output_pin 名前]` と `[pwm_tool 名前]`

使えるオプション：`pin` `value` `shutdown_value` `cycle_time` `scale` `hardware_pwm`、`[pwm_tool]` は `maximum_mcu_duration`、`[output_pin]` は `pwm`

- どちらも MCU のソフトウェア PWM（`queue_digital_out`）で動かします。オン・オフに使うなら本家と同じに動きます
- `hardware_pwm: True` で MCU のハードウェア PWM を使います（本家と同じ。使えるピンは MCU によります）
- `shutdown_value` は、ソフトウェア PWM では 0 か 1 だけです（本家と同じ）
- `[pwm_tool]` の `maximum_mcu_duration` を書くと、値が `shutdown_value` と違う間はその時間ごとに MCU へ送り直します（本家と同じ。途切れると MCU が止まります）
- 値は `SET_PIN PIN=名前 VALUE=値` で変えます。動きの順番に合わせて切り替わります（本家と同じ）
- 画面や Mainsail は、最初に書かれたピンをペンとして表示します。ペンのピンを一番先に書いてください

### 4.7 `[input_shaper]`

`shaper_type` `shaper_type_x` `shaper_type_y` `shaper_type_z` `shaper_freq_x` `shaper_freq_y` `shaper_freq_z` `damping_ratio_x` `damping_ratio_y` `damping_ratio_z`

- 形は本家と同じく `zv` `mzv` `zvd` `ei` `2hump_ei` `3hump_ei` です。`mzv(n=4,t=1.2)` や `ei(v_tol=0.08)` のような引数も使えます
- `damping_ratio` の上限は形ごとに本家と同じです（`ei` は 0.4、`2hump_ei` は 0.3、`3hump_ei` は 0.2、ほかは 0.99）
- `SET_INPUT_SHAPER` で、印刷中でも形・周波数・減衰比を変えられます。`SET_INPUT_SHAPER SHAPER_FREQ_X=0 SHAPER_FREQ_Y=0` で切れます。引数なしなら今の値を表示します。変えた値は再起動で printer.cfg の値に戻ります（本家と同じ）
- `[input_shaper]` があれば、周波数が 0 でもステッパーにシェーパーを付けます（本家と同じ。後から `SET_INPUT_SHAPER` で入れられるように）。`[input_shaper]` が無いときは `SET_INPUT_SHAPER` もありません
- `SHAPER_CALIBRATE` など共振の測定はできません（加速度センサーに未対応）
- 本家の `SAVE_CONFIG` で書かれた `#*#` ブロックの値はそのまま使えます

### 4.8 `[gcode_macro 名前]`

`gcode` `variable_*` `rename_existing` `description`

- `rename_existing` で `PAUSE` `RESUME` `CANCEL_PRINT` などの組み込みコマンドを置き換えられます（本家と同じ）
- `description` は読みますが使いません
- マクロが自分自身を呼ぶとエラーになります（本家と同じ）
- 変数は `SET_GCODE_VARIABLE MACRO=名前 VARIABLE=変数 VALUE=値` で変えられます
- Jinja2 で使える範囲は 6 章を見てください

### 4.9 `[homing_override]`

`gcode` `axes` `set_position_x` `set_position_y` `set_position_z` は本家と同じに動きます。

### 4.10 `[virtual_sdcard]` と `[pause_resume]`

- `[virtual_sdcard]`：`path` は書く必要がありますが、値は使いません。G-code の場所はボードで決まります（内蔵ストレージの `/data/gcodes`、SD カードのあるボードはカードの `/gcodes` か一番上）。`on_error_gcode` は読みますが実行しません
- `[pause_resume]`：`recover_velocity`（既定 50）

### 4.11 `[extruder]`

使えるオプション：ステッパーの `step_pin` `dir_pin` `enable_pin` `microsteps` `rotation_distance` `full_steps_per_rotation` `gear_ratio` `step_pulse_duration`、`nozzle_diameter` `filament_diameter` `max_extrude_cross_section` `max_extrude_only_velocity` `max_extrude_only_accel` `max_extrude_only_distance` `instantaneous_corner_velocity` `pressure_advance` `pressure_advance_smooth_time`

- E 軸の動き（押し出しだけの移動、引き戻し、XY と同時の押し出し）、押し出し量の上限の確認、プレッシャーアドバンスは本家と同じです（本家の `kin_extruder.c` をそのまま使います）
- ヒーターと温度センサーはまだありません。`heater_pin` `sensor_type` `sensor_pin` `control` `pid_*` `min_temp` `max_temp` `min_extrude_temp` などは「not supported」と警告して読み飛ばします。温度に関係なく押し出せるので、ヒーターを MCU に配線していても加熱はしません
- 押出機は1台だけです（`[extruder1]`、`[extruder_stepper]` はありません）
- `[tmc2209 extruder]` も書けます
- コマンド：`SET_PRESSURE_ADVANCE`、`SET_EXTRUDER_ROTATION_DISTANCE`、`SYNC_EXTRUDER_MOTION`（`MOTION_QUEUE=extruder` か空）、`ACTIVATE_EXTRUDER`

## 5. G-code コマンド

### 5.1 使えるコマンド

| 種類 | コマンド |
| --- | --- |
| 移動 | `G0` `G1` `G4` `G28` `G90` `G91` `G92` `G21` `M82` `M83` `M400`、`G2` `G3` `G17` `G18` `G19`（`[gcode_arcs]` が要る） |
| 速さ・加速度 | `M204` `M220` `SET_VELOCITY_LIMIT` |
| 位置 | `M114` `GET_POSITION` `SET_KINEMATIC_POSITION`（`[force_move]` が要る） |
| エンドストップ | `QUERY_ENDSTOPS` `M119` |
| モーター | `M18` `M84` `SET_STEPPER_ENABLE` `STEPPER_BUZZ` `FORCE_MOVE`（`[force_move]` が要る） |
| ピン | `SET_PIN` |
| Input Shaper | `SET_INPUT_SHAPER`（`[input_shaper]` が要る） |
| 押出機 | `SET_PRESSURE_ADVANCE` `SET_EXTRUDER_ROTATION_DISTANCE` `SYNC_EXTRUDER_MOTION` `ACTIVATE_EXTRUDER`（`[extruder]` が要る） |
| TMC2209 | `SET_TMC_CURRENT` `SET_TMC_FIELD` `INIT_TMC` `DUMP_TMC` |
| マクロ | `SET_GCODE_VARIABLE` `SAVE_GCODE_STATE` `RESTORE_GCODE_STATE` |
| SD 印刷 | `SDCARD_PRINT_FILE` `SDCARD_RESET_FILE` `M20` `M21` `M23` `M24` `M25` `M26` `M27` `SET_PRINT_STATS_INFO`（何もしない） |
| 一時停止 | `PAUSE` `RESUME` `CLEAR_PAUSE` `CANCEL_PRINT` |
| 非常停止・再起動 | `M112` `FIRMWARE_RESTART` `RESTART` |

### 5.2 本家と違うところ

| コマンド | 違い |
| --- | --- |
| `G20`（インチ） | エラー（本家と同じ） |
| `RESTART` | 本家はホストだけ読み直しますが、こちらはボードごと再起動し、MCU もリセットします（`FIRMWARE_RESTART` と同じ） |
| `M104` `M105` `M106` `M107` `M140` | ヒーターやファンが無いとき、本家と同じく `M104 S0` `M140 S0` `M107` `M106 S0` `M105` は何もせず、ほかは `Unknown command` と返します。`M106` `M107` は `[fan]` か、マクロで定義すればそちらを使います |
| `SAVE_CONFIG` `SHAPER_CALIBRATE` `BED_MESH_*` `PROBE` など | ありません |
| 知らないコマンド | `Unknown command:"..."` と表示し、印刷は止めずに次の行へ進みます（本家と同じ） |
| E（押し出し） | `[extruder]` が無ければ、本家と同じく `Extrude when no extruder present` のエラーになります |

`G00` `G01` `M03` `M05` のようにゼロの付いた書き方は、本家と同じくマクロで定義します（例は `config/atoms3r_printer.cfg`）。G-code の読み方（空白なしの `G1X12.3Y4.56` など）は本家と同じです。

## 6. マクロ（Jinja2）

マクロの Jinja2 は、プロッタのマクロで使う範囲を C++ で作り直したものです。本家と同じく `{ }`（中かっこ1つ）で値を埋め込みます。

使えるもの：

| 種類 | 内容 |
| --- | --- |
| 文 | `{% if %}` `{% elif %}` `{% else %}` `{% for %}`（`loop.*`、タプルの展開、`else`）、`{% set %}`、`{# コメント #}`、空白の制御 `-` |
| 式 | 数値、文字列、リスト、辞書、`None` `True` `False`、`+ - * / // % **`、文字列の `%` 書式、比較、`in` `not in`、`and` `or` `not`、三項演算、属性と添字、関数呼び出し |
| フィルタ | `default`(`d`) `float` `int` `string` `lower` `upper` `round` `abs` `length` `count` `join` `list` `min` `max` `sum` `replace` `trim` `first` `last` |
| テスト | `is defined` `undefined` `none` `number` `string` `boolean` `even` `odd` |
| メソッド | 文字列の `lower()` `upper()` `strip()` `split()` `replace()` `startswith()` `endswith()` `find()` `isdigit()`、辞書の `get()` `keys()` `values()` `items()` |
| 関数 | `range()` `action_respond_info()` `action_raise_error()` `action_emergency_stop()` |
| 参照 | `params`、`rawparams`、`printer.<オブジェクト>`、`printer["gcode_macro 名前"].変数` |

使えないもの：

- `{% macro %}` `{% include %}` `{% import %}` `{% extends %}`、`{% filter %}` `{% with %}` `{% raw %}`
- 上の表に無いフィルタやメソッド（例：`format()`、`join()` メソッド、`map`、`select`）
- `action_call_remote_method()` は何もしません

マクロの中から読める `printer` のオブジェクト：

`toolhead` `gcode_move` `print_stats` `virtual_sdcard` `pause_resume` `display_status` `idle_timeout` `motion_report` `system_stats` `stepper_enable` `webhooks` `configfile` `gcode` `output_pin 名前` `pwm_tool 名前` `fan` `servo 名前` `tmc2209 stepper_*` `gcode_macro 名前`

`extruder` `heater_bed` などは無いので、参照すると未定義（undefined）になります。

## 7. 警告とエラーの確かめ方

- **エラー**（必須のオプションが無い、値が範囲外、`[include]` など）：読み込みが止まり、画面の起動表示と起動ログに `printer.cfg error: ...` が出ます。MCU にはつなぎません
- **警告**（読み飛ばしたセクションやオプション）：起動ログに `warning: section [xxx] is not supported yet` や `warning: option [xxx] yyy is not supported` と出ます

起動ログは USB のシリアルコンソールで見られます。PSRAM のあるボード（CoreS3、AtomS3R など）では `http://<IP>/server/files/klippy.log` でも見られます。

本家用の printer.cfg を持ってきたときは、警告の一覧を見て、効いていない設定がないか確かめてください。

## 8. 未対応のセクション（主なもの）

警告を出して読み飛ばします。書いてあっても動きません。

| 分類 | セクション |
| --- | --- |
| 押し出し・温度 | `[extruder1]` `[extruder_stepper]` `[heater_bed]` `[heater_generic]` `[temperature_sensor]` `[temperature_fan]` `[verify_heater]` |
| ファン | `[heater_fan]` `[controller_fan]` `[fan_generic]` |
| プローブ・ベッド | `[probe]` `[bltouch]` `[bed_mesh]` `[safe_z_home]` `[z_tilt]` `[quad_gantry_level]` `[screws_tilt_adjust]` |
| 動きの補助 | `[firmware_retraction]` `[skew_correction]` `[endstop_phase]` `[manual_stepper]` |
| マクロの補助 | `[save_variables]` |
| 表示・LED | `[display]` `[menu]` `[neopixel]` `[led]` |
| 測定 | `[adxl345]` `[lis2dw]` `[resonance_tester]` |
| 構成 | `[mcu 名前]` `[board_pins]` `[static_digital_output]` `[include]`（これはエラー） |
| ドライバー | `[tmc2130]` `[tmc2240]` `[tmc5160]` |
| その他 | `[exclude_object]` `[filament_switch_sensor]` など、上に無いもの全部 |

## 9. 制限事項

### 9.1 速さ（ステップ生成の能力）

ESP32 はステップの計算を CPU で行うので、1秒あたりのステップ数に上限があります。ESP32-S3 で1ステップ約 15 µs かかります（AtomS3R で測定）。

- AtomS3R（CoreXY、`rotation_distance: 24`）：`microsteps: 16` だと X 方向 255 mm/s 付近で CPU が 100% になり、`Timer too close` で止まります。`microsteps: 8` なら 250 mm/s で約 53% です
- そのため `config/atoms3r_printer.cfg` は `microsteps: 8`、`max_velocity: 250` にしています
- 短い線の多い G-code はマクロの処理にも CPU を使うので、ステップ生成は 100% より十分低く抑えてください
- `Timer too close` が出たら、マイクロステップか `max_velocity` を下げます。Mainsail の速度倍率（`M220`）を上げすぎても同じことが起きます

### 9.2 メモリ

- printer.cfg の内容（特にマクロ）は RAM に置きます。大きなマクロをたくさん書くと、空きメモリが減ります
- PSRAM のあるボードでは読み込み中は PSRAM を使います。PSRAM の無いボード（CYD）は余裕が小さいので、使わないマクロは消してください

### 9.3 その他

- MCU は1台だけで、本家の Klipper ファームを書いたものを UART でつなぎます
- 軸は X Y Z の3つだけ。押し出し機はありません
- `SAVE_CONFIG` が無いので、調整した値は printer.cfg に手で書きます
- 設定を変えたら `FIRMWARE_RESTART`（または `RESTART`）でボードを再起動して読み直します
- 印刷ボタンの割り当て（AtomS3R）：ESP32Klipper 独自の約束として、`[gcode_macro _BUTTON]` の `variable_g7_file` と `variable_g8_file` に、キー（G7、G8）を1秒押したときに印刷するファイル名を書きます。本家ではただのマクロとして読まれるだけなので、同じファイルを本家で使っても害はありません

## 10. 最小の例

```ini
[mcu]
serial: uart:1:2:1

[printer]
kinematics: corexy
max_velocity: 250
max_accel: 15000
square_corner_velocity: 5.0

[stepper_x]
step_pin: gpio11
dir_pin: gpio10
enable_pin: !gpio12
microsteps: 8
rotation_distance: 24.0
endstop_pin: tmc2209_stepper_x:virtual_endstop
position_endstop: 0
position_max: 78.7
homing_speed: 40
homing_retract_dist: 0

[tmc2209 stepper_x]
uart_pin: gpio9
tx_pin: gpio8
uart_address: 0
run_current: 0.35
diag_pin: ^gpio4
driver_SGTHRS: 30

# [stepper_y] [tmc2209 stepper_y] [stepper_z] も同じように書く

[pwm_tool LASER]          # ペン（最初に書いたピンをペンとして表示）
pin: gpio20
shutdown_value: 0

[gcode_macro M3]          # ペンを下ろす
gcode:
    SET_PIN PIN=LASER VALUE=1
    G4 P10

[gcode_macro M5]          # ペンを上げる
gcode:
    G4 P2
    SET_PIN PIN=LASER VALUE=0

[virtual_sdcard]
path: ~/printer_data/gcodes

[pause_resume]
```

全部入りの例は `config/atoms3r_printer.cfg` を見てください。
