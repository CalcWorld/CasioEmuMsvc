# Native Plugin ABI v1

**English** | [简体中文](README.zh-CN.md)

The CMake project at the repository root builds the emulator and its plugin-loading interface. Plugins use a separate build directory; the emulator's location is specified only at installation time. The plugin architecture must match the host architecture.

| Platform | Plugins built by default from `Plugins` | Relative installation path |
| --- | --- | --- |
| Windows, Linux, macOS | ExamplePlugin, MCP, PythonPlugin, and DiscordRPC that declare support for the target platform | Dynamic library and plugin.json under `plugins/<id>/` |
| Android | Plugins whose `platforms` declaration contains `android` | One separate APK per plugin, discovered by the host |

All plugins use the native service plugin ABI v1. WebView and Headless support both service and instance plugins, with plugin tabs rendered in the debugger using SDUI. ImGui mode provides built-in functionality only.

## Build and installation

Run these commands from the repository root. The following Windows x64 example installs the plugins directly; CI instead installs them to a separate staging directory before packaging them individually.

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release --parallel

cmake -S Plugins -B build-plugins -A x64
cmake --build build-plugins --config Release --parallel
cmake --install build-plugins --config Release --prefix build/CasioEmuMsvc/Release
```

On Linux, configure the plugins with `cmake -S Plugins -B build-plugins -G Ninja -DCMAKE_BUILD_TYPE=Release` and use `build/CasioEmuMsvc` as the installation prefix. For a universal macOS build, also pass `-DCMAKE_OSX_ARCHITECTURES="x86_64;arm64"`. Install to `build/CasioEmuMsvc` (the `plugins/` directory beside the `.app`) to avoid modifying the signed app bundle.

To update a single plugin, specify its build target and installation component after configuring the plugin project. On Windows, close any process that has loaded the DLL before installation.

```powershell
cmake --build build-plugins --config Release --target MCP
cmake --install build-plugins --config Release --component MCP --prefix build/CasioEmuMsvc/Release
```

Third-party developers can use the [standalone plugin template and SDK](template/README.md). The template and test plugins are not installed as part of a regular build.

The target and component names of a service plugin are both its plugin ID. Rebuilding the host does not remove installed plugins.

## Separate distribution packages

Plugins are distributed as individual ZIP archives named `CasioEmuMsvc-Plugin-<id>-<platform>-<arch>-<shortsha>.zip`. Extract each archive directly into the directory containing the host executable (on macOS, the directory containing the .app). The main package does not include optional plugins. GitHub Actions automatically enumerates successfully installed plugins; no workflow entry is needed for each plugin. Each platform/architecture plugin artifact group contains individual ZIPs, and releases publish the actual files separately.

## Plugin source and platforms

All plugins built with the repository live under `Plugins/modules/<id>/`. Each module provides a CMakeLists.txt and plugin.json, with an optional card.json. CMake, Gradle, packaging tools, and the host read the same manifest and automatically select plugins for the target platform, without requiring changes to Actions. Each plugin must explicitly declare supported platforms in a string array named `platforms`. The allowed values are `windows`, `linux`, `macos`, and `android`, for example:

```json
{"platforms": ["windows", "linux", "macos", "android"]}
```

When using a CMake project in Visual Studio or Xcode locally, reconfigure CMake and load the newly generated project before building after adding or removing modules or changing their platforms. The IDE may already have read the old target list when a build starts. CI always configures the project first, so there is no need to change the workflow or maintain a separate list of plugins manually.

ExamplePlugin and MCP support all four platforms. PythonPlugin and DiscordRPC currently support Windows, Linux, and macOS. The template and SDK tests are outside modules and are not part of regular releases. Third-party developers can also [use the SDK independently to develop plugins](template/README.md).

## Discord Rich Presence

DiscordRPC is a desktop service plugin enabled by default. Extract its separate ZIP into the emulator directory. After starting WebView or Headless, the plugin displays activity through local Discord IPC. No HTTP listener is needed. The plugin reconnects automatically if Discord starts later or disconnects. The ImGui mode continues to use its own built-in implementation and theme settings.

When no model is running, the presence indicates that the user is selecting a model. With one running instance, it displays the model name; with multiple instances, it displays their count. The timer starts from the earliest-started currently running instance. The plugin management page can independently disable the model name, timer, and repository button. Reloading the plugin does not stop instances. Disabling the plugin or exiting clears the activity and disconnects.

The model-selection text is defined by `choosingModel` in the plugin's own `plugin.json` for each language. Changing languages preserves the timer. The full model name for a single running instance is passed to the RPC library, just as in ImGui.

## Android plugin APKs

- Modules supporting Android must provide the existing ABI 1, id, scope, enabled, and other required fields. The id must match the directory name, and the version must use a numeric major.minor.patch format. The APK version, label, and package name are derived from the manifest (the label uses name, en_US.name, or the ID, in that order). The package name is `com.tele.u8emulator.plugin.<lowercase-id>`, with hyphens replaced by underscores.
- CMakeLists uses the SDK's `server_plugin` helper to produce a self-contained `lib<id>.so`. Dependencies can be linked statically or use public Android system libraries, without embedding the host, SDL, ImGui, or other dynamic dependencies.
- `./gradlew :Plugins:android:assembleRelease` generates one ARM64+ARMv7 APK per module. The build module source is in `Plugins/android/`. Restart the host after installing or uninstalling a plugin to rescan. Plugins have the same permissions as the host; install only plugins you trust. MCP is disabled by default and does not listen on a port automatically. See the [Android host documentation](../docs/native-frontend.zh-CN.md#android-webview-宿主).

## Regression tests

The SDK's CTest suite uses an independent working directory and requires no emulator, ROM, or browser. It covers manifest upgrades, settings validation, dynamic loading, sampling failure isolation, callback address filtering, timer callbacks, and failure reporting. The same commands are used in Windows, Linux, and macOS CI.

```sh
cmake -S Plugins/tests -B build-sdk-tests -DCMAKE_BUILD_TYPE=Release
cmake --build build-sdk-tests --config Release
ctest --test-dir build-sdk-tests -C Release --output-on-failure
```

Browser tests also require a local test service, Playwright, and the relevant models. Set EMU_URL to the service address. The template test requires CpuBadge to be installed first. The Python test temporarily modifies ROM and registers within its test instance; choose a test model that is not running.

```sh
node frontend/test/plugin-template.mjs "fx-991CN X_emu"
node frontend/test/python-plugin.mjs "fx-991CN X_emu"
node frontend/test/server-plugins.mjs "fx-991CN X_emu" "ti30xb-svg"
```

## Manifest and runtime settings

Only plugins that export `casio_plugin_v1` are loaded. WebView and Headless plugins have the same permissions as the host process; install only trusted local libraries.

Each plugin directory contains `plugin.json` and a library named `<id>.dll` or `<id>.so` with the same ID. See the [ExamplePlugin manifest](modules/ExamplePlugin/plugin.json). The id must start with an ASCII letter, followed by only ASCII letters, digits, underscores, or hyphens, and be at most 40 characters long. The manifest specifies ABI 1, platforms, version, author, description, scope, default enabled state, and settings fields. Descriptions and buttons can use localization keys or plain text.

The launcher saves each plugin's configuration to `config/plugins/<id>.json` under the working directory. Service plugins are loaded when the service starts and can be reloaded individually after configuration changes. Instance plugins load in the model's worker process when the model starts. Closing a web page does not unload plugins. If changing a service plugin's port fails, the previous listener continues working. If initialization fails, the host tries to initialize the plugin again using the last effective configuration; the plugin's temporary internal state may be reset. If recovery fails too, the plugin stops and reports an error. Saved configuration is retained for correction or retry. Refreshing the plugin management page rescans the disk but does not hot-reload running processes. Stop the relevant process before replacing a library. Refreshing the plugin management page displays load errors and background task exceptions from the service and running instances, along with the affected model. Errors from individual actions appear briefly in the tab. Sampling errors terminate only the current subscription, which can be retried in the tab. If tick or event throws an exception, the host stops polling and invoking callbacks for that plugin; restarting the containing instance can load it again. Native crashes are outside the scope of exception handling.

### Settings upgrades and validation

The [standalone template](template/README.md) demonstrates the fields below. Each entry in settings declares a type and default. Boolean fields may be abbreviated directly as true or false.

```json
{
  "settings": {
    "showCount": true,
    "prefix": {"type":"string","default":"CPU"},
    "rate": {"type":"integer","min":1,"max":10,"default":2},
    "scale": {"type":"number","min":0.5,"max":2,"default":1},
    "color": {"type":"enum","options":["green","blue"],"default":"green"}
  }
}
```

min and max are optional inclusive bounds, and enum values are strings. Field labels use `settings.<field>`, and enum option labels use `settings.<field>.<option>`. init receives the validated value object, not the field declarations. When saved plugin configuration is read, missing, out-of-range, incorrectly typed, or invalid enum values fall back to the current manifest's defaults; fields not present in the current manifest are ignored. Changes are written back only on the next save. Invalid file syntax or a damaged top-level structure produces an error to prevent accidental overwrites. The management API accepts only complete, valid value objects.

## Plugin localization

Add an optional `locales` entry to the plugin's own `plugin.json`. Each language has a string dictionary whose keys are scoped to the current plugin. See [ExamplePlugin](modules/ExamplePlugin/plugin.json) for a complete example.

```json
{
  "description": "description",
  "settings": {"hex": true},
  "locales": {
    "zh_CN": {"name": "示例插件", "description": "查看寄存器", "settings.hex": "十六进制"},
    "en_US": {"name": "Example Plugin", "description": "Inspect registers", "settings.hex": "Hexadecimal"}
  }
}
```

The management page uses `name` for the plugin name and `settings.<key>` for a settings label. When untranslated, it displays the plugin ID and the original key respectively. The manifest description, tab title, and card strings mapping can reference plugin-local entries. The client looks up the current language first, then en_US, then the host's language resources, and finally displays the original text. For example, ExamplePlugin's refresh and reset buttons reuse `Button.Refresh` and `Web.Reset` directly. Dynamic readings, register names, action identifiers, and docking layout IDs are unchanged.

The management page reads the latest manifest when refreshed. The debugger receives the dictionaries from instance startup through the instance's `plugins` response. Changing languages does not require restarting or sampling again. To update existing translations, update the manifest in the installation directory and restart the instances that need the changes.

## Interface

Only the C ABI in [Plugin.h](sdk/Plugin.h) is required. Export `casio_plugin_v1`. The host serializes calls to the same module, with UTF-8 JSON for both arguments and results. The plugin owns result memory until the next call. During a call, it may synchronously invoke the host's request function, which returns an object containing result or error. Do not retain host pointers, throw exceptions across the ABI, or wait for external I/O in instance callbacks. [Plugin.hpp](sdk/Plugin.hpp) is an optional C++ wrapper using the repository's json.hpp.

- `init` receives the settings object and can optionally return `{"tab":{"renderer":"divkit","title":"name"}}`. The host calls `shutdown` during normal unloading.
- Instance plugins can request `cpu` to obtain architecture, paused, and registers (each row contains the name, value, and mask, in that order). Use `host.request("card")` to read card.json from the plugin installation directory, or generate a document yourself. See below.
- Service plugins can call `host.request("tick", 1000)` in `init` to request timer callbacks. The host calls `tick` once immediately on a dedicated thread for that module, then at the configured interval in milliseconds. The interval can be changed from within `tick` (1 to 60000), or set to 0 to stop. No timer thread is created for plugins that do not request one. These callbacks are serialized with the module's other calls, and the host waits for the callback to finish before unloading. An exception stops timer callbacks and is reported on the management page.
- Service plugins can call `host.request("activity")` in `init` or `tick` to read summaries of running local and online models in start order. The result is an array with `name` and `startedAt` (Unix seconds) for each entry. Panel resources and debug data are not included.
- Service plugins can call `host.request("locale")` in `init` or `tick` to get the launcher language, for example `zh_CN`. Desktop WebView, Android, and Headless browser launchers synchronize their language code via `PUT /api/settings/locale`. The launcher synchronizes its current language once upon first connection, on a language change, or when it detects a changed `serviceId` in a model-list or online-status response. Multiple clients connected to the same service share the most recently synchronized language. The service uses `en_US` until its first synchronization after startup.
- During initialization, plugins can call `host.request("locales")` to read the translation dictionary from their own manifest. An empty object is returned if `locales` is not declared.
- Service plugins can declare a single-segment `endpoint` accepting HTTP POST. An endpoint must use `listener.portSetting` to specify the listen-port settings key, whose value must be an integer from 1 to 65535. The host supplies the raw request body as a string to `post`, limited to 64 KiB; the plugin returns status and an optional JSON body. The host provides instances, models, launch (modelId), stop (instanceId), and debug (instanceId and command). command follows the [debug protocol](../docs/protocol/native-v1.md), obtaining directed responses through the worker-process pipe.

Service plugins can also request `keyboard` (op is tap, hold, or release), `display` (op is status, keys, screenshot, or record), and `snapshot` by instanceId. The instance host manages keys and LCD frames. The plugin chooses image encoding, filenames, and where to save them.

Use [CE_Stream](sdk/Plugin.h) for large data transfers. C plugins must first query `stream.v1` via a regular request and may read the stream pointer at the end of CE_Host only if result is true. The C++ wrapper's `host.request(method, args, &io)` includes this check. Callbacks execute synchronously within the current call, and buffers are valid only for the duration of the callback. Return 1 on success or 0 on failure; do not throw exceptions across the ABI.

- For `display` screenshots or when stopping a recording, write is called once per frame. Each frame contains width × height LCD alpha bytes in row-major order. The tag is the frame duration in milliseconds (0 for a screenshot). width, height, and status information are returned in the JSON result. To start recording, make a regular request with op=record and start=true.
- `snapshot` transfers chunks through the instance worker process's existing snapshot protocol. For import=true, specify size; the host calls read to consume the specified length in order. For import=false, specify id and subtree; the host calls write with the byte offset as tag. The result includes size, the total number of bytes.

## Python console

[PythonPlugin](modules/PythonPlugin) is disabled by default and uses libuv from the repository submodule. Building it does not require Python development packages. At runtime, Python 3 must be on the service process's PATH (python.exe on Windows, python3 on other platforms). Enable the plugin in the plugin management page, then launch a model or restart an existing instance. Protect the plugin management API and WebSocket handshake at the proxy layer. Scripts run with the service account's permissions, without a sandbox. Run only trusted code.

Each instance starts its own interpreter when code is first executed. Ctrl+Enter or Cmd+Enter runs the editor script. Enter executes the command line below it; ↑/↓ navigate command history. Both share variables. Clearing removes only output. Stopping ends the interpreter and releases script-held keys; the interpreter is initialized again on the next execution. Switching tabs or closing the debugger does not terminate a script. The most recent approximately 24–32 KiB of output is retained.

```python
import emulator as e
e.pause()
try:
    print(hex(e.read_register("PC")))
    print(e.get_battery_voltage(), e.get_solar_voltage())
finally:
    e.resume()
```

Other interfaces include is_paused(), read_memory(address), write_memory(address, value), raise_interrupt(index), key_press(ki, ko), key_release(ki, ko), key_press_code(code), key_release_code(code), and key_release_all(). Memory reads and writes use the debugger's mapping; hardware features depend on the model. The emulator can be called from both the main script thread and callback thread. emulator and emu are predefined. Enter help on the command line to see the available interfaces, or clear to clear the output.

### Synchronous callbacks

Each event retains one callback. Pass None to cancel it; registering another replaces the previous one. Callbacks run in a separate Python thread and can be triggered while the script is waiting. Registrations remain active after the script finishes. Stop the interpreter to remove all callbacks. The following example pauses once after the next instruction completes.

```python
def once(pc_before, pc_after):
    emu.set_instruction_callback(None)
    print(hex(pc_before), "->", hex(pc_after))
    return {"should_break": True}

emu.set_instruction_callback(once)
emu.resume()
```

| Interface | Parameters | Return value |
|---|---|---|
| set_instruction_callback | pc_before, pc_after | Pause if should_break is True |
| set_call_callback, set_return_callback | pc, lr | Ignored |
| set_memory_read_callback | offset, value | Skip the original read if handled is True; value can specify the returned byte |
| set_memory_write_callback | offset, value | Prevent the original write if handled is True |
| set_brk_callback, set_interrupt_callback | index | Request interception if handled is True |
| set_reset_callback | No parameters | Ignored |

Results may be dictionaries, objects with the corresponding attributes, or booleans. True means that the corresponding flag is true. Returning None does not intervene. Callbacks receive only events that the core actually provides. nX read events fire before the bus access, with initial value set to 0; use emu.read_memory(offset) to inspect the mapped contents. Debugger reads and writes do not recursively trigger bus callbacks. ePS interrupts are notification-only; T4x provides only function call, return, and reset events.

Each instruction or memory access requires a round trip to the interpreter, slowing execution during debugging. Do not wait for the emulator to continue executing within a callback. A callback exception prints a traceback and removes that callback. A single response exceeding the configured timeout (500 ms by default) terminates the interpreter and unregisters all callbacks.

Addresses can be filtered on the native side so that unmatched events are not sent to Python. pc matches the full address before execution. start and end must be specified together; the range includes start and excludes end.

```python
emu.set_instruction_callback(lambda before, after: True, pc=0x1200)
emu.set_memory_write_callback(lambda addr, val: print(hex(addr), val), start=0xd000, end=0xd100)
emu.set_instruction_callback(None)
```

### Background scheduling and sampling

Call host.request("tick", milliseconds) to set the instance's minimum scheduling interval, from 1 to 60000, or pass 0 to disable it. The Python console does not poll before its interpreter starts or after it stops. It polls approximately every 1 ms while running and every 100 ms while idle. Callbacks are triggered directly by core events. The plugin manager can configure the timeout and output refresh rate.

An instance plugin's init can return a boolean tick field to request tick calls between CPU batches, including while paused or when there are no subscriptions. tick must be non-blocking. The host's hooks request accepts an array of event names; an empty array removes all subscriptions. instruction, memory_read, and memory_write also accept objects such as `{"name":"instruction","start":4608,"end":4609}`, with an inclusive start and exclusive end. The host invokes event synchronously with event and args. Event names correspond to the interfaces in the table above with set_ and _callback removed. The instance host provides cpu, hardware, pause (boolean), memory (address and optional value), irq (index), key (code or ki/ko, plus down), and release. See the [console implementation](modules/PythonPlugin/plugin.cpp).

```sh
node frontend/test/python-plugin.mjs "fx-991CN X_emu"
```

Set EMU_URL to the local test service. The test requires ExamplePlugin to be enabled. It temporarily enables PythonPlugin and restores its previous enabled state at the end.

## DivKit debugger tabs

The host merges the [shared DivKit templates](../frontend/packages/sdk/divkit.json) before rendering. Refer to these templates directly to follow the appearance in system settings without declaring theme variables, listening for changes, or reloading cards.

```json
{
  "type": "emu_primary_button",
  "text": "@{run}",
  "action": { "log_id": "run", "url": "emu://action/run" }
}
```

- `emu_panel` and `emu_select` provide a panel and a drop-down list. The plugin still supplies the drop-down options and bound variables.
- `emu_title`, `emu_text`, `emu_caption`, and `emu_error` are for headings, body text, secondary descriptions, and errors respectively.
- `emu_button`, `emu_primary_button`, and `emu_danger_button` are for normal, primary, and destructive actions respectively.
- Custom elements can use colors such as `@{emu_color_text}`. Available suffixes are `text`, `muted`, `secondary`, `accent`, `surface`, `control`, `border`, `outline`, `primary`, `on_primary`, `danger` (text), and `danger_fill` (fill). For special cases, read the boolean `emu_dark`. The host initializes and updates these reserved names; plugins must not declare or write them.

See the [card](modules/ExamplePlugin/card.json), [native callbacks](modules/ExamplePlugin/plugin.cpp), and [DivKit documentation](https://divkit.tech/docs/en/). `server_plugin` installs card.json from the source directory alongside the plugin. Reconfigure CMake after adding a new file. ExamplePlugin reads the card in init; after modifying the installed card, restart the instance to apply the changes. To preview in another client or DivKit Playground, first merge the shared templates and provide the variables above. Emulator actions are handled by the host.

1. The plugin declares renderer and title in init. After the client obtains the tab information, it loads DivKit only when the tab is first opened and sends `{"action":"open","values":{}}`. The plugin returns document (standard DivKit JSON containing card and optional templates), optional variables (initial values), and strings (mapping variable names to translation keys). Variable types and defaults must be declared beforehand in `card.variables`. The example plugin replaces the template's register options based on the CPU architecture before sending it to the client.
2. Use the DivKit action.url to specify `emu://action/<action-name>`. Action names may contain ASCII letters, digits, underscores, periods, or hyphens; open is reserved for initialization. Include any required parameters explicitly in payload. For example, the following action asks the plugin to read the currently selected register.

   ```json
   {
     "log_id": "sample",
     "url": "emu://action/sample",
     "payload": { "reg": "@{reg}" }
   }
   ```

3. When SP is selected, the plugin receives `{"action":"sample","values":{"reg":"SP"}}`. It can return `{"variables":{"reading":"0xEDDE","samples":"#1"}}`. The client submits actions in order, and each view uses its own DivKit variable controller to write data. `@{...}` in code and output is preserved literally. Keep variable types consistent. There is no need to resend the layout. The card itself manages unbound local inputs.
4. Changing languages updates only the string variables referenced by strings. A card can declare the boolean variable `emu_visible` (false by default), which the host updates when the tab is shown or hidden. ExamplePlugin uses variable_triggers to read the latest value when the tab becomes visible or a register is changed; inspect does not increment the sample count.

The client does not execute JS supplied with the card. Custom controls are registered by the respective renderers. A card is destroyed with its debugger view; the instance retains plugin state.

### Editor and live console

The register monitor in [ExamplePlugin](modules/ExamplePlugin/card.json) demonstrates two custom controls. The editor accepts 1–8 register names separated by spaces or line breaks; anything after an inline `#` is treated as a comment. Click Monitor or press Ctrl+Enter (Cmd+Enter on macOS) to start monitoring or apply the list again. Each output line starts with the sampling clock in milliseconds. Monitoring is independent of the manual sample count.

```json
[
  {
    "type": "custom", "custom_type": "emu.code-editor",
    "height": { "type": "fixed", "value": 160 },
    "custom_props": {
      "data-variable": "source", "data-label": "editorLabel",
      "data-submit": "run", "data-language": "python"
    }
  },
  {
    "type": "custom", "custom_type": "emu.console",
    "height": { "type": "fixed", "value": 160 },
    "custom_props": { "data-variable": "output", "data-label": "outputLabel" }
  }
]
```

- The components above may be placed in a container's items. source, output, and labels are all predefined string variables. data-label refers to an accessible-name variable, which can be bound to a localization key in strings.
- `emu.command` sends a single-line command using data-submit and supports binding data-busy to a boolean variable and navigating history with the arrow keys. Set data-mode to snapshot on `emu.console` to replace the output with the complete text instead of appending, which is the default.
- The editor binds data-variable bidirectionally. Typing updates only the local variable. The shortcut submits `{"source":"current contents"}` to the action specified by data-submit. Omit data-submit to disable the shortcut. The web client loads CodeMirror on demand; python only selects syntax highlighting. Script execution remains the plugin's responsibility.
- The console appends plain text when it receives a different string value, with line breaks supplied by the plugin. An empty string clears the screen. At most 1000 text blocks or 262144 UTF-16 code units are retained. Scrolling up pauses automatic following; scrolling back to the bottom resumes it.

### Live data subscriptions

An instance plugin declares `"stream":true` in its init tab. open or a normal action can return `"stream":{"hz":4,"key":"PC SP"}` to start or replace the current view's subscription. Omitting stream preserves the current subscription; returning `"stream":null` stops it. Hiding the tab or browser page releases the subscription, and it is re-established when visible again. Different views may use their own keys.

The host calls a separate `sample` method between CPU batches with `{"key":"PC SP","now":1250}`. The plugin returns the variable object directly, for example `{"output":"1250 ms  PC=0x9368  SP=0xEDDE\n"}`. Validate key, keep the callback read-only and fast, and avoid blocking the CPU. The entire encoded subscription may be at most 128 bytes; submit large text via a normal action. A single-key plugin may return null to reuse the latest snapshot for the same key if a snapshot already exists and the contents have not changed. Return the full variable object after changing keys. $error is reserved for reporting exceptions. Identical queries share sampling, duplicate snapshots are not sent, and slow connections retain only the newest snapshot. Plugins that need lossless output of every character should retain a separate log and provide an action that reads it by cursor.

## MCP

Enable MCP in the launcher and confirm the plugin reload. The default address is `http://127.0.0.1:8796/mcp`; the port can be changed in the plugin settings.

- In desktop mode, MCP listens separately on `127.0.0.1`.
- In Headless mode, if the ports are the same, MCP uses the main service's `/mcp` route and binding address. If the main service listens on `0.0.0.0`, MCP is also exposed externally. If the ports differ, MCP is available only on a separate local port.
- After changing the port, reload the plugin; running models are unaffected. If binding the new port fails, the existing listener and plugin configuration are retained, and the saved change remains pending for retry. The plugin list's `activePort` indicates the actual port in use. The default listen port is 8796, and the allowed range is 1 to 65535.

The plugin is disabled by default and is read-only when first enabled. To operate instances, disable read-only mode and reload the plugin. Clients use HTTP POST `/mcp` and connect to the actual listen port. After changing modes or the read-only setting, reconnect and call `tools/list` to get the currently available tools and their parameters. Standard results provide both JSON text and structuredContent; arrays or scalar values are wrapped as result within structuredContent.

1. Call `list_instances`. If there is only one instance, instanceId may be omitted. When multiple instances exist, supply the string id from the list. If no instances are running, use `list_models` to select a local model and `launch` with its modelId, or launch it manually in the launcher.
2. Use `get_status` and `get_capabilities` to determine the paused state, architecture, and address spaces. Memory reads and writes use the space name and absolute address. `write_memory` accepts either value or bytes, not both; a failed batch write may have already changed some cells. `read_code` and `write_code` use byte addresses. The former returns 16-bit instruction words, and the latter writes low byte first. Disassembly addressing uses the model's unit.
   `get_capabilities` also provides `architecture`, `limits`, and `codeMap`. Each `codeMap` segment is `[space name, instruction address start, absolute memory byte address start, byte length, bytes per instruction address]` and represents a normal ROM/Flash mapping. Unmapped addresses have no target; reverse lookup of aliases uses the first matching segment. Live `read_code` / `write_code` use the core's current mapping (including nX hardware remapping), while the raw Rom/Flash memory spaces are still accessed directly by byte.
3. Use `list_keys` to look up key codes, `press_key` to tap, and `keyboard_code` or `keyboard_key` to hold or release keys. `keyboard_release_all` releases only keys held by the service plugin.
4. Debug tools cover registers, disassembly, execution and memory-access breakpoints, hit records, call stacks, call history, address locks, labels, variables, snapshots, hardware, display configuration, and QR codes. Available operations depend on the model and CPU state.

`request_screenshot` returns MCP image content (a PNG of LCD pixels), with statusAlpha indicator opacity provided separately. The image does not include the panel or separate display segments; readings may not be visible for pure segment-display models. `set_recording` starts with start=true and stops with false, writing to `mcp/` in the service working directory (APNG for multiple frames, PNG for a single frame). Each instance caches at most 3600 changed frames or 32 MiB. Once the limit is reached, stop recording to retrieve the file and check truncated.

`export_snapshots` and `import_snapshots` also use the server-side `mcp/` directory. For path, supply only a filename such as `before-test.snapshot`, using ASCII letters, digits, periods, underscores, or hyphens. It must not start with a period and must be no longer than 120 characters. Exports do not overwrite existing files; imports are limited to 128 MiB.

A service restart takes place in the same process with startup arguments preserved, recreating listeners, the model list, and the plugin host. When an instance restart is confirmed, the worker process exits and reloads plugins, and online models reuse their loaded model packages. Neither type of restart preserves temporary debug state.

On a test service, run `node frontend/test/server-plugins.mjs "model-folder-one" "model-folder-two"`. Set EMU_URL, install Playwright, and supply two different models that are not running. The test checks disabled, read-only, or writable mode according to the current MCP configuration and stops the instances it started at the end.
