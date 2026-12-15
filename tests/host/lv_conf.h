/* Host LVGL 8.3.11 config mirroring the SDK's apps/common/ui/lvgl_v8/lv_conf.h where it
 * matters for OpenE87: RGB565 no swap, 44 KiB pool, 14 + 36 px fonts, no image cache. */
#ifndef LV_CONF_H
#define LV_CONF_H
#define LV_COLOR_DEPTH 16
#define LV_COLOR_16_SWAP 0
#define LV_MEM_CUSTOM 0
#define LV_MEM_SIZE (44U * 1024U)
#define LV_TICK_CUSTOM 0
#define LV_DISP_DEF_REFR_PERIOD 30
#define LV_INDEV_DEF_READ_PERIOD 30
#define LV_DRAW_COMPLEX 1
#define LV_SHADOW_CACHE_SIZE 0
#define LV_IMG_CACHE_DEF_SIZE 0
#define LV_USE_LOG 0
#define LV_USE_PERF_MONITOR 0
#define LV_USE_MEM_MONITOR 0
#define LV_FONT_MONTSERRAT_14 1
#define LV_FONT_MONTSERRAT_36 1
#define LV_FONT_DEFAULT &lv_font_montserrat_14
#define LV_USE_ARC 0
#define LV_USE_LINE 0
#define LV_USE_METER 0
#define LV_USE_SJPG 0
#define LV_USE_SPINNER 0
#endif
