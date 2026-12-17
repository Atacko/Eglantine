# SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
# SPDX-License-Identifier: GPL-3.0-or-later

"""Bounded X11 window recording and SDL performance samples for the NX2 benchmark."""

import csv
import math
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import threading
import time


_TRACE_FIELDS = ("monotonic_seconds", "presents", "game_fps", "speed_percent", "frametime_ms")
OVERLAY_SECTIONS = {
    "stats": "FPS and frame stats",
    "graph": "Frame-time graph",
    "specs": "CPU and GPU models",
    "resources": "CPU, GPU, RAM and VRAM usage",
    "temps": "Temperatures",
    "threads": "Thread load",
    "limiter": "Limiter estimate",
}
OVERLAY_DEFAULT = "stats,graph,-specs,resources,-temps,threads,limiter"
OVERLAY_CORNERS = ("top-left", "top-right", "bottom-left", "bottom-right")


def capture_environment(diag_dir, layout=OVERLAY_DEFAULT, corner="top-left"):
    """Environment overrides for the visible SDL benchmark process."""
    return {
        "SDL_VIDEO_DRIVER": "x11",
        "EDEN_NX2_HIDE_WINDOW": "0",
        "EDEN_NX2_BENCHMARK_DIR": str(Path(diag_dir).resolve()),
        "EDEN_NX2_BENCHMARK_OVERLAY_LAYOUT": layout,
        "EDEN_NX2_BENCHMARK_OVERLAY_POSITION": str(OVERLAY_CORNERS.index(corner)),
    }


def preflight():
    """Fail before launching the emulator if window recording is unavailable."""
    if sys.platform != "linux" or not os.environ.get("DISPLAY"):
        raise RuntimeError("benchmark video requires Linux and an X11/XWayland DISPLAY")
    ffmpeg = shutil.which("ffmpeg")
    if not ffmpeg:
        raise RuntimeError("benchmark video requires FFmpeg")
    for args, feature in (
        (("-h", "demuxer=x11grab"), "-window_id"),
        (("-h", "filter=drawtext"), "textfile"),
        (("-h", "filter=overlay"), "Overlay a video source"),
        (("-h", "encoder=libx264"), "Encoder libx264"),
    ):
        try:
            help_text = subprocess.check_output(
                [ffmpeg, "-hide_banner", *args], stderr=subprocess.STDOUT, text=True, timeout=5,
            )
        except (OSError, subprocess.SubprocessError) as error:
            raise RuntimeError(f"unable to check FFmpeg support for {args[1]}") from error
        if feature not in help_text:
            raise RuntimeError(f"benchmark video requires FFmpeg with {args[1]}")


def _read_trace(stream):
    while True:
        offset = stream.tell()
        line = stream.readline()
        if not line.endswith("\n"):
            stream.seek(offset)
            break
        values = next(csv.reader([line]))
        if len(values) != len(_TRACE_FIELDS):
            raise RuntimeError("invalid SDL benchmark performance sample")
        timestamp, presents, fps, speed, frametime = values
        yield {
            "monotonic_seconds": float(timestamp),
            "presents": int(presents),
            "game_fps": float(fps),
            "speed_percent": float(speed),
            "frametime_ms": float(frametime),
        }


def _open_trace(path, require_window=True):
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline:
        try:
            stream = path.open(encoding="utf-8")
        except FileNotFoundError:
            time.sleep(0.05)
            continue
        try:
            xid = stream.readline()
            fields = stream.readline()
            if xid.endswith("\n") and fields.endswith("\n"):
                window = int(xid)
                if require_window and not 0 < window <= 0xFFFFFFFF:
                    raise RuntimeError("eden-cli did not create an X11 window for capture")
                if tuple(fields.strip().split(",")) != _TRACE_FIELDS:
                    raise RuntimeError("unexpected eden-cli benchmark trace format")
                return stream, window
        except BaseException:
            stream.close()
            raise
        stream.close()
        time.sleep(0.05)
    raise RuntimeError(f"no SDL benchmark trace at {path}; use a current, visible X11 eden-cli")


def start_capture(pid, diag_dir, output, label, max_seconds, *, fps=30, corner="top-left"):
    """Start recording `pid`'s SDL window; return once the first frame is encoded."""
    if not math.isfinite(max_seconds) or max_seconds <= 0 or not 1 <= fps <= 120:
        raise ValueError("benchmark capture requires a positive deadline and 1–120 video fps")
    trace, window = _open_trace(Path(diag_dir) / f"benchmark-perf.{pid}.csv")
    try:
        overlay_directory = Path(diag_dir).resolve() / f"overlay.{pid}"
        return Capture(trace, window, overlay_directory, Path(output).resolve(), label,
                       max_seconds, fps, corner)
    except BaseException:
        trace.close()
        raise


def background_environment(diag_dir):
    """Environment for a hidden trial: SDL trace samples, no window recording."""
    return {
        "EDEN_NX2_HIDE_WINDOW": "1",
        "EDEN_NX2_BENCHMARK_DIR": str(Path(diag_dir).resolve()),
    }


def start_background_capture(diag_dir, pid):
    """Tail a hidden trial's SDL benchmark trace. A background trial has no video."""
    trace, _ = _open_trace(Path(diag_dir) / f"benchmark-perf.{pid}.csv", require_window=False)
    return TraceCapture(trace)


class TraceCapture:
    def __init__(self, trace):
        self._trace = trace
        self._started = time.monotonic()

    def stop(self):
        """Return the trace samples written between start and now."""
        stopped = time.monotonic()
        samples = []
        for sample in _read_trace(self._trace):
            timestamp = sample["monotonic_seconds"]
            if self._started <= timestamp <= stopped:
                samples.append({**sample, "elapsed_seconds": timestamp - self._started})
        return samples

    def abort(self):
        self._trace.close()


class Capture:
    def __init__(self, trace, window, overlay_directory, output, label, max_seconds, fps, corner):
        self._trace = trace
        self._output = output
        self._label = label
        self._corner = corner
        self._overlay_directory = overlay_directory
        self._active = overlay_directory / "active"
        self._max_seconds = max_seconds
        self._samples = []
        self._finished = threading.Event()
        self._thread = None
        self._encoder = None
        self._worker_error = None
        self._scratch = tempfile.TemporaryDirectory(prefix=".capture-", dir=output.parent)
        self._directory = Path(self._scratch.name)
        try:
            for _ in _read_trace(trace):
                pass
            self._overlay_directory.mkdir()
            self._active.touch()
            deadline = time.monotonic() + 8
            while not any(self._overlay_directory.glob("*.png")):
                if time.monotonic() >= deadline:
                    raise RuntimeError("no EGL PERF panel from eden-cli; rebuild with ENABLE_QT=ON")
                time.sleep(0.05)
            command = [
                "ffmpeg", "-hide_banner", "-loglevel", "error", "-xerror",
                "-progress", "progress.txt", "-stats_period", "0.1",
                "-f", "x11grab", "-framerate", str(fps), "-draw_mouse", "0",
                "-window_id", str(window), "-probesize", "32", "-analyzeduration", "0",
                "-i", os.environ["DISPLAY"], "-t", str(max_seconds), "-an",
                "-filter_threads", "1", "-vf", "pad=ceil(iw/2)*2:ceil(ih/2)*2",
                "-c:v", "libx264", "-threads", "2",
                "-preset", "ultrafast", "-tune", "zerolatency", "-crf", "20",
                "-pix_fmt", "yuv420p", "-movflags", "+faststart", "video.mp4",
            ]
            started = self._video_start = time.monotonic()
            self._deadline = started + max_seconds
            with (self._directory / "ffmpeg.log").open("wb") as errors:
                self._encoder = subprocess.Popen(
                    command, cwd=self._directory, stdin=subprocess.PIPE, stdout=subprocess.DEVNULL,
                    stderr=errors,
                )
            progress = self._directory / "progress.txt"
            while time.monotonic() < min(started + 10, self._deadline):
                if self._encoder.poll() is not None:
                    raise self._error("FFmpeg stopped before recording the SDL window")
                if progress.exists() and any(
                    line.startswith("frame=") and line[6:].strip().isdigit() and int(line[6:]) > 0
                    for line in progress.read_text(encoding="utf-8").splitlines()
                ):
                    break
                time.sleep(0.02)
            else:
                raise self._error("timed out waiting for FFmpeg to capture the SDL window")
            self._started = time.monotonic()
            self._thread = threading.Thread(target=self._sample_until_stopped, daemon=True)
            self._thread.start()
        except BaseException:
            self.abort()
            raise

    def _error(self, message):
        log = (self._directory / "ffmpeg.log").read_text(encoding="utf-8", errors="replace").strip()
        return RuntimeError(f"{message}: {log}" if log else message)

    def _sample_until_stopped(self):
        try:
            while not self._finished.is_set():
                if time.monotonic() >= self._deadline:
                    raise self._error("benchmark video exceeded its capture deadline")
                if self._encoder.poll() is not None:
                    raise self._error("FFmpeg stopped recording before the benchmark finished")
                self._samples.extend(_read_trace(self._trace))
                self._finished.wait(0.05)
        except Exception as error:
            self._worker_error = error
            self._encoder.kill()

    def _composite(self, stopped):
        panels = sorted(self._overlay_directory.glob("*.png"), key=lambda path: int(path.stem))
        panels = [(max(0.0, int(path.stem) / 1e9 - self._video_start), path.name)
                  for path in panels if int(path.stem) / 1e9 <= stopped]
        first = max((index for index, (stamp, _) in enumerate(panels) if stamp == 0), default=0)
        panels = panels[first:]
        if not panels:
            raise RuntimeError("no built-in performance panel images for the video")
        timeline = self._overlay_directory / "frames.ffconcat"
        with timeline.open("w", encoding="utf-8") as file:
            file.write("ffconcat version 1.0\n")
            for index, (stamp, name) in enumerate(panels):
                file.write(f"file {name}\noption framerate 1000\n")
                if index + 1 < len(panels):
                    start = stamp if index else 0
                    file.write(f"duration {max(0.001, panels[index + 1][0] - start):.6f}\n")
        (self._directory / "label.txt").write_text(self._label, encoding="utf-8")
        x = "main_w-overlay_w-12" if self._corner.endswith("-right") else "12"
        bottom = self._corner.startswith("bottom-")
        y = "main_h-overlay_h-12" if bottom else "12"
        label_y = "16" if bottom else "h-th-16"
        filters = (f"[0:v][1:v]overlay={x}:{y}:eof_action=repeat,"
                   f"drawtext=textfile=label.txt:expansion=none:x=16:y={label_y}:"
                   "fontsize=20:fontcolor=white:box=1:boxcolor=black@0.75:boxborderw=6")
        command = [
            "ffmpeg", "-hide_banner", "-loglevel", "error", "-filter_complex_threads", "1",
            "-i", "video.mp4", "-f", "concat", "-safe", "0", "-i", timeline,
            "-filter_complex", filters, "-an", "-c:v", "libx264", "-threads", "2",
            "-preset", "ultrafast", "-crf", "20", "-pix_fmt", "yuv420p",
            "-movflags", "+faststart", "overlay.mp4",
        ]
        result = subprocess.run(command, cwd=self._directory, capture_output=True, text=True,
                                timeout=max(30, min(300, self._max_seconds * 2)), check=False)
        if result.returncode:
            raise RuntimeError(f"could not composite the EGL PERF panel: {result.stderr.strip()}")
        (self._directory / "overlay.mp4").replace(self._output)

    def stop(self):
        """Finalize MP4 and return numeric samples from the recording interval."""
        stopped = time.monotonic()
        self._active.unlink(missing_ok=True)
        self._finished.set()
        try:
            self._thread.join()
            if self._worker_error:
                raise self._worker_error
            if self._encoder.poll() is not None:
                raise self._error("FFmpeg stopped recording before the benchmark finished")
            try:
                self._encoder.stdin.write(b"q\n")
                self._encoder.stdin.flush()
            except BrokenPipeError as error:
                raise self._error("FFmpeg stopped during capture finalization") from error
            try:
                status = self._encoder.wait(timeout=10)
            except subprocess.TimeoutExpired as error:
                raise self._error("FFmpeg timed out finalizing benchmark video") from error
            if status != 0:
                raise self._error(f"FFmpeg capture failed (exit {status})")
            self._samples.extend(_read_trace(self._trace))
            samples = []
            for sample in self._samples:
                timestamp = sample["monotonic_seconds"]
                if self._started <= timestamp <= stopped:
                    samples.append({**sample, "elapsed_seconds": timestamp - self._started})
            self._composite(stopped)
            return samples
        finally:
            self.abort()

    def abort(self):
        """Stop the encoder and discard an incomplete video."""
        self._finished.set()
        self._active.unlink(missing_ok=True)
        if self._thread and self._thread.ident is not None:
            self._thread.join()
        if self._encoder:
            if self._encoder.poll() is None:
                self._encoder.kill()
                self._encoder.wait()
            self._encoder.stdin.close()
        self._trace.close()
        self._scratch.cleanup()
        shutil.rmtree(self._overlay_directory, ignore_errors=True)
