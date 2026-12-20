#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
# SPDX-License-Identifier: GPL-3.0-or-later

import argparse
import json
import os
import platform
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[4]
TESTS = ROOT / "build/bin" / ("tests.exe" if sys.platform == "win32" else "tests")
ENV_KEYS = ("EDEN_NX2_NVN_HLE", "EDEN_NX2_NVN_CACHE_DIR", "EDEN_NX2_TRY_BARRIER_MERGE",
            "EDEN_NX2_TRY_DISPATCH_ORDER", "EDEN_NX2_NVN_UBO_SNAPSHOT")
SUMMARY_KEYS = ("deviceName", "deviceType", "driverName", "driverInfo", "apiVersion")

USAGE = """NVN verification helpers for Linux and Windows.

  nvn-verify.py doctor [--run-dir DIR]
  nvn-verify.py test [--run-dir DIR] <tag-expression> [Catch2 args...]
  nvn-verify.py all-devices [--run-dir DIR] <tag-expression> [Catch2 args...]

doctor is read-only: build options, the [nvn] test count, hidden tests that also carry
[nvn], and every Vulkan device. test runs build/bin/tests (tests.exe on Windows) once and
keeps evidence in RUN_DIR/evidence: command.txt, environment.txt, test.log, exit-code and
skips.txt. all-devices runs test once per GPU<n> from vulkaninfo --summary, with
EDEN_TEST_VK_DEVICE=<n> and EDEN_TEST_VK_REPORT=<dir>/evidence/device-report.json.
The run directory defaults to $EGLANTINE_NVN_RUN_DIR, else a new folder in the system
temporary directory. None of these start or stop an emulator."""


def git(*args):
    try:
        return subprocess.run(["git", *args], cwd=ROOT, capture_output=True, text=True, check=True).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        return "unknown"


def cmake_value(key):
    cache = ROOT / "build/CMakeCache.txt"
    if not cache.exists():
        return None
    for line in cache.read_text(errors="replace").splitlines():
        if line.startswith(key + ":"):
            return line.split("=", 1)[1] if "=" in line else ""
    return "unset"


def os_name():
    return f"{platform.system()} {platform.release()} {platform.machine()}"


def vulkan_summary():
    if not shutil.which("vulkaninfo"):
        return None
    result = subprocess.run(["vulkaninfo", "--summary"], capture_output=True, text=True, errors="replace")
    return result.stdout + result.stderr if result.returncode == 0 else None


def devices(summary):
    found = {}
    current = None
    for raw in summary.splitlines():
        line = raw.rstrip()
        match = re.match(r"^GPU(\d+):", line)
        if match:
            current = int(match.group(1))
            found[current] = {}
            continue
        if current is None:
            continue
        match = re.match(r"^\s+(\w+)\s*=\s*(.*)$", line)
        if match and match.group(1) in SUMMARY_KEYS:
            found[current].setdefault(match.group(1), match.group(2).strip())
    return found


def device_lines(summary):
    return [f"GPU{index}: " + ", ".join(f"{k}={v}" for k, v in info.items())
            for index, info in sorted(devices(summary).items())]


def default_run_dir(prefix):
    configured = os.environ.get("EGLANTINE_NVN_RUN_DIR")
    if configured:
        return Path(configured)
    return Path(tempfile.mkdtemp(prefix=prefix))


def doctor(args):
    run_dir = Path(args.run_dir) if args.run_dir else Path(
        os.environ.get("EGLANTINE_NVN_RUN_DIR", Path(tempfile.gettempdir()) / "eglantine-nvn-run"))
    fail = False
    print(f"repo={ROOT}")
    print(f"git_head={git('rev-parse', '--short=12', 'HEAD')}")
    print(f"os={os_name()}")
    if cmake_value("CMAKE_BUILD_TYPE") is None:
        print("doctor: build/CMakeCache.txt is missing", file=sys.stderr)
        fail = True
    else:
        for key in ("BUILD_TESTING", "YUZU_TESTS", "CMAKE_BUILD_TYPE", "CMAKE_CXX_COMPILER"):
            print(f"{key}={cmake_value(key) or 'unset'}")
    if TESTS.exists():
        print(f"binary.{TESTS.relative_to(ROOT).as_posix()}=present")
        listing = subprocess.run([str(TESTS), "--list-tests", "[nvn]"], capture_output=True, text=True, errors="replace")
        output = listing.stdout + listing.stderr
        if listing.returncode == 0:
            counts = re.findall(r"^(\d+) matching test cases?$", output, re.M)
            print(f"nvn_tests={counts[-1] if counts else 'unknown'}")
            hidden = len(re.findall(r"^      .*\[\.", output, re.M))
            if hidden:
                print(f'doctor: {hidden} hidden tests also carry [nvn], so "[nvn]" runs them; '
                      "tag them only with their hidden tag", file=sys.stderr)
                fail = True
        else:
            print(f"doctor: {TESTS.name} could not list [nvn] tests\n{output}", file=sys.stderr)
            fail = True
    else:
        print(f"binary.{TESTS.relative_to(ROOT).as_posix()}=missing", file=sys.stderr)
        fail = True
    summary = vulkan_summary()
    if summary is None:
        print("vulkaninfo=missing_or_failed")
    else:
        print("vulkaninfo=present")
        for line in device_lines(summary):
            print(line)
        print(f"vulkan_devices={len(devices(summary))}")
        print("tests_device=EDEN_TEST_VK_DEVICE (default GPU0); all NVN GPU tests use vulkan_fixture")
    print(f"nvn_run_dir={run_dir}")
    print(f"evidence_dir={run_dir / 'evidence'}")
    return 1 if fail else 0


def test_summary(log_text):
    lines = re.findall(r"^(?:test cases:.*|All tests passed.*)$", log_text, re.M)
    line = lines[-1] if lines else ""
    match = re.search(r"\|\s*(\d+) skipped", line)
    skipped = int(match.group(1)) if match else log_text.count("SKIPPED")
    return line, skipped


def run_test(run_dir, catch_args, extra_env=None, quiet=False):
    evidence = run_dir / "evidence"
    evidence.mkdir(parents=True, exist_ok=True)
    if not TESTS.exists():
        print(f"missing {TESTS}; configure with -DBUILD_TESTING=ON and build tests", file=sys.stderr)
        return 2, evidence
    env = dict(os.environ)
    env.update(extra_env or {})
    (evidence / "command.txt").write_text(json.dumps({"binary": str(TESTS), "args": catch_args,
                                                      "env": extra_env or {}}, indent=1) + "\n")
    environment = [f"repo={ROOT}", f"git_head={git('rev-parse', '--short=12', 'HEAD')}",
                   f"git_status_short={len(git('status', '--short').splitlines())}", f"os={os_name()}",
                   f"cxx={cmake_value('CMAKE_CXX_COMPILER') or 'unknown'}",
                   f"build_type={cmake_value('CMAKE_BUILD_TYPE') or 'unknown'}"]
    environment += [f"{key}={env.get(key, 'unset')}" for key in ENV_KEYS]
    summary = vulkan_summary()
    if summary:
        environment += device_lines(summary)
    (evidence / "environment.txt").write_text("\n".join(environment) + "\n")

    log_path = evidence / "test.log"
    with open(log_path, "w", encoding="utf-8", errors="replace") as log:
        header = "command=" + " ".join([str(TESTS), *catch_args]) + "\n"
        log.write(header)
        if not quiet:
            sys.stdout.write(header)
        proc = subprocess.Popen([str(TESTS), *catch_args], env=env, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, text=True, errors="replace")
        for line in proc.stdout:
            log.write(line)
            if not quiet:
                sys.stdout.write(line)
        status = proc.wait()
    (evidence / "exit-code").write_text(f"{status}\n")
    text = log_path.read_text(errors="replace")
    skip_lines = [l for l in text.splitlines()
                  if re.search(r"SKIPPED|SKIP|^test cases:|^All tests passed|^assertions:", l)]
    (evidence / "skips.txt").write_text("\n".join(skip_lines) + ("\n" if skip_lines else ""))
    if not quiet:
        print(f"run_dir={run_dir}\nevidence={evidence}\nstatus={status}\n"
              f"skips={sum('SKIP' in l for l in skip_lines)}")
    return status, evidence


def test(args):
    run_dir = Path(args.run_dir) if args.run_dir else default_run_dir("eglantine-nvn-")
    status, _ = run_test(run_dir, [args.tags, *args.catch_args])
    return status


def fallback_report(run_dir, index, report):
    full = run_dir / "vulkaninfo.txt"
    if not full.exists() or full.stat().st_size == 0:
        result = subprocess.run(["vulkaninfo"], capture_output=True, text=True, errors="replace")
        if result.returncode != 0:
            return False
        full.write_text(result.stdout)
    info = {"deviceName": "", "vendorID": 0, "deviceID": 0, "driverName": "", "driverInfo": "",
            "apiVersion": 0, "driverVersion": 0, "enabledDeviceExtensions": []}
    inside = False
    expected = 0
    for raw in full.read_text(errors="replace").splitlines():
        line = raw.rstrip("\r")
        if line == f"GPU{index}:":
            inside = True
            continue
        if not inside:
            continue
        if re.match(r"^GPU\d+:", line):
            break
        field = re.match(r"^\s*(\w+)\s*=\s*(.*?)\s*$", line)
        if field:
            key, value = field.groups()
            number = re.search(r"\((\d+)\)", value)
            if key in ("apiVersion", "driverVersion"):
                info[key] = int(number.group(1)) if number else 0
            elif key in ("vendorID", "deviceID"):
                info[key] = int(value, 16) if value.lower().startswith("0x") else 0
            elif key in ("deviceName", "driverName", "driverInfo") and not info[key]:
                info[key] = value
        count = re.match(r"^Device Extensions: count = (\d+)", line)
        if count:
            expected = int(count.group(1))
            continue
        extension = re.match(r"^\s+(VK_\w+)\s*:", line)
        if extension and len(info["enabledDeviceExtensions"]) < expected:
            info["enabledDeviceExtensions"].append(extension.group(1))
    report.write_text(json.dumps(info, indent=2) + "\n")
    return True


def all_devices(args):
    summary = vulkan_summary()
    if summary is None:
        print("all-devices: vulkaninfo --summary is required to enumerate devices", file=sys.stderr)
        return 2
    found = devices(summary)
    if not found:
        print("all-devices: no Vulkan devices reported by vulkaninfo --summary", file=sys.stderr)
        return 2
    run_dir = Path(args.run_dir) if args.run_dir else default_run_dir("eglantine-nvn-all-")
    run_dir.mkdir(parents=True, exist_ok=True)
    overall = 0
    lines = []
    for index, info in sorted(found.items()):
        device_dir = run_dir / f"gpu{index}"
        report = device_dir / "evidence/device-report.json"
        report.parent.mkdir(parents=True, exist_ok=True)
        label = info.get("deviceName", "unknown")
        print(f"=== GPU{index}: {label} ({info.get('driverName', 'unknown')} {info.get('driverInfo', 'unknown')})",
              flush=True)
        status, evidence = run_test(device_dir, [args.tags, *args.catch_args],
                                    {"EDEN_TEST_VK_DEVICE": str(index), "EDEN_TEST_VK_REPORT": str(report)}, quiet=True)
        source = "fixture"
        if not report.exists() or report.stat().st_size == 0:
            source = "vulkaninfo" if fallback_report(run_dir, index, report) else "missing"
        log = evidence / "test.log"
        line, skipped = test_summary(log.read_text(errors="replace")) if log.exists() else ("", 0)
        print(f"    summary: {line or 'no summary line'}")
        print(f"    status={status} skipped={skipped} report={report} ({source})")
        print(f"    log={log}")
        lines.append(f"GPU{index} status={status} skipped={skipped} report={source} label={label}")
        overall = overall or (1 if status else 0)
    print("Device summary:")
    for line in lines:
        print(f"  {line}")
    print(f"run_dir={run_dir}")
    return overall


def main():
    parser = argparse.ArgumentParser(description=USAGE, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    check = commands.add_parser("doctor", help="read-only build, test and device report")
    check.add_argument("--run-dir")
    check.set_defaults(handler=doctor)
    for name, handler in (("test", test), ("all-devices", all_devices)):
        command = commands.add_parser(name)
        command.add_argument("--run-dir")
        command.add_argument("tags", help="Catch2 tag expression, e.g. '[nvn][bridge]'")
        command.add_argument("catch_args", nargs=argparse.REMAINDER, help="further Catch2 arguments")
        command.set_defaults(handler=handler)
    args = parser.parse_args()
    return args.handler(args)


if __name__ == "__main__":
    sys.exit(main())
