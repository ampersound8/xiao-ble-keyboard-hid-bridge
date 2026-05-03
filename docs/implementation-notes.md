# Implementation Notes

## BLE Keyboard Input

BLEキーボードは通常、HID over GATT Profile(HOGP)のPeripheralです。XIAO側はCentralとして接続し、GATT Clientで以下を探します。

- HID Service: `0x1812`
- Protocol Mode: `0x2A4E`
- Report Map: `0x2A4B`
- HID Information: `0x2A4A`
- HID Control Point: `0x2A4C`
- Report: `0x2A4D`
- Boot Keyboard Input Report: `0x2A22`
- Boot Keyboard Output Report: `0x2A32`

最初はProtocol ModeをBoot Protocolにして、Boot Keyboard Input Reportを購読するのが実装しやすいです。

Boot Keyboard Input Reportの標準形式:

```text
byte 0: modifier bits
byte 1: reserved
byte 2: keycode 1
byte 3: keycode 2
byte 4: keycode 3
byte 5: keycode 4
byte 6: keycode 5
byte 7: keycode 6
```

この8バイトはUSB HID Keyboard Reportとほぼ同じ形なので、そのままPCへ転送できます。

## USB HID Output

PC側はまずUSB HID Keyboardとして実装します。

利点:

- PC側のBLEペアリングが不要
- BIOS/ログイン画面でも動きやすい
- デバッグしやすい

後からBLE HID Peripheral出力に変える場合、XIAOは以下の2役を同時に持ちます。

- BLE Central: 物理キーボードへ接続
- BLE Peripheral: PCへHID Keyboardとして広告

## Pairing and Bonding

キーボードによっては暗号化済みリンクを要求します。ZephyrではSMP、bondable、settings保存を有効にします。

`prj.conf`で必要な代表設定:

```text
CONFIG_BT_SMP=y
CONFIG_BT_BONDABLE=y
CONFIG_BT_SETTINGS=y
CONFIG_SETTINGS=y
```

再起動後に同じキーボードへ自動再接続したい場合は、ボンド済みデバイスを列挙して直接接続する処理を追加します。

## Development Order

1. USB HID単体サンプルをXIAOで動かす
2. BLE Centralスキャンでキーボードを見つける
3. 接続とペアリングを通す
4. Boot Keyboard Input Report購読
5. 8バイトReportをUSB HIDへ送る
6. Consumer Controlなどの追加Reportに対応する

