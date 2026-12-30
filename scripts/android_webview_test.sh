#!/usr/bin/env bash
# Real x86_64 Android runtime test, separate from the shipped ARM APK variants.
# CI uses a fresh API 35 emulator; do not run on a user's connected device.
set -euo pipefail
ledger=$(mktemp)
trap 'rm -f "$ledger"' EXIT
c++ -std=c++20 -D__ANDROID__ -I CasioEmuMsvc/src CasioEmuMsvc/tests/android_foreground_ledger.cpp -pthread -o "$ledger"
"$ledger"
c++ -std=c++20 -I CasioEmuMsvc/src CasioEmuMsvc/tests/native_files_smoke.cpp -o "$ledger"
"$ledger"
c++ -std=c++20 -I CasioEmuMsvc/src CasioEmuMsvc/tests/stream_fairness.cpp -pthread -o "$ledger"
"$ledger"
rm -f "$ledger"
trap - EXIT
sdk="${ANDROID_HOME:-${ANDROID_SDK_ROOT:?Android SDK is required}}"
manager="$sdk/cmdline-tools/latest/bin/sdkmanager"
avdmanager="$sdk/cmdline-tools/latest/bin/avdmanager"
adb="$sdk/platform-tools/adb"
emulator="$sdk/emulator/emulator"
image='system-images;android-35;google_apis;x86_64'
"$manager" --install emulator "$image"
# GitHub-hosted Ubuntu exposes KVM. No software emulation fallback in CI.
sudo chmod a+rw /dev/kvm

# SDK tools and the emulator may otherwise use different Android user-home
# defaults. Share one fresh, absolute AVD directory and verify both the
# definition and the emulator's discovery of it before trying to boot.
avd=casioemu-webview-test
avd_home=$(mktemp -d "${RUNNER_TEMP:-${TMPDIR:-/tmp}}/casioemu-avd.XXXXXX")
export ANDROID_AVD_HOME="$avd_home"
export ANDROID_SERIAL=emulator-5554
pid=
cleanup() {
    local result=$?
    if [ -n "$pid" ]; then
        if (( result != 0 )); then
            # Capture application/renderer/linker errors while this synthetic
            # emulator still exists. Diagnostics must not mask the test error.
            timeout 10 "$adb" logcat -d -v threadtime -s \
                'CasioEmu:V' 'AndroidRuntimeSmoke:V' 'AndroidRuntime:E' \
                'chromium:W' 'linker:W' 'libc:W' 'DEBUG:E' 'ActivityTaskManager:I' 'DocumentsUI:D' \
                > android-logcat.log 2>&1 || true
            # Instrumentation saves the screen before restoring/finishing Game.
            # It exists solely in the fresh, synthetic debug app, not user data.
            if ! timeout 10 "$adb" exec-out run-as com.tele.u8emulator.debug \
                    cat files/android-ci-failure.png > android-failure.png 2>/dev/null ||
                    [ ! -s android-failure.png ]; then
                rm -f android-failure.png
            fi
        fi
        # Signal only the emulator process this script started, never an
        # unrelated device that might already use the same ADB serial.
        kill "$pid" 2>/dev/null || true
        wait "$pid" 2>/dev/null || true
    fi
    rm -rf -- "$avd_home"
}
trap cleanup EXIT
emulator_failure() {
    echo "::error::$*" >&2
    tail -n 80 android-emulator.log >&2 || true
    exit 1
}
printf 'ANDROID_AVD_HOME=%s\n' "$ANDROID_AVD_HOME" | tee android-emulator.log
if ! printf 'no\n' | "$avdmanager" create avd --force --name "$avd" --package "$image" \
        -p "$avd_home/$avd.avd" 2>&1 | tee -a android-emulator.log; then
    emulator_failure "Could not create Android AVD $avd"
fi
test -f "$avd_home/$avd.ini" && test -f "$avd_home/$avd.avd/config.ini" ||
    emulator_failure "Android AVD definition was not created in ANDROID_AVD_HOME"
avds=$("$emulator" -list-avds 2>>android-emulator.log) ||
    emulator_failure "Could not list Android AVDs"
printf 'Discovered AVDs:\n%s\n' "$avds" | tee -a android-emulator.log
grep -Fxq "$avd" <<< "$avds" ||
    emulator_failure "Android emulator cannot discover AVD $avd"
"$emulator" -accel-check 2>&1 | tee -a android-emulator.log ||
    emulator_failure "Android emulator acceleration check failed"

# Finish the test APK build before starting the emulator; a failing emulator
# must not be hidden behind compilation followed by a blind ADB timeout.
./gradlew -PandroidTestAbi=x86_64 :app:assembleDebug :app:assembleDebugAndroidTest :android-plugins:assembleDebug
"$adb" start-server || emulator_failure "Could not start ADB server"
devices=$("$adb" devices) || emulator_failure "Could not list ADB devices"
if awk -v serial="$ANDROID_SERIAL" '$1 == serial { found=1 } END { exit !found }' <<< "$devices"; then
    emulator_failure "ADB serial $ANDROID_SERIAL is already in use"
fi
"$emulator" -avd "$avd" -port 5554 -no-window -no-audio \
    -no-boot-anim -gpu swiftshader -no-snapshot -wipe-data >> android-emulator.log 2>&1 &
pid=$!
adb_device_ready() {
    local state
    state=$(timeout 5 "$adb" get-state 2>/dev/null) || return 1
    [ "$state" = device ]
}
adb_boot_finished() {
    local state
    state=$(timeout 5 "$adb" shell getprop sys.boot_completed 2>/dev/null) || return 1
    [ "${state//$'\r'/}" = 1 ]
}
wait_for_android() {
    local description=$1 check=$2 deadline=$((SECONDS + 300)) status
    while (( SECONDS < deadline )); do
        if ! kill -0 "$pid" 2>/dev/null; then
            if wait "$pid"; then status=0; else status=$?; fi
            pid=
            emulator_failure "Android emulator exited (status $status) before $description"
        fi
        if "$check"; then return 0; fi
        sleep 2
    done
    emulator_failure "Timed out waiting for $description"
}
wait_for_android 'ADB device' adb_device_ready
wait_for_android 'Android boot' adb_boot_finished
"$adb" shell input keyevent 82
# Like Android's own CTS window tests, acknowledge the OS's first-use
# immersive-navigation tutorial on this freshly wiped, script-owned AVD.
# It otherwise takes focus from Game during the real background/return test.
"$adb" shell settings put secure immersive_mode_confirmations confirmed ||
    emulator_failure "Could not acknowledge Android immersive-mode tutorial"
immersive_confirmation=$("$adb" shell settings get secure immersive_mode_confirmations) ||
    emulator_failure "Could not verify Android immersive-mode tutorial setting"
[ "${immersive_confirmation//$'\r'/}" = confirmed ] ||
    emulator_failure "Android immersive-mode tutorial was not acknowledged"
# Fresh synthetic test device, no live model provider or public updater traffic.
# The explicitly enabled plugin is exercised over loopback, which stays available.
# Airplane mode disables cellular data even when the phone service is still
# starting (or absent). Wi-Fi can stay enabled independently on Android.
"$adb" shell cmd connectivity airplane-mode enable || emulator_failure "Could not enable airplane mode"
"$adb" shell svc wifi disable || emulator_failure "Could not disable Wi-Fi"
adb_network_isolated() {
    local airplane wifi
    airplane=$(timeout 5 "$adb" shell cmd connectivity airplane-mode) || return 1
    wifi=$(timeout 5 "$adb" shell settings get global wifi_on) || return 1
    [ "${airplane//$'\r'/}" = enabled ] && [ "${wifi//$'\r'/}" = 0 ]
}
wait_for_android 'airplane mode and Wi-Fi off' adb_network_isolated
# Install only x86_64 debug artifacts from this build, preserving production ARM releases.
"$adb" install -r app/build/outputs/apk/debug/*-debug-x86_64-*.apk
for apk in android-plugins/build/outputs/apk/*/debug/*-x86_64-debug.apk; do
    "$adb" install -r "$apk"
done
"$adb" install -r app/build/outputs/apk/androidTest/debug/*.apk
"$adb" shell am instrument -w -r com.tele.u8emulator.debug.test/androidx.test.runner.AndroidJUnitRunner | tee android-instrumentation.log
grep -Eq '^OK \([0-9]+ tests?\)' android-instrumentation.log
