/*
 * bionz_looks.so — Zero-libc LD_PRELOAD runtime look loader for Sony DSC-RX100M2 (v1.10)
 *
 * Loaded automatically into `im.elf` via `/setting/env.txt`:
 *   LD_PRELOAD=/setting/bionz_looks.so
 *
 * Hooks:
 *   1. WrapperCreativeStyle::setCreativeStyle(...) in wrapperCreativeStyle.so
 *      - Creative Style 0 (Standard) -> restores stock ISP writers.
 *      - Creative Style slot N (1..15) -> loads `/mnt/LOOKS/slot_<NN>.blook`
 *        from the SD card and applies Gamma + 3x3 Matrix + 8-bank 3D LUT in RAM.
 *   2. Fails closed: if signature verification fails or no `.blook` file exists
 *      for the selected Creative Style slot, stock Sony behavior runs untouched.
 */

#include <stdint.h>
#include "isp_engine.h"

#define RTLD_NEXT ((void *)-1)

/* Resolved from Sony's already-loaded libsonydl.so inside im.elf */
extern void *dlsym(void *handle, const char *symbol);

typedef int (*fn_set_creative_style_t)(
    void *self, void *view_base, int style_enum,
    int contrast, int saturation, int sharpness, int opt);

static fn_set_creative_style_t real_set_creative_style = 0;
static uint32_t g_avcam_pa = RX100M2_AVCAM_DEFAULT_PA;
static int g_active_custom = 0;

static void log_line(const char *msg) {
    int fd = (int)sys_open("/mnt/LOOKS/bionz_looks.log",
                           SYS_O_WRONLY | SYS_O_CREAT | SYS_O_APPEND, 0644);
    if (fd >= 0) {
        tiny_puts_fd(fd, msg);
        sys_close(fd);
    }
}

static void build_slot_path(int style_enum, char out[64]) {
    /* "/mnt/LOOKS/slot_XX.blook" */
    const char *prefix = "/mnt/LOOKS/slot_";
    const char *suffix = ".blook";
    int i = 0;
    while (prefix[i]) { out[i] = prefix[i]; i++; }
    int s = (style_enum < 0) ? 0 : (style_enum > 99 ? 99 : style_enum);
    out[i++] = (char)('0' + (s / 10));
    out[i++] = (char)('0' + (s % 10));
    int j = 0;
    while (suffix[j]) { out[i++] = suffix[j++]; }
    out[i] = '\0';
}

/*
 * Interposed C++ symbol:
 *   WrapperCreativeStyle::setCreativeStyle(ViewBaseProduct*, WRAPPER_CREATIVE_STYLE, int, int, int, int)
 */
__attribute__((visibility("default")))
int _ZN20WrapperCreativeStyle16setCreativeStyleEP15ViewBaseProductNS_22WRAPPER_CREATIVE_STYLEEiiii(
    void *self,
    void *view_base,
    int style_enum,
    int contrast,
    int saturation,
    int sharpness,
    int opt)
{
    if (!real_set_creative_style) {
        real_set_creative_style = (fn_set_creative_style_t)dlsym(
            RTLD_NEXT,
            "_ZN20WrapperCreativeStyle16setCreativeStyleEP15ViewBaseProductNS_22WRAPPER_CREATIVE_STYLEEiiii");
    }

    /* Always let Sony's own Creative Style handler run first so UI/EXIF/Backup stay consistent */
    int ret = 0;
    if (real_set_creative_style) {
        ret = real_set_creative_style(self, view_base, style_enum, contrast, saturation, sharpness, opt);
    }

    /* Slot 0 (Standard) always restores stock ISP writers cleanly */
    if (style_enum == 0) {
        if (g_active_custom) {
            (void)isp_restore_stock(g_avcam_pa);
            g_active_custom = 0;
            log_line("[bionz_looks] slot 0 -> restored stock ISP\n");
        }
        return ret;
    }

    char path[64];
    build_slot_path(style_enum, path);

    struct blook_v1 blk;
    if (load_blook_file(path, &blk) == 0) {
        int rc = isp_apply_blook(g_avcam_pa, &blk);
        if (rc == 0) {
            g_active_custom = 1;
            log_line("[bionz_looks] applied ");
            log_line(blk.name);
            log_line("\n");
        } else {
            log_line("[bionz_looks] REFUSED apply (sig/devmem mismatch)\n");
        }
    } else if (g_active_custom) {
        /* User switched to a Creative Style without a custom .blook -> restore stock */
        (void)isp_restore_stock(g_avcam_pa);
        g_active_custom = 0;
        log_line("[bionz_looks] no .blook for slot -> restored stock ISP\n");
    }

    return ret;
}
