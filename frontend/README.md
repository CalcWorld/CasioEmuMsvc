# HTML launcher and native emulator

**English** | [简体中文](README.zh-CN.md)

On Windows, use the x64 Developer PowerShell for Visual Studio 2022 and run the following commands from the repository root. CMake, Node.js 22.12 or later, and npm are required. For other platforms, see the [native build matrix](../docs/native-build-matrix.md).

```powershell
cmake -S . -B out/build/x64-Release -G "Visual Studio 17 2022" -A x64 -DBUILD_EXECUTABLE=ON
cmake --build out/build/x64-Release --config Release --parallel
```

Place the model directories under `out/build/x64-Release/CasioEmuMsvc/Release/models/`. The default build installs frontend dependencies, compiles Vue, and embeds gzip-compressed resources in the executable. There is no need to copy the frontend directory when distributing the application. The following commands start a standalone service with the Release directory as the working directory.

```powershell
Push-Location .\out\build\x64-Release\CasioEmuMsvc\Release
try {
    .\CasioEmuHeadless.ps1 port=8796
} finally {
    Pop-Location
}
```

### Desktop windows

In the emulator window, press `F12` to save an LCD screenshot or `Ctrl+F12` to start or stop recording. The shortcuts share recording state, scale, and background color with the Hardware tab in the same window. A browser may reserve these shortcuts; the buttons in the Hardware tab are still available.

The default desktop builds for Windows MSVC, Linux, and macOS use the HTML launcher. Add `"model=models/fx-991CN X_emu"` to open a model directly, or use `imgui=1` to enter the native ImGui interface. Desktop builds without WebView use ImGui. Desktop builds with `CASIOEMU_BUILD_IMGUI` turned off support only WebView and service modes.

The Factory Test Mode checkbox in the debugger's Hardware tab reads and writes `hardware.factory_test`, calling `configure("factory_test", 0)` or `configure("factory_test", 1)`. Ordinary keyboards emulate KI3 and KI4. TI MathPrint in real-hardware mode switches diagnostics and sends 0xfe. EPS, TI MultiView, and non-real-hardware TI MathPrint models that already use emulated keys omit this field. TI MathPrint snapshots restore diagnostic state; ordinary models retain the current setting. F11 in the web interface is still used for code debugging.

The Options menu on model cards in Local Models and Recent Models opens the editor or export dialog. Windows and Linux desktop windows can also create shortcuts. The default shortcut name comes from the model, and a custom icon path may be specified. Existing shortcuts with the same name are not overwritten. Windows can also reveal the model directory in File Explorer. Regular browsers do not offer these system operations.

Desktop windows use in-process resources and IPC, without starting the main HTTP/WS service. When Windows WebView2 supports shared buffers, it receives instance data through a read-only mapping. Linux WebKitGTK and macOS WKWebView both read binary packets through the in-process `casioemu://app/_packet/<channel>` resource. Base64 is used as a fallback when binary transfer is unavailable.

All windows share the emulator instances of the current desktop. A `headless=1` service started in another process does not share those instances. During online authorization, a temporary loopback callback port allocated by the operating system is bound and closed when authorization finishes. When [MCP](../Plugins/README.md#mcp) is enabled, it listens on `127.0.0.1:8796` by default. In Headless mode, matching ports reuse the main service's address and port; different ports listen independently on loopback only. Confirming closure of the launcher closes all emulator windows and stops all instances. Closing an individual emulator also closes its debugger window and retains its instance by default.

"Stop instance on close" applies only when the user closes an emulator window. If the rendering process exits unexpectedly, the host attempts to reload the page. If another unexpected exit occurs within 10 seconds, the host closes the faulty window and retains the instance, which can be reopened from the launcher. Exiting the whole application also stops its instances.

Browsers and desktop WebView share the launcher's System Settings. Appearance follows the system by default, or can be fixed to light or dark mode. Changing appearance does not change the calculator panel, LCD, or screenshot colors. Language, appearance, checking for updates at startup, key vibration, buzzer volume, and the preference to stop an instance when closing its emulator window are saved in the current client's local storage. Preferences synchronize between same-origin windows. In browsers, automatic stopping requires the launcher page that opened the emulator popup to remain open. Desktop WebView hides the default browser context menu; input areas show only common editing commands supported by the platform, while the emulator and debugger retain their custom menus. Floating and docked modes are switched directly in the embedded debugger panel. Key vibration is enabled by default in browsers that support vibration and in Android WebView. Setting the volume to 0 mutes sound without interrupting progression of the emulator's buzzer state.

The desktop launcher remains the same window while editing a model and asks whether to discard unsaved changes before closing. Opening an already-open emulator, standalone debugger, or LCD window again restores the corresponding window. Regular web links open in the system browser; online sign-in uses a separate authorization window.

Desktop window identity and parent-child relationships are managed by [WindowManager.hpp](../CasioEmuMsvc/src/WebView/WindowManager.hpp). The host adapters create native windows, handle popups, and restore minimized windows. The frontend requests activation of a target window through [host.ts](packages/app/host.ts). Before closing the launcher, the host dispatches the cancelable `emu-before-close` event to the page, which can call `preventDefault()` to keep the window open.

macOS uses the system AppKit and WKWebView. The WebView host requires macOS 11.3 or later. Both WebView and ImGui use the application bundle's `Contents/MacOS/` as their working directory and read its `models/` directory by default. WebView also supports a different model directory via `models=/path/to/models`.

Windows MSVC uses a pinned WebView2 SDK version and requires the Microsoft Edge WebView2 Runtime at runtime. Linux uses GTK 3 and WebKitGTK 4.1 (≥2.40; the Debian/Ubuntu build package is `libwebkit2gtk-4.1-dev` and the runtime package is `libwebkit2gtk-4.1-0`). When Linux WebView is enabled, missing pkg-config, GTK 3, or a WebKitGTK development package meeting the version requirement causes CMake configuration to fail. Use `-DCASIOEMU_BUILD_WEBVIEW=OFF` to exclude the host; a pure service does not need these desktop libraries.

### Standalone service

The desktop WebView enables the web inspector in Debug builds and disables it in Release builds (this can be set explicitly starting with macOS 13.3). On Windows, the desktop application disables occlusion throttling, background rendering degradation, and background timer throttling for its own WebView2 to reduce refresh latency during remote control. Minimizing still hides the page, suspends debug subscriptions, and requests reduced memory usage when supported by the runtime. Windows Release also disables WebView2 browser shortcuts such as reload, print, and save as. Text editing, calculator key bindings, and the emulator debugger remain available. Independent browsers manage their own shortcuts.

Embedded web pages are used by default. Configure with `-DCASIOEMU_EMBED_FRONTEND=OFF` to skip Node.js and the frontend build. In that case, the standalone service provides only the API and WebSocket, and desktop WebView requires an explicitly specified web directory.

During development, run `npm.cmd --prefix frontend run build` from the repository root to generate `frontend/dist`. If dependencies have not been installed, run `npm.cmd --prefix frontend ci` first. Pass `webroot=<absolute path to that directory>` when starting the desktop or service. After rebuilding the web pages, refresh to see the changes without relinking the EXE. An explicit directory completely replaces embedded resources, and missing files return 404.

For example, `.\CasioEmuMsvc.exe headless=1 host=0.0.0.0 port=8796 max_instances=6` listens on all IPv4 interfaces, allowing up to six local and online instances combined. Omitting `max_instances` or setting it to 0 removes the limit. By default, the service listens only on 127.0.0.1. The service has no built-in access authentication. Online models are restricted to direct local connections.

**Deployment boundaries**

A reverse proxy must cover all pages, HTTP APIs, MCP, and WebSocket handshakes. Validate Origin for browser requests and restrict direct access to the upstream port. Binding only to loopback does not prevent another website from initiating requests from a local browser. If Python is enabled, clients that can access the debugger can execute scripts with the service account's permissions. Do not expose an unprotected service to untrusted clients.

Open the [local launcher](http://127.0.0.1:8796/). Search by name, directory, or series and click a card to open an independent calculator. The browser decides whether to use a popup or tab. If it blocks popups, the calculator opens on the current page.

- By default, the service reads `models` in the working directory, or looks for `models` beside the EXE if that directory is missing. It scans one level of subdirectories at startup. A custom directory can be specified with `models=<directory>`. Local editing, rescanning, and password-protected package import and export are supported. Online models require a build with online functionality; signing out stops all online instances.
- A local model's Options menu supports editing, exporting, and deleting. Confirm deletion by entering the full directory name. If an instance is still running, the launcher stops it and waits for it to exit; a stop failure or timeout cancels deletion. The native backend deletes the model directory and its saves; WASM deletes only the copy in the browser.
- Start the HTML service with `model_transfer=0` (for example, `CasioEmuMsvc headless=1 model_transfer=0`) to disable all local model import methods and `.package` export. The launcher hides these actions, and the server rejects direct requests. Omitting the argument or setting it to `1` leaves them enabled. This does not affect launching, editing, or rescanning existing models, online models, or ImGui.
- Add `"model=models/fx-991CN X_emu"` to launch a model at startup. Different model directories start separate windowless child processes of the same EXE. Reopening a directory connects to its existing instance. The instance continues running after the page closes; click Stop in the launcher to stop it. Avoid opening the same save in the desktop interface at the same time.
- The service binds to local port 8796 by default. Override defaults with `host=<address>`, `port=<port>`, or `webroot=<web directory>`. An explicitly specified `webroot` must be a valid directory and should contain only publicly readable static files.
- During development, run `npm.cmd --prefix frontend run dev` in another terminal. Vite proxies API, panel, and WebSocket requests to port 8796. To test online models, open http://127.0.0.1:8796/ directly. The sign-in callback always uses the 127.0.0.1 address on the service's listening port. A reverse proxy should preserve the external Host header or set X-Forwarded-For so that the service does not mistake a local proxy for a direct connection.

## Diagnostic logs

- The Windows Release desktop application uses the GUI subsystem (no separate console window); desktop Debug retains terminal and file output. The `CasioEmuHeadless.ps1 [arguments...]` script in the distribution directory passes `headless=1` by default, keeps the caller's working directory, and waits for the service to exit. Pressing Ctrl+C saves and shuts down the service normally. If it has not exited within 10 seconds after interruption, the script forcibly terminates the service process tree that it started, and unsaved data may be lost.
- The host logs WebView navigation failures, renderer process exits, resource and IPC errors, and available exit codes or signals when a worker exits unexpectedly. If Android receives only a Binder disconnection notification, it notes that no exit status was received.
- The main Headless service writes to the terminal by default; add `log_file=1` to save a host log file as well. Whether or not host file logging is enabled, emulator Workers write independent `worker-<instance ID>-<PID>.log` files in the session directory (a suffix is added when a PID is reused). Desktop hosts write `host.log`. Each line includes time, level, module, and instance. Release uses Info and Debug uses Debug. Android also writes to Logcat and the application's internal log directory; WASM continues using the browser console.
- The `logs/` directory in the working directory is preferred. If it is unavailable, the host tries Windows LocalAppData/CasioEmu/logs, macOS Application Support/CasioEmu/logs, or Linux XDG_STATE_HOME/casioemu/logs (default ~/.local/state/casioemu/logs). Each host process has a separate `session-...` directory, and Workers use the host's actual absolute path. The application can start even if neither location is available. Providing a writable `logs/` directory for the unprivileged service account enables file logging.
- Each log file is limited to 5 MiB, with three historical rotated files retained. Each host session retains the three most recent groups of exited Worker logs, and the log root retains the three most recent finished sessions. Active hosts, active Workers, and sessions that still contain active Workers are not removed. Completion time is recorded on normal completion or when the host waits for a Worker to exit. Unexpected exits that cannot be observed directly are ordered by the time they are first confirmed to have exited, not their start time.
- System Settings can export `CasioEmu-diagnostics.txt`. Native desktop hosts can also open the actual log directory. Exports include only the current host session and the three most recent finished sessions, not other active hosts. They do not include ROM, RAM, original configuration files, authorization or package passwords, tokens, raw plugin output, or crash dumps. Headless also provides anonymous downloads from the fixed `GET /api/settings/logs/export` endpoint, which does not accept file paths. Reading the log snapshot does not block log writing for a prolonged period; the merged text is limited to 8 MiB, with truncation or missing records marked in the file.
- Unified diagnostics use pinned spdlog v1.15.3 (MIT, with bundled {fmt}). Run the usual `git submodule update --init --recursive` after cloning. See `CasioEmuMsvc/tests/diagnostic_logging.py` for independent logging regression tests.

## Localization

Change the language in System Settings. Same-origin emulator and debugger windows update together. The selection is stored in the browser. The first visit matches the browser's language and falls back to English if no match is found. Android native prompts read the same .lc files from the APK and remember the manually selected language for use before WebView starts. If no language has been selected manually, they follow the system language. Desktop locale.txt is unaffected.

The Vite build reads `CasioEmuMsvc/locales/*.lc` and `CasioEmuMsvc/icon.ico` directly from the repository. Reuse existing desktop keys whenever possible. Web-specific strings belong under `Web.*` in each file, before the final placeholder2. Vue components import `t` from `./i18n`, for example `t('CodeViewer.Pause')`. Basic key-value strings and native escaping are supported; plural rules and printf formatting are not yet integrated. After changes, run `node --test frontend/test/locale.mjs` and rebuild the frontend.

## Operation

Local model titles use the name in the configuration. The version line displays "ROM version · identified name"; multiple candidates are separated by " / ", and all are searchable. After replacing a ROM manually, click Rescan to refresh identification results. Clicking a candidate name in the editor fills the name field; the configuration is modified only after saving.

- Models can be operated with the left mouse button, touch, or a physical keyboard. Keyboard shortcuts use keyname from the model configuration; unbound keys can still be clicked. Duplicate bindings use the first match. Shortcuts reserved by the browser or operating system may not reach the page.
- A key is shown in inverse colors while pressed and restored on release. Pressing with a mouse, finger, or stylus, then sliding outside the key and releasing, locks the key. Right-clicking with the mouse also locks it. Tapping again unlocks it. Mobile devices support multi-touch; long pressing does not lock keys.
- Use the menu button in the emulator title bar to release keys, adjust size, or open the debugger panel. In size adjustment mode, use the slider or a two-finger gesture to scale from 90% to 130%. Click ✓ to resume key operation. The scale is saved locally per model.
- The debugger's Instance tab allows adjusting the font size (7–21 px, default 13 px), with register cells and code line spacing adjusting accordingly. Debugger windows on the same site share the font size, which persists after restart.
- The debugger's Instance tab provides separate floating-window opacity settings for interacting with the debugger and the emulator. Docked and standalone windows remain opaque.
- WebView shows an in-page confirmation dialog when closing the launcher. When "Stop instance when closing the emulator window" is enabled, returning from the emulator or closing its native window also requires confirmation. When closing an emulator browser tab directly, the browser's leave-page prompt is used; the browser decides whether to show it. The browser launcher intercepts leaving only if the editor has unsaved changes. Pause and reset are on the Watch tab.
- The embedded debugger panel floats the first time it opens. Drag the title bar to move it and the lower-right corner to resize it; it can be collapsed or docked. Drag the divider after docking to adjust the width or height. Models in the same browser share floating position, size, docking mode, and horizontal and vertical docking ratios. A standalone window is preferably opened beside the emulator, but actual placement depends on the browser and available screen space. If popups are blocked, the embedded panel is shown automatically.
- Input events are sent to the native backend immediately. The core handles each key contact independently, without artificial inter-key gaps or delayed dispatch; short presses still respect the model's per-contact minimum press duration. Pressed states can overlap for key combinations, and firmware responses to multiple keys depend on the model.

## Plugin management

The launcher lists native plugins installed on the server in Plugin Management. The enable or disable button at the lower-right corner of a card saves the state directly. Settings opens a separate dialog; canceling discards the edits from that dialog.

When instance plugin changes affect running models, you can confirm restarting the listed instances. A restart preserves the original ID and automatically reconnects the emulator and debugger; temporary debug state is lost. Service plugin changes require reloading that plugin; running instances are unaffected. Selecting Later only saves the settings; click ↻ on the card to confirm reloading it later.

Refreshing the list only rereads manifests. Standalone and embedded debuggers use the same plugin tabs, which can be docked in both. The DivKit renderer loads on demand when opening a DivKit tab for the first time; plugin cards and data are supplied by the current emulator instance. `emu.code-editor`, `emu.console`, and `emu.command` are supported. In the example plugin, enter register names and press Ctrl+Enter or Cmd+Enter to start monitoring.

After [installing plugins](../Plugins/README.md), ExamplePlugin is enabled by default. Select a register in the debugger and click Refresh to sample it. Reset clears the counter only for that instance. The desktop DiscordRPC plugin is enabled by default; its management page lets you choose whether to display the model name, timer, and repository button. PythonPlugin is disabled by default. After enabling it, use Ctrl+Enter or Cmd+Enter to run a script, or Enter in the lower input field to execute a single command. MCP is disabled by default. Once enabled and reloaded, point a client that supports Streamable HTTP at `http://127.0.0.1:8796/mcp`. Tools are read-only by default. See [native service plugins](../Plugins/README.md) for details.

## Debugger split view

- Drag tabs onto a tab bar to reorder them or move them between groups. Drag a tab to any edge of a content area to split in that direction, or drop it in the center of another group to join that group. An empty group is removed automatically after its last tab moves out.
- The layout menu at the upper-right of each group provides splits in four directions, merging all panels, and restoring the default layout. Merging preserves the custom order; restoring defaults uses the native window order. Drag the divider to adjust the ratio.
- The browser saves groups, ratios, order, and selected tabs according to the available tab set. Standalone windows and embedded panels of similar models share the last saved layout, while already-open windows operate separately. When space is insufficient, groups are temporarily merged for display and automatically restored when enough space becomes available. Corrupted storage records fall back to the default layout.
- Each visible page refreshes independently. Only the panel currently being operated handles its page shortcuts. Navigation selects the group containing the target. Tab content remains in a stable component instance, so moving a tab does not rebuild its editor. Collapsing the floating debugger panel preserves drafts and browsing positions while suspending debug subscriptions. Closing the panel or refreshing the page discards unsubmitted drafts.
- The [layout implementation](./packages/app/docking.ts) and [browser tests](./test/docking-ui.mjs) cover multilevel splits, dragging, dividers, narrow-screen collapsing, focus, navigation between groups, invalid layouts, and restoration. Tests must point `EMU_URL` at an isolated service that uses copies of the models.

## Live updates

The launcher checks the local model list every 2.5 seconds. If the previous request is still pending, the current poll is skipped. Refreshes triggered by starting, stopping, saving, and other operations are coalesced into the next request. Popup ownership is determined by the instance ID of the current page. If a popup is manually switched to another instance, stopping the original instance does not close the current window.

The LCD ghosting simulation and LCD frame rate limit in System Settings are saved by the native service in `config/lcd.json` under the working directory and take effect for both running and newly launched instances. Ghosting is enabled by default on desktop. Disabling it directly displays the current target brightness while retaining the LCD background and scan effects. Available frame rates are 15, 30, 60, 90, 120, and 144 FPS. Keypresses, resets, and debug state changes may trigger additional updates. Recording still targets 30 FPS.

The launcher, emulator, and debugger panel are loaded on demand. Large model lists mount only thumbnails near the viewport. Labels and breakpoint hit records are presented in blocks, and ROP hexadecimal output renders only the visible area and neighboring rows. Hiding a debugger page retains filters, browsing position, and editing drafts while releasing row elements in the memory and code pages.

LCD and status bar sampling defaults to 60 Hz. In the active split pane, registers, PC, memory, variables, and the Watch tab's call stack subscribe at 60 Hz; other visible split panes use 30 Hz. Breakpoints and address watches use 30 Hz, while the function calls page and ePS trace use 10 Hz. The server pushes only changed snapshots. Writes and single steps still update while paused. Switching tabs, hiding the page, or disconnecting releases subscriptions. The code page shows the global and local labels to which its first row belongs. Virtual lists accumulate fractional-row displacement for fine scrolling. Scrolling reuses prefetched memory ranges; ROM and disassembly are updated on demand. Each connection provides 32 subscription slots. The code, ROM, and Flash pages share one PC/LR subscription. Snapshot lists and compiler status update on initial subscription and when their respective data changes; ordinary single steps do not trigger another read.

## CPU debugging

Watch corresponds to the register area of the native Watch window and provides pause, resume, single step, and reset. When paused, click a writable register, enter a hexadecimal value without 0x, and press Enter or move the focus away to write it; press Esc to cancel. Switch to Instance to see the model, CPU architecture, execution state, LCD dimensions, frame sequence number, and key codes. Green marks registers changed by the most recent operation. Clicking single step executes one instruction and remains paused. Multiple windows share the same core, so resets, writes, and execution control affect all windows.

Some models enter hardware standby while waiting for a keypress and may not be able to single-step at that point. To start from boot code, reset while paused, then single-step into the first instruction. Reset resets the current execution state. Watch can display the call stack and stack memory; ePS provides instruction tracing.

Code supports disassembly, navigation to addresses, search, and export. Click the dot at the start of a row to toggle an execution breakpoint, right-click to open breakpoint settings, and click a branch target to follow the reference. F5 pauses or resumes, F10 steps over, F11 steps into, Shift+F11 steps out, Ctrl+G goes to PC, Ctrl+F searches, and F3 finds the next match. Use the page buttons for keys reserved by the browser.

The Hardware tab can capture a PNG with the status bar, pop out a standalone LCD, adjust scale and background color, record the screen, set CPS, and reload ROM. nX additionally provides flicker threshold, brightness, buffer, PD, and interrupt controls. Video recording uses browser MediaRecorder; the output format is determined by the browser, and the frame count is based on images submitted at approximately 30 frames per second. Recording continues while switching tabs. Stop recording and save the file before closing the debugger window.

On the Snapshot tab, select the root or a node to save a branch. Right-click a node to save a child node, load it, or delete the subtree. The core saves snapshots automatically to `snapshots.snapshot` in the model directory, so routine operations do not require uploads or downloads. To move snapshots to another machine, export a single node, a subtree, or all snapshots, then import them on the same model and ROM. Importing retains existing branches.

The QR code tab shows the current content, version, byte count, and history. When using a REAL ROM, keep the QR code tab visible and display the pages in sequence to complete multipage capture. Complete content can be copied, and HTTP or HTTPS links can be opened.

The Variables tab displays the real and imaginary parts, original hexadecimal values, and addresses according to the model. Click an address to go to memory. The context menu of mapped memory can open the Bitmap tab, where the starting point and row width can be adjusted in bits. The Files tab of the fx-5800P browses directories; click a filename to copy its six-digit hexadecimal address, or click an address to open it in PRam.

The Function Calls tab can filter by the caller's return address and the called function's address. Click the count to view each call's arguments and historical stack; click an address to go to Code. Recording follows the instance and continues when switching tabs. Starting a new recording clears the previous records. It stops automatically after exceeding 65,536 entries or 32 MiB of call stack text.

The Injector tab provides X "an" input, injection of multiple hexadecimal entries, input-area editing, and application of custom configurations. Custom configuration text such as `name = { address = "AA BB" }` can be pasted directly, loaded, and then applied by name.

Custom configuration can open up to 256 KiB of UTF-8 text in read-only mode, or download a commented template for external editing. In desktop WebView, the host reads the user-selected file. WASM and Headless browsers use read-only file handles in secure contexts that support the File System Access API. With ordinary browser file input, the modified file must be selected again. Android reads the original file through the system document picker. With automatic reload enabled, the visible Custom tab checks the content once per second. Read or format errors retain the previous list, and file changes never execute entries automatically. On platforms that support persistent reading, "Remember this file" is checked by default for each file selection. All models share the most recently selected file, which is restored when entering the Custom tab. Desktop WebView saves the path in the system user configuration directory, Android retains the system's read-only document grant, and WASM and Headless browsers save the handle in the current site's IndexedDB. The browser may require clicking Reload to reauthorize; ordinary file inputs remain valid only for the current page. Unchecking the option, switching back to manual editing, or selecting another file releases the old grant. On Android, unchecking Remember after restoring the file on restart also disconnects the file. If the provider does not support persistent authorization, the file remains readable for the current session. If the original document's authorization becomes invalid after replacement, select it again.

The desktop WebView's Import Model Folder action reads and imports directly through the system directory picker, without uploading through the web page. It uses the existing import validation and size limits, allows up to 128 files, and does not follow symbolic links or Windows reparse points. Browsers and Android continue to use their respective directory-selection procedures.

The Rop Compiler tab provides source compilation, hexadecimal output, diagnostics, database file/text loading, and injection of compilation results. Select a local file or edit text. It supports F5/Ctrl+Enter, a hex editor, hexadecimal-text/raw-byte views, copying source code/Hex, clearing output, choosing another database, unloading, and invalidating results. HTML and ImGui share the Rop compiler, database parser, and injection semantics. Reselecting a file and clearing text affect only the local draft and do not automatically change core state.

Memory pages update with the instance. Enter hexadecimal addresses in the address bar. Click a cell to edit while running or paused, navigate with the arrow keys, and fill a complete cell to submit automatically and advance. Memory, Code, and ePS Trace support wheel scrolling, dragging the scrollbar, and Home/End navigation. Memory pages mark pointers, symbol ranges, and recent changes. Right-click or use the menu beside the address to configure read/write watches. The Breakpoints page supports pausing on hits or recording only; click PC in a hit record to return to Code. Locks and watches on the Address page are maintained by the native instance and remain effective after switching or closing debugger windows.

## Verification

Run the following scripts from the repository root. First set `$env:EMU_URL = "http://127.0.0.1:8796"`. Protocol tests verify message names, size limits, and actual HTTP error responses between the native backend and the SDK.

```powershell
node --experimental-strip-types --test frontend/test/input.mjs frontend/test/protocol.mjs frontend/test/buzzer.mjs
node frontend/test/debug.mjs 'fx-991CN X_emu' 'fx-5800p'
node frontend/test/smoke.mjs 'fx-991CN X_emu' 'fx-999CN' 'fx-570ES' 'ti30xpro-multiview'
```

Integration tests use real model saves and send key presses. Arguments are full model directory names or unique prefixes. Tests exercise startup, key combinations, multiple connections holding the same key, release on disconnect, pause and reconnect, screen changes, and stopping. The default address can be overridden through the EMU_URL environment variable. Without model arguments, the test command samples models by hardware category.

On an idle service, run `node frontend/test/settings.mjs` to check Settings, language switching, and rollback after save failures. Run `node frontend/test/lcd-settings.mjs "fx-991CN X (VerF) [CY239FR]" "fx-999CN CW II [FY528R]"` to verify settings updates for running and paused instances. The first model must show a blinking cursor after startup. Both tests temporarily change the service's LCD settings and restore the original values when finished.

The debug test accepts only full directory names and requires idle models. It reads and writes test registers, restores them, resets, single-steps, resumes, and stops instances. An isolated test service is recommended. By default, the test also validates memory boundaries, restores writes, and checks real execution breakpoints and model-specific features. Set DEBUG_TOOLS=0 to run only the earlier CPU tests.

To verify the Vue launcher, model editor, and real native processes without real models, build the frontend first, then run the synthetic fixture:

```sh
python3 CasioEmuMsvc/tests/native_server_smoke.py BUILD/CasioEmuMsvc/CasioEmuMsvc --browser
```

Run `node frontend/test/embedded-assets.mjs [build directory/CasioEmuMsvc/frontend/dist]` to verify the embedded pages, gzip, ETag, and conditional requests. Passing the build output directory also verifies each file's contents. The default connection is port 8796; set EMU_URL to choose another address.

For a pure service build, add `--server-only`. Playwright and Chromium are required; specify the Chromium executable using `CHROMIUM` if needed. The fixture checks the actual first frame, keypresses changing the LCD, existing instances retaining their original configurations, and restart loading the new configuration. Linux also verifies the 202 response during delayed exit and normal save persistence. It does not access online model services.

The browser test is `node frontend/test/debug-ui.mjs` and requires Playwright and Chromium. It connects to local port 18796 by default. Use EMU_URL to specify the test service, CHROMIUM for the executable, and CAPTURE for the screenshot directory.

Run `node frontend/test/virtual-ui.mjs` to verify virtual scrolling, memory editing, and background color sampling. It uses the same browser configuration and requires idle FY528R, CY239FR, and ELW550TG models. The test modifies RAM, ROM, and SP; use model copies.

With Playwright, run `node frontend/test/launcher-lifecycle.mjs` to cover slow requests, window navigation, and manual closure. Run `node frontend/test/debug-refresh.mjs` to check idle compiler communication, synchronization across windows, and multipanel layout. The latter requires idle `fx-991CN X (VerF) [CY239FR]` and `fx-5800p` models. Set `EMU_URL` to specify the service address.

With Node 22.6+, run `node --experimental-strip-types frontend/test/subscriptions.mjs` to test subscriptions. It connects to local port 18796 by default and requires an independent copy of ti30xb-svg. The test temporarily modifies memory and ROM, runs loops, disconnects and reconnects, and resets.

See the [MessagePack protocol](../docs/protocol/native-v1.md).

After setting EMU_URL for an isolated service, run `node frontend/test/analysis.mjs` and `node frontend/test/analysis-ui.mjs` to verify the four pages described above. Both iterate over all models on that service by default, reset instances, and temporarily write memory, so use disposable model copies. The browser test also constructs nested directories in the fx-5800P's PRam and restores them afterward.

Device and snapshot tests also require EMU_URL and isolated copies. Run `node frontend/test/devices.mjs` to check save, load, and restart across models, and `node frontend/test/devices-ui.mjs` to verify browser interactions. Run `node --experimental-strip-types frontend/test/device-sync.mjs` to check two instances, two clients, LCD video memory, and large-file chunks. It requires idle ClassWiz and ClassWiz II models.
