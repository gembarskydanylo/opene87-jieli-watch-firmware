#!/bin/bash
# Native pi32v2 build of OpenE87 inside the isolated Lima VM "e87".
#   - VM: vz, Debian 13 arm64 + Rosetta, mounts: null (no shared folders), no USB/BLE
#     passthrough (VZ offers none). Files go in and out only through tar over limactl.
#   - The reference SDK in the guest (~/SDK, clean d0167685 + badge-menu.patch, already
#     built by the TEST-003 bootstrap) is never modified: work happens in ~/SDK-opene87.
#   - RUN_POST_SCRIPT=/bin/true replaces cpu/br35/tools/download.sh, so no packaging or
#     download tool runs after the link.
# Usage: LIMA_HOME=... firmware/sdk/build_in_vm.sh
set -euo pipefail
cd "$(dirname "$0")/../.."
: "${LIMA_HOME:?set LIMA_HOME to the VM directory}"
LIMACTL=${LIMACTL:-limactl}
VM=${VM:-e87}
out=build/pi32v2
mkdir -p "$out"
sh() { "$LIMACTL" shell --workdir /tmp "$VM" bash -c "$1"; }

sh 'test -s ~/SDK/cpu/br35/tools/sdk.elf && ls /dev | grep -ci usb || true' > "$out/vm-usb-devices.txt"
echo "USB device nodes in guest: $(cat "$out/vm-usb-devices.txt")"

COPYFILE_DISABLE=1 tar -C firmware -cf - core ui sdk | sh 'rm -rf ~/opene87-fw && mkdir ~/opene87-fw && tar -C ~/opene87-fw -xf -'
sh 'set -e; rm -rf ~/SDK-opene87; cp -a ~/SDK ~/SDK-opene87; python3 ~/opene87-fw/sdk/apply_opene87.py ~/SDK-opene87 ~/opene87-fw'
sh 'set -o pipefail; cd ~/SDK-opene87 && ulimit -n 65536 && rm -f cpu/br35/tools/sdk.elf && \
    make -j4 BOARD=e87 MENU=1 OPENE87=1 RUN_POST_SCRIPT=/bin/true 2>&1 | tee ~/opene87-build.log' > "$out/build.log" 2>&1 || {
    tail -40 "$out/build.log"; exit 1; }
sh 'set -e; cd ~/SDK-opene87/cpu/br35/tools; test -s sdk.elf
    bin=/opt/jieli/pi32v2/bin
    $bin/objdump -section-headers -address-mask=0x7ffffff sdk.elf > segment_list.txt
    $bin/nm -S --size-sort sdk.elf > symbols.txt
    secs=(.text .data .data_code .overlay_aec .overlay_aac .ps_ram_data_code .dcache_ram_data .icache_ram_data_code)
    rm -rf /tmp/parts; mkdir /tmp/parts
    for s in "${secs[@]}"; do $bin/objcopy -O binary -j "$s" sdk.elf "/tmp/parts/$s"; done
    for s in "${secs[@]}"; do cat "/tmp/parts/$s"; done > opene87-app-sections.bin
    sha256sum sdk.elf opene87-app-sections.bin > sha256.txt'
sh 'cd ~/SDK-opene87/cpu/br35/tools && tar -cf - sdk.elf sdk.map segment_list.txt symbols.txt opene87-app-sections.bin sha256.txt' |
    tar -C "$out" -xf -
sh 'cd ~/SDK-opene87 && make -s -f Makefile -f ~/opene87-fw/sdk/frames.mk opene87-frames BOARD=e87 MENU=1 OPENE87=1' \
    > "$out/opene87-frames.raw"
python3 - "$out" <<'PY'
import re, sys
out = sys.argv[1]
rows = set()
for l in open(f"{out}/opene87-frames.raw"):
    m = re.search(r"(apps/[^:]+):\d+:\d+: warning: stack frame size of (\d+) bytes in function '(\w+)'", l)
    if m and ("/core/dw_" in m[1] or "opene87_os" in m[1] or "dw_port" in m[1]):
        rows.add((int(m[2]), m[3], m[1]))
with open(f"{out}/opene87-frames.txt", "w") as f:
    for r in sorted(rows, reverse=True):
        f.write(f"{r[0]:5d}  {r[1]:28s} {r[2]}\n")
PY
head -5 "$out/opene87-frames.txt"
grep -c "stack size limit exceeded" "$out/build.log" | sed 's/^/stack warnings: /'
cat "$out/sha256.txt"
