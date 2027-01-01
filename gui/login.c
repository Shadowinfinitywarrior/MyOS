#include "login.h"
#include "myos_wallpaper_baked.h"
#include "theme.h"
#include "logo.h"
#include "util.h"
#include "text.h"
#include "cursor.h"
#include "wm.h"
#include "desktop.h"
#include "../lib/string.h"
#include "../lib/printf.h"
#include "../lib/sha256.h"
#include "../kernel/aslr.h"
#include "../kernel/heap.h"
#include "../kernel/timer.h"
#include "../kernel/storage.h"
#include "../drivers/framebuffer.h"
#include "../graphics/graphics.h"

static auth_user_t users[AUTH_MAX_USERS];
static int user_count = 0;
static char current_user[AUTH_NAME_MAX] = "";
static bool system_locked = true;
static bool in_storage_load = false;

#define AUTH_HASH_PREFIX  "$s256$"
#define AUTH_HASH_ROUNDS  1000
#define AUTH_MAX_FAILS    5
#define AUTH_LOCKOUT_SECS 30

static uint32_t auth_fail_count[AUTH_MAX_USERS];
static uint64_t auth_lock_until[AUTH_MAX_USERS];

static void auth_hex_encode(const uint8_t *in, size_t n, char *out) {
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) {
        out[i * 2 + 0] = hex[(in[i] >> 4) & 0x0F];
        out[i * 2 + 1] = hex[in[i] & 0x0F];
    }
    out[n * 2] = '\0';
}

static bool auth_ct_equal(const char *a, const char *b) {
    size_t la = strlen(a), lb = strlen(b);
    uint8_t diff = (uint8_t)(la ^ lb);
    size_t n = la < lb ? la : lb;
    for (size_t i = 0; i < n; i++) {
        diff |= (uint8_t)(a[i] ^ b[i]);
    }
    return diff == 0;
}

static void auth_compute_salted_hash(const char salt_hex[17], const char *password,
                                     char out[AUTH_PASS_MAX]) {
    uint8_t digest[SHA256_DIGEST_SIZE];
    sha256_ctx_t ctx;
    sha256_init(&ctx);
    sha256_update(&ctx, salt_hex, 16);
    sha256_update(&ctx, password, strlen(password));
    sha256_final(&ctx, digest);

    for (int r = 1; r < AUTH_HASH_ROUNDS; r++) {
        sha256_init(&ctx);
        sha256_update(&ctx, digest, SHA256_DIGEST_SIZE);
        sha256_update(&ctx, salt_hex, 16);
        sha256_final(&ctx, digest);
    }

    char hash_hex[65];
    auth_hex_encode(digest, SHA256_DIGEST_SIZE, hash_hex);
    snprintf(out, AUTH_PASS_MAX, "%s%s$%s", AUTH_HASH_PREFIX, salt_hex, hash_hex);
}

static void auth_store_password(char dst[AUTH_PASS_MAX], const char *password) {
    if (strncmp(password, AUTH_HASH_PREFIX, 6) == 0 && strlen(password) >= 23) {
        strncpy(dst, password, AUTH_PASS_MAX - 1);
        dst[AUTH_PASS_MAX - 1] = '\0';
        return;
    }
    uint64_t r = aslr_rand();
    uint8_t salt[8];
    memcpy(salt, &r, sizeof(salt));
    char salt_hex[17];
    auth_hex_encode(salt, sizeof(salt), salt_hex);
    auth_compute_salted_hash(salt_hex, password, dst);
}

/* Login screen UI state */
static char input_user[AUTH_NAME_MAX] = "";
static char input_pass[AUTH_PASS_MAX] = "";
static int focused_field = 0; /* 0 = user list, 1 = password, 2 = sign in button */
static char error_message[64] = "";
static uint32_t error_time = 0;
static bool button_hover = false;
static int  list_hot = -1;        /* hovered account row, -1 = none     */
static bool pass_hover = false;   /* pointer over the password field    */
static char  pass_mask = '*';     /* mask glyph drawn per password char */
static uint32_t shake_start = 0;  /* ms timestamp of the last failure    */
static uint32_t fade_start = 0;   /* ms timestamp of the fade-in         */

/* ---- Lock screen user list (rows come from the auth users table) -------- */

#define LOGIN_CARD_W   400
#define LOGIN_ROW_H    30
#define LOGIN_ROWS_VIS 4

/* Failed-login feedback: a short horizontal shake of the whole card, driven
 * by the wall clock so the amplitude is framerate-independent. */
#define LOGIN_SHAKE_MS 340
#define LOGIN_SHAKE_PX 7

/* (Re)entering the lock screen fades the card in over the wallpaper. */
#define LOGIN_FADE_MS  220
#define LOGIN_TINT     RGB(0x14, 0x14, 0x14)

static char login_users[AUTH_MAX_USERS][AUTH_NAME_MAX];
static int  login_user_count;
static int  login_user_sel;      /* selected row index into login_users    */
static int  login_list_scroll;   /* first visible row when the list wraps */

static int login_vis_rows(void) {
    int v = login_user_count;
    if (v > LOGIN_ROWS_VIS) v = LOGIN_ROWS_VIS;
    if (v < 1) v = 1;
    return v;
}

static int login_max_scroll(void) {
    int m = login_user_count - login_vis_rows();
    return m < 0 ? 0 : m;
}

typedef struct {
    rect_t card;
    rect_t list;      /* block enclosing the visible account rows */
    rect_t rows[LOGIN_ROWS_VIS];
    int   row_count;
    rect_t pass;
    rect_t button;
    int   err_y;
} login_layout_t;

static void login_layout(login_layout_t *L, int scr_w, int scr_h) {
    int vis = login_vis_rows();
    int card_h = 266 + vis * LOGIN_ROW_H;
    int card_x = (scr_w - LOGIN_CARD_W) / 2;
    int card_y = (scr_h - card_h) / 2 - 20;
    if (card_y < 8) card_y = 8;
    L->card.x = card_x;
    L->card.y = card_y;
    L->card.w = LOGIN_CARD_W;
    L->card.h = card_h;

    int rows_x = card_x + 40;
    int rows_w = LOGIN_CARD_W - 80;
    int rows_y = card_y + 146;
    L->row_count = vis;
    for (int i = 0; i < vis; i++) {
        L->rows[i].x = rows_x;
        L->rows[i].y = rows_y + i * LOGIN_ROW_H;
        L->rows[i].w = rows_w;
        L->rows[i].h = LOGIN_ROW_H - 4;
    }
    L->list.x = rows_x - 6;
    L->list.y = rows_y - 6;
    L->list.w = rows_w + 12;
    L->list.h = vis * LOGIN_ROW_H + 6;

    int inp_w = 300;
    int inp_x = card_x + (LOGIN_CARD_W - inp_w) / 2;
    int p_y = rows_y + vis * LOGIN_ROW_H + 12;
    L->pass.x = inp_x;
    L->pass.y = p_y;
    L->pass.w = inp_w;
    L->pass.h = 36;
    L->button.x = inp_x;
    L->button.y = p_y + 52;
    L->button.w = inp_w;
    L->button.h = 38;
    L->err_y = p_y + 40;
}

static void login_users_refresh(void) {
    login_user_count = auth_get_users(login_users, AUTH_MAX_USERS);
    if (login_user_sel >= login_user_count)
        login_user_sel = login_user_count - 1;
    if (login_user_sel < 0) login_user_sel = 0;
    if (login_list_scroll > login_max_scroll())
        login_list_scroll = login_max_scroll();
    if (login_list_scroll < 0) login_list_scroll = 0;
    if (login_user_count > 0)
        ui_strcpy(input_user, sizeof(input_user), login_users[login_user_sel]);
}

static void login_list_move(int delta) {
    if (login_user_count <= 0) return;
    login_user_sel += delta;
    if (login_user_sel < 0) login_user_sel = login_user_count - 1;
    if (login_user_sel >= login_user_count) login_user_sel = 0;
    if (login_user_sel < login_list_scroll)
        login_list_scroll = login_user_sel;
    if (login_user_sel >= login_list_scroll + login_vis_rows())
        login_list_scroll = login_user_sel - login_vis_rows() + 1;
    if (login_list_scroll > login_max_scroll())
        login_list_scroll = login_max_scroll();
    if (login_list_scroll < 0) login_list_scroll = 0;
    ui_strcpy(input_user, sizeof(input_user), login_users[login_user_sel]);
}

/* Initialize users with default credentials */
void auth_init(void) {
    user_count = 0;
    memset(auth_fail_count, 0, sizeof(auth_fail_count));
    memset(auth_lock_until, 0, sizeof(auth_lock_until));
    /* Default user: username = "myos", password = "myos" (stored salted+hashed) */
    strncpy(users[0].username, "myos", AUTH_NAME_MAX - 1);
    users[0].username[AUTH_NAME_MAX - 1] = '\0';
    auth_store_password(users[0].password, "myos");
    users[0].active = true;
    user_count = 1;

    /* No implicit session: gated os_control commands stay denied until a
     * real AUTH_LOGIN sets current_user via auth_set_current_user(). */
    current_user[0] = '\0';
    system_locked = true;
    focused_field = 1;   /* password field: the user row is preselected */
    input_user[0] = '\0';
    input_pass[0] = '\0';
    error_message[0] = '\0';
    login_user_sel = 0;
    login_list_scroll = 0;
    button_hover = false;
    list_hot = -1;
    pass_hover = false;
    error_time = 0;
    shake_start = 0;
    fade_start = timer_get_ms();   /* the lock screen fades in over the desktop */

    /* Restore accounts from persistent storage */
    in_storage_load = true;
    storage_load_users();
    in_storage_load = false;
}

bool auth_validate(const char *username, const char *password) {
    if (!username || !password) return false;
    uint64_t now = timer_get_seconds();
    for (int i = 0; i < user_count; i++) {
        if (!users[i].active || strcmp(users[i].username, username) != 0) continue;
        if (auth_lock_until[i] > now) {
            return false; /* Login rate limit active */
        }
        bool ok = false;
        if (strncmp(users[i].password, AUTH_HASH_PREFIX, 6) == 0 &&
            strlen(users[i].password) >= 23 && users[i].password[22] == '$') {
            char salt_hex[17];
            memcpy(salt_hex, users[i].password + 6, 16);
            salt_hex[16] = '\0';
            char expected[AUTH_PASS_MAX];
            auth_compute_salted_hash(salt_hex, password, expected);
            ok = auth_ct_equal(users[i].password, expected);
        } else {
            ok = auth_ct_equal(users[i].password, password);
        }
        if (ok) {
            auth_fail_count[i] = 0;
            auth_lock_until[i] = 0;
            return true;
        }
        auth_fail_count[i]++;
        if (auth_fail_count[i] >= AUTH_MAX_FAILS) {
            auth_lock_until[i] = now + AUTH_LOCKOUT_SECS;
            auth_fail_count[i] = 0;
        }
        return false;
    }
    return false;
}

bool auth_add_user(const char *username, const char *password) {
    if (!username || !password || username[0] == '\0') return false;
    /* Check if user already exists -> update password */
    for (int i = 0; i < user_count; i++) {
        if (strcmp(users[i].username, username) == 0) {
            auth_store_password(users[i].password, password);
            users[i].active = true;
            auth_fail_count[i] = 0;
            auth_lock_until[i] = 0;
            if (!in_storage_load) storage_save_users();
            return true;
        }
    }
    /* Add new user */
    if (user_count >= AUTH_MAX_USERS) return false;
    strncpy(users[user_count].username, username, AUTH_NAME_MAX - 1);
    users[user_count].username[AUTH_NAME_MAX - 1] = '\0';
    auth_store_password(users[user_count].password, password);
    users[user_count].active = true;
    auth_fail_count[user_count] = 0;
    auth_lock_until[user_count] = 0;
    user_count++;
    if (!in_storage_load) storage_save_users();
    return true;
}

bool auth_change_password(const char *username, const char *new_password) {
    if (!username || !new_password) return false;
    for (int i = 0; i < user_count; i++) {
        if (strcmp(users[i].username, username) == 0) {
            auth_store_password(users[i].password, new_password);
            auth_fail_count[i] = 0;
            auth_lock_until[i] = 0;
            if (!in_storage_load) storage_save_users();
            return true;
        }
    }
    return false;
}

int auth_export_records(auth_user_t *dest, int max) {
    if (!dest || max <= 0) return 0;
    int cnt = 0;
    for (int i = 0; i < user_count && cnt < max; i++) {
        if (users[i].active) {
            dest[cnt] = users[i];
            cnt++;
        }
    }
    return cnt;
}

void auth_import_record(const auth_user_t *rec) {
    if (!rec || rec->username[0] == '\0') return;
    auth_add_user(rec->username, rec->password);
}

int auth_get_users(char names[][AUTH_NAME_MAX], int max_users) {
    int count = 0;
    for (int i = 0; i < user_count && count < max_users; i++) {
        if (users[i].active) {
            strncpy(names[count], users[i].username, AUTH_NAME_MAX - 1);
            names[count][AUTH_NAME_MAX - 1] = '\0';
            count++;
        }
    }
    return count;
}

const char *auth_get_current_user(void) {
    return current_user;
}

void auth_set_current_user(const char *username) {
    if (!username) return;
    strncpy(current_user, username, AUTH_NAME_MAX - 1);
    current_user[AUTH_NAME_MAX - 1] = '\0';
}

void login_set_mask_char(char c) {
    pass_mask = (c >= 32 && c <= 126) ? c : '*';
}

char login_mask_char(void) {
    return pass_mask;
}

/* ---- motion helpers ------------------------------------------------------ */

/* Horizontal shake offset while a failed login is still fresh (0 afterwards).
 * A decaying oscillation: the amplitude shrinks to zero over LOGIN_SHAKE_MS. */
static int login_shake_offset(void) {
    if (!shake_start) return 0;
    uint32_t now = timer_get_ms();
    if (now - shake_start >= LOGIN_SHAKE_MS) {
        shake_start = 0;
        return 0;
    }
    uint32_t t = now - shake_start;
    /* one direction step per fifth of the duration, amplitude decays linearly */
    int seg = LOGIN_SHAKE_MS / 5;
    int sign = ((t / (unsigned)seg) & 1) ? -1 : 1;
    int amp = LOGIN_SHAKE_PX * (int)(LOGIN_SHAKE_MS - t) / (int)LOGIN_SHAKE_MS;
    return amp * sign;
}

/* 0..255 fade-in progress of the lock screen, 255 = fully opaque. */
static int login_fade_alpha(void) {
    if (!fade_start) return 255;
    uint32_t now = timer_get_ms();
    if (now - fade_start >= LOGIN_FADE_MS) {
        fade_start = 0;
        return 255;
    }
    int a = (int)(255u * (now - fade_start) / LOGIN_FADE_MS);
    return a < 0 ? 0 : (a > 255 ? 255 : a);
}

bool login_is_locked(void) {
    return system_locked;
}

void login_lock(void) {
    system_locked = true;
    current_user[0] = '\0';   /* locked screen = no authenticated session */
    input_pass[0] = '\0';
    error_message[0] = '\0';
    button_hover = false;
    list_hot = -1;
    pass_hover = false;
    error_time = 0;
    shake_start = 0;
    fade_start = timer_get_ms();   /* fade in over whatever was on screen */
    /* Preselect the account that is currently signed in (or the first one). */
    login_user_count = auth_get_users(login_users, AUTH_MAX_USERS);
    login_user_sel = 0;
    for (int i = 0; i < login_user_count; i++) {
        if (strcmp(login_users[i], auth_get_current_user()) == 0) {
            login_user_sel = i;
            break;
        }
    }
    login_list_scroll = 0;
    if (login_user_sel >= login_max_scroll() + login_vis_rows())
        login_user_sel = 0;
    if (login_user_count > 0)
        ui_strcpy(input_user, sizeof(input_user), login_users[login_user_sel]);
    focused_field = 1;
}

void login_unlock(void) {
    system_locked = false;
    input_pass[0] = '\0';
    error_message[0] = '\0';
    shake_start = 0;
    fade_start = 0;
    cursor_set_context(CUR_CTX_NORMAL);
    wm_window_t *term = wm_find("MyOS Terminal");
    if (!term) term = wm_find("Terminal");
    if (term) wm_focus(term);
}

/* Helper functions for direct drawing onto the backbuffer */
static inline void put_pixel(uint32_t *bb, int stride, int x, int y, int scr_w, int scr_h, color_t c) {
    if (x >= 0 && y >= 0 && x < scr_w && y < scr_h) {
        bb[(size_t)y * (size_t)stride + x] = c;
    }
}

static void draw_bb_text(uint32_t *bb, int stride, const baked_font_t *f, int x, int y,
                         int scr_w, int scr_h, const char *str, color_t c) {
    (void)scr_w; (void)scr_h;
    text_draw_bb(bb, stride, f, x, y, str, c);
}

static void draw_bb_round_rect(uint32_t *bb, int stride, int scr_w, int scr_h,
                               const rect_t *r, int radius, color_t c, int alpha) {
    if (r->w <= 0 || r->h <= 0) return;
    if (radius <= 0) {
        for (int y = r->y; y < r->y + r->h; y++) {
            if (y < 0 || y >= scr_h) continue;
            for (int x = r->x; x < r->x + r->w; x++) {
                if (x < 0 || x >= scr_w) continue;
                if (alpha >= 255) bb[(size_t)y * (size_t)stride + x] = c;
                else {
                    uint32_t d = bb[(size_t)y * (size_t)stride + x];
                    uint32_t r0 = ((d >> 16) & 0xFF) + ((((c >> 16) & 0xFF) - ((d >> 16) & 0xFF)) * alpha) / 255;
                    uint32_t g0 = ((d >> 8) & 0xFF) + ((((c >> 8) & 0xFF) - ((d >> 8) & 0xFF)) * alpha) / 255;
                    uint32_t b0 = (d & 0xFF) + (((c & 0xFF) - (d & 0xFF)) * alpha) / 255;
                    bb[(size_t)y * (size_t)stride + x] = (r0 << 16) | (g0 << 8) | b0;
                }
            }
        }
        return;
    }

    if (radius * 2 > r->w) radius = r->w / 2;
    if (radius * 2 > r->h) radius = r->h / 2;

    rect_t body = { r->x, r->y + radius, r->w, r->h - radius * 2 };
    rect_t top  = { r->x + radius, r->y, r->w - radius * 2, radius };
    rect_t bot  = { r->x + radius, r->y + r->h - radius, r->w - radius * 2, radius };

    /* Fill straight rectangles */
    const rect_t rects[3] = { body, top, bot };
    for (int ri = 0; ri < 3; ri++) {
        const rect_t *rc = &rects[ri];
        for (int y = rc->y; y < rc->y + rc->h; y++) {
            if (y < 0 || y >= scr_h) continue;
            for (int x = rc->x; x < rc->x + rc->w; x++) {
                if (x < 0 || x >= scr_w) continue;
                if (alpha >= 255) bb[(size_t)y * (size_t)stride + x] = c;
                else {
                    uint32_t d = bb[(size_t)y * (size_t)stride + x];
                    uint32_t r0 = ((d >> 16) & 0xFF) + ((((c >> 16) & 0xFF) - ((d >> 16) & 0xFF)) * alpha) / 255;
                    uint32_t g0 = ((d >> 8) & 0xFF) + ((((c >> 8) & 0xFF) - ((d >> 8) & 0xFF)) * alpha) / 255;
                    uint32_t b0 = (d & 0xFF) + (((c & 0xFF) - (d & 0xFF)) * alpha) / 255;
                    bb[(size_t)y * (size_t)stride + x] = (r0 << 16) | (g0 << 8) | b0;
                }
            }
        }
    }

    /* Subpixel antialiased corner circles */
    int r4 = radius * 4;
    int r4_sq = r4 * r4;
    int corners[4][2] = {
        { r->x + radius, r->y + radius },
        { r->x + r->w - radius - 1, r->y + radius },
        { r->x + radius, r->y + r->h - radius - 1 },
        { r->x + r->w - radius - 1, r->y + r->h - radius - 1 },
    };
    for (int k = 0; k < 4; k++) {
        int cx = corners[k][0], cy = corners[k][1];
        for (int dy = 0; dy < radius; dy++) {
            for (int dx = 0; dx < radius; dx++) {
                int x = (k & 1) ? (cx + dx) : (cx - radius + 1 + dx);
                int y = (k & 2) ? (cy + dy) : (cy - radius + 1 + dy);
                if (x < 0 || y < 0 || x >= scr_w || y >= scr_h) continue;

                int sx = (x - cx) * 4;
                int sy = (y - cy) * 4;
                int cov = 0;
                if ((sx + 1) * (sx + 1) + (sy + 1) * (sy + 1) <= r4_sq) cov++;
                if ((sx + 3) * (sx + 3) + (sy + 1) * (sy + 1) <= r4_sq) cov++;
                if ((sx + 1) * (sx + 1) + (sy + 3) * (sy + 3) <= r4_sq) cov++;
                if ((sx + 3) * (sx + 3) + (sy + 3) * (sy + 3) <= r4_sq) cov++;
                if (cov == 0) continue;

                int eff_alpha = (alpha * cov) / 4;
                if (eff_alpha >= 255) {
                    put_pixel(bb, stride, x, y, scr_w, scr_h, c);
                } else {
                    uint32_t d = bb[(size_t)y * (size_t)stride + x];
                    uint32_t r0 = ((d >> 16) & 0xFF) + ((((c >> 16) & 0xFF) - ((d >> 16) & 0xFF)) * eff_alpha) / 255;
                    uint32_t g0 = ((d >> 8) & 0xFF) + ((((c >> 8) & 0xFF) - ((d >> 8) & 0xFF)) * eff_alpha) / 255;
                    uint32_t b0 = (d & 0xFF) + (((c & 0xFF) - (d & 0xFF)) * eff_alpha) / 255;
                    bb[(size_t)y * (size_t)stride + x] = (r0 << 16) | (g0 << 8) | b0;
                }
            }
        }
    }
}

static void draw_bb_round_outline(uint32_t *bb, int stride, int scr_w, int scr_h,
                                  const rect_t *r, int radius, color_t c, int alpha) {
    if (r->w <= 0 || r->h <= 0) return;
    if (radius * 2 > r->w) radius = r->w / 2;
    if (radius * 2 > r->h) radius = r->h / 2;
    rect_t top = { r->x + radius, r->y, r->w - radius * 2, 1 };
    rect_t bot = { r->x + radius, r->y + r->h - 1, r->w - radius * 2, 1 };
    rect_t lft = { r->x, r->y + radius, 1, r->h - radius * 2 };
    rect_t rgt = { r->x + r->w - 1, r->y + radius, 1, r->h - radius * 2 };
    draw_bb_round_rect(bb, stride, scr_w, scr_h, &top, 0, c, alpha);
    draw_bb_round_rect(bb, stride, scr_w, scr_h, &bot, 0, c, alpha);
    draw_bb_round_rect(bb, stride, scr_w, scr_h, &lft, 0, c, alpha);
    draw_bb_round_rect(bb, stride, scr_w, scr_h, &rgt, 0, c, alpha);

    int ro = radius * radius;
    int ri = (radius - 1) * (radius - 1);
    for (int q = 0; q < 4; q++) {
        int sx = (q & 1) ? 1 : -1, sy = (q & 2) ? 1 : -1;
        int cx = (q & 1) ? (r->x + r->w - radius - 1) : (r->x + radius);
        int cy = (q & 2) ? (r->y + r->h - radius - 1) : (r->y + radius);
        for (int dy = 0; dy <= radius; dy++) {
            for (int dx = 0; dx <= radius; dx++) {
                int d2 = dx * dx + dy * dy;
                if (d2 <= ro && d2 >= ri) {
                    int px_x = cx + sx * dx;
                    int px_y = cy + sy * dy;
                    if (px_x >= 0 && px_y >= 0 && px_x < scr_w && px_y < scr_h) {
                        uint32_t d = bb[(size_t)px_y * (size_t)stride + px_x];
                        uint32_t r0 = ((d >> 16) & 0xFF) + ((((c >> 16) & 0xFF) - ((d >> 16) & 0xFF)) * alpha) / 255;
                        uint32_t g0 = ((d >> 8) & 0xFF) + ((((c >> 8) & 0xFF) - ((d >> 8) & 0xFF)) * alpha) / 255;
                        uint32_t b0 = (d & 0xFF) + (((c & 0xFF) - (d & 0xFF)) * alpha) / 255;
                        bb[(size_t)px_y * (size_t)stride + px_x] = (r0 << 16) | (g0 << 8) | b0;
                    }
                }
            }
        }
    }
}

/* ---- cached static background --------------------------------------------
 * card, shadow, logo and titles add more blending on top. None of that changes
 * between frames, so the composited result is cached in login_bg and only
 * rebuilt when the wallpaper changes. Each repaint is then one straight copy
 * plus the small dynamic layers (input boxes, text, caret, button). */
static uint32_t *login_bg;
static int       login_bg_w, login_bg_h;
static uint32_t  login_bg_sig;
static bool      login_bg_valid;

/* Sample a spread of wallpaper pixels so a theme/wallpaper change invalidates
 * the cache without the desktop having to tell us explicitly. */

/* Draw the wallpaper-independent static layers (tint, card, shadow, glint,
 * logo, titles) onto dst. */
/* Drop the full-screen cache: it exists only to make the lock screen cheap,
 * and holding 5.76 MB of heap while the desktop runs is waste. Called on
 * unlock (and on lock re-entry the cache simply rebuilds from the wallpaper). */
void login_release_cache(void) {
    if (login_bg) {
        kfree(login_bg);
        login_bg = NULL;
        login_bg_valid = false;
    }
}

static void login_draw_static(uint32_t *dst, int dstride, int w, int h) {
    login_users_refresh();
    login_layout_t L;
    login_layout(&L, w, h);

    /* Baked wallpaper.png background with a 48% dark scrim so the neutral
     * login card and MYOS_LOGO_MD stay crisp and readable. */
    myos_wp_render(dst, dstride, w, h, 48);

    /* Crisp flat neutral login card (#161618 with 1px #2A2A2E border). */
    rect_t card = L.card;
    for (int y = card.y; y < card.y + card.h; y++) {
        if (y < 0 || y >= h) continue;
        uint32_t *row = dst + (size_t)y * (size_t)dstride;
        for (int x = card.x; x < card.x + card.w; x++) {
            if (x < 0 || x >= w) continue;
            bool border = (y == card.y || y == card.y + card.h - 1 ||
                           x == card.x || x == card.x + card.w - 1);
            row[x] = border ? 0x2A2A2Eu : 0x161618u;
        }
    }

    int card_x = card.x, card_w = card.w, card_y = card.y;
    int logo_cx = card_x + card_w / 2;
    int logo_cy = card_y + 50;
    gfx_draw_app_icon(dst, dstride, w, h, logo_cx - 28, logo_cy - 28, 56, GFX_ICON_MYOS);

    const char *title = "Welcome to MyOS";
    int tw = text_width(font_bold(), title);
    draw_bb_text(dst, dstride, font_bold(), card_x + (card_w - tw) / 2, card_y + 86,
                 w, h, title, TH_TEXT_PRIMARY);

    const char *sub = "SYSTEM READY";
    int sw = text_width(font_ui(), sub);
    draw_bb_text(dst, dstride, font_ui(), card_x + (card_w - sw) / 2, card_y + 108,
                 w, h, sub, TH_TEXT_SECONDARY);

    const char *sub2 = "Sign in to continue";
    int s2w = text_width(font_ui(), sub2);
    draw_bb_text(dst, dstride, font_ui(), card_x + (card_w - s2w) / 2, card_y + 126,
                 w, h, sub2, TH_TEXT_DIM);
}

/* Composite the cached static screen onto the back buffer: straight per-row
 * copies normally, a horizontal shift of the card band while the error shake
 * runs, and a whole-screen blend while the fade-in runs. The vacated strip a
 * shift leaves behind gets the same desktop tint the static layer painted, so
 * the edge of the moving card never shows raw wallpaper. */
static void login_blit_bg(uint32_t *bb, int stride, int scr_w, int scr_h,
                          int shake_dx, int fade_alpha,
                          const login_layout_t *L) {
    int y0 = L->card.y - 20;
    int y1 = L->card.y + L->card.h + 20;
    if (y0 < 0) y0 = 0;
    if (y1 > scr_h) y1 = scr_h;

    for (int y = 0; y < scr_h; y++) {
        uint32_t *dst = bb + (size_t)y * (size_t)stride;
        const uint32_t *src = login_bg + (size_t)y * (size_t)scr_w;
        int dx = (y >= y0 && y < y1) ? shake_dx : 0;

        if (dx != 0) {
            int w = scr_w - (dx < 0 ? -dx : dx);
            if (w > 0) {
                if (dx > 0) memcpy(dst + dx, src, (size_t)w * 4u);
                else        memcpy(dst, src - dx, (size_t)w * 4u);
            }
            int vx0 = dx > 0 ? 0 : scr_w + dx;
            int vx1 = dx > 0 ? dx : scr_w;
            for (int x = vx0; x < vx1; x++) {
                uint32_t d = dst[x];
                uint32_t dr = (d >> 16) & 0xFF, dg = (d >> 8) & 0xFF, db = d & 0xFF;
                uint32_t sr = (LOGIN_TINT >> 16) & 0xFF;
                uint32_t sg = (LOGIN_TINT >> 8) & 0xFF;
                uint32_t sb = LOGIN_TINT & 0xFF;
                uint32_t a = 170;
                dst[x] = ((sr * a + dr * (255 - a)) / 255u) << 16 |
                         ((sg * a + dg * (255 - a)) / 255u) << 8 |
                         ((sb * a + db * (255 - a)) / 255u);
            }
        } else if (fade_alpha >= 255) {
            memcpy(dst, src, (size_t)scr_w * 4u);
        } else {
            uint32_t a = (uint32_t)fade_alpha;
            for (int x = 0; x < scr_w; x++) {
                uint32_t d = dst[x], s = src[x];
                uint32_t dr = (d >> 16) & 0xFF, dg = (d >> 8) & 0xFF, db = d & 0xFF;
                uint32_t sr = (s >> 16) & 0xFF, sg = (s >> 8) & 0xFF, sb = s & 0xFF;
                dst[x] = ((sr * a + dr * (255 - a)) / 255u) << 16 |
                         ((sg * a + dg * (255 - a)) / 255u) << 8 |
                         ((sb * a + db * (255 - a)) / 255u);
            }
        }
    }
}

/* Render login screen */
void login_render(uint32_t *bb, int stride, int scr_w, int scr_h) {
    if (!system_locked) return;

    /* The card height follows the number of accounts, so the account list has
     * to be known before the static layer (and its cache key) is computed. */
    login_users_refresh();

    /* Keep the cache matched to the current screen size. */
    if (login_bg && (login_bg_w != scr_w || login_bg_h != scr_h)) {
        kfree(login_bg);
        login_bg = NULL;
        login_bg_valid = false;
    }
    if (!login_bg) {
        login_bg = (uint32_t *)kmalloc((size_t)scr_w * (size_t)scr_h * 4u);
        if (login_bg) { login_bg_w = scr_w; login_bg_h = scr_h; login_bg_valid = false; }
        else {
            static bool warned_alloc;
            if (!warned_alloc) {
                warned_alloc = true;
                kprintf("[LOGIN] %ux%u cache allocation failed; rendering inline\n",
                        (unsigned)scr_w, (unsigned)scr_h);
            }
        }
    }

    int shake_dx = login_shake_offset();
    int fade_alpha = login_fade_alpha();
    login_layout_t L;
    login_layout(&L, scr_w, scr_h);

    bool full = false;
    if (login_bg) {
        /* Cache key: the wallpaper is only repainted when the shell asks for
         * it (theme/mode change), so a generation counter is a stable key.
         * Pixel sampling was both slow and wrong here: every caret blink and
         * cursor move changed the hash, the cache then rebuilt from an
         * already-composited frame, and the login scrim compounded until the
         * wallpaper went pure black on some boots. */
        uint32_t sig = desktop_wallpaper_epoch ^
                       ((uint32_t)login_user_count * 2654435761u) ^
                       ((uint32_t)ui_theme_get_preset() * 0x9E3779B1u);
        if (!login_bg_valid || sig != login_bg_sig) {
            /* Start the cache from the pristine wallpaper, not from the back
             * buffer (which already carries last frame's composite, tint
             * included). This is what keeps the wallpaper bright. */
            desktop_paint_wallpaper(login_bg, scr_w);
            login_draw_static(login_bg, scr_w, scr_w, scr_h);
            login_bg_sig = sig;
            login_bg_valid = true;
            full = true;
        }
        login_blit_bg(bb, stride, scr_w, scr_h, shake_dx, fade_alpha, &L);
    } else {
        /* No cache available (allocation failed): render static layers inline.
         * The wallpaper has to be repainted each frame here because there is
         * no cached copy to restore it from. */
        desktop_paint_wallpaper(bb, stride);
        login_draw_static(bb, stride, scr_w, scr_h);
        full = true;
    }

    /* ---- dynamic layers: small, redrawn every frame ---- */
    /* The shake is a rigid shift of the card, so every dynamic element moves
     * with it. */
    if (shake_dx != 0) {
        L.card.x += shake_dx;
        L.list.x += shake_dx;
        L.pass.x += shake_dx;
        L.button.x += shake_dx;
        for (int i = 0; i < L.row_count; i++) L.rows[i].x += shake_dx;
    }
    int card_w = L.card.w, card_x = L.card.x, card_y = L.card.y;
    bool p_error = (error_message[0] != '\0');

    /* User list rows: selectable accounts from the auth users table */
    for (int i = 0; i < L.row_count; i++) {
        int idx = login_list_scroll + i;
        if (idx < 0 || idx >= login_user_count) continue;
        rect_t *r = &L.rows[i];
        bool sel = (idx == login_user_sel);
        bool hov = (list_hot == idx) && !sel;
        const char *name = login_users[idx];
        draw_bb_round_rect(bb, stride, scr_w, scr_h, r, 6,
                           sel ? TH_SELECTION : TH_SURFACE_ALT, 255);
        draw_bb_round_outline(bb, stride, scr_w, scr_h, r, 6,
                              sel ? TH_ACCENT_PRIMARY
                                  : hov ? TH_TEXT_MUTED : TH_BORDER, 255);
        rect_t av = { r->x + 8, r->y + 3, 20, 20 };
        draw_bb_round_rect(bb, stride, scr_w, scr_h, &av, 10,
                           sel ? TH_ACCENT_PRIMARY : TH_BORDER, 255);
        char ini[2];
        ini[0] = (name[0] >= 'a' && name[0] <= 'z') ? (char)(name[0] - 32) : name[0];
        ini[1] = '\0';
        draw_bb_text(bb, stride, font_bold(), av.x + 6, av.y + 2, scr_w, scr_h,
                     ini, RGB(0xFF, 0xFF, 0xFF));
        draw_bb_text(bb, stride, sel ? font_bold() : font_ui(),
                     r->x + 36, r->y + 5, scr_w, scr_h, name,
                     sel ? TH_TEXT_PRIMARY : TH_TEXT_MUTED);
        if (sel) {
            rect_t mk = { r->x + r->w - 16, r->y + 9, 8, 8 };
            draw_bb_round_rect(bb, stride, scr_w, scr_h, &mk, 4,
                               TH_ACCENT_PRIMARY, 255);
        }
    }

    /* Focus ring on the account list while it owns the keyboard. */
    if (focused_field == 0 && login_user_count > 0) {
        draw_bb_round_outline(bb, stride, scr_w, scr_h, &L.list, 8,
                              TH_ACCENT_PRIMARY, 210);
    }

    /* Password Input Box: flat field with a focus ring, or a red error ring
     * while a failed login is still on screen. */
    rect_t p_box = L.pass;
    bool p_focus = (focused_field == 1);
    ui_render_field(bb, stride, &p_box);
    if (p_error) {
        draw_bb_round_outline(bb, stride, scr_w, scr_h, &p_box, 8, TH_TERM_ERR, 235);
    } else if (p_focus) {
        draw_bb_round_outline(bb, stride, scr_w, scr_h, &p_box, 8,
                              TH_ACCENT_PRIMARY, 220);
    } else if (pass_hover) {
        draw_bb_round_outline(bb, stride, scr_w, scr_h, &p_box, 8, TH_TEXT_MUTED, 200);
    }

    char mask[2] = { pass_mask, '\0' };
    int mask_w = text_width(font_ui(), mask);
    int visible = (int)strlen(input_pass);
    while (visible > 0 && 14 + visible * mask_w > p_box.w - 8) visible--;
    if (visible < 0) visible = 0;

    if (visible == 0) {
        draw_bb_text(bb, stride, font_ui(), p_box.x + 14, p_box.y + 10, scr_w, scr_h,
                     "Password", TH_TEXT_MUTED);
    } else {
        for (int d = 0; d < visible; d++) {
            draw_bb_text(bb, stride, font_ui(), p_box.x + 14 + d * mask_w,
                         p_box.y + 10, scr_w, scr_h, mask, TH_TEXT_PRIMARY);
        }
    }
    if (p_focus && ((timer_get_ms() / 500) % 2 == 0)) {
        int cx = p_box.x + 14 + (visible * mask_w);
        rect_t cur = { cx, p_box.y + 8, 2, 20 };
        draw_bb_round_rect(bb, stride, scr_w, scr_h, &cur, 0, TH_ACCENT_PRIMARY, 255);
    }

    /* Error Message display (if any) */
    if (error_message[0]) {
        int ew = text_width(font_ui(), error_message);
        draw_bb_text(bb, stride, font_ui(), card_x + (card_w - ew) / 2, L.err_y,
                     scr_w, scr_h, error_message, TH_TERM_ERR);
    }

    /* Sign In Button: flat accent button */
    rect_t btn = L.button;
    ui_render_button(bb, stride, &btn, "Sign In", font_bold(), button_hover,
                     focused_field == 2, RGB(0xFF, 0xFF, 0xFF));

    /* Damage only what can change frame to frame: the full screen when the
     * cached background was just rebuilt, or while the fade-in / error shake
     * runs (they touch the whole screen), otherwise just the card interior
     * that holds the user rows, password box, error text, button and caret. */
    if (full || fade_alpha < 255 || shake_dx != 0) {
        fb_add_damage(0, 0, scr_w, scr_h);
    } else {
        int dy = L.rows[0].y - 10;
        int dh = (card_y + L.card.h - 12) - dy;
        if (dy < 0) { dh += dy; dy = 0; }
        if (dh > 0) fb_add_damage(card_x, dy, card_w, dh);
    }
}

static void try_login(void) {
    login_users_refresh();
    if (login_user_count <= 0) {
        strncpy(error_message, "No user accounts", sizeof(error_message) - 1);
        return;
    }
    const char *u = login_users[login_user_sel];
    if (auth_validate(u, input_pass)) {
        auth_set_current_user(u);
        ui_strcpy(input_user, sizeof(input_user), u);
        login_unlock();
    } else {
        strncpy(error_message, "Invalid username or password", sizeof(error_message) - 1);
        input_pass[0] = '\0';
        focused_field = 1;
        error_time = timer_get_seconds();
        shake_start = timer_get_ms();   /* the card shakes on the failed attempt */
    }
}

/* Event handler for login screen */
bool login_handle_event(const gui_event_t *ev) {
    if (!system_locked || !ev) return false;

    fb_info_t *fb = fb_get_info();
    int scr_w = fb ? (int)fb->width : 1024;
    int scr_h = fb ? (int)fb->height : 768;

    login_users_refresh();
    login_layout_t L;
    login_layout(&L, scr_w, scr_h);

    if (ev->type == EV_MOUSE_MOVE) {
        button_hover = rect_contains_point(&L.button, ev->x, ev->y);
        pass_hover = rect_contains_point(&L.pass, ev->x, ev->y);
        int hot = -1;
        for (int i = 0; i < L.row_count; i++) {
            int idx = login_list_scroll + i;
            if (idx < login_user_count &&
                rect_contains_point(&L.rows[i], ev->x, ev->y)) {
                hot = idx;
                break;
            }
        }
        list_hot = hot;
        /* Cursor context follows whatever the pointer is over. */
        if (button_hover || list_hot >= 0) cursor_set_context(CUR_CTX_HAND);
        else if (pass_hover)               cursor_set_context(CUR_CTX_TEXT);
        else                               cursor_set_context(CUR_CTX_NORMAL);
        return true;
    }

    if (ev->type == EV_MOUSE_DOWN) {
        for (int i = 0; i < L.row_count; i++) {
            int idx = login_list_scroll + i;
            if (rect_contains_point(&L.rows[i], ev->x, ev->y)) {
                if (idx < login_user_count) login_list_move(idx - login_user_sel);
                focused_field = 0;
                return true;
            }
        }
        if (rect_contains_point(&L.pass, ev->x, ev->y)) {
            focused_field = 1;
            return true;
        }
        if (rect_contains_point(&L.button, ev->x, ev->y)) {
            try_login();
            return true;
        }
    }

    if (ev->type == EV_KEY_DOWN) {
        error_message[0] = '\0'; /* clear error on keypress */

        if (ev->ascii == '\t') {
            focused_field = (focused_field + 1) % 3;
            return true;
        }
        /* Up/Down move the user selection */
        if (ev->keycode == GUIKEY_UP) {
            login_list_move(-1);
            focused_field = 0;
            return true;
        }
        if (ev->keycode == GUIKEY_DOWN) {
            login_list_move(1);
            focused_field = 0;
            return true;
        }
        if (ev->ascii == '\r' || ev->ascii == '\n') {
            if (focused_field == 0) {
                focused_field = 1;   /* Enter on the list -> go to the password */
            } else {
                try_login();
            }
            return true;
        }
        if (ev->ascii == '\b' || ev->keycode == GUIKEY_BACKSPACE) {
            int len = (int)strlen(input_pass);
            if (len > 0) input_pass[len - 1] = '\0';
            return true;
        }

        /* Printable character: the username comes from the selected row, so
         * typing always goes to the password field. */
        if (ev->ascii >= 32 && ev->ascii <= 126) {
            if (focused_field != 0) {
                int len = (int)strlen(input_pass);
                if (len < AUTH_PASS_MAX - 2) {
                    input_pass[len] = (char)ev->ascii;
                    input_pass[len + 1] = '\0';
                }
            }
            return true;
        }
    }

    return true;
}
