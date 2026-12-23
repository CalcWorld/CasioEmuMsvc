"""Regression tests for the native WebView smoke test's process/profile lifetime."""
import errno
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch

from webkit_smoke import cleanup_profile, stop_group, wait_for_group


class WebKitTeardownTest(unittest.TestCase):
    def test_cleanup_after_host_exits_with_live_helper(self):
        helper = """
import signal, sys, time
from pathlib import Path
signal.signal(signal.SIGTERM, signal.SIG_IGN)
Path(sys.argv[1]).write_text("ready")
while True:
    time.sleep(0.05)
"""
        host = """
import subprocess, sys, time
from pathlib import Path
child = subprocess.Popen([sys.executable, "-c", sys.argv[1], sys.argv[2]])
deadline = time.monotonic() + 5
while not Path(sys.argv[2]).exists():
    if child.poll() is not None or time.monotonic() >= deadline:
        sys.exit(1)
    time.sleep(0.01)
"""
        with tempfile.TemporaryDirectory() as root:
            process = subprocess.Popen([sys.executable, "-c", host, helper, str(Path(root) / "ready")],
                                       start_new_session=True)
            try:
                self.assertEqual(process.wait(timeout=8), 0)
                self.assertFalse(wait_for_group(process, 0))
                # The helper ignores TERM: exercise the bounded escalation
                # even though wait() has already reaped the direct child.
                stop_group(process, term_timeout=0.1, kill_timeout=5)
                self.assertTrue(wait_for_group(process, 0))
            finally:
                stop_group(process)

    def test_stop_still_kills_app_when_process_query_fails(self):
        process = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(60)"],
                                   start_new_session=True)
        try:
            with patch("webkit_smoke.wait_for_group", side_effect=RuntimeError("process query failed")):
                with self.assertRaisesRegex(RuntimeError, "process query failed"):
                    stop_group(process)
            self.assertEqual(process.returncode, -signal.SIGKILL)
            self.assertTrue(wait_for_group(process, 0))
        finally:
            stop_group(process)

    def test_retry_actual_directory_race(self):
        profile = tempfile.TemporaryDirectory()
        remove = os.rmdir
        root_removals = 0

        def raced_rmdir(path, *args, **kwargs):
            nonlocal root_removals
            if os.fsdecode(path) == profile.name:
                root_removals += 1
                if root_removals == 1:
                    # Deterministically simulate the observed race: a service
                    # creates a top-level entry after rmtree's traversal.
                    (Path(profile.name) / "late-cache").mkdir()
            return remove(path, *args, **kwargs)

        try:
            with patch("os.rmdir", side_effect=raced_rmdir):
                cleanup_profile(profile, timeout=2)
            self.assertGreaterEqual(root_removals, 2)
            self.assertFalse(Path(profile.name).exists())
        finally:
            profile.cleanup()

    def test_cleanup_does_not_suppress_errors(self):
        for code in (errno.EACCES, errno.ENOTEMPTY):
            with self.subTest(code=code):
                directory = Mock()
                directory.cleanup.side_effect = OSError(code, "test")
                with self.assertRaises(OSError) as context:
                    cleanup_profile(directory, timeout=0)
                self.assertEqual(context.exception.errno, code)
                directory.cleanup.assert_called_once()


if __name__ == "__main__":
    unittest.main()
