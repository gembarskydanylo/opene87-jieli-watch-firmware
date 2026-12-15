#!/bin/bash
# Builds the host LVGL library (ASan+UBSan) used by the UI tests.
set -eu
cd "$(dirname "$0")/.."
out=build/host/lvgl; mkdir -p "$out"
flags=(-std=c99 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -DLV_CONF_INCLUDE_SIMPLE -Itests/host -Ithird_party/lvgl-8.3.11 -w)
objs=()
while IFS= read -r f; do
  o="$out/$(echo "$f" | tr / _).o"
  if [ ! -f "$o" ] || [ "$f" -nt "$o" ]; then cc "${flags[@]}" -c "$f" -o "$o" & fi
  objs+=("$o")
  while [ "$(jobs -r | wc -l)" -ge 8 ]; do sleep 0.05; done
done < <(find third_party/lvgl-8.3.11/src -name '*.c' | sort)
wait
for o in "${objs[@]}"; do test -f "$o" || { echo "missing $o"; exit 1; }; done
rm -f build/host/liblvgl.a; ar rcs build/host/liblvgl.a "${objs[@]}"
echo "liblvgl.a: ${#objs[@]} objects"
