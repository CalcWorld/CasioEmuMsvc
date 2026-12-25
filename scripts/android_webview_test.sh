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
echo no | "$avdmanager" create avd --force --name casioemu-webview-test --package "$image"
"$emulator" -avd casioemu-webview-test -port 5554 -no-window -no-audio \
    -no-boot-anim -gpu swiftshader_indirect -no-snapshot -wipe-data > android-emulator.log 2>&1 &
pid=$!
export ANDROID_SERIAL=emulator-5554
cleanup() {
    "$adb" emu kill >/dev/null 2>&1 || true
    kill "$pid" 2>/dev/null || true
    wait "$pid" 2>/dev/null || true
}
trap cleanup EXIT
./gradlew -PandroidTestAbi=x86_64 :app:assembleDebug :app:assembleDebugAndroidTest :android-plugins:assembleDebug
timeout 300 "$adb" wait-for-device
for i in $(seq 1 150); do
    [ "$("$adb" shell getprop sys.boot_completed | tr -d '\r')" = 1 ] && break
    sleep 2
done
test "$("$adb" shell getprop sys.boot_completed | tr -d '\r')" = 1
"$adb" shell input keyevent 82
# Fresh synthetic test device, no live model provider or public updater traffic.
# The explicitly enabled plugin is exercised over loopback, which stays available.
"$adb" shell cmd connectivity airplane-mode enable
"$adb" shell svc wifi disable
"$adb" shell svc data disable
# Install only x86_64 debug artifacts from this build, preserving production ARM releases.
"$adb" install -r app/build/outputs/apk/debug/*-debug-x86_64-*.apk
for apk in android-plugins/build/outputs/apk/*/debug/*-x86_64-debug.apk; do
    "$adb" install -r "$apk"
done
"$adb" install -r app/build/outputs/apk/androidTest/debug/*.apk
"$adb" shell am instrument -w -r com.tele.u8emulator.debug.test/androidx.test.runner.AndroidJUnitRunner | tee android-instrumentation.log
grep -Eq '^OK \([0-9]+ tests?\)' android-instrumentation.log
