# MyOS Browser (Phase 6) — NetSurf port

Architecture decision (from the M1 audit, originally `docs/BROWSER_M1.md`):
**kernel-side browser** — NetSurf's content stack is compiled into the kernel
image and renders into a WM window exactly like `gui/term.c` does. The
user-space path is blocked (no malloc, no stdio, no usable socket syscalls —
see §1 of the M1 audit below).

## Milestones

| Milestone | Status | Evidence |
|---|---|---|
| M1 libc/syscall audit | DONE | §1 below (user-space blocked; kernel-side chosen) |
| M2 dependency chain | DONE | `make clean && make` links 458 netsurf lib sources into kernel.elf (commit 438e216 "phase6 M2") |
| M3 local HTML+CSS render | CORE DONE | `browse /nova/index.html` on serial → `[BROWSER] parsed: 7 ops, height 303, sheets 0, title 'MyOS Test Page'`; browser window opens with tab strip, toolbar, address field, menu bar |
| M3 window render on screen | UNVERIFIED | the browser window opens (screendump docs/screens/phase6/) but its page parse fails once the window's surface has taken the kernel heap — see "Known blocker" |
| M4 network (DHCP/DNS/HTTP) | NOT STARTED | kernel stack exists (net/dhcp.c, net/dns.c, net/http.c) but is never invoked at boot (`dns_set_server`/DHCP never called) |
| M5 browser UI polish | PARTIAL | chrome code-complete; link navigation untested (depends on M3-window) |
| M6 robustness | NOT STARTED | — |

## Known blocker: kernel heap vs the DOM

The kernel heap hands out **whole pages per allocation**, so libdom's ~300
node allocations per document cost megabytes and the 16 MiB heap runs out
once the desktop's surfaces are live. Consequences observed:

- the debug-console `browse` path parses and lays out a page (7 display ops
  emitted for the test page);
- the browser window's own parse (`DOM_HUBBUB_DOM`, err=3 from
  `dom_implementation_create_document`) fails when the heap is short;
- a second `browse` in the same session fails — the first document tree is
  not fully returned to the allocator on `ns_page_free()` (libdom teardown
  leaks), so each page load permanently costs ~1-2 MiB.

Attempts that did NOT work (kept out of the tree):
- a byte-granular arena allocator in `imglib_alloc.c` — reproduced as heap
  corruption (two distinct bugs found: `realloc` copying the old *slacked*
  size into the new block; and the block header struct being 24 bytes due
  to padding while the code assumed 16, letting data overwrite the `next`
  pointer);
- unref'ing DOM nodes returned by the select handler callbacks — tree-linked
  nodes carry no references in this libdom, so unref freed live nodes;
- enlarging/moving the kernel heap — both produced a NULL-deref page fault in
  the desktop process early in boot.

The layout path itself no longer allocates from the heap (text copies use a
stack buffer; the display-op list is a static `.bss` array).

Next step for M3-window: give the netsurf libraries a **correct**
byte-granular allocator (fix the two arena bugs found above and retest
against the `browse`/window paths), or raise the heap by reclaiming the
login screen's 3.7 MiB cached background after unlock.

## Build

The dependency libraries and the render core are part of the normal kernel
build (`make clean && make`). Nothing extra to run; the test page is written
to the VFS at desktop boot (`nsfetch_seed_test_pages`, gui/nsfetch.c) and
loaded with the serial debug command `browse /nova/index.html` or by opening
the Browser from the Start menu.

# BROWSER_M1.md — Phase 6 M1 audit: libc/syscall gaps + current browser UI survey

Scope: ROADMAP Phase 6 M1 ("audit user/libc.c against NetSurf's needs … List missing
syscalls from the graph before writing code"), read-only recon in worktree `.wt/b2`
(branch `w/b2`). Every claim below is backed by a `file:line` citation read from this
worktree. NetSurf source = vendored `netsurf-all-3.11/` (3.11 tree).

Verdict up front: **the user-space browser path is blocked** (no malloc, no stdio, no
usable sockets, no brk, no readdir syscall). **A kernel-side browser — NetSurf content
stack compiled into the kernel image and rendering into a WM window exactly like
`gui/term.c` does — is reachable now** and is the recommended architecture (§3).

---

## 1. libc / syscall gap analysis

### 1.1 What `user/libc.c` (459 lines) actually provides

- Syscall wrapper `_syscall()` (syscall instruction, SysV slots, negative-errno →
  `errno`): `user/libc.c:8-24`; `errno` global at `user/libc.c:3`.
- Process: `exit`, `fork`, `exec`, `getpid`, `ps`, `uptime`, `reboot`, `shutdown`,
  `meminfo`, `wait`, `kill` — `user/libc.c:33-78` (wrappers only; see §1.2 for which of
  these actually reach the kernel).
- File I/O: `read`, `write`, `open`, `close` — `user/libc.c:83-101`. No `O_CREAT` mode
  arg, no `lseek`, no `stat`, no `mkdir`, no `unlink`, no `readdir` (see §1.2).
- Misc: `sleep_ms`, `yield`, `putchar`, `getchar` — `user/libc.c:106-121`.
- String: `strlen`, `strcmp`, `strcpy`, `memset`, `memcpy`, `memmove`, `strncpy`,
  `strcat`, `strchr`, `strstr`, `memcmp`, `strncmp`, `strrchr`, `strtok`
  (`strtok` keeps static state — `user/libc.c:213-225`; not reentrant).
  Missing: `strdup`, `strndup`, `strcasecmp`/`strncasecmp`, `strspn`, `strpbrk`,
  `memchr`, `strcoll`.
- printf family: `printf`, `printf_simple`, `snprintf` — `user/libc.c:227-292`,
  `327-416`. **`snprintf` supports only `%d %x %s %c %u %%`** (no `%ld %lu %zu %p %f
  %g %X %o`, no width/precision flags). Both `printf` and `printf_simple` write one
  `putchar` syscall per character (`user/libc.c:372-416`). No `vsnprintf`,
  `vfprintf`, `sscanf`, `sprintf`.
- Memory: `mmap`, `munmap`, `mprotect` — `user/libc.c:421-432`. **No `malloc`,
  `calloc`, `realloc`, `free`, `brk`.**
- Shared memory: `shmget`, `shmctl` — `user/libc.c:437-443`.
- Signals: `sigaction`, `sigprocmask`, `sigreturn` — `user/libc.c:448-458`.
- No `ctype` (no `isdigit`/`tolower`), no `math`, no `setjmp/longjmp`, no `assert`,
  no `getenv`/`environ`, no `qsort`, no `exit`-atexit, no `time`/`clock`,
  no `getopt`, no `select`/`poll`, **no socket API of any kind**.

`user/libc.h:122` *declares* `int readdir(int fd, int index, char *name_buf);` but
`user/libc.c` never defines it — any user program calling `readdir()` fails to link,
and `user/ls.c` is a hardcoded fake for exactly this reason (`user/ls.c:8-20`).

### 1.2 Syscall reality check — declared vs actually dispatched

`syscall_init()` (`kernel/syscall.c:1289-1373`) installs handlers into
`syscall_table[]`. Dispatched (relevant subset): `SYS_EXIT`(1), `SYS_FORK`(2),
`SYS_READ`(3), `SYS_WRITE`(4), `SYS_OPEN`(5), `SYS_CLOSE`(6), `SYS_OS_CONTROL`(65),
`SYS_GETPID`(9), `SYS_WAIT`(7), `SYS_KILL`(12), `SYS_SLEEP`(10), `SYS_YIELD`(11),
`SYS_TIME`(23), `SYS_PUTCHAR`(25), `SYS_GETCHAR`(24), `SYS_PS`(26),
`SYS_UPTIME`(27), `SYS_EXECVE`(28), `SYS_MMAP`(14)/`SYS_MUNMAP`(15)/
`SYS_MPROTECT`(16), `SYS_SHMGET`(21)/`SYS_SHMCTL`(22), all GUI syscalls
(40-43, 50-62), all IPC (70-82), all MYDP (90-95), signals (100-102), and
103-113 (`ABI_VERSION`, `GETRANDOM`, `SOCKET`, `BIND`, `LISTEN`, `ACCEPT`,
`CONNECT`, `POLL`, `DLOPEN`, `DLSYM`, `DLCLOSE`).

**Declared in `kernel/syscall.h` but NOT installed in the table** (a call returns
`-ENOSYS` via `kernel/syscall.c:1379-1383`): `SYS_BRK`(13) — grep for `SYS_BRK` in
`kernel/syscall.c` returns nothing; `process_t::heap_start/heap_end`
(`kernel/process.h:95-96`) are declared but referenced nowhere in the tree;
`SYS_GETCWD`(17), `SYS_CHDIR`(18), `SYS_MKDIR`(19), `SYS_UNLINK`(20),
`SYS_REBOOT`(29), `SYS_SHUTDOWN`(30), `SYS_MEMINFO`(31), `SYS_READDIR`(32) —
same situation (so the `reboot`/`shutdown`/`meminfo` wrappers in `user/libc.c:54-68`
are currently dead ends).

The socket syscalls **are** dispatched, but the implementation is not usable from
user space today:

| syscall | dispatch | reality |
|---|---|---|
| `SYS_SOCKET`(105) | `kernel/syscall.c:1357` → `sys_socket_wrapper:1221-1226` → kernel `socket()` `net/socket.c:99` | allocates an fd in the **kernel-global** `sock_table[]` (`net/socket.c:35`, fds 3..63), not the caller's `proc->fd_table` |
| `SYS_BIND/LISTEN/ACCEPT/CONNECT` | `kernel/syscall.c:1358-1361` → wrappers `:1226-1256` → `net/socket.c:129-177` | same global table |
| `SYS_POLL`(110) | `kernel/syscall.c:1362` → `sys_poll_wrapper:1258-1265` → `poll()` `net/socket.c:282-294` | **stub**: marks every registered socket ready, ignores `timeout` |
| send/recv | — | `send/recv/sendto/recvfrom` exist **only kernel-side** (`net/socket.c:179-261`). There is **no `SYS_SEND`/`SYS_RECV`**, and `sys_read`/`sys_write` go through `proc->fd_table` (`kernel/syscall.c:113-140`), which a socket fd is never in. **A user process cannot put data on a socket today.** |

Supporting facts that *do* exist: `syscall_mmap` (`kernel/syscall.c:384-392` →
`kernel/mmap.c:36-151`) handles anonymous `MAP_SHARED` (immediate alloc) and
file-backed mappings, and registers a VMA so `MAP_PRIVATE|MAP_ANONYMOUS` pages come
in via demand paging (`kernel/mmap.c:151`; handler `kernel/pagefault.c:169-224`;
demand-page maps with `PROT_WRITE` when set). `SYS_TIME`(23) returns
`timer_get_seconds()` (`kernel/syscall.c:303-308`) — kernel-uptime seconds, **not**
epoch time. `SYS_GETRANDOM`(104) works (`kernel/syscall.c:1200-1218`).

`SYS_GUI_*`/`SYS_MYDP_*` give user processes a framebuffer/window path, but no
desktop app uses it; **every GUI app in this tree is compiled into the kernel
image** (`Makefile:35` `GUI_SRCS` lists `gui/browser.c`, `gui/term.c`, …).

### 1.3 What the NetSurf front-end + content stack needs — and where it would come from

Counts below are files under `libnsutils libparserutils libhubbub libcss libdom
libnsbmp libnsgif libsvgtiny libnsfb netsurf/content netsurf/utils netsurf/desktop
netsurf/frontends/framebuffer` (excluding the optional duktape JS engine) that call
each function.

| NetSurf needs | evidence (netsurf file:line) | backing on MyOS | status |
|---|---|---|---|
| `malloc/calloc/realloc/free` (215 files) | e.g. `libparserutils/src/utils/vector.c`, `libhubbub/src/tokeniser/tokeniser.c`, `libcss/src/parse/language.c`, `netsurf/content/llcache.c` | kernel: `kmalloc/kfree` (shim precedent: `netsurf-all-3.11/imgcompat/src/imglib_alloc.c:20-27` over `kmalloc`). user: `SYS_MMAP`(14) EXISTS (`kernel/syscall.c:1309`); `SYS_BRK` **missing** | kernel: **EXISTS**. user: **EXISTS via MMAP** (heap works today only through mmap; no brk) |
| `abort` | `libdom/src/utils/hashtable.c`, `netsurf/utils/utils.c` | trivial wrapper over `exit(1)`/`SYS_EXIT`(1) (`user/libc.c:33`) | **EXISTS** (pure userspace) |
| `qsort` | `netsurf/utils/utils.c`, `netsurf/content/urldb.c`, `netsurf/content/fs_backing_store.c:616` | implement in libc (no syscall) | **PURE USERSPACE** |
| `getenv` | `netsurf/utils/filepath.c:169,274` (`HOME`), `netsurf/frontends/framebuffer/findfile.c:41-56` (`LANG`…), `libnsfb/src/surface/wld.c` | static env table | **PURE USERSPACE** |
| `setjmp`/`longjmp` | `netsurf/content/handlers/image/png.c`, `jpeg.c` (needed only if libpng/libjpeg are built, per ROADMAP M2) | asm `setjmp.S` shim | **PURE USERSPACE** |
| `strdup` (50 files) | `netsurf/content/fetch.c`, `textsearch.c`, `hlcache.c`… | implement over `malloc`+`strcpy` | **PURE USERSPACE** |
| `strcasecmp`/`strncasecmp` (35 files) | `netsurf/content/mimesniff.c`, `netsurf/content/fetchers/data.c`, `libcss…` | implement | **PURE USERSPACE** |
| `snprintf`/`vsnprintf`/`fprintf` (100 files) | `netsurf/content/fs_backing_store.c:1332-1340`, `netsurf/content/urldb.c:339-414` (uses `%i`, `%.*s`) | extend `snprintf` (`user/libc.c:227`) + `vsnprintf` + FILE layer | **PURE USERSPACE** |
| `sscanf` | 6 files | implement | **PURE USERSPACE** |
| `fopen/fread/fclose/fseek/ftell` (FILE*) | `netsurf/content/fetchers/file/file.c:372,424,392,454` (**the `file://` fetcher — the M3 gate path**), `netsurf/content/handlers/html/html.c:1759-1780`, `fs_backing_store.c:1287` | kernel: `vfs_open/vfs_read/vfs_write/vfs_close` (`fs/vfs.h:83-96`). user: `SYS_OPEN/READ/WRITE/CLOSE` EXIST (`user/libc.c:83-101`); FILE* layer is userspace code | kernel: **EXISTS**. user: **EXISTS** (stdio layer to write) |
| `time()` (epoch secs) | `netsurf/content/llcache.c:369,767,1139,3123…` (cache timestamps), `fs_backing_store.c:919` | `SYS_TIME`(23) EXISTS but returns **uptime**, `kernel/syscall.c:303-308`; RTC available (`drivers/rtc.h`). user wrapper `time()` to write | kernel: **EXISTS** (needs RTC→epoch value). user: **EXISTS** |
| `gettimeofday` | desktop/urldb timing | derive from RTC/`timer_get_ms` | **PURE USERSPACE** |
| `clock`/monotonic ms | `nsu_getmonotonic_ms` in `libnsutils` (`libnsutils/include/nsutils/time.h:36-42`) | `timer_get_ms()` (`kernel/timer.h`) | **EXISTS** kernel-side; `SYS_UPTIME`(27) EXISTS for user |
| math: `sqrt`, `ceil`, `fabs` | `libsvgtiny/src/svgtiny.c:122,148,220,229,269` (incl. `M_PI_2`), `netsurf/content/handlers/html/layout.c:1893` | x86-64 SSE2 double math; **kernel links with no libgcc** (`Makefile:464`, `ld -nostdlib`), so avoid anything needing libgcc helpers; `sqrt` is a single `sqrtsd` | **PURE USERSPACE / soft-float shim** (no syscall) |
| ctype: `isspace`, `tolower` | `netsurf/desktop/browser_window.c`, `libcss…` | implement | **PURE USERSPACE** |
| `select`/`poll(2)` | **not needed by the core stack** — the `poll` hits in `netsurf/content/fetch.c:271,404` are NetSurf's *own* fetcher `ops->poll` callback, and `select` appears only in `libnsfb/src/surface/x.c` / `wld.c` (test surfaces). `SYS_POLL`(110) exists but is a stub (`net/socket.c:282-294`) | — | **PURE USERSPACE** for the browser; socket poll improvements are Phase 7 |
| socket API (`socket/connect/send/recv/close`) | a NetSurf HTTP(s) fetcher would need it | `SYS_SOCKET`(105)…`SYS_CONNECT`(109) dispatched (`kernel/syscall.c:1357-1361`), TCP client exists in tree (`tcp_connect`/`tcp_send`/`tcp_recv`) — **but there is no `SYS_SEND`/`SYS_RECV` and socket fds are not in `proc->fd_table`** | **NEEDS NEW SYSCALLS** (`SYS_SEND`/`SYS_RECV` + fd-table integration) |
| directory enumeration (`readdir`) | not used by NetSurf core, but by any file-picker UI; `SYS_READDIR`(32) not dispatched | kernel `readdir_fn` per node exists (`fs/vfs.h:29`) | **NEEDS SYSCALL DISPATCH** (small) |
| `lseek`/`stat`/`unlink`/`mkdir` | file fetcher + backing store writes | `SYS_READ` uses a per-fd offset (`kernel/syscall.c:113-140`); no SEEK; write/delete/mkdir syscalls absent from table | **NEEDS NEW SYSCALLS** for user builds; not needed kernel-side |
| `getopt` | `libnsutils/test/base64.c` only (tests) | implement | **PURE USERSPACE** |

Summary of true syscall-level blockers for a **user-space** browser: `SYS_BRK`,
`SYS_SEND`, `SYS_RECV`, `SYS_READDIR`, `SYS_LSEEK`, `SYS_UNLINK`, `SYS_MKDIR`, plus
socket-fd → `proc->fd_table` integration and a real `poll`. For the **kernel-side**
browser none of these matter — all of it is ordinary kernel code calling
`kmalloc`, `vfs_open`, `net/http.c`, `wm_create` directly.

---

## 2. Current browser UI survey (it is a simulation)

`gui/browser.c` (606 lines), header `gui/browser.h:1-14`. Window created at
`gui/browser.c:582-596`: `wm_create("Browser", 130, 80, 680, 510)`, state
`kzalloc`'d, `w->paint = browser_paint`, `w->event = browser_event` — i.e. a normal
kernel-side WM app, same pattern as `gui/term.c:428-436`.

What it renders — all of it hardcoded, **zero network calls** (grep for
`http/web/dns/socket/fetch` in `gui/browser.c` matches only string literals):

1. Toolbar (42px): Back/Forward/Refresh buttons and a URL box with an onion badge
   and a `.onion` label (`gui/browser.c:71-113`). Back/Forward only flip between two
   hardcoded pages (`:399-409`); Refresh/“Tor Circuit” just rotate
   `circuit_id` (`:411-425`).
2. “Circuit path” ribbon (`:115-133`): `snprintf` of `guards[]/relays[]/exits[]`
   fixed strings such as `"DE: 185.220.101.5 (ChaosTor-DE)"` (`:34-51`). No
   networking object exists behind it.
3. Bookmarks bar with 4 static entries (`:135-159`) — DuckDuckGo, Tor Check, Hidden
   Wiki, MyOS Privacy Docs.
4. Four hardcoded “pages” (`browser_page_t` at `:14-20`):
   - `PAGE_DUCKDUCKGO` (`:166-218`): centred badge, title, subtitle, a search input
     (real typing into `st->search_query`) and 4 privacy pills.
   - `PAGE_TOR_CHECK` (`:220-248`): green “Congratulations” card with fake exit IP
     and 4 telemetry lines claiming “TLS 1.3”, “DNS Leak Protection” etc. — none of
     which exist in this kernel.
   - `PAGE_HIDDEN_WIKI` (`:250-270`): 5 rows of fake `.onion` addresses.
   - `PAGE_MYOS_DOCS` (`:272-292`): 3 prose cards.
   - `PAGE_SEARCH_RESULTS` (`:294-385`): the only page with a live input —
     `net_get_state(&net)` (`:296-297`, type `kernel/power_net.h:14-28`) prints the
     real NIC link state, then 4 fabricated result cards chosen by keyword
     (`nova/fs` → `:353-357`, `apt/deb` → `:358-362`, else `:363-368`).
5. Input handling (`:388-580`): URL-bar typing + Enter maps URL substrings to pages
   by `strstr` (`:551-566`: `?q=` → results, `check`/`wiki`/`myos` → fixed pages);
   the results cards' links just rewrite the URL (`:500-509`).

Launch paths: `launch_browser()` at `gui/desktop.c:374` → `app_open_browser()`;
registry entry `{ "Browser", "Browser", launch_browser, icon_browser, NULL }` at
`gui/desktop.c:461` (drives Start menu, dock, desktop icons); alias resolution
`"tor"/"Tor"/"Browser"` at `gui/desktop.c:508-509`; left-nav slot 4 at
`gui/desktop.c:2258`. `app_open_browser_url()` (`gui/browser.c:598-606`) opens the
window then looks it up by the wrong title (`"Tor Browser — Onion Network"`,
never created) — a latent bug worth fixing when the browser is rewritten.

Networking that *exists* in the kernel but is completely unwired (nothing outside
`net/` references these — verified by grep over `kernel gui user fs drivers lib net`):

- `int http_client_get(const char *host, uint32_t ip, int port, const char *path, char *resp_buf, int resp_size)` — `net/http.c:207` (header `net/http.h:35`); also `http_client_post` (`net/http.c:246`), `http_parse_request/response`, `http_find_body`, `http_body_complete` (`net/http.c:99-116`). It speaks raw TCP via `tcp_socket/tcp_connect/tcp_send/tcp_recv` (`net/http.c:209-243`).
- `int web_fetch(const char *url, char *result_buf, int result_size)` — `net/web.c:15`
  (header `net/web.h:6`): URL split → `dns_resolve` → `http_client_get`; `https://`
  is *downgraded to HTTP* (`net/web.c:47-51`). `web_search` is a stub (`net/web.c:7-13`).
- `int dns_resolve(const char *hostname, uint32_t *out_ip)` / `dns_set_server(uint32_t ip)` — `net/dns.c:12` / `:8`. `dns_resolve` returns −1 unless `dns_server != 0` (`net/dns.c:13`), and **`dns_set_server` is never called anywhere** — DNS cannot resolve today.
- DHCP server code exists (`net/dhcp.h:15-18` `dhcp_init/dhcp_discover/dhcp_get_ip`) but is never called from `kernel/init_phase8.c`/`init_phase9.c`; `net_init()` (`net/net.c:14-26`) sets no driver and no IP. So the HTTP path has no address configuration end-to-end.
- `net/` TCP/UDP/ARP/ICMP stacks are present (`net/tcp.c`, `udp.c`, `arp.c`, `icmp.c`), driven by the e1000/virtio-net drivers (`kernel/init_phase9.c:186,205`).

---

## 3. Recommended architecture: kernel-side browser

**Recommendation: build the browser as a kernel-side GUI app that links the NetSurf
content stack into the kernel image and renders into a WM window — the `gui/term.c`
model — with fetchers implemented over the existing kernel `net/web.c` +
`net/dns.c` + `fs/vfs.h` APIs, and a local-`file://` path for the M3 gate.**

Why the evidence forces this choice:

1. The alternative (user-space NetSurf) needs work that does not exist yet: `malloc`
   family (§1.3 — today only the kernel-image shim
   `imgcompat/src/imglib_alloc.c:20` has ever worked), a FILE* stdio layer, `qsort`,
   `getenv`, `setjmp`, `strdup`/`strcasecmp`, a fuller `snprintf`, `time()` — and on
   the kernel side `SYS_BRK`, `SYS_SEND`, `SYS_RECV`, `SYS_READDIR`, `SYS_LSEEK`,
   socket-fd/`fd_table` integration and a real `poll` (§1.2). That is a Phase-7-sized
   libc project (ROADMAP Phase 7 lists exactly these gaps) *before* any page renders.
   ROADMAP's own gate is “M3: static HTML+CSS from local file renders in a MyOS
   window” — the kernel-side path reaches that gate without touching the syscall ABI.
2. The kernel-side precedent is already proven twice in-tree: `gui/term.c` (WM app +
   embedded user ELF for the shell, `gui/term.c:442-477`) and the vendored decoders
   `libnsbmp`/`libnsgif` already compile **into the kernel** with freestanding shims
   (`netsurf-all-3.11/imgcompat/`, `Makefile:43` `IMGLIB_CFLAGS`), exposing an
   integer-only API (`imgcompat/src/imgviewer_decode.c:1-15`) — the exact pattern the
   content stack needs.
3. Rendering is not a problem: the browser paints into the window's `surface_t` with
   the AA primitives every other app uses — `surface_fill_rect`,
   `surface_rounded_fill/outline` (`gui/surface.h:29-33`), `text_draw`/`text_width`
   with `font_ui/bold/mono` (`gui/text.h:31-56`), blitting via
   `surface_blit_surface` (`gui/surface.h:36`), and invalidation via
   `wm_invalidate` (`gui/wm.h:95`). NetSurf's plotters/font handler can be backed by
   either those primitives directly or an RGBA bitmap blitted once per frame.

Concrete API surface of the chosen design (all kernel-side):

- Window + chrome: `wm_create("MyOS Browser", …)` → `w->paint/w->event/w->user`
  (`gui/wm.h:91-114`), `wm_client_screen_rect` for hit-testing (as `gui/browser.c:392-393`).
- Fetch: `web_fetch(url, buf, size)` (`net/web.c:15`) for `http://`, `file://` via
  `vfs_open`+`vfs_read` (`fs/vfs.h:87,95`), plus `dns_resolve`/`dns_set_server`
  (`net/dns.c:8-12`) once a DNS server is configured; `http_client_get`
  (`net/http.c:207`) for direct control (headers, chunked handling to be added).
- Content stack: one `nscompat/` shim directory (b1's task) providing
  `stdlib.h`→`malloc/calloc/realloc/free/qsort/abort/getenv`, `stdio.h`→FILE* over
  VFS, `string.h`→`strdup/strcasecmp/strncasecmp`, `time.h`→`time()/gettimeofday`,
  `setjmp.h`→asm, `assert.h`→`ns_static_assert` (`libnsutils/include/nsutils/assert.h:17-21`).
  The whole stack links with the kernel flags `-ffreestanding -fno-builtin
  -nostdlib -nostdinc -O2 -Wall -Wextra -Werror -m64 -mno-red-zone
  -fcf-protection=none` (`Makefile:25` `CFLAGS`; user-space would use
  `Makefile:27` `USER_CFLAGS`).
- Do **not** build duktape (JS), libnsfb/x11 surfaces, or the GTK frontend; the
  framebuffer frontend (`netsurf/frontends/framebuffer/`) is reference-only — its
  `getenv` uses (`findfile.c:41-56`) are the only stdlib surface there.

Keep the user-space option on the roadmap as Phase 7+ (after libc + socket syscalls
land); nothing in this design blocks it — the content stack and fetcher stay
isolated behind small interfaces.

---

## 4. Milestone plan M3–M6 (M1 = this document; M2 = b1 dependency port)

**M2 (in flight, b1)** — deps cross-compile statically into the kernel image:
libwapcaplet, libparserutils, libhubbub, libcss, libdom, libnsutils, libnsbmp,
libnsgif, libsvgtiny behind `nscompat/` shims. *Gate:* `make` links with `-Werror`,
`libnsgif`/`libnsbmp` decode a baked-in fixture; no kernel regressions (boot log
unchanged, desktop still paints).

**M3 — local file render (ROADMAP M3 gate).**
Wire a `file://` path: `vfs_open`/`vfs_read` a page from the initrd/disk
(`fs/vfs.h:95,87`), feed it through hubbub→dom→css→layout with the NetSurf box tree,
render into a `wm_window_t` using the §3 plotters, replace the current
`browser_paint` simulation with a real viewport (URL bar + toolbar kept; remove the
fake Tor/relay/circuit strings, `gui/browser.c:34-51,220-248`, and fix the
`app_open_browser_url` title lookup, `gui/browser.c:600`). *Gate:* screendump
(`docs/screens/.../browser-local.png`, 100% zoom) of a static HTML+CSS page rendered
from a file; page reload stable across 20 open/close cycles; serial shows no OOM.

**M4 — network.** Wire DHCP (`net/dhcp.c`, never called today — grep-verified) +
static fallback `10.0.2.15/10.0.2.2` for QEMU user networking, `dns_set_server(10.0.2.2)`
(or 1.1.1.1 via the gateway), then `web_fetch`/`http_client_get` on a real host.
Add: Content-Length **and** chunked/decode handling (`net/http.c:99-116` currently
treats “no Content-Length” as complete), redirects, a request timeout. HTTPS is the
known hard gate — no TLS exists in-tree and mbedTLS/libcurl are not vendored; until
then the URL bar must say “HTTPS not supported” rather than silently downgrading
(`net/web.c:47-51`). *Gate:* serial log of a real `GET http://<host>/` through
10.0.2.2 + screendump of the rendered page; DNS failure shows an error page, not a
hang; no kernel panic on malformed responses.

**M5 — browser chrome.** Tabs, address bar with history (back/forward/reload/stop),
bookmarks + history persisted through VFS, find-in-page, zoom, scrollbars,
text selection/copy over `gui/clipboard.h`, settings page. *Gate:* each feature
verified by screendump; 3 real pages loaded in one session; stop/reload kill the
in-flight fetch (needs a cancellable fetcher — today `http_client_get` blocks in a
recv loop, `net/http.c:225-238`).

**M6 — hardening + integration.** Memory cap for the content stack (the kernel heap
is shared with everything else — add a budget + refuse-to-allocate path), kill hung
tabs, fuzz/robustness on malformed HTML/CSS/images, Start-menu + dock + desktop-icon
entries (extend `gui/desktop.c:461`), `make browser` target, `docs/BROWSER.md` with
binary size and memory use (ROADMAP Phase 6 M6). *Gate:* 30-min soak with the
browser cycling pages, no panic, no heap growth trend in serial (`meminfo`).

## 5. Open risks / unverified

- Nothing here was runtime-verified (read-only recon task): all “EXISTS/NEEDS”
  labels are static-analysis claims, each cited to source. The socket-syscall
  unusability and the unwired DHCP/DNS are the two findings most worth a quick
  runtime check when Phase 6 coding starts.
- `pagefault.c` keeps a **single global `vma_list`** (`kernel/pagefault.c:48`) — with
  more than one mmap-heavy user process this can misroute demand pages. Irrelevant
  for the kernel-side browser (b1's shim uses `kmalloc`), a real blocker for the
  user-space option.
- mbedTLS/curl are absent from the tree; M4 HTTPS needs a vendoring decision by the
  orchestrator.

