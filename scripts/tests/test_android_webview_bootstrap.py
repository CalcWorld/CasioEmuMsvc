"""Exercise the Linux CI bootstrap with isolated SDK/ADB process doubles.

This does not boot Android or replace the real instrumentation test. It checks
the script's directory contract, command ordering, error handling and cleanup.
"""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[1] / "android_webview_test.sh"
SDK_DOUBLE = r'''#!/usr/bin/env python3
import json, os, pathlib, signal, sys, time
root = pathlib.Path(os.environ["BOOTSTRAP_FIXTURE"])
mode = os.environ["BOOTSTRAP_CASE"]
tool = pathlib.Path(sys.argv[0]).name
args = sys.argv[1:]
name = "casioemu-webview-test"
image = "system-images;android-35;google_apis;x86_64"
home = pathlib.Path(os.environ.get("ANDROID_AVD_HOME", "/unused"))
ready = root / "emulator-ready"
def record(event):
    with (root / "trace").open("a") as f:
        f.write(json.dumps({"event": event, "args": args, "home": str(home)}) + "\n")
if tool == "c++":
    out = pathlib.Path(args[args.index("-o") + 1])
    out.write_text("#!/bin/sh\nexit 0\n")
    out.chmod(0o700)
elif tool == "sudo":
    assert args == ["chmod", "a+rw", "/dev/kvm"]
elif tool == "sdkmanager":
    assert args == ["--install", "emulator", image]
    record("sdk-install")
elif tool == "avdmanager":
    record("avd-create")
    assert home.is_absolute() and home.parent == root / "runner"
    assert args[:7] == ["create", "avd", "--force", "--name", name, "--package", image]
    assert args[7:] == ["-p", str(home / (name + ".avd"))]
    assert sys.stdin.readline().strip() == "no"
    (home / (name + ".avd")).mkdir()
    (home / (name + ".avd") / "config.ini").write_text("fixture=true\n")
    if mode != "missing_ini":
        (home / (name + ".ini")).write_text("path=" + str(home / (name + ".avd")) + "\n")
elif tool == "emulator":
    if args == ["-list-avds"]:
        record("avd-list")
        assert (home / (name + ".ini")).is_file()
        print("other-fixture" if mode == "not_listed" else name)
    elif args == ["-accel-check"]:
        record("accel-check")
        print("Synthetic KVM check", flush=True)
        if mode == "accel_failure":
            sys.exit(6)
    else:
        record("emulator-launch")
        assert args[:4] == ["-avd", name, "-port", "5554"]
        assert args[args.index("-gpu") + 1] == "swiftshader"
        assert (home / (name + ".ini")).is_file()
        if mode == "early_exit":
            print("ERROR | Unknown AVD name [casioemu-webview-test]", flush=True)
            sys.exit(7)
        def stop(*_):
            ready.unlink(missing_ok=True)
            record("emulator-stopped")
            sys.exit(0)
        signal.signal(signal.SIGTERM, stop)
        ready.touch()
        # Bound this synthetic child even if script cleanup regresses.
        for _ in range(120):
            time.sleep(.1)
        stop()
elif tool == "gradlew":
    record("build-apks")
    assert args == ["-PandroidTestAbi=x86_64", ":app:assembleDebug",
                    ":app:assembleDebugAndroidTest", ":Plugins:android:assembleDebug"]
    for rel in ("app/build/outputs/apk/debug/u8emulator-debug-x86_64-fixture.apk",
                "app/build/outputs/apk/androidTest/debug/app-debug-androidTest.apk",
                "Plugins/android/build/outputs/apk/example/debug/Example-x86_64-debug.apk",
                "Plugins/android/build/outputs/apk/mcp/debug/MCP-x86_64-debug.apk"):
        path = root / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.touch()
elif tool == "adb":
    assert os.environ["ANDROID_SERIAL"] == "emulator-5554"
    if args == ["start-server"]:
        record("adb-start")
    elif args == ["devices"]:
        record("adb-list")
        print("List of devices attached")
        if mode == "existing_serial":
            print("emulator-5554\toffline")
    elif args == ["get-state"]:
        if not ready.exists(): sys.exit(1)
        record("adb-device")
        print("device")
    elif args == ["shell", "getprop", "sys.boot_completed"]:
        assert ready.exists()
        record("adb-boot")
        print("1\r")
    elif args == ["shell", "settings", "put", "secure", "immersive_mode_confirmations", "confirmed"]:
        assert ready.exists()
        record("immersive-confirm")
        if mode == "immersive_put_failure": sys.exit(5)
        (root / "immersive-confirmed").touch()
    elif args == ["shell", "settings", "get", "secure", "immersive_mode_confirmations"]:
        assert ready.exists()
        record("immersive-readback")
        if mode == "immersive_get_failure": sys.exit(6)
        assert (root / "immersive-confirmed").exists()
        print("null" if mode == "immersive_not_confirmed" else "confirmed\r")
    elif args == ["shell", "svc", "data", "disable"]:
        print("cmd: Can't find service: phone", file=sys.stderr)
        sys.exit(20)
    elif args == ["shell", "cmd", "connectivity", "airplane-mode", "enable"]:
        record("airplane-enable")
        if mode == "airplane_failure": sys.exit(1)
    elif args == ["shell", "svc", "wifi", "disable"]:
        record("wifi-disable")
        if mode == "wifi_failure": sys.exit(1)
    elif args == ["shell", "cmd", "connectivity", "airplane-mode"]:
        record("airplane-check")
        print("enabled\r")
    elif args == ["shell", "settings", "get", "global", "wifi_on"]:
        record("wifi-check")
        flag = root / "wifi-switching"
        print("1" if mode == "wifi_delayed" and not flag.exists() else "0\r")
        flag.touch()
    elif args[:2] == ["install", "-r"]:
        assert ready.exists() and pathlib.Path(args[2]).is_file()
        record("adb-install")
    elif args[:3] == ["shell", "am", "instrument"]:
        assert ready.exists()
        assert args[3:] == ["-w", "-r", "com.tele.u8emulator.debug.test/androidx.test.runner.AndroidJUnitRunner"]
        record("instrument")
        print("INSTRUMENTATION_FAILED: fixture" if mode.startswith("instrument_failure") else "OK (1 test)")
        if mode == "instrument_failure_nonzero": sys.exit(9)
    elif args[:1] == ["logcat"]:
        assert ready.exists(), "logcat must be captured before stopping the owned emulator"
        assert args[:5] == ["logcat", "-d", "-v", "threadtime", "-s"]
        assert "CasioEmu:V" in args
        record("adb-logcat")
        print("Synthetic application log")
        if mode == "instrument_failure_logcat":
            sys.exit(8)
    elif args[:1] == ["exec-out"]:
        assert ready.exists(), "screenshot must be retrieved before stopping the owned emulator"
        assert args == ["exec-out", "run-as", "com.tele.u8emulator.debug", "cat", "files/android-ci-failure.png"]
        record("adb-screenshot")
        if mode == "instrument_failure_logcat":
            sys.exit(1) # even absent diagnostics cannot hide the original failure
        sys.stdout.buffer.write(b"\x89PNG\r\n\x1a\nfixture")
    elif args[:1] == ["shell"]:
        assert ready.exists()
        record("adb-shell")
    else:
        raise AssertionError(args)  # e.g. must not kill an unrelated ADB device
else:
    raise AssertionError(tool)
'''


@unittest.skipUnless(sys.platform.startswith("linux"), "Linux Android CI bootstrap")
class AndroidWebViewBootstrap(unittest.TestCase):
    def run_case(self, mode):
        with tempfile.TemporaryDirectory(prefix="casioemu-avd-qa-") as temp:
            root = Path(temp)
            sdk = root / "sdk"
            bindir = root / "bin"
            runner = root / "runner"
            for directory in (bindir, runner):
                directory.mkdir()
            for path in (sdk / "cmdline-tools/latest/bin/sdkmanager",
                         sdk / "cmdline-tools/latest/bin/avdmanager",
                         sdk / "emulator/emulator", sdk / "platform-tools/adb",
                         bindir / "c++", bindir / "sudo", root / "gradlew"):
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(SDK_DOUBLE)
                path.chmod(0o700)
            env = dict(os.environ, ANDROID_HOME=str(sdk), ANDROID_SDK_ROOT=str(sdk),
                       ANDROID_AVD_HOME=str(root / "wrong-inherited-home"),
                       ANDROID_USER_HOME=str(root / "other-user-home"),
                       RUNNER_TEMP=str(runner), BOOTSTRAP_FIXTURE=str(root),
                       BOOTSTRAP_CASE=mode, PATH=str(bindir) + os.pathsep + os.environ["PATH"])
            result = subprocess.run(["bash", str(SCRIPT)], cwd=root, env=env,
                                    stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                    text=True, timeout=20)
            trace = [json.loads(line) for line in (root / "trace").read_text().splitlines()]
            self.assertEqual([], list(runner.iterdir()), result.stdout)
            self.assertFalse((root / "emulator-ready").exists(), result.stdout)
            logcat = root / "android-logcat.log"
            screenshot = root / "android-failure.png"
            if mode.startswith("instrument_failure"):
                self.assertEqual("Synthetic application log\n", logcat.read_text())
                if mode == "instrument_failure_logcat":
                    self.assertFalse(screenshot.exists())
                else:
                    self.assertEqual(b"\x89PNG\r\n\x1a\nfixture", screenshot.read_bytes())
            elif mode == "success":
                self.assertFalse(logcat.exists())
                self.assertFalse(screenshot.exists())
            return result, trace, (root / "android-emulator.log").read_text()

    def test_success_uses_shared_home_and_runs_instrumentation(self):
        result, trace, _ = self.run_case("success")
        self.assertEqual(result.returncode, 0, result.stdout)
        events = [record["event"] for record in trace]
        self.assertEqual(events[:5], ["sdk-install", "avd-create", "avd-list", "accel-check", "build-apks"])
        self.assertLess(events.index("adb-list"), events.index("emulator-launch"))
        self.assertEqual(events.count("adb-install"), 4)
        self.assertLess(events.index("adb-boot"), events.index("immersive-confirm"))
        self.assertLess(events.index("immersive-confirm"), events.index("immersive-readback"))
        self.assertLess(events.index("immersive-readback"), events.index("airplane-enable"))
        self.assertLess(events.index("airplane-enable"), events.index("airplane-check"))
        self.assertLess(events.index("wifi-disable"), events.index("wifi-check"))
        self.assertLess(events.index("airplane-check"), events.index("adb-install"))
        self.assertLess(events.index("wifi-check"), events.index("adb-install"))
        self.assertEqual(events[-2:], ["instrument", "emulator-stopped"])
        self.assertEqual(len({r["home"] for r in trace if r["event"] in
                              ("avd-create", "avd-list", "emulator-launch")}), 1)

    def test_waits_for_wifi_to_turn_off(self):
        result, trace, _ = self.run_case("wifi_delayed")
        self.assertEqual(result.returncode, 0, result.stdout)
        events = [r["event"] for r in trace]
        self.assertEqual(events[:events.index("adb-install")].count("wifi-check"), 2)

    def test_network_setup_failure_stops_before_install(self):
        for mode in ("airplane_failure", "wifi_failure"):
            with self.subTest(mode=mode):
                result, trace, _ = self.run_case(mode)
                self.assertNotEqual(result.returncode, 0)
                self.assertNotIn("adb-install", [r["event"] for r in trace])

    def test_missing_definition_and_discovery_fail_before_build(self):
        for mode, message in (("missing_ini", "definition was not created"),
                              ("not_listed", "cannot discover AVD"),
                              ("accel_failure", "acceleration check failed")):
            with self.subTest(mode=mode):
                result, trace, _ = self.run_case(mode)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn(message, result.stdout)
                self.assertNotIn("build-apks", [r["event"] for r in trace])

    def test_exited_emulator_surfaces_log_without_waiting_for_adb_timeout(self):
        result, trace, log = self.run_case("early_exit")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("exited (status 7)", result.stdout)
        self.assertIn("Unknown AVD name", result.stdout)
        self.assertIn("Unknown AVD name", log)
        self.assertNotIn("instrument", [r["event"] for r in trace])

    def test_existing_adb_serial_is_not_touched(self):
        result, trace, _ = self.run_case("existing_serial")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("already in use", result.stdout)
        self.assertNotIn("emulator-launch", [r["event"] for r in trace])

    def test_immersive_tutorial_setup_failure_stops_before_instrumentation(self):
        for mode, message in (("immersive_put_failure", "Could not acknowledge"),
                              ("immersive_get_failure", "Could not verify"),
                              ("immersive_not_confirmed", "was not acknowledged")):
            with self.subTest(mode=mode):
                result, trace, _ = self.run_case(mode)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn(message, result.stdout)
                events = [r["event"] for r in trace]
                self.assertNotIn("adb-install", events)
                self.assertNotIn("instrument", events)
                self.assertEqual(events[-3:], ["adb-logcat", "adb-screenshot", "emulator-stopped"])

    def test_instrumentation_failure_is_not_masked(self):
        for mode in ("instrument_failure_no_ok", "instrument_failure_nonzero", "instrument_failure_logcat"):
            with self.subTest(mode=mode):
                result, trace, _ = self.run_case(mode)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("INSTRUMENTATION_FAILED", result.stdout)
                self.assertEqual([r["event"] for r in trace][-4:],
                                 ["instrument", "adb-logcat", "adb-screenshot", "emulator-stopped"])
                # The Java failure may appear either as an adb nonzero status
                # or as a missing OK result; neither path may be masked.
                self.assertEqual(result.returncode, 9 if mode.endswith("nonzero") else 1)


if __name__ == "__main__":
    unittest.main()
