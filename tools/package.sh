#!/bin/bash
# Packs the pi32v2 build into build/package with SHA-256 sums. Every image is DO-NOT-FLASH.
# Needs a read-only research checkout for the lab UFW (copied to a temp dir, never modified):
#   RESEARCH=/path/to/jieli-ble-badge-research tools/package.sh
set -euo pipefail
cd "$(dirname "$0")/.."
RESEARCH=${RESEARCH:?set RESEARCH to a checkout of ElectronicCats/jieli-ble-badge-research}
in=build/pi32v2 out=build/package
rm -rf "$out"; mkdir -p "$out"
cp "$in/sdk.elf" "$out/DO-NOT-FLASH-opene87-e87.elf"
cp "$in/opene87-app-sections.bin" "$out/DO-NOT-FLASH-opene87-e87-app.bin"
cp "$in/sdk.map" "$out/opene87-e87.map"
cp "$in/segment_list.txt" "$out/opene87-e87-segments.txt"
cp "$in/opene87-frames.txt" "$out/opene87-e87-stack-frames.txt"
python3 tools/mem_report.py "$in" > "$out/opene87-e87-memory.md"
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
cp -R "$RESEARCH/tools/ufw-repack/." "$tmp/tool/"
cp "$RESEARCH/firmware/custom-fw-ac707n.ufw" "$tmp/base.ufw"
( cd "$tmp" && python3 tool/swap_app.py base.ufw "$OLDPWD/$in/opene87-app-sections.bin" lab.ufw ) > "$out/lab-ufw-swap.log"
PYTHONPATH="$tmp/tool" python3 tools/verify_ufw.py "$tmp/lab.ufw" "$in/opene87-app-sections.bin" "$tmp/base.ufw" > "$out/lab-ufw-verify.log"
cp "$tmp/lab.ufw" "$out/DO-NOT-FLASH-opene87-e87-LAB.ufw"
cat > "$out/DO-NOT-FLASH.txt" <<'TXT'
READ BEFORE FLASHING ANY FILE IN THIS DIRECTORY.

These are unofficial OpenE87 build artifacts. The LAB UFW reuses the container,
bootloader, chipkey (0x9847) and flash geometry of the research repo's
custom-fw-ac707n.ufw. It was written successfully to one E87 with advertising PID 1638,
but your unit may differ (board revision, chipkey, partition map). There is no
guaranteed way back to the vendor firmware. See docs/FLASHING.md. No warranty.
TXT
( cd "$out" && shasum -a 256 DO-NOT-FLASH-* opene87-e87* lab-ufw-* > SHA256SUMS )
cat "$out/SHA256SUMS"
