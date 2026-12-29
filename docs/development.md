# ESP32Klipper 開発記録

開発の経緯、試験の方法と結果、見つけて直した問題をまとめる。使い方は [README](../README.md)、設計は [design.md](design.md) を参照。

## 進み具合

- M1（性能測定）・M2（MCU 接続、1 軸駆動）・M3（CoreXY、printer.cfg、TMC2209、Input Shaper）：完了
- M4（原点復帰・Jinja2 マクロ・SD 実行・ローカル UI）：完了。残りは CYD での実 SD カードの読み込み
- M5（Moonraker 互換 API + Mainsail）：CoreS3 上で仮想 MCU 相手に動作確認済み（2026-11-13）
- SKR Pico の実機：2026-12-10 に入手し、AtomS3R と Grove（UART1）でつないだ。pochitron2 で、センサレスの原点復帰から名刺の G-code の描画まで動いた（2026-12-13）。CYD、CoreS3、JC3248W535 は、引き続き仮想 MCU（`tools/sim_mcu/`）で検証している
- 3D プリンタ対応（[design.md](design.md) 14 章）：P0（すぐできるもの）と P0'（CPU の見積もり）が完了（2026-12-20）。機体は pochitron2 の 3D プリンタ版、狙う速さは入力シェーパーありで 150 mm/s に決めた。P1 はヒーター、温度センサー、`PID_CALIBRATE`、`[heater_fan]`、M221、Mainsail の温度の履歴まで済んだ（2026-12-20）。SKR Pico での机上の試験は部品待ち。P2 は `SAVE_CONFIG`、`SET_GCODE_OFFSET`、`[firmware_retraction]`、`[exclude_object]`、`[include]` が済んだ（2026-12-28）。残りは実際のスライサーの G-code での確認

## ソースの構成

| パス | 内容 |
| --- | --- |
| `third_party/klipper/` | Klipper 本家（`git clone --depth 1 https://github.com/Klipper3d/klipper.git third_party/klipper` で取得）。改造せずに使う |
| `components/chelper/` | chelper（trapq、itersolve、stepcompress、steppersync など）を ESP-IDF と Mac でビルドする移植層 |
| `components/klippy_lite/` | `toolhead.py` と `motion_queuing.py` の C++ 移植 |
| `components/mcu_link/` | MCU 通信層。`serialqueue.c` は本家のまま使い、`msgproto.py`・`serialhdl.py`・`clocksync.py`・`mcu.py`（接続と設定送信）を C++ に移植 |
| `components/klippy/` | printer.cfg の読み込み、G-code、CoreXY/Cartesian、ステッパー有効化、pwm_tool、Input Shaper、TMC2209。本家のモジュールごとにファイルを分ける（`printer.cpp` は読み込み・接続・ホストのループ、`stepper.cpp`・`output_pin.cpp`・`input_shaper.cpp`・`kinematics.cpp`・`gcode_move.cpp`・`homing.cpp`・`tmc2209.cpp`・`virtual_sdcard.cpp`・`gcode_macro.cpp`・`status.cpp`、タイマーは `timers.cpp`）。機能を足すときも、本家の 1 モジュールを 1 ファイルにする |
| `components/link_tests/` | M2/M3 の試験本体（Mac と ESP32 で共通） |
| `components/m1_bench/` | M1 の性能測定 |
| `apps/link_test/` | M2/M3 試験の ESP-IDF プロジェクト |
| `bench/` | M1 性能測定の ESP-IDF プロジェクト |
| `host/` | 同じコードの Mac 版（試験と結果の照合用） |
| `tools/sim_mcu/` | 仮想 MCU（Klipper の MCU コード + Mac 用の時刻・シリアル・GPIO・TMC2209 の模擬） |
| `tools/sim_bridge.py` | CYD の USB シリアルと仮想 MCU を中継する |
| `config/` | printer.cfg のサンプル（SKR Pico、CoreXY ペンプロッタ） |

## M2/M3：MCU 接続と CoreXY

### 仮想 MCU

`tools/sim_mcu/` は Klipper の MCU コード（`src/` の sched、command、stepper、endstop、trsync など）を改造せずに Mac 上でビルドする。差し替えるのは時刻、シリアル、GPIO だけ。

- ピン名（gpio0〜29）とクロック（12MHz）は RP2040 と同じにしてある。SKR Pico 用の printer.cfg がそのまま使える
- GPIO の変化回数を数えられる（`sim_get_pin`）。ステップのパルス数を確認できる
- tmcuart のコマンドには TMC2209 の模擬（アドレス 0〜3）が応答する（`tmcuart_sim.c`）。書き込んだレジスタは `sim_tmc_get` で読み返せる

```sh
python3 tools/sim_mcu/build.py      # build/sim_mcu/sim_mcu を作る
```

Mac 版の試験は、仮想 MCU を子プロセスとして起動して socketpair で接続する（ポート名 `sim:<パス>`）。

### 描画の記録（`tools/plot_view.py`）

使い方は README。ここでは仕組みと確認したことを書く。

仮想 MCU は `SIM_TRACE=<ファイル>` があると出力ピンの変化を 1 件 8 バイト（12MHz の時刻、ピン、レベル、種別）で書き出す。種別は変化・設定・強制入力（DIAG / エンドストップ）・強制入力の解除。

- TMC2209 のステッパーは両エッジでステップする（本家と同じ判定：`step_pulse_duration` が 200ns 以下）
- 原点：仮想 MCU は原点復帰の DIAG / エンドストップを入れた瞬間も記録し、ビューアはそのたびにその軸を `position_endstop` に合わせる（仮想 MCU の原点復帰は歩数で DIAG を入れるので、原点復帰ごとに原点がずれる）。記録に原点復帰が無いときは、ヘッドが行った一番小さい X・Y を原点とみなす
- 使用中のポートを `--serve` に指定するとエラーで止まる（macOS では別のサーバーと同じポートで起動できてしまい、ブラウザがそちらにつながるため）
- `card_opt.gcode`（Mac の SD 印刷試験、69 万回のピン変化）を正しく再現することを確認

### Mac での試験

```sh
cmake -S host -B build/host -G Ninja && ninja -C build/host
./build/host/m2_axis_test                                  # M2：1 軸の往復
./build/host/m3_square_test components/link_tests/skr_pico_test.cfg   # M3
```

M3 は printer.cfg から本体を組み立て、300mm/s（F18000）で 100mm の正方形を 5 周描く。ペンは各周で上げ下げする。次を確認する。

- CoreXY の両モータの MCU 上の位置が原点 0 に戻る
- ペン出力（gpio20）の切り替え回数が指令どおり
- TMC2209 のレジスタ値が本家 Klipper の計算と一致（GCONF=0x1C0、CHOPCONF=0x34030053、IHOLD_IRUN=0x00080F0F、PWMCONF=0xC80D0E24）

### CYD での試験

CYD の USB シリアル（UART0）で Klipper の通信を行い、`tools/sim_bridge.py` が Mac 上の仮想 MCU に中継する。試験中はログ出力を止め、結果は試験の後にまとめて表示する。

```sh
cd apps/link_test
. ~/esp/esp-idf-v5.4.2/export.sh
idf.py -B ../../build/link_esp32 set-target esp32
idf.py -B ../../build/link_esp32 -p /dev/cu.usbserial-XXXX flash
python ../../tools/sim_bridge.py /dev/cu.usbserial-XXXX     # 結果は build/link_test_result.txt
```

試験の種類（M2/M3）と通信ポートは menuconfig の「Link test」で選ぶ。SKR Pico 実機では `uart:2:27:22`（CYD の UART2、TX=GPIO27、RX=GPIO22）にする。

### 結果（CYD、2026-11-12）

| 試験 | 結果 |
| --- | --- |
| M2：1 軸 +100mm → 50mm | 合格（MCU 位置 3368 ステップ、パルス数一致） |
| M3：CoreXY 300mm/s 正方形 5 周 + TMC2209 | 合格（両モータ原点 0、TMC レジスタ一致、通信の再送・不正データ 0） |
| ステップ生成の負荷（M3） | 1 回の生成の最悪値 73% |
| 空きヒープ（M3） | 接続後 186KB、描画後 149KB、最低 142KB |

ESP32 向けに次を変えている。いずれも動作は本家と同じ。

| 項目 | 本家 | ESP32 版 |
| --- | --- | --- |
| serialqueue のデバッグ用履歴 | 送受信 100 件ずつ | 8 件ずつ（`port/serialqueue_wrap.c` で確保後に削る） |
| ステップ生成スレッドのスタック | Linux の既定 | 3KB（実測 約 1.2KB） |
| UART の送受信バッファ | — | 各 1KB |
| データ辞書の展開 | zlib | ESP32 の ROM の miniz（作業領域はヒープに確保） |

ESP-IDF の UART は既定でテキスト用の改行変換（受信 CR→LF、送信 LF→CRLF）を行う。Klipper のバイナリ通信が壊れるため、接続中は変換を止めている。

## M4：原点復帰・マクロ・SD 実行

```sh
./build/host/m4_homing_test components/link_tests/skr_pico_test.cfg
./build/host/m4_sdcard_test printer.cfg file.gcode   # 一時停止・再開・中止
```

- 原点復帰：`G28`、`[homing_override]`、TMC2209 の仮想エンドストップ（DIAG）によるセンサレス。仮想 MCU ではモータが一定ステップ進んだら DIAG を立てて再現する（`sim_trigger_on_steps`）。
- マクロ：Jinja2 のサブセット（`{% if/for/set %}`、フィルタ、`printer.*`、`params`、`rename_existing`、`SET_GCODE_VARIABLE`）。
- SD 実行：`virtual_sdcard`・`print_stats`・`pause_resume` 相当（`SDCARD_PRINT_FILE`、`M23/M24/M25/M26/M27`、`PAUSE/RESUME/CANCEL_PRINT`、`SAVE/RESTORE_GCODE_STATE`）。本家は 8KB ずつ読んで行の一覧を作るが、ESP32 では 1KB ずつ読んで 1 行ずつ取り出す（本家の方式では一時的に約 36KB 使い、空きヒープが 31KB まで下がった）。

結果（CYD、2026-11-12、ペンプロッタ用の実 printer.cfg と約 180KB の G-code）

| 試験 | 結果 |
| --- | --- |
| 原点復帰（センサレス、CoreXY） | 合格 |
| マクロ経由で G-code 全行 | 合格（1 行 平均 7.5ms、目安 14ms 以内。先読み切れ 0） |
| SD 実行：30% で一時停止 → 再開 → 完了 | 合格（停止中に動きなし、印刷時間から停止時間を除外、ペン切り替え 1752 回で一致、終了位置一致） |
| SD 実行：2 回目を 10% で中止 | 合格（状態 cancelled、動き停止、プリンタは ready のまま） |
| 空きヒープの最低値 | マクロ試験 63〜68KB、SD 試験 67KB |

## ローカル UI（CYD の画面とタッチ）

LVGL 8.4（`third_party/lvgl`、無改変）で 320×240 の画面を作る。最初の版は Status・Files・Move の 3 タブで、後に Macros・System（WiFi 設定、E-stop、Restart）と、Status の速度調整（M220）・印刷後の Reprint を足した。UI は別タスク（コア 0）で動き、klippy からは 0.2 秒ごとに作る状態のコピー（`Printer::snapshot()`）を読み、操作は G-code として `submit_script()` に渡す。

```sh
./build/host/ui_screens build/ui_screens   # 各画面を PNG に出力（実機なしで配置を確認）
```

- 表示：ILI9341（SPI2、40MHz、描画バッファ 8 行）。タッチ：XPT2046（ビットバング。SPI3 は SD カード用に空けておく）。向き・色反転・タッチの補正値は menuconfig の「CYD board」。
- CYD での負荷（SD 印刷の試験、UI 表示あり）：合格、先読み切れ 0、klippy の処理時間 +6%（UI なし 73.3 秒 → 78.0 秒）。UI の更新は 0.5 秒ごとで、変わった部分だけ描き直す。両コアがフラッシュのキャッシュを共有するため、描画が多いと klippy も遅くなる（5 回/秒・毎回描き直しでは +15%、先読み切れ 1 回）。
- メモリ：UI 全体で約 30KB（描画バッファ 5KB、LVGL のオブジェクト 10KB、タスクのスタック 5KB など）。SD 印刷中の空きヒープの最低値は 62KB → 38KB。
- 画面の向き・色・タッチ位置は実機で未確認（menuconfig の「Link test」で UI demo を選ぶと、仮想 MCU 相手に画面から操作できる）。

## M5：CoreS3 で Moonraker 互換 API と Mainsail

`apps/plotter` を CoreS3 向け（`PLOTTER_NETWORK`）にビルドすると、WiFi に接続し、Mainsail と Moonraker 互換 API を提供する。画面には CYD と同じ LVGL の UI を出す。

- MCU が USB を共用している間はコンソールの出力を RAM（PSRAM 128KB）に溜め、`/server/files/klippy.log` で読める。MCU が停止（shutdown）したときは、本家と同じく直近 100 件の送受信（`Dumping send queue` など）も書き出す。
- 結果（2026-11-13、CoreS3 + 仮想 MCU）：再起動 6 回すべてで、起動時の原点復帰と自動印刷が完了し、`moonraker_check.py` は失敗 0。続けて 1 分間に `square.gcode` を 11 回印刷しても停止なし。

CoreS3 で見つけて直した問題

| 症状 | 原因と対処 |
| --- | --- |
| 起動しない（再起動の繰り返し） | CoreS3 の PSRAM は Octal ではなく Quad。`sdkconfig.defaults.esp32s3` を `SPIRAM_MODE_QUAD` に |
| Mainsail が接続すると落ちる（httpd 内で LoadProhibited） | HTTP サーバーのスタック 8KB があふれていた。16KB に |
| 状態の問い合わせ中に落ちる（コア 1） | `run_on_klippy()` が待ちきれずに戻った後で、klippy が呼び出し元の消えたローカル変数を使っていた。待ちきれなかった処理は実行しないように |
| 印刷中に `MCU shutdown: Timer too close` | CYD 用に縮めた先読み（ステップを実行の約 50ms 前に送る）では、WiFi や USB の揺らぎで間に合わない。PSRAM のある基板では Klipper 本来の値（`buffer_time_high` 1.0、ステップ生成 0.45〜0.70 秒）に |
| 印刷中に Mainsail のコンソールにコマンドを入れると `Timer too close`（AtomS3R、2026-12-19） | Mainsail はコマンドを入れるたびに、コンソールの履歴をデータベースに保存する。内部フラッシュへの書き込み（約 0.5 秒）の間は両コアのキャッシュが止まり、フラッシュ上の klippy の処理も止まる。データベースは、印刷中や動いている間はメモリだけを変え、止まってから klippy のタスクで書く（`Moonraker::db_flush`）。印刷中のファイルのアップロード、削除、コピー、移動、フォルダの作成と削除（設定の編集も含む）は、内部フラッシュ上のフォルダなら断る（`FileSystem::internal_flash`、`Moonraker::write_blocked`。microSD は SPI でつながり、キャッシュを止めないので断らない）。あわせて、USB コンソールへの G-code の返答を klippy のタスクから出さず、優先度の低いタスクから出すように（読み手がいると `HELP` の 2.3KB に描画中 0.1 秒以上かかった） |
| 起動時の原点復帰で `Timer too close` | drip 移動の前の待ち（`await_flush_time`）で使う `Printer::pause()` が、待っている間にステップを送っていなかった。本家の `reactor.pause()` と同じく、待つ間も `service()` を回すように |
| 高速（Mainsail で 300%）の印刷で `Timer too close`（AtomS3R、2026-12-15） | 1. 入力が動きに追いつかないとき、動きを溜め始めてから送り出すまでの待ちが、本家（最大 0.1 秒）と違い「入力が 0.1 秒途切れるまで」だった。本家と同じに。2. それでも止まったので、止まる直前の動きの記録（`trace_dump()`、MCU の停止時に出す）を入れて調べた。ステップ生成の 1 回の計算が 0.38〜0.41 秒かかり、実時間に追いついていなかった。ESP32-S3 は倍精度の小数をハードウェアで計算できない。`system_stats` に足した `stepgen_time` で測ると、X 方向（2 台とも回る）の移動で、マイクロステップ 16 では 100mm/s で 40%、200mm/s で 77%、約 255mm/s で 100%。8 では 250mm/s で 53%。AtomS3R の設定はマイクロステップ 8、`max_velocity` 250 に |

### WiFi・アクセスポイントモード

- 接続先は NVS に保存し、無ければ menuconfig の値。設定用アクセスポイントは保存した WiFi へ 30 秒ごとに再接続を試し、動作中は 10 回続けて失敗すると開く
- 実機での確認：通常の接続のみ。アクセスポイントモードと設定用アクセスポイントへの切り替えは未確認

### microSD カード（CoreS3）

- カードは画面と同じ SPI2（CS 4）につながり、カードの MISO と画面の DC が同じ GPIO35。バスをセマフォで取り合い、カードの通信中だけ GPIO35 を入力に切り替える。画面を表示したまま読める。
- 確認：32GB のカード、既存機の printer.cfg（マクロ多数）で起動し、仮想 MCU とのリンクまで動作。
- 大きな printer.cfg を読むと内蔵 RAM を約 70KB 使い、MCU 通信のスレッドが作れずに落ちた。設定の読み込み中だけ PSRAM を優先させ（`heap_caps_malloc_extmem_enable(0)`）、起動後の内蔵 RAM の空きは 48KB → 105KB。

起動時の内蔵 RAM の使い道（CoreS3、既存機の printer.cfg）：WiFi 78KB、画面 37KB、HTTP サーバー 29KB、printer.cfg 12KB（PSRAM 優先にする前は 68KB）、SD 3KB。

## M1 性能測定

ESP32 には倍精度の浮動小数点演算器がない。Klipper のホスト側の移動計画とステップ生成（倍精度で書かれている）が、実際の描画速度に間に合うかを、MCU をつながずに測る。

`bench/data/card_opt.gcode` を次の流れで処理し、所要時間を測る。

```
G-code 解析（Fraxinus0pen の printer.cfg のマクロの動作を再現）
 → toolhead（先読み・台形加速、toolhead.py を C++ に移植）
 → trapq → itersolve（CoreXY）→ Input Shaper（zv）→ stepcompress
 → steppersync（MCU に送るメッセージを作り、送らずに数える）
```

trapq 以降は Klipper の C コード（`klippy/chelper`）を改造せずに使っている。MCU に送るメッセージは `components/m1_bench/src/serialqueue_stub.c` が受け取って数える。

### Mac でのビルドと実行

```sh
cmake -S host -B build/host -G Ninja
ninja -C build/host
./build/host/bench_host bench/data/card_opt.gcode
```

### ESP32 でのビルドと実行

```sh
. ~/esp/esp-idf-v5.4.2/export.sh
cd bench

# CYD（ESP32）
idf.py -B ../build/esp32 set-target esp32
idf.py -B ../build/esp32 -p /dev/cu.usbserial-XXXX flash monitor

# CoreS3（ESP32-S3）
idf.py -B ../build/esp32s3 set-target esp32s3
idf.py -B ../build/esp32s3 -p /dev/cu.usbmodemXXXX flash monitor
```

起動すると次の 2 モードで 4 条件ずつ測り、結果をシリアルに出力する。

- **モード A**：ステップ生成のスレッドがどちらのコアでも動ける
- **モード B**：ステップ生成をコア 1 に固定する（設計どおり、コア 0 を WiFi と UI に空ける）

4 条件は、送り速度 1 倍の Input Shaper なし／あり、2 倍・5 倍の Input Shaper あり。

### 出力の見方

| 項目 | 意味 |
| --- | --- |
| `motion time` | G-code が生む動作時間（機械が実際に動く時間） |
| `cpu time` | それを計算するのにかかった時間（`plan` は G-code 解析と移動計画、`step gen` はステップ生成） |
| `realtime ratio` | motion time ÷ cpu time。1 を超えれば機械より速く計算できている |
| `worst load` | ステップ生成 1 回あたりの、計算時間 ÷ その回が受け持つ動作時間の最大値 |
| `mcu messages` | MCU に送るメッセージの量と、250000 baud の UART に占める割合 |
| `output hash` | 生成したメッセージ列のハッシュ。Mac 版と一致すれば計算結果が同じ |
| `heap` | 測定中のヒープ使用量（G-code 1 行ごとに採取した値） |
| `heap true min` | 行の途中の一時的なピークも含めた最低空きヒープ（ESP32 のみ） |

### 合格の目安

- モード B の「x1 feed, zv shaper」で `realtime ratio` が **3 以上**。マクロ展開、Moonraker 互換 API、画面描画の分の余裕を残すため。
- 同じ条件で `worst load` が **50% 未満**。
- `output hash` が Mac 版と一致する。

### バッファ設定

Klipper の既定値のままでは CYD のヒープ（約 290KB）に収まらないため、ESP32 向けに縮めている（`bench.hpp` の `esp32_toolhead()` / `esp32_queuing()`）。Mac 版で `BENCH_KLIPPER=1` を付けると Klipper の既定値で測る。

| 項目 | Klipper | ESP32 版 |
| --- | --- | --- |
| MCU に対する先行時間（buffer_time_high） | 1.0 s | 0.5 s |
| ステップ生成の先行（BGFLUSH_SG_LOW/HIGH） | 0.45〜0.7 s | 0.20〜0.35 s |
| 動作履歴の保持（MOVE_HISTORY_EXPIRE） | 30 s | 0.25 s |
| 先読みキューの上限（ESP 版で追加） | なし | 64 移動 |

先読みの上限は、上限に達したら Klipper の遅延フラッシュ（lazy flush）を早めに試すだけで、計画のアルゴリズムは変えない。Mac 版では上限 64 でも全条件のハッシュが上限なしと一致した。`BENCH_MAXMOVES=<数>` で変えられる（0 = 上限なし）。

履歴は実行済みの動作の記録（原点復帰時の位置の逆算などに使う）で、G-code のバッファではない。Klipper の既定値では card_opt.gcode で最大約 1.7MB を使う。

### 測定結果（CYD = ESP32-2432S028R、2026-11-12、先読み上限 64）

出力ハッシュは 8 条件すべてで Mac 版と一致した。

| 条件 | A：realtime / worst load | B：realtime / worst load | 真のピーク使用量（上限なし → 64） |
| --- | --- | --- | --- |
| x1 shaper なし | 10.95x / 12.5% | 6.96x / 20.7% | 105KB → 105KB |
| x1 ZV | 4.59x / 34.3% | 2.77x / 57.7% | 109KB → 109KB |
| x2 ZV | 2.81x / 63.9% | 1.69x / 91.2% | 129KB → 114KB |
| x5 ZV | 2.40x / 111.6% | 1.44x / 168.8% | 217KB → 127KB |

Mac 版のハッシュ：x1 shaper なし `46da49023c004e7e`、x1 ZV `8b34bf312c01c66f`、x2 ZV `b69f13825f9f202e`、x5 ZV `e3c162ef08684e41`。

### この測定に含まれないもの

- `G01` などのマクロ展開（Jinja2）。M1 では `G01` を `G1` として直接処理している。Jinja2 を実装した後に追加で測る。
- 原点復帰（センサレス）の動作。`G28` は位置の設定で置き換えている。
- 実際の UART 送信、クロック同期、SD カードからの読み込み。
- 本物の Klipper の出力との突き合わせ。Mac 版と ESP32 版が一致することは確かめられるが、Klipper 本体（Python）と同じ結果になるかは、Klipper のバッチモードとの比較を別途行う（2026-12-19 に「本家 Klipper との突き合わせ」の道具を作った）。

## 本家 Klipper との突き合わせ（2026-12-19）

3D プリンタ対応（`docs/design.md` 第 14 章）の準備として、同じ printer.cfg と G-code から、本家 Klipper とこのホストが MCU に送る命令を比べる道具を作った。どちらもバッチモード（`klippy.py -i <G-code> -o <出力> -d <辞書>`）で動かすので、MCU も SKR Pico もいらない。

```sh
python3 tools/sim_mcu/build.py            # build/sim_mcu/klipper.dict（MCU の辞書）
ninja -C build/host batch_host
python3 tools/klipper_ref/compare.py config/atoms3r_printer_device.cfg gcodes/square.gcode
```

- `tools/klipper_ref/klipper_batch.py`：本家（`third_party/klipper`、無改造）をバッチモードで動かし、`parsedump.py` で 1 行 1 命令の文字にする。初回は `build/klippy_env` に Python の部品（cffi、greenlet、jinja2 など）を入れ、`klippy/chelper/c_helper.so` を Mac のコンパイラでビルドする（本家のビルドは GCC 専用のオプションと Linux のヘッダを使うので、`tools/klipper_ref/shim/` と `components/mcu_link/port/` で代える）
- `host/batch_host.cpp`：このホストのバッチモード。`Printer::connect_file()` で MCU の代わりにファイルに書く。バッファの設定は本家の値（ESP32 のメモリ節約はしない）
- `tools/klipper_ref/compare.py`：両方を動かして比べる。オブジェクトの番号（oid）の振り方が両者で違うので、ピンなどから付けた名前に置き換え、設定は集合として、その後はオブジェクトごとに順番どおりに比べる（オブジェクトの間の順番は、いつ送り出すかで変わるので比べない）

バッチモードの動きは本家に合わせた（`mcu.py` などの `is_fileoutput()` の分岐）：

| 項目 | バッチモードでの動き |
| --- | --- |
| MCU の推定時刻 | 常に 0（`dummy_estimated_print_time`）。そのため出力は毎回同じになる |
| 待ち | しない（`can_pause = False`）。送り出しは `_flush_handler_debug()` と同じ |
| 問い合わせ | ステッパー位置の問い合わせ、TMC のレジスタの読み書き（読みは 0）、原点復帰の後の trsync の問い合わせはしない |
| 原点復帰 | 移動を最後まで行い、移動の終わりを検出の時刻とする |
| 最後 | モーターを切り、0.5 秒待って、全部を送り出す（`request_restart('exit')`） |
| 先読みの準備（priming） | 本家は実時間のタイマーで決めるので、こちらでは使わない（入力の速さで結果が変わらないように） |

**結果**：`square.gcode`（533 命令）と `akbrobot_card.gcode`（83,659 命令）が本家と完全に一致する（2026-12-19）。一致させるために直したこと：

1. `[output_pin]`（`pwm` なし）をオン・オフの出力にし、`SET_PIN` は本家と同じく送り出しの時に送る（`output_pin.py` の `GCodeRequestQueue`、最短 0.1 秒間隔）。以前は PWM として扱っていた
2. モーターは、そのモーターが最初に動く時刻に有効にする（`stepper.py` の `_check_active()`）。以前は最初の移動で全部（使わない Z も）を有効にしていた。`M18` などで切る前には、本家と同じくステップを送り出し切る
3. バッチモードでは、G-code を 4096 バイトずつ読み、その分を全部実行してから 1 回だけタイマーを動かす（本家のリアクタの動き）。送り出しのタイマーが動く時刻が本家とずれて、原点復帰の後に 0.25 秒（`BGFLUSH_EXTRA_TIME`）の差が出ていた
4. 原点復帰の移動（drip）の終わりの時刻を、本家と同じ順番で足す（浮動小数点の最後の桁が違っていた）
5. 本家側（参照）の `c_helper.so` を `-ffp-contract=off` でビルドする。Apple Silicon の clang は既定で積和演算をまとめ、ステップが 1 クロックずれることがある（x86 の Linux の Klipper とこのホストはまとめない）
6. 本家のバッチモードは、最後に送った命令の書き出しの前にシリアルキューを止めることがあり、出力の終わり（最後のモーター停止など）が抜ける。`tools/klipper_ref/run_klippy.py` でキューが空になるのを待ってから閉じる（Klipper 本体は無改造）。こちらも同じ問題があったので直した

**通常モードで直したこと**：ステップの履歴（原点復帰でトリガーの時刻の位置を求めるのに使う）の保持時間を、本家と同じく MCU の時刻から数える。以前は送り出しの時刻から数えていたため、drip の後に送り出しが 0.4 秒ほど先行すると、トリガーの時刻の履歴が読む前に消え、原点の位置が数 mm ずれることがあった（`m4_homing_test` がときどき失敗した）。TMC の初期化は、最初の G0/G1/G28 の前に、それまでの命令を送り切ってから済ませる（本家は最初のステップの時にリアクタのコールバックで行うが、こちらではその間ホストが 0.5 秒ほど止まる。時刻の決まった命令が止まっている間に過去になると、MCU が「Timer too close」で止まる。実機で `homing_override` の `M106` の後に起きた）。

## タイマー（2026-12-19）

`Printer::timers()` は本家の `reactor.py` のタイマーと同じ使い方ができる（`register_timer` / `update_timer` / `unregister_timer` / `register_callback`、`components/klippy/include/klippy/timers.hpp`）。コールバックは現在の時刻を受け取り、次に動く時刻（止めるなら `TimerList::NEVER`）を返す。動くのは `service()` の中（コマンドが MCU を待っている間も）と、バッチモードの `batch_pass()` の中。本家と同じく、登録した順に動き、動いている最中に登録したタイマーは次の回から動く。

本家と違い、コールバックの中で待つ（`service()` を呼ぶ）と、その間ほかのタイマーは動かない（greenlet がないため）。コールバックは処理をしてすぐ戻り、G-code を動かすときは `submit_script()` で G-code の列に入れる。今の利用者は、状態のコピー（`snapshot()`、0.2 秒ごと）、`[idle_timeout]`（`idle_timeout.cpp`）、`[delayed_gcode]`（`delayed_gcode.cpp`）。ヒーターの制御が次に使う。

`[idle_timeout]` は本家と同じく、設定に書かなくても常に有効（既定 600 秒、`M84`）。状態は Idle → Printing（ToolHead が止まった状態から動き出したとき）→ Ready（動き終わって 0.5 秒）→ Idle（`timeout` 秒たって G-code を実行）と移る。G-code の実行中（MCU を待つ間も含む）は待つ。仮想 MCU での試験は `./build/host/idle_timeout_test`。

`[delayed_gcode <名前>]` は本家と同じく、準備ができてから `initial_duration` 秒後（0 なら動かさない）に `gcode` を実行し、`UPDATE_DELAYED_GCODE ID=<名前> DURATION=<秒>` で予約し直す（0 で取り消し。自分の `gcode` の中で呼ぶと繰り返す）。本家の `run_script()` は G-code の排他ロックを取るので、ほかの命令の実行中は終わるまで待つ。こちらはタイマーが命令の待ち（M400、G4 など）の中でも動くため、命令の実行中なら 0.05 秒後にやり直す。仮想 MCU での試験は `./build/host/delayed_gcode_test`。

```sh
./build/host/timer_test
```

## メッセージと状態のコマンド（2026-12-19）

本家と同じモジュールに分けて移した。`M117`・`M73`・`SET_DISPLAY_TEXT` は `display_status.cpp`（`[display_status]` があるときだけ）、`M118`・`RESPOND` は `respond.cpp`（`[respond]` があるときだけ）、`STATUS`・`HELP`・`ECHO`・`M110` は設定を読む前から使える（`printer.cpp`）。`M117 1.5` のように数字で始まる文は、本家の `cmd_default` と同じく `M117`・`M118`・`M23` として扱う。G-code のエラーは本家の `_respond_error` と同じく、複数行なら全体を `//` で出してから 1 行目を `!!` で出す。

返答は `tools/klipper_ref/compare.py` で本家と突き合わせる（`tools/klipper_ref/cases/`）。`HELP` は、本家にあってこちらにないコマンドの分だけ違う。こちらにあるコマンドの説明文は本家と同じにした（Mainsail の入力補完にも出る）。

## 円弧（G2/G3、2026-12-19）

本家の `gcode_arcs.py` を `gcode_arcs.cpp` に移した。`[gcode_arcs]` があるときだけ G2/G3 と G17/G18/G19 を登録し、円弧を `resolution`（既定 1mm）ごとの G1 に分けて、G1 と同じ処理（`cmd_G1`）に渡す。本家は計算した座標を Python の小数のまま G1 に渡すので、こちらも `%.17g`（読み戻すと同じ値になる桁数）で文字列にして渡す。仮想 MCU の命令は本家と一致する（`tools/klipper_ref/cases/arcs.gcode`：四分円、半円、全円、らせん、XZ・YZ 平面、G92 のあと、2136 命令）。R の指定、相対座標（G91）、I/J/K なしは本家と同じエラーにする。

## ファン（`[fan]`、M106/M107）と hardware_pwm（2026-12-19）

本家の `fan.py` を `fan.cpp` に移した。`[output_pin]` と同じ要求の列（本家の `GCodeRequestQueue`）を使い、M106/M107 は前の移動の時刻に合わせて出す。要求の列は `output_pin.cpp` の共通の処理にし、本家と同じく、要求ごとの処理（コールバック）が「捨てる」「やり直す」「繰り返す」を返せるようにした。ファンはこれで、止まっているファンを回し始めるときに `kick_start_time` 秒だけ全力で回す（`max_power`、`off_below`、`enable_pin` も本家と同じ）。回転数の読み取り（`tachometer_pin`）は無い（設定するとエラー）。

`hardware_pwm` は `[output_pin]` と `[fan]` で使える（MCU の `config_pwm_out`、`queue_pwm_out`、値の上限は MCU の `PWM_MAX`）。`[pwm_tool]` ではまだ使えない（エラー）。仮想 MCU（`tools/sim_mcu`）にも RP2040 と同じハードウェア PWM（上限 32768）を足した。

本家は、こうしたピンの命令を移動とは別の列で MCU にすぐ送る。こちらは移動と同じ列（`syncemitter`）に入れ、移動を送るときに一緒に送る。ただし、要求の列の外から送るもの（本家の `send_async_request`、バッチの終わりにファンを止める `gcode:request_restart`）は、後に移動が来ないこともあるので、本家と同じくすぐ送る。

`[fan]` が無いときの M104・M140・M106・M107 は本家の `cmd_default` に合わせた。M104 S0、M140 S0、M107、M106 S0 は何もせず、それ以外は「Unknown command」と返す（バッチモードの M106 は本家と同じく何もしない）。

本家との比較（`tools/klipper_ref/cases/`）：`fan.cfg`（ソフトウェア PWM）と `fan_hw.cfg`（ハードウェア PWM、有効化ピン、`max_power`、`off_below`、`kick_start_time`、`shutdown_speed`）で `fan.gcode`・`fan_end.gcode`、`fan_hw.cfg` で `hwpin.gcode`（`[output_pin]` のハードウェア PWM）、`messages.cfg` で `nofan.gcode`。すべて一致する。

## サーボ（`[servo]`、2026-12-19）

本家の `servo.py` を `servo.cpp` に移した。周期 20ms のソフトウェア PWM で、`SET_SERVO SERVO=<名前> ANGLE=<角度>`（または `WIDTH=<秒>`）を `[output_pin]` と同じ要求の列に入れる。新しいパルス幅は、本家と同じく次の PWM の周期の頭から始める（`MCU_pwm.next_aligned_print_time()`。周期の途中で変えるとパルスが欠けるため）。間に合わないときは本家と同じく「やり直す」を返し、次の周期まで待つ。状態は `servo <名前>`（`value`）。

本家との比較：`tools/klipper_ref/cases/servo.cfg` で `servo.gcode`（角度・幅・範囲外・同じ値・続けての指定・パルス停止、反転ピンと `initial_angle`）と `servo_error.gcode`。どちらも一致する。

## ステッパーを1台だけ動かす（`[force_move]`、2026-12-19）

本家の `force_move.py` と `stepper_enable.py` の `set_motors_enable()` を `force_move.cpp` と `stepper.cpp` に移した。

- `SET_STEPPER_ENABLE STEPPER=<名前> [ENABLE=0|1]` と `STEPPER_BUZZ STEPPER=<名前>` はいつも使える。`FORCE_MOVE` と `SET_KINEMATIC_POSITION` は、本家と同じく `[force_move]` に `enable_force_move: True` があるときだけ。前は `SET_KINEMATIC_POSITION` をいつも使えるようにしていたが、本家に合わせた（M3 の試験 `m3_square` は設定の先頭に `[force_move]` を足す。末尾は SAVE_CONFIG のブロックになりうる）。
- 1台だけの動きは本家と同じく、そのステッパーの運動学を一時的に専用の `cartesian_stepper_alloc('x')` と専用の trapq に差し替える（`PrinterStepper::force_sk`）。MCU の位置は差し替えの前後で引き継ぐ。
- モーターの有効・無効は1台ずつ切り替えられるようになった（`set_motors_enable()`）。TMC は、モーターを有効にするときに本家と同じく設定をやり直す。

本家との比較：`tools/klipper_ref/cases/force_move.cfg` で `force_move.gcode`（1台ずつの有効・無効、等速と加速のある `FORCE_MOVE`、`STEPPER_BUZZ`、`SET_KINEMATIC_POSITION` の `CLEAR`）、`messages.cfg` で `force_move_nocfg.gcode`（`[force_move]` が無いときの `Unknown command`）。どちらも一致する。

## TMC2208（`[tmc2208]`、2026-12-19）

`Tmc2209` クラスが本家の `tmc2208.py` も兼ねる（`kind()` が `"tmc2208"` か `"tmc2209"`）。TMC2208 は TMC2209 から StallGuard と CoolStep を除いたもので、本家と同じく次のところだけが違う。

- `TCOOLTHRS`・`SGTHRS`・`SG_RESULT`・`COOLCONF` のレジスタが無い（`SET_TMC_FIELD` では `Unknown field name`、`DUMP_TMC` に出ない）。`coolstep_threshold`・`driver_SGTHRS`・`driver_SE*` は読まない（使わないオプションの警告になる）
- `senddelay` を設定しない。`uart_address` は 0 だけ（1台ごとに別の UART）
- `diag_pin` と仮想エンドストップが無い（`tmc2208_stepper_x:virtual_endstop` は `Unknown pin chip name`）

レジスタの値の確認：比較ツールのバッチ実行ではドライバーへの書き込みが送られないので、`tools/klipper_ref/tmc_regs.py --check <printer.cfg>` で、本家の `tmc2208.py`・`tmc2209.py`（MCU との通信だけ差し替え）が計算した値と、`build/host/tmc_regs` の値を並べる。`config/` の全設定と `tools/klipper_ref/cases/tmc2208.cfg` で一致する。仮想 MCU の TMC はアドレスでしか区別しないので、UART を分けた構成の確認には使えない。

ついでに、`getint()` の範囲エラーを本家の文面（`must have minimum of` / `must have maximum of`）に合わせた。

## 運動学 corexz・hybrid_corexy（2026-12-19）

本家の `corexz.py`・`hybrid_corexy.py` に合わせ、運動学ごとに違うのは3か所だけ。

- ステッパーの運動学（`stepper.cpp`）：corexz は X・Z に `corexz_stepper_alloc('+'/'-')`、Y は cartesian。hybrid_corexy は X に `corexy_stepper_alloc('-')`、Y・Z は cartesian。chelper に Klipper の `kin_corexz.c` を足した
- エンドストップが止めるステッパー（`homing.cpp`）：corexz は X と Z が互いに、hybrid_corexy は Y のエンドストップが X も止める
- `calc_position()`：corexz は `X = (A+C)/2`、`Z = (A-C)/2`。hybrid_corexy は `X = A+B`

移動の確認と Z の速度制限は corexy と同じ（本家でも同じ）。hybrid_corexy の `[dual_carriage]`（IDEX）は無く、書くとエラーになる。

本家との比較：`tools/klipper_ref/cases/corexz.cfg`・`hybrid_corexy.cfg`（`messages.cfg` の運動学だけを変えたもの）と `messages.cfg` で `kinematics.gcode`（原点復帰、XYZ の同時移動、円弧、相対移動）。どれも一致する。

動いた後の G28 で送る順番が本家と違っていた件は、下の「バッチ実行での原点復帰の送る順番」で直した。

## `[pwm_tool]` のハードウェア PWM と `maximum_mcu_duration`（2026-12-20）

`[pwm_tool]` の部分を本家の `pwm_tool.py` `MCU_queued_pwm` に合わせて書き直した（`output_pin.cpp` の `queued_pwm_*`）。

- `hardware_pwm: True`：`config_pwm_out`（`PWM_MAX` で値を換算）と `queue_pwm_out`。前は設定エラーにしていた
- `maximum_mcu_duration`：前は MCU の設定に書くだけで、値の送り直し（`_gen_intermediate_updates()`）が無かった。値が既定値（`shutdown_value`）と違う間に送らないままこの時間が過ぎると、MCU は止まる。いまは本家と同じく、動きの flush ごとに送り直す
- 範囲は本家と同じ（`maximum_mcu_duration` は 0.5 以上 3 以下。前は 0 も受け付けていた）

バッチ実行の終わり（`finish_batch()`）で、本家のリアクタと同じく flush タイマーをもう一度動かすようにした。これが無いと、最後の送り直しが出ない。

本家との比較：`tools/klipper_ref/cases/pwm_tool.cfg` で `pwm_tool.gcode`（ハードウェア PWM と、反転ピン・`scale`・`maximum_mcu_duration` 付きのハードウェア PWM、`maximum_mcu_duration` 付きのソフトウェア PWM。送り直しが要る長い待ちを含む）。一致する。設定エラー3種（範囲、ソフトウェア PWM の `shutdown_value`、開始値と停止値の不一致）の文面も一致する。

同じピンを2か所に書いたときのエラーは、下の「ピンの二重使用」で入れた。

## ピンの二重使用（pins.py `lookup_pin()`、2026-12-20）

本家と同じく、ピンを使うところはすべて `Printer::lookup_pin()` を通り、同じピン（`chip:pin`）を2か所で使うと `pin gpio12 used multiple times in config` になる。共有してよいのは本家と同じ種類だけ。

- ステッパーの `enable_pin`（`stepper_enable`）：同じピンのステッパーは1本の線を共有する（`PrinterStepper::enable_line`）。線は最初のモーターが有効になったときに入り、最後のモーターが無効になったときに切れる（`StepperEnablePin.enable_count`）。極性が違うと `Shared pin ... must have same polarity`
- TMC の `uart_pin`（`tmc_uart_rx`）と `tx_pin`（`tmc_uart_tx`）
- `[duplicate_pin_override]` の `pins` に書いたピンは何度でも使える（本家と違い、ファイルのどこに書いても効く）

まだ無いもの：本家は、同じエンドストップピンを2つの軸で使うと1つのエンドストップを共有する。こちらはエラーにする（`Shared endstop pins are not supported`）。

本家との比較：`tools/klipper_ref/cases/enable_shared.cfg`（X と Y が同じ enable ピン）で `force_move.gcode`。一致する。エラー（出力ピンと enable ピンの重なり、共有ピンの極性違い、エンドストップとペンの重なり）と `[duplicate_pin_override]` も本家と同じ結果になる。

## バッチ実行での原点復帰の送る順番（2026-12-20）

動いた後の G28 で、こちらは原点復帰の最初のステップ（`set_next_step_dir`・`queue_step`）を `stepper_stop_on_trigger` より先に出していた。原因はシリアル送信スレッドのタイミングで、移植の誤りではない。

- バッチ実行の serialqueue は、届いたものをすぐ書く（周波数 1e12 の時計）。送信待ちが同時に複数あると、`req_clock` の小さい順に書く
- ステップのメッセージの `req_clock` は直前のステップの時刻なので、原点復帰の開始時刻を持つ trsync のコマンドより小さい
- 本家（Python）は遅いので、ステップを作る前に送信スレッドが trsync のコマンドを書き終えている。こちらは速いので、両方が同時に待ちになり、ステップが先に出る。実機では本家も `req_clock` 順に並べるので、こちらと同じ順になりうる。MCU の動きはどちらでも同じ

バッチ実行のときだけ、`home_start()` のあとで送信スレッドが書き終えるのを待つ（`SerialHdl::wait_written()`）。これで本家と同じ順になる。`kinematics.gcode` に途中の G28 を入れ、3つの運動学で3回ずつ一致することを確かめた。

## 押出機の動き（`kinematics/extruder.py`、2026-12-20）

P0'（CPU の見積もり）のために、押出機の動きを本家どおりに移した。ヒーターは P1 で入れる。

- ToolHead の位置を XYZE の4軸にした（`MOVE_AXES`）。`Move` は本家と同じく、XYZ が動かない移動を押し出しだけの移動（`is_kinematic_move` が偽、加速度 99999999.9）として扱う。E の確認・角の速さ・trapq への追加は、ToolHead の追加の軸（`ExtraAxis`、本家の `extra_axes[0]`）が行う。`[extruder]` が無ければ `DummyExtruder` で、E を動かすと本家と同じ `Extrude when no extruder present: x y z [e]` のエラー
- `[extruder]`（`extruder.cpp`）：`PrinterExtruder` の押し出し量の上限（`max_extrude_cross_section`）、押し出しだけの移動の速さ・加速度・距離の上限、`instantaneous_corner_velocity`、専用の trapq。`ExtruderStepper` の `pressure_advance` と `pressure_advance_smooth_time`（`kin_extruder.c` をそのまま使う。平滑化の幅はステップ生成の先読み `kin_flush_delay` に入る）
- 押出機のステッパーは `steppers_` の4番目に入る（有効・無効、TMC、`FORCE_MOVE` は XYZ と同じに扱う）。運動学だけのところ（原点復帰、`GET_POSITION`、Input Shaper、`set_position`）は `kin_steppers()`（最初の3つ）を使う
- G1 の E は本家の `gcode_move.py` と同じ計算（`M82`/`M83`、`extrude_factor`）。前は E を変えるとエラーにしていた
- `register_mux_default()`：本家の `register_mux_command(..., None, ...)`（キーが無いときの既定）。`SET_PRESSURE_ADVANCE` が使う

本家との比較：`tools/klipper_ref/cases/extruder.cfg`（SKR Pico の E0、ヒーターつき）で `extruder.gcode`（Bambu Studio でスライスしたドームの1・2層目、約 1000 行。途中でプレッシャーアドバンスの値と平滑化の時間を変え、最後に絶対 E・押し出しだけの移動・引き戻し）。押出機のステップ（`queue_step` 3151 個、向きの切り替え 330 回）を含めて一致する。（ヒーターを入れるまでは `--ignore-pins gpio23,gpio27` でヒーターの MCU オブジェクトを除いて比べていた。今はヒーターも含めて一致する）コマンドの返答とエラー（`extruder_cmds.gcode`、`extruder_error.gcode`、`extruder_pa_error.gcode`、`[extruder]` なしの `extruder_none.gcode`）も一致する。

仮想 MCU（`tools/sim_mcu`）に ADC（`adccmds.c`、gpio26〜29、`ADC_MAX` 4095、読みは 25℃ ほどの固定値）を足した。本家はヒーターの温度センサーに `ADC_MAX` を要るので、これが無いと本家の側が動かない。

## CPU の使い方の測定（P0'、2026-12-20）

押出機を足した構成で、2 つのコアの使い方とステッパーごとの計算時間を AtomS3R で測るための道具。結果は [design.md](design.md) 14 章の「P0' の測定結果」。

- **`system_stats.cpu`**（ESP32 だけ。起動からの秒数）
  - `steppers`：ステッパーごとに `[生成 コア0, 生成 コア1, 圧縮 コア0, 圧縮 コア1, 回数]`。本家の `steppersync.c` は、ステッパーごとのスレッドで `itersolve_generate_steps()` と `stepcompress_flush()` を呼ぶ。この2つを、リンカの `--wrap` で計る（`components/chelper/port/stepgen_prof.c`）。本家の C は変えていない。時間は呼び出しの実時間で、呼び出しを始めたコアに数える
  - `cores`：`[コア0 の待機, コア1 の待機, 経過]`
  - `tasks`：FreeRTOS のタスクごとの実行時間（同じ名前は足す。ステッパーのスレッドはステッパーの名前。名前は表示できる ASCII だけにする）
  - このため `CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS` と 64 ビットのカウンタを有効にした
- **`slow` の記録**：ステップ生成のたびに、一番遅かったステッパーを `trace_dump()` に残す。a はステッパーの番号（コア 1 で動いたときは +10）、b はその時間、c は全ステッパーの合計（秒）
- **ホストでの再現**：`FLUSH_TRACE=1 build/host/batch_host ...` で、ステップ生成のたびに `flush <開始> <終了> <全体の秒数> <ステッパーごとの秒数...>` を標準エラーに出す。ホストでは `steppersync.c` だけを、コンパイル時の定義で計測用の関数に向けている
- **G-code の場所**：`FLUSH_TRACE=1` のとき、`batch_host` は各行のあとに `line <行番号> <toolhead の print_time>` も出す。重いステップ生成の時刻から、その G-code を探せる（先読みの分だけ行番号は後ろにずれる）
- **スレッドの名前**：ESP32 では、ステッパーごとのスレッドにステッパーの名前を付けている（`system_stats.cpu.tasks` に出る）。コアには固定していない（stepper_y を別のコアに固定しても効かなかった）。名前は `esp_pthread_set_cfg()` で付け、作り終えたら klippy タスクの設定を元に戻す（元の設定が無いときは既定の設定に。下の「Mainsail が一瞬つながって Initializing に戻る」）

## `SET_INPUT_SHAPER`（`extras/input_shaper.py`、2026-12-20）

- **移したもの**：本家の `input_shaper.py` と `shaper_defs.py` を移した。`SET_INPUT_SHAPER`、Z 軸のシェーパー、形 `2hump_ei` `3hump_ei`、引数つきの形（`mzv(n=4,t=1.2)`、`mzv(tau=0.6)`、`ei(v_tol=0.08)`）、形ごとの `damping_ratio` の上限
- **`mzv` の計算**：`mzv` の係数は `mathutil.py` の `pseudo_inverse()`（`gaussian_solve()`）を同じ演算の順番で移した。前の版は正規方程式を別の解き方で解いており、本家とビット単位で一致する保証がなかった
- **シェーパーを付ける条件**：本家と同じく、`[input_shaper]` があれば周波数が 0 でもステッパーにシェーパーを付ける（パルスが 0 個のときは元の位置をそのまま返すので、ステップは変わらない）
- **本家との比較**：`cases/input_shaper.cfg` と `input_shaper*.gcode` で試す。6 つの形、引数つきの形、Z 軸、切る・入れる、エラー 4 種（形の名前、減衰比の上限、`mzv` の引数、パルス 10 個を超えるとき）で、ステップと返答が一致した

## Mainsail が一瞬つながって Initializing に戻る（2026-12-20）

- **症状**：Mainsail の画面が一瞬出たあと「Initializing」に戻る。その前には「Connection Failed」も出た
- **原因 1（同時接続数）**：HTTP サーバーの同時接続は 7 本までで、超えると一番使われていない接続を切る。ブラウザは WebSocket のほかに通常の接続を何本も開くので、WebSocket が切られることがあった。通常の接続を 7 本開くと WebSocket が切られることを、Mac から再現した。同時接続を 13 本（`EspServerConfig::max_sockets`）、lwIP のソケットを 20（`CONFIG_LWIP_MAX_SOCKETS`）にした。HTTP サーバーは自分でもソケットを 3 本使い、設定ページの DNS がもう 1 本使うので、同時接続は「ソケット数 − 4」までに抑える
- **原因 2（壊れたタスク名）**：ステッパーのスレッドに名前を付けるとき、klippy タスクに元のスレッドの設定が無いと、設定を戻していなかった。名前は関数のスタック上の配列を指したまま残り、そのあと klippy タスクが作ったスレッドの名前が壊れた（`\xc0@\xca?`）。Mainsail が定期的に取る `system_stats.cpu.tasks` にこの名前が入り、WebSocket のテキストに正しくない UTF-8 があるとブラウザは接続を切る。設定を必ず戻し、タスク名は表示できる ASCII だけにし、JSON の書き出し（`json_write_string()`）でも正しくない UTF-8 を U+FFFD に置き換えるようにした
- **確かめ方**：`/printer/objects/query?system_stats` の応答を Python で `decode()` して、正しい UTF-8 かを見る

## 起動画面（2026-12-20）

- **表示**：起動するとすぐ、「Pochitron2」のロゴ、ESP32Klipper のバージョン、いま進めている手順と走るバーを出す（`components/ui/src/boot_screen.cpp`）。手順は今までどおり `klippy_task` が進め、`kl::boot::step()` で知らせる。準備ができるとバーが満ちてフェードアウトする。警告のある手順があれば 4 秒残す。失敗したとき、または WiFi リセットのボタンを押し続けたときは、手順の一覧に切り替える
- **ロゴ**：`tools/make_splash_logo.py` が、pochitron2 の名刺のツール（`tools/card/ttfont.py`）で名刺と同じ書体（Avenir Next Heavy Italic、macOS の書体）の輪郭を読み、LVGL のアルファ画像（`LV_IMG_CF_ALPHA_8BIT`）にする。幅は 116px（AtomS3R）、280px（320×240）、420px（480×320）。出力は `components/ui/src/splash_logo.c`（生成したファイルなので直接は直さない）。作り直すとき：`python3 tools/make_splash_logo.py [--card-tools <pochitron2>/tools/card]`
- **バージョン**：`components/ui/CMakeLists.txt` が CMake の構成時に `git describe --tags --always --dirty` を `KL_VERSION` として渡す。`.git/HEAD` と `.git/logs/HEAD` を構成の依存にしているので、コミットやチェックアウトのあとのビルドで更新される。ESP-IDF が部品の依存を調べるとき（スクリプトとして読む）は飛ばす
- **画面の確認**：`./build/host/ui_screens <出力先> [128x128|480x320]` の `0_boot.png` がスプラッシュ、`0b_boot_failed.png` が失敗のときの一覧
- **容量**：AtomS3R のアプリ領域の空きは 16% から 12% に、CYD は 24%（画像 3 サイズで約 40KB、Montserrat 12 を追加）

## ヒーターと温度センサー（P1、2026-12-20）

本家の `extras/heaters.py`、`verify_heater.py`、`heater_bed.py`、`heater_generic.py`、`temperature_sensor.py`、`thermistor.py`、`adc_temperature.py` と、`kinematics/extruder.py` のヒーターの部分を移した（`components/klippy/src/heaters.cpp`、`temperature.cpp`）。

- **温度センサー**（`temperature.cpp`）：MCU の `analog_in`（`config_analog_in`、`query_analog_in` を 0.3 秒ごと、8 回の平均）。本家と同じく、温度の範囲（`min_temp`〜`max_temp`）を ADC の値に直して MCU に渡し、範囲を外れると MCU 自身が止まる。換算は、サーミスタ（Steinhart-Hart、`beta`）、AD595/AD597/AD8494〜AD8497、PT100 INA826、PT1000 の表、`[thermistor]`・`[adc_temperature]` の自作の表。本家の `temperature_sensors.cfg` の表はすべて入れた。SPI・I2C のセンサー（MAX31865、BME280 など）は無い（`Temperature sensor '…' is not supported yet` のエラー）
- **ヒーター**（`heaters.cpp`）：本家と同じく、温度の報告はシリアルのスレッドで受け、そこで PID かウォーターマークで出力を決めて `queue_digital_out` を送る（本家のバックグラウンドのスレッド）。klippy のタスクは目標温度を書くだけで、ヒーターごとの mutex で守る。PWM は MCU のソフトウェア PWM（`set_digital_out_pwm_cycle`）で、`max_duration` は 3 秒。ホストからの更新が 3 秒途切れると MCU がヒーターを切って止まる
- **安全**：本家と同じく、klippy のタスクが 1 秒ごとに `verify_mainthread_time` を 5 秒先まで延ばし、それを過ぎるとヒーターを 0 にする（klippy のタスクが止まったとき）。`verify_heater` は 1 秒ごとに温度を見て、目標に向かって上がらない（`check_gain_time` の間に `heating_gain` 上がらない）、または目標から下がったまま（`max_error` を超える）だと「Heater … not heating at expected rate」で止める。停止したとき（`invoke_shutdown`、MCU の停止）はヒーターをすぐ 0 にする。バッチ実行の終わりにもヒーターを切る
- **押し出しの禁止**：ヒーターの温度（1 秒で平滑化）が `min_extrude_temp`（既定 170℃）未満だと、E を動かす移動は「Extrude below minimum temp」のエラー。本家と同じく、バッチモード（ファイルへの出力）では温度に関係なく押し出せる
- **G-code**：M104/M109（`T` は 0 だけ）、M140/M190、M105（バッチモードでは本家と同じく `ok` を付けて返す）、`SET_HEATER_TEMPERATURE`、`TEMPERATURE_WAIT`、`TURN_OFF_HEATERS`。待つあいだは 1 秒ごとに温度を返す
- **状態**：`heaters`（`available_heaters`・`available_sensors`）、`extruder`・`heater_bed`・`heater_generic …`（`temperature`、`target`、`power`）、`temperature_sensor …`（`measured_min_temp`・`measured_max_temp` も）
- **oid の順番**：`query_analog_in` の `clock` は oid の番号で決まるので、本家と同じ番号にした。本家は MCU のピン（`MCU_digital_out`、`MCU_pwm`、`MCU_adc`）の oid を MCU の設定を作るとき（`_build_config`）に、printer.cfg のセクションの順、最後にツールヘッド（ステッパーの enable ピン、押出機のヒーター）の順で割り当てる。こちらも `Mcu::set_config_order()` で設定のコールバックをその順に並べ、ピンの oid をコールバックの中で割り当てるようにした（`[fan]`、`[output_pin]`、`[servo]`、ステッパーの enable ピン）

本家との比較：`tools/klipper_ref/cases/heaters.cfg`（`extruder.cfg` にウォーターマークのベッド、自作サーミスタの `[heater_generic]`、`[temperature_sensor]`、`[verify_heater]` を足したもの）で `heaters.gcode`（M104/M109/M140/M190/M105、`SET_HEATER_TEMPERATURE`、`TEMPERATURE_WAIT`、移動と押し出し、`TURN_OFF_HEATERS`）とエラー 6 つが一致する。`temperature_sensors.cfg`・`temperature_sensors2.cfg`（本家の `test/klippy/temperature.cfg` を元に、使えるセンサーの種類 19 個すべて）で、範囲の確認の ADC の値（`query_analog_in` の `min_value`・`max_value`）も一致する。今までの 34 ケースも、`--ignore-pins` なしですべて一致する。

バッチ実行では温度の報告が来ないので、制御は `heater_test`（仮想 MCU）で試す。下の「PID の較正、ヒーターのファン、M221、温度の履歴」を参照。

```sh
ninja -C build/host heater_test && ./build/host/heater_test
```

容量：AtomS3R のアプリ領域の空きは 12% から 9%、CYD は 24% から 20%。

## PID の較正、ヒーターのファン、M221、温度の履歴（P1、2026-12-20）

- **`PID_CALIBRATE`**（`pid_calibrate.py`）：本家と同じく、目標温度の前後でヒーターを全開と 0 に切り替え（`TUNE_PID_DELTA` 2.5℃）、温度の山と谷を 12 個取って、振れ幅と周期から PID の値を出す（Astrom-Hagglund、Ziegler-Nichols）。結果は「`[extruder]` に書いて再起動して」と返す（本家は `SAVE_CONFIG` で保存するが、ここにはまだ無い）。`WRITE_FILE=1`（`/tmp/heattest.txt` に記録を書く）は無視する
- **`[heater_fan]`**（`heater_fan.py`）：`[fan]` の部分（`fan.py` の `Fan`）をファンごとの構造にして、複数持てるようにした。ヒーター（既定は `extruder`）に目標温度があるか、温度が `heater_temp`（既定 50℃）を超えていると `fan_speed` で回す。1 秒ごとに見る。停止したときの速さの既定は 1（全開）
- **M221**（`gcode_move.py`）：押し出し量の倍率。E の位置の基準をずらして、今の位置はそのまま
- **温度の履歴**（Moonraker の `data_store.py`）：`server.temperature_store` は空を返していた。`heaters` の `available_sensors` のセンサーごとに、`temperature`・`target`・`power`・`speed` のうちあるものを 1 秒に 1 回、1200 個まで持つ（`Moonraker::Options::temperature_store_size`）。値はセンサーとフィールドごとに 4.8KB の輪のバッファ（ESP32 では 4KB を超える確保は PSRAM に入る）
- G-code の数値の範囲のエラー（`must be above 0.0` など）の数を、本家と同じく Python の小数の書き方にした（前は `0`）

**仮想 MCU のヒーター**：`tools/sim_mcu` に `sim_heater adc_pin= heater_pin= rate= loss= tau=` を足した。ヒーターのピンが入っている割合で温まるブロック（`rate`：全開で m℃/秒、`loss`：25℃ との差の ppm/秒）と、それに `tau` ms 遅れて追うサーミスタ（100K、beta 3950、プルアップ 4.7K。Klipper の `Generic 3950`）。ADC の読みに 1LSB ほどの雑音を足す（雑音が無いと 200℃ あたりで 1 段 0.5℃ の刻みがそのまま出て、M109 の「落ち着いた」判定（0.1℃/秒）がいつまでも通らない。実物の ADC は雑音のおかげで 8 回の平均が刻みより細かくなる）。`sim_get_heater adc_pin=` で温度を返す。

`heater_test`（約 2 分）：
1. 25℃ のまま：温度、M105、押し出しの禁止
2. ホットエンドを 20℃/秒、損失 8%/秒、遅れ 1 秒で温める：M104/M140 でピンが入る、`max_power`、ヒーターのファンが回る、M109 S200 が約 23 秒で終わり、その後 10 秒は 200±0.5℃ に収まる、温まると押し出せる、`server.temperature_store` に各センサーの記録
3. `PID_CALIBRATE TARGET=180` が約 37 秒で終わり、試験の設定の値（このモデルで較正した値）と 3% ほどの差の値を返す
4. ヒーターが温まらなくなる（`rate=0`）と、約 21 秒後に `verify_heater` が止める

本家との比較：`heaters.cfg` に `[heater_fan]` を足し、`heaters.gcode` に M221 を、エラーに `PID_CALIBRATE`（バッチモードでは温度が来ないので本家と同じく「pid_calibrate interrupted」）、`TARGET` なし、範囲外、`M221 S0` を足した。47 ケースすべて一致する。

容量：AtomS3R のアプリ領域の空きは 9%、CYD は 19%。

## `SAVE_CONFIG`（`configfile.py` の `ConfigAutoSave`、P2、2026-12-20）

- **保存**（`components/klippy/src/save_config.cpp`）：`config_set()`・`config_remove_section()`（本家の `configfile.set()`・`remove_section()`）で決めた設定を、`SAVE_CONFIG` が printer.cfg の終わりの `#*# <---------------------- SAVE_CONFIG ---------------------->` の欄に書く。本家と同じく、本体の同じ項目は `#` でコメントにし、新しいファイルを `printer_autosave.cfg` に書いてから、古いファイルを `printer-YYYYMMDD_HHMMSS.cfg` に、新しいファイルを printer.cfg に名前を変え、再起動する。保存するものが無ければ何もしない。今のところ設定を残すのは `PID_CALIBRATE` だけ（`control`、`pid_Kp`・`pid_Ki`・`pid_Kd`）
- **読み込み**（`configfile.cpp`）：本家と同じく、本体と `#*#` の欄の両方にある項目は本体を使う（前は欄の方を使っていた）。欄の下を手で書き換えた（`#*# ` で始まらない行がある）ときは欄を読まず、`SAVE_CONFIG` は「Existing config autosave is corrupted」で断る
- **状態**：`configfile` の `save_config_pending`・`save_config_pending_items`（Mainsail の「SAVE CONFIG」ボタン）
- **置き場所**：`Printer::set_config_store()`。ESP32 は printer.cfg を読んだところ（内部の `/data/config` か microSD）。内部のフラッシュに書くあいだは klippy のタスクが止まるので、先に移動が終わるのを待つ
- **本家との違い**：ESP32 は時計が合っていない（SNTP が無く、起動のたびに 1970 年から数える）ので、古いファイルの名前がぶつかったら `_2`、`_3` を付ける。再起動はボードの再起動

本家との比較：`tools/klipper_ref/save_config.py` が本家の `configfile.py`（`ConfigAutoSave`）を MCU なしで直接動かし、`build/host/save_config_test` が同じ printer.cfg と設定でこちらを動かす。`tools/klipper_ref/compare_save_config.py` が、読み込んだ欄、`save_config_pending_items`、エラー、書いたファイルを 1 文字ずつ比べる。7 ケース（新しい欄、上書きと削除、本体が勝つ重複、新しいセクションだけの欄、壊れた欄、保存するものが無い、削除だけ）が一致する。

```sh
ninja -C build/host save_config_test && python3 tools/klipper_ref/compare_save_config.py
```

容量：AtomS3R のアプリ領域の空きは 8%、CYD は 18%。


## `SET_GCODE_OFFSET`、`[firmware_retraction]`、`[exclude_object]`（P2、2026-12-28）

- **`SET_GCODE_OFFSET`**（`gcode_move.cpp`）：X・Y・Z・E と `_ADJUST`、`MOVE`、`MOVE_SPEED`。Mainsail の Z の微調整はこの命令を送り、`gcode_move` の `homing_origin` を表示する
- **`[firmware_retraction]`**（`firmware_retraction.cpp`）：G10・G11、`SET_RETRACTION`、`GET_RETRACTION`
- **`[exclude_object]`**（`exclude_object.cpp`）：`EXCLUDE_OBJECT` と `_DEFINE`・`_START`・`_END`。最初に取り消したときから次のファイルまで、G-code の移動はすべて `move_with_transform()` を通り、取り消したものの中の移動を捨てる
- **メモリと負荷**：物の輪郭は点が多いので PSRAM に置く（`mcu_link/psram_first.hpp`）。`objects` は変わるたびに新しいリストを作り、Moonraker は同じリストなら JSON にせず飛ばす
- **押し出しの無い機械では効かない**：取り消したあと、E の動きを 5 回見てから移動を捨て始める（本家と同じ）。ペンプロッタの G-code では `EXCLUDE_OBJECT` は受け付けるが、描画は続く
- **本家との違い**：`CENTER`・`POLYGON` が JSON として読めないとき、本家は内部エラーで停止するが、こちらはその命令のエラーだけにする
- **`[include]`**（`configfile.cpp`）：解析だけあって、ファイルを読む所がつながっていなかった。`set_config_store()` を `load_config()` の前に呼び、printer.cfg と同じ場所から読む。`*`・`?`・`[a-z]` は本家の `glob` と同じで、名前順。`SAVE_CONFIG` は、include したファイルにある項目を本家と同じく断る

一緒に直した違い（どれも本家と同じ動きになった）

- 範囲外などで移動が失敗しても、G-code の座標が失敗した先のまま残っていた。失敗したらヘッドの位置に戻す（`gcode:command_error`）
- 原点復帰のあとも G92 のずれが残っていた。復帰した軸のずれは消し、`SET_GCODE_OFFSET` の分だけ残す
- `homing_origin` が `SET_GCODE_OFFSET` の値ではなかった。E の座標（M114、`gcode_position`、G2/G3）に M221 の割合が入っていなかった
- `GET_POSITION` に `kinematic`、`gcode`、`gcode base`、`gcode homing` の行と E を足した
- 状態の `toolhead.position`、`motion_report` の `live_position` の E と `live_extruder_velocity` が常に 0 だった（2026-12-29、実機での試験で見つけた）

本家との比較：`tools/klipper_ref/cases/slicer.cfg` で 11 ケース（`gcode_offset*`、`retraction*`、`exclude_object*`。本家の試験 `exclude_object.test` の G-code も含む）、`include.cfg` で `kinematics.gcode` が一致する。`compare_save_config.py` も include の 2 ケースを足して 9 ケース一致する。今までの 48 ケースもすべて一致する。

印刷中の取り消し、移動の失敗、次のファイルでの解除は `slicer_test` で試す（仮想 MCU、約 1 分）。

```sh
ninja -C build/host slicer_test && ./build/host/slicer_test
```

容量：AtomS3R のアプリ領域の空きは 7%、CYD は 17%。

### 基板での確認（2026-12-29、ESP32-S3-LCD2.8）

**仮想 MCU**（試験用に `[extruder]`、`[exclude_object]`、`[firmware_retraction]` を足した設定）：

- 2 個のうち 1 個を印刷中に取り消すと、ヘッドはそこへ行かなくなる。次のファイルでは解除される
- 印刷中の `SET_GCODE_OFFSET Y=30`、一時停止、再開、中止、G10/G11 を含む印刷、移動の失敗後の座標
- Z の `SET_GCODE_OFFSET` は `homing_origin` の値だけを見た（Z は動かしていない）

**SKR Pico の実機**（pochitron2、いつもの設定。上の 3 つの設定は無い）：

- センサレスの原点復帰、`rect_78x54.gcode`（14.6 秒）、`akbrobot_card.gcode`（137.2 秒、仮想 MCU では 135.7 秒）がエラーなしで完了。動きの途切れ（`stalls`）は 0
- 紙の上の仕上がりに問題なし
- 内部 RAM は [design.md](design.md) 10 章

まだ試していないもの：押し出し機のある実機、Z の微調整で実際に Z を動かすこと、実際のスライサーの G-code。

## 時計とコンソールの時刻（2026-12-29）

基板の時計は 1970 年から始まったままで、`server.gcode_store` はどの行にも読み出したときの時刻を付け、送った命令も「応答」にしていた。

- **NTP**（`wifi_setup.cpp`）：WiFi につながったら時計を合わせ、その後は 1 時間ごとに合わせる。menuconfig の `PLOTTER_NTP_SERVER`（既定 `pool.ntp.org`、空なら合わせない）と `PLOTTER_TIMEZONE`（既定 `JST-9`。FAT のファイル日時は現地時刻なので要る）。アクセスポイントだけで使うときは合わない
- **`server.gcode_store`**：行ごとに起動からの時間を持ち、返すときに日時へ直す。時計が合う前の行も、合ったあとに読めば正しい日時になる。命令と応答を本家と同じく分ける。JSON の数は 10 桁なので日時は 1 秒単位
- 稼働時間（`system_uptime`）は起動からの時間で計算する。モーターとの通信はもともと `CLOCK_MONOTONIC` なので、時計を合わせても変わらない
- 確認：`moonraker_check.py`（行ごとの時刻と種別を見る）と、ESP32-S3-LCD2.8 の実機（Mac の時計と一致）。時計が合う前に保存したファイルの日時は 1980 年などのまま

容量：AtomS3R のアプリ領域の空きは 6%、CYD は 17%。
