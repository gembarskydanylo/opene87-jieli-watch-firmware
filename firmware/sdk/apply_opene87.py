#!/usr/bin/env python3
"""Integrate OpenE87 into a DISPOSABLE copy of the patched JieLi SDK.

Run ONLY inside the isolated build VM, on a copy of SDK d0167685 + badge-menu.patch:
    python3 apply_opene87.py <sdk-dir> <opene87-firmware-dir>
Every edit asserts that its anchor occurs exactly once and that it has not been
applied before. Nothing here talks to a device; the post-build step is disabled by
the build command (RUN_POST_SCRIPT=/bin/true), see BUILD.md.
"""
import shutil
import sys
from pathlib import Path

sdk = Path(sys.argv[1]).resolve()
fw = Path(sys.argv[2]).resolve()
assert (sdk / "Makefile").is_file() and (sdk / "build/genFileList.c").is_file(), sdk
assert "CONFIG_OPENE87_OS" not in (sdk / "Makefile").read_text(errors="replace"), "use a fresh SDK copy"


def edit(rel, old, new, count=1):
    p = sdk / rel
    s = p.read_text(encoding="utf-8", errors="surrogateescape")
    assert "opene87_os" not in new or new not in s, f"{rel}: already patched"
    n = s.count(old)
    assert n == count, f"{rel}: anchor found {n} times: {old[:60]!r}"
    p.write_text(s.replace(old, new), encoding="utf-8", errors="surrogateescape")
    print("patched", rel)


# 1. sources
core_dst = sdk / "apps/common/ui/core"
core_dst.mkdir(exist_ok=True)
core = sorted((fw / "core").glob("dw_*.[ch]"))
for f in core:
    shutil.copy2(f, core_dst / f.name)
ui_dst = sdk / "apps/common/ui/lvgl_v8"
for name in ("opene87_os.c", "opene87_os.h", "dw_port_jieli.c", "opene87_core_jieli.c"):
    shutil.copy2(fw / "ui" / name, ui_dst / name)
print("copied", len(core), "core files + 4 UI/port files")

# 2. file list (preprocessed by the SDK Makefile into build/fileList.mk)
files = [f"\tapps/common/ui/core/{f.name} \\\n" for f in core if f.suffix == ".c"]
files += ["\tapps/common/ui/lvgl_v8/opene87_os.c \\\n", "\tapps/common/ui/lvgl_v8/dw_port_jieli.c \\\n",
          "\tapps/common/ui/lvgl_v8/opene87_core_jieli.c \\\n"]
anchor = "\tapps/common/third_party_profile/jieli/rcsp/qix_raw_flash.c \\\n"
edit("build/genFileList.c", anchor, anchor + "".join(files))

# 3. compile-time switch, only together with the e87 profile and MENU=1
edit("Makefile",
     "ifeq ($(BOARD),e87)\nexport DEFINES += -DCONFIG_BADGE_BOARD_E87\n",
     "ifeq ($(BOARD),e87)\nexport DEFINES += -DCONFIG_BADGE_BOARD_E87\n"
     "ifdef OPENE87\nexport DEFINES += -DCONFIG_OPENE87_OS\nendif\n")

# 4. UI task: OpenE87 replaces the badge menu and owns the loop
ui = "apps/common/ui/lvgl_v8/lvgl_main.c"
edit(ui, "    jl_gui_init();\n\n    int msg[8] = {0};",
     "#ifdef CONFIG_OPENE87_OS\n"
     "    extern void opene87_os_start(void);\n"
     "    opene87_os_start();\n"
     "#else\n"
     "    jl_gui_init();\n"
     "#endif\n\n    int msg[8] = {0};")
edit(ui, "#ifdef CONFIG_BADGE_MENU\n    /* Badge menu: drive LVGL the standard, robust way",
     "#ifdef CONFIG_OPENE87_OS\n"
     "    /* OpenE87: BLE stays off until the Phone link page; the OS services input,\n"
     "     * power, RTC and the phone mailbox, then LVGL renders. os_time_dly yields every\n"
     "     * pass so the idle task (which feeds the watchdog in the SDK) always runs.\n"
     "     * TEST-004.5: no BLE call from this task any more (dw_link queues on/off to\n"
     "     * app_core); the software watchdog lives in opene87_core_jieli.c. */\n"
     "    {\n"
     "        extern u32 opene87_os_service(void);\n"
     "        extern void opene87_core_wd_arm(void);\n"
     "        extern volatile u32 opene87_heartbeat;\n"
     "        extern volatile u8 opene87_bc;\n"
     "        opene87_core_wd_arm();\n"
     "        while (1) {\n"
     "            opene87_heartbeat++;\n"
     "            u32 ms = opene87_os_service();\n"
     "            opene87_bc = 2; /* DW_BC_LVGL */\n"
     "            extern int opene87_os_render_allowed(void);\n"
     "            if (opene87_os_render_allowed()) {\n"
     "                lv_timer_handler(); /* never render into the powered-down panel */\n"
     "            }\n"
     "            opene87_bc = 1; /* DW_BC_SERVICE */\n"
     "            os_time_dly(ms >= 30 ? 3 : 1);\n"
     "        }\n"
     "    }\n"
     "#endif\n"
     "#ifdef CONFIG_BADGE_MENU\n    /* Badge menu: drive LVGL the standard, robust way")
edit(ui, "/* Point the keypad group at the focusable objects of the shown screen.",
     "#ifdef CONFIG_OPENE87_OS\n"
     "/* TEST-004.5: runs in the app_core task, queued by opene87_core_ble_request(); never\n"
     " * waits. ble_on() is the proven badge sequence (intent, ADV + scan response, module\n"
     " * enable). Off clears the intent and the module enable, which requests the disconnect;\n"
     " * the old ble_off() busy-wait for the link to drop is replaced by dw_link's STOPPING\n"
     " * state, which polls the link from the UI loop with a timeout. */\n"
     "void opene87_port_ble_apply(int on)\n{\n"
     "    if (on) {\n        g_badge_mouse_mode = 0;\n        ble_on();\n"
     "    } else {\n        extern void ble_module_enable(unsigned char e);\n"
     "        g_ble_want_on = 0;\n        ble_module_enable(0);\n    }\n}\n"
     "#endif\n\n"
     "/* Point the keypad group at the focusable objects of the shown screen.")

# 5. Qix service: OpenE87 opcodes F0..F6 go to the UI-task mailbox
qix = "apps/common/third_party_profile/jieli/rcsp/qix_ota_server.c"
edit(qix, "/* Dispatch a complete, validated Qix frame. */\nstatic void qix_handle_frame(u8 cmd, const u8 *p, u16 plen)\n{\n",
     "#ifdef CONFIG_OPENE87_OS\n"
     "void opene87_qix_send(u8 cmd, const u8 *payload, u16 plen)\n{\n    qix_send_frame(cmd, payload, plen);\n}\n"
     "#endif\n\n"
     "/* Dispatch a complete, validated Qix frame. */\nstatic void qix_handle_frame(u8 cmd, const u8 *p, u16 plen)\n{\n"
     "#ifdef CONFIG_OPENE87_OS\n"
     "    {\n"
     "        extern int opene87_os_owns_cmd(u8 cmd);\n"
     "        extern int opene87_os_rx(u8 cmd, const u8 *payload, u16 len);\n"
     "        if (opene87_os_owns_cmd(cmd)) {\n"
     "            if (opene87_os_rx(cmd, p, plen) != 0) {\n"
     "                u8 busy = 7; /* DWP_E_STATE: previous request still in progress */\n"
     "                qix_send_frame(cmd | 0x08, &busy, 1);\n"
     "            }\n"
     "            return;\n"
     "        }\n"
     "    }\n"
     "#endif\n")
# 6. Advertised name (TEST-004): both phone apps write ONLY to devices whose name starts
#    with "OpenE87", so stock firmware never receives a single byte. The OpenE87 build must
#    therefore advertise such a name in the scan response; the stock config name stays
#    in flash untouched (no cfg/VM change).
adv = "apps/common/third_party_profile/jieli/rcsp/adv/ble_rcsp_adv.c"
edit(adv, "        u8 nlen = strlen(edr_name) + 1;\n",
     "#ifdef CONFIG_OPENE87_OS\n"
     "        edr_name = \"OpenE87\"; /* phone apps gate all writes on the \"OpenE87\" prefix */\n"
     "#endif\n"
     "        u8 nlen = strlen(edr_name) + 1;\n")

# Preserve SDK charger / low-voltage boot guard until a verified deferred BT startup exists.

# 7. Deferred Bluetooth start (TEST-004.5, EXPERIMENTAL, DO-NOT-FLASH). The SDK's boot
#    decision above stays exactly as shipped: a charger boot with a battery under the
#    power-on voltage still parks in APP_MODE_IDLE/IDLE_MODE_CHARGE without BT. Right
#    after that decision, in the app_core task, OpenE87's guard is initialised: boot-loop
#    record, and - only for that parked case - the deferred start, which later uses the
#    SDK's own idle->BT mode switch once the battery measures healthy (dw_guard.h).
edit("apps/watch/app_main.c",
     "#if TCFG_CHARGE_ENABLE\n    set_charge_event_flag(1);\n",
     "#ifdef CONFIG_OPENE87_OS\n"
     "    {\n"
     "        extern void opene87_core_init(int charge_idle);\n"
     "        opene87_core_init(msg[2] == APP_MODE_IDLE && msg[3] == IDLE_MODE_CHARGE);\n"
     "    }\n"
     "#endif\n"
     "#if TCFG_CHARGE_ENABLE\n    set_charge_event_flag(1);\n")

# 8. Read-only probe of the BLE stack state for dw_link (TEST-004.5): ble_init_flag is
#    static; without it a phone page opened in charge-only idle mode called into a BLE
#    stack that was never initialised.
edit("apps/common/third_party_profile/jieli/rcsp/ble_rcsp_server.c",
     "u8 bt_ble_get_adv_enable(void)\n{\n    return adv_enable;\n}\n",
     "u8 bt_ble_get_adv_enable(void)\n{\n    return adv_enable;\n}\n"
     "#ifdef CONFIG_OPENE87_OS\n"
     "u8 opene87_ble_stack_ready(void)\n{\n    return ble_init_flag;\n}\n"
     "#endif\n")

print("OpenE87 integration applied to", sdk)
