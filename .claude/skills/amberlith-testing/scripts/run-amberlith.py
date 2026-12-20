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
import tempfile
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[4]
DATA_DIRS = ("nand", "sdmc", "load", "dump", "tas")
WINDOWS = sys.platform == "win32"
GIB = 1 << 30

USAGE = """Run Amberlith once in eden-cli, isolated, hidden and bounded, and summarise its report.

Every run gets its own config, data and cache folders under --out, so no journal, cache or
setting leaks between runs. The run stops as soon as the report's summary line is written.

  run-amberlith.py --program <builds>/<sha>/amberlith.nro \\
      --mode "quick graphics notime noprogress" --out <runs>/<sha>-high \\
      --set gpu_accuracy=1 --set vulkan_device=0

<builds> is what fetch-nightly.py prints. --set takes the sdl2-config.ini key name and the
stored value (enums are numbers). Results: OUT/summary.json (counts and failed case names
per suite), OUT/report.jsonl, OUT/emu.log. Exit code 0 when the summary was reached, 2 when
it was not.

Memory: only one run at a time on the machine (a lock; a second run waits for it), a run
starts only with --min-available GiB free, and the emulator's memory is capped at
--memory-max GiB, so the run fails instead of the desktop.
  Linux:   a systemd user scope with MemoryMax and no swap; the kernel kills the run.
  Windows: a job object with a job memory limit on committed memory; allocations past it
           fail and the emulator stops. Shared sections may not count against it.
Both: the run is also stopped when free memory falls below --min-free GiB (default 4).
The emulator is build/bin/eden-cli (eden-cli.exe on Windows). On Windows the run uses a
portable copy of it in OUT/bin with OUT/bin/user, because Windows builds ignore XDG paths."""


class LinuxHost:
    binary = REPO / "build/bin/eden-cli"
    template = Path.home() / ".config/eglantine/sdl2-config.ini"

    def __init__(self):
        self.lock_file = None
        self.peak_gib = 0.0
        self.oom_kills = 0

    def available_gib(self):
        for line in Path("/proc/meminfo").read_text().splitlines():
            if line.startswith("MemAvailable:"):
                return int(line.split()[1]) / (1024 * 1024)
        return 0.0

    def lock(self):
        import fcntl
        self.lock_file = open(Path(os.environ.get("XDG_RUNTIME_DIR", tempfile.gettempdir())) / "eglantine-amberlith.lock", "w")
        try:
            fcntl.flock(self.lock_file, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            print("another Amberlith run holds the lock; waiting", file=sys.stderr, flush=True)
            fcntl.flock(self.lock_file, fcntl.LOCK_EX)

    def unlock(self):
        self.lock_file.close()

    def layout(self, out, binary):
        config = out / "config/eglantine/sdl2-config.ini"
        env = {"XDG_CONFIG_HOME": str(out / "config"), "XDG_DATA_HOME": str(out / "data"),
               "XDG_CACHE_HOME": str(out / "cache")}
        return binary, config, env

    def start(self, emulator, env, log, memory_max):
        command = ["systemd-run", "--user", "--scope", "--quiet", "--collect",
                   "-p", f"MemoryMax={memory_max}G", "-p", "MemorySwapMax=0", "--"] + emulator

        def no_core_dumps():
            import resource
            resource.setrlimit(resource.RLIMIT_CORE, (0, 0))

        return subprocess.Popen(command, env=env, stdout=log, stderr=subprocess.STDOUT,
                                preexec_fn=no_core_dumps, start_new_session=True)

    def sample(self, proc):
        try:
            group = Path("/sys/fs/cgroup" + Path(f"/proc/{proc.pid}/cgroup").read_text().strip().split("::", 1)[1])
            self.peak_gib = max(self.peak_gib, int((group / "memory.peak").read_text()) / GIB)
            events = (group / "memory.events").read_text()
            self.oom_kills = max(self.oom_kills, int(re.search(r"^oom_kill (\d+)", events, re.M).group(1)))
        except (OSError, IndexError, ValueError, AttributeError):
            pass

    def stop(self, proc):
        os.killpg(proc.pid, signal.SIGINT)
        try:
            proc.wait(timeout=15)
        except subprocess.TimeoutExpired:
            os.killpg(proc.pid, signal.SIGKILL)
            proc.wait()

    def hit_cap(self, proc, stopped, memory_max):
        killed = not stopped and proc.returncode == -signal.SIGKILL
        return self.oom_kills > 0 or killed or self.peak_gib >= memory_max * 0.98


class WindowsHost:
    binary = REPO / "build/bin/eden-cli.exe"
    template = Path(os.environ.get("APPDATA", Path.home() / "AppData/Roaming")) / "eglantine/config/sdl2-config.ini"

    def __init__(self):
        import ctypes
        from ctypes import wintypes
        self.ctypes = ctypes
        self.kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
        self.wintypes = wintypes
        self.lock_file = None
        self.job = None
        self.peak_gib = 0.0

        class Basic(ctypes.Structure):
            _fields_ = [("PerProcessUserTimeLimit", ctypes.c_int64), ("PerJobUserTimeLimit", ctypes.c_int64),
                        ("LimitFlags", wintypes.DWORD), ("MinimumWorkingSetSize", ctypes.c_size_t),
                        ("MaximumWorkingSetSize", ctypes.c_size_t), ("ActiveProcessLimit", wintypes.DWORD),
                        ("Affinity", ctypes.c_size_t), ("PriorityClass", wintypes.DWORD),
                        ("SchedulingClass", wintypes.DWORD)]

        class Extended(ctypes.Structure):
            _fields_ = [("BasicLimitInformation", Basic), ("IoInfo", ctypes.c_uint64 * 6),
                        ("ProcessMemoryLimit", ctypes.c_size_t), ("JobMemoryLimit", ctypes.c_size_t),
                        ("PeakProcessMemoryUsed", ctypes.c_size_t), ("PeakJobMemoryUsed", ctypes.c_size_t)]

        class MemoryStatus(ctypes.Structure):
            _fields_ = [("dwLength", wintypes.DWORD), ("dwMemoryLoad", wintypes.DWORD),
                        ("ullTotalPhys", ctypes.c_uint64), ("ullAvailPhys", ctypes.c_uint64),
                        ("ullTotalPageFile", ctypes.c_uint64), ("ullAvailPageFile", ctypes.c_uint64),
                        ("ullTotalVirtual", ctypes.c_uint64), ("ullAvailVirtual", ctypes.c_uint64),
                        ("ullAvailExtendedVirtual", ctypes.c_uint64)]

        self.Extended = Extended
        self.MemoryStatus = MemoryStatus
        self.kernel32.CreateJobObjectW.restype = wintypes.HANDLE
        self.kernel32.CreateJobObjectW.argtypes = [ctypes.c_void_p, wintypes.LPCWSTR]
        self.kernel32.SetInformationJobObject.argtypes = [wintypes.HANDLE, ctypes.c_int, ctypes.c_void_p, wintypes.DWORD]
        self.kernel32.QueryInformationJobObject.argtypes = [wintypes.HANDLE, ctypes.c_int, ctypes.c_void_p,
                                                            wintypes.DWORD, ctypes.c_void_p]
        self.kernel32.AssignProcessToJobObject.argtypes = [wintypes.HANDLE, wintypes.HANDLE]

    def available_gib(self):
        status = self.MemoryStatus()
        status.dwLength = self.ctypes.sizeof(status)
        if not self.kernel32.GlobalMemoryStatusEx(self.ctypes.byref(status)):
            return 0.0
        return status.ullAvailPhys / GIB

    def lock(self):
        import msvcrt
        self.lock_file = open(Path(tempfile.gettempdir()) / "eglantine-amberlith.lock", "w")
        waiting = False
        while True:
            try:
                msvcrt.locking(self.lock_file.fileno(), msvcrt.LK_NBLCK, 1)
                return
            except OSError:
                if not waiting:
                    print("another Amberlith run holds the lock; waiting", file=sys.stderr, flush=True)
                    waiting = True
                time.sleep(2)

    def unlock(self):
        self.lock_file.close()

    def layout(self, out, binary):
        portable = out / "bin"
        portable.mkdir()
        for item in binary.parent.iterdir():
            if item == binary or item.suffix.lower() == ".dll":
                shutil.copy2(item, portable / item.name)
        user = portable / "user"
        (user / "cache").mkdir(parents=True)
        return portable / binary.name, user / "config/sdl2-config.ini", {}

    def start(self, emulator, env, log, memory_max):
        self.kernel32.SetErrorMode(0x0001 | 0x0002 | 0x8000)
        self.job = self.kernel32.CreateJobObjectW(None, None)
        if not self.job:
            sys.exit(f"CreateJobObjectW failed: {self.ctypes.get_last_error()}")
        limits = self.Extended()
        limits.BasicLimitInformation.LimitFlags = 0x0200 | 0x2000
        limits.JobMemoryLimit = memory_max * GIB
        if not self.kernel32.SetInformationJobObject(self.job, 9, self.ctypes.byref(limits), self.ctypes.sizeof(limits)):
            sys.exit(f"SetInformationJobObject failed: {self.ctypes.get_last_error()}")
        proc = subprocess.Popen(emulator, env=env, stdout=log, stderr=subprocess.STDOUT,
                                creationflags=subprocess.CREATE_NEW_PROCESS_GROUP)
        if not self.kernel32.AssignProcessToJobObject(self.job, int(proc._handle)):
            proc.kill()
            sys.exit(f"AssignProcessToJobObject failed: {self.ctypes.get_last_error()}")
        return proc

    def sample(self, proc):
        limits = self.Extended()
        if self.kernel32.QueryInformationJobObject(self.job, 9, self.ctypes.byref(limits),
                                                   self.ctypes.sizeof(limits), None):
            self.peak_gib = max(self.peak_gib, limits.PeakJobMemoryUsed / GIB)

    def stop(self, proc):
        try:
            os.kill(proc.pid, signal.CTRL_BREAK_EVENT)
            proc.wait(timeout=15)
        except (OSError, subprocess.TimeoutExpired):
            proc.kill()
            proc.wait()

    def hit_cap(self, proc, stopped, memory_max):
        self.sample(proc)
        self.kernel32.CloseHandle(self.job)
        return self.peak_gib >= memory_max * 0.98


def parse(host):
    p = argparse.ArgumentParser(description=USAGE, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--program", required=True, help="amberlith.nro, or ounce/exefs/main")
    p.add_argument("--mode", required=True, help="mode file words, e.g. 'quick graphics notime noprogress'")
    p.add_argument("--out", required=True, help="new folder for this run; must not exist")
    p.add_argument("--set", action="append", default=[], metavar="KEY=VALUE")
    p.add_argument("--env", action="append", default=[], metavar="NAME=VALUE")
    p.add_argument("--template", default=str(host.template), help="sdl2-config.ini to copy settings from")
    p.add_argument("--binary", default=str(host.binary))
    p.add_argument("--timeout", type=int, default=900, help="seconds before the run is stopped")
    p.add_argument("--memory-max", type=int, default=8, help="GiB cap for the emulator")
    p.add_argument("--min-available", type=int, default=14, help="GiB of free memory needed to start")
    p.add_argument("--min-free", type=int, default=4, help="GiB of free memory; below it the run is stopped")
    return p.parse_args()


def write_config(template, config, data, sets):
    text = Path(template).read_text()
    for name in DATA_DIRS:
        target = data / name
        target.mkdir(parents=True, exist_ok=True)
        text, n = re.subn(rf"(?m)^{name}_directory=.*$", lambda _: f"{name}_directory={target.as_posix()}", text)
        if n != 1:
            sys.exit(f"template has {n} {name}_directory lines, expected 1")
    for item in sets:
        key, sep, value = item.partition("=")
        if not sep:
            sys.exit(f"--set {item}: expected KEY=VALUE")
        text, n = re.subn(rf"(?m)^{re.escape(key)}=.*$", lambda _: f"{key}={value}", text)
        if n != 1:
            sys.exit(f"--set {key}: {n} lines in the template, expected 1")
        text = re.sub(rf"(?m)^{re.escape(key)}\\default=.*$", lambda _: f"{key}\\default=false", text)
    config.parent.mkdir(parents=True, exist_ok=True)
    config.write_text(text)


def find_report(sdmc):
    reports = sorted((sdmc / "amberlith/runs").glob("*/report.jsonl"))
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


def foreign_sdmc_paths(log_text, sdmc):
    found = re.findall(r"((?:[A-Za-z]:)?[\\/][^\s'\"]*?[\\/]sdmc)(?![\w])", log_text)
    own = os.path.normcase(os.path.normpath(sdmc))
    return sorted({p for p in found if os.path.normcase(os.path.normpath(p)) != own})


def main():
    host = WindowsHost() if WINDOWS else LinuxHost()
    args = parse(host)
    out = Path(args.out).expanduser().resolve()
    if out.exists():
        sys.exit(f"{out} exists; every run needs a new folder")
    out.mkdir(parents=True)
    binary, config, layout_env = host.layout(out, Path(args.binary).expanduser().resolve())
    data = out / "data/eglantine"
    sdmc = data / "sdmc"
    write_config(args.template, config, data, args.set)
    mode_file = sdmc / "amberlith/mode"
    mode_file.parent.mkdir(parents=True, exist_ok=True)
    mode_file.write_text(args.mode)

    env = dict(os.environ)
    env.update(layout_env)
    env["EDEN_NX2_HIDE_WINDOW"] = "1"
    for item in args.env:
        name, _, value = item.partition("=")
        env[name] = value
    emulator = [str(binary), "-g", str(Path(args.program).expanduser().resolve())]
    (out / "command.txt").write_text(" ".join(emulator) + "\n" + "\n".join(args.set + args.env) + "\n")

    host.lock()
    free = host.available_gib()
    if free < args.min_available:
        host.unlock()
        sys.exit(f"only {free:.1f} GiB available, {args.min_available} needed; not starting")

    log = open(out / "emu.log", "wb")
    proc = host.start(emulator, env, log, args.memory_max)
    start = time.monotonic()
    reached = False
    low_memory = False
    while proc.poll() is None and time.monotonic() - start < args.timeout:
        time.sleep(2)
        host.sample(proc)
        if host.available_gib() < args.min_free:
            low_memory = True
            print(f"free memory below {args.min_free} GiB; stopping the run", file=sys.stderr, flush=True)
            break
        report = find_report(sdmc)
        if report and '"type":"summary"' in report.read_text(errors="replace"):
            reached = True
            break
    stopped = proc.poll() is None
    if stopped:
        host.stop(proc)
    log.close()
    hit_cap = host.hit_cap(proc, stopped, args.memory_max) or low_memory
    host.unlock()

    raw = (out / "emu.log").read_bytes().replace(b"\0", b"").decode(errors="replace")
    foreign = foreign_sdmc_paths(raw, sdmc)
    report = find_report(sdmc)
    if report:
        shutil.copy(report, out / "report.jsonl")
    summary, suites = summarise(report) if report else (None, {})
    result = {
        "out": str(out), "platform": sys.platform, "seconds": round(time.monotonic() - start, 1),
        "exit": proc.returncode, "peak_memory_gib": round(host.peak_gib, 2), "memory_max_gib": args.memory_max,
        "hit_memory_cap": hit_cap, "stopped_for_low_memory": low_memory, "summary_reached": reached, "summary": summary, "foreign_sdmc_paths": foreign,
        "failing_suites": {k: v["counts"] for k, v in suites.items() if len(v["counts"]) > 1 or "pass" not in v["counts"]},
        "suites": suites,
    }
    (out / "summary.json").write_text(json.dumps(result, indent=1))
    print(json.dumps({k: result[k] for k in ("out", "seconds", "peak_memory_gib", "hit_memory_cap", "summary_reached",
                                             "summary", "foreign_sdmc_paths", "failing_suites")}, indent=1))
    return 0 if reached and not foreign else 2


if __name__ == "__main__":
    sys.exit(main())
