# MyOS Browser Porting Boundary

MyOS ships a compact, freestanding HTML renderer (`gui/nscore.c`) with:
- Tabbed UI, history, bookmarks, find-in-page, zoom (`gui/browser.c`)
- Local VFS + `httpd` loopback + HTTP/1.0 fetch (`gui/nsfetch.c`)
- Optional host HTTP-to-HTTPS & DuckDuckGo Lite proxy (`tools/myos_https_proxy.py`)

It intentionally does **not** embed a full Chromium/WebKit/Gecko engine inside the 64-bit freestanding kernel.

## Integration Seam for an External Engine

| Responsibility | Current Module | External Replacement Target |
|---|---|---|
| Network / HTTP(S) transport | `gui/nsfetch.c`, `lib/tls.c` | mbedTLS / BearSSL + HTTP/2 client in Ring 3 |
| HTML/CSS layout & painting | `gui/nscore.c` (`ns_page_*`) | Servo / Ladybird / LiteHTML in Ring 3 via shared framebuffer |
| JavaScript runtime | *(none)* | QuickJS / Duktape (integer-safe build) in Ring 3 |
| Sandbox boundary | Ring 0 `desktop` thread | Dedicated Ring 3 browser worker process communicating via IPC |
