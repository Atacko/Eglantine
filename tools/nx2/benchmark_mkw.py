#!/usr/bin/env python3

# SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
# SPDX-License-Identifier: GPL-3.0-or-later

"""Mario Kart World course-map helpers shared by the benchmark runner and the calibrator.

The Time Trials course map is a free world map: the left stick moves a yellow
ring, and a white card above the ring names the course under it. Course screen
positions are calibrated once (mkw_courses.py) into
tools/nx2/benchmarks/mkw-course-map.json; selecting a course servos the ring to
the recorded position and verifies the card before confirming.
"""

import difflib
import json
import re
import subprocess
from pathlib import Path

# The map cursor ring is the only large cluster of saturated yellow pixels.
RING_MIN_RED = 235
RING_MIN_GREEN = 195
RING_MAX_BLUE = 70
# The card is a white panel; its name strip sits just above (sometimes beside) the ring.
CARD_OFFSETS = (
    (-100, -90, 100, -40),
    (-100, -150, 100, -95),
    (-100, -40, 100, 10),
    (12, -100, 210, -40),
    (-210, -100, -12, -40),
)


def normalize_label(text):
    return "".join(char for char in text.casefold() if char.isalnum())


def raw_rgb(png, width=320, height=180, flags="area"):
    result = subprocess.run(
        ["ffmpeg", "-v", "error", "-f", "image2pipe", "-i", "-", "-vf",
         f"scale={width}:{height}:flags={flags}", "-pix_fmt", "rgb24", "-f", "rawvideo",
         "-frames:v", "1", "-"],
        input=png, capture_output=True, check=True, timeout=5,
    )
    return result.stdout


def find_ring(png, width=640, height=360, scale=2, previous=None):
    """Center of the selection marker (four yellow brackets) in full-resolution coordinates."""
    data = raw_rgb(png, width, height, flags="neighbor")
    points = []
    for pixel in range(width * height):
        index = pixel * 3
        if (data[index] > RING_MIN_RED and data[index + 1] > RING_MIN_GREEN
                and data[index + 2] < RING_MAX_BLUE):
            points.append((pixel % width, pixel // width))
    if len(points) < 12:
        return None
    cells = {}
    for x, y in points:
        cells[(x // 16, y // 16)] = cells.get((x // 16, y // 16), 0) + 1
    (cx, cy), count = max(cells.items(), key=lambda item: item[1])
    if count < 4:
        return None
    origin = (cx * 16 + 8, cy * 16 + 8)
    near = [(x, y) for x, y in points
            if (x - origin[0]) ** 2 + (y - origin[1]) ** 2 <= 40 * 40]
    if len(near) < 12:
        return None
    mx = sum(x for x, _ in near) / len(near)
    my = sum(y for _, y in near) / len(near)
    return (mx * scale, my * scale, len(near))


def card_whiteness(png, ring):
    """Fraction of near-white pixels in the strip above the ring (card presence)."""
    x, y, _ = ring
    left, top, right, bottom = max(0, int(x) - 100), max(0, int(y) - 90), int(x) + 100, int(y) - 40
    width = max(1, (right - left) // 2)
    height = max(1, (bottom - top) // 2)
    result = subprocess.run(
        ["ffmpeg", "-v", "error", "-f", "image2pipe", "-i", "-", "-vf",
         f"crop={right - left}:{bottom - top}:{left}:{top},scale={width}:{height}:flags=neighbor",
         "-pix_fmt", "rgb24", "-f", "rawvideo", "-frames:v", "1", "-"],
        input=png, capture_output=True, check=True, timeout=5,
    )
    data = result.stdout
    white = sum(1 for index in range(0, len(data), 3)
                if data[index] > 200 and data[index + 1] > 200 and data[index + 2] > 200)
    return white / max(1, len(data) // 3)


def ocr(png, box, scale=6):
    left, top, right, bottom = (int(value) for value in box)
    width, height = right - left, bottom - top
    if width <= 0 or height <= 0:
        return ""
    result = subprocess.run(
        ["tesseract", "stdin", "stdout", "--psm", "7"], input=subprocess.run(
            ["ffmpeg", "-v", "error", "-f", "image2pipe", "-i", "-", "-vf",
             f"crop={width}:{height}:{left}:{top},scale={width * scale}:{height * scale},"
             "format=gray", "-frames:v", "1", "-f", "image2pipe", "-"],
            input=png, capture_output=True, check=True, timeout=5).stdout,
        capture_output=True, check=True, timeout=5)
    return " ".join(result.stdout.decode(errors="replace").split())


def find_card(png, width=320, height=180):
    """Bounding box of the course card's white name strip, in full-resolution coordinates."""
    data = raw_rgb(png, width, height, flags="neighbor")
    mask = bytearray(width * height)
    for pixel in range(width * height):
        index = pixel * 3
        if data[index] > 205 and data[index + 1] > 205 and data[index + 2] > 205:
            mask[pixel] = 1
    seen = bytearray(width * height)
    best = None
    for start in range(width * height):
        if not mask[start] or seen[start]:
            continue
        stack = [start]
        seen[start] = 1
        points = []
        while stack:
            pixel = stack.pop()
            points.append(pixel)
            x, y = pixel % width, pixel // width
            for nx, ny in ((x - 1, y), (x + 1, y), (x, y - 1), (x, y + 1)):
                if 0 <= nx < width and 0 <= ny < height:
                    neighbour = ny * width + nx
                    if mask[neighbour] and not seen[neighbour]:
                        seen[neighbour] = 1
                        stack.append(neighbour)
        if len(points) < 60:
            continue
        xs = [p % width for p in points]
        ys = [p // width for p in points]
        box_w, box_h = max(xs) - min(xs), max(ys) - min(ys)
        if not (20 <= box_w <= 80 and 4 <= box_h <= 22):
            continue
        if box_w / max(1, box_h) < 2.5:
            continue
        if len(points) / max(1, box_w * box_h) < 0.35:
            continue
        if best is None or len(points) > best[0]:
            best = (len(points), min(xs), min(ys), box_w, box_h)
    if best is None:
        return None
    _, x, y, box_w, box_h = best
    scale = 1280 // width
    return (x * scale, y * scale, (x + box_w) * scale, (y + box_h) * scale)


def read_card_name(png, names):
    """Course name read from the hovered card: yellow/white text on the map's white panel."""
    vf = ("lutrgb=r='if(gt(val,200),255,0)':g='if(gt(val,200),255,0)':"
          "b='if(gt(val,200),255,0)',format=gray")
    try:
        masked = subprocess.run(
            ["ffmpeg", "-v", "error", "-f", "image2pipe", "-i", "-", "-vf", vf,
             "-frames:v", "1", "-f", "image2pipe", "-"],
            input=png, capture_output=True, check=True, timeout=5).stdout
        result = subprocess.run(["tesseract", "stdin", "stdout", "--psm", "11"],
                                input=masked, capture_output=True, timeout=5)
    except (subprocess.SubprocessError, OSError):
        return None
    wanted = [normalize_label(name) for name in names]
    best = None
    for line in result.stdout.decode(errors="replace").splitlines():
        normalized = normalize_label(line)
        if len(normalized) < 6:
            continue
        match = difflib.get_close_matches(normalized, wanted, n=1, cutoff=0.55)
        if not match:
            continue
        ratio = difflib.SequenceMatcher(None, normalized, match[0]).ratio()
        if best is None or ratio > best[0]:
            best = (ratio, match[0])
    if best is None:
        return None
    for name in names:
        if normalize_label(name) == best[1]:
            return name
    return None


def read_course(png, ring, names):
    """Closest calibrated course name the card under `ring` shows, or None."""
    if ring is None:
        return None
    x, y, _ = ring
    if card_whiteness(png, ring) < 0.35:
        return None
    for dx1, dy1, dx2, dy2 in CARD_OFFSETS:
        text = ocr(png, (x + dx1, y + dy1, x + dx2, y + dy2))
        if len(normalize_label(text)) < 3:
            continue
        match = difflib.get_close_matches(normalize_label(text),
                                          [normalize_label(name) for name in names],
                                          n=1, cutoff=0.6)
        if match:
            for name in names:
                if normalize_label(name) == match[0]:
                    return name
    return None


def stick(client, dx, dy, frames):
    client.call("input_sequence",
                {"steps": [{"frames": frames, "left_stick": [dx, dy]}], "timeout_s": 30}, 31)


def press(client, buttons, frames=6):
    client.call("input_sequence",
                {"steps": [{"frames": frames, "buttons": list(buttons)}], "timeout_s": 30}, 31)


def screenshot(client, height=720, attempts=160):
    """PNG of the presented frame, retrying while the game loads or presents slowly."""
    import base64
    import time
    from debug_mcp import EmulatorError
    for attempt in range(attempts):
        try:
            result = client.call("screenshot", {"height": height, "timeout_s": 3}, 4)
            return base64.b64decode(result["png_base64"])
        except EmulatorError:
            if attempt + 1 == attempts:
                raise
            time.sleep(0.5)


def move_until_edge(client, dx, dy, limit=80):
    """Hold the stick until the ring stops moving: the cursor is at that map edge."""
    last = None
    still = 0
    for _ in range(limit):
        stick(client, dx, dy, 6)
        ring = find_ring(screenshot(client))
        if ring is None:
            continue
        if last is not None and abs(ring[0] - last[0]) + abs(ring[1] - last[1]) < 6:
            still += 1
            if still >= 2:
                return ring
        else:
            still = 0
        last = ring
    return last


def ocean_margin(png):
    """Fraction of the screenshot border that is ocean blue: high when the map is zoomed out."""
    data = raw_rgb(png, 160, 90)
    width = height = None
    width, height = 160, 90
    blue = border = 0
    for y in range(height):
        for x in range(width):
            if 4 < x < width - 5 and 4 < y < height - 5:
                continue
            index = (y * width + x) * 3
            red, green, blue_pixel = data[index], data[index + 1], data[index + 2]
            border += 1
            blue += blue_pixel > 110 and blue_pixel > red + 30 and green > 60
    return blue / max(1, border)


def ensure_zoomed_out(client):
    for _ in range(2):
        if ocean_margin(screenshot(client)) >= 0.85:
            return True
        press(client, ["X"])
    return ocean_margin(screenshot(client)) >= 0.85


def normalize(client):
    """Zoom out and put the cursor in the map's top-left corner."""
    ensure_zoomed_out(client)
    move_until_edge(client, 0, -1)
    return move_until_edge(client, -1, 0)


def servo(client, target, tolerance=16, limit=60):
    """Drive the ring to target (full-resolution x, y) and return the last position."""
    ring = None
    for _ in range(limit):
        ring = find_ring(screenshot(client))
        if ring is None:
            continue
        dx, dy = target[0] - ring[0], target[1] - ring[1]
        if abs(dx) <= tolerance and abs(dy) <= tolerance:
            return ring
        sx = 0 if abs(dx) <= tolerance else (1 if dx > 0 else -1)
        sy = 0 if abs(dy) <= tolerance else (1 if dy > 0 else -1)
        frames = max(2, min(8, int(max(abs(dx), abs(dy)) / 45)))
        stick(client, sx, sy, frames)
    return ring


def hover_course(client, target, name, names, tolerance=16):
    """Servo to the target and confirm the card names the course, with a local search."""
    offsets = ((0, 0), (28, 0), (-28, 0), (0, 28), (0, -28), (44, 0), (-44, 0), (0, 44), (0, -44))
    for dx, dy in offsets:
        servo(client, (target[0] + dx, target[1] + dy), tolerance)
        png = screenshot(client)
        ring = find_ring(png)
        if ring is not None and read_course(png, ring, names) == name:
            return True
    return False


def probe(client, names, found, verbose=False):
    png = screenshot(client)
    ring = find_ring(png)
    if ring is None:
        return None
    name = read_course(png, ring, names)
    if name is not None and name not in found:
        found[name] = [round(ring[0] / 1280, 5), round(ring[1] / 720, 5)]
        print(f"  {name:32} {found[name]}", flush=True)
    elif verbose and name is None and card_whiteness(png, ring) > 0.35:
        print("  card without a matched name near", ring[:2], flush=True)
    return ring


def wait_for_presents(client, timeout=150):
    """Wait until the game is presenting; requesting a screenshot earlier wedges the hook."""
    import time
    from debug_mcp import EmulatorError
    end = time.monotonic() + timeout
    last = None
    while time.monotonic() < end:
        try:
            status = client.call("status", {}, 3)
        except EmulatorError:
            time.sleep(0.5)
            continue
        presents = int(status.get("presents", 0))
        if last is not None and presents > last:
            return presents
        last = presents
        time.sleep(0.5)
    return None


def wait_for_map(client, timeout=90):
    """Wait until the course map is up (the selection marker is visible)."""
    import time
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if find_ring(screenshot(client)) is not None:
            return True
        time.sleep(0.5)
    return False


def scan(client, names, step_frames=6, deadline=None):
    """Sweep the zoomed-out map and record every course name and position."""
    import time
    if not wait_for_map(client):
        return None
    if not ensure_zoomed_out(client):
        return None
    normalize(client)
    found = {}
    direction = 1
    rows = 0
    while deadline is None or time.monotonic() < deadline:
        rows += 1
        while deadline is None or time.monotonic() < deadline:
            ring = probe(client, names, found)
            stick(client, direction, 0, step_frames)
            following = find_ring(screenshot(client))
            if ring and following and abs(following[0] - ring[0]) < 5:
                break
        before = find_ring(screenshot(client))
        stick(client, 0, 1, 12)
        after = find_ring(screenshot(client))
        if before and after and abs(after[1] - before[1]) < 5:
            break
        direction = -direction
        print(f"  row {rows}: {len(found)} courses", flush=True)
    return found


def selected_menu_item(png, width=640, height=360):
    """Name of the highlighted menu entry: its dark banner holds yellow text."""
    data = raw_rgb(png, width, height, flags="neighbor")
    means = []
    for y in range(height):
        base = y * width * 3
        total = count = 0
        for x in range(70, 235, 2):
            index = base + x * 3
            total += 0.2126 * data[index] + 0.7152 * data[index + 1] + 0.0722 * data[index + 2]
            count += 1
        means.append(total / count)
    smooth = [sum(means[max(0, y - 4):y + 5]) / len(means[max(0, y - 4):y + 5])
              for y in range(height)]
    band = min(range(20, 340), key=lambda y: smooth[y])
    top, bottom = max(0, band - 45), min(height, band + 45)
    x0, x1 = 75, 250
    scale = 5
    mask_width, mask_height = (x1 - x0) * scale, (bottom - top) * scale
    pixels = bytearray(mask_width * mask_height)
    lit = 0
    for row in range(top, bottom):
        base = row * width * 3
        for col in range(x0, x1):
            index = base + col * 3
            red, green, blue = data[index], data[index + 1], data[index + 2]
            if red > 175 and green > 130 and blue < 170 and red - blue > 45:
                lit += 1
                for dy in range(scale):
                    line = ((row - top) * scale + dy) * mask_width + (col - x0) * scale
                    pixels[line:line + scale] = b"\xff" * scale
    if lit < 40:
        return None, band * 2
    import os
    import tempfile
    with tempfile.NamedTemporaryFile(suffix=".pgm", delete=False) as handle:
        handle.write(b"P5\n%d %d\n255\n" % (mask_width, mask_height))
        handle.write(bytes(pixels))
        path = handle.name
    try:
        result = subprocess.run(["tesseract", path, "stdout", "--psm", "7"],
                                capture_output=True, timeout=5)
        return " ".join(result.stdout.decode(errors="replace").split()), band * 2
    finally:
        os.unlink(path)


def menu_select(client, target, limit=24):
    """Move the highlight until the entry names target, flipping direction at a clamp."""
    wanted = normalize_label(target)

    def matches(name):
        normalized = normalize_label(name or "")
        return bool(normalized) and (wanted in normalized or
                                     difflib.SequenceMatcher(None, wanted, normalized).ratio() >= 0.6)

    direction = "Up"
    last_y = None
    same = 0
    for _ in range(limit):
        name, y = selected_menu_item(screenshot(client))
        if matches(name):
            return True
        # Row banners sit at fixed heights; use the position when OCR cannot read the row.
        known = {"singleplayer": 96, "timetrials": 364}
        if wanted in known and abs(y - known[wanted]) <= 10:
            return True
        if last_y is not None and abs(y - last_y) <= 6:
            same += 1
        else:
            same = 0
        last_y = y
        if same >= 2:
            direction = "Down" if direction == "Up" else "Up"
            same = 0
        print(f"menu_select {target!r}: saw {name!r} at {y}, press {direction}", flush=True)
        client.call("input_sequence", {"steps": [{"frames": 18, "buttons": [direction]}],
                                       "timeout_s": 30}, 31)
    return False


def stick_frames(client, dx, dy, frames):
    client.call("input_sequence", {"steps": [
        {"frames": frames, "left_stick": [dx, dy]},
        {"frames": 2, "left_stick": [0, 0]},
    ], "timeout_s": 30}, 31)


def grid_frames(milliseconds):
    # The map runs near 20 presented frames a second in the benchmark and the lab.
    return max(1, round(milliseconds * 20 / 1000))


def grid_select(client, table, name, attempts=14):
    """Replay the calibrated serpentine route to a course and verify its card."""
    entry = table["courses"].get(name)
    if entry is None:
        return False
    row, col, direction = entry
    grid = table.get("grid", {})
    cols = grid.get("cols", 35)
    step = grid_frames(grid.get("step_ms", 110))
    down = grid_frames(grid.get("down_ms", 100))
    if not ensure_zoomed_out(client):
        return False
    for _ in range(30):
        stick_frames(client, 0, -1, step)
    for _ in range(30):
        stick_frames(client, -1, 0, step)
    for r in range(row):
        row_direction = 1 if r % 2 == 0 else -1
        for _ in range(cols - 1):
            stick_frames(client, row_direction, 0, step)
        stick_frames(client, 0, 1, down)
    move = 1 if direction == "right" else -1
    for _ in range(col):
        stick_frames(client, move, 0, step)
    names = list(table["courses"].keys())
    for attempt in range(attempts):
        png = screenshot(client)
        if read_card_name(png, names) == name:
            return True
        # Nudge around the calibrated point when the replay fell one or two steps off.
        offsets = ((0, -1), (0, 1), (1, 0), (-1, 0), (1, -1), (-1, 1))
        dx, dy = offsets[attempt % len(offsets)]
        stick_frames(client, dx, dy, step)
    return False


def load_course_map(path):
    return json.loads(Path(path).read_text())


def save_course_map(path, data):
    Path(path).write_text(json.dumps(data, indent=2) + "\n")
