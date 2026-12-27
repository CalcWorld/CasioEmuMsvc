# CasioEmu Web

Both packages use the same Emscripten core and Vue debugger. Install CMake, Ninja, Node.js with npm, and Emscripten. From the repository root run either command.

```powershell
.\CasioEmuMsvc\web\build_web.ps1 -EmsdkPath $emsdk
.\CasioEmuMsvc\web\build_core_web.ps1 -EmsdkPath $emsdk -CopyTo $hostLib -DebuggerCopyTo $hostDebugger
```

`-CopyTo` copies the core files into the specified directory and the debugger into its `debugger/` subdirectory. Use `-DebuggerCopyTo` to specify the exact directory for the debugger's `index.html` and `assets/`. Passing only `-DebuggerCopyTo` copies just the debugger.

A full build compiles the core once and runs Vite twice. The `site/` package includes the launcher and model editor. The separate `debugger/` entry attaches to a host and has no launcher, model worker or plugin UI. The core-only build skips the standalone frontend.

## Standalone

Serve the contents of `CasioEmuMsvc/build-web/site/` over HTTP or HTTPS. Open `index.html` or `CasioEmuWeb.html` and allow popups. Import a folder or select config.json/config.bin and the referenced ROM, flash, panel and board files together. Use folder import for nested paths.

You can also import a .package file, including password-protected packages. The Options menu lets you edit a model, export it with an optional password or delete the browser copy. Stop the model and enter its exact folder name to delete it. The original files on disk are unaffected.

Each launcher opens one window per running model. Each window owns a WASM worker and a separate IndexedDB filesystem. Closing the emulator ends its instance. Reloading or closing the launcher closes its emulator windows. Separate launchers do not coordinate writes to the same model.

The launcher shows the license notice unless dismissed for the day. After user interaction, closing or reloading a running emulator can trigger the browser’s built-in confirmation. The launcher and debugger do not request it.

The emulator saves every 15 seconds and when hidden. Stop from the launcher or use the emulator's back button to wait for the save before closing. A browser that terminates a page abruptly may discard the latest changes.

## Embedded

The debugger reads the optional `window.casioEmuCoreTools.info().language` on startup. Dispatch `emu-language-change` on the host window after changing the language to refresh open debuggers. This does not overwrite standalone language preferences.

Deploy CasioEmuCore.js, CasioEmuCore.wasm and debugger/ from build-core-web. The host initializes the core from ROM bytes and manages RAM. Set the model ID before initialization. Forward `window.casioEmuCoreTools.exchange(channel, packet)` to the active module's `exchange(channel, packet)` in its worker. Both packet and reply are MessagePack Uint8Arrays. Open `debugger/index.html#?debugger=1&id=1` in a same-origin iframe or popup with an opener. This attaches to the existing core. Native plugins and server management are excluded.

For screenshots and snapshot previews, a ROM-only host can expose `casioEmuCoreTools.display()`. Return the LCD rectangle (`pixel`), RGB ink color (`ink`) and SVG indicators (`icons`) in the frontend SDK's `DisplayLayout` format. Keep indicators in core order. The debugger renders the saved frame with this layout. Without a layout, only the pixel matrix is available.

Run `node frontend/test/wasm-core.mjs CasioEmuMsvc/build-core-web/CasioEmuCore.js <model-folder> [...]` to test each model on an in-memory copy, including snapshot save, preview, restore and deletion.
