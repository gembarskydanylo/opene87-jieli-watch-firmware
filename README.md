# OpenE87: open-source firmware for the JieLi E87 round smart badge / kids smartwatch

**OpenE87** is unofficial, open-source replacement firmware for the cheap **JieLi AC707N / BR35
"E87"** round LCD badge-watch (360×360 touch screen, two buttons, Bluetooth LE), sold under many
names as a smart badge, e-badge, anime/otaku badge or kids smartwatch and normally used with the
**ZRun** app. It comes with Android/iOS phone apps (Flutter) to set the time and upload photos,
and a Python BLE flasher that installs it over the air, with no cable and no opening the case.

Features: digital and photo watch faces, stopwatch, timer, calculator, five small games (falling
blocks, snake, 2048, glide, tic-tac-toe), settings, low-battery and charging handling, software
watchdog with boot-loop safe mode, and a two-button **RECOVERY** mode so a new build can always be
sent over Bluetooth while OpenE87 is running. UI is built with **LVGL 8** on the JieLi SDK.

**Keywords:** E87 watch firmware, JieLi AC707N, BR35, AC707N custom firmware, E87 smart badge,
round LCD badge hack, ZRun watch alternative firmware, Qix BLE OTA, RCSP, LVGL smartwatch,
DIY kids watch, open-source smartwatch firmware, cheap AliExpress smartwatch custom firmware.

> ⚠️ **This is a hobby project, not a product. Flashing replaces the vendor firmware. There is no
> guaranteed way back, and you can brick your watch. Use it only on hardware you own, at your
> own risk. No warranty of any kind (see [LICENSE](LICENSE)).**

![screens](preview/sky-menu.png)

## What is in the box

| Path | What |
|---|---|
| `firmware/core/` | Platform-independent C99 core: time zones and DST, clock, power, storage, games (falling blocks, snake, 2048, glide, tic-tac-toe), calculator, photo store, phone protocol, BLE link state machine, watchdog/boot guard |
| `firmware/ui/` | LVGL 8 user interface (`opene87_os.c`) and the JieLi port layer |
| `firmware/port/` | Host port used by the tests (simulated NOR flash, RTC, battery, buttons) |
| `firmware/sdk/` | `apply_opene87.py` patches a JieLi SDK checkout to build OpenE87; `build_in_vm.sh` runs the build in an isolated VM |
| `tests/` | Host test suite (ASan/UBSan/TSan) for the core and the full UI, plus screenshot generator |
| `preview/` | Screenshots rendered by the host simulator (`preview/index.html`) |
| `mobile/opene87_app/` | Flutter app (Android/iOS): time sync, settings, photo upload |
| `ios/OpenE87Watch.swiftpm/` | Native SwiftUI prototype app + interop tests |
| `tools/` | Photo converter (`dwph.py`), UFW packaging/verification, memory report |
| `tools/flasher/` | BLE flasher (Qix OTA) and time-sync tool for macOS/Linux (Python + bleak) |
| `docs/FLASHING.md` | How to install and how RECOVERY works. **Read it before flashing.** |

The phone app UI is in Ukrainian for now. Pull requests with translations are welcome.

## Is this for my watch?

Tested on **one** unit. Check that yours matches before flashing:

- JieLi AC707N (BR35), 360×360 round RGB565 QSPI display, AXS5106L touch, 2 ADKEY buttons, 4 MB NOR
- Vendor firmware 11.1.1.1, companion app ZRun
- BLE manufacturer data `0x6DB3`, **PID 1638** (last two bytes of that advert, little-endian)
- RCSP reports `jl_sdk_ac697_publish`, VID 0x0002 / PID 0x008B, uboot V_3.1.3.0

Units with **PID 1558** are what the upstream research repo targets; the same image container
(chipkey 0x9847) worked on our 1638 unit, but other revisions may differ. If your badge is not
an AC707N/BR35 E87, do not flash.

## Quick start: run the tests and the simulator (no watch needed)

macOS or Linux with a C compiler:

```bash
tests/build_lvgl.sh      # once: builds LVGL 8.3.11 for the host
tests/run.sh             # core + UI + stability tests under sanitizers
python3 tests/screens.py # regenerates preview/*.png
```

Phone app tests: `mobile/run_tests.sh` (needs Flutter), iOS core: `ios/tests/run.sh` (macOS).

## Building the firmware

OpenE87 is built on top of JieLi's public SDK and the badge port from
[ElectronicCats/jieli-ble-badge-research](https://github.com/ElectronicCats/jieli-ble-badge-research)
(MIT). **The JieLi SDK, the pi32v2 toolchain and the JieLi post-build tools are not included
here**; fetch them from their sources under their own terms.

1. Follow the research repo's
   [build guide](https://github.com/ElectronicCats/jieli-ble-badge-research/blob/main/docs/build-badge-firmware.md)
   (`scripts/setup-badge-build.sh`). You need the SDK at commit `d0167685` with
   `patches/badge/badge-menu.patch` applied, and the toolchain in `/opt/jieli`.
   We build inside a Linux VM with no USB passthrough so nothing can be flashed by accident.
2. Copy the SDK, then apply OpenE87 to the copy:
   ```bash
   python3 firmware/sdk/apply_opene87.py /path/to/SDK-copy firmware
   cd /path/to/SDK-copy && make -j4 BOARD=e87 MENU=1 OPENE87=1 RUN_POST_SCRIPT=/bin/true
   ```
   `RUN_POST_SCRIPT=/bin/true` disables the SDK's auto-download step.
   `firmware/sdk/build_in_vm.sh` does the same inside a Lima VM (`LIMA_HOME=... VM=...`) and
   extracts `sdk.elf` and `opene87-app-sections.bin` into `build/pi32v2/`.
3. Package an OTA image:
   ```bash
   RESEARCH=/path/to/jieli-ble-badge-research tools/package.sh
   ```
   This swaps the OpenE87 app into the research repo's `custom-fw-ac707n.ufw` (temporary copy) and
   verifies that only the app slot and its CRCs changed. Result: `build/package/` with
   `SHA256SUMS`.

> Note: the source tree was renamed to OpenE87 after the last image that ran on hardware was
> built. Host tests pass after the rename, but the pi32v2 build has not been re-run yet; please
> open an issue if the SDK build fails.

## Flashing

See **[docs/FLASHING.md](docs/FLASHING.md)**. In short: charge the watch, put it in RECOVERY
(OpenE87) or keep it on the stock firmware, then run `tools/flasher/e87_qix_flash.py` with the
image's SHA-256 and your watch's MAC. The flasher refuses to run without an explicit same-day
approval variable, a dry run is available, and it only talks to the one MAC you give it.

## Using the watch

- Tap the face to open the menu; swipe left/right between pages. Button 1 goes back to the face.
- **Settings**: one setting per screen, change with − / +. *Reset records* needs + twice.
- **Phone / Bluetooth** page: Bluetooth is on only while this page is open (battery). The phone
  apps write only to devices whose name starts with `OpenE87`, so they never touch stock firmware.
- **RECOVERY**: hold **both buttons for 3 seconds**. Bluetooth and the OTA server stay on with no
  idle timeout until you leave the page.

## Credits

- [ElectronicCats/jieli-ble-badge-research](https://github.com/ElectronicCats/jieli-ble-badge-research)
  (MIT): badge port, Qix OTA protocol, UFW tools, JieLi auth cipher (`tools/flasher/jl_auth_min.py`
  is an excerpt of it).
- [LVGL](https://lvgl.io) 8.3.11 (MIT), vendored in `third_party/`.
- [universal_ble](https://pub.dev/packages/universal_ble) (BSD-3) for the Flutter app,
  [bleak](https://github.com/hbldh/bleak) (MIT) for the Python tools.

Not affiliated with JieLi, Electronic Cats or the watch vendor. Trademarks belong to their owners.

## License

[MIT](LICENSE) for the code in this repository. Third-party parts keep their own licenses
(see [NOTICE.md](NOTICE.md)).
