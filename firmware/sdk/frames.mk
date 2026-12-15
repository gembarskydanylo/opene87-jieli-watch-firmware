# Per-function stack frames of the OpenE87 sources on pi32v2 (no LTO so each function is
# reported on its own). Used from the SDK dir: make -f Makefile -f frames.mk opene87-frames
.PHONY: opene87-frames
OPENE87_SRC := $(wildcard apps/common/ui/core/dw_*.c) apps/common/ui/lvgl_v8/opene87_os.c apps/common/ui/lvgl_v8/dw_port_jieli.c apps/common/ui/lvgl_v8/opene87_core_jieli.c
opene87-frames:
	@for f in $(OPENE87_SRC); do $(CC) $(CFLAGS) $(DEFINES) -DCONFIG_OPENE87_OS $(INCLUDES) -fno-lto -Wframe-larger-than=1 -c $$f -o /tmp/frames.o 2>&1 | grep "stack frame size" ; done
