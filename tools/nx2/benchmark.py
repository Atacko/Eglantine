#!/usr/bin/env python3

# SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
# SPDX-License-Identifier: GPL-3.0-or-later

"""Run NX2 save routes against a matrix of graphics settings."""

import argparse
import base64
import configparser
import csv
import difflib
import fcntl
import json
import math
import os
from pathlib import Path
import re
import shutil
import signal
import statistics
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
from debug_mcp import BUTTONS, Emulator, EmulatorError
from benchmark_input import CAMERA, read_input
from benchmark_capture import OVERLAY_CORNERS, OVERLAY_DEFAULT, OVERLAY_SECTIONS
import benchmark_mkw as mkw


ROOT = Path(__file__).resolve().parents[2]
DEFAULT_VARIANTS = {"emulated": {"gpu": "emulated"}, "hle": {"gpu": "hle"}}
RESOLUTIONS = {scale: index for index, scale in enumerate(
    ("0.25x", "0.5x", "0.75x", "1x", "1.25x", "1.5x", "2x", "3x", "4x", "5x", "6x", "7x", "8x")
)}
ID = re.compile(r"[a-z0-9][a-z0-9_-]*")
LISTENING = re.compile(rb"Debug server listening on (127\.0\.0\.1:\d+),")
STICKS = {"left_stick", "right_stick"}
SAMPLE_METRICS = ("game_fps", "speed_percent", "frametime_ms")
PROGRESS_PREFIX = "BENCHMARK_PROGRESS "
MANAGED_ENV = {
    "EDEN_NX2_DEBUG_SERVER", "EDEN_NX2_DEBUG_WRITE", "EDEN_NX2_NVN_HLE",
    "EDEN_NX2_HIDE_WINDOW", "EDEN_NX2_KEY_SCRIPT", "EDEN_NX2_KEY_RECORD", "EDEN_NX2_DIAG_DIR",
    "EDEN_NX2_PRIVATE_DRIVER_CACHE",
}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def number(value, lower, upper):
    return type(value) in (int, float) and lower <= value <= upper


def seconds(value):
    return type(value) is int and 1 <= value <= 900


def normalized_label(text):
    return "".join(char for char in text.casefold() if char.isalnum())


def source_path(base, value):
    require(isinstance(value, str) and value, "expected a nonempty path string")
    expanded = os.path.expandvars(value)
    require("$" not in expanded, f"unresolved environment variable in {value!r}")
    return (base / Path(expanded).expanduser()).resolve()


def title_save_paths(nand, program):
    root = nand / "user/save"
    base = f"{int(program, 16) & ~0xFF:016X}"
    candidates = [
        *root.glob(f"0000000000000000/*/{program.upper()}"),
        *root.glob(f"account/*/{base}/0"),
        root / "device" / base / "0",
    ]
    return sorted(path for path in candidates if path.is_dir())


def validate_steps(steps):
    require(isinstance(steps, list) and 1 <= len(steps) <= 1000,
            "expected 1–1000 input steps")
    total = 0
    for step in steps:
        require(isinstance(step, dict) and step.keys() <= {"buttons", "frames"} | STICKS,
                f"invalid input step: {step!r}")
        frames = step.get("frames")
        require(type(frames) is int and 1 <= frames <= 36000, "invalid input frame count")
        total += frames
        buttons = step.get("buttons", [])
        require(isinstance(buttons, list) and all(button in BUTTONS for button in buttons),
                f"invalid buttons: {buttons!r}")
        for stick in STICKS & step.keys():
            axes = step[stick]
            require(isinstance(axes, list) and len(axes) == 2
                    and all(number(axis, -1, 1) for axis in axes), f"invalid {stick}: {axes!r}")
    require(total <= 36000, "at most 36000 presents per input sequence")


def validate_case(case):
    require(case.keys() <= {"id", "title", "game", "program_id", "boot", "measure", "enabled", "save",
                            "max_seconds", "timeout_s", "expected_scene", "input_file"},
            f"unknown fields in case {case['id']}")
    if "title" in case:
        require(isinstance(case["title"], str) and case["title"].strip(), "title must be nonempty text")
    require(type(case.get("enabled", True)) is bool, "enabled must be true or false")
    require(re.fullmatch(r"[0-9A-Fa-f]{16}", case.get("program_id", "")),
            "program_id must contain 16 hex digits")
    if "input_file" in case:
        require("measure" not in case, "use either measure or input_file")
        require(isinstance(case["input_file"], str) and case["input_file"].strip(),
                "input_file must be a path")
    elif "measure" in case:
        validate_steps(case["measure"])
    require(seconds(case.get("timeout_s", 120)), "invalid measurement timeout_s")
    require(seconds(case.get("max_seconds", 360)), "invalid max_seconds")
    boot = case.get("boot", [])
    require(isinstance(boot, list), "boot must be an array")
    for stage in boot:
        require(isinstance(stage, dict), "boot stage must be an object")
        action = stage.keys() - {"timeout_s"}
        require(action in ({"wait_s"}, {"steps"}, {"min_luma"}, {"max_luma"},
                           {"wait_text"}, {"wait_text", "steps"}, {"wait_manual"},
                           {"wait_race_timer"}, {"wait_menu"}, {"wait_menu", "steps"},
                           {"wait_menu_optional"}, {"wait_menu_optional", "steps"},
                           {"wait_screen", "crop"}, {"wait_screen", "crop", "match"},
                           {"menu_select"}, {"select_course"}, {"calibrate"}),
                f"invalid boot stage: {stage!r}")
        require(seconds(stage.get("timeout_s", 60)), "invalid boot timeout_s")
        if "steps" in stage:
            validate_steps(stage["steps"])
        if "wait_s" in stage:
            require(number(stage["wait_s"], 0, 900) and "timeout_s" not in stage, "invalid wait_s")
        elif action & {"min_luma", "max_luma"}:
            key = next(iter(action))
            require(number(stage[key], 0, 1), f"{key} must be in 0..1")
        elif "wait_text" in stage:
            require(isinstance(stage["wait_text"], str) and stage["wait_text"].strip(),
                    "wait_text must be a nonempty string")
        elif "wait_menu" in stage:
            require(isinstance(stage["wait_menu"], str) and stage["wait_menu"].strip(),
                    "wait_menu must be a nonempty string")
        elif "wait_menu_optional" in stage:
            require(isinstance(stage["wait_menu_optional"], str)
                    and stage["wait_menu_optional"].strip(),
                    "wait_menu_optional must be a nonempty string")
        elif "wait_screen" in stage:
            require(isinstance(stage["wait_screen"], str) and stage["wait_screen"].strip(),
                    "wait_screen must be a nonempty image path")
            crop = stage["crop"]
            require(isinstance(crop, list) and len(crop) == 4
                    and all(type(value) is int for value in crop)
                    and 0 <= crop[0] < crop[2] <= 640 and 0 <= crop[1] < crop[3] <= 360,
                    "wait_screen crop must be [left, top, right, bottom] in 640x360 coordinates")
            if "match" in stage:
                require(number(stage["match"], 0.01, 1), "wait_screen match must be in 0.01..1")
        elif "menu_select" in stage:
            require(isinstance(stage["menu_select"], str) and stage["menu_select"].strip(),
                    "menu_select must be a nonempty entry name")
        elif "select_course" in stage:
            require(isinstance(stage["select_course"], str) and stage["select_course"].strip(),
                    "select_course must be a nonempty course name")
        elif "calibrate" in stage:
            require(stage["calibrate"] is True, "calibrate must be true")
        elif "wait_manual" in stage:
            labels = stage["wait_manual"]
            require(isinstance(labels, list) and labels
                    and all(isinstance(label, str) and normalized_label(label) for label in labels),
                    "wait_manual must be a nonempty list of screen labels")
        elif "wait_race_timer" in stage:
            require(stage["wait_race_timer"] is True, "wait_race_timer must be true")
    if "save" in case:
        save = case["save"]
        require(isinstance(save, dict) and save.keys() == {"source", "target"},
                "save needs source and target")
        if save["target"] == "auto":
            return
        target = Path(save["target"]).as_posix()
        title = case["program_id"].upper()
        base_title = f"{int(title, 16) & ~0xFF:016X}"
        require(re.fullmatch(
            rf"user/save/(?:0000000000000000/[0-9A-Fa-f]{{32}}/{title}|"
            rf"account/[0-9A-Fa-f-]+/{base_title}/0|device/{base_title}/0)", target),
            "save.target must be the case's legacy, account, or device title directory in NAND")


def validate_variant(variant):
    require(isinstance(variant, dict) and variant.keys() <= {"gpu", "env", "ini"},
            "variant accepts gpu, env and ini")
    require(variant.get("gpu") in ("emulated", "hle"), "gpu must be emulated or hle")
    env = variant.get("env", {})
    ini = variant.get("ini", {})
    require(isinstance(env, dict) and isinstance(ini, dict), "env and ini must be objects")
    for key, value in env.items():
        require(re.fullmatch(r"EDEN_NX2_[A-Z0-9_]+", key) and key not in MANAGED_ENV
                and not key.startswith("EDEN_NX2_BENCH") and isinstance(value, str)
                and "\0" not in value, f"invalid or managed environment variable: {key}")
    for section, settings in ini.items():
        require(section in {"Renderer", "Cpu", "Core", "System"}, f"unsupported section: {section}")
        require(isinstance(settings, dict), f"{section} must be an object")
        for key, value in settings.items():
            require(re.fullmatch(r"[A-Za-z0-9_]+", key) and key != "current_user"
                    and type(value) in (str, bool, int, float)
                    and (not isinstance(value, float) or math.isfinite(value))
                    and not any(char in str(value) for char in "\r\n\0"),
                    f"invalid or managed INI setting: {section}.{key}")


def expand_slots(case):
    """Turn a title's load-menu entries into independent benchmark cases."""
    require(isinstance(case, dict), "case must be an object")
    count = case.get("save_slots")
    if count is None:
        yield case
        return
    require(type(count) is int and 1 <= count <= 20, "save_slots must be in 1..20")
    boot = case["boot"]
    markers = [index for index, stage in enumerate(boot) if stage == {"select_save_slot": True}]
    require(len(markers) == 1, "save_slots requires one select_save_slot boot stage")
    index = markers[0]
    for slot in range(count):
        steps = [{"frames": 8, "buttons": ["Down"]}, {"frames": 12}] * slot
        selection = [{"steps": steps}] if steps else []
        expanded = {key: value for key, value in case.items() if key != "save_slots"}
        expanded.update(id=f"{case['id']}-{slot + 1:02d}", boot=boot[:index] + selection + boot[index + 1:])
        yield expanded


def load_suite(manifest, selected_cases, selected_variants, *, include_disabled=False):
    suite = json.loads(manifest.read_text())
    require(isinstance(suite, dict), "manifest must be an object")
    require(isinstance(suite.get("cases"), list), "cases must be an array")
    defaults = suite.get("case_defaults", {})
    require(isinstance(defaults, dict) and defaults.keys() <= {"title", "game", "program_id", "measure"},
            "case_defaults supports title, game, program_id and measure")
    cases = {}
    for template in suite["cases"]:
        require(isinstance(template, dict), "case must be an object")
        for case in expand_slots({**defaults, **template}):
            name = case["id"]
            require(ID.fullmatch(name) and name not in cases, f"invalid or duplicate case ID: {name}")
            validate_case(case)
            cases[name] = case
    variants = suite.get("variants", DEFAULT_VARIANTS)
    require(isinstance(variants, dict), "variants must be an object")
    for name, variant in variants.items():
        require(ID.fullmatch(name), f"invalid variant ID: {name}")
        validate_variant(variant)
    for requested, available, label in ((selected_cases, cases, "case"),
                                        (selected_variants, variants, "variant")):
        require(not (set(requested or []) - available.keys()), f"unknown {label}: {requested}")
    if selected_cases:
        cases = {key: value for key, value in cases.items() if key in selected_cases}
    elif not include_disabled:
        cases = {key: value for key, value in cases.items() if value.get("enabled", True)}
    variants = {key: value for key, value in variants.items()
                if not selected_variants or key in selected_variants}
    require(cases and variants, "select at least one case and one variant")
    for name, case in cases.items():
        if "input_file" in case:
            path = source_path(manifest.parent, case["input_file"])
            try:
                steps = read_input(path)
                validate_steps(steps)
            except (OSError, ValueError) as error:
                raise ValueError(f"{name}: {path}: {error}") from error
            cases[name] = {key: value for key, value in case.items() if key != "input_file"}
            cases[name]["measure"] = steps
        elif "measure" not in case:
            cases[name] = {**case, "measure": CAMERA}
        for stage in cases[name].get("boot", []):
            if "wait_screen" in stage:
                path = source_path(manifest.parent, stage["wait_screen"])
                require(path.is_file(), f"{name}: missing wait_screen image: {path}")
                stage["wait_screen"] = str(path)
    return suite, cases, variants


def write_json(path, data):
    temporary = path.with_suffix(".tmp")
    temporary.write_text(json.dumps(data, indent=2, allow_nan=False) + "\n")
    temporary.replace(path)


def write_csv(path, rows, fields=None):
    with path.open("w", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=fields or list(rows[0]))
        writer.writeheader()
        writer.writerows(rows)


def set_ini(config, section, key, value):
    if not config.has_section(section):
        config.add_section(section)
    config[section][key] = json.dumps(value) if type(value) is bool else str(value)
    config[section][key + r"\default"] = "false"


def isolated_config(source, destination, profile, variant, resolution):
    config = configparser.ConfigParser(interpolation=None, strict=False, delimiters=("=",))
    config.optionxform = str
    if source:
        with source.open(encoding="utf-8-sig") as stream:
            config.read_file(stream)
    config.remove_section("WebService")
    if config.has_section("Debugging"):
        config.remove_option("Debugging", "mcp_token")
    config.remove_section("Data%20Storage")
    config.remove_section("Data Storage")
    for key, directory in {"nand": "nand", "save": "nand", "sdmc": "sdmc", "load": "load",
                           "dump": "dump", "tas": "tas"}.items():
        path = profile / directory
        path.mkdir(exist_ok=True)
        set_ini(config, "Data%20Storage", key + "_directory", path)
    for section, settings in variant.get("ini", {}).items():
        for key, value in settings.items():
            set_ini(config, section, key, value)
    if resolution is not None:
        set_ini(config, "Renderer", "resolution_setup", RESOLUTIONS[resolution])
    set_ini(config, "Renderer", "private_driver_shader_cache", True)
    set_ini(config, "Audio", "audio_muted", True)
    set_ini(config, "Debugging", "enable_mcp_server", False)
    set_ini(config, "Debugging", "use_gdbstub", False)
    set_ini(config, "Miscellaneous", "log_filter", "*:Info")
    set_ini(config, "Controls", "player_0_connected", True)
    set_ini(config, "Controls", "enable_udp_controller", False)
    set_ini(config, "Controls", "tas_enable", False)
    with destination.open("w") as stream:
        config.write(stream)


def copy_tree(source, destination):
    """Reflink when possible, dereferencing links so every trial owns all writes."""
    destination.mkdir(parents=True, exist_ok=True)
    subprocess.run(["cp", "-aL", "--reflink=auto", "--", f"{source}/.", destination], check=True)


def benchmark_environment(scratch, cache, variant, capture_env):
    env = {key: value for key, value in os.environ.items()
           if not key.startswith(("EDEN_", "SDL_", "MANGOHUD")) and key != "VK_INSTANCE_LAYERS"}
    for key in ("__GL_SHADER_DISK_CACHE_PATH", "MESA_SHADER_CACHE_DIR", "MESA_GLSL_CACHE_DIR"):
        env.pop(key, None)
    env.update(variant.get("env", {}))
    env.update(capture_env)
    env.update(
        XDG_DATA_HOME=str(scratch / "data"),
        XDG_CONFIG_HOME=str(scratch / "config"),
        XDG_CACHE_HOME=str(cache),
        EDEN_NX2_NVN_HLE="1" if variant["gpu"] == "hle" else "0",
        EDEN_NX2_DEBUG_SERVER="127.0.0.1:0",
    )
    return env


def check_idle(binary):
    names = {"eglantine", "eden-cli", "yuzu", "yuzu-cmd", "eden", binary.name[:15]}
    for path in Path("/proc").glob("[0-9]*/comm"):
        try:
            name = path.read_text(errors="replace").strip()
            if name in names and (path.parent / "cmdline").read_bytes():
                raise RuntimeError(f"an emulator is already running ({name}, PID {path.parent.name})")
        except (FileNotFoundError, ProcessLookupError, PermissionError):
            continue


def stop_process(process):
    if process.poll() is not None:
        return
    try:
        os.killpg(process.pid, signal.SIGTERM)
        process.wait(timeout=6)
    except ProcessLookupError:
        process.wait()
    except subprocess.TimeoutExpired:
        os.killpg(process.pid, signal.SIGKILL)
        process.wait()


def remaining(deadline, limit=900):
    left = deadline - time.monotonic()
    if left < 1:
        raise RuntimeError("trial wall-clock limit reached")
    return min(limit, int(left))


def wait_for_server(process, log_path, deadline):
    with log_path.open("rb") as log:
        while process.poll() is None:
            remaining(deadline)
            for line in log:
                match = LISTENING.search(line)
                if match:
                    return Emulator(match[1].decode())
            time.sleep(0.25)
    raise RuntimeError(f"emulator exited before starting the debug server ({process.returncode})")


def replay(client, steps, timeout):
    steps = [{"left_stick": [0, 0], "right_stick": [0, 0], **step} for step in steps]
    return client.call("input_sequence", {"steps": steps, "timeout_s": timeout}, timeout + 1)


def verify_title(status, case):
    if not status.get("switch2") or status.get("program_id") != case["program_id"].upper():
        raise RuntimeError(f"unexpected title: {status.get('title')} ({status.get('program_id')})")


def verify_gpu(status, case, variant):
    verify_title(status, case)
    if status.get("vtx_hle") is not (variant["gpu"] == "hle"):
        raise RuntimeError(f"requested {variant['gpu']} GPU, but vtx_hle={status.get('vtx_hle')}; "
                           "check emulator.log for graphics-path selection or fallback")


def screenshot(client, height=360, timeout=2):
    result = client.call("screenshot", {"height": height, "timeout_s": timeout}, timeout + 2)
    return base64.b64decode(result["png_base64"])


def race_timer_running(png):
    crop = subprocess.run(
        ["ffmpeg", "-v", "error", "-f", "image2pipe", "-i", "-", "-vf",
         "crop=iw*0.19:ih*0.075:iw*0.81:ih*0.011,scale=iw*3:ih*3",
         "-frames:v", "1", "-threads", "1", "-c:v", "png", "-f", "image2pipe", "-"],
        input=png, capture_output=True, check=True, timeout=5,
    )
    ocr = subprocess.run(
        ["tesseract", "stdin", "stdout", "--psm", "7", "-c", "tessedit_char_whitelist=0123456789:."],
        input=crop.stdout, capture_output=True, check=True, timeout=5,
    )
    timer = ocr.stdout.strip().strip(b".")
    return bool(re.fullmatch(rb"\d{1,2}:[0-5]\d\.\d{3}", timer) and timer.strip(b"0:."))


MENU_CROPS = ((40, 40, 470, 665), (120, 120, 430, 640), (860, 535, 1120, 615),
              (0, 520, 545, 720), (430, 640, 900, 710), (450, 100, 850, 240))


def menu_lines(png):
    lines = []
    for left, top, right, bottom in MENU_CROPS:
        for psm in ("6", "11"):
            crop = subprocess.run(
                ["ffmpeg", "-v", "error", "-f", "image2pipe", "-i", "-", "-vf",
                 f"crop={right - left}:{bottom - top}:{left}:{top},scale=iw*4:ih*4:flags=lanczos,format=gray",
                 "-frames:v", "1", "-f", "image2pipe", "-"],
                input=png, capture_output=True, check=True, timeout=5).stdout
            result = subprocess.run(["tesseract", "stdin", "stdout", "--psm", psm],
                                    input=crop, capture_output=True, check=True, timeout=5)
            lines.extend(result.stdout.decode(errors="replace").splitlines())
    return [mkw.normalize_label(line) for line in lines if mkw.normalize_label(line)]


def wait_for_menu(client, stage, deadline, out, optional=False, steps_on_match=False):
    """Wait for a stylized menu entry read from the menu panel (fuzzy match)."""
    expected = mkw.normalize_label(stage["wait_menu"])
    steps = stage.get("steps")
    if mkw.wait_for_presents(client) is None:
        (out / "checkpoint-failed.png").write_bytes(b"")
        raise RuntimeError("the game did not start presenting")
    png = None
    next_press = 0.0
    while time.monotonic() < deadline:
        now = time.monotonic()
        if steps and not steps_on_match and now >= next_press and deadline - now >= 1:
            replay(client, steps, remaining(deadline, 10))
            next_press = now + 2.0
        png = mkw.screenshot(client, 720)
        for line in menu_lines(png):
            if expected in line or difflib.SequenceMatcher(None, expected, line).ratio() >= 0.6:
                if steps and steps_on_match and deadline - now >= 1:
                    replay(client, steps, remaining(deadline, 10))
                return True
        time.sleep(0.5)
    if optional:
        return False
    if png is not None:
        (out / "checkpoint-failed.png").write_bytes(png)
    raise RuntimeError(f"menu checkpoint timed out: {stage}")


def select_course(client, args, name, deadline, out):
    """Select one course on the Time Trials world map and verify its card."""
    table = mkw.load_course_map(args.course_map)
    target = table["courses"].get(name)
    if target is None:
        raise RuntimeError(f"{name!r} is not in {args.course_map}")
    if "grid" in table:
        if mkw.grid_select(client, table, name):
            return
        (out / "checkpoint-failed.png").write_bytes(mkw.screenshot(client))
        raise RuntimeError(f"course selection timed out: {name!r}")
    width, height = table.get("screen", [1280, 720])
    point = (target[0] * width, target[1] * height)
    png = None
    while time.monotonic() < deadline:
        png = mkw.screenshot(client)
        if mkw.find_ring(png) is not None:
            break
        time.sleep(0.25)
    else:
        if png is not None:
            (out / "checkpoint-failed.png").write_bytes(png)
        raise RuntimeError("the course map did not open")
    if not mkw.ensure_zoomed_out(client):
        (out / "checkpoint-failed.png").write_bytes(mkw.screenshot(client))
        raise RuntimeError("the course map did not zoom out")
    if not mkw.hover_course(client, point, name, args.course_names):
        (out / "checkpoint-failed.png").write_bytes(mkw.screenshot(client))
        raise RuntimeError(f"course selection timed out: {name!r}")


def screen_mask(png, crop=None):
    filters = []
    if crop is not None:
        left, top, right, bottom = crop
        filters.append(f"crop={right - left}:{bottom - top}:{left}:{top}")
    filters.append("format=gray")
    result = subprocess.run(
        ["ffmpeg", "-v", "error", "-f", "image2pipe", "-i", "-", "-vf",
         ",".join(filters), "-frames:v", "1", "-f", "rawvideo", "-"],
        input=png, capture_output=True, check=True, timeout=5,
    )
    return bytes(value > 150 for value in result.stdout)


def wait_for_scene(client, stage, deadline, out):
    text = stage.get("wait_text")
    expected = " ".join(text.casefold().split()) if text else None
    labels = stage.get("wait_manual")
    race_timer = stage.get("wait_race_timer")
    screen = stage.get("wait_screen")
    if screen:
        reference = screen_mask(Path(screen).read_bytes())
        left, top, right, bottom = stage["crop"]
        if len(reference) != (right - left) * (bottom - top):
            raise ValueError(f"wait_screen reference size does not match crop: {screen}")
    if labels:
        print(f"  In the game window, select: {' → '.join(labels)}. Leave the last option highlighted.",
              flush=True)
        expected_labels = {normalized_label(label) for label in labels}
    png = None
    while time.monotonic() < deadline:
        try:
            png = screenshot(client, 720 if labels or race_timer else (540 if text else 360))
        except EmulatorError:
            time.sleep(0.25)
            continue
        if expected or labels:
            command = ["tesseract", "stdin", "stdout"]
            if labels:
                command.extend(["--psm", "11"])
            result = subprocess.run(command,
                                    input=png, capture_output=True, check=True, timeout=5)
            recognized = result.stdout.decode(errors="replace")
            if labels and expected_labels <= {normalized_label(line) for line in recognized.splitlines()}:
                return
            if expected and expected in " ".join(recognized.casefold().split()):
                return
        elif race_timer:
            if race_timer_running(png):
                return
        elif screen:
            candidate = screen_mask(png, stage["crop"])
            union = sum(1 for a, b in zip(candidate, reference) if a or b)
            overlap = sum(1 for a, b in zip(candidate, reference) if a and b)
            if union and overlap / union >= stage.get("match", 0.85):
                return
        else:
            result = subprocess.run(
                ["ffmpeg", "-v", "error", "-f", "image2pipe", "-i", "-", "-vf",
                 "scale=1:1:flags=area", "-pix_fmt", "rgb24", "-f", "rawvideo", "-frames:v", "1", "-"],
                input=png, capture_output=True, check=True, timeout=5,
            )
            r, g, b = result.stdout
            luma = (0.2126 * r + 0.7152 * g + 0.0722 * b) / 255
            if stage.get("min_luma", 0) <= luma <= stage.get("max_luma", 1):
                return
        if "steps" in stage and deadline - time.monotonic() >= 1:
            replay(client, stage["steps"], remaining(deadline, 10))
        time.sleep(0.25 if screen else 0.75)
    if png is not None:
        (out / "checkpoint-failed.png").write_bytes(png)
    raise RuntimeError(f"scene checkpoint timed out: {stage}")


def prepare_scene(client, process, case, deadline, out, args):
    for stage in case.get("boot", []):
        if process.poll() is not None:
            raise RuntimeError(f"emulator exited during boot ({process.returncode})")
        if "wait_s" in stage:
            end = time.monotonic() + stage["wait_s"]
            while time.monotonic() < end:
                if process.poll() is not None:
                    raise RuntimeError(f"emulator exited during boot ({process.returncode})")
                time.sleep(min(0.25, max(0, end - time.monotonic()), remaining(deadline)))
        elif ("steps" in stage and "wait_text" not in stage and "wait_menu" not in stage
              and "wait_menu_optional" not in stage):
            replay(client, stage["steps"], remaining(deadline, stage.get("timeout_s", 60)))
        elif "menu_select" in stage:
            stage_deadline = min(deadline, time.monotonic() + stage.get("timeout_s", 60))
            if not mkw.menu_select(client, stage["menu_select"]):
                (out / "checkpoint-failed.png").write_bytes(mkw.screenshot(client))
                raise RuntimeError(f"could not highlight menu entry {stage['menu_select']!r}")
        elif "select_course" in stage:
            stage_deadline = min(deadline, time.monotonic() + stage.get("timeout_s", 120))
            select_course(client, args, stage["select_course"], stage_deadline, out)
        elif "wait_menu" in stage:
            stage_deadline = min(deadline, time.monotonic() + stage.get("timeout_s", 120))
            wait_for_menu(client, stage, stage_deadline, out)
        elif "wait_menu_optional" in stage:
            stage_deadline = min(deadline, time.monotonic() + stage.get("timeout_s", 8))
            wait_for_menu(client, {**stage, "wait_menu": stage["wait_menu_optional"]},
                          stage_deadline, out, optional=True, steps_on_match=True)
        elif "calibrate" in stage:
            print("calibrating the MKW course map...", file=sys.stderr, flush=True)
            (out / "map-before.png").write_bytes(mkw.screenshot(client))
            found = mkw.scan(client, args.course_names, deadline=deadline)
            if found is None:
                (out / "checkpoint-failed.png").write_bytes(mkw.screenshot(client))
                raise RuntimeError("the course map did not open (see checkpoint-failed.png)")
            table = {"screen": [1280, 720], "courses": dict(sorted(found.items()))}
            mkw.save_course_map(args.course_map, table)
            print(f"calibrated {len(found)} courses into {args.course_map}",
                  file=sys.stderr, flush=True)
        else:
            stage_deadline = min(deadline, time.monotonic() + stage.get("timeout_s", 60))
            wait_for_scene(client, stage, stage_deadline, out)


def measure(capture_module, client, pid, out, case, name, variant, args, deadline, metadata):
    status = client.call("status", {"fps_window_ms": 0}, 3)
    verify_gpu(status, case, variant)
    metadata["emulator"] = status
    (out / "start.png").write_bytes(screenshot(client, timeout=remaining(deadline, 25)))
    timeout = remaining(deadline, case.get("timeout_s", 120))
    gpu = "VTX-HLE" if variant["gpu"] == "hle" else "Emulated GPU"
    label = f"{status['title']} / {case['id']} / {name} ({gpu})"
    if args.background:
        capture = capture_module.start_background_capture(out, pid)
    else:
        capture = capture_module.start_capture(pid, out, out / "run.mp4", label, timeout + 3,
                                               fps=args.video_fps, corner=args.overlay_corner)
    try:
        try:
            metadata["input"] = replay(client, case["measure"], remaining(deadline, timeout))
        except EmulatorError:
            try:
                capture.stop()
            except (OSError, RuntimeError):
                pass
            raise
        samples = capture.stop()
    finally:
        capture.abort()
    write_csv(out / "samples.csv", samples,
              ("elapsed_seconds", "monotonic_seconds", "presents", "game_fps",
               "speed_percent", "frametime_ms"))
    verify_gpu(client.call("status", {"fps_window_ms": 0}, 3), case, variant)
    route = metadata["input"]
    if route["elapsed_s"] <= 0 or route["frames"] != sum(step["frames"] for step in case["measure"]):
        raise RuntimeError("debug server did not complete the exact route")
    metadata["result"] = {
        "presents_per_second": route["frames"] / route["elapsed_s"],
        "samples": len(samples),
    }
    for metric in SAMPLE_METRICS:
        values = [sample[metric] for sample in samples if math.isfinite(sample[metric])]
        metadata["result"][f"median_{metric}"] = statistics.median(values) if values else None


def run_trial(args, capture_module, seed, case, name, variant, out, metadata, shared_cache):
    with tempfile.TemporaryDirectory(prefix="eglantine-trial-", dir=args.scratch_dir) as temporary:
        scratch = Path(temporary)
        profile = scratch / "data" / "eglantine"
        copy_tree(seed, profile)
        (profile / "play_time").mkdir()
        if "save" in case:
            target = profile / "nand" / case["save"]["target"]
            if target.exists():
                shutil.rmtree(target)
            copy_tree(case["save"]["source"], target)
        config = scratch / "sdl.ini"
        isolated_config(args.config, config, profile, variant, args.resolution)
        max_seconds = case.get("max_seconds", 360)
        pid_path = scratch / "emulator.pid"
        command = ["timeout", "--kill-after=5s", f"{max_seconds}s", "/bin/sh", "-c",
                   'ulimit -c 0; printf "%s\\n" "$$" > "$1"; shift; exec "$@"',
                   "benchmark", pid_path, args.binary, "-c", config, "-g", case["game"]]
        capture_env = (capture_module.background_environment(out) if args.background
                       else capture_module.capture_environment(
                           out, args.overlay_layout, args.overlay_corner))
        cache = shared_cache if shared_cache is not None else scratch / "cache"
        cache.mkdir(parents=True, exist_ok=True)
        env = benchmark_environment(scratch, cache, variant, capture_env)
        check_idle(args.binary)
        deadline = time.monotonic() + max_seconds
        log_path = out / "emulator.log"
        client = None
        with log_path.open("wb") as log:
            process = subprocess.Popen(command, cwd=scratch, env=env, stdout=log,
                                       stderr=subprocess.STDOUT, start_new_session=True)
            try:
                client = wait_for_server(process, log_path, deadline)
                metadata["emulator"] = client.call("status", {"fps_window_ms": 0}, 3)
                verify_title(metadata["emulator"], case)
                prepare_scene(client, process, case, deadline, out, args)
                measure(capture_module, client, int(pid_path.read_text()),
                        out, case, name, variant, args, deadline, metadata)
            finally:
                if client:
                    client.close()
                stop_process(process)


def summarize(output, trials, baseline):
    fields = ("presents_per_second", *(f"median_{metric}" for metric in SAMPLE_METRICS))
    groups = {}
    for trial in trials:
        groups.setdefault((trial["case"], trial["variant"]), []).append(trial)
    medians = {}
    for key, group in groups.items():
        results = [trial["result"] for trial in group if trial["status"] == "ok"]
        if results:
            medians[key] = {}
            for field in fields:
                samples = [result[field] for result in results if result.get(field) is not None]
                if samples:
                    medians[key][field] = statistics.median(samples)
    rows = []
    for (case, name), group in groups.items():
        values = medians.get((case, name), {})
        current = values.get("presents_per_second")
        reference = medians.get((case, baseline), {}).get("presents_per_second")
        rows.append({
            "case": case, "variant": name,
            "passed": sum(trial["status"] == "ok" for trial in group), "trials": len(group),
            "baseline": baseline,
            **{field: values.get(field) for field in fields},
            "presents_delta_percent": 100 * (current / reference - 1) if current and reference else None,
        })
    write_csv(output / "comparison.csv", rows)


def run_suite(args, cases, variants, repeats, baseline):
    import benchmark_capture

    check_idle(args.binary)
    if not args.background:
        benchmark_capture.preflight()
    if any({"wait_text", "wait_manual", "wait_race_timer", "wait_menu", "select_course",
            "calibrate"} & stage.keys() for case in cases.values() for stage in case.get("boot", [])):
        require(shutil.which("tesseract"), "text checkpoints need Tesseract OCR")
    plan = {
        "cases": list(cases.values()), "variants": variants, "repeats": repeats, "baseline": baseline,
        "video_fps": args.video_fps, "overlay_layout": args.overlay_layout,
        "overlay_corner": args.overlay_corner, "binary": str(args.binary),
        "config": str(args.config) if args.config else None, "data_dir": str(args.data_dir),
        "background": args.background,
        "mods": str(args.load_dir) if args.load_dir else None,
        "cache": "cold per trial" if args.clear_shader_cache else "shared per game and variant within suite",
        "resolution": args.resolution,
    }
    args.output.mkdir(mode=0o700, parents=True, exist_ok=False)
    write_json(args.output / "suite.json", plan)
    trials = []
    with tempfile.TemporaryDirectory(prefix="eglantine-benchmark-", dir=args.scratch_dir) as temporary:
        suite_dir = Path(temporary)
        if args.config:
            args.config = Path(shutil.copyfile(args.config, suite_dir / "base.ini"))
        seed = suite_dir / "seed"
        for directory in ("keys", "nand", "sdmc"):
            source = args.data_dir / directory
            if source.is_dir():
                copy_tree(source, seed / directory)
        if args.load_dir:
            copy_tree(args.load_dir, seed / "load")
        for case in cases.values():
            if "save" in case:
                save = case["save"]
                target = Path(save["target"])
                if target.parts[2] == "0000000000000000":
                    root = seed / "nand/user/save"
                    title = f"{int(case['program_id'], 16) & ~0xFF:016X}"
                    newer = (root / "device" / title / "0").is_dir() or any(
                        path.is_dir() for path in (root / "account").glob(f"*/{title}/0"))
                    require(not newer, f"{case['id']}: a newer NAND save can shadow {target}; "
                            "use the active account or device path instead")
                snapshot = suite_dir / "snapshots" / case["id"]
                copy_tree(save["source"], snapshot)
                case["save"] = {**save, "source": str(snapshot)}
        names = list(variants)
        caches = {}
        for case in cases.values():
            for repetition in range(repeats):
                offset = repetition % len(names)
                for name in names[offset:] + names[:offset]:
                    cache = None
                    if not args.clear_shader_cache:
                        key = (case["program_id"].upper(), case["game"], name)
                        cache = caches.setdefault(key, suite_dir / "caches" / str(len(caches)))
                    out = args.output / case["id"] / name / f"{repetition + 1:02d}"
                    out.mkdir(parents=True)
                    trial = {"case": case["id"], "variant": name, "repeat": repetition + 1,
                             "directory": str(out.relative_to(args.output))}
                    print(f"{trial['directory']} …", flush=True)
                    if args.progress:
                        print(PROGRESS_PREFIX + json.dumps({"running": trial["directory"]}), flush=True)
                    try:
                        run_trial(args, benchmark_capture, seed, case, name, variants[name], out, trial, cache)
                        trial["status"] = "ok"
                    except (EmulatorError, OSError, RuntimeError, ValueError, subprocess.SubprocessError) as error:
                        trial.update(status="failed", error=str(error))
                        print(f"  failed: {error}", file=sys.stderr, flush=True)
                    except KeyboardInterrupt:
                        trial["status"] = "interrupted"
                        raise
                    finally:
                        if "status" in trial:
                            trials.append(trial)
                            write_json(out / "result.json", trial)
                            write_json(args.output / "trials.json", trials)
                            summarize(args.output, trials, baseline)
                            if args.progress:
                                print(PROGRESS_PREFIX + json.dumps({"status": trial["status"]}), flush=True)
    return int(any(trial["status"] != "ok" for trial in trials))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("manifest", type=Path)
    parser.add_argument("--games-dir", type=Path, help="base for relative game paths (default: manifest directory)")
    parser.add_argument("--data-dir", type=Path, help="source keys, NAND and SD card")
    parser.add_argument("--config", type=Path, help="base Qt or SDL INI; defaults to the installed INI if present")
    parser.add_argument("--load-dir", type=Path, help="opt in to a copied mods/load directory")
    parser.add_argument("--output", type=Path, help="new directory for videos, metrics and logs")
    parser.add_argument("--scratch-dir", type=Path, help="parent for temporary profiles")
    parser.add_argument("--binary", type=Path, default=ROOT / "build/bin/eden-cli")
    parser.add_argument("--case", action="append", help="select a case (repeatable)")
    parser.add_argument("--variant", action="append", help="select a variant (repeatable)")
    parser.add_argument("--repeats", type=int)
    parser.add_argument("--video-fps", type=int, default=30)
    parser.add_argument("--resolution", choices=RESOLUTIONS, help="override the internal render scale")
    parser.add_argument("--clear-shader-cache", action="store_true",
                        help="start every trial with an empty benchmark cache")
    parser.add_argument("--overlay-layout", default=OVERLAY_DEFAULT,
                        help="ordered comma-separated EGL PERF sections; prefix hidden sections with '-'")
    parser.add_argument("--overlay-corner", choices=OVERLAY_CORNERS, default="top-left")
    parser.add_argument("--background", action="store_true",
                        help="run hidden without window recording; metrics only, no video")
    parser.add_argument("--dry-run", action="store_true", help="validate and show the trial plan")
    parser.add_argument("--progress", action="store_true", help="emit trial progress events for the launcher")
    args = parser.parse_args()
    try:
        manifest = args.manifest.resolve()
        suite, cases, variants = load_suite(manifest, args.case, args.variant)
        args.course_names = sorted({stage["select_course"] for case in cases.values()
                                    for stage in case.get("boot", []) if "select_course" in stage}
                                   | {case["expected_scene"] for case in cases.values()
                                      if case.get("expected_scene")
                                      and any("calibrate" in stage
                                              for stage in case.get("boot", []))})
        if args.course_names:
            listed = suite.get("course_map")
            args.course_map = (source_path(manifest.parent, listed) if listed
                               else manifest.parent / "mkw-course-map.json")
        if args.background:
            require(not any("wait_manual" in stage
                            for case in cases.values() for stage in case.get("boot", [])),
                    "manual checkpoints need a visible game window; omit --background")
        repeats = args.repeats if args.repeats is not None else suite.get("repeats", 1)
        require(type(repeats) is int and 1 <= repeats <= 100, "repeats must be in 1..100")
        require(1 <= args.video_fps <= 60, "video-fps must be in 1..60")
        layout = args.overlay_layout.split(",")
        keys = [item.removeprefix("-") for item in layout]
        require(len(keys) == len(OVERLAY_SECTIONS) and set(keys) == OVERLAY_SECTIONS.keys(),
                "overlay-layout must list each section once: " + ", ".join(OVERLAY_SECTIONS))
        baseline = suite.get("baseline", next(iter(variants)))
        require(baseline in suite.get("variants", DEFAULT_VARIANTS), "unknown baseline variant")
        home = Path.home()
        data_home = Path(os.environ.get("XDG_DATA_HOME") or home / ".local/share")
        args.data_dir = (args.data_dir or data_home / "eglantine").resolve()
        for case in cases.values():
            game = source_path(args.games_dir or manifest.parent, case["game"])
            require(game.is_file() or game.is_dir(), f"missing game for {case['id']}: {game}")
            case["game"] = str(game)
            if "save" in case:
                snapshot = source_path(manifest.parent, case["save"]["source"])
                require(snapshot.is_dir(), f"missing snapshot for {case['id']}: {snapshot}")
                case["save"]["source"] = str(snapshot)
                if case["save"]["target"] == "auto":
                    nand = args.data_dir / "nand"
                    paths = title_save_paths(nand, case["program_id"])
                    require(len(paths) == 1, f"{case['id']}: found {len(paths)} matching NAND save "
                            "directories; start the game and create a local save if none exist, "
                            "or set save.target to the active NAND-relative path if ambiguous")
                    case["save"]["target"] = paths[0].relative_to(nand).as_posix()
        for case in cases.values():
            print(f"{case['id']}: {case['game']} — {', '.join(variants)} × {repeats}", flush=True)
        if args.dry_run:
            return 0
        require(args.output, "--output is required")
        args.output = args.output.resolve()
        args.binary = args.binary.resolve()
        require(args.binary.is_file() and os.access(args.binary, os.X_OK), f"missing executable: {args.binary}")
        config_home = Path(os.environ.get("XDG_CONFIG_HOME") or home / ".config")
        for name in ("keys", "nand"):
            require((args.data_dir / name).is_dir(), f"missing {name} directory in {args.data_dir}")
        if not args.config:
            args.config = next((path for filename in ("qt-config.ini", "sdl2-config.ini")
                                if (path := config_home / "eglantine" / filename).is_file()), None)
        require(not args.config or args.config.is_file(), f"missing INI: {args.config}")
        require(not args.load_dir or args.load_dir.is_dir(), f"missing load directory: {args.load_dir}")
        if args.scratch_dir:
            args.scratch_dir = args.scratch_dir.resolve(strict=True)
            require(args.scratch_dir.is_dir(), "--scratch-dir must be a directory")
        lock_path = Path(os.environ.get("XDG_RUNTIME_DIR") or tempfile.gettempdir())
        with (lock_path / f"eglantine-benchmark-{os.getuid()}.lock").open("a") as lock:
            try:
                fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except BlockingIOError as error:
                raise RuntimeError("another benchmark suite is already running") from error
            return run_suite(args, cases, variants, repeats, baseline)
    except KeyboardInterrupt:
        print("benchmark interrupted", file=sys.stderr)
        return 130
    except (OSError, RuntimeError, subprocess.SubprocessError, ValueError, TypeError, KeyError,
            configparser.Error) as error:
        print(f"benchmark: {error}", file=sys.stderr)
        return 1


def interrupted(_signum, _frame):
    raise KeyboardInterrupt


if __name__ == "__main__":
    signal.signal(signal.SIGTERM, interrupted)
    sys.exit(main())
