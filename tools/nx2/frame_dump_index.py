#!/usr/bin/env python3

# SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
# SPDX-License-Identifier: GPL-3.0-or-later
"""Builds index.html, a contact sheet for an EDEN_NX2_FRAME_DUMP directory.

Usage: py -I tools/nx2/frame_dump_index.py <dump dir>
"""
import html
import json
import sys
from pathlib import Path


def badges(entry):
    out = []
    if entry.get("skipped"):
        out.append(("skip", "skipped: " + entry["skipped"]))
    if any(entry.get("nan") or []) or any(entry.get("inf") or []):
        out.append(("bad", "NaN/Inf (magenta)"))
    lo, hi = entry.get("min"), entry.get("max")
    if lo and hi and lo == hi:
        out.append(("flat", "constant " + ",".join(f"{v:g}" if v is not None else "-" for v in lo)))
    if hi and any(v is not None and v > 1.0 for v in hi[:3]):
        out.append(("hdr", "max > 1"))
    return out


def fmt_list(values):
    if not values:
        return "-"
    return " ".join("-" if v is None else f"{v:.4g}" if isinstance(v, float) else str(v) for v in values)


def card(entry):
    kind = entry.get("kind", "?")
    if kind == "pass":
        title = f"pass {entry['pass']} rt{entry['slot']} · draws {entry['first_draw']}+{entry['draw_count']}"
    elif kind == "dispatch":
        title = f"dispatch {entry['dispatch']} img{entry['slot']} · after draw {entry['after_draws']}"
    elif kind == "sampled" and "dispatch" in entry:
        title = f"dispatch {entry['dispatch']} samples tic {entry['tic']} · after draw {entry['after_draws']}"
    elif kind == "sampled":
        title = f"pass {entry['pass']} samples tic {entry['tic']} (stage {entry['stage']}) · draw {entry['draw']}"
    elif kind == "present":
        title = f"present · after draw {entry.get('after_draws', '?')}"
        if entry.get("skipped"):
            title += " · raw not captured"
    else:
        title = f"{kind} · after draw {entry.get('after_draws', '?')}"
    png = entry.get("png")
    image = (f'<a href="{html.escape(png)}"><img loading="lazy" src="{html.escape(png)}"></a>'
             if png else '<div class="noimg">no preview</div>')
    rows = [
        ("format", f"{entry.get('format', '?')} {entry.get('width', '?')}x{entry.get('height', '?')}"
                   + (f"x{entry['depth']}" if entry.get("depth", 1) > 1 else "")
                   + f" L{entry.get('level', 0)}/{entry.get('layer', 0)}"
                   + (" rescaled" if entry.get("rescaled") else "")),
        ("gpu", entry.get("gpu_addr", "-")),
        ("shaders", " ".join(entry.get("shaders", [])) or "-"),
        ("keys", " ".join(key or "-" for key in entry.get("keys", [])) or "-"),
        ("min", fmt_list(entry.get("min"))),
        ("max", fmt_list(entry.get("max"))),
        ("mean", fmt_list(entry.get("mean"))),
    ]
    if entry.get("crop"):
        crop = entry["crop"]
        rows.append(("crop", f"{crop.get('width', '?')}x{crop.get('height', '?')}"
                             f"+{crop.get('x', 0)},{crop.get('y', 0)}"))
    if entry.get("presentation_png"):
        rows.append(("window", entry["presentation_png"]))
    if any(entry.get("nan") or []) or any(entry.get("inf") or []):
        rows.append(("nan/inf", f"{fmt_list(entry.get('nan'))} / {fmt_list(entry.get('inf'))}"))
    table = "".join(f"<tr><th>{k}</th><td>{html.escape(str(v))}</td></tr>" for k, v in rows)
    tags = "".join(f'<span class="b {c}">{html.escape(t)}</span>' for c, t in badges(entry))
    name = str(entry.get("name", ""))
    return (f'<div class="card {html.escape(str(kind))}" id="{html.escape(name)}"><div class="t">{html.escape(title)}</div>'
            f"{tags}{image}<table>{table}</table><div class=\"n\">{html.escape(name)}</div></div>")


def census_row(entry):
    if entry.get("kind") == "pipeline":
        hashes = " ".join(f"{stage}:{value}" for stage, value in (entry.get("hashes") or {}).items())
        return [entry.get("index", "-"), hashes or "-", entry.get("draws", "-"),
                entry.get("elements", "-"), entry.get("mode", "-"), entry.get("skipped", "-")]
    return [entry.get("hash", "-"), entry.get("count", "-"), entry.get("groups", "-"),
            entry.get("indirect", "-"), entry.get("skipped", "-")]


def census_tables(census):
    out = []
    for kind, head in (("pipeline", ["#", "stage hashes", "draws", "elements", "mode", "skipped"]),
                       ("dispatch", ["hash", "dispatches", "groups", "indirect", "skipped"])):
        rows = [census_row(e) for e in census if e.get("kind") == kind]
        if not rows:
            continue
        header = "".join(f"<th>{html.escape(h)}</th>" for h in head)
        body = "".join("<tr>" + "".join(f"<td>{html.escape(str(v))}</td>" for v in row) + "</tr>"
                       for row in rows)
        out.append(f"<h2>VTX-HLE {kind} census ({len(rows)})</h2>"
                   f'<table class="census"><tr>{header}</tr>{body}</table>')
    return "".join(out)


MAX_DETAIL_ROWS = 5000


def owner(entry):
    if "dispatch" in entry:
        return f"dispatch {entry['dispatch']} (after draw {entry.get('after_draws', '?')})"
    return f"pass {entry.get('pass', '?')} draw {entry.get('draw', '?')}"


def joined(values):
    return " ".join(str(v) if v else "-" for v in values or []) or "-"


def draw_counts(entry):
    if entry.get("mesh"):
        return f"mesh groups {entry.get('mesh_groups', '?')}"
    if entry.get("indexed"):
        return f"{entry.get('index_count', '?')} indices, base vertex {entry.get('base_vertex', 0)}"
    return f"{entry.get('vertex_count', '?')} vertices from {entry.get('vertex_first', 0)}"


def buffer_file(entry):
    if entry.get("skipped"):
        return "skipped: " + str(entry["skipped"])
    raw = entry.get("raw")
    return raw if raw else "-"


DETAIL_TABLES = (
    ("pipeline", "Pipelines (first draw of each)",
     ["owner", "shaders", "keys", "stages / build"],
     lambda e: [owner(e), joined(e.get("shaders")), joined(e.get("keys")),
                " ".join(e.get("stages") or []) or e.get("build", "-")]),
    ("draw_args", "Draw arguments",
     ["owner", "shaders", "keys", "topology", "counts", "instances", "indirect"],
     lambda e: [owner(e), joined(e.get("shaders")), joined(e.get("keys")), e.get("topology", "-"),
                draw_counts(e), e.get("instance_count", "-"),
                (f"{e['indirect']} words {e.get('indirect_words_guest', [])[:8]}"
                 if e.get("indirect") else "-")]),
    ("launch", "Dispatch launches",
     ["owner", "shaders", "keys", "grid", "block", "shared", "indirect"],
     lambda e: [owner(e), joined(e.get("shaders")), joined(e.get("keys")), e.get("grid", "-"),
                e.get("block", "-"), e.get("shared_memory", "-"),
                (f"{e['indirect']} {e.get('indirect_grid_guest', '')}" if e.get("indirect") else "-")]),
    ("buffer", "Buffers",
     ["owner", "type", "stage/index/slot", "gpu", "size / bound", "source", "file"],
     lambda e: [owner(e), e.get("type", "-"),
                "/".join(str(e[k]) for k in ("stage_name", "stage", "index", "slot") if k in e) or "-",
                e.get("gpu_addr", "-"), f"{e.get('size', '?')} / {e.get('bound_size', '?')}",
                e.get("source", "-") + (f" ({e['timing']})" if e.get("timing") else ""),
                buffer_file(e)]),
)


def is_detail(entry):
    kind = entry.get("kind")
    if kind == "pipeline":
        return "draw" in entry
    return kind in ("draw_args", "launch", "buffer")


def detail_tables(details):
    out = []
    for kind, title, head, row in DETAIL_TABLES:
        rows = [e for e in details if e.get("kind") == kind]
        if not rows:
            continue
        shown = rows[:MAX_DETAIL_ROWS]
        header = "".join(f"<th>{html.escape(h)}</th>" for h in head)
        body = "".join("<tr>" + "".join(f"<td>{html.escape(str(v))}</td>" for v in row(e)) + "</tr>"
                       for e in shown)
        more = (f"<p>{len(rows) - len(shown)} more rows in manifest.jsonl</p>"
                if len(rows) > len(shown) else "")
        out.append(f"<h2>{html.escape(title)} ({len(rows)})</h2>"
                   f'<table class="census"><tr>{header}</tr>{body}</table>{more}')
    return "".join(out)


def other_counts(others):
    if not others:
        return ""
    counts = {}
    for entry in others:
        kind = str(entry.get("kind", "?"))
        counts[kind] = counts.get(kind, 0) + 1
    listed = ", ".join(f"{html.escape(k)}: {v}" for k, v in sorted(counts.items()))
    return f"<p>Entries without an image (see manifest.jsonl): {listed}</p>"


def show(value, default="?"):
    return default if value is None else value


STYLE = """
body{font:12px system-ui,sans-serif;background:#1b1b1f;color:#ddd;margin:16px}
h1{font-size:16px}.grid{display:flex;flex-wrap:wrap;gap:10px}
.card{background:#26262c;border-left:4px solid #555;padding:6px;width:300px}
.card.pass{border-color:#4a8}.card.sampled{border-color:#86c}.card.dispatch{border-color:#a84}.card.present{border-color:#48c}
.t{font-weight:600;margin-bottom:4px}.n{color:#888;word-break:break-all;margin-top:4px}
img{max-width:300px;max-height:220px;display:block;background:repeating-conic-gradient(#333 0 25%,#2a2a2a 0 50%) 0 0/16px 16px}
.noimg{height:60px;display:flex;align-items:center;justify-content:center;color:#777;border:1px dashed #444}
table{border-collapse:collapse;width:100%}th{text-align:left;color:#999;padding-right:6px;vertical-align:top}
td{word-break:break-all}.b{display:inline-block;padding:1px 5px;margin:0 4px 4px 0;border-radius:3px;background:#444}
table.census{width:auto;margin-bottom:12px}table.census td,table.census th{padding:1px 8px}
h2{font-size:14px}.b.bad{background:#a0a}.b.flat{background:#666;color:#fff}.b.hdr{background:#a60}.b.skip{background:#733}
"""


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    root = Path(sys.argv[1])
    entries, census, details, others, header, summary = [], [], [], [], {}, {}
    for line in (root / "manifest.jsonl").read_text(encoding="utf-8").splitlines():
        if not line.strip():
            continue
        try:
            entry = json.loads(line)
        except json.JSONDecodeError:
            continue
        if not isinstance(entry, dict):
            continue
        kind = entry.get("kind")
        if kind == "frame":
            header = entry
        elif kind == "summary":
            summary = entry
        elif "name" in entry:
            entries.append(entry)
        elif is_detail(entry):
            details.append(entry)
        elif header.get("vtx_hle") and kind in ("pipeline", "dispatch"):
            census.append(entry)
        else:
            others.append(entry)
    vtx_hle = bool(header.get("vtx_hle") or summary.get("vtx_hle"))
    info = (f"frame {show(header.get('frame'))} at {show(header.get('seconds'))} s · "
            f"{show(summary.get('images'), len(entries))} images · {show(summary.get('passes'))} passes · "
            f"{show(summary.get('draws'))} draws · {show(summary.get('dispatches'))} dispatches · "
            f"{(summary.get('bytes') or 0) / 2**20:.1f} MiB"
            + (f" · {summary['buffers']} buffers" if summary.get("buffers") is not None else "")
            + (" · VTX-HLE" if vtx_hle else "")
            + (" · TRUNCATED at the size cap" if summary.get("truncated") else "")
            + (" · ABORTED" if summary.get("aborted") else "")
            + ("" if summary else " · no summary line: the capture did not finish"))
    presentation = ""
    if vtx_hle and header.get("image"):
        image = html.escape(header["image"])
        presentation = (f'<p>Window picture (tone-mapped, as presented): <a href="{image}">{image}</a></p>')
    page = (f"<!doctype html><meta charset=utf-8><title>Frame dump</title><style>{STYLE}</style>"
            f"<h1>Frame dump: {html.escape(info)}</h1>"
            "<p>Float targets are sRGB-encoded for display and clamped to [0,1]; magenta marks NaN/Inf pixels; "
            "alpha is not shown. Exact values are in the .raw.zst files (tightly packed rows).</p>"
            f"{presentation}"
            f'<div class="grid">{"".join(card(e) for e in entries)}</div>'
            f"{census_tables(census)}{detail_tables(details)}{other_counts(others)}")
    out = root / "index.html"
    out.write_text(page, encoding="utf-8")
    detail = f"{len(details)} detail entries, " if details else ""
    print(f"{out}: {len(entries)} images, {len(census)} census entries, {detail}"
          f"{len(others)} other entries")


if __name__ == "__main__":
    main()
