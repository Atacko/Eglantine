#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
# SPDX-License-Identifier: GPL-3.0-or-later

import argparse
import json
import os
import re
import shutil
import signal
import subprocess
import sys
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[4]
DATA_DIRS = ("nand", "sdmc", "load", "dump", "tas")

USAGE = """Run Amberlith once in eden-cli, isolated, hidden and bounded, and summarise its report.

Every run gets its own config, data and cache folders under --out, so no journal, cache or
setting leaks between runs. The run stops as soon as the report's summary line is written.

  run-amberlith.py --program ~/clones/amberlith/amberlith.nro \\
      --mode "quick graphics notime noprogress" --out /tmp/al/high \\
      --set gpu_accuracy=1 --set vulkan_device=0

--set takes the sdl2-config.ini key name and the stored value (enums are numbers).
Results: OUT/summary.json (counts and failed case names per suite), OUT/report.jsonl,
OUT/emu.log. Exit code 0 when the summary was reached, 2 when it was not.

Memory: only one run at a time on the machine (a lock; a second run waits for it), a run
starts only with --min-available GiB free, and the emulator runs in a systemd user scope
capped at --memory-max GiB with no swap, so the kernel stops the run instead of the desktop."""


def parse():
    p = argparse.ArgumentParser(description=USAGE, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--program", required=True, help="amberlith.nro, or amberlith-ounce/exefs/main")
    p.add_argument("--mode", required=True, help="mode file words, e.g. 'quick graphics notime noprogress'")
    p.add_argument("--out", required=True, help="new folder for this run; must not exist")
    p.add_argument("--set", action="append", default=[], metavar="KEY=VALUE")
    p.add_argument("--env", action="append", default=[], metavar="NAME=VALUE")
    p.add_argument("--template", default=str(Path.home() / ".config/eglantine/sdl2-config.ini"))
    p.add_argument("--binary", default=str(REPO / "build/bin/eden-cli"))
    p.add_argument("--timeout", type=int, default=900, help="seconds before the run is stopped")
    p.add_argument("--memory-max", type=int, default=8, help="GiB cap for the emulator, no swap")
    p.add_argument("--min-available", type=int, default=14, help="GiB MemAvailable needed to start")
    return p.parse_args()


def available_gib():
    for line in Path("/proc/meminfo").read_text().splitlines():
        if line.startswith("MemAvailable:"):
            return int(line.split()[1]) / (1024 * 1024)
    return 0.0


def take_machine_lock():
    import fcntl
    lock = open(Path(os.environ.get("XDG_RUNTIME_DIR", "/tmp")) / "eglantine-amberlith.lock", "w")
    try:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except BlockingIOError:
        print("another Amberlith run holds the lock; waiting", file=sys.stderr, flush=True)
        fcntl.flock(lock, fcntl.LOCK_EX)
    return lock


def write_config(template, out, sets):
    text = Path(template).read_text()
    for name in DATA_DIRS:
        target = out / "data/eglantine" / name
        target.mkdir(parents=True, exist_ok=True)
        text, n = re.subn(rf"(?m)^{name}_directory=.*$", f"{name}_directory={target}", text)
        if n != 1:
            sys.exit(f"template has {n} {name}_directory lines, expected 1")
    for item in sets:
        key, sep, value = item.partition("=")
        if not sep:
            sys.exit(f"--set {item}: expected KEY=VALUE")
        text, n = re.subn(rf"(?m)^{re.escape(key)}=.*$", f"{key}={value}", text)
        if n != 1:
            sys.exit(f"--set {key}: {n} lines in the template, expected 1")
        text = re.sub(rf"(?m)^{re.escape(key)}\\default=.*$", f"{key}\\\\default=false", text)
    config = out / "config/eglantine/sdl2-config.ini"
    config.parent.mkdir(parents=True)
    config.write_text(text)


def find_report(out):
    reports = sorted((out / "data/eglantine/sdmc/amberlith/runs").glob("*/report.jsonl"))
    return reports[-1] if reports else None


def summarise(report):
    suites = {}
    summary = None
    for line in report.read_text(errors="replace").splitlines():
        try:
            item = json.loads(line)
        except ValueError:
            continue
        if item.get("type") == "summary":
            summary = item
        if item.get("type") != "case":
            continue
        entry = suites.setdefault(item["suite"], {"counts": {}, "failed": []})
        result = item.get("result", "?")
        entry["counts"][result] = entry["counts"].get(result, 0) + 1
        if result != "pass":
            entry["failed"].append({"name": item.get("name"), "result": result,
                                    "detail": item.get("detail", "")[:400]})
    return summary, suites


def main():
    args = parse()
    out = Path(args.out).resolve()
    if out.exists():
        sys.exit(f"{out} exists; every run needs a new folder")
    out.mkdir(parents=True)
    write_config(args.template, out, args.set)
    mode_file = out / "data/eglantine/sdmc/amberlith/mode"
    mode_file.parent.mkdir(parents=True, exist_ok=True)
    mode_file.write_text(args.mode)

    env = dict(os.environ)
    env.update(XDG_CONFIG_HOME=str(out / "config"), XDG_DATA_HOME=str(out / "data"),
               XDG_CACHE_HOME=str(out / "cache"), EDEN_NX2_HIDE_WINDOW="1")
    for item in args.env:
        name, _, value = item.partition("=")
        env[name] = value
    emulator = [args.binary, "-g", str(Path(args.program).expanduser().resolve())]
    (out / "command.txt").write_text(" ".join(emulator) + "\n" + "\n".join(args.set + args.env) + "\n")
    command = ["systemd-run", "--user", "--scope", "--quiet", "--collect",
               "-p", f"MemoryMax={args.memory_max}G", "-p", "MemorySwapMax=0", "--"] + emulator

    lock = take_machine_lock()
    free = available_gib()
    if free < args.min_available:
        sys.exit(f"only {free:.1f} GiB available, {args.min_available} needed; not starting")

    log = open(out / "emu.log", "wb")
    proc = subprocess.Popen(command, env=env, stdout=log, stderr=subprocess.STDOUT,
                            preexec_fn=lambda: __import__("resource").setrlimit(
                                __import__("resource").RLIMIT_CORE, (0, 0)),
                            start_new_session=True)
    start = time.monotonic()
    reached = False
    peak_gib = 0.0
    oom_kills = 0
    while proc.poll() is None and time.monotonic() - start < args.timeout:
        time.sleep(2)
        try:
            group = Path(f"/proc/{proc.pid}/cgroup").read_text().strip().split("::", 1)[1]
            peak = int((Path("/sys/fs/cgroup" + group) / "memory.peak").read_text())
            peak_gib = max(peak_gib, peak / (1 << 30))
            events = (Path("/sys/fs/cgroup" + group) / "memory.events").read_text()
            oom_kills = max(oom_kills, int(re.search(r"^oom_kill (\d+)", events, re.M).group(1)))
        except (OSError, IndexError, ValueError, AttributeError):
            pass
        report = find_report(out)
        if report and '"type":"summary"' in report.read_text(errors="replace"):
            reached = True
            break
    stopped = proc.poll() is None
    if stopped:
        os.killpg(proc.pid, signal.SIGINT)
        try:
            proc.wait(timeout=15)
        except subprocess.TimeoutExpired:
            os.killpg(proc.pid, signal.SIGKILL)
            proc.wait()
    log.close()
    lock.close()

    raw = (out / "emu.log").read_bytes().replace(b"\0", b"").decode(errors="replace")
    foreign = sorted(set(re.findall(r"(/[^\s'\"]*/sdmc)\b", raw)) - {str(out / "data/eglantine/sdmc")})
    report = find_report(out)
    if report:
        shutil.copy(report, out / "report.jsonl")
    summary, suites = summarise(report) if report else (None, {})
    result = {
        "out": str(out), "seconds": round(time.monotonic() - start, 1), "exit": proc.returncode,
        "peak_memory_gib": round(peak_gib, 2), "memory_max_gib": args.memory_max,
        "hit_memory_cap": oom_kills > 0 or (not stopped and proc.returncode == -signal.SIGKILL) or peak_gib >= args.memory_max * 0.98,
        "summary_reached": reached, "summary": summary, "foreign_sdmc_paths": foreign,
        "failing_suites": {k: v["counts"] for k, v in suites.items() if len(v["counts"]) > 1 or "pass" not in v["counts"]},
        "suites": suites,
    }
    (out / "summary.json").write_text(json.dumps(result, indent=1))
    print(json.dumps({k: result[k] for k in ("out", "seconds", "peak_memory_gib", "hit_memory_cap", "summary_reached", "summary",
                                             "foreign_sdmc_paths", "failing_suites")}, indent=1))
    return 0 if reached and not foreign else 2


if __name__ == "__main__":
    sys.exit(main())
