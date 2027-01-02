# CasioEmuMsvc native build matrix

**English** | [简体中文](native-build-matrix.zh-CN.md)

Emulation is performed by native C++. HTML handles rendering, forwarding input, and issuing debugger commands; it does not replace the worker processes with WASM. The native core, `CasioEmuNativeCore`, does not link against desktop libraries. Desktop windows, ImGui, mouse and touch hit testing, audio output, screenshots, recording, and mirroring belong to the desktop adapter layer.

| Configuration | Result |
| --- | --- |
| Defaults: `CASIOEMU_BUILD_IMGUI=ON`, `CASIOEMU_BUILD_DESKTOP=ON`, `CASIOEMU_BUILD_SERVER=ON` | Windows, Linux, and macOS share the same startup arguments. Running without arguments opens the desktop UI; `headless=1` starts the server, which uses the same executable to launch worker processes. |
| Windows MSVC, Linux, or macOS desktop with the native server enabled | Opens the [local WebView](../frontend/README.md#desktop-windows) by default, using IPC without starting HTTP/WS. Use `imgui=1` to open the ImGui UI. Use `-DCASIOEMU_BUILD_WEBVIEW=OFF` to exclude the WebView host. Linux WebView builds require the development dependencies pkg-config, GTK 3, and WebKitGTK 4.1 (≥2.40). Frontend assets are embedded by default. |
| `-DCASIOEMU_BUILD_IMGUI=OFF` | Includes only the WebView desktop UI, server, and worker processes. Retains Sentry and excludes SDL, ImGui, and built-in Discord RPC. The separate DiscordRPC plugin remains available. Requires the native server and a supported WebView host. Requesting `imgui=1` returns exit code 2. This configuration is for standalone build verification; release packages use the default configuration. |
| `-DCASIOEMU_BUILD_DESKTOP=OFF -DCASIOEMU_BUILD_SERVER=ON` | Builds only the native core and server. Does not require SDL, SDL_image, ImGui, the desktop launcher, or plugin implementations. The server can be started without `headless=1`. |
| `-DCASIOEMU_BUILD_DESKTOP=ON -DCASIOEMU_BUILD_SERVER=OFF` | Retains the desktop UI and debugger, without native HTTP/WS. Does not require Node.js or a web asset distribution directory. Desktop online models and updates are still supported. |
| Both disabled | No application target; CMake explicitly rejects this configuration. |
| Android | Gradle packages the native shared library and web assets. Uses the [system WebView](native-frontend.md#android-webview-host) and a separate worker process, without building SDL or ImGui. |
| Emscripten | [WEB and CORE_WEB](../CasioEmuMsvc/web/README.md) share the WASM core and Vue debugger, without building the native server, SDL, or ImGui. |

When the native server is enabled, CMake uses Node.js 22.12+ and npm by default to build and embed the web assets. Configure with `-DCASIOEMU_EMBED_FRONTEND=OFF` to remove this dependency. An explicit `webroot` can still be specified at runtime.

The root project builds the host and plugin loading interfaces. To use plugins, build them separately and install them alongside the executable, following the [plugin build instructions](../Plugins/README.md).

The desktop executable initializes Sentry before dispatching to WebView, ImGui, Headless, or worker mode. Each process shuts down its own SDK and uses a tag identifying its process role. Before offline testing, set the environment variable `CASIOEMU_DISABLE_SENTRY=1`; child processes inherit it. Windows uses a local MiniDump when Sentry is disabled or initialization fails. Server-only builds do not link Sentry.

Server-only example:

```sh
cmake -S . -B build-server -DCASIOEMU_BUILD_DESKTOP=OFF -DCASIOEMU_BUILD_SERVER=ON
cmake --build build-server --config Release -j
./build-server/CasioEmuMsvc/CasioEmuMsvc port=8796 models=/path/to/models
```

The server's listening address, WebSocket protocol, and web packaging are unchanged. Use copies of model directories for testing; avoid multiple processes writing to the same save directory. SNAP v1 remains compatible, and desktop BMP previews and web LCD previews can still read each other's data.

## Network dependencies

Server builds use CMake 3.18 or later. Git submodules pin the versions of µWebSockets, zlib, and the libuv dependency used on Windows. µSockets is pinned by a submodule of µWebSockets.

If these dependencies have not yet been initialized in an existing repository, run the following commands from the repository root. On non-Windows platforms, libuv may be omitted. A repository with all submodules already initialized recursively does not need to repeat this step.

```sh
git submodule update --init CasioEmuMsvc/third_party/uWebSockets CasioEmuMsvc/third_party/zlib CasioEmuMsvc/third_party/libuv
git -C CasioEmuMsvc/third_party/uWebSockets submodule update --init uSockets
```

The [main project's CMake configuration](../CasioEmuMsvc/CMakeLists.txt) builds these sources directly, without downloading these dependencies at configure time.

## Regression tests

- Start the server, install the frontend dependencies, and run `node frontend/test/ws-compression.mjs "fx-991CN X_emu"`. Specify an idle model directory. The script checks negotiation, RSV1, decompression, bidirectional messages, and fallback when the extension is not used, then stops the test instance.

- On Linux without SDL, SDL_image, or ImGui source code, development headers, or libraries, prepare the core dependencies and build the server-only configuration from an empty build directory. Check compilation dependencies, the linker map, unstripped symbols in the native core and server, and ELF dynamic dependencies.
- After installing frontend dependencies, run `python3 CasioEmuMsvc/tests/native_server_smoke.py BUILD/CasioEmuMsvc/CasioEmuMsvc --server-only`. It uses generated CWII, SVG, and 5800P configurations and zero-filled test ROMs in a temporary directory to verify HTTP/WS, key states, snapshots, the buzzer, and automatic saving. It does not access user models.
- For a Linux Ninja desktop build, enable `-DCMAKE_EXPORT_COMPILE_COMMANDS=ON`. Run `python3 CasioEmuMsvc/tests/desktop_render_smoke.py BUILD`. It links a separate probe from the original target, verifies actual skin and ImGui rendering and input in an offscreen SDL window, and does not modify the release executable.
- Build Windows and WASM with their respective toolchains. Linux offscreen testing cannot replace native Windows runtime, Android touch, or WASM runtime regression tests.

## Desktop window lifecycle regression tests

`CasioEmuMsvc/tests/window_lifecycle.cpp` can be compiled and run independently with C++20. It covers the renderer restart interval and the rules for intentional closing, unexpected closing, and exiting the application. The test uses assertions; do not define `NDEBUG` when compiling it.

On Windows, start an idle WebView2 launcher with remote debugging enabled and set `WEBVIEW_CDP` to the debugging address. After installing Playwright, run `node frontend/test/windows-webview.mjs "<model directory A>" "<model directory B>"`. The second model is optional. When specified, two different models are launched simultaneously, the first window is closed and reopened repeatedly, and the script verifies that both instances can be stopped independently.

## WebKit desktop regression tests

The existing Linux and macOS build jobs run `CasioEmuMsvc/tests/webkit_smoke.py` after installing the release plugins. The script copies the frontend from `CasioEmuMsvc/frontend/dist` in the build directory to a temporary directory, injects a test script, and generates test firmware. A loopback HTTP endpoint receives test progress only; model startup, keys, and LCD data still use actual desktop IPC. In the temporary configuration, the test disables ghosting and sets 30 FPS, checks the launcher settings page, and then verifies the panel, changes to the LCD on key press, restoration of the display on key release, the standalone debugger, and stopping the instance when its window is closed.

- Linux requires the simulator window to receive at least 3 binary packets and the debugger window at least 1. The test checks the type and length of each packet and fails if it encounters an invalid packet or a Base64 fallback.
- macOS records the simulator window's transport method and allows Base64 fallback.

```sh
# Linux: requires Xvfb, xauth, and dbus-run-session
xvfb-run -a dbus-run-session -- python3 CasioEmuMsvc/tests/webkit_smoke.py build/CasioEmuMsvc/CasioEmuMsvc build/CasioEmuMsvc/frontend/dist
# macOS: run in a graphical session
python3 CasioEmuMsvc/tests/webkit_smoke.py build/CasioEmuMsvc/CasioEmuMsvc.app/Contents/MacOS/CasioEmuMsvc build/CasioEmuMsvc/frontend/dist
```

On failure, check `webkit-logs/host.log` and any available desktop screenshots. The test program and temporary page are not included in the packages.

## Android build and distribution

Requires JDK 21, Node.js 22/npm, Python 3 (for testing and packaging), Android SDK 35, Build Tools 35.0.1, NDK 27.3.13750724 (r27d), and CMake 4.1.2. Gradle automatically builds the Vite frontend and assets. Debug native code retains debug symbols and enables `-O2` to facilitate testing real-time input.

```sh
./gradlew :app:assembleRelease :Plugins:android:assembleRelease
python3 scripts/package_android.py --sha "$(git rev-parse --short HEAD)" \
  --sdk "$ANDROID_HOME" --host-output app/build/outputs/apk/release \
  --plugin-output Plugins/android/build/outputs/apk --output packages
```

The host APK is available for ARM64, ARMv7, and as a universal build containing both ABIs; it does not bundle optional plugins. The packaging script checks APK signatures, each ABI, assets, ELF alignment, and ZIP 16 KiB alignment. Each plugin supporting Android is distributed as a separate universal APK. Restart the emulator after installing a plugin to inspect and configure it in the plugin manager. Only plugins declaring ABI 1 with android in platforms are loaded.

### Android verification

`scripts/android_webview_test.sh` builds and installs the Debug host, all plugins declaring Android support, and the instrumentation APK on a fresh Android 35 x86_64 emulator with KVM. This test ABI is not included in production APKs. The tests use generated synthetic models and verify the actual Activity/WebView, binary IPC, LCD/input, DivKit, starting and stopping the MCP listener, background saving, and rebuilding the Worker when switching models. Real ARM64/ARMv7 devices still need testing for upgrades, shortcuts, authorization in an external browser, system document providers, recording, multitouch, input methods, and vendor-specific WebView and background behavior. Static APK inspection cannot replace actual runtime tests.

## Shared debugger regression tests

When building a Linux Ninja Release configuration, enable `-DCMAKE_EXPORT_COMPILE_COMMANDS=ON`. The following tests generate temporary model data and do not read user ROMs:

```sh
python3 -B CasioEmuMsvc/tests/desktop_render_smoke.py BUILD
python3 -B CasioEmuMsvc/tests/d1_local_regression.py BUILD
python3 -B CasioEmuMsvc/tests/native_server_smoke.py SERVER_BUILD/CasioEmuMsvc/CasioEmuMsvc --server-only
python3 -B CasioEmuMsvc/tests/d1_native_regression.py SERVER_BUILD/CasioEmuMsvc/CasioEmuMsvc
```
