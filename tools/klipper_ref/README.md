# 本家 Klipper との突き合わせ

同じ printer.cfg と G-code から、本家 Klipper（`third_party/klipper`）と ESP32Klipper が MCU に送る命令を比べます。どちらもバッチモードで動かすので、MCU はいりません。

```sh
python3 tools/sim_mcu/build.py      # MCU の辞書 build/sim_mcu/klipper.dict
ninja -C build/host batch_host      # ESP32Klipper のバッチモード
python3 tools/klipper_ref/compare.py <printer.cfg> <file.gcode>
```

出力は `build/cmp/` に置きます（`<名前>.klipper.txt` と `<名前>.esp32klipper.txt`）。一致すれば終了コード 0 です。

| ファイル | 内容 |
| --- | --- |
| `klipper_batch.py` | 本家をバッチモードで動かし、命令を文字にする。初回に `build/klippy_env`（Python の部品）を作り、`c_helper.so` を Mac 用にビルドする |
| `compare.py` | 両方を動かして比べる |
| `run_klippy.py` | klippy.py を動かす。終わりにシリアルキューが空になるのを待つ（本家のバッチモードは出力の終わりが抜けることがある） |
| `shim/` | 本家の C コードを macOS でビルドするための代わりのヘッダ |

詳しくは `docs/development.md` の「本家 Klipper との突き合わせ」。
