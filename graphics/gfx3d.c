/* graphics/gfx3d.c — compact freestanding Q16.16 fixed-point 3D engine.
 * Integer math only (zero floating point). Depth buffer lives in .bss. */
#include "gfx3d.h"
#include "../lib/string.h"

#define Q16_ONE 65536
#define Q16_MUL(a, b) ((int32_t)(((int64_t)(a) * (int64_t)(b)) >> 16))

/* Quarter-wave sine table (0..64 -> 0..pi/2) in Q16.16 (260 bytes .rodata). */
static const int32_t g_sin_q[65] = {
    0, 1608, 3216, 4821, 6424, 8022, 9616, 11204,
    12785, 14359, 15924, 17479, 19024, 20557, 22078, 23586,
    25080, 26558, 28020, 29466, 30893, 32303, 33692, 35062,
    36410, 37736, 39040, 40320, 41576, 42806, 44011, 45190,
    46341, 47464, 48559, 49624, 50660, 51665, 52639, 53581,
    54491, 55368, 56212, 57022, 57798, 58538, 59244, 59914,
    60547, 61145, 61705, 62228, 62714, 63162, 63572, 63944,
    64277, 64571, 64827, 65043, 65220, 65358, 65457, 65516,
    65536
};

static uint16_t g_zbuf[GFX3D_MAX_W * GFX3D_MAX_H]; /* .bss (NOBITS) */

static int32_t q16_sin(int a) {
    a &= 255;
    if (a < 64)  return  g_sin_q[a];
    if (a < 128) return  g_sin_q[128 - a];
    if (a < 192) return -g_sin_q[a - 128];
    return -g_sin_q[256 - a];
}

static int32_t q16_cos(int a) {
    return q16_sin(a + 64);
}

typedef struct { int32_t x, y, z; } vec3_t;
typedef struct { int x, y; int32_t z; } svert_t;
typedef struct { int32_t m[4][4]; } mat4_t;

static void mat4_identity(mat4_t *o) {
    memset(o, 0, sizeof(*o));
    o->m[0][0] = o->m[1][1] = o->m[2][2] = o->m[3][3] = Q16_ONE;
}

static void mat4_mul(const mat4_t *a, const mat4_t *b, mat4_t *o) {
    mat4_t r;
    for (int i = 0; i < 4; i++) {
        for (int j = 0; j < 4; j++) {
            int64_t sum = 0;
            for (int k = 0; k < 4; k++)
                sum += (int64_t)a->m[i][k] * (int64_t)b->m[k][j];
            r.m[i][j] = (int32_t)(sum >> 16);
        }
    }
    *o = r;
}

static vec3_t mat4_transform(const mat4_t *m, vec3_t v) {
    vec3_t r;
    r.x = Q16_MUL(m->m[0][0], v.x) + Q16_MUL(m->m[0][1], v.y) + Q16_MUL(m->m[0][2], v.z) + m->m[0][3];
    r.y = Q16_MUL(m->m[1][0], v.x) + Q16_MUL(m->m[1][1], v.y) + Q16_MUL(m->m[1][2], v.z) + m->m[1][3];
    r.z = Q16_MUL(m->m[2][0], v.x) + Q16_MUL(m->m[2][1], v.y) + Q16_MUL(m->m[2][2], v.z) + m->m[2][3];
    return r;
}

static void build_rot_xy(mat4_t *out, int ax, int ay) {
    mat4_t rx, ry;
    mat4_identity(&rx);
    mat4_identity(&ry);
    int32_t sx = q16_sin(ax), cx = q16_cos(ax);
    int32_t sy = q16_sin(ay), cy = q16_cos(ay);
    rx.m[1][1] = cx;  rx.m[1][2] = -sx;
    rx.m[2][1] = sx;  rx.m[2][2] =  cx;
    ry.m[0][0] = cy;  ry.m[0][2] =  sy;
    ry.m[2][0] = -sy; ry.m[2][2] =  cy;
    mat4_mul(&rx, &ry, out);
}

static svert_t project_pt(vec3_t v, int w, int h) {
    svert_t s;
    int32_t z = v.z + 4 * Q16_ONE;
    if (z < Q16_ONE / 2) z = Q16_ONE / 2;
    int32_t scale = (h < w ? h : w) * 3 / 4;
    s.x = w / 2 + (int)(((int64_t)v.x * scale) / z);
    s.y = h / 2 - (int)(((int64_t)v.y * scale) / z);
    int32_t zi = (z * 4096) / Q16_ONE;
    if (zi < 0) zi = 0;
    if (zi > 65535) zi = 65535;
    s.z = zi;
    return s;
}

static void put_px_z(uint32_t *dst, int stride, int w, int h,
                     int x, int y, uint16_t z, uint32_t col) {
    if (x < 0 || x >= w || y < 0 || y >= h) return;
    int idx = y * w + x;
    if (z < g_zbuf[idx]) {
        g_zbuf[idx] = z;
        dst[y * stride + x] = col;
    }
}

static void draw_line_z(uint32_t *dst, int stride, int w, int h,
                        svert_t a, svert_t b, uint32_t col) {
    int x0 = a.x, y0 = a.y, x1 = b.x, y1 = b.y;
    int dx = x1 > x0 ? x1 - x0 : x0 - x1;
    int dy = y1 > y0 ? y1 - y0 : y0 - y1;
    int sx = x0 < x1 ? 1 : -1;
    int sy = y0 < y1 ? 1 : -1;
    int err = dx - dy;
    int steps = dx > dy ? dx : dy;
    if (steps <= 0) { put_px_z(dst, stride, w, h, x0, y0, (uint16_t)a.z, col); return; }
    for (int i = 0; i <= steps; i++) {
        uint16_t z = (uint16_t)(a.z + ((b.z - a.z) * i) / steps);
        put_px_z(dst, stride, w, h, x0, y0, z, col);
        if (x0 == x1 && y0 == y1) break;
        int e2 = err * 2;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 <  dx) { err += dx; y0 += sy; }
    }
}

static uint32_t shade_color(uint32_t base, int32_t intensity_q16) {
    if (intensity_q16 < Q16_ONE / 5) intensity_q16 = Q16_ONE / 5;
    if (intensity_q16 > Q16_ONE) intensity_q16 = Q16_ONE;
    uint32_t r = (uint32_t)(((int64_t)((base >> 16) & 0xFFu) * intensity_q16) >> 16);
    uint32_t g = (uint32_t)(((int64_t)((base >> 8)  & 0xFFu) * intensity_q16) >> 16);
    uint32_t b = (uint32_t)(((int64_t)( base        & 0xFFu) * intensity_q16) >> 16);
    return (r << 16) | (g << 8) | b;
}

static void raster_tri(uint32_t *dst, int stride, int w, int h,
                       svert_t v0, svert_t v1, svert_t v2,
                       uint32_t col, bool wireframe) {
    /* Back-face culling in screen space */
    int64_t area = (int64_t)(v1.x - v0.x) * (v2.y - v0.y) -
                   (int64_t)(v2.x - v0.x) * (v1.y - v0.y);
    if (!wireframe && area >= 0) return;

    if (wireframe) {
        draw_line_z(dst, stride, w, h, v0, v1, col);
        draw_line_z(dst, stride, w, h, v1, v2, col);
        draw_line_z(dst, stride, w, h, v2, v0, col);
        return;
    }

    int minx = v0.x; if (v1.x < minx) minx = v1.x; if (v2.x < minx) minx = v2.x;
    int maxx = v0.x; if (v1.x > maxx) maxx = v1.x; if (v2.x > maxx) maxx = v2.x;
    int miny = v0.y; if (v1.y < miny) miny = v1.y; if (v2.y < miny) miny = v2.y;
    int maxy = v0.y; if (v1.y > maxy) maxy = v1.y; if (v2.y > maxy) maxy = v2.y;
    if (minx < 0) minx = 0;
    if (maxx >= w) maxx = w - 1;
    if (miny < 0) miny = 0;
    if (maxy >= h) maxy = h - 1;
    if (area == 0) return;

    for (int y = miny; y <= maxy; y++) {
        for (int x = minx; x <= maxx; x++) {
            int64_t w0 = (int64_t)(v2.x - v1.x) * (y - v1.y) - (int64_t)(v2.y - v1.y) * (x - v1.x);
            int64_t w1 = (int64_t)(v0.x - v2.x) * (y - v2.y) - (int64_t)(v0.y - v2.y) * (x - v2.x);
            int64_t w2 = (int64_t)(v1.x - v0.x) * (y - v0.y) - (int64_t)(v1.y - v0.y) * (x - v0.x);
            if (w0 <= 0 && w1 <= 0 && w2 <= 0) {
                int64_t z = (w0 * v0.z + w1 * v1.z + w2 * v2.z) / area;
                if (z < 0) z = 0;
                if (z > 65535) z = 65535;
                put_px_z(dst, stride, w, h, x, y, (uint16_t)z, col);
            }
        }
    }
}

static void draw_tri_3d(uint32_t *dst, int stride, int w, int h,
                        const mat4_t *m, vec3_t a, vec3_t b, vec3_t c,
                        uint32_t base_col, bool wireframe) {
    vec3_t ta = mat4_transform(m, a);
    vec3_t tb = mat4_transform(m, b);
    vec3_t tc = mat4_transform(m, c);

    /* Flat shading via face normal dot directional light (0.4, 0.6, -0.7) */
    int32_t ux = tb.x - ta.x, uy = tb.y - ta.y, uz = tb.z - ta.z;
    int32_t vx = tc.x - ta.x, vy = tc.y - ta.y, vz = tc.z - ta.z;
    int32_t nx = Q16_MUL(uy, vz) - Q16_MUL(uz, vy);
    int32_t ny = Q16_MUL(uz, vx) - Q16_MUL(ux, vz);
    int32_t nz = Q16_MUL(ux, vy) - Q16_MUL(uy, vx);
    int32_t dot = Q16_MUL(nx, 26214) + Q16_MUL(ny, 39321) + Q16_MUL(nz, -45875);
    int32_t intensity = dot < 0 ? -dot / 2 : dot;
    uint32_t col = wireframe ? base_col : shade_color(base_col, intensity);

    svert_t s0 = project_pt(ta, w, h);
    svert_t s1 = project_pt(tb, w, h);
    svert_t s2 = project_pt(tc, w, h);
    raster_tri(dst, stride, w, h, s0, s1, s2, col, wireframe);
}

void gfx3d_render_scene(uint32_t *dst, int stride_px, int w, int h,
                        int shape, int angle_x, int angle_y,
                        bool wireframe, uint32_t bg_color) {
    if (!dst || w <= 0 || h <= 0) return;
    if (w > GFX3D_MAX_W) w = GFX3D_MAX_W;
    if (h > GFX3D_MAX_H) h = GFX3D_MAX_H;

    for (int y = 0; y < h; y++) {
        uint32_t *row = dst + (size_t)y * (size_t)stride_px;
        for (int x = 0; x < w; x++) row[x] = bg_color;
    }
    memset(g_zbuf, 0xFF, (size_t)w * (size_t)h * sizeof(uint16_t));

    mat4_t m;
    build_rot_xy(&m, angle_x, angle_y);

    if (shape == GFX3D_SHAPE_PYRAMID) {
        static const vec3_t pv[5] = {
            { -Q16_ONE, -Q16_ONE, -Q16_ONE }, {  Q16_ONE, -Q16_ONE, -Q16_ONE },
            {  Q16_ONE, -Q16_ONE,  Q16_ONE }, { -Q16_ONE, -Q16_ONE,  Q16_ONE },
            {        0,  Q16_ONE,        0 }
        };
        static const uint8_t pf[6][3] = {
            {0, 1, 4}, {1, 2, 4}, {2, 3, 4}, {3, 0, 4},
            {0, 3, 2}, {0, 2, 1}
        };
        static const uint32_t pc[6] = {
            0x3584E4u, 0x2EC27Eu, 0xE5A50Au, 0xE01B24u, 0x9141ACu, 0x9141ACu
        };
        for (int i = 0; i < 6; i++)
            draw_tri_3d(dst, stride_px, w, h, &m, pv[pf[i][0]], pv[pf[i][1]], pv[pf[i][2]], pc[i], wireframe);
        return;
    }

    if (shape == GFX3D_SHAPE_GRID) {
        for (int i = -3; i <= 3; i++) {
            int32_t p = (i * Q16_ONE) / 2;
            vec3_t a = { p, -Q16_ONE / 2, -3 * Q16_ONE / 2 };
            vec3_t b = { p, -Q16_ONE / 2,  3 * Q16_ONE / 2 };
            vec3_t c = { -3 * Q16_ONE / 2, -Q16_ONE / 2, p };
            vec3_t d = {  3 * Q16_ONE / 2, -Q16_ONE / 2, p };
            uint32_t col = (i == 0) ? 0x3584E4u : 0x5A6068u;
            draw_line_z(dst, stride_px, w, h, project_pt(mat4_transform(&m, a), w, h),
                        project_pt(mat4_transform(&m, b), w, h), col);
            draw_line_z(dst, stride_px, w, h, project_pt(mat4_transform(&m, c), w, h),
                        project_pt(mat4_transform(&m, d), w, h), col);
        }
        return;
    }

    /* Default: rotating lit cube */
    static const vec3_t cv[8] = {
        { -Q16_ONE, -Q16_ONE, -Q16_ONE }, {  Q16_ONE, -Q16_ONE, -Q16_ONE },
        {  Q16_ONE,  Q16_ONE, -Q16_ONE }, { -Q16_ONE,  Q16_ONE, -Q16_ONE },
        { -Q16_ONE, -Q16_ONE,  Q16_ONE }, {  Q16_ONE, -Q16_ONE,  Q16_ONE },
        {  Q16_ONE,  Q16_ONE,  Q16_ONE }, { -Q16_ONE,  Q16_ONE,  Q16_ONE }
    };
    static const uint8_t cf[12][3] = {
        {0, 1, 2}, {0, 2, 3}, {5, 4, 7}, {5, 7, 6},
        {4, 0, 3}, {4, 3, 7}, {1, 5, 6}, {1, 6, 2},
        {3, 2, 6}, {3, 6, 7}, {4, 5, 1}, {4, 1, 0}
    };
    static const uint32_t cc[6] = {
        0x3584E4u, 0x2EC27Eu, 0xE5A50Au, 0xE01B24u, 0x9141ACu, 0x62A0EAu
    };
    for (int i = 0; i < 12; i++) {
        draw_tri_3d(dst, stride_px, w, h, &m,
                    cv[cf[i][0]], cv[cf[i][1]], cv[cf[i][2]],
                    cc[i / 2], wireframe);
    }
}
