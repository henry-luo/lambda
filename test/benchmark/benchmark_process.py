"""Per-launch timing and memory measurements for the benchmark runners."""

import os
import signal
import subprocess
import sys
import time
from dataclasses import dataclass
from typing import Optional, Union


RSS_SOURCE = ("wait4.ru_maxrss" if hasattr(os, "wait4") and
              (sys.platform == "darwin" or sys.platform.startswith("linux")) else None)


def rss_bytes(value, platform=sys.platform):
    """Darwin reports bytes and Linux reports KiB. Leave unavailable peaks empty."""
    if not value or value < 0:
        return None
    if platform == "darwin":
        return value
    if platform.startswith("linux"):
        return value * 1024
    return None


class _MeasuredProcess(subprocess.Popen):
    peak_rss_bytes = None

    def _try_wait(self, wait_flags):
        # Popen.wait holds its waitpid lock here, including communicate's
        # timeout loop. Reap exactly this child once, preserving its rusage.
        if RSS_SOURCE is None:
            return super()._try_wait(wait_flags)
        try:
            pid, status, usage = os.wait4(self.pid, wait_flags)
        except ChildProcessError:
            return self.pid, 0  # same already-reaped case as Popen._try_wait
        if pid:
            self.peak_rss_bytes = rss_bytes(usage.ru_maxrss)
        return pid, status


@dataclass
class Measurement:
    stdout: Union[str, bytes]
    stderr: Union[str, bytes]
    returncode: int
    timed_out: bool
    wall_ms: float
    peak_rss_bytes: Optional[int]


def measure_process(command, timeout_s, *, env=None, cwd=None, text=True):
    started = time.perf_counter_ns()
    with _MeasuredProcess(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                          start_new_session=os.name != "nt", env=env, cwd=cwd, text=text) as child:
        timed_out = False
        try:
            stdout, stderr = child.communicate(timeout=timeout_s)
        except subprocess.TimeoutExpired:
            timed_out = True
            try:
                if os.name == "nt":
                    child.kill()
                else:
                    os.killpg(child.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
            stdout, stderr = child.communicate()
        elapsed = (time.perf_counter_ns() - started) / 1_000_000
        return Measurement(stdout, stderr, child.returncode, timed_out, elapsed, child.peak_rss_bytes)
