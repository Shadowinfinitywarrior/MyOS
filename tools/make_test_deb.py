#!/usr/bin/env python3
"""Generate a minimal, standard-compliant Debian .deb test package for MyOS.

Produces tools/hello-myos_1.0-1_amd64.deb using only the Python standard library
(no dpkg-deb required), containing:
  - debian-binary  ("2.0\\n")
  - control.tar.gz (./control)
  - data.tar.gz    (./nova/hello_pkg.txt)
"""

import gzip
import io
import os
import tarfile


def make_tar_gz(entries):
    """Build a deterministic ustar tar.gz from (arcname, is_dir, mode, bytes)."""
    tar_buf = io.BytesIO()
    with tarfile.open(fileobj=tar_buf, mode="w", format=tarfile.USTAR_FORMAT) as tf:
        for arcname, is_dir, mode, payload in entries:
            ti = tarfile.TarInfo(name=arcname)
            ti.mode = mode
            ti.uid = 0
            ti.gid = 0
            ti.uname = "root"
            ti.gname = "root"
            ti.mtime = 0
            if is_dir:
                ti.type = tarfile.DIRTYPE
                ti.size = 0
                tf.addfile(ti)
            else:
                ti.type = tarfile.REGTYPE
                ti.size = len(payload)
                tf.addfile(ti, io.BytesIO(payload))
    return gzip.compress(tar_buf.getvalue(), compresslevel=6, mtime=0)


def ar_member(name, data):
    """Format a single GNU/Debian ar archive member with even-byte alignment."""
    header = (
        f"{name:<16}"
        f"{0:<12}"
        f"{0:<6}"
        f"{0:<6}"
        f"{'100644':<8}"
        f"{len(data):<10}"
        "`\n"
    ).encode("ascii")
    assert len(header) == 60
    pad = b"\n" if (len(data) % 2 == 1) else b""
    return header + data + pad


def build_test_deb(out_path):
    debian_binary = b"2.0\n"

    control_text = (
        "Package: hello-myos\n"
        "Version: 1.0-1\n"
        "Section: utils\n"
        "Priority: optional\n"
        "Architecture: amd64\n"
        "Installed-Size: 1\n"
        "Maintainer: MyOS Developers <dev@myos.org>\n"
        "Description: Tiny test package for MyOS dpkg verification\n"
    ).encode("ascii")

    control_tar_gz = make_tar_gz([
        ("./control", False, 0o644, control_text),
    ])

    hello_payload = b"Hello from hello-myos.deb!\n"
    data_tar_gz = make_tar_gz([
        ("./nova", True, 0o755, b""),
        ("./nova/hello_pkg.txt", False, 0o644, hello_payload),
    ])

    deb_bytes = (
        b"!<arch>\n"
        + ar_member("debian-binary", debian_binary)
        + ar_member("control.tar.gz", control_tar_gz)
        + ar_member("data.tar.gz", data_tar_gz)
    )

    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
    with open(out_path, "wb") as f:
        f.write(deb_bytes)
    print(f"Wrote {out_path} ({len(deb_bytes)} bytes)")


if __name__ == "__main__":
    script_dir = os.path.dirname(os.path.abspath(__file__))
    out_file = os.path.join(script_dir, "hello-myos_1.0-1_amd64.deb")
    build_test_deb(out_file)
