# Pochitron2 Remote（JC3248W535）

Guition JC3248W535 を pochitron2 のリモコンにするファームです。画面は、JC3248W535 でプロッタを動かすときと同じタッチ画面（`components/ui` の 5 つのタブ）をそのまま使います。Klipper の計算はしません。WiFi で本体の Moonraker 互換 API につなぎ、Mainsail と同じ WebSocket で状態を受け取り、命令を送ります。

## できること

| タブ | 内容 |
| --- | --- |
| Status | 状態、ファイル名、進み具合、残り時間、速度、一時停止・再開・取り消し |
| Files | 本体の `gcodes` にあるファイルと microSD カードのファイル（`microSD` フォルダ）。タップでメニュー：印刷、コピー（本体 ↔ microSD）、削除 |
| Move | ジョグ、原点復帰、ペンの上げ下げ、モーターを止める |
| Macros | 本体の `[gcode_macro]` を実行 |
| System | 本体とのつながり、WiFi、非常停止、本体の再起動（Restart） |

- 本体とつながっていないときは、ヘッダーが「Starting」になり、Status タブに理由（WiFi に接続中、本体に接続中）が出ます。
- 本体の G-code のエラー（`!!`）は、赤い帯で出ます。
- ジョグなどは、命令を送るだけで、終わるのを待ちません。
- microSD カード（FAT32、SPI3：CS 10、MOSI 11、SCK 12、MISO 13）の扱いは ESP32-2432S032C のリモコンと同じです（`tools/cyd32-remote/README.md` の「microSD カード」）。削除と上書きは確認してからです。

## 書き込み

```sh
cd tools/jc3248-remote
idf.py -B ../../build/jc3248_remote set-target esp32s3
idf.py -B ../../build/jc3248_remote menuconfig   # Pochitron2 Remote → WiFi password
idf.py -B ../../build/jc3248_remote -p /dev/cu.usbmodemXXXX flash
```

初回は、WebSocket クライアント（`espressif/esp_websocket_client`）を Espressif の部品の登録所から取ってきます（`managed_components/`、git には入れません）。

## 設定（menuconfig の `Pochitron2 Remote`）

| 項目 | 既定値 | 内容 |
| --- | --- | --- |
| WiFi network | `pochitron2` | つなぐ WiFi。画面で選んだものがあれば、そちらを使う |
| WiFi password | （空） | 本体のアクセスポイントのパスワード（本体の画面か `/wifi` ページに出ている） |
| Plotter address | （空） | 本体のアドレス。空なら WiFi のゲートウェイ（本体のアクセスポイントにつないだときは 192.168.4.1）。家の WiFi 経由で使うときは本体のアドレス（例：192.168.1.220）を入れる |
| Plotter port | 80 | |

パスワードは、git に入らない `build/jc3248_remote/sdkconfig` に入ります。

## 画面で WiFi を変える

System → WiFi で一覧から選び、画面のキーボードでパスワードを入れます。選んだものは保存され、再起動しても使います。電源を入れるときに画面を 5 秒押し続けると、保存した WiFi を消して、menuconfig の WiFi に戻ります。

## 本体側

- 本体のアクセスポイントに同時につなげるのは 4 台までです（スマホ、M5StickS3 のリモコン、このリモコンなど）。
- 本体のアクセスポイントは、家の WiFi につないだ後も開いたままにしておきます（`/wifi` ページか menuconfig の `PLOTTER_AP_KEEP_OPEN`）。
