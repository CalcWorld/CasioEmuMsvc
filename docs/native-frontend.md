# CasioEmuMsvc native core and custom frontends

**English** | [简体中文](native-frontend.zh-CN.md)

The browser, desktop WebView, and Android WebView share the launcher, simulator, and debugger. Browsers connect to the native server through HTTP and WebSocket; WebViews connect to the host through IPC. Emulation runs in native C++ worker processes. See [startup and operation](../frontend/README.md), the [build matrix](native-build-matrix.md), and [protocol v1](protocol/native-v1.md).

## One native executable, multiple startup modes

The existing native executable target is retained. CMake builds the core as the CasioEmuNativeCore static library. The default desktop build still produces the same compatible executable, with arguments selecting the desktop, server, or worker process mode. The native server does not use the existing WASM target name, CasioEmuCore.

| Startup example | Behavior |
| --- | --- |
| `CasioEmuMsvc.exe` | The default Windows MSVC, Linux, and macOS desktop builds open the WebView. If the WebView build option is disabled, ImGui is used instead. |
| `CasioEmuMsvc.exe imgui=1` | Opens an ImGui desktop window. |
| `CasioEmuMsvc.exe headless=1 port=8796 model=<path>` | Runs the specified model directly, providing HTTP and WebSocket services. |
| `CasioEmuMsvc.exe headless=1` | Starts the server on port 8796 and waits for a client to select a model. |

By default, the server serves the embedded web assets from the executable. If `webroot` is explicitly specified, static files are read exclusively from that directory. When configured with `-DCASIOEMU_EMBED_FRONTEND=OFF` and no directory is specified, the standalone server provides only the HTTP API and WebSocket.

As before, models can be specified by `key=value` or positional arguments. Headless mode branches before the model selection window and ImGui are initialized. The native server and worker processes use the standard library's monotonic clock and do not initialize the SDL video, audio, or timer subsystems.

`max_instances=N` limits the total number of Workers managed by a single server process. Local, online, and prestarted models share the same limit. The default value 0 means unlimited. Reusing an instance does not occupy another slot, and instances that are starting or stopping occupy a slot until their process exits.

The native host scans model directories and manages connections. Since the native display, RAM, and other modules still share global state, each running model is launched in a separate process using the same executable and communicates with the host over a pair of anonymous pipes. Instances are reused by model directory. When stopping an instance, the host first instructs the child process to exit and waits for it to release its files. Each instance's memory, input, and pause state is isolated, at the cost of additional processes and local message forwarding.

The desktop WebView does not start the main HTTP/WS server for browser access. A server launched explicitly with `headless=1`, ImGui, and the desktop WebView do not share instances. Avoid opening the same save directory concurrently to prevent RAM, Flash, and snapshots from overwriting one another.

## Headless operation and shared data

- The [platform clock](../CasioEmuMsvc/src/Platform/Clock.hpp) provides a monotonic millisecond counter. The native service forwards input using model keycodes; desktop and WASM adapters also map platform input to model keycodes. The core handles the physical key matrix, each key contact's minimum press duration, and delayed release.
- [Buzzer state](../CasioEmuMsvc/src/Peripheral/BuzzerState.hpp) uses monotonic time to settle one-shot sound state when registers are read or written. Desktop SDL and the headless server share the period, duty cycle, rhythm, and one-shot sound deadline. A reset clears the sound state.
- The headless server does not require an audio device. The [simulator page](../frontend/packages/app/Device.vue) subscribes to the buzzer after a user key or pointer interaction and plays it locally through [Web Audio](../frontend/packages/renderer/buzzer.ts). It mutes when offline or disconnected and resubscribes upon reconnection. The standalone debugger window does not play sound. When multiple simulator pages with audio enabled connect to the same instance, each page plays sound independently.
- The [browser audio test](../frontend/test/buzzer-ui.mjs) uses Playwright and two idle ClassWiz models to check audio samples, reconnection recovery, and muting upon reset.
- TI MathPrint's wait-for-key call yields its execution batch when no input is available and waits for at most 500 ms. During that time, the server remains responsive to input and debugger requests. Resetting or restoring a snapshot clears the local wait deadline without changing the existing snapshot format.
- [Core](../CasioEmuMsvc/src/Core/) provides debug events, variable parsing, and process-wide shared state. Model memory markers describe only positions, lengths, and names; the frontends determine their display colors. Existing Gui headers retain their compatibility entry points. Shared state remains isolated by using a separate process for each model.
- The [graphics-free header test](../CasioEmuMsvc/tests/core_boundary_smoke.cpp) can be compiled with C++20, using only `CasioEmuMsvc/src` as the include path. The [buzzer protocol test](../frontend/test/headless.mjs) requires an idle ClassWiz II model. It starts the instance, pauses it, validates and restores the relevant registers, then stops the instance.

## Shared debugger tools

ImGui and the native server use the same underlying tool logic directly. UI windows and browser tabs hold only view state.

| Feature | Shared logic | Frontend responsibilities |
| --- | --- | --- |
| CPU, Code, Stack, breakpoints, address locking, and call history | Register write rules; interpreting program addresses and words/bytes by architecture; breakpoint counts, debug stops, locks, and call history; invalidating caches when ROM changes | Tables, scrolling, coloring, keyboard shortcuts, display and export formats |
| RAM, ROM, bitmaps, model memory regions | Observing absolute addresses without passing through the guest CPU's DSR or bus hooks; explicit edits use a separate path; shared memory sizes and ePS byte-order projection | Hex editor, write highlighting, and bitmap rendering |
| Hardware Controller | Raw Hz, exponential conversion, brightness range, buffering, PD, debug IRQ vectors, and ROM reload | Sliders, hints, and screenshot/recording/mirroring buttons |
| Variables, 5800P, QR, TI/ePS | Shared variable lookup and formats, 5800P directory parsing, QR state reads, TI/ePS debugger capabilities and trace; only CW/CW II declare QR capture support | Previews, options, links/copying, and specialized presentation |
| Snapshot | One shared persistent tree per instance; shared compatible format, import ID remapping, restoration, and invalidation notifications | Preview rendering, label input, file selection, and network chunking |
| Lifecycle | Events, debugger sessions, snapshots, call history, and disassembly state belong to the simulator, not to panes or browser tabs | Colors, window layout, and editor highlighting; some older device state remains process-scoped |

The MCP logical Code space writes ePS bytes in low-byte-first order, whereas the ImGui and HTML memory editors display them in high-byte-first order.

## Native host and server modules

The paths in this table are relative to [CasioEmuMsvc/src](../CasioEmuMsvc/src/).

| Module | Responsibility |
| --- | --- |
| Server/Transport/ | µWebSockets event loop, HTTP background tasks, connection backpressure, and compression |
| Server/CoreProcess.hpp, WorkerPipe.hpp | Creating worker processes, inheriting pipe endpoints, and reading/writing length-prefixed records |
| Server/WebServer.cpp | Starting the Headless main listener, handling exit and server restart |
| Server/AppRuntime.cpp | Managing the lifecycle of model directories, instances, service plugins, and routes, shared by both host types |
| WebView/Bridge.cpp | Forwarding resources, management requests, and instance data between desktop windows and the native runtime |
| Server/Plugins.cpp, PluginListeners.hpp | Reading plugin manifests and settings, loading plugins, managing service-plugin ports and reloading |
| Server/HttpRoutes.hpp, PanelResource.hpp | Routing, origin checks, request body parsing, HTTP error mapping, and panel resource responses |
| Server/LocalModels.hpp, ModelCatalog.hpp | Scanning, catalog indexing, model information, updating caches after edits, and merging running-state information |
| Models/ModelLibrary.cpp, LocalModelEditor.hpp | Model reads and writes, revision validation, firmware information, and package import/export. Callers do not need to construct HTTP requests. |
| Server/OnlineModels.hpp | Online authorization, catalog updates, reuse on launch, and logout cleanup |
| Server/InstanceManager.hpp, Instance.hpp | Worker process lifecycle, instance connections, key ownership, and directed responses |
| Server/Protocol.hpp | Message names, limits, request validation, and MessagePack array layouts |
| Server/Worker.cpp, Subscriptions.hpp | Handling commands on the emulation thread and sampling display and subscription data |

For example, when saving a model, the HTTP layer parses JSON, the local model service locks the entry, and the model library checks the revision and writes the file. After a successful save, the service updates its catalog and the panel version; running instances continue to use the layout loaded at startup. New protocol fields require corresponding updates to the native definitions, SDK, protocol documentation, and tests.

## Plugins

The launcher manages service-level and instance-level plugins in one place. Service plugins are loaded by the host and can be reloaded independently while keeping simulator instances running. Instance plugins are loaded by each worker process; after configuration changes, newly started or restarted instances use the new configuration. Debugger pages declared by plugins are supplied to the frontend along with the instance.

Service plugins can declare HTTP endpoints. In Headless mode, if a plugin's port is the same as the main server's port, it shares the main listener and its binding address. If the ports differ or the desktop WebView is used, the host listens on the local loopback address for plugin endpoints separately. See the [plugin documentation](../Plugins/README.md) for configuration details.

## Workers and networking

- By default, the server listens on `127.0.0.1:8796`. Use `host` and `port` to set the address and port. µWebSockets handles HTTP and browser WebSockets. Workers do not need to access the listening port.
- Each worker process inherits the read end of the command pipe and the write end of the data pipe. Each record starts with a four-byte little-endian length. The first command carries the local directory or online model package; subsequent records use MessagePack and internal response channel identifiers. The pipes are uncompressed. The worker exits after receiving a stop command or reading EOF.
- Pipe reads and writes run on separate threads, and browser connections are operated only by the uWS event loop. HTTP requests are handled by background threads and responses are returned through the event loop. If a connection closes early, any unsent response is discarded.
- See the [protocol documentation](protocol/native-v1.md#websocket-data) for compression and size thresholds on external connections. The web frontend and SDK continue to handle ordinary MessagePack messages.

## Android WebView host

The native `Game` Activity uses the system WebView. Android 7.0 (API 24) or later is required, and the system WebView must support AndroidX WebKit message listeners.

Message listener support determines only whether the host can establish communication. Rendering the calculator body and LCD also depends on layout. All frontends measure the available panel area using `ResizeObserver` and scale according to the model's aspect ratio. Regression tests check rendered dimensions in portrait and landscape to prevent cases where the image has loaded and LCD data is valid but the panel has zero size. Android 7.0 has been verified with WebView 101 and 116; 101 is not treated as the minimum version.

`AndroidRuntimeSmoke` uses an x86_64 test build and isolated test models, with the ExamplePlugin and MCP debug APKs also installed. In addition to the launcher path, it tests direct launches from model shortcuts. Binary or string transport is verified according to WebView capabilities. The recovery test that deliberately terminates the renderer runs only on API 29 or later.

```text
Game Activity / WebView
    │ AndroidX WebMessage + JNI (virtual HTTPS local resources)
    ▼
AppRuntime / Bridge / Catalog (host process)
    │ Binder carries only control information and two ParcelFileDescriptors
    ▼
WorkerService :emu_worker (not exported, separate process)
    │ Existing anonymous pipes and MessagePack Worker
    ▼
NativeSession / native emulation core
```

- WebViewAssetLoader serves `https://appassets.androidplatform.net/` and handles only in-app static assets and native panel resources. Management interfaces use the existing Bridge; actual frames use AndroidX ArrayBuffer (falling back to the existing Base64 transport if binary APIs are unavailable or reads fail), with an independent ID for each read request. Vue components reuse the same SDK, without requiring HTTP/WS or WASM.
- No port is open by default. Installed MCP service plugins are disabled by default; only after MCP is explicitly enabled in the plugin manager and the setting takes effect does it listen on its configured loopback port. Plugin port and collision behavior is unchanged.
- The launcher and simulator share a single WebView document. Returning to the launcher preserves its scroll position and filters and refreshes instance states. Versioned local model panels can reuse an in-app image byte cache of up to 12 MiB. Online models bypass that cache.
- Appearance supports system, light, and dark modes. The startup loading screen and status bar use the saved appearance preference.
- There is one simulator instance. By default, returning to the launcher allows the user to reenter or stop it; another model can be started after stopping completes. The debugger is embedded in the same page. Keys are released when the app goes into the background or loses focus. In the background, emulation pauses and persistent storage (RAM/PRAM/Flash) is saved immediately. Resuming respects the pause state from before the app entered the background. A normal stop waits for the core to exit and save normally, and a timeout is not treated as successful completion. If the system forcibly terminates the process, the last unfinished write is not guaranteed.
- Rotating the view or recreating the renderer is not equivalent to stopping emulation. The existing `com.tele.u8emulator.Game` component, `model_path` shortcut argument, and `u8emu://online-auth` authorization callback still use the original app entry points. Online authorization continues to use the Android HTTPS, device credential, and Keystore implementation and does not require an additional callback port.
- The production APK's applicationId, signing configuration, and external app-specific files directory remain unchanged. A normal in-place update should not erase existing `models`, RAM/Flash, snapshots, or configuration; retain the original signature and back up models. Separate debug packages use the existing `.debug` suffix and a data directory distinct from the release version. Debug plugin APKs also use a separate discovery action and do not conflict with release APKs of plugins with the same name.
- If the renderer process exits, it is recreated automatically once. If it exits again within 10 seconds, an error is displayed and retries stop. If the instance cannot be found during recovery and there is no corresponding model in the local catalog, the app returns to the launcher.
- Native prompts use translations from the APK's `assets/locales`, whereas the web frontend uses translations bundled at build time. Updating the app does not require overwriting or cleaning obsolete language files in the external directory.

## Connections and state

Each browser WebSocket or desktop IPC instance connection is bound to one instance, using MessagePack and automatically pushing complete frames. The desktop separates management requests from instance data. Large management requests are transferred in chunks; the frontend acknowledges instance data one packet at a time.

- Windows WebView2 prefers read-only shared buffers.
- Linux WebKitGTK and macOS WKWebView both use in-process `casioemu://app/_packet/<channel>` requests to read the current unacknowledged packet for a channel, with the frontend receiving an `ArrayBuffer`. Related Linux windows share a message handler; the host assigns each document an identifier and uses it to route script messages. When reading a packet, the host also checks the requesting window and `?view=<document identifier>`, rejecting requests from obsolete documents.

The host retains unacknowledged binary packets. If a read fails or the length does not match, it resends the current packet in Base64 and uses Base64 for the remainder of that connection. Binary bodies in ordinary IPC management requests can still use chunked Base64. Browser `.package` import and export continue to use HTTP binary requests and downloads, not WebSocket.

Native WebView hosts on Windows, macOS, Linux, and Android provide system file pickers through the `native-files` capability. When importing a `.package`, the host directly reads the selected file within the size limit (using an SAF document descriptor on Android) and retains the data from that one read for password prechecks and retries. The page receives only the name, size, encryption indicator, and temporary selection ID. The native business logic continues to enforce `model_transfer` and the existing 256 MiB import limit; the format, encryption, and import validation are unchanged. For exporting a `.package` or diagnostic logs, the host generates the data first and then writes it directly through the system save picker, without passing through a page Blob/Base64. Desktop writes use a temporary file in the same directory followed by replacement. Android follows the selected document provider's write and close results. Files generated by the page itself, such as screenshots and recordings, still use the existing download method. If a host does not declare this capability, the existing file picker and chunked IPC path remain available.

CPU debugging returns snapshots according to request IDs; reads, writes, and stepping are performed on the native emulation thread. Visible debugger panels subscribe to registers, memory views, stack frames, and other data. The server checks for changes at the specified frequency and rechecks immediately after writes and stepping. The debugger queries caps to determine supported memory spaces and tools, then reads data as needed for visible pages and refreshes them from their respective data sources. Code, ROM, and Flash share location information; the snapshot tree and compiler track changes independently. Breakpoints, locks, and tracing are independent of frontend lifecycle.

The host queues commands; the emulation thread executes them at safe points and generates read-only snapshots. Commands are handled even while paused. Keys are processed in order. Disconnecting releases keys held by that connection, while keeping the instance running. Upon reconnecting, the frontend resubscribes and obtains the full state.

Native desktop builds enable LCD temporal response by default. Android and WASM default to displaying the target brightness directly. The standalone WASM core can enable ghosting with `casioemu_core_set_lcd_ghosting(1)` or disable it with `0`. ImGui and standalone WASM do not read the server's LCD settings.

The display uses complete, numbered brightness frames. The default regular sampling rate is 60 Hz; the LCD frame rate cap and ghosting simulation can be adjusted in system settings. Both settings are persisted by the server and transmitted to all instances, without changing CPU speed or debugger subscription intervals. Slow connections retain only the newest pending display frame and the latest snapshot for each subscription; debugger request responses are queued separately.

## Frontend organization

The web frontend is located in `frontend/` at the repository root.

| Directory | Responsibility |
| --- | --- |
| `packages/sdk/` | Independent TypeScript client encapsulating the protocol, reconnection, and subscriptions, without depending on Vue or the DOM |
| `packages/renderer/` | Browser LCD rendering and status icons |
| `packages/app/` | Official Vue 3, TypeScript, and Vite frontend |

## Local model management

Directory and multi-file import use the same `POST /api/local/import-files` endpoint, honor the `model_transfer` switch, and have a native request limit of 256 MiB. The first line of the request body is UTF-8 JSON (`{"folder":"name","files":[["relative path",byte count],...]}`), followed by a newline and the concatenated raw file bytes in order. The native side parses the configuration in memory, validates it, then writes all selected files into a new directory according to their relative paths, including files not referenced by the configuration.

Deleting a local model uses `DELETE /api/local/models/{id}`. The directory name is checked only by the frontend, and the request does not contain a path. The server locates the model by ID, checks directory ownership and running state, and returns 409 if the model is running. Deletion removes the entire model directory and its save data.

HTTP import and export passwords are transmitted through `X-CasioEmu-Package-Password-Base64`, containing Base64-encoded UTF-8 bytes. This encoding is used only for transport in the request header; the package format does not change.

The launcher supports rescanning, editing, importing, and exporting. The editor performs revision checks on save to avoid overwriting external modifications. Traditional textures and SVG panels use the native model configuration. Export uses the desktop `.package` format and supports password protection. SVG models retain their compiled layout and interface resources; the separate original board.svg is not additionally packaged.

## Optional online model library

In builds supporting online models, open Online Models in the launcher, enter and save the service address, and then sign in.
As in ImGui, the address is stored in `online_api.cfg` and does not require startup arguments; leaving it empty clears the address.
When signed out, opening the panel or saving the address does not connect to the service. The online client uses the existing release build configuration.

Desktop WebView sign-in opens the system browser and temporarily starts a loopback listener to receive the authorization callback. That listener closes upon authorization, cancellation, or timeout. Headless mode uses the main server to receive authorization callbacks.

Online models are passed to native workers in memory only. They are not written into the model library and cannot be downloaded through the local export interface.
The browser launcher can reenter or stop running online models. After authorization, the native server uses the desktop version's secure credential storage and can restore the login after restarting under the same user, working directory, and service address. If secure storage is unavailable, the session persists only for the current process. Signing out stops all online instances, attempts to revoke remote device authorization, and clears local credentials; local models continue running. The online catalog merges running state by the provider's model ID, and repeated launches reuse existing instances. The provider catalog is fetched when switching to the online page or manually refreshing it; periodic refreshes read only the native server's cache.

## Startup notices

Opening or refreshing the model page displays the same copyright and license notices used by the desktop version. They can be dismissed or marked "Do not show again today."
"Today" is calculated using the browser's local date. The license can also be reopened from the bottom of the page.

The native server and ImGui share the same upstream GitHub stable-release checks, build-version comparisons, and one-hour cache,
without sending account credentials or model information. The browser only reads the server's results. The "Do not show again today" update preference is saved per release version and browser-local date,
without changing desktop preferences. A failed check does not affect the launcher and will not download or install anything automatically.
