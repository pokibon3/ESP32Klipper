# 本家 Klipper との突き合わせ

同じ printer.cfg と G-code から、本家 Klipper（`third_party/klipper`）と ESP32Klipper が MCU に送る命令を比べます。どちらもバッチモードで動かすので、MCU はいりません。

```sh
python3 tools/sim_mcu/build.py      # MCU の辞書 build/sim_mcu/klipper.dict
ninja -C build/host batch_host      # ESP32Klipper のバッチモード
python3 tools/klipper_ref/compare.py <printer.cfg> <file.gcode>
```

出力は `build/cmp/` に置きます（`<名前>.klipper.txt` と `<名前>.esp32klipper.txt`、G-code の返答は `.responses`）。MCU への命令と、G-code の返答（`// ...`、`!! ...`）の両方を比べ、一致すれば終了コード 0 です。本家の返答のうち、1 行ごとの `ok` と、起動・終了時の `Klipper state` は G-code 端末（pty）向けのものなので除きます。

`[delayed_gcode]` を 0 より大きい時間で予約すると、本家のバッチモードではファイルを読む速さで実行の時刻が変わるので、比べるのは取り消し（`DURATION=0`）とエラーだけにします（時刻は `delayed_gcode_test` で試す）。

本家のバッチモードは G-code のエラーで終わる（終了コード 255）ので、エラーの返答を試すときは、エラーになる行を最後の 1 行にします。

`cases/` は返答と、本体にない機能（円弧など）を試すための設定と G-code です。エラーで終わる本家は、その時点でまだ送っていないステップを捨てるので、エラーは動きと別のファイルにします。

```sh
python3 tools/klipper_ref/compare.py tools/klipper_ref/cases/messages.cfg tools/klipper_ref/cases/messages.gcode
python3 tools/klipper_ref/compare.py tools/klipper_ref/cases/messages.cfg tools/klipper_ref/cases/respond_error.gcode
python3 tools/klipper_ref/compare.py tools/klipper_ref/cases/messages.cfg tools/klipper_ref/cases/malformed.gcode
python3 tools/klipper_ref/compare.py tools/klipper_ref/cases/messages.cfg tools/klipper_ref/cases/delayed_gcode.gcode
python3 tools/klipper_ref/compare.py tools/klipper_ref/cases/messages.cfg tools/klipper_ref/cases/arcs.gcode
python3 tools/klipper_ref/compare.py tools/klipper_ref/cases/messages.cfg tools/klipper_ref/cases/arcs_error.gcode
python3 tools/klipper_ref/compare.py tools/klipper_ref/cases/fan.cfg tools/klipper_ref/cases/fan.gcode
python3 tools/klipper_ref/compare.py tools/klipper_ref/cases/fan_hw.cfg tools/klipper_ref/cases/fan.gcode
python3 tools/klipper_ref/compare.py tools/klipper_ref/cases/fan.cfg tools/klipper_ref/cases/fan_end.gcode
python3 tools/klipper_ref/compare.py tools/klipper_ref/cases/fan_hw.cfg tools/klipper_ref/cases/hwpin.gcode
python3 tools/klipper_ref/compare.py tools/klipper_ref/cases/messages.cfg tools/klipper_ref/cases/nofan.gcode
python3 tools/klipper_ref/compare.py tools/klipper_ref/cases/servo.cfg tools/klipper_ref/cases/servo.gcode
python3 tools/klipper_ref/compare.py tools/klipper_ref/cases/servo.cfg tools/klipper_ref/cases/servo_error.gcode
python3 tools/klipper_ref/compare.py tools/klipper_ref/cases/gear_ratio.cfg gcodes/square.gcode
python3 tools/klipper_ref/compare.py tools/klipper_ref/cases/force_move.cfg tools/klipper_ref/cases/force_move.gcode
python3 tools/klipper_ref/compare.py tools/klipper_ref/cases/messages.cfg tools/klipper_ref/cases/force_move_nocfg.gcode
python3 tools/klipper_ref/compare.py tools/klipper_ref/cases/tmc2208.cfg gcodes/square.gcode
python3 tools/klipper_ref/compare.py tools/klipper_ref/cases/tmc2208.cfg tools/klipper_ref/cases/tmc2208.gcode
python3 tools/klipper_ref/compare.py tools/klipper_ref/cases/tmc2208.cfg tools/klipper_ref/cases/tmc2208_error.gcode
python3 tools/klipper_ref/compare.py tools/klipper_ref/cases/corexz.cfg tools/klipper_ref/cases/kinematics.gcode
python3 tools/klipper_ref/compare.py tools/klipper_ref/cases/hybrid_corexy.cfg tools/klipper_ref/cases/kinematics.gcode
python3 tools/klipper_ref/compare.py tools/klipper_ref/cases/messages.cfg tools/klipper_ref/cases/kinematics.gcode
python3 tools/klipper_ref/compare.py tools/klipper_ref/cases/pwm_tool.cfg tools/klipper_ref/cases/pwm_tool.gcode
python3 tools/klipper_ref/compare.py tools/klipper_ref/cases/enable_shared.cfg tools/klipper_ref/cases/force_move.gcode
python3 tools/klipper_ref/compare.py tools/klipper_ref/cases/extruder.cfg tools/klipper_ref/cases/extruder.gcode
python3 tools/klipper_ref/compare.py tools/klipper_ref/cases/extruder.cfg tools/klipper_ref/cases/extruder_cmds.gcode
python3 tools/klipper_ref/compare.py tools/klipper_ref/cases/extruder.cfg tools/klipper_ref/cases/extruder_error.gcode
python3 tools/klipper_ref/compare.py tools/klipper_ref/cases/extruder.cfg tools/klipper_ref/cases/extruder_pa_error.gcode
python3 tools/klipper_ref/compare.py tools/klipper_ref/cases/messages.cfg tools/klipper_ref/cases/extruder_none.gcode
python3 tools/klipper_ref/compare.py tools/klipper_ref/cases/input_shaper.cfg tools/klipper_ref/cases/input_shaper.gcode
python3 tools/klipper_ref/compare.py tools/klipper_ref/cases/input_shaper.cfg tools/klipper_ref/cases/input_shaper_type_error.gcode
python3 tools/klipper_ref/compare.py tools/klipper_ref/cases/input_shaper.cfg tools/klipper_ref/cases/input_shaper_damping_error.gcode
python3 tools/klipper_ref/compare.py tools/klipper_ref/cases/input_shaper.cfg tools/klipper_ref/cases/input_shaper_mzv_error.gcode
python3 tools/klipper_ref/compare.py tools/klipper_ref/cases/input_shaper.cfg tools/klipper_ref/cases/input_shaper_pulses_error.gcode
python3 tools/klipper_ref/compare.py tools/klipper_ref/cases/heaters.cfg tools/klipper_ref/cases/heaters.gcode
for e in range t tneg wait bed sensor pid pid_target pid_range m221; do
  python3 tools/klipper_ref/compare.py tools/klipper_ref/cases/heaters.cfg tools/klipper_ref/cases/heaters_${e}_error.gcode
done
python3 tools/klipper_ref/compare.py tools/klipper_ref/cases/include.cfg tools/klipper_ref/cases/kinematics.gcode
for g in gcode_offset gcode_offset_error retraction retraction_speed_error retraction_length_error \
    exclude_object exclude_object_abs exclude_object_g10 exclude_object_m486 exclude_object_error exclude_object_name_error; do
  python3 tools/klipper_ref/compare.py tools/klipper_ref/cases/slicer.cfg tools/klipper_ref/cases/$g.gcode
done
python3 tools/klipper_ref/compare.py tools/klipper_ref/cases/temperature_sensors.cfg tools/klipper_ref/cases/temperature_sensors.gcode
python3 tools/klipper_ref/compare.py tools/klipper_ref/cases/temperature_sensors2.cfg tools/klipper_ref/cases/temperature_sensors.gcode
```

`--ignore-pins ピン,ピン` は、そのピンの MCU オブジェクト（設定と命令）を比べません。ESP32Klipper にまだ無い部分を除くときに使います（今のケースでは使っていません）。

oid は名前に置き換えて比べますが、温度センサーの `query_analog_in` の `clock` は oid の番号で決まる（`oid × 0.01` 秒ずらす）ので、oid の番号も本家と同じでないと一致しません。本家と同じく、ピンと ADC の oid は MCU の設定を作るときに、printer.cfg のセクションの順、最後にツールヘッド（ステッパーの enable ピン、押出機のヒーター）の順で割り当てます。

バッチモードでは温度の報告が来ないので、ヒーターの制御（PWM）と `verify_heater` は比べられません。これは `build/host/heater_test`（シミュレーションの MCU。ADC は約 25℃、`sim_heater` でヒーターにつながると温まる）で試します。

**注意**：本家はバッチモードでも一部のタイマー（先読みの準備など）を実時間で動かすので、パソコンが忙しいと、まれに本家の側の出力が変わり、比較が一致しないことがあります（2026-12-19 に四角形で 20 回に 1 回ほど。ESP32Klipper の側は 20 回とも同じだった）。一致しないときは、もう一度走らせて確かめます。

| ファイル | 内容 |
| --- | --- |
| `klipper_batch.py` | 本家をバッチモードで動かし、命令を文字にする。初回に `build/klippy_env`（Python の部品）を作り、`c_helper.so` を Mac 用にビルドする |
| `compare.py` | 両方を動かして比べる |
| `run_klippy.py` | klippy.py を動かす。終わりにシリアルキューが空になるのを待つ（本家のバッチモードは出力の終わりが抜けることがある）。`KLIPPY_RESPONSES=<ファイル>` で G-code の返答を書き出す |
| `shim/` | 本家の C コードを macOS でビルドするための代わりのヘッダ |

詳しくは `docs/development.md` の「本家 Klipper との突き合わせ」。

## SAVE_CONFIG（compare_save_config.py）

バッチ実行では `SAVE_CONFIG` のファイルの書き込みと再起動を比べられないので、別に比べる。`save_config.py` は本家の `configfile.py` の `ConfigAutoSave` を MCU なしで直接動かし（printer.cfg の写しを読み、`set()`・`remove_section()` をして `SAVE_CONFIG`）、`build/host/save_config_test` は同じことをこちらで行う。`python3 tools/klipper_ref/compare_save_config.py` が両方を走らせて、読み込んだ欄、`save_config_pending_items`、エラー、書いたファイルを比べる。

## TMC のレジスタの値（tmc_regs.py）

バッチ実行ではドライバーへの書き込みが送られないので、レジスタの値は別に比べる。`python3 tools/klipper_ref/tmc_regs.py --check <printer.cfg>` は、本家の `tmc2208.py`・`tmc2209.py` を MCU との通信だけ差し替えて動かし、`build/host/tmc_regs`（こちらの値）と並べる。`--check` なしなら本家の値だけを出す。
