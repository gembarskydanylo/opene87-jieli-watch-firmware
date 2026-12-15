# OpenE87 phone app (Flutter)

Android and iOS app for watches running OpenE87: time and time zone sync, watch settings and
photo upload over BLE ([universal_ble](https://pub.dev/packages/universal_ble)).

- `opene87_app/` – the app (`lib/protocol`, `lib/ble`, `lib/session`, `lib/ui`)
- `interop/` – `fw_bridge.c` runs the real firmware protocol code (`../firmware/core`) on the host
  so the Dart protocol is tested against it
- `run_tests.sh` – `flutter analyze` + unit/interop tests; no radio needed

The app only ever writes to devices whose advertised name starts with `OpenE87`, so it cannot send
anything to a watch still on stock firmware. The UI is currently in Ukrainian.

```bash
./run_tests.sh
cd opene87_app && flutter build apk --release
```
