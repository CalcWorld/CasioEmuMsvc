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

from webkit_smoke import cleanup_profile, signal_group, stop_group, wait_for_group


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

    def test_reaped_group_with_only_zombies_needs_no_signal(self):
        process = Mock(pid=100, returncode=0)
        process.poll.return_value = 0
        # Darwin can reject even killpg(group, 0) for a zombie-only group.
        with patch("webkit_smoke.subprocess.check_output", return_value="101 100 Z+\n102 100 X\n103 200 S\n"), \
                patch("webkit_smoke.os.killpg", side_effect=PermissionError(errno.EPERM, "test")) as kill:
            self.assertTrue(wait_for_group(process, 0))
            stop_group(process)
            kill.assert_not_called()

    def test_permission_denied_after_helper_exits(self):
        process = Mock(pid=100, returncode=0)
        process.poll.return_value = 0
        # The helper exits between the first process-table check and TERM.
        # Only a fresh check proving there are no living group members can
        # turn a Darwin EPERM into successful teardown.
        rows = ["101 100 S\n", "101 100 Z+\n", "101 100 Z+\n"]
        with patch("webkit_smoke.subprocess.check_output", side_effect=rows), \
                patch("webkit_smoke.os.killpg", side_effect=PermissionError(errno.EPERM, "test")) as kill:
            stop_group(process, term_timeout=0, kill_timeout=0)
            kill.assert_called_once_with(process.pid, signal.SIGTERM)

    def test_permission_denied_with_live_helper_is_an_error(self):
        process = Mock(pid=100)
        with patch("webkit_smoke.subprocess.check_output", return_value="101 100 S\n") as query, \
                patch("webkit_smoke.os.killpg", side_effect=PermissionError(errno.EPERM, "test")) as kill:
            with self.assertRaises(PermissionError):
                signal_group(process, signal.SIGTERM)
            kill.assert_called_once_with(process.pid, signal.SIGTERM)
            query.assert_called_once_with(["ps", "-axo", "pid=,pgid=,stat="], text=True, timeout=3)

    def test_other_permission_error_is_not_suppressed(self):
        process = Mock(pid=100)
        with patch("webkit_smoke.subprocess.check_output", return_value="") as query, \
                patch("webkit_smoke.os.killpg", side_effect=PermissionError(errno.EACCES, "test")):
            with self.assertRaises(PermissionError):
                signal_group(process, signal.SIGTERM)
            query.assert_not_called()

    def test_permission_denied_with_failed_process_query_is_an_error(self):
        process = Mock(pid=100)
        query_error = subprocess.CalledProcessError(1, "ps")
        with patch("webkit_smoke.subprocess.check_output", side_effect=query_error), \
                patch("webkit_smoke.os.killpg", side_effect=PermissionError(errno.EPERM, "test")):
            with self.assertRaises(subprocess.CalledProcessError):
                signal_group(process, signal.SIGTERM)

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
