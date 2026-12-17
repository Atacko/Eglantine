#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
# SPDX-License-Identifier: GPL-3.0-or-later

import argparse
import bisect
import io
import json
import os
import subprocess
import sys
import tokenize
from dataclasses import dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BASELINE = ROOT / "tools" / "comment-lint-baseline.json"
SCAN_PATHS = ["src", "tools", "CMakeModules", "CMakeLists.txt"]

C_LIKE = {
    ".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx", ".inl", ".inc",
    ".m", ".mm", ".kt", ".kts", ".java", ".rs", ".glsl", ".comp", ".vert",
    ".frag", ".geom", ".tesc", ".tese", ".mesh", ".task", ".rgen", ".rint",
    ".rahit", ".rchit", ".rmiss", ".rcall",
}
PYTHON = {".py"}
SHELL = {".sh"}
CMAKE = {".cmake"}
PERL = {".pl", ".rb"}

LICENSE_MARKERS = (
    "SPDX-License-Identifier",
    "SPDX-FileCopyrightText",
    "Copyright",
    "This file is part of",
    "Licensed under",
    "under the terms of",
    "GNU General Public License",
)
DIRECTIVE_PREFIXES = (
    "clang-format ",
    "NOLINT",
    "shellcheck ",
    "noqa",
    "type: ignore",
    "pragma: ",
    "fallthrough",
    "pyright:",
    "mypy:",
    "prettier-ignore",
    "eslint-disable",
    "ts-ignore",
    "ts-expect-error",
)


@dataclass
class Comment:
    start_line: int
    start_col: int
    end_line: int
    end_col: int
    text: str


def is_exempt(text):
    for marker in LICENSE_MARKERS:
        if marker in text:
            return True
    stripped = text.lstrip()
    for prefix in ("//", "/*", "#"):
        if stripped.startswith(prefix):
            stripped = stripped[len(prefix):].lstrip()
    stripped = stripped.lstrip("*").lstrip()
    if stripped.startswith("!"):
        return True
    return any(stripped.startswith(prefix) for prefix in DIRECTIVE_PREFIXES)


class LineMap:
    def __init__(self, text):
        self.starts = [0]
        for index, char in enumerate(text):
            if char == "\n":
                self.starts.append(index + 1)
        self.length = len(text)

    def position(self, index):
        line = bisect.bisect_right(self.starts, index)
        return line, index - self.starts[line - 1]


def is_identifier(char):
    return char.isalnum() or char == "_"


def is_raw_string_start(text, index):
    if index + 1 >= len(text) or text[index] != "R" or text[index + 1] != '"':
        return False
    if index == 0:
        return True
    if not is_identifier(text[index - 1]):
        return True
    if text[index - 1] in ("L", "u", "U"):
        return index == 1 or not is_identifier(text[index - 2])
    if index >= 2 and text[index - 2:index] == "u8":
        return index == 2 or not is_identifier(text[index - 3])
    return False


def scan_c_like(text):
    lines = LineMap(text)
    comments = []
    index = 0
    length = len(text)

    def add(start, end):
        start_line, start_col = lines.position(start)
        if end > lines.length:
            end = lines.length
        end_line, end_col = lines.position(end)
        comments.append(Comment(start_line, start_col, end_line, end_col, text[start:end]))

    while index < length:
        char = text[index]
        if char == "/" and index + 1 < length:
            nxt = text[index + 1]
            if nxt == "/":
                start = index
                index += 2
                while index < length and text[index] not in "\r\n":
                    index += 1
                add(start, index)
                continue
            if nxt == "*":
                start = index
                index += 2
                while index + 1 < length and not (text[index] == "*" and text[index + 1] == "/"):
                    index += 1
                index = min(index + 2, length)
                add(start, index)
                continue
        if is_raw_string_start(text, index):
            delimiter_start = index + 2
            paren = text.find("(", delimiter_start)
            if paren != -1:
                delimiter = text[delimiter_start:paren]
                terminator = ")" + delimiter + '"'
                end = text.find(terminator, paren + 1)
                index = length if end == -1 else end + len(terminator)
                continue
        if char == '"':
            if text.startswith('"""', index):
                end = text.find('"""', index + 3)
                index = length if end == -1 else end + 3
                continue
            index += 1
            while index < length:
                if text[index] == "\\":
                    index += 2
                elif text[index] == '"':
                    index += 1
                    break
                else:
                    index += 1
            continue
        if char == "'":
            previous = text[index - 1] if index > 0 else ""
            following = text[index + 1] if index + 1 < length else ""
            if previous.isalnum() and following.isalnum():
                index += 1
                continue
            index += 1
            while index < length:
                if text[index] == "\\":
                    index += 2
                elif text[index] == "'":
                    index += 1
                    break
                elif text[index] == "\n":
                    break
                else:
                    index += 1
            continue
        index += 1
    return comments


def scan_python(text):
    comments = []
    try:
        tokens = tokenize.generate_tokens(io.StringIO(text).readline)
        for token in tokens:
            if token.type == tokenize.COMMENT:
                start_line, start_col = token.start
                end_line, end_col = token.end
                comments.append(Comment(start_line, start_col, end_line, end_col, token.string))
    except (tokenize.TokenError, IndentationError):
        pass
    return comments


def scan_hash_like(text, word_start_only):
    comments = []
    for line_number, line in enumerate(text.splitlines(), 1):
        if line_number == 1 and line.startswith("#!"):
            continue
        index = 0
        length = len(line)
        quote = None
        while index < length:
            char = line[index]
            if quote:
                if char == "\\" and quote != "'":
                    index += 2
                    continue
                if char == quote:
                    quote = None
                index += 1
                continue
            if char in ("'", '"'):
                quote = char
                index += 1
                continue
            if char == "#":
                if word_start_only and index > 0 and not line[index - 1].isspace() and line[index - 1] not in ";|&(":
                    index += 1
                    continue
                comments.append(Comment(line_number, index, line_number, length, line[index:]))
                break
            index += 1
    return comments


def scan_cmake(text):
    comments = []
    lines = text.splitlines()
    index = 0
    while index < len(lines):
        line = lines[index]
        line_number = index + 1
        quote = False
        char_index = 0
        while char_index < len(line):
            char = line[char_index]
            if quote:
                if char == "\\":
                    char_index += 2
                    continue
                if char == '"':
                    quote = False
                char_index += 1
                continue
            if char == '"':
                quote = True
                char_index += 1
                continue
            if char == "#":
                if line.startswith("#[[", char_index):
                    end = "\n".join(lines[index:]).find("]]")
                    if end == -1:
                        comments.append(Comment(line_number, char_index, len(lines), len(lines[-1]), "\n".join(lines[index:])))
                        return comments
                    total = "\n".join(lines[index:])[:end + 2]
                    end_line = line_number + total.count("\n")
                    end_col = len(total.split("\n")[-1])
                    comments.append(Comment(line_number, char_index, end_line, end_col, total))
                    consumed = total.count("\n")
                    index += consumed
                    if consumed == 0:
                        char_index = end + 2
                    else:
                        break
                    continue
                comments.append(Comment(line_number, char_index, line_number, len(line), line[char_index:]))
                break
            char_index += 1
        index += 1
    return comments


def scan_file(path, text):
    suffix = path.suffix.lower()
    if suffix in C_LIKE:
        return scan_c_like(text)
    if suffix in PYTHON:
        return scan_python(text)
    if suffix in SHELL:
        return scan_hash_like(text, True)
    if suffix in PERL:
        return scan_hash_like(text, False)
    if suffix in CMAKE or path.name == "CMakeLists.txt":
        return scan_cmake(text)
    return []


def is_scanned(path):
    if path.name == "CMakeLists.txt":
        return path.parent == ROOT or str(path).startswith(str(ROOT / "src")) or str(path).startswith(str(ROOT / "tools")) or str(path).startswith(str(ROOT / "CMakeModules"))
    suffix = path.suffix.lower()
    return suffix in C_LIKE or suffix in PYTHON or suffix in SHELL or suffix in CMAKE or suffix in PERL


def candidate_files():
    command = ["git", "ls-files", "-z", "--cached", "--others", "--exclude-standard", "--", *SCAN_PATHS]
    result = subprocess.run(command, cwd=ROOT, capture_output=True, check=False)
    paths = []
    if result.returncode == 0:
        for raw in result.stdout.split(b"\0"):
            if not raw:
                continue
            relative = raw.decode("utf-8", "surrogateescape")
            path = ROOT / relative
            if path.is_file() and is_scanned(path):
                paths.append(path)
    else:
        for scan_path in SCAN_PATHS:
            target = ROOT / scan_path
            if target.is_file():
                if is_scanned(target):
                    paths.append(target)
            elif target.is_dir():
                for path in target.rglob("*"):
                    if path.is_file() and is_scanned(path):
                        paths.append(path)
    return sorted(set(paths))


def analyze_file(path):
    text = path.read_text(encoding="utf-8", errors="surrogateescape")
    comments = scan_file(path, text)
    active = []
    exempt_lines = set()
    for comment in comments:
        covered = range(comment.start_line, comment.end_line + 1)
        if is_exempt(comment.text):
            exempt_lines.update(covered)
        else:
            active.append(comment)
    comment_lines = set()
    for comment in active:
        comment_lines.update(range(comment.start_line, comment.end_line + 1))
    return text, active, comment_lines, exempt_lines


def collect_counts():
    counts = {}
    for path in candidate_files():
        _, _, comment_lines, _ = analyze_file(path)
        if comment_lines:
            counts[path.relative_to(ROOT).as_posix()] = len(comment_lines)
    return counts


def read_baseline(path=BASELINE):
    if not path.exists():
        return None
    data = json.loads(path.read_text(encoding="utf-8"))
    if isinstance(data, dict) and "counts" in data:
        return data["counts"]
    return data


def read_baseline_ref(ref):
    relative = BASELINE.relative_to(ROOT).as_posix()
    result = subprocess.run(["git", "show", f"{ref}:{relative}"], cwd=ROOT, capture_output=True, text=True, check=False)
    if result.returncode != 0:
        return None
    data = json.loads(result.stdout)
    if isinstance(data, dict) and "counts" in data:
        return data["counts"]
    return data


def write_baseline(counts):
    payload = {"version": 1, "counts": {key: counts[key] for key in sorted(counts)}}
    BASELINE.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")


def report_differences(current, baseline):
    violations = []
    stale = []
    for path in sorted(set(current) | set(baseline)):
        now = current.get(path, 0)
        allowed = baseline.get(path, 0)
        if now > allowed:
            violations.append((path, allowed, now))
        elif now < allowed:
            stale.append((path, allowed, now))
    return violations, stale


def print_violations(violations, label):
    print(f"{label}:", file=sys.stderr)
    for path, allowed, now in violations:
        print(f"  {path}: +{now - allowed} comment line(s) ({allowed} -> {now})", file=sys.stderr)


def print_stats():
    files = candidate_files()
    total_comment_lines = 0
    comment_only_lines = 0
    trailing_lines = 0
    exempt_lines = 0
    commented_files = 0
    by_area = {}
    for path in files:
        text, active, comment_lines, exempt = analyze_file(path)
        if not comment_lines and not exempt:
            continue
        lines = text.splitlines()
        intervals = {}
        for comment in active:
            for line_number in range(comment.start_line, comment.end_line + 1):
                start = comment.start_col if line_number == comment.start_line else 0
                end = comment.end_col if line_number == comment.end_line else len(lines[line_number - 1])
                intervals.setdefault(line_number, []).append((start, end))
        file_comment_only = 0
        file_trailing = 0
        for line_number, pieces in intervals.items():
            line = lines[line_number - 1]
            remaining = []
            cursor = 0
            for start, end in sorted(pieces):
                if start > cursor:
                    remaining.append(line[cursor:start])
                cursor = max(cursor, end)
            if cursor < len(line):
                remaining.append(line[cursor:])
            if "".join(remaining).strip():
                file_trailing += 1
            else:
                file_comment_only += 1
        total_comment_lines += len(comment_lines)
        comment_only_lines += file_comment_only
        trailing_lines += file_trailing
        exempt_lines += len(exempt)
        if comment_lines:
            commented_files += 1
        parts = path.relative_to(ROOT).parts
        area = "/".join(parts[:2]) if len(parts) > 2 else parts[0]
        by_area[area] = by_area.get(area, 0) + len(comment_lines)
    print(f"scanned files: {len(files)}")
    print(f"files with comments: {commented_files}")
    print(f"comment lines: {total_comment_lines}")
    print(f"comment-only lines: {comment_only_lines}")
    print(f"trailing comment lines: {trailing_lines}")
    print(f"exempt comment lines: {exempt_lines}")
    print("by area:")
    for area, count in sorted(by_area.items(), key=lambda item: (-item[1], item[0]))[:15]:
        print(f"  {count:6d} {area}")


def print_list():
    counts = collect_counts()
    for path, count in sorted(counts.items(), key=lambda item: (-item[1], item[0])):
        print(f"{count:6d} {path}")


def main():
    parser = argparse.ArgumentParser(description="Ban code comments with a per-file ratchet baseline.")
    parser.add_argument("--check", action="store_true", help="Fail if comments differ from the baseline or grew since --baseline-ref.")
    parser.add_argument("--update", action="store_true", help="Rewrite the ratchet baseline from the working tree.")
    parser.add_argument("--baseline-ref", help="Git ref whose baseline is the maximum allowed count per file.")
    parser.add_argument("--stats", action="store_true", help="Report comment line totals and an estimate of lines removed.")
    parser.add_argument("--list", action="store_true", help="List files with comment counts.")
    args = parser.parse_args()

    if args.stats:
        print_stats()
        return 0
    if args.list:
        print_list()
        return 0
    if args.update:
        counts = collect_counts()
        write_baseline(counts)
        print(f"wrote {BASELINE.relative_to(ROOT)} with {len(counts)} files")
        return 0

    current = collect_counts()
    baseline = read_baseline()
    if baseline is None:
        print(f"missing {BASELINE.relative_to(ROOT)}; run tools/comment-lint.py --update", file=sys.stderr)
        return 1
    violations, stale = report_differences(current, baseline)
    if violations:
        print_violations(violations, "new or increased comments")
    if stale:
        print("baseline records removed comments; run tools/comment-lint.py --update to ratchet it down:", file=sys.stderr)
        for path, allowed, now in stale:
            print(f"  {path}: {allowed} -> {now}", file=sys.stderr)
    if args.baseline_ref:
        base = read_baseline_ref(args.baseline_ref)
        if base is None:
            print(f"no baseline at {args.baseline_ref}; skipping historical ratchet check", file=sys.stderr)
        else:
            grew = []
            for path, now in current.items():
                allowed = base.get(path, 0)
                if now > allowed:
                    grew.append((path, allowed, now))
            if grew:
                print_violations(grew, f"comments above {args.baseline_ref}")
                return 1
    if violations or stale:
        return 1
    print("comment lint passed")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except BrokenPipeError:
        devnull = os.open(os.devnull, os.O_WRONLY)
        os.dup2(devnull, sys.stdout.fileno())
        sys.exit(0)
