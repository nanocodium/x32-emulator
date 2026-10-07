#!/usr/bin/env python3
"""Restore the kept opencode session data into this machine's opencode folder.

Works on Windows, macOS and Linux (stdlib only):
    python restore_session.py

Copies everything from the bundled session_diff/ directory into
<data>/opencode/storage/session_diff/, where <data> is $XDG_DATA_HOME
or ~/.local/share (i.e. %USERPROFILE%\\.local\\share on Windows).

Safety rules:
- Never deletes anything.
- Files identical to the destination are skipped.
- Differing destination files are backed up to
  storage/session_diff.bak-<timestamp>/ before being overwritten.
"""
import hashlib
import os
import shutil
import sys
import time

SESSION_DIR = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(SESSION_DIR, "session_diff")


def data_home():
    xdg = os.environ.get("XDG_DATA_HOME")
    if xdg:
        return os.path.join(xdg, "opencode")
    return os.path.join(os.path.expanduser("~"), ".local", "share", "opencode")


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def main():
    if not os.path.isdir(SRC):
        print("missing bundled data: %s" % SRC)
        return 1
    dst = os.path.join(data_home(), "storage", "session_diff")
    os.makedirs(dst, exist_ok=True)
    backup = os.path.join(
        data_home(), "storage",
        "session_diff.bak-" + time.strftime("%Y%m%d-%H%M%S"))
    copied = skipped = backed = 0
    for name in sorted(os.listdir(SRC)):
        src = os.path.join(SRC, name)
        if not os.path.isfile(src):
            continue
        dest = os.path.join(dst, name)
        if os.path.exists(dest):
            if sha256(src) == sha256(dest):
                skipped += 1
                continue
            os.makedirs(backup, exist_ok=True)
            shutil.copy2(dest, os.path.join(backup, name))
            backed += 1
        shutil.copy2(src, dest)
        copied += 1
    print("opencode data dir: %s" % data_home())
    print("copied=%d skipped_identical=%d backed_up=%d" % (copied, skipped,
                                                           backed))
    if backed:
        print("previous versions kept in: %s" % backup)
    return 0


if __name__ == "__main__":
    sys.exit(main())
