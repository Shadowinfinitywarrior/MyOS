/* kernel/dbgcmd.c - poll-driven debug serial console (Phase 0).
 *
 * Commands:
 *   dbfb   - framebuffer mode (geometry, pitch, back buffer, damage count)
 *   dbwin  - every WM window: frame and client rects, z, flags, focus
 *   dbtime - frame timing statistics over the last DBG_SAMPLES frames
 *   dbgon  - print a dbtime line every 2s from the frame loop
 *   dbgoff - stop periodic frame logging
 *   dbgunlock - dismiss the lock screen (auth bypass for automated tests)
 *   browse - load a page (/path, file:/path or http://host/path) through the
 *            NetSurf render core and report title/height/link count
 */
#include "timer.h"
#include "../fs/vfs.h"
#include "../include/dbgcmd.h"
#include "../lib/string.h"
#include "../drivers/serial.h"
#include "../drivers/framebuffer.h"
#include "../drivers/keyboard.h"
#include "../drivers/usb_hid.h"
#include "../gui/input.h"
#include "../gui/wm.h"
#include "../gui/desktop.h"
#include "../gui/login.h"
#include "../gui/nscore.h"
#include "../kernel/heap.h"
#include "../kernel/pmm.h"
#include "../kernel/process.h"
#include "../kernel/storage.h"
#include "../kernel/vtty.h"
#include "../lib/printf.h"

/* gui/nsfetch.c - fetch layer for the render core (Phase 6, M2). - DISABLED
 * Stub implementations are used since the module is not linked into the kernel. */
static bool nsfetch_load(const char *target, char *out, int out_size, int *out_len) { (void)target; (void)out; (void)out_size; (void)out_len; return false; }
static const char *nsfetch_last_error(void) { return "NetSurf not built"; }

#define DBG_LINE_MAX 64
#define DBG_SAMPLES  32

static char     line[DBG_LINE_MAX];
static int      line_len;
static bool     periodic;
static uint64_t frame_count;
static uint32_t sample_ms[DBG_SAMPLES];
static int      sample_head;
static int      sample_count;
static uint32_t last_frame_ms;
static uint32_t last_periodic_ms;

static void cmd_help(void) {
    kprintf("[DBG] commands: dbfb framebuffer | dbwin windows | dbtime frame time |"
            " dbgon/dbgoff periodic frame log | fbmode WxH switch display mode |"
            " dbmem heap/pmm/proc stats | heaptest <MiB> heap growth check | procdump [/proc/file] | launch <App> | closeterm |"
            " type <text> | menutype <text> | altf4 | hb on/off | browse /path-or-url |"
            " netstat | fetch http://host/path"
#ifdef MYOS_TEST_CMDS
            " | dbgunlock | persistsave | persistverify | hidstat | crashtest | ping"
#endif
            "\n");
}

#ifdef MYOS_TEST_CMDS
static int parse_int_token(const char **pp) {
    const char *p = *pp;
    while (*p == ' ') p++;
    int neg = 0;
    if (*p == '-') { neg = 1; p++; }
    int v = 0;
    while (*p >= '0' && *p <= '9') {
        v = v * 10 + (*p - '0');
        p++;
    }
    *pp = p;
    return neg ? -v : v;
}

static int parse_str_token(const char **pp, char *out, int out_sz) {
    const char *p = *pp;
    while (*p == ' ') p++;
    int n = 0;
    while (*p && *p != ' ' && n < out_sz - 1) out[n++] = *p++;
    out[n] = '\0';
    *pp = p;
    return n;
}

static void cmd_persistsave(const char *arg) {
    char user[32], pass[64];
    parse_str_token(&arg, user, sizeof(user));
    parse_str_token(&arg, pass, sizeof(pass));
    int theme = parse_int_token(&arg);
    int mouse = parse_int_token(&arg);
    if (!user[0] || !pass[0]) {
        kprintf("[PERSIST] SAVE usage: persistsave <user> <pass> <theme> <mouse>\n");
        return;
    }
    bool uadded = auth_add_user(user, pass);
    int urc = storage_save_users();
    int crc = storage_save_config(theme, (uint8_t)mouse);
    int ok = (storage_is_available() && uadded && urc == 0 && crc == 0) ? 1 : 0;
    kprintf("[PERSIST] SAVE ok=%d avail=%d backend=%s user_added=%d user_rc=%d cfg_rc=%d theme=%d mouse=%d\n",
            ok, storage_is_available() ? 1 : 0, storage_get_backend_name(),
            uadded ? 1 : 0, urc, crc, theme, mouse);
}

static void cmd_hidstat(void) {
    uint32_t kbd = 0, mouse = 0;
    usb_hid_get_stats(&kbd, &mouse);
    kprintf("[HID] stats kbd=%u mouse=%u\n", kbd, mouse);
}

static void cmd_crashtest(void) {
    extern void run_user_program(const char *name);
    kprintf("[CRASHTEST] spawning stacktrip\n");
    run_user_program("stacktrip");
}

static void cmd_browsertest(void) {
    /* Ensure /var/www/js_test.html exists for the Ring 3 worker smoke test */
    extern vfs_node_t *ramfs_create_file(vfs_node_t *parent, const char *name);
    vfs_node_t *dir = vfs_resolve_path("/var/www");
    if (dir) {
        vfs_node_t *hf = vfs_finddir(dir, "js_test.html");
        if (!hf) hf = ramfs_create_file(dir, "js_test.html");
        if (hf) {
            static const char html[] =
                "<html><head><title>MyOS JS Test</title></head>"
                "<body style=\"display:flex;padding:12px\">"
                "<div id=\"out\">pending</div>"
                "<script>var x = 2 + 40; console.log('calc=' + x);"
                "var el = document.getElementById('out');"
                "if (el) el.textContent = 'JS OK: ' + x;"
                "localStorage.setItem('myos_js', 'ok');"
                "setTimeout(function(){ console.log('timer=ok ls=' + localStorage.getItem('myos_js')); }, 1);"
                "</script>"
                "<script>throw new Error('boom');</script>"
                "</body></html>";
            vfs_write(hf, 0, (uint32_t)(sizeof(html) - 1), html);
        }
    }
    vfs_node_t *n = vfs_resolve_path("/initrd/browser_worker.elf");
    if (!n || n->length == 0) {
        kprintf("[BROWSER_TEST] /initrd/browser_worker.elf not found\n");
        return;
    }
    uint32_t sz = (uint32_t)n->length;
    uint8_t *buf = (uint8_t *)kmalloc(sz);
    if (!buf) {
        kprintf("[BROWSER_TEST] OOM allocating %u bytes\n", sz);
        return;
    }
    int got = vfs_read(n, 0, sz, buf);
    if (got <= 0) {
        kfree(buf);
        kprintf("[BROWSER_TEST] read failed (%d)\n", got);
        return;
    }
    kprintf("[BROWSER_TEST] spawning browser_worker (%d bytes from /initrd/browser_worker.elf)\n", got);
    process_create_user("browser_worker", buf, (uint64_t)got);
    kfree(buf);
}

static void cmd_persistverify(const char *arg) {
    char user[32], pass[64];
    parse_str_token(&arg, user, sizeof(user));
    parse_str_token(&arg, pass, sizeof(pass));
    int exp_theme = parse_int_token(&arg);
    int exp_mouse = parse_int_token(&arg);
    if (!user[0] || !pass[0]) {
        kprintf("[PERSIST] VERIFY usage: persistverify <user> <pass> <theme> <mouse>\n");
        return;
    }
    int urc = storage_load_users();
    int got_theme = -999;
    uint8_t got_mouse = 255;
    int crc = storage_load_config(&got_theme, &got_mouse);
    bool uok = auth_validate(user, pass);
    bool cok = (crc == 0 && got_theme == exp_theme && (int)got_mouse == exp_mouse);
    int ok = (storage_is_available() && urc > 0 && uok && cok) ? 1 : 0;
    kprintf("[PERSIST] VERIFY ok=%d avail=%d backend=%s user_rc=%d user_ok=%d cfg_rc=%d cfg_ok=%d theme=%d mouse=%d\n",
            ok, storage_is_available() ? 1 : 0, storage_get_backend_name(),
            urc, uok ? 1 : 0, crc, cok ? 1 : 0, got_theme, (int)got_mouse);
}
#endif /* MYOS_TEST_CMDS */

/* procdump - read a /proc file through the VFS and print it. Verifies the
 * procfs -> ramfs -> VFS read path end to end (C2/C11). */
static void cmd_procdump(const char *arg) {
    while (*arg == ' ') arg++;
    const char *path = *arg ? arg : "/proc/meminfo";
    vfs_node_t *n = vfs_resolve_path(path);
    if (!n) {
        kprintf("[PROC] %s: not found\n", path);
        return;
    }
    char buf[1024];
    int got = vfs_read(n, 0, sizeof(buf) - 1, buf);
    if (got < 0) {
        kprintf("[PROC] %s: read failed\n", path);
        return;
    }
    buf[got] = '\0';
    kprintf("[PROC] %s (%d bytes):\n%s", path, got, buf);
}

static void cmd_dbmem(void) {
    size_t used = 0, free = 0;
    heap_stats(&used, &free);
    kprintf("[MEM] heap_used=%uK heap_free=%uK pmm_free=%llu/%llu pages procs=%u vttys=%d\n",
            (unsigned)(used / 1024), (unsigned)(free / 1024),
            (unsigned long long)pmm_get_free_pages(),
            (unsigned long long)pmm_get_total_pages(),
            (unsigned)process_count(), vtty_count());
}

/* heaptest <MiB>: kernel-allocate N MiB in 64 KiB chunks. The heap starts at
 * 16 MiB and must grow past it (each growth prints a "[HEAP] grew" line)
 * instead of returning NULL. Everything is freed afterwards. Used as the C3
 * (dynamic heap growth) regression check. */
static void cmd_heaptest(const char *arg) {
    uint32_t mib = 40;
    if (arg && *arg) {
        uint32_t v = 0;
        bool any = false;
        for (const char *p = arg; *p; p++) {
            if (*p < '0' || *p > '9') continue;
            v = v * 10 + (uint32_t)(*p - '0');
            any = true;
        }
        if (any) mib = v;
    }
    if (mib < 1 || mib > 120) {
        kprintf("[HEAPTEST] range 1..120 MiB\n");
        return;
    }
    enum { CHUNK = 64 * 1024, MAX_CHUNKS = 2048 };
    static void *chunks[MAX_CHUNKS];
    size_t want = (size_t)mib * 1024 * 1024;
    size_t got = 0;
    int n = 0;
    while (got + CHUNK <= want && n < MAX_CHUNKS) {
        void *p = kmalloc(CHUNK);
        if (!p) break;
        chunks[n++] = p;
        got += CHUNK;
    }
    kprintf("[HEAPTEST] allocated %u MiB in %d chunks%s\n",
            (unsigned)(got / (1024 * 1024)), n,
            (got < want) ? " (stopped short!)" : "");
    for (int i = 0; i < n; i++) kfree(chunks[i]);
    size_t used = 0, free = 0;
    heap_stats(&used, &free);
    kprintf("[HEAPTEST] freed; heap_used=%uK heap_free=%uK\n",
            (unsigned)(used / 1024), (unsigned)(free / 1024));
}

/* Minimal "600x480" parser (no libc stdio in the freestanding kernel). */
static bool parse_wxh(const char *s, int *w, int *h) {
    if (!s) return false;
    int a = 0, b = 0;
    bool got_a = false, got_x = false;
    for (const char *p = s; *p; p++) {
        if (*p >= '0' && *p <= '9') {
            if (got_x) b = b * 10 + (*p - '0');
            else { a = a * 10 + (*p - '0'); got_a = true; }
        } else if (*p == 'x' || *p == 'X') {
            if (got_x || !got_a) return false;
            got_x = true;
        } else {
            return false;
        }
    }
    if (!got_a || !got_x || b <= 0) return false;
    *w = a; *h = b;
    return true;
}

static void cmd_fbmode(const char *arg) {
    int w = 0, h = 0;
    if (!parse_wxh(arg, &w, &h) || w <= 0 || h <= 0) {
        kprintf("[DBG] usage: fbmode 1280x720 (640x480..1920x1080)\n");
        return;
    }
    if (!fb_set_mode((uint16_t)w, (uint16_t)h)) {
        kprintf("[DBG][FB] mode %dx%d not supported\n", w, h);
        return;
    }
    desktop_set_screen(w, h);
    kprintf("[DBG][FB] mode set to %dx%d\n", w, h);
}

static void cmd_dbfb(void) {
    fb_info_t *fb = fb_get_info();
    uint32_t  *bb = fb_get_backbuffer();
    kprintf("[DBG][FB] %ux%ux%u pitch=%u depth=%u refresh=%uHz back=%s damage=%u vsync_frames=%u\n",
            fb->width, fb->height, fb->bpp, fb->pitch, fb->depth, fb->refresh_rate,
            bb ? "sw" : "none", fb_damage_count(), fb->frame_count);
}

static void cmd_dbwin(void) {
    int n = wm_window_count();
    kprintf("[DBG][WIN] count=%d\n", n);
    for (int i = 0; i < n; i++) {
        wm_window_t *w = wm_window_at(i);
        if (!w) continue;
        kprintf("[DBG][WIN] %d '%s' frame=%d,%d %dx%d client=%d,%d %dx%d z=%d flags=0x%x%s%s%s\n",
                i, w->title, w->frame.x, w->frame.y, w->frame.w, w->frame.h,
                w->client.x, w->client.y, w->client.w, w->client.h,
                w->z, w->flags,
                w->focused ? " focused" : "",
                (w->flags & WF_MINIMIZED) ? " minimized" : "",
                (w->flags & WF_MAXIMIZED) ? " maximized" : "");
    }
}

static void cmd_netstat(void) {
    extern uint32_t dhcp_get_ip(void);
    uint32_t ip = dhcp_get_ip();
    if (ip == 0) {
        kprintf("[NET] no DHCP lease\n");
        return;
    }
    kprintf("[NET] ip=%u.%u.%u.%u dns=10.0.2.3\n",
            (ip >> 24) & 0xFF, (ip >> 16) & 0xFF,
            (ip >> 8) & 0xFF, ip & 0xFF);
}

static void cmd_fetch(const char *url) {
    if (!url || !url[0]) {
        kprintf("[FETCH] usage: fetch http://host/path\n");
        return;
    }
    while (*url == ' ') url++;
    if (strncmp(url, "http://", 7) != 0) {
        kprintf("[FETCH] only http:// is supported in this build\n");
        return;
    }
    extern int web_fetch(const char *url, char *result_buf, int result_size);
    char *buf = (char *)kmalloc(32 * 1024);
    if (!buf) {
        kprintf("[FETCH] out of memory\n");
        return;
    }
    int len = web_fetch(url, buf, 32 * 1024 - 1);
    if (len <= 0) {
        kprintf("[FETCH] failed (DNS or connect error)\n");
        kfree(buf);
        return;
    }
    buf[len] = '\0';
    kprintf("[FETCH] %s -> %d bytes\n", url, len);
    int lines = 0;
    for (int i = 0; i < len && lines < 8; i++) {
        char c = buf[i];
        serial_write(c);
        if (c == '\n') lines++;
    }
    serial_write('\n');
    kfree(buf);
}

static void cmd_browse(const char *arg) {
    if (!arg || !arg[0]) {
        kprintf("[BROWSE] usage: browse /path | file:/path | http://host/path\n");
        return;
    }
    while (*arg == ' ') arg++;
    if (!*arg) {
        kprintf("[BROWSE] usage: browse /path | file:/path | http://host/path\n");
        return;
    }
    int cap = 256 * 1024;
    char *buf = (char *)kmalloc((size_t)cap);
    if (!buf) {
        kprintf("[BROWSE] cannot allocate a %d-byte document buffer\n", cap);
        return;
    }
    int len = 0;
    if (!nsfetch_load(arg, buf, cap, &len)) {
        kprintf("[BROWSE] fetch failed: %s\n", nsfetch_last_error());
        kfree(buf);
        return;
    }
    kprintf("[BROWSE] %s loaded %d bytes\n", arg, len);
    ns_page_t *page = ns_page_parse(buf, (size_t)len, 1024);
    if (!page) {
        kprintf("[BROWSE] parse failed (out of memory)\n");
        kfree(buf);
        return;
    }
    kprintf("[BROWSE] title='%s' height=%d\n",
            ns_page_title(page), ns_page_height(page));
    ns_page_free(page);
    kfree(buf);
}

/* launch <AppName> - desktop_launch by name; the same call the Start menu's
 * Enter handler makes, driven from the serial console for automated tests. */
static void cmd_launch(const char *arg) {
    while (*arg == ' ') arg++;
    if (!*arg) {
        kprintf("[DBG] usage: launch Terminal|Browser|Files|...\n");
        return;
    }
    if (!desktop_launch(arg))
        kprintf("[DBG] launch failed: %s\n", arg);
}

/* closeterm - close the terminal window exactly like Alt+F4 would. */
static void cmd_closeterm(void) {
    wm_window_t *w = wm_find("MyOS Terminal");
    if (!w) {
        kprintf("[DBG] no terminal window open\n");
        return;
    }
    wm_close(w);
    kprintf("[DBG] terminal window closed\n");
}

/* type <text> - inject key down/up pairs into the GUI input queue exactly as
 * the keyboard driver would (keycode = USB-HID usage, ascii = driver's
 * translation, Enter = '\n'). With `menutype`, a Win tap precedes the text so
 * the Start menu opens first: this replicates the interactive
 * "open menu, type an app name, press Enter" session from the serial console. */

static void dbg_push_key(uint16_t keycode, char ascii, uint8_t modifiers) {
    gui_event_t e;
    memset(&e, 0, sizeof(e));
    e.timestamp = timer_get_ms();
    e.type    = EV_KEY_DOWN;
    e.keycode = keycode;
    e.ascii   = ascii;
    e.modifiers = modifiers;
    input_push(&e);
    e.type = EV_KEY_UP;
    input_push(&e);
}

static bool dbg_key_for(char c, uint16_t *kc) {
    if (c >= 'a' && c <= 'z')      { *kc = 0x04 + (uint16_t)(c - 'a'); return true; }
    if (c >= '1' && c <= '9')      { *kc = 0x1E + (uint16_t)(c - '1'); return true; }
    if (c == '0')                  { *kc = 0x27; return true; }
    if (c == ' ')                  { *kc = 0x2C; return true; }
    if (c == '-')                  { *kc = 0x2D; return true; }
    return false;
}

static void dbg_type_text(const char *arg) {
    for (const char *p = arg; *p; p++) {
        uint16_t kc;
        if (!dbg_key_for(*p, &kc)) {
            kprintf("[DBG] type: unsupported char '%c'\n", *p);
            return;
        }
        dbg_push_key(kc, *p, 0);
    }
    dbg_push_key(KEY_ENTER, '\n', 0);
    kprintf("[DBG] typed %u keys + Enter\n", (unsigned)strlen(arg));
}

static void cmd_type(const char *arg) {
    while (*arg == ' ') arg++;
    if (!*arg) {
        kprintf("[DBG] usage: type myos       (plain typing + Enter)\n");
        return;
    }
    dbg_type_text(arg);
}

static void cmd_menutype(const char *arg) {
    while (*arg == ' ') arg++;
    if (!*arg) {
        kprintf("[DBG] usage: menutype browser (Win tap, type, Enter)\n");
        return;
    }
    dbg_push_key(KEY_LEFT_META, 0, KMOD_META);
    dbg_type_text(arg);
}

static bool dbg_hb;   /* heartbeat enabled by `hb on` */

/* hb [on|off] - toggle the per-frame heartbeat used by frame-anchored repro. */
static void cmd_hb(const char *arg) {
    while (*arg == ' ') arg++;
    if (strncmp(arg, "on", 2) == 0) {
        dbg_hb = true;
        kprintf("[DBG] heartbeat on\n");
    } else if (strncmp(arg, "off", 3) == 0) {
        dbg_hb = false;
        kprintf("[DBG] heartbeat off\n");
    } else {
        kprintf("[DBG] heartbeat %s\n", dbg_hb ? "on" : "off");
    }
}

/* altf4 - close the focused window exactly like the QMP send-key combo. */
static void cmd_altf4(void) {
    gui_event_t e;
    memset(&e, 0, sizeof(e));
    e.timestamp = timer_get_ms();
    e.type = EV_KEY_DOWN; e.keycode = KEY_LEFT_ALT; e.modifiers = KMOD_ALT; input_push(&e);
    e.type = EV_KEY_DOWN; e.keycode = KEY_F4;       e.modifiers = KMOD_ALT; input_push(&e);
    e.type = EV_KEY_UP;   e.keycode = KEY_F4;       e.modifiers = KMOD_ALT; input_push(&e);
    e.type = EV_KEY_UP;   e.keycode = KEY_LEFT_ALT; input_push(&e);
    kprintf("[DBG] alt+f4 sent\n");
}

static void cmd_dbtime(void) {
    if (sample_count == 0) {
        kprintf("[DBG][TIME] frames=%llu (no deltas yet)\n", frame_count);
        return;
    }
    uint32_t mn = 0xffffffffu, mx = 0, sum = 0;
    for (int i = 0; i < sample_count; i++) {
        uint32_t d = sample_ms[i];
        if (d < mn) mn = d;
        if (d > mx) mx = d;
        sum += d;
    }
    uint32_t last = sample_ms[(sample_head - 1 + DBG_SAMPLES) % DBG_SAMPLES];
    kprintf("[DBG][TIME] frames=%llu last=%ums min=%ums avg=%ums max=%ums n=%d\n",
            frame_count, last, mn, sum / (uint32_t)sample_count, mx, sample_count);
}

/* Count <a ... href=...> tags in a fetched document. The render core owns the
 * link list; this only gives the serial log a link count without growing the
 * ns_page_t API. Every scan is bounded by len. */


static void dbg_exec(const char *cmd) {
    if (strcmp(cmd, "dbfb") == 0)        cmd_dbfb();
    else if (strcmp(cmd, "dbmem") == 0)  cmd_dbmem();
    else if (strncmp(cmd, "procdump", 8) == 0) cmd_procdump(cmd + 8);
    else if (strncmp(cmd, "heaptest", 8) == 0) cmd_heaptest(cmd + 8);
    else if (strcmp(cmd, "dbwin") == 0)  cmd_dbwin();
    else if (strcmp(cmd, "dbtime") == 0) cmd_dbtime();
    else if (strncmp(cmd, "fbmode ", 7) == 0) cmd_fbmode(cmd + 7);
    else if (strcmp(cmd, "dbgon") == 0)  { periodic = true;  last_periodic_ms = timer_get_ms(); kprintf("[DBG] periodic frame log on\n"); }
    else if (strcmp(cmd, "dbgoff") == 0) { periodic = false; kprintf("[DBG] periodic frame log off\n"); }
#ifdef MYOS_TEST_CMDS
    else if (strcmp(cmd, "dbgunlock") == 0) {
        login_unlock();
        kprintf("[DBG] lock screen dismissed\n");
    }
#endif
    else if (strncmp(cmd, "browse ", 7) == 0) cmd_browse(cmd + 7);
    else if (strncmp(cmd, "launch ", 7) == 0) cmd_launch(cmd + 7);
    else if (strncmp(cmd, "type ", 5) == 0)   cmd_type(cmd + 5);
    else if (strncmp(cmd, "menutype ", 9) == 0) cmd_menutype(cmd + 9);
    else if (strncmp(cmd, "hb ", 3) == 0)       cmd_hb(cmd + 3);
    else if (strcmp(cmd, "altf4") == 0)       cmd_altf4();
    else if (strcmp(cmd, "closeterm") == 0)   cmd_closeterm();
    else if (strcmp(cmd, "browse") == 0)      cmd_browse(NULL);
    else if (strcmp(cmd, "netstat") == 0)     cmd_netstat();
    else if (strncmp(cmd, "fetch ", 6) == 0)  cmd_fetch(cmd + 6);
#ifdef MYOS_TEST_CMDS
    else if (strncmp(cmd, "persistsave ", 12) == 0) cmd_persistsave(cmd + 12);
    else if (strncmp(cmd, "persistverify ", 14) == 0) cmd_persistverify(cmd + 14);
    else if (strcmp(cmd, "hidstat") == 0) cmd_hidstat();
    else if (strcmp(cmd, "crashtest") == 0) cmd_crashtest();
    else if (strcmp(cmd, "browsertest") == 0) cmd_browsertest();
    else if (strcmp(cmd, "ping") == 0) kprintf("[DBG] pong\n");
#endif
    else if (strcmp(cmd, "help") == 0)   cmd_help();
    else if (cmd[0])                     kprintf("[DBG] unknown '%s' (try help)\n", cmd);
}

void dbgcmd_poll(void) {
    int c;
    /* Heartbeat: one line per desktop_tick frame, used by the repro driver
     * to anchor key injection to guest frames instead of host time. Off by
     * default; enable with `hb on` from the serial console. */
    if (dbg_hb) {
        static unsigned hb;
        kprintf("[HB] %u\n", ++hb);
    }
    while ((c = serial_read()) >= 0) {
        if (c == '\r' || c == '\n') {
            serial_write('\n');
            line[line_len] = '\0';
            dbg_exec(line);
            line_len = 0;
        } else if (c == '\b' || c == 127) {
            if (line_len > 0) {
                line_len--;
                serial_write('\b');
                serial_write(' ');
                serial_write('\b');
            }
        } else if (c >= 32 && c < 127) {
            if (line_len < DBG_LINE_MAX - 1) {
                line[line_len++] = (char)c;
                serial_write((char)c);
            }
        }
    }
}

void dbgcmd_frame_tick(void) {
    static bool announced;
    if (!announced) {
        announced = true;
        kprintf("[DBG] serial console ready (type 'help')\n");
    }
    uint32_t now = timer_get_ms();
    frame_count++;
    if (last_frame_ms != 0 && now != last_frame_ms) {
        sample_ms[sample_head] = now - last_frame_ms;
        sample_head = (sample_head + 1) % DBG_SAMPLES;
        if (sample_count < DBG_SAMPLES) sample_count++;
    }
    last_frame_ms = now;
    if (periodic && now - last_periodic_ms >= 2000) {
        last_periodic_ms = now;
        cmd_dbtime();
    }
}
