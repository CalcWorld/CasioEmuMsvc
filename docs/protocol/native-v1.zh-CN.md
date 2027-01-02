# 原生前端协议 v1

[English](native-v1.md) | **简体中文**

原生端的 [Protocol.hpp](../../CasioEmuMsvc/src/Server/Protocol.hpp) 定义消息、限制及编码，[HttpRoutes.hpp](../../CasioEmuMsvc/src/Server/HttpRoutes.hpp) 注册 HTTP 接口。客户端的 [protocol.ts](../../frontend/packages/sdk/protocol.ts) 定义路由、消息元组、限制与错误类型。修改协议后运行[一致性测试](../../frontend/test/protocol.mjs)。

## 机型与实例

除在线机型外，服务不检查请求来源。部署方负责在请求进入服务前对所有 HTTP 路由和 WebSocket 握手执行身份认证与来源校验。

默认入口为 http://127.0.0.1:8796/ 。机型 id 和运行实例 instanceId 都是不透明字符串，不能转成 JS Number。本地机型按目录标识，启动后 instanceId 与 id 相同。在线机型按提供方的 id 标识，启动后另分配 instanceId。同一来源的同一机型同时最多运行一个实例。

| HTTP 请求 | 作用 |
| --- | --- |
| GET `/api/service` | 当前服务在本进程内的 generation 序号 |
| POST `/api/service/restart` | 仅 Headless 模式提供，桌面 IPC 不支持整体重启。202 返回重启前的 generation。所有实例结束，服务重新监听后 generation 递增。客户端轮询 GET /api/service 确认 |
| POST `/api/instances/{id}/restart` | 使用同一 ID 重启已有实例，首帧就绪返回 204，原连接需重新连接 |
| GET `/api/plugins` | 清单、schema 字段声明和 settings 实际值。服务级含 running、pending。可从 failure 获得实例加载及后台错误 |
| PUT `/api/plugins/{id}` | JSON 为 enabled 和完整的 settings 值对象。按照 schema 校验 boolean、integer、number、string、enum。成功返回 204，无效值返回 400 |
| GET `/api/settings/lcd/rates` | 返回内核支持的 LCD 帧率数组 |
| GET / PUT `/api/settings/lcd` | GET 返回 `{"ghosting":true,"fps":60}` 形式的当前配置。PUT 提交完整配置，ghosting 为布尔值，fps 为 15、30、60、90、120 或 144。持久化并排队通知所有实例后返回 204，参数不合法返回 400 |
| GET `/api/startup` | 返回 notice、licenses、tag、commit |
| GET `/api/startup/update` | 支持更新检查时可用。202 等待，204 无更新，200 返回 tag、url、title、notes |
| GET `/api/local/models` | 本地 models、预启动机型 selected、本地包导入导出标志 modelTransfer 和可选的在线功能标志 onlineModels。机型含 id、name、folder、width、height、source、face、hardware、family（本地系列名称）、familyOrder（系列升序排序值）、board、panelSvg、real、state、instanceId、panelRevision、activePresentation、version、romNames、checksum |
| GET `/api/local/models/{id}/panel` | 已保存配置对应的面板图。SDK 使用 panelRevision 作为查询参数 v |
| POST `/api/local/clone/{id}` | 复制本地机型。提交 `{"folder":"副本目录","name":"机型名","saves":false}`，返回新机型的 `{"id":"…"}`。同名目录不会被覆盖。 |
| GET / PUT `/api/local/editor/{id}` | 获取编辑快照或保存并返回新快照 |
| POST `/api/local/refresh` | 重新扫描本地目录，成功返回 204 |
| POST `/api/local/launch` | 请求体为本地机型 id 原文。启动或复用实例，首帧就绪后返回 204，机型不存在返回 404，启动失败或等待首帧超过 12 秒返回 503。超时时仅创建该实例的请求会发出正常停止命令，复用请求不会停止已有实例 |
| POST `/api/local/import`、`/api/local/export/{id}` | 导入、导出本地机型包。以 `model_transfer=0` 启动服务后，modelTransfer 为 false，两个接口返回 403 forbidden |
| GET `/api/online/status` | 返回 address、signedIn 和 sessionOnly |
| POST `/api/online/address`、`/api/online/login`、`/api/online/logout` | 保存服务地址、获取授权链接、登出并停止全部在线实例。本地实例不受影响 |
| GET `/api/online/models` | 只读缓存，返回 models，每项含 id、name、family、real、state、instanceId。已加载的实例还提供 width、height |
| POST `/api/online/refresh` | 从提供方更新目录并返回与 GET 相同结构的列表 |
| POST `/api/online/launch` | 请求体为在线机型 id 原文。首帧就绪后返回对应的完整机型记录。已有实例直接复用，正在关闭或达到服务全局实例上限返回 409 |
| GET `/api/instances` | 返回 instances 数组，每项含 id（实例 ID）、modelId、online、name 和 state |
| DELETE `/api/instances/{id}` | 停止实例。204 表示停止请求成功，202 表示仍在退出 |
| GET `/api/instances/{id}/panel` | 返回面板资源。本地机型未启动时也可用机型 id 获取缩略图 |

本地和在线启动共用 `max_instances` 上限（默认 0，不限）。达到上限时新启动返回 HTTP 409 和 `{"error":"instance-limit"}`，仍可进入已有实例。

列表状态为 off、starting、running、closing。未分配实例时 instanceId 为 null。启动器按机型 id 更新卡片，使用 instanceId 打开 `/emu/#?id={id}`、`/debugger/#?id={id}` 和 `/ws?id={id}`。命令行指定 model 时，/ws 可省略 id。

在线机型要求构建支持，且对端为 127.0.0.1，Host 为 127.0.0.1 或 localhost 加监听端口，不带代理转发头。在线 POST 需同源 HTTP Origin 和 `X-CasioEmu-Local-Manager: 1`。登录无需请求体，授权回调固定为 `http://127.0.0.1:<port>/online-approval/<state>`。在线实例的停止、重启和 WebSocket 握手也要求同源 Origin。代理访问时 onlineModels 为 false，实例列表、插件诊断和 MCP 仅提供本地实例，在线接口和在线面板返回 403。

### 本地编辑与包管理

`name` 保留配置名称。`romNames` 是按 ROM 内部版本号前 6 字节匹配的候选机型名称数组，按数据库顺序去重。尚未识别或没有匹配时返回空数组。替换 ROM 后可调用 `POST /api/local/refresh` 重新识别。

编辑快照 PUT 的 JSON 请求体上限 4 MiB。提交 revision、general、keys、sprites 和 status，字段参见 [EditorModel](../../frontend/packages/sdk/modelEditor.ts)。收到 409 stale 时重新读取并核对改动。保存不会替换正在运行的布局。activePresentation 提供启动时的 name、width、height、face、source、board、panelSvg 和 panelRevision。运行中的在线机型、实例列表也提供这组字段。编辑快照中的 revision 用于检查保存冲突，panelRevision 仅标识图片内容。

### 浏览器缓存与导航

- 内嵌网页响应带有 `Vary: Accept-Encoding`。gzip 和原始内容使用各自的 SHA-256 ETag，均可通过 HEAD 获取长度。显式指定 `webroot` 时直接读取外部文件。

- 本地列表、编辑器、模拟器和截图使用 `/api/local/models/{id}/panel?v={panelRevision}`。在线实例使用 `/api/instances/{id}/panel?v={panelRevision}`。panelRevision 为原始图片字节的 SHA-256 小写十六进制摘要。外部更换图片后需重新扫描。运行中的本地实例记录启动时的图片路径，不保存旧文件副本。
- 匹配内容摘要的面板和 Vite 带哈希的构建资源使用 `private, max-age=31536000, immutable`。其他静态文件、HTML 和缺失或不匹配版本号的面板使用 `private, no-cache`。GET 和 HEAD 支持 ETag 与 If-None-Match，匹配时返回 304。动态接口使用 `no-store`。
- 启动器将临时 attempt 放入 URL 片段，首帧成功或启动失败后清除。编辑器使用 `/#?edit={id}`。这些片段留在浏览器中，WebSocket 握手仍发送 id 查询参数。

导入请求体为非空的原始包数据，最大 256 MiB。可用 `X-CasioEmu-Package-Name` 指定目录名，成功返回 201。导出返回二进制包。两种操作的 HTTP 浏览器 SDK 均使用 `X-CasioEmu-Package-Password-Base64`，值为密码 UTF-8 字节的 Base64 编码。无此请求头时，服务端也接受 `X-CasioEmu-Package-Password` 中的原始 UTF-8 字节。导出省略密码则不加密。

### 错误返回

应用层的 HTTP API 失败时返回 JSON，例如 `{"error":"rom-format","field":"romPath"}`。error 是机器可读的错误码，field 和 detail 可选。SDK 抛出 ApiError，含 status、code、field 和 detail。按状态和错误码处理，不依赖详情文字。连接失败仍由 fetch 抛出网络异常。

| HTTP | 示例 |
| --- | --- |
| 400 | invalid、invalid-package、invalid-address |
| 401 / 403 | sign-in-required、expired / forbidden |
| 404 | not-found |
| 409 | stale、starting、instance-busy、instance-limit |
| 413 | payload-too-large，也用于空的导入或保存请求体 |
| 422 | password-required、password-invalid、nonportable-path、rom-format |
| 500 / 502 / 503 | internal、settings-write-failed / provider-failed / launch-failed |

WebSocket 保留 v1 数组中的 error 字段。HTTP 错误对象只用于请求响应接口。

## WebSocket 数据

服务端与客户端协商 permessage-deflate。仅在握手成功协商后，服务端对编码后长度大于或等于 1024 字节的消息请求压缩。小消息仍用未压缩的二进制帧。客户端未声明支持时整条连接均不压缩。浏览器负责协商与解压，客户端发送方向由客户端控制。无需在 MessagePack 中添加压缩字段。

消息大小限制仍按解压后的数据计算。浏览器连接的限制不适用于内部管道。



实例启动后连接同源 `/ws?id={id}`。每条二进制 WebSocket 消息为一个完整的 MessagePack 数组。服务端先发送机型描述，再推送最新完整帧。客户端可以忽略数组末尾新增字段。

```text
["model",1,name,source,face,keys,width,height,pitch,pixel,icons,board,defs,ink,features]
["frame",seq,paused,pixels,status,held,resetId,revision]
```

- 矩形格式为 [x,y,w,h]。source、face 分别是面板图源矩形和逻辑目标矩形。keys 中每项为 [kiko,keyname,rect,shape]，shape 为空时回退到矩形，否则用 SVG 几何轮廓和共享 defs。坐标相对于逻辑面板。
- width 和 height 是导出的点阵尺寸。board 为 true 时 pixel 代表 LCD 整体目标矩形。传统机型中 pixel 为首个像素矩形，步距由 pitch 的 w 和 h 给出。纯段码机型可以没有点阵。features.panelSvg 表示实际面板图片是否为 SVG，与 board 布局几何独立。ink 是 RGB 墨色。
- icons 中每项为 [src,dest,svg,name] 或 null。优先使用独立 SVG，缺失时从面板图按 src 裁剪，均绘于 dest。
- pixels 为行优先的亮度字节，status 对应 icons 数组，均为 bin，每点 0 至 255，0 为透明。held 为原生端当前施加的按键码，resetId 在显式复位时递增。
- revision 为实例级调试版本，旧服务缺少该字段时按 0 处理。执行控制、调试写入、断点配置及核心停止会使版本递增并触发帧。可以合并中间帧，收到新版本时重新获取当前页数据。命中记录由核心保留。
- LCD 和状态栏按服务端配置采样（默认 60 Hz），按键、复位、LCD 设置和调试版本变化时提前采样。画面无变化且无输入或调试事件时不发送。暂停后允许 500 ms 的屏幕响应时间。慢连接允许跳帧，重连后用新的机型描述和完整帧恢复。

| 客户端消息 | 作用 |
| --- | --- |
| `["key",kiko,true]` / `["key",kiko,false]` | 按下或释放一个无符号字节键码。仅第一次按下和最后一个来源释放会改变核心按键状态 |
| `["release"]` | 释放本连接全部按键。断开时自动执行 |
| `["pause",true]` / `["pause",false]` | 暂停或继续，以帧内的 paused 确认状态 |
| `["reset"]` | 释放全部按键并复位芯片组，保留暂停状态 |

普通命令按编码后的消息长度限制为 128 字节。snapshotSave 最多 1024 字节。plugin、snapshotChunk、writeBlock、ropInject、ropLoad、ropCustomLoad、ropCompilerCompile、ropCompilerDatabaseLoad 和 ropCompilerDatabaseLoadNamed 支持扩大到 256 KiB 加 128 字节，SDK 对 ropLoad 另限 2048 字节。上述控制操作通过显示帧确认。调试操作使用独立的请求和响应。

## 调试数据订阅

机型描述末尾的 features.subscriptions 为 true 时支持下列消息。原有 debug 请求和应答仍可单独使用。

```text
["subscribe",slot,generation,hz,name,...args]
["unsubscribe",slot]
["update",slot,generation,revision,error,data]
```

- slot 为每条连接独立的 0–31 整数。同一 slot 再次订阅会覆盖原范围。generation 是客户端分配的 uint32，每次换区或复用 slot 时更新。客户端丢弃不匹配的迟到包。revision 与显示帧使用同一个调试版本号，多次常规采样可以有相同的 revision。快照列表和编译器独立检测变化，接收方不能按 revision 去重。
- hz 为 1–60 的整数。订阅后立即返回完整快照，其后仅在数据变化时发送完整快照。error 成功时为空字符串。工具不支持或范围无效时返回 invalid 和 null，并移除该订阅。消息结构错误、slot 或频率越界会断开连接。
- 在 CPU 批次之间采样。同一轮相同查询共享结果。暂停时停止周期采样，二维码、ROP 输入区、插件和蜂鸣器继续采样，调试版本变化时立即复核。ROM 仅在订阅、换区和调试版本变化时复核。实际频率受核心执行批次和数据变化影响。
- 慢连接按 slot 合并待发快照，调试命令的独立应答不参与合并。取消订阅不撤回已经在途的消息。断开时回收连接的订阅，SDK 重连成功后重订仍有效的范围。浏览器隐藏或切走调试页时取消对应订阅。

| name | args | data | 网页默认 Hz |
| --- | --- | --- | --- |
| plugin | 插件 id、字符串 key | 已声明 stream 的实例插件的 sample 方法返回的变量对象。$error 表示该订阅已失败并停止。暂停时按订阅频率继续采样 | 由插件指定 |
| cpu | 无 | architecture、paused、registers，格式见 CPU 调试 | 60（非活动分屏 30） |
| position | 无 | pc，按机型附加 lr | 60（非活动分屏 30） |
| memory | 空间名、显示地址、单元数 1–4096 | data 二进制，按机型附加 sp 和 cursor。PC、LR 单独订阅 position，避免重复发送未变化的内存 | 60（非活动分屏 30） |
| watch | 无 | 同 watch 工具，含调用栈 | 60（非活动分屏 30） |
| points | 无 | 同 points 工具。命中计数变化后按需读取 hits | 30 |
| locks | 无 | 同 locks 工具 | 30 |
| buzzer | 无 | `[sampleRate, period, high, tempo, audible, remainingMs]` | 60 |
| hardware | 无 | 硬件参数，调试版本变化时复核 | 5 |
| snapshots | 无 | 仅树节点元数据，保存、删除或导入后复核 | 2 |
| rop | 无 | 同 rop 工具 | 10 |
| ropCompiler | 无 | 同 ropCompiler 工具，编译、数据库变更或清空输出后复核 | 1 |
| qr | 无 | 当前二维码和历史，按需轮询 REAL ROM | 15 |
| variables | 无 | 同 variables 工具 | 60（非活动分屏 30） |
| bitmap | 起始地址、字节数 | 同 bitmap 工具 | 30 |
| files | 目录地址、条目数 | 同 files 工具 | 5 |
| calls | 函数地址或 null、起始行号 | 同 calls 工具 | 10 |
| trace | 起始行号 | 同 trace 工具，仅 ePS | 10 |

`features.buzzer` 仅在支持蜂鸣器的机型中为 true。模拟器页面在用户交互后发送 `["subscribe", slot, generation, 60, "buzzer"]`。核心只发送变化后的发声参数，前端本地生成方波，无需传输 PCM。

- `sampleRate` 为 44100 Hz，`period` 和 `high` 分别为周期和高电平的采样点数。频率为 `sampleRate / period`。当 `audible` 为假或周期为零时静音。
- `tempo` 为 0 或 1 时由核心切换间歇发声状态，2 为单次发声（约 313 ms），3 为连续发声。单次发声按 `remainingMs` 在本地安排停止。暂停 CPU 时仍按单调时间推进。
- 60 Hz 采样可能漏掉短于一次采样间隔的脉冲。断线时客户端应立即静音，重连后以新快照为准。

```ts
const stop = client.subscribe('memory', 30, ['Ram', 0x9000, 1024],
  snapshot => drawBytes(snapshot.data))
stop() // 离开内存页时调用
```

## CPU 调试

每个连接自行分配 32 位无符号请求编号 rid，同一连接上尚未完成的请求使用不同编号。服务端限制每个连接最多 32 条未完成请求，超限或消息结构错误将断开连接。

```text
["debug",rid,"read"]
["debug",rid,"step"]
["debug",rid,"write",name,value]

["debug",rid,error,paused,architecture,registers]
```

前三行为请求，最后一行为响应。模拟线程按顺序执行命令并返回操作后的完整快照。响应只发到请求连接，独立排队，不参与显示帧合并。其他调试器可通过 read 获取新状态。SDK 对应接口为 `client.debug('read')`、`client.debug('step')` 和 `client.debug('write','R0',0x2a)`，返回 Promise。连接中断或超时后（普通操作 5 秒，快照操作 30 秒）请求失败，不自动重放写入或单步命令。

- error 为空字符串表示成功。running 表示写入或单步时未暂停，invalid 表示寄存器不存在、只读或数值超出掩码，idle 表示未能完成单条指令。即使失败也返回当前状态。
- registers 是 `[name,value,writableMask]` 的数组。name 区分大小写，数值和掩码均使用无符号整数。掩码为零表示只读，写入值在掩码之外的位必须全部为零。最终值以回读结果为准。
- architecture 为 nX-U8、nX-U16、ePS 或 T4x。nX 的 PC 为偶数字节偏移，完整地址为 CSR × 65536 + PC。DSR 是指令内的临时段寄存器。ePS 和 T4x 的 PC 使用字地址。T4x 的 SP 从 R8、R9 导出。
- 先发 `["pause",true]` 并等待暂停确认，再执行 step 或 write。单步后保持暂停。nX 在最多 65536 次芯片时钟内等待指令执行，期间外设和中断仍会推进。CPU 休眠时不强制解除待机。

参见 [TypeScript SDK](../../frontend/packages/sdk/index.ts) 和 [调试联调测试](../../frontend/test/debug.mjs)。

## 实例调试工具

请求为 `["debug",rid,"tool",op,...args]`，应答为 `["debug",rid,error,paused,"",[],data]`。错误时 data 为 null，非法参数、当前架构不支持的操作、无可用返回地址等返回 invalid。SDK 的 `client.tool(op,...args)` 成功时返回 data，失败时拒绝 Promise。下表中的地址、数量与数值均为无符号整数，开关均为布尔值，行号从 0 开始。完整结果类型见 SDK 的 DebugTools。

|op|按顺序传入的参数|结果或行为|
|---|---|---|
|caps|无|spaces 为 [名称,显示基址,单元数,位宽,可监视] 列表。unit 为代码地址单位 byte 或 word。labels、locks、trace、advanced、variables、bitmap、files、calls、hardware、snapshots、qr、rop、ropCompiler 指示可用工具。liveMemory 表示运行时可写内存|
|watch|无|完整 pc、停止原因 reason、栈、跟踪状态及各架构的计数或模式。栈从内到外，行格式为 [PC,LR 或 null,SP,类型,可选 ER0,可选 ER2]|
|labels|无|[组,地址,长度,名称] 列表。Code 为代码地址，Ram 和 SFR 为数据地址|
|code|位置,是否按地址定位,可选行数,可选是否附显示文本|返回 index、total、pc、reason、breaks 和rows（默认 96 行，最多 512 行），每行 [地址,机器码,原始指令,引用地址或 -1,符号,目标符号]。按地址定位时保留前六行上下文；请求显示文本时另有与 rows 对齐的 display 数组及 scope 数组 [首行之前的全局标签, 该作用域内最近的局部标签]，缺失的名称为空字符串，旧服务可能不返回 scope|
|find|起始行号,搜索串,是否搜机器码,可选从地址之后继续|循环查找，返回匹配的代码地址或 null。第四个参数为 true 时，第一个参数是上次匹配的代码地址而不是行号|
|export|起始行号|text 为最多 4096 条指令的文本，total 为总指令数|
|run|动作,目标地址|暂停时执行 over 或 out。ePS/T4x 另支持 free、to，仅 to 使用目标，其余传 0。通过帧确认停止|
|memory|空间名,显示地址,单元数|最多 4096 个单元，每单元占一个二进制字节，到区域末尾截断。返回 pc，按机型附加 sp、lr 和 cursor|
|poke|空间名,显示地址,值|写单个单元。liveMemory 为假时须先暂停。T4x 支持运行中编辑 Registers、WRAM（0–15）、DRAM 和 Rom（0–255）。写入 R8、R9 或 WRAM 显示地址 0x180–0x1FF 会清空调试调用栈并重置调试运行模式。代码改写后重新生成反汇编|
|points|无|exec 行为 [地址,启用,跳过次数,命中次数]，memory 行为 [地址,是否写,启用,命中暂停,比较数据,数据,掩码,跳过次数,命中次数]，另含 compare 和 target|
|exec|代码地址,删除,启用,跳过次数|设置或移除执行断点|
|break|数据地址,是否写,删除,启用,命中暂停,比较数据,数据,掩码,跳过次数|读写分别配置。仅 ePS/T4x 支持数据比较|
|compare|模式,目标值|模式 0–6 依次为关闭、等于、不等于、大于、小于、大于等于、小于等于。nX 使用 SP，ePS 使用 STKPTR|
|hits|数据地址,是否写|按时间倒序返回最近的记录。nX 最多返回 96 条并附栈和寄存器，读取前的值为 null。ePS/T4x 最多返回 512 条|
|clear|无|清除全部内存命中记录，保留断点配置|
|locks|无|[地址,当前值,是否锁定] 列表|
|lock|数据地址,动作,值|add 添加监视且保留已有锁，track 添加监视或解锁，freeze 锁定，write 更改跟踪或锁定的值，delete 移除。无须值时传 0，操作后返回列表|
|clearPoints|exec、memory 或 locks|清空执行断点、访存断点或监视与锁定项|
|readCode|Code,字节地址,字数|向下对齐至偶数地址，返回 16 位指令字数组|
|writeBlock|空间名,绝对地址,值数组|每次 1–65536 个单元，值须符合该空间的位宽，范围不得超出空间；返回写入单元数。Code 表示按低字节优先写逻辑代码。失败可能部分写入|
|displaySettings|对象|空对象读取，nX 可提交部分显示及声音字段，参见 [MCP 工具定义](../../Plugins/modules/MCP/Tools.hpp)|
|hardware|无|cps 为每秒周期数，reference 为 true 时显示相对 1 MHz 的倍率。battery_voltage 和 solar_voltage 为电池及太阳能电压（V）。nX 另有 threshold、brightness、buffer、pd|
|configure|参数名,整数值|返回更新后的 hardware。hz 直接输入 1–268435456 Hz，cps 输入指数 1–28，实际频率为 2 的该次幂。threshold 取 0–63，brightness 输入百分数 100–800，读回 1–8 倍。buffer 取 0–2，pd 取 0–255，irq 取 5–63 并触发中断|
|reload|无|重新读入本机型 ROM，复位并使反汇编缓存失效。成功后保留原暂停状态并递增 resetId|
|qr|无|active、complete、version、data、current、pages、partial、lengths、history。current 为当前页码，pages 为总页数，partial 是当前页内容，lengths 为各页字节数。历史项为 [ID,版本,内容]，内容和 data、partial 均为二进制|
|rop|无|仅 nX 且有输入区的机型可用。返回 base、size、input 和 custom。input 是输入区前 1024 字节，custom 是 [名称,[[绝对地址,二进制数据],...]] 列表|
|ropInputAn|输入区长度|以 X "an" 模式填充输入区并写入结束标记。长度范围为 0 至输入区上限减 2|
|ropLoad|二进制数据|将数据写入输入区起始地址，最多覆盖输入区范围|
|ropInject|绝对地址,二进制数据|将至多 65536 字节写入映射内存。地址和长度必须完全落在可用范围内|
|ropTemplate|无|返回带注释的多条目配置模板|
|ropCustomLoad|配置文本|解析 `name = { address = "AA BB" }`，条目和地址间可用逗号分隔。成功返回 true，空文件返回 `{empty:true}`，语法错误返回 `{line,expected}`。仅完整且非空的列表替换当前配置|
|ropCustomApply|从 0 开始的序号或配置名称|按序号区分同名配置。序号后可传 `rop` 返回的 `customRevision`，列表更新后拒绝过期操作。传名称时应用第一个匹配项|
|ropCompiler|无|返回源码、编译输出、实际基址、请求基址、成功状态、结构化诊断、数据库状态、文件名以及命令/数据标签数量|
|ropCompilerCompile|源码文本,可选基地址|编译 Rop Compiler DSL；未指定基地址时使用 `0x8154`。源码上限 256 KiB，`home:` 指令仍可覆盖请求基地址|
|ropCompilerDatabaseLoad|数据库文本|加载地址和名称列表，支持命令行及 `d_` 数据标签。文本上限 256 KiB|
|ropCompilerDatabaseLoadNamed|数据库文本,文件名|加载数据库并记录前端提供的文件名（仅文件名，不含本机路径）|
|ropCompilerDatabaseUnload|无|卸载当前 Rop Compiler 数据库，同时使已有编译输出失效，不影响源码草稿|
|ropCompilerClearOutput|无|清空编译输出和编译状态，不影响源码和数据库|
|ropCompilerInject|无|将最近一次成功编译的输出写入编译基址|
|snapshots|无|返回 [ID,父 ID,标签,Unix 秒,原始字节数,压缩字节数,预览字节数] 的数组|
|snapshotSave|父 ID,标签|保存并返回新节点 ID。父 ID 为 0 时保存到根目录|
|snapshotPreview|节点 ID|二进制预览。旧版为 BMP，新版以 4C 43 44 01 开头，后接与 frame 相同的 LCD 像素和状态图标透明度。长度为 0 时无预览|
|snapshotLoad|节点 ID|载入芯片和外设，释放按键，递增 resetId，保留成功加载前的运行或暂停状态|
|snapshotDelete|节点 ID|删除整棵子树。发命令之前由客户端确认|
|snapshotExport|节点 ID,包含后代|准备文件并返回总字节数。ID 为 0 时导出全部|
|snapshotRead|字节偏移|读取至多 256 KiB 二进制数据。读到末尾释放导出缓冲区|
|plugins|无|当前连接可见的实例标签数组，每项含 id、title、renderer（当前为 divkit）、可选的 stream 布尔标志和 locales 语言字典（语言 ID → 词条 → 文本）|
|plugin|插件 id、JSON 字符串|发送 action 和 values。可恢复失败返回 error 字符串。open 返回 document 及可选 variables、strings，后续操作返回 variables 增量。可附带 stream 对象（hz、key）启动或更换订阅，null 停止。见 [DivKit 标签页](../../Plugins/README.zh-CN.md#divkit-调试器标签页)|
|snapshotChunk|字节偏移,二进制数据|从偏移 0 开始顺序上传，每块 1–262144 字节，返回累计字节数|
|snapshotImport|总字节数|检查上传长度和文件完整性，重新分配 ID，保留分支结构并合入当前树|
|variables|无|complex 和 rows。每行 [名称,实部,虚部]，每个部分为 [地址,BCD 解码文本,原始十六进制]。Theta 的虚部为 null。复数模式隐藏 PreAns|
|bitmap|起始地址,字节数|返回二进制数据，按 20 位地址回绕，最多 131073 字节。前端从高位到低位连续排列，行尾不补齐|
|files|目录地址,条目数|仅 fx-5800P。根目录传 0,0，子目录使用上级返回的地址和计数。返回 at、rows，每行 [名称字节串,绝对地址,长度或条目数,是否目录,地址有效]|
|callControl|动作,可选过滤参数|start 后跟调用者返回地址 LR 和被调用地址 PC，各自传 null 表示不限。start 清空旧记录。stop 停止并保留记录，clear 清空并保持当前录制状态。返回 true|
|calls|函数地址或 null,起始行号|返回 epoch、active、full、caller、callee、total、count、rows。total 为所有调用次数，count 为当前列表行数。最多 256 行，从第 0 行起。null 查询按首次出现顺序返回 [PC,次数]，指定 PC 按发生顺序返回 [LR,参数]。nX 和 T4x 从低到高每字节存 R0 至 R3，ePS 存 ACC|
|callStack|epoch,函数地址,该函数内的调用序号|返回调用时的栈文本。序号从 0 起。重新开始或清空会改变 epoch，旧请求返回 invalid|
|record|启用,容量,清空|配置 ePS 跟踪缓冲区|
|trace|倒序偏移|total 和最多 256 行 rows，每行 [指令计数,周期,PC,指令,下一 PC,A,STATUS]|

快照树由原生实例持有，自动写入机型目录的 `snapshots.snapshot`。保存、加载、删除只发送命令，选中节点时单独取预览。显式导入导出才传输 .snapshot 文件。同一连接一次只处理一个文件，最大 128 MiB，断开时丢弃传输缓冲区。SDK 提供 `client.exportSnapshots(root,descendants)` 和 `client.importSnapshots(bytes)`。文件格式沿用桌面版，使用相同机型和 ROM 的快照。

函数记录由实例持有，所有客户端共享。切页、取消订阅和断开连接都不会停止录制。最多保存 65536 条记录，调用栈文本合计上限为 32 MiB。下一条记录超限时保留已有记录并停止录制，full 变为 true。

调试配置归实例所有。断开连接不移除断点、不解锁、不停止跟踪。重连后先查询能力及当前状态。代码地址与内存显示地址分开处理，例如 ePS 与 T4x 的 ROM 单元地址为代码字地址乘 2。请按空间基址和大小限制读写范围。
