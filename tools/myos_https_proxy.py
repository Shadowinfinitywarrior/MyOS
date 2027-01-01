#!/usr/bin/env python3
"""From-scratch HTTP-to-HTTPS proxy & optional webcam bridge for MyOS (stdlib only).

Listens on 127.0.0.1:8088 (reachable inside QEMU SLIRP as http://10.0.2.2:8088).
Endpoints:
  GET /health
  GET /fetch?url=<percent-encoded-url>
  GET /search?q=<percent-encoded-query>
  GET /camera/frame   (returns 160x120 raw RGB24 if host webcam + ffmpeg/fswebcam present, else 503)
"""
import argparse
import atexit
import html
import os
import re
import shutil
import signal
import socketserver
import ssl
import subprocess
import sys
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
from http.server import BaseHTTPRequestHandler, HTTPServer

MAX_BODY_BYTES = 48 * 1024
MAX_REDIRECTS = 5
FETCH_TIMEOUT = 10
USER_AGENT = "Mozilla/5.0 (compatible; MyOS-Browser/1.0)"
CAM_W = 160
CAM_H = 120

_RE_COMMENTS = re.compile(r"<!--.*?-->", re.S)
_RE_DROP_BLOCKS = re.compile(
    r"<(script|style|svg|iframe|noscript|select|nav|footer)\b[^>]*>.*?</\1>", re.I | re.S
)
_RE_DROP_TAGS = re.compile(r"</?(?:option|button)\b[^>]*>", re.I)
_RE_HREF = re.compile(r"""href\s*=\s*(?:"([^"]*)"|'([^']*)'|([^\s>]+))""", re.I)
_RE_ADJ_LINKS = re.compile(r"(</a>)\s*(?=<a\b)", re.I)
_RE_EMPTY_BLOCKS = re.compile(
    r"<(p|div|span|li|section|header|article)\b[^>]*>(?:\s|&nbsp;|<br\s*/?>)*</\1>", re.I
)
_RE_MULTI_BR = re.compile(r"(?:<br\s*/?>\s*){2,}", re.I)
_RE_MULTI_P_OPEN = re.compile(r"(?:<p\b[^>]*>\s*){2,}", re.I)
_RE_MULTI_P_CLOSE = re.compile(r"(?:</p>\s*){2,}", re.I)
_RE_WS = re.compile(r"[ \t\r\f\v]+")
_RE_NL = re.compile(r"\n{2,}")
_RE_STRIP_TAGS = re.compile(r"<[^>]+>")

_RE_DDG_LINK = re.compile(
    r"""<a[^>]*class=["'][^"']*result-link[^"']*["'][^>]*href=["']([^"']+)["'][^>]*>(.*?)</a>""",
    re.I | re.S,
)
_RE_DDG_SNIP = re.compile(
    r"""<td[^>]*class=["'][^"']*result-snippet[^"']*["'][^>]*>(.*?)</td>""",
    re.I | re.S,
)

ACTIVE_PORT = 8088


class _NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        return None


def _unwrap_ddg_url(raw_href):
    u = html.unescape(raw_href).strip()
    if u.startswith("//"):
        u = "https:" + u
    parsed = urllib.parse.urlparse(u)
    if "duckduckgo.com" in parsed.netloc and parsed.path.startswith("/l/"):
        qs = urllib.parse.parse_qs(parsed.query)
        if "uddg" in qs and qs["uddg"]:
            return qs["uddg"][0]
    return u


def _proxy_link(href, base_url):
    raw = _unwrap_ddg_url(href)
    if not raw or raw.startswith("#") or raw.startswith("javascript:") or raw.startswith("mailto:"):
        return "#"
    if raw.startswith("/fetch?url=") or raw.startswith("/search?q="):
        return raw
    abs_url = urllib.parse.urljoin(base_url, raw)
    if abs_url.startswith("http://") or abs_url.startswith("https://"):
        enc = urllib.parse.quote(abs_url, safe="")
        return f"http://10.0.2.2:{ACTIVE_PORT}/fetch?url={enc}"
    return "#"


def parse_ddg_lite(raw_bytes, query=""):
    text = raw_bytes.decode("utf-8", errors="replace")
    text = _RE_COMMENTS.sub("", text)
    text = _RE_DROP_BLOCKS.sub("", text)
    links = _RE_DDG_LINK.findall(text)
    snips = _RE_DDG_SNIP.findall(text)
    if not links:
        return None

    parts = [
        "<html><head><title>Search Results</title></head><body>",
        f"<h1>Search: {html.escape(query or 'DuckDuckGo')}</h1>",
        f"<form action=\"http://10.0.2.2:{ACTIVE_PORT}/search\">"
        f"<input name=\"q\" value=\"{html.escape(query)}\"></form><hr>",
    ]
    for i, (href, title_html) in enumerate(links[:12]):
        dest = _unwrap_ddg_url(href)
        title = html.unescape(_RE_STRIP_TAGS.sub("", title_html)).strip()
        if not title:
            title = dest
        p_href = _proxy_link(dest, "https://lite.duckduckgo.com/")
        snip = ""
        if i < len(snips):
            snip = html.unescape(_RE_STRIP_TAGS.sub("", snips[i]))
            snip = _RE_WS.sub(" ", snip).strip()
        parts.append(f"<p><a href=\"{p_href}\"><b>{i + 1}. {html.escape(title)}</b></a><br>")
        parts.append(f"<small>{html.escape(dest)}</small>")
        if snip:
            parts.append(f"<br>{html.escape(snip)}")
        parts.append("</p><hr>")
    parts.append("</body></html>\n")
    out = "\n".join(parts).encode("utf-8", errors="replace")
    return out[:MAX_BODY_BYTES]


def sanitize_html(raw_bytes, base_url):
    if "duckduckgo.com" in base_url.lower():
        parsed = parse_ddg_lite(raw_bytes)
        if parsed:
            return parsed

    text = raw_bytes.decode("utf-8", errors="replace")
    text = _RE_COMMENTS.sub("", text)
    text = _RE_DROP_BLOCKS.sub("", text)
    text = _RE_DROP_TAGS.sub("", text)

    def _rewrite_href(m):
        val = m.group(1) or m.group(2) or m.group(3) or ""
        return f'href="{_proxy_link(val, base_url)}"'

    text = _RE_HREF.sub(_rewrite_href, text)
    text = _RE_ADJ_LINKS.sub(r"\1 | ", text)
    for _ in range(2):
        text = _RE_EMPTY_BLOCKS.sub("", text)
    text = _RE_MULTI_BR.sub("<br>", text)
    text = _RE_MULTI_P_OPEN.sub("<p>", text)
    text = _RE_MULTI_P_CLOSE.sub("</p>", text)
    text = _RE_WS.sub(" ", text)
    text = _RE_NL.sub("\n", text)
    out = text.encode("utf-8", errors="replace")
    if len(out) > MAX_BODY_BYTES:
        cut = out[:MAX_BODY_BYTES]
        gt = cut.rfind(b">")
        if gt > MAX_BODY_BYTES // 2:
            cut = cut[: gt + 1]
        out = cut + b"\n<p><em>[truncated at 48 KB by myos-https-proxy]</em></p>\n"
    return out


def fetch_url(target_url, search_query=""):
    parsed = urllib.parse.urlparse(target_url)
    if parsed.scheme not in ("http", "https") or not parsed.netloc:
        return 400, f"<html><body><h1>400 Bad Request</h1><p>Invalid URL: {html.escape(target_url)}</p></body></html>".encode()

    ctx = ssl.create_default_context()
    opener = urllib.request.build_opener(
        urllib.request.HTTPSHandler(context=ctx),
        _NoRedirect(),
    )
    cur = target_url
    for _ in range(MAX_REDIRECTS + 1):
        req = urllib.request.Request(cur, headers={"User-Agent": USER_AGENT})
        try:
            with opener.open(req, timeout=FETCH_TIMEOUT) as resp:
                body = resp.read(MAX_BODY_BYTES * 6)
                ctype = resp.headers.get("Content-Type", "text/html")
                if search_query and "duckduckgo.com" in cur.lower():
                    ddg = parse_ddg_lite(body, search_query)
                    if ddg:
                        return 200, ddg
                if "html" in ctype.lower() or "xml" in ctype.lower():
                    return 200, sanitize_html(body, cur)
                esc = html.escape(body[:MAX_BODY_BYTES].decode("utf-8", errors="replace"))
                return 200, f"<html><body><pre>{esc}</pre></body></html>".encode()
        except urllib.error.HTTPError as e:
            if e.code in (301, 302, 303, 307, 308):
                loc = e.headers.get("Location")
                if loc:
                    cur = urllib.parse.urljoin(cur, loc)
                    continue
            body = e.read(MAX_BODY_BYTES) if hasattr(e, "read") else b""
            if body:
                return e.code, sanitize_html(body, cur)
            return e.code, f"<html><body><h1>HTTP {e.code}</h1><p>{html.escape(str(e.reason))}</p></body></html>".encode()
        except Exception as e:
            return 502, f"<html><body><h1>Proxy Fetch Error</h1><p>{html.escape(str(e))}</p><p>Target: {html.escape(cur)}</p></body></html>".encode()
    return 508, b"<html><body><h1>Too many redirects</h1></body></html>"


# Persistent lazy webcam streaming worker (opens /dev/video0 once, stays alive
# while /camera/frame requests arrive, auto-stops after 8s idle so LED turns off).
_CAM_IDLE_SEC = 8.0
_cam_lock = threading.Lock()
_cam_proc = None
_cam_thread = None
_cam_stop_evt = threading.Event()
_cam_latest = None
_cam_last_req = 0.0
_CAM_FRAME_BYTES = CAM_W * CAM_H * 3


def _cam_stop_worker():
    global _cam_proc, _cam_thread
    _cam_stop_evt.set()
    proc = _cam_proc
    _cam_proc = None
    if proc is not None:
        try:
            proc.terminate()
            proc.wait(timeout=1.5)
        except Exception:
            try:
                proc.kill()
            except Exception:
                pass
    _cam_thread = None


def _cam_reader_loop():
    global _cam_latest, _cam_proc
    cmd = [
        "ffmpeg", "-loglevel", "error", "-f", "v4l2", "-framerate", "12",
        "-i", "/dev/video0", "-vf", f"scale={CAM_W}:{CAM_H}",
        "-f", "rawvideo", "-pix_fmt", "rgb24", "-",
    ]
    try:
        proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
    except Exception:
        return
    _cam_proc = proc
    try:
        while not _cam_stop_evt.is_set():
            if time.monotonic() - _cam_last_req > _CAM_IDLE_SEC:
                break
            buf = bytearray()
            while len(buf) < _CAM_FRAME_BYTES and not _cam_stop_evt.is_set():
                chunk = proc.stdout.read(_CAM_FRAME_BYTES - len(buf))
                if not chunk:
                    return
                buf.extend(chunk)
            if len(buf) == _CAM_FRAME_BYTES:
                with _cam_lock:
                    _cam_latest = bytes(buf)
    finally:
        try:
            proc.terminate()
            proc.wait(timeout=1.0)
        except Exception:
            pass
        _cam_proc = None


atexit.register(_cam_stop_worker)


def capture_host_webcam_rgb24():
    global _cam_last_req, _cam_thread
    if not os.path.exists("/dev/video0") or not shutil.which("ffmpeg"):
        return None
    _cam_last_req = time.monotonic()
    if _cam_thread is None or not _cam_thread.is_alive():
        _cam_stop_evt.clear()
        t = threading.Thread(target=_cam_reader_loop, daemon=True)
        _cam_thread = t
        t.start()
        # Brief wait for first frame only on cold start
        for _ in range(25):
            with _cam_lock:
                if _cam_latest is not None:
                    return _cam_latest
            time.sleep(0.04)
    with _cam_lock:
        return _cam_latest


class ThreadingHTTPServer(socketserver.ThreadingMixIn, HTTPServer):
    daemon_threads = True
    allow_reuse_address = True


class ProxyHandler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.0"

    def log_message(self, fmt, *args):
        sys.stderr.write(f"[HTTPS_PROXY] {self.address_string()} - {fmt % args}\n")

    def _send(self, code, data, ctype="text/html; charset=utf-8"):
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        parsed = urllib.parse.urlparse(self.path)
        qs = urllib.parse.parse_qs(parsed.query)

        if parsed.path == "/health":
            self._send(200, b"myos-https-proxy ok\n", "text/plain; charset=utf-8")
            return

        if parsed.path == "/camera/frame":
            raw = capture_host_webcam_rgb24()
            if raw is None:
                self._send(503, b"host webcam unavailable\n", "text/plain; charset=utf-8")
            else:
                self._send(200, raw, "application/octet-stream")
            return

        if parsed.path == "/fetch":
            url = qs.get("url", [""])[0].strip()
            if not url:
                self._send(400, b"<html><body><h1>Missing url parameter</h1></body></html>")
                return
            code, body = fetch_url(url)
            self._send(code, body)
            return

        if parsed.path == "/search":
            q = qs.get("q", [""])[0].strip()
            if not q:
                self._send(400, b"<html><body><h1>Missing q parameter</h1></body></html>")
                return
            ddg = "https://lite.duckduckgo.com/lite/?q=" + urllib.parse.quote(q, safe="")
            code, body = fetch_url(ddg, search_query=q)
            self._send(code, body)
            return

        self._send(
            200,
            b"<html><body><h1>MyOS HTTPS Proxy</h1>"
            b"<p>Endpoints: <code>/health</code>, <code>/fetch?url=...</code>, "
            b"<code>/search?q=...</code>, <code>/camera/frame</code></p></body></html>\n",
        )


def main():
    global ACTIVE_PORT
    ap = argparse.ArgumentParser(description="MyOS HTTP-to-HTTPS proxy & webcam bridge")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=int(os.environ.get("MYOS_PROXY_PORT", "8088")))
    args = ap.parse_args()
    ACTIVE_PORT = args.port

    def _on_term(_sig, _frame):
        _cam_stop_worker()
        raise SystemExit(0)

    signal.signal(signal.SIGTERM, _on_term)
    srv = ThreadingHTTPServer((args.host, args.port), ProxyHandler)
    print(f"[HTTPS_PROXY] Listening on http://{args.host}:{args.port} (guest: http://10.0.2.2:{args.port})", flush=True)
    try:
        srv.serve_forever()
    except (KeyboardInterrupt, SystemExit):
        pass
    finally:
        _cam_stop_worker()
        srv.server_close()


if __name__ == "__main__":
    main()
