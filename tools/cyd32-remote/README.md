# Pochitron2 Remote（ESP32-2432S032C）

3.2 インチの CYD（Sunton ESP32-2432S032C、静電容量タッチ）を pochitron2 のリモコンにするファームです。中身は JC3248W535 のリモコン（`tools/jc3248-remote`）と同じで、画面の大きさだけが違います。

- 画面：本体の CYD と同じタッチ画面（`components/ui`、320×240）。5 つのタブ（Status、Files、Move、Macros、System）が使えます
- 通信：WiFi で本体の Moonraker 互換 API につなぎ、Mainsail と同じ WebSocket で状態を受け取って命令を送ります（`components/plotter_remote`）
- Klipper の計算はしません
- microSD カード：Files タブに `microSD` フォルダとして出ます（下記）
- 音：ボタンやタブを押すと短く「ピッ」と鳴り、印刷が終わってヘッドが止まると短いファンファーレが鳴ります（スピーカーは SPEAK コネクタ、GPIO26 の DAC から正弦波）。音量は menuconfig の `CYD board` → `Speaker volume`（既定 30%）

できることと設定（WiFi、本体のアドレス）は `tools/jc3248-remote/README.md` と同じです。

## ボード

| 部品 | ピン |
| --- | --- |
| 画面 ST7789（240×320、横向きで表示） | SPI2：SCLK 14、MOSI 13、MISO 12、CS 15、DC 2、バックライト 27 |
| タッチ GT911 | I2C：SDA 33、SCL 32、RST 25、INT 21（アドレス 0x5D、だめなら 0x14） |
| スピーカー | GPIO26（DAC チャンネル 2 → 板のアンプ） |
| microSD | SPI3：SCK 18、MISO 19、MOSI 23、CS 5（`components/cyd_board/src/cyd_sd.cpp`） |

ESP32（PSRAM なし、フラッシュ 4MB）です。ピンは `components/cyd_board` で、menuconfig の `CYD board` → `Board` を `ESP32-2432S032C` にすると使います（`sdkconfig.defaults` で選択済み）。

## microSD カード

FAT32 のカードを挿して起動すると、カードの G-code（`.gcode`、`.gco`、`.g`、`.nc`。3 階層までのフォルダの中も）が Files タブの `microSD` フォルダに出ます。ファイルをタップするとメニューが出ます。

| ファイル | Print | コピー | Delete |
| --- | --- | --- | --- |
| 本体のファイル | そのまま印刷 | **To microSD**：カードの一番上に保存 | 本体から削除 |
| microSD のファイル | 本体の一番上に送り、届いたら印刷 | **To plotter**：本体の一番上に送るだけ | カードから削除 |

- 削除の前には必ず確認します。印刷中・一時停止中のファイルは削除できません
- 送り先に同じ名前のファイルがあると、上書きする前に確認します（本体側は Files タブを開いた時の一覧で判断）
- 送受信は Mainsail と同じ API（`/server/files/upload`、`/server/files/gcodes/...`）で、本体側の変更はいりません。送っている間は Files タブの見出しに進み具合、終わると通知を出します
- 長いファイル名を使うため、`sdkconfig.defaults` で FATFS の LFN を有効にしています

## 書き込み

```sh
cd tools/cyd32-remote
idf.py -B ../../build/remote_cyd32 set-target esp32
idf.py -B ../../build/remote_cyd32 menuconfig   # Pochitron2 Remote → WiFi password
idf.py -B ../../build/remote_cyd32 -p /dev/cu.usbserial-XXXX flash monitor
```

初回は WebSocket クライアント（`espressif/esp_websocket_client`）を Espressif の部品の登録所から取ってきます（`managed_components/`、git には入れません）。

## 実機で合わせるところ

既定値で、画面の向き・色、タッチの位置、音を実機で確認しました（2026-12-18）。別の版のボードで画面の向き・色やタッチの位置がずれていたら、menuconfig の `CYD board` で変えます。

| 症状 | 変える項目 |
| --- | --- |
| 画面が上下逆 | `Display MADCTL` を 0x60 → 0xA0 |
| 赤と青が入れ替わる | `Display MADCTL` に 0x08 を足す（0x68 など） |
| 黒が白に見える | `Invert display colors` を切る |
| 画面が乱れる | `Display SPI clock` を下げる（既定 24MHz） |
| タッチが左右逆 | `Touch: mirror X` |
| タッチが上下逆 | `Touch: mirror Y` |
| タッチの縦横が違う | `Touch: swap X and Y` |
| タッチの位置の確認 | `Show a dot where the screen is touched` |

起動ログ（`monitor`）に `cyd: GT911 "911" at 0x5D, 240x320` のように出れば、タッチの部品は見えています。
