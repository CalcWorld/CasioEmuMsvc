# CasioEmu Web

Both packages use the same Emscripten core and Vue debugger. Install CMake, Ninja, Node.js with npm, and Emscripten. From the repository root run either command.

```powershell
.\CasioEmuMsvc\web\build_web.ps1 -EmsdkPath $emsdk
.\CasioEmuMsvc\web\build_core_web.ps1 -EmsdkPath $emsdk -CopyTo $hostLib
```

## Standalone

Serve the contents of `CasioEmuMsvc/build-web/site/` over HTTP or HTTPS. Open `index.html` or `CasioEmuWeb.html`. Import a folder or select config.json/config.bin and the referenced ROM, flash, panel and board files together. Use folder import for nested paths. One model runs at a time. The worker mounts /models in IndexedDB. Use Save or stop the instance before closing for an explicit sync.

## Embedded

The debugger reads the optional `window.casioEmuCoreTools.info().language` on startup. Dispatch `emu-language-change` on the host window after changing the language to refresh open debuggers. This does not overwrite standalone language preferences.

Deploy CasioEmuCore.js, CasioEmuCore.wasm and debugger/ from build-core-web. The host initializes the core from ROM bytes and manages RAM. Set the model ID before initialization. Forward `window.casioEmuCoreTools.exchange(channel, packet)` to the active module's `exchange(channel, packet)` in its worker. Both packet and reply are MessagePack Uint8Arrays. Open `debugger/index.html#?debugger=1&id=1` in a same-origin iframe or popup with an opener. This attaches to the existing core. Native plugins and server management are excluded.

For screenshots and snapshot previews, a ROM-only host can expose `casioEmuCoreTools.display()`. Return the LCD rectangle (`pixel`), RGB ink color (`ink`) and SVG indicators (`icons`) in the frontend SDK's `DisplayLayout` format. Keep indicators in core order. The debugger renders the saved frame with this layout. Without a layout, only the pixel matrix is available.

Run `node frontend/test/wasm-core.mjs CasioEmuMsvc/build-core-web/CasioEmuCore.js <model-folder> [...]` to test each model on an in-memory copy, including snapshot save, preview, restore and deletion.
