#!/usr/bin/env python3

# SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-License-Identifier: GPL-3.0-or-later
"""MCP server (stdio) for Eglantine's in-process debug server (docs/nx2/debug-mcp.md).

Run eglantine.exe or eden-cli.exe with EDEN_NX2_DEBUG_SERVER=127.0.0.1:6545, then register this
script as a stdio MCP server for the agent:  py -I tools/nx2/debug_mcp.py [--server 127.0.0.1:6545]
or run one request from a shell:
  py -I tools/nx2/debug_mcp.py --call '{"method":"screenshot","params":{}}' --out shot.png

Standard library only. Each tool call is forwarded as one JSON line to the emulator, which may
be restarted between calls: the adapter reconnects on demand.
"""

import argparse
import base64
import json
import os
import socket
import subprocess
import sys

PROTOCOL_VERSIONS = ("2025-06-18", "2025-03-26", "2024-11-05")
DEFAULT_SERVER = "127.0.0.1:6545"
HERE = os.path.dirname(os.path.abspath(__file__))

BUTTONS = ["A", "B", "X", "Y", "L", "R", "ZL", "ZR", "Plus", "Minus", "Up", "Down", "Left", "Right",
           "StickL", "StickR"]
STICK = {"type": "array", "items": {"type": "number", "minimum": -1, "maximum": 1},
         "minItems": 2, "maxItems": 2, "description": "[x, y], up is +y"}

TOOLS = [
    {
        "name": "status",
        "description": "Game title, program id, build, renderer, paused state, 'presents' (guest "
                       "presents since the game booted: nx2:vi2 presents on the emulated GPU, "
                       "successful NVN window presents on VTX-HLE; not frames the window showed) "
                       "and fps over fps_window_ms from that counter, dump directory, live log "
                       "filter and the shader hashes rejected at runtime. 'vtx_hle': the game "
                       "booted on VTX-HLE (replay context created or NVN hooks running); "
                       "'vtx_hle_hooks': the NVN hooks are running; 'graphics_path': where "
                       "capture_frame and read_gpu_memory go now (vtx_hle, emulated or none).",
        "inputSchema": {
            "type": "object",
            "properties": {"fps_window_ms": {"type": "integer", "minimum": 0, "maximum": 5000}},
        },
    },
    {
        "name": "screenshot",
        "description": "PNG of the next presented frame (16:9, default 720 lines), also while the "
                       "window is hidden or minimized. The emulated GPU renders the guest layers "
                       "with the window's scaling filter; VTX-HLE reads back the presented "
                       "picture. Fails when no frame is presented within timeout_s (paused or "
                       "loading; the request is then withdrawn) or when the renderer reports "
                       "that the readback failed.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "height": {"type": "integer", "minimum": 144, "maximum": 2160},
                "save": {"type": "boolean", "description": "Also write it into the dump directory."},
                "inline": {"type": "boolean",
                           "description": "Return the image (default true); false with save "
                                          "returns only the path."},
                "timeout_s": {"type": "integer", "minimum": 1, "maximum": 30},
            },
        },
    },
    {
        "name": "log_tail",
        "description": "Log lines kept in memory since the game booted. Without 'after', the newest "
                       "'limit' lines; with 'after' (the 'next' of an earlier call), the lines "
                       "logged since, oldest first. 'contains' keeps lines with that substring.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "after": {"type": "integer", "minimum": 0},
                "limit": {"type": "integer", "minimum": 1, "maximum": 5000},
                "contains": {"type": "string"},
            },
        },
    },
    {
        "name": "log_filter",
        "description": "Replaces the live log filter, e.g. '*:Info HW.GPU:Debug Shader:Debug'. "
                       "Returns the previous one. Lines filtered out are never logged.",
        "inputSchema": {
            "type": "object",
            "properties": {"filter": {"type": "string"}},
            "required": ["filter"],
        },
    },
    {
        "name": "capture_frame",
        "description": "EDEN_NX2_FRAME_DUMP for the next frame, now: every pass colour target, "
                       "dispatch storage image and the present source as PNG and .raw.zst, plus "
                       "manifest.jsonl. 'sampled' also reads back every sampled texture with its "
                       "sampler state; 'buffers' records every draw's and dispatch's uniform and "
                       "storage buffers (kind: buffer, buffer_<hash>.bin.zst) and dispatch group "
                       "counts (kind: launch). 'sampled_max_mib' lists larger sampled "
                       "textures (skipped: size) without reading them back, so the capture "
                       "stays under the 2 GiB cap. 'sampled_tics' filters sampled captures and "
                       "includes raw host BC mip levels and array layers for the listed descriptors. Returns "
                       "the directory, summary, entry counts and the first manifest entries. "
                       "'index' builds index.html with frame_dump_index.py. On VTX-HLE it saves "
                       "present.png (the window picture at guest crop size, tone-mapped), a "
                       "'present' entry with the guest image before upscaling, filtering and "
                       "tone mapping, every render-target group's colour, depth and stencil "
                       "targets (kind: pass) and compute storage images (kind: dispatch with a "
                       "name) as .raw.zst and PNG with min/max/mean (or 'skipped' with the "
                       "reason), and the frame's draw census as pipeline and unnamed dispatch "
                       "entries. 'sampled' reads back the bound level and layer of each sampled "
                       "texture (BC blocks with host_format and a decoded PNG); 'sampled_tics' "
                       "takes NVN texture IDs (handle bits 0-19) there and 'sampled_max_mib' "
                       "works as on the emulated GPU. Every VkPipeline's first draw is a pipeline "
                       "entry with a 'draw', NVN stage hashes ('shaders') and native program "
                       "keys ('keys'). 'buffers' adds draw_args per draw (NVN mode, counts, "
                       "instances, index and indirect arguments, attributes, streams) and "
                       "launch per dispatch (grid, block, shared memory, push constants), and "
                       "buffer entries with the bytes of each bound uniform, storage, vertex, "
                       "index and indirect range, copied from the buffer the GPU reads "
                       "('source': imported, mirror, shadow, uniform_snapshot, arena_copy, "
                       "staged, ...); draw buffers are copied at render pass end "
                       "('timing'). 'index' works on both paths.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "sampled": {"type": "boolean"},
                "buffers": {"type": "boolean"},
                "sampled_max_mib": {"type": "integer", "minimum": 0, "maximum": 65536},
                "sampled_tics": {"type": "array", "items": {"type": "integer", "minimum": 0}},
                "timeout_s": {"type": "integer", "minimum": 1, "maximum": 600},
                "manifest_lines": {"type": "integer", "minimum": 0, "maximum": 5000},
                "index": {"type": "boolean"},
            },
        },
    },
    {
        "name": "capture_image",
        "description": "One PNG of a capture made in this session, by entry name (the manifest "
                       "'name', without extension), e.g. '0042_pass007_d120-180_rt0'.",
        "inputSchema": {
            "type": "object",
            "properties": {"directory": {"type": "string"}, "name": {"type": "string"}},
            "required": ["directory", "name"],
        },
    },
    {
        "name": "reject_shaders",
        "description": "EDEN_NX2_REJECT_HASH at runtime: rejects (or with reject=false restores) "
                       "native programs by native program key (shader dump names) or shader hash "
                       "(frame dump 'shaders'); their cached pipelines are dropped at the next "
                       "frame end. With no hashes, lists the rejected ones. Emulated GPU path "
                       "only: under VTX-HLE it changes nothing and says so; use nvn_draw_skip.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "hashes": {"type": "array", "items": {"type": "string"}},
                "reject": {"type": "boolean"},
                "timeout_s": {"type": "integer", "minimum": 0, "maximum": 60},
            },
        },
    },
    {
        "name": "astc_fusion",
        "description": "Query or switch ASTC-to-BC fusion in the emulated Vulkan GPU. Changes "
                       "apply at a frame boundary and mark eligible cached textures for "
                       "re-transcoding on next use. Omit 'enable' to query. Every answer has "
                       "supported, enabled (null when unknown), requested, applied, queued, "
                       "marked_for_refresh and graphics_path; 'note' says why nothing applied "
                       "(not Vulkan, VTX-HLE active, no frame within timeout_s so it stays "
                       "queued, or no GPU support).",
        "inputSchema": {
            "type": "object",
            "properties": {
                "enable": {"type": "boolean"},
                "timeout_s": {"type": "integer", "minimum": 1, "maximum": 60},
            },
        },
    },
    {
        "name": "sample",
        "description": "Sampling profiler: pauses the named host threads about 1000 times a second "
                       "for the given seconds and returns where they were (self, self <- caller, "
                       "inclusive counts per function). Also writes the report and its folded "
                       "stacks to the dump directory ('file'). 'report' is cut to max_chars "
                       "(default 60000; 'truncated' and 'report_chars' say so). Windows only: "
                       "elsewhere it fails.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "threads": {"type": "string",
                            "description": "Comma separated thread names; default GPU,GPUBack "
                                           "on the emulated GPU, NvnReplay,NvnComplete,NvnEncode "
                                           "on VTX-HLE"},
                "seconds": {"type": "number", "minimum": 1, "maximum": 60},
                "max_chars": {"type": "integer", "minimum": 0, "maximum": 4000000},
            },
        },
    },
    {
        "name": "read_memory",
        "description": "Reads up to 64 KiB of the game's guest virtual memory, read only and "
                       "while it runs. 'as' formats it: hex (default), u32, u64 (hex strings) or "
                       "f32. An unmapped page fails with the first unmapped address. Addresses "
                       "are hex strings ('0x8012345000') or numbers.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "address": {"type": ["string", "integer"]},
                "size": {"type": "integer", "minimum": 1, "maximum": 65536},
                "as": {"type": "string", "enum": ["hex", "u32", "u64", "f32"]},
            },
            "required": ["address", "size"],
        },
    },
    {
        "name": "search_memory",
        "description": "Finds a byte pattern (hex pairs in memory order: little endian, so 1.0f "
                       "is '0000803f') in the mapped guest memory of the heap region (default) or "
                       "the whole address space, optionally narrowed by start and end. Returns up "
                       "to max_hits (at most 256) addresses; it stops after budget_ms and then "
                       "returns 'next', the start for the following call.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "pattern": {"type": "string"},
                "start": {"type": ["string", "integer"]},
                "end": {"type": ["string", "integer"]},
                "max_hits": {"type": "integer", "minimum": 1, "maximum": 256},
                "regions": {"type": "string", "enum": ["heap", "all"]},
                "budget_ms": {"type": "integer", "minimum": 1, "maximum": 10000},
            },
            "required": ["pattern"],
        },
    },
    {
        "name": "write_memory",
        "description": "For experiments only: writes 1 to 4096 bytes of the game's guest memory "
                       "and returns what was there before. Refused unless the emulator was "
                       "started with EDEN_NX2_DEBUG_WRITE=1 (status shows write_memory). Give "
                       "'hex' (byte pairs in memory order) or 'f32' (floats, little endian). "
                       "Restore the 'before' bytes when done.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "address": {"type": ["string", "integer"]},
                "hex": {"type": "string"},
                "f32": {"type": "array", "items": {"type": "number"}},
            },
            "required": ["address"],
        },
    },
    {
        "name": "read_gpu_memory",
        "description": "Reads up to 64 KiB of GPU virtual memory (e.g. query report and semaphore "
                       "buffers the game reads back) at the next frame end. On the emulated GPU "
                       "GPU-modified buffer, texture and query data in the range is written back "
                       "first, as for a guest CPU read; tries the bound channel's address space "
                       "first; 'as' as for read_memory. On VTX-HLE it resolves the NVN address "
                       "through the memory pools (virtual pools through their mappings, split at "
                       "mapping boundaries) and reads the guest memory behind them at the next "
                       "present; GPU writes not yet written back are not visible. Errors say "
                       "whether an address is outside every pool or an unmapped page of a "
                       "virtual pool.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "gpu_address": {"type": ["string", "integer"]},
                "size": {"type": "integer", "minimum": 1, "maximum": 65536},
                "as": {"type": "string", "enum": ["hex", "u32", "u64", "f32"]},
                "timeout_s": {"type": "integer", "minimum": 1, "maximum": 60},
            },
            "required": ["gpu_address", "size"],
        },
    },
    {
        "name": "input",
        "description": "Holds buttons and sticks on player 1 (or the handheld controller) for "
                       "'frames' presented frames from the next present on, then releases; returns "
                       "when done. Buttons are added to the owner's; a given stick replaces the "
                       "owner's. Fails and releases when frames stop (paused or loading) for "
                       "timeout_s (default frames / 20 + 10).",
        "inputSchema": {
            "type": "object",
            "properties": {**{
                "buttons": {"type": "array", "items": {"type": "string", "enum": BUTTONS}},
                "left_stick": STICK,
                "right_stick": STICK,
                "frames": {"type": "integer", "minimum": 1, "maximum": 36000},
            },
                           "timeout_s": {"type": "integer", "minimum": 1, "maximum": 900}},
            "required": ["frames"],
        },
    },
    {
        "name": "input_sequence",
        "description": "Runs input steps back to back, each for exactly its 'frames' presented "
                       "frames, so a camera pan or walk replays identically for an A/B test. A "
                       "step without buttons or sticks leaves the owner's input alone. At most "
                       "1000 steps and 36000 frames.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "steps": {"type": "array", "minItems": 1, "maxItems": 1000,
                          "items": {"type": "object", "properties": {
                "buttons": {"type": "array", "items": {"type": "string", "enum": BUTTONS}},
                "left_stick": STICK,
                "right_stick": STICK,
                "frames": {"type": "integer", "minimum": 1, "maximum": 36000},
            },
                                    "required": ["frames"]}},
                "timeout_s": {"type": "integer", "minimum": 1, "maximum": 900},
            },
            "required": ["steps"],
        },
    },
    {
        "name": "nvn_draws",
        "description": "VTX-HLE only. Distinct pipelines of the last recorded present: stage hashes "
                       "(vertex/fragment/task/mesh/..., the 16-hex-digit keys of shader dumps and "
                       "EDEN_NX2_NVN_ONLY_VS; 'hash' takes 1 to 16 hex digits), draw count, summed vertex/index count, primitive "
                       "mode, indexed/indirect/mesh, and for the first draw its vertex streams "
                       "(guest address, pool and offset, staged copy) and index range. Most draws "
                       "first, 'limit' rows (default 40); 'hash' keeps rows having that hash. Also "
                       "'dispatches': one row per compute program hash (the hash the gpuprof "
                       "report prints) with count, groups (summed x*y*z of the direct ones), "
                       "indirect (indirect dispatches) and skipped (dropped by nvn_draw_skip), "
                       "most dispatches first, same 'limit' and 'hash'. The first call arms the "
                       "census for 'arm_presents' presents (default 600) and waits up to 3 s for a "
                       "full frame.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "limit": {"type": "integer", "minimum": 1, "maximum": 2000},
                "hash": {"type": "string", "pattern": "^(0[xX])?[0-9a-fA-F]{1,16}$"},
                "arm_presents": {"type": "integer", "minimum": 1, "maximum": 100000},
            },
        },
    },
    {
        "name": "nvn_draw_skip",
        "description": "VTX-HLE only. Draws whose stage hashes (any stage) match the set are not "
                       "recorded, from the next draw on; no relaunch. 'action': get (default, "
                       "read only, refuses 'mode'), set (replaces the list; mode skip unless "
                       "given), add, remove (keep the current mode unless given), clear (also "
                       "resets mode to skip). 'hashes': stage hashes "
                       "as nvn_draws lists them. 'mode': skip (skip listed) or only (skip "
                       "every draw except those having a listed hash; an empty list in only mode "
                       "skips every draw). Compute dispatches whose compute hash (nvn_draws "
                       "'dispatches', gpuprof) is listed are skipped in both modes; only mode "
                       "never skips an unlisted dispatch. A skipped direct dispatch is recorded "
                       "with zero workgroups (its barriers stay), a skipped indirect one is not "
                       "recorded. 'first' and 'count' (set, add) narrow skip mode to the matching "
                       "draws numbered first..first+count-1 in each frame, counted from 0 (the "
                       "number nvn_draw_dump prints for each draw); without them every matching "
                       "draw is skipped. Returns the mode, set and range. Clear it when done; it "
                       "is also cleared when the game stops.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "action": {"type": "string", "enum": ["get", "set", "add", "remove", "clear"]},
                "hashes": {"type": "array", "items": {"type": "string", "pattern": "^(0[xX])?[0-9a-fA-F]{1,16}$"}, "maxItems": 256},
                "mode": {"type": "string", "enum": ["skip", "only"]},
                "first": {"type": "integer", "minimum": 0},
                "count": {"type": "integer", "minimum": 1},
            },
        },
    },
    {
        "name": "nvn_switches",
        "description": "VTX-HLE only. Turns replay caches and shortcuts off or on in the running "
                       "game, no relaunch; the replay applies a change at the start of its next "
                       "command list. 'action': get (default), set, clear (every switch back to "
                       "the value the game started with). 'switches' (set): an object of name: "
                       "true | false | null (null = startup value). Names: vtx_mirror (vertex and "
                       "index ranges from read-only VRAM mirrors, EDEN_NX2_TRY_VTX_MIRROR), vtxcov "
                       "(in-pass mirror binds, EDEN_NX2_TRY_VTXCOV; needs vtx_mirror), "
                       "vertex_stage, index_stage (per-pass device-local copies), "
                       "mirror_hash_always (mirror pool pages are hashed at every use instead of "
                       "trusted by the page tracker; switching it on drops the trust of every "
                       "page), tex_hash_always (textures hashed at every check), "
                       "condition_prefetch (render conditions computed ahead), relax_depth_equal (depth func "
                       "EQUAL tested as LESS_OR_EQUAL, dynamic depth state only), ubo_mirror "
                       "(uniform ranges of imported pools served from VRAM mirrors; off binds "
                       "guest memory directly), ubo_snapshot_all (every bound uniform range copied "
                       "at submit, also pages the CPU has not written lately), mkw_lazy_raw (Mario Kart "
                       "World keeps mirror pages trusted after raw-global writes into split pools; off "
                       "drops that trust as for other titles), storage_snapshot (read-only storage "
                       "bindings up to 1 MiB copied at submit like uniforms), submit_hashes "
                       "(hash every bound uniform, storage, vertex and indexed-draw range at submit "
                       "so draw dumps can report CHANGED since submit), sync_replay (guest submit "
                       "waits until the replay has recorded that submission and read its guest "
                       "buffers; does not wait for GPU completion or parked event waits, 5 s timeout), "
                       "storage_mirror (read-only storage buffers of imported pools bind guest memory "
                       "directly instead of their VRAM mirror; writes still mirror), state_cache (off: "
                       "no state elision and no per-slot descriptor buffer cache), sync_gpu (guest "
                       "present waits up to 100 ms for GPU completion of the last submitted work). "
                       "Returns per switch "
                       "the override and the value the replay uses, and 'applied'. Cleared when "
                       "the game stops.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "action": {"type": "string", "enum": ["get", "set", "clear"]},
                "switches": {"type": "object",
                             "additionalProperties": {"type": ["boolean", "null"]}},
            },
        },
    },
    {
        "name": "nvn_draw_dump",
        "description": "VTX-HLE only. Arms a dump of 'count' (default 1, max 512) recorded draws "
                       "from the start of the next frame having 'hash' in any stage, or dispatches of the compute program "
                       "'hash' (nvn_draws 'dispatches', gpuprof cs=), into one text file. A "
                       "dispatch section: group counts (indirect: the argument address and its "
                       "guest bytes), thread-group size, push constants. A draw section: vertex "
                       "input layout, each vertex stream's first 256 vertices (hex, and 32-bit "
                       "float attributes of the first 32), the index range's min/max. Both then "
                       "list every descriptor binding: constant buffers (cN = uniform slot N-3; c0 "
                       "driver bank of a dispatch and c1 program constants as built by the replay, "
                       "game buffers up to 4 KiB), storage buffers (first 256 bytes, written flag) "
                       "with guest address, size and where the GPU reads them (imported, mirror "
                       "pool, VRAM mirror, device shadow, uniform snapshot, private copy with "
                       "inline updates), as 16-byte rows of hex, f32 and u32 the CPU sees when the "
                       "call is recorded (bytes of a VRAM copy the GPU wrote are not read back); "
                       "with submit_hashes on it also prints submit-time and replay-time hashes for "
                       "each binding, marked SAME or CHANGED since submit, plus the replay lag; "
                       "textures and images (handle, texture, guest address, format, size, view "
                       "type, sampler); raw global table state. Written to the dump directory; "
                       "waits up to wait_ms (default 3000) and returns the path and how many "
                       "sections were written. Without 'hash': the state of the last dump.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "hash": {"type": "string", "pattern": "^(0[xX])?[0-9a-fA-F]{1,16}$"},
                "count": {"type": "integer", "minimum": 1, "maximum": 512},
                "wait_ms": {"type": "integer", "minimum": 0, "maximum": 10000},
            },
        },
    },
    {
        "name": "nvn_stats",
        "description": "VTX-HLE health in one call, from the log: the latest '[nvn] memory:', "
                       "'[nvn] status:' and 'replay stage' heartbeat lines, the latest 'gpuprof 10 "
                       "s window' report and the latest storage census (its first census_lines "
                       "lines, default 12, 'storage_census_total' lines in all), as raw log "
                       "lines, which may be seconds old. 'presents' is the live guest present "
                       "counter (as status), 'vtx_hle' whether the NVN hooks run, 'log_lines' "
                       "the lines searched.",
        "inputSchema": {
            "type": "object",
            "properties": {"census_lines": {"type": "integer", "minimum": 0, "maximum": 200}},
        },
    },
]

TOOL_NAMES = {tool["name"] for tool in TOOLS}

READ_ONLY = {"status", "log_tail", "read_memory", "search_memory", "read_gpu_memory", "nvn_stats",
             "nvn_draws"}


def retry_safe(method, params):
    """Whether sending the request twice cannot do anything twice."""
    if method in READ_ONLY:
        return True
    if method == "screenshot":
        return not params.get("save", False)
    if method in ("nvn_draw_skip", "nvn_switches"):
        return params.get("action", "get") == "get"
    if method == "nvn_draw_dump":
        return "hash" not in params
    if method == "reject_shaders":
        return not params.get("hashes")
    if method == "astc_fusion":
        return params.get("enable") is None
    return False


class EmulatorError(Exception):
    pass


class Emulator:
    """One JSON line per request to the debug server, reconnecting when the game restarted."""

    def __init__(self, address):
        host, _, port = address.rpartition(":")
        self.host = host.strip("[]") or "127.0.0.1"
        self.port = int(port)
        self.sock = None
        self.buffer = b""
        self.next_id = 1

    def close(self):
        if self.sock is not None:
            self.sock.close()
        self.sock = None
        self.buffer = b""

    def drop_if_closed(self):
        """Forgets a connection the emulator closed (it restarted) before a request is sent."""
        if self.sock is None:
            return
        try:
            self.sock.setblocking(False)
            try:
                peek = self.sock.recv(1, socket.MSG_PEEK)
            finally:
                self.sock.setblocking(True)
        except (BlockingIOError, InterruptedError):
            return
        except OSError:
            self.close()
            return
        if not peek:
            self.close()

    def call(self, method, params, timeout):
        for attempt in (0, 1):
            sent = False
            try:
                self.drop_if_closed()
                if self.sock is None:
                    self.sock = socket.create_connection((self.host, self.port), timeout=5)
                self.sock.settimeout(timeout)
                request_id = self.next_id
                self.next_id += 1
                line = json.dumps({"id": request_id, "method": method, "params": params})
                sent = True
                self.sock.sendall(line.encode() + b"\n")
                while b"\n" not in self.buffer:
                    chunk = self.sock.recv(1 << 20)
                    if not chunk:
                        raise ConnectionResetError("the emulator closed the connection")
                    self.buffer += chunk
                raw, _, self.buffer = self.buffer.partition(b"\n")
                response = json.loads(raw)
                break
            except (ConnectionRefusedError, socket.timeout) as error:
                self.close()
                if isinstance(error, socket.timeout):
                    raise EmulatorError(f"no answer within {timeout} s") from error
                raise EmulatorError(
                    f"nothing listens on {self.host}:{self.port}: start Eglantine with "
                    f"EDEN_NX2_DEBUG_SERVER={self.host}:{self.port} and boot a game") from error
            except OSError as error:
                self.close()
                if attempt == 1:
                    raise EmulatorError(str(error)) from error
                if sent and not retry_safe(method, params):
                    raise EmulatorError(
                        f"{error}; {method} was not sent again because it may have run already: "
                        "check its effect (status, log_tail) before calling it again") from error
        if "error" in response:
            raise EmulatorError(response["error"])
        return response.get("result")


def default_timeout(name, params):
    """The emulator's own timeout_s default, so the adapter waits at least as long."""
    if name == "capture_frame":
        return 120
    if name == "sample":
        return int(params.get("seconds", 10)) + 90
    if name in ("input", "input_sequence"):
        steps = params.get("steps", []) if name == "input_sequence" else [params]
        return sum(int(step.get("frames", 0)) for step in steps) // 20 + 10
    if name == "nvn_draw_dump":
        return int(params.get("wait_ms", 3000)) // 1000 + 5
    return 5


def text(value):
    return {"type": "text", "text": value if isinstance(value, str) else json.dumps(value, indent=1)}


class Adapter:
    def __init__(self, emulator):
        self.emulator = emulator
        self.captures = set()

    def run(self, name, arguments):
        """Runs one tool; returns its result and the PNG it produced, if any."""
        if name not in TOOL_NAMES:
            raise EmulatorError(f"unknown tool {name}")
        if name == "capture_image":
            return self.capture_image(arguments)
        params = dict(arguments)
        index = params.pop("index", False)
        timeout = max(int(params.get("timeout_s", default_timeout(name, params))), 1) + 30
        result = self.emulator.call(name, params, timeout)
        if name == "screenshot":
            png = result.pop("png_base64", None)
            return result, base64.b64decode(png) if png else None
        if name == "capture_frame":
            self.captures.add(os.path.realpath(result["directory"]))
            if index:
                result["index"] = self.build_index(result["directory"])
        return result, None

    def call_tool(self, name, arguments):
        result, png = self.run(name, arguments)
        content = [text(result)]
        if png is not None:
            content.insert(0, {"type": "image", "data": base64.b64encode(png).decode(),
                               "mimeType": "image/png"})
        return content

    def build_index(self, directory):
        script = os.path.join(HERE, "frame_dump_index.py")
        done = subprocess.run([sys.executable, "-I", script, directory], capture_output=True,
                              text=True, timeout=600)
        if done.returncode != 0:
            return f"frame_dump_index.py failed: {done.stderr.strip()[-2000:]}"
        return os.path.join(directory, "index.html")

    def capture_image(self, arguments):
        directory = os.path.realpath(arguments["directory"])
        if directory not in self.captures:
            raise EmulatorError("not a capture made in this session; run capture_frame first")
        path = os.path.realpath(os.path.join(directory, arguments["name"] + ".png"))
        if os.path.dirname(path) != directory or not os.path.isfile(path):
            raise EmulatorError(f"no image {arguments['name']}.png in {directory}")
        with open(path, "rb") as file:
            return {"path": path}, file.read()

    def handle(self, message):
        """Returns the response to one JSON-RPC message, or None for a notification."""
        method = message.get("method")
        if "id" not in message:
            return None
        reply = {"jsonrpc": "2.0", "id": message["id"]}
        params = message.get("params") or {}
        if method == "initialize":
            wanted = params.get("protocolVersion")
            reply["result"] = {
                "protocolVersion": wanted if wanted in PROTOCOL_VERSIONS else PROTOCOL_VERSIONS[0],
                "capabilities": {"tools": {}},
                "serverInfo": {"name": "eglantine-debug", "version": "1"},
            }
        elif method == "ping":
            reply["result"] = {}
        elif method == "tools/list":
            reply["result"] = {"tools": TOOLS}
        elif method == "tools/call":
            try:
                content = self.call_tool(params.get("name"), params.get("arguments") or {})
                reply["result"] = {"content": content, "isError": False}
            except (EmulatorError, KeyError, ValueError) as error:
                message_text = f"missing argument {error}" if isinstance(error, KeyError) else str(error)
                reply["result"] = {"content": [text(message_text)], "isError": True}
        else:
            reply["error"] = {"code": -32601, "message": f"method not found: {method}"}
        return reply


def serve(adapter, stdin, stdout):
    for line in stdin:
        if not line.strip():
            continue
        try:
            message = json.loads(line)
        except ValueError:
            response = {"jsonrpc": "2.0", "id": None,
                        "error": {"code": -32700, "message": "parse error"}}
        else:
            response = adapter.handle(message)
        if response is not None:
            stdout.write(json.dumps(response) + "\n")
            stdout.flush()


def call_once(adapter, request_text, out, stdout):
    """--call: one request, its JSON result on stdout, its PNG (if any) saved to `out`."""
    try:
        request = json.loads(request_text)
        result, png = adapter.run(request["method"], request.get("params") or {})
    except (EmulatorError, KeyError, ValueError, TypeError, AttributeError) as error:
        message = f"missing {error} in the request" if isinstance(error, KeyError) else str(error)
        stdout.write(json.dumps({"error": message}) + "\n")
        return 1
    if png is not None:
        if out:
            with open(out, "wb") as file:
                file.write(png)
            result["png"] = os.path.abspath(out).replace("\\", "/")
        else:
            result["png"] = "not saved: pass --out <path>"
    stdout.write(json.dumps(result, indent=1) + "\n")
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--server", default=os.environ.get("EDEN_NX2_DEBUG_SERVER", DEFAULT_SERVER),
                        help="host:port of EDEN_NX2_DEBUG_SERVER (default: that variable, else "
                             f"{DEFAULT_SERVER})")
    parser.add_argument("--call", metavar="JSON",
                        help='run one request and exit, e.g. \'{"method":"screenshot","params":{}}\'')
    parser.add_argument("--out", metavar="PNG", help="with --call: where to save the PNG")
    args = parser.parse_args()
    adapter = Adapter(Emulator(args.server))
    if args.call is not None:
        sys.exit(call_once(adapter, args.call, args.out, sys.stdout))
    serve(adapter, sys.stdin, sys.stdout)


if __name__ == "__main__":
    main()
