# Flashing OpenE87 onto an E87

> ⚠️ Read all of this first. Flashing rewrites the watch's code partition. If the new image does
> not boot, the watch may be bricked: the E87 has no USB data connection on the charging cable,
> no reset button, and opening the case is the only way to reach the chip's debug pads.
> Nobody has a verified full backup of a PID 1638 unit, and the vendor OTA server has no image
> for it. You do this at your own risk. No warranty.

## What has been verified

- One E87 (PID 1638, vendor fw 11.1.1.1) was flashed from **stock firmware** over BLE with the
  Qix OTA path the vendor app uses (`C0 REQ_UPDATE → C2 chunks → C5 result`), and booted OpenE87.
- Later builds were flashed onto the same watch **from OpenE87** using RECOVERY, several times.
- The image container is the research repo's `custom-fw-ac707n.ufw` (chipkey 0x9847, built for
  PID 1558) with only the app replaced. Evidence suggests 1638 units share that chipkey, but it
  is not proven for every revision.

## What RECOVERY is (and is not)

RECOVERY is a page **inside OpenE87**: hold both buttons for 3 s and it turns Bluetooth and the
Qix OTA server on with no idle timeout. It lets you replace a working-but-unwanted OpenE87 build.
It is **not** a bootloader: if a build cannot boot or hangs before the UI runs, RECOVERY cannot
help. OpenE87 also has a software watchdog and a boot-loop guard (safe mode), but these reduce
risk, they do not remove it.

## Requirements

- macOS or Linux with Bluetooth, Python 3.10+ and `pip install bleak`
  (on macOS the terminal or app running Python needs Bluetooth permission).
- The watch charged to **at least 50 %** (the flasher refuses below `--min-battery`).
- Your watch's Bluetooth MAC (shown in the vendor app, or in the `0x6DB3` manufacturer data of
  its advert). Put it in `E87_MAC`. The tools never connect to any other device.
- A packaged `.ufw` (see README, *Building the firmware*) and its SHA-256 from `SHA256SUMS`.
- Phone Bluetooth off (the watch is invisible while connected to the phone).

## Steps

1. Put the watch in update mode:
   - **Stock firmware**: just keep it awake, not connected to the phone.
   - **OpenE87**: hold both buttons for 3 s → the screen shows `RECOVERY`.
     Stay on that page during the whole transfer (leaving it turns Bluetooth off).
2. Dry run (connects, authenticates, reads the battery level, writes nothing):
   ```bash
   cd tools/flasher
   export E87_MAC=AA:BB:CC:DD:EE:FF
   export E87_OWNER_FLASH_APPROVED=$(date +%F)   # deliberate same-day opt-in
   python3 e87_qix_flash.py ../../build/package/DO-NOT-FLASH-opene87-e87-LAB.ufw \
       --sha256 <sha256 from SHA256SUMS> --dry-run --scan-time 60
   ```
3. Real write: the same command without `--dry-run`. A transfer takes about 8 minutes. Do not
   move the watch away or close the laptop. A dropped link resumes at the same offset.
   On `result 00` the watch reboots into the new firmware.
4. A JSON log (`qix-flash-dry.json` / `qix-flash-real.json`) is written to `--outdir`.

## After flashing

- Set the clock from the phone app (Phone/Bluetooth page on the watch), or with
  `tools/flasher/opene87_time_sync.py` (uses this computer's time zone; override with
  `DW_TZ_MIN` and `DW_DST`).
- macOS caches the GATT table of the stock firmware. If the Mac cannot talk to OpenE87 after a
  flash, forget the device in Bluetooth settings first.

## If something goes wrong

- Hang with dead buttons: unplug the charger and let the battery run flat, then charge; the watch
  boots again from power-on.
- No Bluetooth while on the charger: unplug it; Bluetooth starts only on a healthy battery.
- Does not boot at all: there is no software path back. The remaining option is opening the case
  and using JieLi's wired tools on the debug pads, which this project does not cover.
