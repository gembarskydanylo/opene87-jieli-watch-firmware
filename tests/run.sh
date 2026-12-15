#!/bin/bash
# Host test suite: core logic + full LVGL UI, with AddressSanitizer and UBSan.
set -eu
cd "$(dirname "$0")/.."
mkdir -p build/host
[ -f build/host/liblvgl.a ] || tests/build_lvgl.sh
san=(-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -g -O1)
warn=(-std=c99 -Wall -Wextra -Werror -Wno-unused-parameter -Wshadow -Wformat=2)
core=(firmware/core/dw_time.c firmware/core/dw_clock.c firmware/core/dw_power.c firmware/core/dw_store.c
      firmware/core/dw_games.c firmware/core/dw_input.c firmware/core/dw_photo.c firmware/core/dw_proto.c
      firmware/core/dw_link.c firmware/core/dw_guard.c firmware/core/dw_mbox.c firmware/core/dw_calc.c
      firmware/port/dw_port_host.c tests/blob.c)
cc "${warn[@]}" "${san[@]}" -DHOST tests/test_core.c "${core[@]}" -o build/host/test_core
build/host/test_core
cc "${warn[@]}" "${san[@]}" tests/test_calc.c firmware/core/dw_calc.c -o build/host/test_calc
build/host/test_calc
cc "${warn[@]}" "${san[@]}" -DHOST -DLV_CONF_INCLUDE_SIMPLE -Itests/host -Ithird_party/lvgl-8.3.11 \
   tests/test_ui.c firmware/ui/opene87_os.c "${core[@]}" build/host/liblvgl.a -o build/host/test_ui
build/host/test_ui
# TEST-004.5 stability regressions (ASan/UBSan), and the BLE->UI mailbox under ThreadSanitizer
cc "${warn[@]}" "${san[@]}" -DHOST tests/test_stability.c "${core[@]}" -lpthread -o build/host/test_stability
build/host/test_stability
cc "${warn[@]}" -fsanitize=thread -g -O1 -DHOST tests/test_stability.c "${core[@]}" -lpthread -o build/host/test_stability_tsan
build/host/test_stability_tsan --mailbox-only
# Negative control: the TEST-004.4 volatile-flag mailbox must be reported as a data race.
cc "${warn[@]}" -fsanitize=thread -g -O1 -DHOST -DDW_MBOX_LEGACY tests/test_stability.c "${core[@]}" -lpthread \
   -o build/host/test_stability_tsan_legacy
if TSAN_OPTIONS=halt_on_error=1 build/host/test_stability_tsan_legacy --mailbox-only >build/host/tsan_legacy.log 2>&1; then
    echo "FAIL: ThreadSanitizer did not flag the TEST-004.4 mailbox"; exit 1
fi
grep -q "data race" build/host/tsan_legacy.log && echo "PASS negative control: TSan flags the TEST-004.4 volatile mailbox (data race)"
