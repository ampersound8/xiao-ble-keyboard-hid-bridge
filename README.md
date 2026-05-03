# XIAO BLE nRF52840 BLE Keyboard to HID Bridge

Seeed Studio XIAO BLE nRF52840を使って、BLEキーボードの入力をPCへUSB HIDキーボードとして渡すZephyrアプリです。

現在の実装は、HHKB Bluetooth版で以下まで確認しています。

- BLE HIDキーボードのスキャン
- Passkey pairing / bonding
- HID over GATTのBoot Keyboard Input Report購読
- 8バイトBoot Keyboard ReportのUSB HID Keyboard転送

まだ実験段階です。Consumer Control、NKRO、ペアリングリセット用コマンド、複数キーボード対応は今後の作業です。

## 目標構成

```mermaid
flowchart LR
  K["BLE Keyboard<br/>HID over GATT Peripheral"] -->|BLE pairing + notifications| X["XIAO BLE nRF52840<br/>BLE Central + HID bridge"]
  X -->|USB HID Keyboard| P["PC / Mac / Linux"]
```

## 推奨スタック

- OS / SDK: Zephyr
- Board target: `xiao_ble/nrf52840`
- BLE入力側: GATT ClientとしてHID Service UUID `0x1812` を持つキーボードを探す
- PC出力側: USB HID Keyboard
- 永続化: BLE bonding情報をSettings/NVSに保存

## 実装状況

- [x] XIAOをUSB HID KeyboardとしてPCに認識させる
- [x] XIAOをBLE Centralとして起動し、HID Serviceを広告するキーボードを検出する
- [x] キーボードとペアリング/ボンディングする
- [x] HID over GATT ProfileのInput Reportを発見する
- [x] Input Report通知を購読する
- [x] 受け取った8バイトのBoot Keyboard ReportをUSB HID Keyboard Reportへ転送する
- [ ] Consumer Controlキー、NKRO、特殊キー、再接続処理を追加する
- [ ] ペアリングリセット用のシリアルコマンドまたはボタン操作を追加する

## 必要なもの

- Seeed Studio XIAO BLE nRF52840
- Zephyr SDK / west
- BLE HIDキーボード
- USBで接続するPC

## ビルド

このリポジトリ自体にはZephyr SDKやmodulesは含めません。ローカルにZephyr workspaceを用意して、このアプリをビルドしてください。

この開発環境では、Zephyr workspaceを`.zephyrproject`配下に置いています。例:

```sh
cd .zephyrproject
.venv313/bin/west build -p always -b xiao_ble/nrf52840 .. -d ../build -- -DUSE_CCACHE=0
```

生成物:

```text
build/zephyr/zephyr.uf2
build/zephyr/zephyr.hex
build/zephyr/zephyr.elf
```

XIAO BLE nRF52840へ書き込む場合は、ボードをUF2ブートローダーモードにして、`build/zephyr/zephyr.uf2`を書き込みます。

この環境では`ccache`がサンドボックス外へ書き込もうとして失敗するため、ビルド時は`-DUSE_CCACHE=0`を付けています。

## 使い方

1. XIAOをUSBでPCに接続します。
2. BLEキーボードをペアリングモードにします。
3. 初回ペアリング時はシリアルログに表示される6桁PasskeyをBLEキーボードで入力してEnterを押します。
4. ペアリング完了後、BLEキーボード入力がUSB HIDキーボードとしてPCへ送られます。

## ペアリングリセット

現時点では専用コマンドは未実装です。実装予定:

- CDCシリアルから`reset-bonds`を送って`bt_unpair(BT_ID_DEFAULT, NULL)`を実行する
- 起動時のボタン長押しでbond情報を削除する

開発中にbondを完全に消したい場合は、一時的に起動時に`bt_unpair(BT_ID_DEFAULT, NULL)`を呼ぶ処理を入れて書き込みます。

## 重要な注意

BLEキーボードのHID Reportは製品によって形式が違います。多くのキーボードは標準的なBoot Keyboard Reportを出せますが、常に8バイト固定とは限りません。

最初の対応範囲は以下に絞っています。

- 通常キー
- Shift/Ctrl/Alt/GUI修飾キー
- 最大6キー同時押しのBoot Keyboard Report

後で追加するもの:

- 音量/再生停止などのConsumer Control
- 日本語キーボード固有キー
- NKRO Report
- 複数キーボード

## 参考にした一次情報

- [Zephyr XIAO BLE board documentation](https://docs.zephyrproject.org/latest/boards/seeed/xiao_ble/doc/index.html)
- [Zephyr Bluetooth samples](https://docs.zephyrproject.org/latest/samples/bluetooth/bluetooth.html)
- [Zephyr USB HID keyboard sample](https://docs.zephyrproject.org/latest/samples/subsys/usb/hid-keyboard/README.html)
- [Zephyr GATT Client API overview](https://docs.zephyrproject.org/latest/services/connectivity/bluetooth/api/gatt.html)
