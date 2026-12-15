#!/bin/bash
# Builds the host bridge from the merged firmware sources in ../../firmware (TEST-004)
# (read-only use, nothing there is modified). Host only: no SDK, no flashing.
set -eu
here="$(cd "$(dirname "$0")" && pwd)"
fw="$here/../../firmware"
mkdir -p "$here/../build"
cc -std=c99 -Wall -Wextra -Werror -Wno-unused-parameter -O1 -g \
   -fsanitize=address,undefined -fno-sanitize-recover=all -DHOST \
   -I"$fw/core" -I"$fw/port" "$here/fw_bridge.c" \
   "$fw/core/dw_time.c" "$fw/core/dw_clock.c" "$fw/core/dw_power.c" "$fw/core/dw_store.c" \
   "$fw/core/dw_photo.c" "$fw/core/dw_proto.c" "$fw/port/dw_port_host.c" \
   -o "$here/../build/fw_bridge"
echo "built $here/../build/fw_bridge"
