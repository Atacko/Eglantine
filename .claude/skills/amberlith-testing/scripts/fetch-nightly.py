#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
# SPDX-License-Identifier: GPL-3.0-or-later

import argparse
import hashlib
import json
import os
import re
import subprocess
import sys
import zipfile
from pathlib import Path

REPO = "scarletnx/amberlith"
if sys.platform == "win32":
    CACHE = Path(os.environ.get("LOCALAPPDATA", Path.home() / "AppData/Local")) / "eglantine-amberlith/builds"
else:
    CACHE = Path(os.environ.get("XDG_CACHE_HOME", Path.home() / ".cache")) / "eglantine-amberlith/builds"

USAGE = """Download an Amberlith nightly's NRO and Switch 2 ExeFS, check their SHA-256 sums, and
unpack them under <cache>/eglantine-amberlith/builds/<sha>/: ~/.cache on Linux
(XDG_CACHE_HOME if set), %LOCALAPPDATA% on Windows.

  fetch-nightly.py              the newest nightly
  fetch-nightly.py --tag nightly-2026-12-16-21c75b5

Prints the build folder as JSON with the two paths run-amberlith.py takes:
amberlith.nro (emulated GPU) and ounce/exefs/main (VTX-HLE). Needs Python 3 and gh, logged in;
the same on Linux and Windows.
Nothing is built locally: devkitPro is not part of the Eglantine setup."""


def gh(*args):
    return subprocess.run(["gh", *args], check=True, capture_output=True, text=True).stdout


def newest_tag():
    releases = json.loads(gh("release", "list", "-R", REPO, "-L", "30", "--json", "tagName,createdAt"))
    dated = [r for r in releases if re.fullmatch(r"nightly-\d{4}-\d{2}-\d{2}-[0-9a-f]+", r["tagName"])]
    if not dated:
        sys.exit("no dated nightly release found")
    return max(dated, key=lambda r: r["createdAt"])["tagName"]


def verify(path):
    want = (path.parent / (path.name + ".sha256")).read_text().split()[0]
    got = hashlib.sha256(path.read_bytes()).hexdigest()
    if got != want:
        sys.exit(f"{path.name}: SHA-256 {got} does not match {want}")


def main():
    p = argparse.ArgumentParser(description=USAGE, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--tag", help="release tag; default: the newest dated nightly")
    args = p.parse_args()

    tag = args.tag or newest_tag()
    sha = tag.rsplit("-", 1)[1]
    out = CACHE / sha
    nro = out / "amberlith.nro"
    exefs = out / "ounce/exefs/main"
    if not (nro.exists() and exefs.exists()):
        out.mkdir(parents=True, exist_ok=True)
        gh("release", "download", tag, "-R", REPO, "-D", str(out), "--clobber",
           "-p", "amberlith-[0-9]*.nro*", "-p", "amberlith-ounce-*.zip*")
        downloaded_nro = next(out.glob("amberlith-[0-9]*.nro"))
        downloaded_zip = next(out.glob("amberlith-ounce-*.zip"))
        verify(downloaded_nro)
        verify(downloaded_zip)
        downloaded_nro.replace(nro)
        with zipfile.ZipFile(downloaded_zip) as archive:
            archive.extractall(out / "ounce")
    print(json.dumps({"tag": tag, "sha": sha, "nro": str(nro), "ounce": str(exefs)}, indent=1))


if __name__ == "__main__":
    main()
