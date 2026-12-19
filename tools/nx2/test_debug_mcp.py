#!/usr/bin/env python3

# SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-License-Identifier: GPL-3.0-or-later

import base64
import io
import json
import os
import socket
import subprocess
import sys
import tempfile
import threading
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import debug_mcp  # noqa: E402

PNG_BYTES = b"\x89PNG fake"
PNG = base64.b64encode(PNG_BYTES).decode()


class FakeEmulator:
    """The debug server's wire protocol: one JSON request line, one JSON response line."""

    def __init__(self, capture_dir):
        self.listener = socket.socket()
        self.listener.bind(("127.0.0.1", 0))
        self.listener.listen()
        self.port = self.listener.getsockname()[1]
        self.capture_dir = capture_dir
        self.capture_extra = {}
        self.requests = []
        self.drop_next = 0
        threading.Thread(target=self.serve, daemon=True).start()

    def answer(self, request):
        method = request["method"]
        if method == "status":
            return {"result": {"title": "Test", "presents": 3}}
        if method == "screenshot":
            return {"result": {"width": 1280, "height": 720, "png_base64": PNG}}
        if method == "capture_frame":
            return {"result": {"directory": self.capture_dir, "entries_total": 1,
                               **self.capture_extra}}
        if method == "astc_fusion":
            return {"result": {"supported": True, "enabled": request["params"].get("enable", True),
                               "applied": True, "marked_for_refresh": 0}}
        if method == "read_memory":
            return {"result": {"address": request["params"]["address"], "hex": "0000803f"}}
        if method == "read_gpu_memory":
            return {"error": "GPU address 0x5000 is not mapped"}
        if method == "nvn_draw_skip":
            return {"result": {"mode": request["params"].get("mode", "skip"),
                               "hashes": request["params"].get("hashes", [])}}
        if method == "nvn_draw_dump":
            params = request["params"]
            return {"result": {"hash": params["hash"], "kind": "dispatch",
                               "count": params.get("count", 1),
                               "written": params.get("count", 1),
                               "path": "dumps/nvn-dispatch-dump-fd1176a6c7fe62ce-p7.txt"}}
        if method in ("input", "input_sequence"):
            return {"result": {"controller": "player1", "frames": 3}}
        if method == "write_memory":
            return {"error": "write_memory is off: start the emulator with "
                             "EDEN_NX2_DEBUG_WRITE=1 to allow it"}
        return {"error": f"unknown method \"{method}\""}

    def serve(self):
        while True:
            try:
                connection, _ = self.listener.accept()
            except OSError:
                return
            with connection, connection.makefile("rwb") as stream:
                for line in stream:
                    request = json.loads(line)
                    self.requests.append(request)
                    if self.drop_next > 0:
                        self.drop_next -= 1
                        break
                    response = {"id": request["id"], **self.answer(request)}
                    stream.write(json.dumps(response).encode() + b"\n")
                    stream.flush()

    def close(self):
        self.listener.close()


INDEX_SCRIPT = os.path.join(HERE, "frame_dump_index.py")

EMULATED_MANIFEST = [
    {"kind": "frame", "frame": 61, "seconds": 12.5},
    {"name": "0000_pass000_d0-4_rt0_A8B8G8R8_UNORM_64x32_10000", "kind": "pass", "pass": 0,
     "first_draw": 0, "draw_count": 4, "slot": 0, "format": "A8B8G8R8_UNORM", "width": 64,
     "height": 32, "depth": 1, "level": 0, "layer": 0, "gpu_addr": "0x10000",
     "raw": "0000_pass000.raw.zst", "png": "0000_pass000.png", "min": [0.0], "max": [1.0]},
    {"kind": "pipeline", "pass": 0, "draw": 0, "shaders": ["0123456789abcdef"],
     "handle": "0x1", "build": "cached"},
    {"kind": "draw_args", "pass": 0, "draw": 0, "topology": 4, "indexed": False},
    {"kind": "buffer", "pass": 0, "draw": 0, "hash": "00", "raw": "buffer_00.bin.zst"},
    {"name": "0001_present_A8B8G8R8_UNORM_64x32_10000", "kind": "present", "after_draws": 4,
     "format": "A8B8G8R8_UNORM", "width": 64, "height": 32, "gpu_addr": "0x10000",
     "raw": "0001_present.raw.zst", "png": None},
    {"kind": "summary", "images": 2, "passes": 1, "draws": 4, "dispatches": 0, "bytes": 4096,
     "truncated": False},
]

VTX_HLE_MANIFEST = [
    {"kind": "frame", "frame": 812, "seconds": 40.25, "vtx_hle": True, "image": "present.png",
     "width": 1280, "height": 720},
    {"name": "0000_present_A8B8G8R8_UNORM_1280x720_8000000", "kind": "present", "after_draws": 9,
     "format": "A8B8G8R8_UNORM", "width": 1280, "height": 720, "depth": 1, "level": 0,
     "layer": 0, "gpu_addr": "0x8000000", "rescaled": False, "depth_encoding": 0,
     "crop": {"x": 0, "y": 0, "width": 1280, "height": 720},
     "raw": "0000_present_A8B8G8R8_UNORM_1280x720_8000000.raw.zst",
     "png": "0000_present_A8B8G8R8_UNORM_1280x720_8000000.png", "preview": "raw",
     "presentation_png": "present.png", "min": [0, 0, 0, 1], "max": [1, 1, 1, 1]},
    {"kind": "pipeline", "index": 0, "hashes": {"vertex": "00000000000000aa",
                                                "fragment": "00000000000000bb"},
     "draws": 9, "elements": 27, "mode": 4, "indexed": False, "indirect": False, "mesh": False,
     "skipped": 0, "first_count": 3, "first_streams": []},
    {"kind": "dispatch", "hash": "00000000000000cc", "count": 2, "groups": 64,
     "indirect": False, "skipped": 0},
    {"kind": "mystery", "value": 1},
    {"kind": "summary", "vtx_hle": True, "images": 1, "bytes": 2048, "passes": None,
     "truncated": False, "census_present": 811, "draws": 9, "skipped_draws": 0,
     "pipelines": 1, "dispatches": 2, "skipped_dispatches": 0, "dispatch_programs": 1},
]


def write_manifest(directory, entries, tail=""):
    with open(os.path.join(directory, "manifest.jsonl"), "w", encoding="utf-8") as file:
        file.write("".join(json.dumps(entry) + "\n" for entry in entries) + tail)


class FrameDumpIndexTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()

    def tearDown(self):
        self.temp.cleanup()

    def index(self, entries, tail=""):
        write_manifest(self.temp.name, entries, tail)
        done = subprocess.run([sys.executable, "-I", INDEX_SCRIPT, self.temp.name],
                              capture_output=True, text=True, timeout=60)
        self.assertEqual(done.returncode, 0, done.stderr)
        with open(os.path.join(self.temp.name, "index.html"), encoding="utf-8") as file:
            return done.stdout, file.read()

    def test_emulated_manifest_skips_entries_without_images(self):
        stdout, page = self.index(EMULATED_MANIFEST)
        self.assertIn("2 images, 0 census entries, 3 detail entries, 0 other entries", stdout)
        self.assertIn("0000_pass000.png", page)
        self.assertIn("present · after draw 4", page)
        self.assertIn("Pipelines (first draw of each) (1)", page)
        self.assertIn("Draw arguments (1)", page)
        self.assertIn("Buffers (1)", page)
        self.assertIn("buffer_00.bin.zst", page)
        self.assertNotIn("VTX-HLE", page)

    def test_vtx_hle_manifest_shows_present_entry_and_census(self):
        stdout, page = self.index(VTX_HLE_MANIFEST)
        self.assertIn("1 images, 2 census entries, 1 other entries", stdout)
        self.assertIn("frame 812 at 40.25 s", page)
        self.assertIn("? passes", page)
        self.assertIn("VTX-HLE pipeline census (1)", page)
        self.assertIn("vertex:00000000000000aa", page)
        self.assertIn("VTX-HLE dispatch census (1)", page)
        self.assertIn("mystery: 1", page)
        self.assertIn("present.png", page)
        self.assertIn("1280x720+0,0", page)

    def test_vtx_hle_manifest_shows_pass_sampled_and_dispatch_images(self):
        images = [
            {"name": "0000_pass000_d0-9_rt0_A8B8G8R8_UNORM_64x64_9000000", "kind": "pass",
             "pass": 0, "first_draw": 0, "draw_count": 9, "slot": 0,
             "shaders": ["00000000000000aa"], "format": "A8B8G8R8_UNORM", "width": 64,
             "height": 64, "depth": 1, "level": 0, "layer": 0, "gpu_addr": "0x9000000",
             "rescaled": False, "depth_encoding": 0,
             "raw": "0000_pass000_d0-9_rt0_A8B8G8R8_UNORM_64x64_9000000.raw.zst",
             "png": "0000_pass000_d0-9_rt0_A8B8G8R8_UNORM_64x64_9000000.png"},
            {"name": "0001_pass000_tex00_s1_tic7_ASTC_2D_4X4_UNORM_64x64_a000000",
             "kind": "sampled", "pass": 0, "draw": 3, "stage": 1, "tic": 7, "index": 0,
             "slot": 2, "format": "ASTC_2D_4X4_UNORM", "host_format": "BC7_UNORM",
             "preview": "decoded", "width": 64, "height": 64, "gpu_addr": "0xa000000",
             "raw": "0001_pass000_tex00_s1_tic7_ASTC_2D_4X4_UNORM_64x64_a000000.raw.zst",
             "png": "0001_pass000_tex00_s1_tic7_ASTC_2D_4X4_UNORM_64x64_a000000.png"},
            {"name": "0002_dispatch0000_00000000000000cc_img0_R32_FLOAT_8x8_b000000",
             "kind": "dispatch", "dispatch": 0, "after_draws": 9, "slot": 0,
             "shaders": ["00000000000000cc"], "format": "R32_FLOAT", "width": 8, "height": 8,
             "gpu_addr": "0xb000000", "skipped": "readback"},
        ]
        manifest = VTX_HLE_MANIFEST[:1] + images + VTX_HLE_MANIFEST[1:]
        stdout, page = self.index(manifest)
        self.assertIn("4 images, 2 census entries, 1 other entries", stdout)
        self.assertIn("pass 0 rt0 · draws 0+9", page)
        self.assertIn("pass 0 samples tic 7 (stage 1) · draw 3", page)
        self.assertIn("dispatch 0 img0 · after draw 9", page)
        self.assertIn("VTX-HLE dispatch census (1)", page)

    def test_vtx_hle_manifest_tables_draws_launches_and_buffers(self):
        details = [
            {"kind": "pipeline", "pass": 0, "draw": 0, "shaders": ["00000000000000aa"],
             "keys": ["000000000000beef"], "stages": ["vertex"], "handle": "0x10", "mesh": False},
            {"kind": "draw_args", "pass": 0, "draw": 0, "shaders": ["00000000000000aa"],
             "keys": ["000000000000beef"], "topology": 4, "indexed": True, "index_count": 36,
             "base_vertex": 0, "instance_count": 2, "indirect": "0x7000",
             "indirect_words_guest": [36, 2, 0, 0, 0]},
            {"kind": "launch", "dispatch": 0, "after_draws": 1, "shaders": ["00000000000000cc"],
             "keys": [""], "grid": [4, 1, 1], "block": [64, 1, 1], "shared_memory": 0},
            {"kind": "buffer", "pass": 0, "draw": 0, "stage": 0, "stage_name": "vertex",
             "type": "uniform", "index": 0, "gpu_addr": "0x9000", "size": 256,
             "bound_size": 256, "source": "uniform_snapshot", "timing": "pass_end",
             "hash": "0000000000000001", "raw": "buffer_0000000000000001.bin.zst"},
            {"kind": "buffer", "pass": 0, "draw": 0, "type": "storage", "index": 1,
             "source": "dummy", "skipped": "unbound"},
        ]
        manifest = VTX_HLE_MANIFEST[:-1] + details + [
            dict(VTX_HLE_MANIFEST[-1], buffers=1, buffer_files=1)]
        stdout, page = self.index(manifest)
        self.assertIn("1 images, 2 census entries, 5 detail entries, 1 other entries", stdout)
        self.assertIn("VTX-HLE pipeline census (1)", page)
        self.assertIn("Pipelines (first draw of each) (1)", page)
        self.assertIn("000000000000beef", page)
        self.assertIn("36 indices, base vertex 0", page)
        self.assertIn("Dispatch launches (1)", page)
        self.assertIn("Buffers (2)", page)
        self.assertIn("uniform_snapshot (pass_end)", page)
        self.assertIn("skipped: unbound", page)
        self.assertIn("1 buffers", page)

    def test_unfinished_vtx_hle_manifest_without_summary(self):
        _, page = self.index(VTX_HLE_MANIFEST[:2], tail="{not json\n")
        self.assertIn("no summary line", page)


class AdapterTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.capture_dir = os.path.join(self.temp.name, "capture-1")
        os.mkdir(self.capture_dir)
        with open(os.path.join(self.capture_dir, "0001_present.png"), "wb") as file:
            file.write(b"\x89PNG present")
        self.fake = FakeEmulator(self.capture_dir)
        self.adapter = debug_mcp.Adapter(debug_mcp.Emulator(f"127.0.0.1:{self.fake.port}"))

    def tearDown(self):
        self.adapter.emulator.close()
        self.fake.close()
        self.temp.cleanup()

    def call(self, name, arguments=None):
        reply = self.adapter.handle({"jsonrpc": "2.0", "id": 1, "method": "tools/call",
                                     "params": {"name": name, "arguments": arguments or {}}})
        return reply["result"]

    def test_initialize_and_list(self):
        reply = self.adapter.handle({"jsonrpc": "2.0", "id": 0, "method": "initialize",
                                     "params": {"protocolVersion": "2025-03-26"}})
        self.assertEqual(reply["result"]["protocolVersion"], "2025-03-26")
        self.assertIn("tools", reply["result"]["capabilities"])
        newer = self.adapter.handle({"id": 0, "method": "initialize",
                                     "params": {"protocolVersion": "2099-01-01"}})
        self.assertEqual(newer["result"]["protocolVersion"], debug_mcp.PROTOCOL_VERSIONS[0])
        self.assertIsNone(self.adapter.handle({"method": "notifications/initialized"}))
        names = [tool["name"] for tool in self.adapter.handle({"id": 2, "method": "tools/list"})
                 ["result"]["tools"]]
        self.assertEqual(names, ["status", "screenshot", "log_tail", "log_filter", "capture_frame",
                                 "capture_image", "reject_shaders", "astc_fusion", "sample", "read_memory",
                                 "search_memory", "write_memory", "read_gpu_memory", "input",
                                 "input_sequence", "nvn_draws", "nvn_draw_skip", "nvn_switches",
                                 "nvn_draw_dump", "nvn_stats"])
        draws = next(tool for tool in debug_mcp.TOOLS if tool["name"] == "nvn_draws")
        self.assertEqual(draws["inputSchema"]["properties"]["limit"]["maximum"], 2000)
        self.assertEqual(self.adapter.handle({"id": 3, "method": "bogus"})["error"]["code"], -32601)

    def test_status_is_forwarded(self):
        result = self.call("status", {"fps_window_ms": 0})
        self.assertFalse(result["isError"])
        self.assertEqual(json.loads(result["content"][0]["text"])["title"], "Test")
        self.assertEqual(self.fake.requests[-1]["params"], {"fps_window_ms": 0})

    def test_astc_fusion_query_and_disable_are_forwarded(self):
        for params, enabled in (({}, True), ({"enable": False, "timeout_s": 3}, False)):
            result = self.call("astc_fusion", params)
            self.assertFalse(result["isError"])
            self.assertEqual(json.loads(result["content"][0]["text"])["enabled"], enabled)
            self.assertEqual(self.fake.requests[-1]["params"], params)

    def test_memory_reads_are_forwarded(self):
        arguments = {"address": "0x8000001000", "size": 4, "as": "hex"}
        result = self.call("read_memory", arguments)
        self.assertFalse(result["isError"])
        self.assertEqual(json.loads(result["content"][0]["text"])["hex"], "0000803f")
        self.assertEqual(self.fake.requests[-1]["params"], arguments)
        unmapped = self.call("read_gpu_memory", {"gpu_address": "0x5000", "size": 4})
        self.assertTrue(unmapped["isError"])
        self.assertIn("0x5000 is not mapped", unmapped["content"][0]["text"])

    def test_write_memory_is_forwarded_and_its_refusal_shown(self):
        arguments = {"address": "0x8000001000", "f32": [1.0]}
        result = self.call("write_memory", arguments)
        self.assertTrue(result["isError"])
        self.assertIn("EDEN_NX2_DEBUG_WRITE=1", result["content"][0]["text"])
        self.assertEqual(self.fake.requests[-1]["params"], arguments)

    def test_input_waits_as_long_as_the_emulator(self):
        self.assertEqual(debug_mcp.default_timeout("input", {"frames": 600}), 40)
        sequence = {"steps": [{"frames": 300}, {"frames": 300, "buttons": ["A"]}]}
        self.assertEqual(debug_mcp.default_timeout("input_sequence", sequence), 40)
        self.assertEqual(debug_mcp.default_timeout("status", {}), 5)
        self.assertEqual(debug_mcp.default_timeout("nvn_draw_dump", {"wait_ms": 10000}), 15)
        result = self.call("input_sequence", sequence)
        self.assertFalse(result["isError"])
        self.assertEqual(self.fake.requests[-1]["params"], sequence)

    def test_nvn_draw_skip_is_forwarded(self):
        arguments = {"action": "set", "hashes": ["3ddfb1d7621c4755"], "mode": "only"}
        result = self.call("nvn_draw_skip", arguments)
        self.assertFalse(result["isError"])
        self.assertEqual(json.loads(result["content"][0]["text"])["mode"], "only")
        self.assertEqual(self.fake.requests[-1]["params"], arguments)

    def test_nvn_draw_dump_of_dispatches_is_forwarded(self):
        tool = next(tool for tool in debug_mcp.TOOLS if tool["name"] == "nvn_draw_dump")
        self.assertIn("dispatches of the compute program", tool["description"])
        self.assertEqual(tool["inputSchema"]["properties"]["count"]["maximum"], 512)
        arguments = {"hash": "fd1176a6c7fe62ce", "count": 4}
        result = self.call("nvn_draw_dump", arguments)
        self.assertFalse(result["isError"])
        reply = json.loads(result["content"][0]["text"])
        self.assertEqual((reply["kind"], reply["written"]), ("dispatch", 4))
        self.assertEqual(self.fake.requests[-1]["params"], arguments)

    def test_screenshot_becomes_image_content(self):
        result = self.call("screenshot")
        self.assertEqual(result["content"][0], {"type": "image", "data": PNG,
                                                "mimeType": "image/png"})
        self.assertNotIn("png_base64", result["content"][1]["text"])

    def test_emulator_errors_are_tool_errors(self):
        result = self.call("log_filter", {"filter": "*:Debug"})
        self.assertTrue(result["isError"])
        self.assertIn("unknown method", result["content"][0]["text"])

    def test_capture_image_only_reads_this_sessions_captures(self):
        self.assertTrue(self.call("capture_image", {"directory": self.capture_dir,
                                                    "name": "0001_present"})["isError"])
        params = {"sampled": True, "sampled_tics": [705, 706], "sampled_max_mib": 2}
        self.assertFalse(self.call("capture_frame", params)["isError"])
        self.assertEqual(self.fake.requests[-1]["params"], params)
        image = self.call("capture_image", {"directory": self.capture_dir, "name": "0001_present"})
        self.assertFalse(image["isError"])
        self.assertEqual(base64.b64decode(image["content"][0]["data"]), b"\x89PNG present")
        escape = self.call("capture_image", {"directory": self.capture_dir, "name": "../../etc"})
        self.assertTrue(escape["isError"])

    def test_vtx_hle_capture_builds_the_index(self):
        write_manifest(self.capture_dir, VTX_HLE_MANIFEST)
        self.fake.capture_extra = {"vtx_hle": True, "ignored": ["sampled"]}
        reply = self.call("capture_frame", {"sampled": True, "index": True})
        self.assertFalse(reply["isError"])
        result = json.loads(reply["content"][0]["text"])
        self.assertEqual(self.fake.requests[-1]["params"], {"sampled": True})
        self.assertEqual(result["index"], os.path.join(self.capture_dir, "index.html"))
        self.assertTrue(os.path.isfile(result["index"]))

    def test_capture_frame_description_lists_vtx_hle_options(self):
        tool = next(tool for tool in debug_mcp.TOOLS if tool["name"] == "capture_frame")
        vtx_hle = tool["description"].split("On VTX-HLE")[1]
        for option in ("'sampled'", "'buffers'", "'sampled_max_mib'", "'sampled_tics'",
                       "texture IDs", "kind: pass", "draw_args", "launch", "'keys'",
                       "'source'"):
            self.assertIn(option, vtx_hle)

    def test_restarted_emulator_is_reconnected(self):
        self.call("status")
        self.adapter.emulator.sock.close()
        self.adapter.emulator.sock = socket.create_connection(("127.0.0.1", self.fake.port))
        self.adapter.emulator.sock.close()
        self.adapter.emulator.sock = None
        self.assertFalse(self.call("status")["isError"])

    def test_lost_connection_resends_only_read_only_requests(self):
        self.assertFalse(self.call("status")["isError"])
        self.fake.drop_next = 1
        before = len(self.fake.requests)
        self.assertFalse(self.call("status")["isError"])
        self.assertEqual(len(self.fake.requests) - before, 2)

        self.fake.drop_next = 1
        before = len(self.fake.requests)
        result = self.call("nvn_draw_skip", {"action": "set", "hashes": ["a1"]})
        self.assertTrue(result["isError"])
        self.assertIn("not sent again", result["content"][0]["text"])
        self.assertEqual(len(self.fake.requests) - before, 1)
        self.assertFalse(self.call("nvn_draw_skip", {"action": "set", "hashes": ["a1"]})
                         ["isError"])

    def test_retry_safe_methods(self):
        safe = [("status", {}), ("read_gpu_memory", {}), ("screenshot", {}),
                ("nvn_draw_skip", {}), ("nvn_draw_skip", {"action": "get"}),
                ("nvn_switches", {}), ("nvn_draw_dump", {}), ("reject_shaders", {}),
                ("astc_fusion", {}), ("nvn_stats", {}), ("nvn_draws", {})]
        unsafe = [("screenshot", {"save": True}), ("nvn_draw_skip", {"action": "set"}),
                  ("nvn_switches", {"action": "clear"}), ("nvn_draw_dump", {"hash": "a1"}),
                  ("reject_shaders", {"hashes": ["0" * 16]}), ("astc_fusion", {"enable": False}),
                  ("capture_frame", {}), ("input", {"frames": 1}), ("write_memory", {}),
                  ("log_filter", {"filter": "*:Info"}), ("sample", {})]
        for method, params in safe:
            self.assertTrue(debug_mcp.retry_safe(method, params), (method, params))
        for method, params in unsafe:
            self.assertFalse(debug_mcp.retry_safe(method, params), (method, params))

    def test_schemas_match_the_server(self):
        tools = {tool["name"]: tool for tool in debug_mcp.TOOLS}
        shot = tools["screenshot"]["inputSchema"]["properties"]
        self.assertEqual(shot["inline"]["type"], "boolean")
        self.assertEqual(tools["sample"]["inputSchema"]["properties"]["max_chars"]["maximum"],
                         4000000)
        self.assertIn("NvnReplay", tools["sample"]["inputSchema"]["properties"]["threads"]
                      ["description"])
        for name in ("nvn_draws", "nvn_draw_dump"):
            pattern = tools[name]["inputSchema"]["properties"]["hash"]["pattern"]
            self.assertEqual(pattern, "^(0[xX])?[0-9a-fA-F]{1,16}$")
        skip = tools["nvn_draw_skip"]
        self.assertEqual(skip["inputSchema"]["properties"]["hashes"]["items"]["pattern"],
                         "^(0[xX])?[0-9a-fA-F]{1,16}$")
        self.assertIn("refuses 'mode'", skip["description"])
        for field in ("graphics_path", "vtx_hle_hooks", "presents"):
            self.assertIn(field, tools["status"]["description"])
        for field in ("requested", "queued", "graphics_path"):
            self.assertIn(field, tools["astc_fusion"]["description"])
        self.assertIn("presents", tools["nvn_stats"]["description"])

    def test_missing_emulator_explains_how_to_start_it(self):
        self.fake.close()
        probe = socket.socket()
        probe.bind(("127.0.0.1", 0))
        port = probe.getsockname()[1]
        probe.close()
        adapter = debug_mcp.Adapter(debug_mcp.Emulator(f"127.0.0.1:{port}"))
        reply = adapter.handle({"id": 1, "method": "tools/call",
                                "params": {"name": "status", "arguments": {}}})
        self.assertTrue(reply["result"]["isError"])
        self.assertIn("EDEN_NX2_DEBUG_SERVER", reply["result"]["content"][0]["text"])

    def test_stdio_framing(self):
        stdin = io.StringIO('{"jsonrpc":"2.0","id":1,"method":"ping"}\n\nnot json\n')
        stdout = io.StringIO()
        debug_mcp.serve(self.adapter, stdin, stdout)
        lines = [json.loads(line) for line in stdout.getvalue().splitlines()]
        self.assertEqual(lines[0], {"jsonrpc": "2.0", "id": 1, "result": {}})
        self.assertEqual(lines[1]["error"]["code"], -32700)

    def test_runs_as_a_process(self):
        done = subprocess.run([sys.executable, "-I", os.path.join(HERE, "debug_mcp.py"),
                               "--server", f"127.0.0.1:{self.fake.port}"],
                              input='{"jsonrpc":"2.0","id":5,"method":"tools/call","params":'
                                    '{"name":"status","arguments":{}}}\n',
                              capture_output=True, text=True, timeout=30)
        self.assertEqual(done.returncode, 0, done.stderr)
        reply = json.loads(done.stdout)
        self.assertEqual(reply["id"], 5)
        self.assertFalse(reply["result"]["isError"])


    def test_call_once_saves_the_screenshot(self):
        out = os.path.join(self.temp.name, "shot.png")
        stdout = io.StringIO()
        code = debug_mcp.call_once(self.adapter, '{"method":"screenshot","params":{"height":360}}',
                                   out, stdout)
        self.assertEqual(code, 0)
        result = json.loads(stdout.getvalue())
        self.assertEqual(result["width"], 1280)
        self.assertNotIn("png_base64", result)
        self.assertEqual(result["png"], os.path.abspath(out).replace("\\", "/"))
        with open(out, "rb") as file:
            self.assertEqual(file.read(), PNG_BYTES)
        self.assertEqual(self.fake.requests[-1]["params"], {"height": 360})

    def test_call_once_without_out_says_where_the_png_went(self):
        stdout = io.StringIO()
        self.assertEqual(debug_mcp.call_once(self.adapter, '{"method":"screenshot"}', None, stdout), 0)
        self.assertIn("--out", json.loads(stdout.getvalue())["png"])

    def test_call_once_reports_errors_as_json(self):
        for request in ('{"method":"log_filter","params":{"filter":"*:Debug"}}', '{"params":{}}',
                        'not json', '{"method":"bogus"}', '[1]'):
            stdout = io.StringIO()
            self.assertEqual(debug_mcp.call_once(self.adapter, request, None, stdout), 1, request)
            self.assertIn("error", json.loads(stdout.getvalue()), request)

    def test_call_runs_from_the_command_line(self):
        out = os.path.join(self.temp.name, "cli.png")
        script = os.path.join(HERE, "debug_mcp.py")
        server = f"127.0.0.1:{self.fake.port}"
        done = subprocess.run([sys.executable, "-I", script, "--server", server, "--call",
                               '{"method":"screenshot"}', "--out", out],
                              capture_output=True, text=True, timeout=30)
        self.assertEqual(done.returncode, 0, done.stderr)
        self.assertEqual(json.loads(done.stdout)["height"], 720)
        self.assertTrue(os.path.isfile(out))
        failed = subprocess.run([sys.executable, "-I", script, "--server", server, "--call",
                                 '{"method":"log_filter","params":{"filter":"x"}}'],
                                capture_output=True, text=True, timeout=30)
        self.assertEqual(failed.returncode, 1)
        self.assertIn("unknown method", json.loads(failed.stdout)["error"])


if __name__ == "__main__":
    unittest.main()
