#include "camera.h"
#include "../kernel/timer.h"
#include "../net/http.h"
#include "../lib/printf.h"
#include "../lib/string.h"

#define CAM_HOST_IP    0x0A000202u
#define CAM_HOST_PORT  8088
#define CAM_RGB_SIZE   (CAM_DEFAULT_W * CAM_DEFAULT_H * 3)
#define CAM_HTTP_CAP   (CAM_RGB_SIZE + 512)

static uint8_t  g_cam_http_buf[CAM_HTTP_CAP];
static uint32_t g_cam_host_last_ms = 0;
static bool     g_cam_host_ok = false;

static int  g_cam_source = CAM_SRC_HOST_BRIDGE;
static bool g_cam_inited = false;
static bool g_cam_host_fail_logged = false;
static char g_cam_status[64] = "Host Webcam (probing...)";

void camera_init(void) {
    if (g_cam_inited) return;
    g_cam_inited = true;
    g_cam_source = CAM_SRC_HOST_BRIDGE;
    g_cam_host_last_ms = 0;
    g_cam_host_ok = false;
    g_cam_host_fail_logged = false;
    strncpy(g_cam_status, "Host Webcam (probing...)", sizeof(g_cam_status) - 1);
    kprintf("[CAMERA] Initialized (/dev/video0, sources: virtual + host-bridge)\n");
}

int camera_enumerate(void) {
    return 1;
}

int camera_get_source(void) {
    return g_cam_source;
}

void camera_set_source(int mode) {
    if (mode == CAM_SRC_HOST_BRIDGE) {
        g_cam_source = CAM_SRC_HOST_BRIDGE;
        g_cam_host_last_ms = 0;
        g_cam_host_fail_logged = false;
        strncpy(g_cam_status, "Host Webcam (probing...)", sizeof(g_cam_status) - 1);
        kprintf("[CAMERA] source=host status=probing\n");
    } else {
        g_cam_source = CAM_SRC_VIRTUAL;
        strncpy(g_cam_status, "Integrated (Virtual)", sizeof(g_cam_status) - 1);
        kprintf("[CAMERA] source=virtual status=active\n");
    }
}

const char *camera_status_text(void) {
    return g_cam_status;
}

static uint32_t cam_apply_filter(uint32_t rgb, int filter) {
    int r = (int)((rgb >> 16) & 0xFFu);
    int g = (int)((rgb >> 8) & 0xFFu);
    int b = (int)(rgb & 0xFFu);
    if (filter == CAM_FILTER_GRAYSCALE) {
        int y = (r * 77 + g * 150 + b * 29) >> 8;
        return ((uint32_t)y << 16) | ((uint32_t)y << 8) | (uint32_t)y;
    }
    if (filter == CAM_FILTER_SEPIA) {
        int nr = (r * 101 + g * 197 + b * 48) >> 8;
        int ng = (r * 89  + g * 176 + b * 43) >> 8;
        int nb = (r * 70  + g * 137 + b * 34) >> 8;
        if (nr > 255) nr = 255;
        if (ng > 255) ng = 255;
        if (nb > 255) nb = 255;
        return ((uint32_t)nr << 16) | ((uint32_t)ng << 8) | (uint32_t)nb;
    }
    if (filter == CAM_FILTER_INVERT) {
        return ((uint32_t)(255 - r) << 16) | ((uint32_t)(255 - g) << 8) | (uint32_t)(255 - b);
    }
    return rgb & 0x00FFFFFFu;
}

int camera_capture_frame(uint32_t *dst, int w, int h, int filter, bool mirror) {
    if (!dst || w <= 0 || h <= 0) return -1;
    uint32_t now_ms = timer_get_ms();

    /* Optional real host webcam bridge via 10.0.2.2:8088/camera/frame */
    if (g_cam_source == CAM_SRC_HOST_BRIDGE) {
        if (now_ms - g_cam_host_last_ms >= (g_cam_host_ok ? 200u : 1000u) || g_cam_host_last_ms == 0) {
            g_cam_host_last_ms = now_ms;
            int timeout_ms = g_cam_host_ok ? 400 : 1800;
            int n = http_client_get_ex("10.0.2.2", CAM_HOST_IP, CAM_HOST_PORT,
                                       "/camera/frame", (char *)g_cam_http_buf,
                                       CAM_HTTP_CAP, timeout_ms);
            int boff = (n >= 5 && strncmp((char *)g_cam_http_buf, "HTTP/", 5) == 0)
                           ? http_find_body((char *)g_cam_http_buf, n) : 0;
            if (boff > 0 && n - boff >= CAM_RGB_SIZE) {
                if (!g_cam_host_ok) {
                    kprintf("[CAMERA] source=host status=live_160x120\n");
                }
                g_cam_host_ok = true;
                g_cam_host_fail_logged = false;
                strncpy(g_cam_status, "Host Webcam (live 160x120)", sizeof(g_cam_status) - 1);
            } else if (!g_cam_host_ok) {
                /* Only fall back to virtual when no good frame has arrived yet;
                 * otherwise hold the last good frame to avoid flicker. */
                strncpy(g_cam_status, "Host unavailable (Virtual fallback)", sizeof(g_cam_status) - 1);
                if (!g_cam_host_fail_logged) {
                    g_cam_host_fail_logged = true;
                    kprintf("[CAMERA] source=host status=unavailable_fallback_virtual\n");
                }
            }
        }
        if (g_cam_host_ok) {
            int boff = http_find_body((char *)g_cam_http_buf, CAM_HTTP_CAP);
            if (boff < 0) boff = 0;
            const uint8_t *rgb = g_cam_http_buf + boff;
            for (int y = 0; y < h; y++) {
                int sy = (y * CAM_DEFAULT_H) / h;
                uint32_t *row = dst + (size_t)y * (size_t)w;
                for (int x = 0; x < w; x++) {
                    int sx = (x * CAM_DEFAULT_W) / w;
                    if (mirror) sx = CAM_DEFAULT_W - 1 - sx;
                    const uint8_t *p = rgb + ((size_t)sy * CAM_DEFAULT_W + (size_t)sx) * 3u;
                    uint32_t col = ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | (uint32_t)p[2];
                    row[x] = cam_apply_filter(col, filter);
                }
            }
            return 0;
        }
    }

    uint32_t t = now_ms / 32u;

    static const uint32_t bars[8] = {
        0xC0C0C0u, 0xC0C000u, 0x00C0C0u, 0x00C000u,
        0xC000C0u, 0xC00000u, 0x0000C0u, 0x18181Cu
    };

    for (int y = 0; y < h; y++) {
        uint32_t *row = dst + (size_t)y * (size_t)w;
        int bar_region = (y < (h * 2) / 3);
        for (int x = 0; x < w; x++) {
            int sx = mirror ? (w - 1 - x) : x;
            uint32_t col;
            if (bar_region) {
                int bidx = (((sx + (int)(t & 0xFFu)) * 8) / w) & 7;
                int shade = (y * 64) / h;
                uint32_t base = bars[bidx];
                int r = (int)((base >> 16) & 0xFFu) - shade / 2;
                int g = (int)((base >> 8) & 0xFFu) - shade / 2;
                int b = (int)(base & 0xFFu) - shade / 2;
                if (r < 0) r = 0;
                if (g < 0) g = 0;
                if (b < 0) b = 0;
                col = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
            } else {
                int gr = (sx * 255) / (w > 1 ? w - 1 : 1);
                int gg = ((y - (h * 2) / 3) * 255) / (h / 3 > 1 ? h / 3 : 1);
                int gb = (int)((gr + gg + (int)(t * 3u)) & 0xFFu);
                col = ((uint32_t)gr << 16) | ((uint32_t)gg << 8) | (uint32_t)gb;
            }
            /* Subtle moving scanline */
            if (((y + (int)t) & 31) == 0) col = 0x2E2E34u;
            row[x] = cam_apply_filter(col, filter);
        }
    }
    return 0;
}
