# Native frontend protocol v1

**English** | [简体中文](native-v1.zh-CN.md)

On the native side, [Protocol.hpp](../../CasioEmuMsvc/src/Server/Protocol.hpp) defines messages, limits, and encoding, and [HttpRoutes.hpp](../../CasioEmuMsvc/src/Server/HttpRoutes.hpp) registers HTTP endpoints. On the client side, [protocol.ts](../../frontend/packages/sdk/protocol.ts) defines routes, message tuples, limits, and error types. Run the [consistency tests](../../frontend/test/protocol.mjs) after changing the protocol.

## Models and instances

Except for online models, the service does not check the request origin. Deployers are responsible for authenticating requests and validating their origins for all HTTP routes and WebSocket handshakes before they reach the service.

The default entry point is http://127.0.0.1:8796/. Both a model's id and a running instance's instanceId are opaque strings; do not convert them to a JS Number. Local models are identified by directory, and their instanceId equals the model id after launch. Online models are identified by their provider's id and receive a separate instanceId after launch. At most one instance of the same model from the same source can run at a time.

| HTTP request | Purpose |
| --- | --- |
| GET `/api/service` | Current service generation number within this process |
| POST `/api/service/restart` | Available only in Headless mode; desktop IPC does not support restarting the whole service. 202 returns the pre-restart generation. All instances stop, and generation increments once the service listens again. The client polls GET /api/service to confirm |
| POST `/api/instances/{id}/restart` | Restart an existing instance with the same ID. Returns 204 once the first frame is ready; existing connections must reconnect |
| GET `/api/plugins` | Manifests, schema field declarations, and actual settings values. Service plugins include running and pending. Instance load and background errors are available in failure |
| PUT `/api/plugins/{id}` | JSON contains enabled and the complete settings value object. Validates boolean, integer, number, string, and enum according to schema. Returns 204 on success or 400 for invalid values |
| GET `/api/settings/lcd/rates` | Returns the LCD frame rates supported by the core |
| GET / PUT `/api/settings/lcd` | GET returns the current configuration in the form `{"ghosting":true,"fps":60}`. PUT submits the complete configuration, with ghosting a boolean and fps one of 15, 30, 60, 90, 120, or 144. Returns 204 after persisting it and queuing notifications for all instances, or 400 for invalid parameters |
| GET `/api/startup` | Returns notice, licenses, tag, and commit |
| GET `/api/startup/update` | Available when update checking is supported. 202 while waiting, 204 if there is no update, or 200 returning tag, url, title, and notes |
| GET `/api/local/models` | Local models, the prestarted model selected, the local package import/export flag modelTransfer, and optional online feature flag onlineModels. Models contain id, name, folder, width, height, source, face, hardware, family (local series name), familyOrder (ascending series sort value), board, panelSvg, real, state, instanceId, panelRevision, activePresentation, version, romNames, and checksum |
| GET `/api/local/models/{id}/panel` | Panel image for the saved configuration. The SDK uses panelRevision as query parameter v |
| POST `/api/local/clone/{id}` | Clone a local model. Submit `{"folder":"copy-folder","name":"Model name","saves":false}`; returns the new model's `{"id":"…"}`. Does not overwrite an existing directory with the same name |
| GET / PUT `/api/local/editor/{id}` | Get an editor snapshot, or save and return a new snapshot |
| POST `/api/local/refresh` | Rescan local directories; returns 204 on success |
| POST `/api/local/launch` | Request body is the raw local model id. Launch or reuse an instance; returns 204 once the first frame is ready, 404 if the model does not exist, or 503 if launch fails or waiting for the first frame exceeds 12 seconds. On timeout, only the request that created the instance issues a normal stop command; a request that reused it does not stop the existing instance |
| POST `/api/local/import`, `/api/local/export/{id}` | Import or export a local model package. When the service starts with `model_transfer=0`, modelTransfer is false and both endpoints return 403 forbidden |
| GET `/api/online/status` | Returns address, signedIn, and sessionOnly |
| POST `/api/online/address`, `/api/online/login`, `/api/online/logout` | Save the service address, obtain an authorization link, or sign out and stop all online instances. Local instances are unaffected |
| GET `/api/online/models` | Read-only cache; returns models, each containing id, name, family, real, state, and instanceId. Loaded instances also provide width and height |
| POST `/api/online/refresh` | Update the catalog from the provider and return a list in the same format as GET |
| POST `/api/online/launch` | Request body is the raw online model id. Returns the corresponding full model record when the first frame is ready. Existing instances are reused directly; returns 409 if the instance is closing or the service-wide instance limit has been reached |
| GET `/api/instances` | Returns an instances array, each with id (instance ID), modelId, online, name, and state |
| DELETE `/api/instances/{id}` | Stop an instance. 204 means the stop request succeeded, and 202 means the instance is still exiting |
| GET `/api/instances/{id}/panel` | Returns the panel resource. A local model's id can also be used to obtain its thumbnail when the model is not running |

Local and online launches share the `max_instances` limit (default 0, unlimited). When the limit is reached, a new launch returns HTTP 409 and `{"error":"instance-limit"}`. Existing instances remain accessible.

List states are off, starting, running, and closing. instanceId is null when no instance has been allocated. The launcher updates model cards by model id and uses instanceId to open `/emu/#?id={id}`, `/debugger/#?id={id}`, and `/ws?id={id}`. When model is specified on the command line, /ws may omit id.

Online models require build support, a peer address of 127.0.0.1, a Host of 127.0.0.1 or localhost with the listening port, and no proxy forwarding headers. Online POST requests require a same-origin HTTP Origin and `X-CasioEmu-Local-Manager: 1`. Login requires no request body; the fixed authorization callback is `http://127.0.0.1:<port>/online-approval/<state>`. Stopping or restarting online instances and their WebSocket handshakes also require a same-origin Origin. When accessed through a proxy, onlineModels is false, the instance list, plugin diagnostics, and MCP expose only local instances, and online endpoints and online panels return 403.

### Local editing and package management

`name` preserves the configured name. `romNames` is an array of candidate model names matching the first six bytes of the ROM's internal version number, deduplicated in database order. It returns an empty array if the ROM has not been identified or no match exists. Call `POST /api/local/refresh` to identify a ROM again after replacing it.

The JSON body of an editor snapshot PUT request is limited to 4 MiB. Submit revision, general, keys, sprites, and status; see [EditorModel](../../frontend/packages/sdk/modelEditor.ts) for the fields. On 409 stale, read the snapshot again and review the changes. Saving does not replace a running layout. activePresentation provides the name, width, height, face, source, board, panelSvg, and panelRevision from startup. Running online models and the instance list also provide these fields. The editor snapshot's revision detects save conflicts; panelRevision identifies only image content.

### Browser caching and navigation

- Embedded web page responses include `Vary: Accept-Encoding`. Gzip and original content have separate SHA-256 ETags, and their lengths can be obtained using HEAD. When `webroot` is explicitly specified, external files are read directly.

- The local model list, editor, emulator, and screenshots use `/api/local/models/{id}/panel?v={panelRevision}`. Online instances use `/api/instances/{id}/panel?v={panelRevision}`. panelRevision is the lowercase hexadecimal SHA-256 digest of the original image bytes. Rescan after replacing an image externally. Running local instances retain the image path from startup, not a copy of the old file.
- Panels with a matching content digest and Vite build assets with hashed filenames use `private, max-age=31536000, immutable`. Other static files, HTML, and panels whose version is missing or mismatched use `private, no-cache`. GET and HEAD support ETag and If-None-Match, returning 304 on a match. Dynamic endpoints use `no-store`.
- The launcher puts a temporary attempt in the URL fragment and clears it after the first frame succeeds or launch fails. The editor uses `/#?edit={id}`. These fragments stay in the browser; the WebSocket handshake still sends the id query parameter.

An import request body contains nonempty raw package data and has a maximum size of 256 MiB. Use `X-CasioEmu-Package-Name` to specify the directory name; returns 201 on success. Export returns a binary package. For either operation, the HTTP browser SDK sends `X-CasioEmu-Package-Password-Base64` containing the Base64-encoded UTF-8 bytes of the password. The server also accepts raw UTF-8 bytes in `X-CasioEmu-Package-Password` when the Base64 header is absent. Omitting the password when exporting leaves the package unencrypted.

### Error responses

When an application-level HTTP API fails, it returns JSON such as `{"error":"rom-format","field":"romPath"}`. error is a machine-readable error code; field and detail are optional. The SDK throws ApiError with status, code, field, and detail. Handle status and error codes rather than relying on the detail text. Connection failures still cause fetch to throw a network exception.

| HTTP | Examples |
| --- | --- |
| 400 | invalid, invalid-package, invalid-address |
| 401 / 403 | sign-in-required, expired / forbidden |
| 404 | not-found |
| 409 | stale, starting, instance-busy, instance-limit |
| 413 | payload-too-large; also used for empty import or save request bodies |
| 422 | password-required, password-invalid, nonportable-path, rom-format |
| 500 / 502 / 503 | internal, settings-write-failed / provider-failed / launch-failed |

WebSocket retains the error field in the v1 array. HTTP error objects are used only by request-response endpoints.

## WebSocket data

The server and client negotiate permessage-deflate. Only after successful negotiation during the handshake does the server request compression for messages whose encoded length is at least 1024 bytes. Small messages still use uncompressed binary frames. If the client does not declare support, the entire connection is uncompressed. Browsers handle negotiation and decompression; compression in the client-to-server direction is controlled by the client. There is no need to add a compression field to MessagePack.

Message size limits still apply to decompressed data. Browser connection limits do not apply to internal pipes.



Once the instance starts, connect to the same-origin `/ws?id={id}`. Each binary WebSocket message is one complete MessagePack array. The server sends the model description first, then pushes the latest complete frame. Clients may ignore newly added fields at the end of arrays.

```text
["model",1,name,source,face,keys,width,height,pitch,pixel,icons,board,defs,ink,features]
["frame",seq,paused,pixels,status,held,resetId,revision]
```

- Rectangles use the format [x,y,w,h]. source and face are the panel image's source rectangle and the logical destination rectangle, respectively. Each item in keys is [kiko,keyname,rect,shape]. If shape is empty, fall back to the rectangle; otherwise use the SVG geometry and shared defs. Coordinates are relative to the logical panel.
- width and height are the exported dot-matrix dimensions. When board is true, pixel represents the overall LCD destination rectangle. For traditional models, pixel is the first pixel's rectangle, and pitch's w and h specify spacing. Pure segment-display models may have no dot matrix. features.panelSvg indicates that the actual panel image is SVG, independently of board layout geometry. ink is the RGB ink color.
- Each item in icons is [src,dest,svg,name] or null. Prefer the standalone SVG when available; otherwise crop src from the panel image. Both are drawn at dest.
- pixels contains row-major brightness bytes, and status corresponds to the icons array. Both are bin; each point ranges from 0 to 255, with 0 transparent. held contains the key codes currently applied by the native backend. resetId increments on explicit reset.
- revision is the instance-level debug revision; treat it as 0 if it is missing on an older service. Execution control, debug writes, breakpoint configuration, and core stops increment the revision and trigger a frame. Intermediate frames may be coalesced; fetch the current page's data again on receiving a new revision. Hit records are retained by the core.
- LCD and status bar sampling follows the server configuration (default 60 Hz). Keypresses, resets, LCD settings, and debug revision changes trigger early sampling. No frame is sent if the image is unchanged and there are no input or debug events. Allow 500 ms for screen response after pausing. Slow connections may skip frames, and reconnection restores the state with a new model description and complete frame.

| Client message | Purpose |
| --- | --- |
| `["key",kiko,true]` / `["key",kiko,false]` | Press or release one unsigned-byte key code. Only the first press and the last source's release change the core's key state |
| `["release"]` | Release all keys held by this connection. Executes automatically on disconnect |
| `["pause",true]` / `["pause",false]` | Pause or resume, confirming the state with paused in the frame |
| `["reset"]` | Release all keys and reset the chipset, preserving the paused state |

Normal commands are limited to an encoded message length of 128 bytes. snapshotSave allows up to 1024 bytes. plugin, snapshotChunk, writeBlock, ropInject, ropLoad, ropCustomLoad, ropCompilerCompile, ropCompilerDatabaseLoad, and ropCompilerDatabaseLoadNamed allow up to 256 KiB plus 128 bytes; the SDK additionally limits ropLoad to 2048 bytes. The control operations above are confirmed through display frames. Debug operations use separate requests and responses.

## Debug data subscriptions

The following messages are supported when features.subscriptions at the end of the model description is true. The existing debug request and response can still be used independently.

```text
["subscribe",slot,generation,hz,name,...args]
["unsubscribe",slot]
["update",slot,generation,revision,error,data]
```

- slot is a per-connection integer from 0 to 31. Subscribing again to the same slot replaces the previous range. generation is a client-assigned uint32, updated whenever the range changes or the slot is reused. The client discards late packets with mismatched generations. revision uses the same debug revision as display frames, and multiple regular samples may have the same revision. Snapshot lists and the compiler detect changes independently, so receivers must not deduplicate them by revision.
- hz is an integer from 1 to 60. A complete snapshot is returned immediately after subscribing; subsequent complete snapshots are sent only when the data changes. error is an empty string on success. If the tool is unsupported or the range is invalid, it returns invalid and null and removes the subscription. An invalid message structure, out-of-range slot, or out-of-range frequency results in disconnection.
- Sampling takes place between CPU batches. Identical queries in the same cycle share the result. Periodic sampling stops while paused, except for QR codes, the ROP input area, plugins, and the buzzer, which continue sampling; a change in the debug revision triggers an immediate recheck. ROM is rechecked only on subscription, a range change, or a debug revision change. Actual frequency depends on core execution batches and data changes.
- Slow connections coalesce pending snapshots by slot; separate responses to debug commands are not coalesced. Unsubscribing does not retract messages already in flight. Disconnecting reclaims the connection's subscriptions; after successful reconnection, the SDK resubscribes to the ranges that are still valid. Hiding the browser page or switching away from a debugger page unsubscribes the corresponding queries.

| name | args | data | Default web Hz |
| --- | --- | --- | --- |
| plugin | Plugin id, string key | Variable object returned by the sample method of an instance plugin that declares stream. $error indicates that the subscription failed and stopped. Sampling continues at the subscribed frequency while paused | Specified by the plugin |
| cpu | None | architecture, paused, registers; see CPU debugging for the format | 60 (30 in inactive split panes) |
| position | None | pc, with lr added according to the model | 60 (30 in inactive split panes) |
| memory | Space name, display address, cell count 1–4096 | data is binary, with sp and cursor added according to the model. PC and LR use a separate position subscription to avoid resending unchanged memory | 60 (30 in inactive split panes) |
| watch | None | Same as the watch tool, including the call stack | 60 (30 in inactive split panes) |
| points | None | Same as the points tool. Read hits on demand when hit counts change | 30 |
| locks | None | Same as the locks tool | 30 |
| buzzer | None | `[sampleRate, period, high, tempo, audible, remainingMs]` | 60 |
| hardware | None | Hardware parameters, rechecked when the debug revision changes | 5 |
| snapshots | None | Tree node metadata only, rechecked after saving, deleting, or importing | 2 |
| rop | None | Same as the rop tool | 10 |
| ropCompiler | None | Same as the ropCompiler tool, rechecked after compilation, database changes, or clearing output | 1 |
| qr | None | Current QR code and history, polling REAL ROM on demand | 15 |
| variables | None | Same as the variables tool | 60 (30 in inactive split panes) |
| bitmap | Start address, byte count | Same as the bitmap tool | 30 |
| files | Directory address, entry count | Same as the files tool | 5 |
| calls | Function address or null, starting row | Same as the calls tool | 10 |
| trace | Starting row | Same as the trace tool, ePS only | 10 |

`features.buzzer` is true only on models with buzzer support. The emulator page sends `["subscribe", slot, generation, 60, "buzzer"]` after user interaction. The core sends only changed sound parameters; the frontend generates the square wave locally, without transferring PCM.

- `sampleRate` is 44100 Hz. `period` and `high` are the number of samples in a period and in its high level, respectively. Frequency is `sampleRate / period`. Sound is muted when `audible` is false or the period is zero.
- When `tempo` is 0 or 1, the core switches the intermittent sound state; 2 represents a one-shot tone (approximately 313 ms), and 3 represents continuous sound. The one-shot tone is scheduled to stop locally according to `remainingMs`. Monotonic time continues to advance while the CPU is paused.
- Sampling at 60 Hz may miss pulses shorter than one sampling interval. The client should mute immediately on disconnect and use the new snapshot upon reconnection.

```ts
const stop = client.subscribe('memory', 30, ['Ram', 0x9000, 1024],
  snapshot => drawBytes(snapshot.data))
stop() // Call when leaving the memory page
```

## CPU debugging

Each connection assigns its own 32-bit unsigned request ID, rid. Outstanding requests on the same connection use different IDs. The server limits each connection to 32 outstanding requests; exceeding the limit or using an invalid message structure results in disconnection.

```text
["debug",rid,"read"]
["debug",rid,"step"]
["debug",rid,"write",name,value]

["debug",rid,error,paused,architecture,registers]
```

The first three lines are requests and the last line is the response. The emulation thread executes commands in order and returns a complete snapshot after the operation. Responses go only to the requesting connection, are queued independently, and are not coalesced with display frames. Other debuggers can obtain the new state using read. The SDK provides `client.debug('read')`, `client.debug('step')`, and `client.debug('write','R0',0x2a)`, which return Promises. A request fails after disconnection or timeout (5 seconds for normal operations and 30 seconds for snapshot operations); write and step commands are not automatically replayed.

- An empty error string indicates success. running means the instance was not paused during a write or single step; invalid means the register does not exist, is read-only, or the value exceeds its mask; idle means a single instruction could not be completed. The current state is returned even on failure.
- registers is an array of `[name,value,writableMask]`. name is case-sensitive, and both values and masks are unsigned integers. A zero mask indicates read-only. All bits of a written value outside the mask must be zero. The readback result determines the final value.
- architecture is nX-U8, nX-U16, ePS, or T4x. On nX, PC is an even byte offset, and the full address is CSR × 65536 + PC. DSR is the temporary segment register within an instruction. ePS and T4x use word addresses for PC. On T4x, SP is derived from R8 and R9.
- Send `["pause",true]` first and wait for pause confirmation, then execute step or write. The instance remains paused after single-stepping. nX waits for an instruction to execute for up to 65536 chip clock cycles, during which peripherals and interrupts continue advancing. CPU sleep is not forcibly interrupted.

See the [TypeScript SDK](../../frontend/packages/sdk/index.ts) and the [debug integration tests](../../frontend/test/debug.mjs).


## Instance debug tools

The request is `["debug",rid,"tool",op,...args]`, and the response is `["debug",rid,error,paused,"",[],data]`. On error, data is null. Returns invalid for illegal parameters, an operation unsupported by the current architecture, an unavailable return address, and similar errors. The SDK's `client.tool(op,...args)` returns data on success and rejects the Promise on failure. Addresses, counts, and values in the table below are unsigned integers, flags are booleans, and row numbers start at 0. See DebugTools in the SDK for the complete result types.

|op|Arguments in order|Result or behavior|
|---|---|---|
|caps|None|spaces is a list of [name,display base,cell count,bit width,watchable]. unit is the code address unit byte or word. labels, locks, trace, advanced, variables, bitmap, files, calls, hardware, snapshots, qr, rop, and ropCompiler indicate available tools. liveMemory indicates that memory can be written while running|
|watch|None|Full pc, stop reason, stack, trace status, and architecture-specific counts or modes. The stack is ordered from innermost to outermost, with rows [PC,LR or null,SP,type,optional ER0,optional ER2]|
|labels|None|List of [group,address,length,name]. Code uses code addresses; Ram and SFR use data addresses|
|code|Position, whether to locate by address, optional row count, optional inclusion of display text|Returns index, total, pc, reason, breaks, and rows (96 rows by default, up to 512), each [address,machine code,raw instruction,reference address or -1,symbol,target symbol]. Locating by address keeps the previous six rows of context. When display text is requested, the result also includes a display array aligned with rows and a scope array [global label preceding the first row, most recent local label in that scope]. Missing names are empty strings; older services may not return scope|
|find|Starting row, search string, whether to search machine code, optional continuation after an address|Wraparound search returning the matching code address or null. If the fourth argument is true, the first argument is the previous matching code address rather than a row number|
|export|Starting row|text contains up to 4096 instructions, and total is the total instruction count|
|run|Action, target address|Run over or out while paused. ePS/T4x also support free and to; only to uses the target, pass 0 for the others. Confirm stopping through frames|
|memory|Space name, display address, cell count|Up to 4096 cells, each represented by one binary byte, truncated at the end of the region. Returns pc, plus sp, lr, and cursor according to the model|
|poke|Space name, display address, value|Write one cell. If liveMemory is false, pause first. T4x supports editing Registers, WRAM (0–15), DRAM, and Rom (0–255) while running. Writing R8, R9, or WRAM display addresses 0x180–0x1FF clears the debug call stack and resets the debug execution mode. Disassembly is regenerated after code changes|
|points|None|exec rows are [address,enabled,skip count,hit count]; memory rows are [address,is write,enabled,pause on hit,compare data,data,mask,skip count,hit count]. Also includes compare and target|
|exec|Code address, delete, enabled, skip count|Set or remove an execution breakpoint|
|break|Data address, is write, delete, enabled, pause on hit, compare data, data, mask, skip count|Configure reads and writes separately. Data comparison is supported only on ePS/T4x|
|compare|Mode, target value|Modes 0–6 respectively mean disabled, equal, not equal, greater than, less than, greater than or equal to, less than or equal to. nX uses SP; ePS uses STKPTR|
|hits|Data address, is write|Return the most recent records in reverse chronological order. nX returns up to 96 entries with stacks and registers; the value before a read is null. ePS/T4x return up to 512 entries|
|clear|None|Clear all memory hit records while retaining breakpoint configuration|
|locks|None|List of [address,current value,locked]|
|lock|Data address, action, value|add adds a watch while retaining existing locks, track adds a watch or unlocks, freeze locks, write changes a tracked or locked value, and delete removes it. Pass 0 when no value is required. Returns the list after the operation|
|clearPoints|exec, memory, or locks|Clear execution breakpoints, memory-access breakpoints, or watches and locks|
|readCode|Code, byte address, word count|Align the address down to an even address and return an array of 16-bit instruction words|
|writeBlock|Space name, absolute address, array of values|1–65536 cells per request. Values must fit the bit width of the space, and the range must not exceed the space. Returns the number of cells written. Code writes logical code low-byte first. A failed write may be partial|
|displaySettings|Object|An empty object reads the settings. nX may submit a subset of display and sound fields; see [MCP tool definitions](../../Plugins/modules/MCP/Tools.hpp)|
|hardware|None|cps is the number of cycles per second. When reference is true, display the multiplier relative to 1 MHz. battery_voltage and solar_voltage are battery and solar voltages (V). nX also provides threshold, brightness, buffer, and pd|
|configure|Parameter name, integer value|Returns updated hardware. hz directly accepts 1–268435456 Hz; cps accepts an exponent from 1 to 28, with the actual frequency equal to 2 raised to that power. threshold ranges from 0 to 63; brightness accepts a percentage from 100 to 800 and reads back a multiplier from 1 to 8. buffer ranges from 0 to 2, pd from 0 to 255, and irq from 5 to 63 and triggers an interrupt|
|reload|None|Reload the current model's ROM, reset, and invalidate the disassembly cache. On success, retains the previous pause state and increments resetId|
|qr|None|active, complete, version, data, current, pages, partial, lengths, and history. current is the current page number, pages is the total page count, partial is the current page's content, and lengths contains each page's byte count. History items are [ID,version,content]. Content, data, and partial are binary|
|rop|None|Available only on nX models with an input area. Returns base, size, input, and custom. input is the first 1024 bytes of the input area, and custom is a list of [name,[[absolute address,binary data],...]]|
|ropInputAn|Input area length|Fill the input area in X "an" mode and write the end marker. Length ranges from 0 to the input area limit minus 2|
|ropLoad|Binary data|Write data starting at the input area's base address, covering no more than the input area|
|ropInject|Absolute address, binary data|Write up to 65536 bytes to mapped memory. The address and length must lie entirely within the available range|
|ropTemplate|None|Returns a commented configuration template with multiple entries|
|ropCustomLoad|Configuration text|Parse `name = { address = "AA BB" }`. Entries and addresses may be separated by commas. Returns true on success, `{empty:true}` for an empty file, and `{line,expected}` for a syntax error. Only a complete, nonempty list replaces the current configuration|
|ropCustomApply|Zero-based index or configuration name|An index distinguishes configurations with the same name. The index may be followed by the `customRevision` returned by `rop`; outdated operations are rejected after a list update. Passing a name applies the first matching entry|
|ropCompiler|None|Returns source code, compiler output, actual base, requested base, success state, structured diagnostics, database status, filename, and command/data label counts|
|ropCompilerCompile|Source text, optional base address|Compile the Rop Compiler DSL. If no base address is specified, use `0x8154`. Source is limited to 256 KiB, and a `home:` directive may still override the requested base address|
|ropCompilerDatabaseLoad|Database text|Load the address and name list, supporting command lines and `d_` data labels. Text is limited to 256 KiB|
|ropCompilerDatabaseLoadNamed|Database text, filename|Load the database and record the filename provided by the frontend (filename only, no local path)|
|ropCompilerDatabaseUnload|None|Unload the current Rop Compiler database and invalidate existing compiler output, without affecting the source draft|
|ropCompilerClearOutput|None|Clear compiler output and compilation status without affecting source or database|
|ropCompilerInject|None|Write the most recent successful compilation output to the compilation base address|
|snapshots|None|Returns an array of [ID,parent ID,label,Unix seconds,original byte count,compressed byte count,preview byte count]|
|snapshotSave|Parent ID, label|Save and return the new node ID. Parent ID 0 saves at the root|
|snapshotPreview|Node ID|Binary preview. The old format is BMP; the new format starts with 4C 43 44 01, followed by LCD pixels and status icon opacities in the same format as frame. A length of 0 means there is no preview|
|snapshotLoad|Node ID|Load the chipset and peripherals, release keys, increment resetId, and retain the running or paused state from before the successful load|
|snapshotDelete|Node ID|Delete the entire subtree. The client confirms before sending the command|
|snapshotExport|Node ID, include descendants|Prepare a file and return its total byte count. ID 0 exports all nodes|
|snapshotRead|Byte offset|Read up to 256 KiB of binary data. Release the export buffer at the end of the file|
|plugins|None|Array of instance tabs visible to the current connection. Each contains id, title, renderer (currently divkit), an optional stream boolean, and a locales language dictionary (language ID → translation key → text)|
|plugin|Plugin id, JSON string|Send action and values. A recoverable failure returns an error string. open returns document and optional variables and strings; subsequent operations return variable increments. A stream object (hz, key) can be attached to start or replace a subscription, and null stops it. See [DivKit debugger tabs](../../Plugins/README.md#divkit-debugger-tabs)|
|snapshotChunk|Byte offset, binary data|Upload sequentially starting at offset 0, with 1–262144 bytes per chunk. Returns the accumulated byte count|
|snapshotImport|Total byte count|Check upload length and file integrity, reassign IDs, preserve branch structure, and merge into the current tree|
|variables|None|complex and rows. Each row is [name,real part,imaginary part], with each part [address,BCD-decoded text,raw hexadecimal]. Theta's imaginary part is null. Complex mode hides PreAns|
|bitmap|Start address, byte count|Returns binary data, wrapping at the 20-bit address boundary, up to 131073 bytes. The frontend arranges bits continuously from high to low without padding at row ends|
|files|Directory address, entry count|fx-5800P only. Pass 0,0 for the root directory; subdirectories use the address and count returned by the parent. Returns at and rows, each [filename byte string,absolute address,length or entry count,is directory,address valid]|
|callControl|Action, optional filter parameters|start is followed by the caller's return address LR and callee address PC; pass null for either to leave it unrestricted. start clears old records. stop stops and retains records, while clear clears records and preserves the current recording state. Returns true|
|calls|Function address or null, starting row|Returns epoch, active, full, caller, callee, total, count, and rows. total is the total number of calls; count is the row count of the current list. At most 256 rows, starting from row 0. A null query returns [PC,count] in order of first occurrence; a specified PC returns [LR,arguments] in chronological order. nX and T4x store R0 through R3 in bytes from low to high; ePS stores ACC|
|callStack|epoch, function address, call index within that function|Returns the stack text at the time of the call. The index starts at 0. Restarting or clearing changes epoch; old requests return invalid|
|record|Enabled, capacity, clear|Configure the ePS trace buffer|
|trace|Reverse-order offset|total and up to 256 rows, each [instruction count,cycles,PC,instruction,next PC,A,STATUS]|

The native instance owns the snapshot tree and automatically writes it to `snapshots.snapshot` in the model directory. Save, load, and delete send commands only, and a preview is fetched separately when a node is selected. Only explicit import and export transfer .snapshot files. Each connection handles one file at a time, with a maximum size of 128 MiB; disconnecting discards transfer buffers. The SDK provides `client.exportSnapshots(root,descendants)` and `client.importSnapshots(bytes)`. The file format follows the desktop version; use snapshots for the same model and ROM.

Function call records are owned by the instance and shared by all clients. Switching pages, unsubscribing, and disconnecting do not stop recording. Up to 65536 records and a total of 32 MiB of call stack text are retained. When the next record would exceed a limit, existing records are retained and recording stops, setting full to true.

Debug configuration belongs to the instance. Disconnecting does not remove breakpoints, unlock addresses, or stop tracing. After reconnecting, query capabilities and current state first. Code addresses and memory display addresses are handled separately: for example, an ePS or T4x ROM cell address is the code word address multiplied by 2. Limit reads and writes to the base and size of the space.
