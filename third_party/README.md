# Third-Party Ring 3 Libraries for MyOS

All multi-megabyte libraries live here and compile into **Ring 3 userspace** (loaded from `/esp`, `/nova`, or `initrd.img`) — **not** linked into `build/kernel.bin` (which stays comfortably below the 4 MB `boot/stage3.asm` cap).

## Fetch Sources (run on a machine with internet)

```bash
chmod +x tools/fetch_third_party.sh
./tools/fetch_third_party.sh
```

## Planned Ports

| Library | Target Role | Ring 3 Seam |
|---|---|---|
| `mbedtls` / `bearssl` | Native TLS 1.2/1.3 + X.509 CA chain verification | Replaces `tools/myos_https_proxy.py` via `gui/nsfetch.c` / socket layer |
| `stb` (`stb_image.h`) | PNG, JPEG, BMP, TGA image decoding | Feeds `gui/apps.c` Images viewer |
| `dr_libs` (`dr_mp3.h`, `dr_flac.h`, `dr_wav.h`) | MP3 / FLAC / WAV audio decoding | Feeds `audio/codec.c` & `gui/media_player.c` |
| `mupdf` (minimal) | Real PDF rendering | Replaces header-only `pdf_parse_header()` in `gui/sysapps_ext.c` |
| `quickjs` / `duktape` | JavaScript runtime | Dedicated Ring 3 worker via IPC (see `docs/BROWSER_PORTING.md`) |
| `litehtml` | Full HTML/CSS layout | Replaces `gui/nscore.c` via shared framebuffer surface |
