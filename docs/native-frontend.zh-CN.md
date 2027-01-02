# CasioEmuMsvc 原生核心与自定义前端

[English](native-frontend.md) | **简体中文**

浏览器、桌面 WebView 和 Android WebView 共用启动器、模拟器和调试器。浏览器通过 HTTP 和 WebSocket 连接原生服务，WebView 通过 IPC 连接宿主。模拟由原生 C++ 工作进程执行。参见[启动与操作](../frontend/README.zh-CN.md)、[构建矩阵](native-build-matrix.zh-CN.md)和[协议 v1](protocol/native-v1.zh-CN.md)。

## 一个原生程序，多种启动方式

沿用现有原生可执行目标。核心由 CMake 构建为 CasioEmuNativeCore 静态库。默认桌面仍生成兼容的同一个可执行文件，按参数选择桌面、服务或工作进程。原生服务不占用已有的 WASM 目标名 CasioEmuCore。

| 启动示例 | 行为 |
| --- | --- |
| `CasioEmuMsvc.exe` | Windows MSVC、Linux 和 macOS 默认桌面构建打开 WebView。关闭 WebView 构建选项后使用 ImGui |
| `CasioEmuMsvc.exe imgui=1` | 打开 ImGui 桌面窗口 |
| `CasioEmuMsvc.exe headless=1 port=8796 model=<路径>` | 直接运行指定机型，提供 HTTP 和 WebSocket 服务 |
| `CasioEmuMsvc.exe headless=1` | 在 8796 端口启动服务，等待客户端选机 |

服务默认从可执行文件提供内嵌网页。显式指定 `webroot` 后，仅从该目录读取静态文件。配置 `-DCASIOEMU_EMBED_FRONTEND=OFF` 且未指定目录时，独立服务只提供 HTTP API 和 WebSocket。

沿用 `key=value` 和位置参数指定机型的习惯。无窗口模式在选机窗口和 ImGui 初始化之前分流。原生服务和工作进程使用标准库单调时钟，不初始化 SDL 视频、音频或定时器子系统。

`max_instances=N` 限制单个服务进程管理的 Worker 总数，本地、在线和预启动机型共用名额。默认值 0 表示不限。复用实例不占新名额，启动中和关闭中的实例占用名额直到进程退出。

原生宿主扫描机型并管理连接。由于原生显示、RAM 等模块仍有共享全局状态，每个运行中的机型通过同一可执行文件启动独立进程，通过一对匿名管道连接宿主。实例按机型目录复用，停止时先通知子进程退出，等待释放文件。各实例的内存、输入状态和暂停状态相互隔离，代价是额外的进程和本机消息转发。

桌面 WebView 不启动供浏览器访问的 HTTP/WS 主服务。显式 `headless=1` 启动的服务和 ImGui 不共享桌面 WebView 的实例。请避免同时打开同一存档目录，以免 RAM、Flash 和快照互相覆盖。

## 无窗口运行与共享数据

- [平台时钟](../CasioEmuMsvc/src/Platform/Clock.hpp)提供单调毫秒计数。原生服务使用机型键码转发输入，桌面和 WASM 适配器也将平台输入映射为机型键码。物理键矩阵、各按键触点的最短按压时间和延迟释放由核心处理。
- [蜂鸣器状态](../CasioEmuMsvc/src/Peripheral/BuzzerState.hpp)依据单调时间在读写寄存器时结算单次发声状态。桌面 SDL 和无界面服务共用周期、占空比、节奏及单次发声截止时间。复位清除发声状态。
- 无界面服务无需音频设备。[模拟器页面](../frontend/packages/app/Device.vue)收到用户按键或指针操作后订阅蜂鸣器，通过 [Web Audio](../frontend/packages/renderer/buzzer.ts) 本地播放。离线或断开时静音，恢复时重新订阅。独立调试窗口不播放声音。多个已解锁音频的模拟器页面连接同一实例时会各自播放。
- [浏览器音频测试](../frontend/test/buzzer-ui.mjs)使用 Playwright 和两个空闲的 ClassWiz 机型，检查音频采样、断线恢复和复位静音。
- TI MathPrint 的等待按键调用在没有输入时让出执行批次，最多等待 500 ms。期间服务仍能响应输入和调试请求。重置或恢复快照时清除本机等待期限，沿用原有快照格式。
- [Core](../CasioEmuMsvc/src/Core/) 提供调试事件、变量解析和进程级共享状态。机型内存标记只描述位置、长度和名称，显示颜色由各前端确定。旧的 Gui 头文件保留兼容入口。共享状态仍依靠每机型独立进程隔离。
- [无图形头文件测试](../CasioEmuMsvc/tests/core_boundary_smoke.cpp)可用 C++20 仅指定 `CasioEmuMsvc/src` 包含路径编译。运行 [蜂鸣器协议测试](../frontend/test/headless.mjs)需一个空闲 ClassWiz II 机型，测试会启动该实例、暂停、验证并恢复相关寄存器，最后停止实例。

## 共享调试工具

ImGui 与原生服务直接调用相同的工具逻辑。窗口和浏览器标签页只持有视图状态。

| 功能 | 共用逻辑 | 留在前端 |
| --- | --- | --- |
| CPU、代码、栈、断点、地址锁和调用记录 | 寄存器写入规则；按架构解释程序地址及字/字节；断点计数、调试停止、锁和调用历史；ROM 更新时使缓存失效 | 表格、滚动、着色、快捷键、显示和导出格式 |
| RAM、ROM、位图、机型内存区域 | 使用绝对地址观察，不走来宾 CPU 的 DSR 和总线钩子；显式编辑走单独路径；共享机型内存尺寸与 ePS 字节序投影 | 十六进制编辑器、写入高亮和位图绘制 |
| Hardware Controller | 原始 Hz、指数换算、亮度范围、缓冲、PD、调试 IRQ 向量和 ROM 重新加载 | 滑杆、提示与截图/录制/投屏触发按钮 |
| Variables、5800P、QR、TI/ePS | 共用变量定位和格式、5800P 目录解析、QR 状态读取、TI/ePS 调试能力和 trace；仅 CW/CW II 声明 QR 捕获支持 | 预览、选项、链接/复制和专用呈现 |
| Snapshot | 每实例共用一棵持久树；共享兼容格式、导入 ID 重映射、恢复和失效通知 | 预览渲染、标签输入、文件选择和网络分片 |
| 生命周期 | 事件、调试会话、快照、调用记录和反汇编状态归属于模拟器，不归窗格或浏览器标签页 | 配色、窗口布局和编辑器高亮；部分旧设备状态仍以进程为边界 |

MCP 的逻辑 Code 空间按低字节优先写入 ePS 字节，ImGui 和 HTML 内存编辑器按高字节优先显示。

## 原生宿主与服务端模块

下表路径相对于 [CasioEmuMsvc/src](../CasioEmuMsvc/src/)。

| 模块 | 职责 |
| --- | --- |
| Server/Transport/ | µWebSockets 事件循环、HTTP 后台任务、连接背压与压缩 |
| Server/CoreProcess.hpp、WorkerPipe.hpp | 创建工作进程、继承管道端点、读写带长度的记录 |
| Server/WebServer.cpp | 启动 Headless 主监听，处理退出和服务重启 |
| Server/AppRuntime.cpp | 管理机型目录、实例、服务级插件和路由的生命周期，供两种宿主复用 |
| WebView/Bridge.cpp | 在桌面窗口与原生运行时之间转发资源、管理请求和实例数据 |
| Server/Plugins.cpp、PluginListeners.hpp | 读取插件清单和配置，加载插件，管理服务级插件的端口和重载 |
| Server/HttpRoutes.hpp、PanelResource.hpp | 路由、来源检查、请求体解析、HTTP 错误映射和面板资源响应 |
| Server/LocalModels.hpp、ModelCatalog.hpp | 扫描、目录索引、机型信息、编辑后的缓存更新和运行状态合并 |
| Models/ModelLibrary.cpp、LocalModelEditor.hpp | 机型读写、版本校验、固件信息、包导入导出。调用方无需构造 HTTP 请求 |
| Server/OnlineModels.hpp | 在线授权、目录更新、启动复用、登出清理 |
| Server/InstanceManager.hpp、Instance.hpp | 工作进程生命周期、实例连接、按键归属和定向应答 |
| Server/Protocol.hpp | 消息名称、限制、请求校验和 MessagePack 数组布局 |
| Server/Worker.cpp、Subscriptions.hpp | 在模拟线程处理命令，采样显示和订阅数据 |

例如保存机型时，HTTP 层解析 JSON，本地机型服务锁定条目，机型库核对版本并写入文件。成功后服务更新目录和面板版本，运行中的实例仍使用启动时载入的布局。新增协议字段时同步修改原生定义、SDK、协议文档和测试。

## 插件

启动器统一管理服务级和实例级插件。服务级插件由宿主加载，可单独重载，重载时保留模拟器实例。实例级插件由各工作进程加载，修改配置后，新启动或重启的实例使用新配置。插件声明的调试页随实例提供给前端。

服务级插件可以声明 HTTP 端点。Headless 模式下，插件端口与主服务相同时共用主监听，端点也沿用主服务的绑定地址。端口不同或使用桌面 WebView 时，宿主在本机回环地址独立监听插件端点。具体配置见[插件文档](../Plugins/README.zh-CN.md)。

## 工作进程与网络

- 服务进程默认监听 `127.0.0.1:8796`，使用 `host` 和 `port` 设置地址与端口。µWebSockets 负责 HTTP 和浏览器 WebSocket。工作进程无需访问监听端口。
- 每个工作进程继承命令管道的读端和数据管道的写端。每条记录以四字节小端长度开头。首条命令携带本地目录或在线机型包，之后沿用 MessagePack 和内部回复通道标识。管道不压缩。工作进程在收到停止命令或读到 EOF 后退出。
- 管道读写分别在独立线程中运行，浏览器连接只由 uWS 事件循环操作。HTTP 请求交给后台线程处理，响应通过事件循环发回。连接提前关闭时丢弃未发出的响应。
- 对外连接的压缩和阈值见[协议说明](protocol/native-v1.zh-CN.md#websocket-数据)。网页和 SDK 仍处理普通的 MessagePack 消息。

## Android WebView 宿主

原生 `Game` Activity 使用系统 WebView。要求 Android 7.0（API 24）及以上，系统 WebView 需支持 AndroidX WebKit 消息监听。

消息监听只决定宿主能否建立通信。机身和 LCD 的显示还依赖布局，所有前端通过 `ResizeObserver` 测量机身可用区域，按机型比例缩放。回归测试在横竖屏下检查显示尺寸，防止图片已加载、LCD 数据正常但机身尺寸为零。Android 7.0 已用 WebView 101 和 116 验证，不把 101 当作最低版本分界。

`AndroidRuntimeSmoke` 使用 x86_64 测试构建和独立的测试机型，需同时安装 ExamplePlugin 和 MCP 调试包。除启动器路径外，还验证机型快捷方式直接启动。按 WebView 能力检查二进制或字符串传输，主动终止渲染进程的恢复测试仅在 API 29 及以上执行。

```text
Game Activity / WebView
    │ AndroidX WebMessage + JNI（虚拟 HTTPS 本地资源）
    ▼
AppRuntime / Bridge / Catalog（宿主进程）
    │ Binder 只传递控制信息和两个 ParcelFileDescriptor
    ▼
WorkerService :emu_worker（非导出，独立进程）
    │ 已有匿名管道及 MessagePack Worker
    ▼
NativeSession / 原生模拟核心
```

- WebViewAssetLoader 提供 `https://appassets.androidplatform.net/`，仅处理应用内静态资源与原生面板资源。管理接口使用现有 Bridge；实际帧使用 AndroidX ArrayBuffer（二进制 API 不支持或读取失败时走现有 Base64 回退），每个读取请求有独立编号。Vue 组件复用同一 SDK，不需要 HTTP/WS 或 WASM。
- 默认没有监听端口。已安装的 MCP 服务插件默认关闭；只有在插件管理器显式启用且确认生效后才会监听其配置的环回端口。现有插件端口/冲突行为保持一致。
- 启动器和模拟器共用一个 WebView 文档。返回时保留启动器滚动位置和筛选条件，更新实例状态。带版本号的本地机型面板可复用应用内最多 12 MiB 的图片字节缓存，在线机型不经过该缓存。
- 外观支持系统、浅色和深色。启动等待界面和状态栏使用已保存的外观偏好。
- 单个模拟实例，默认返回启动器可继续进入或停止，停止完成后再启动另一机型。调试器内嵌同一页面。后台/失焦释放按键；后台暂停模拟、立即保存持久存储（RAM/PRAM/Flash），恢复时尊重进入后台前的暂停状态。普通停止等待核心正常退出并保存，不把超时当成正常完成。进程被系统强制杀死不保证最后一个尚未完成的写入。
- 视图旋转/渲染进程重建不等同于停止模拟。旧的 `com.tele.u8emulator.Game` component、`model_path` 快捷方式参数以及 `u8emu://online-auth` 授权回跳仍使用原有应用入口；在线授权继续原有 Android HTTPS/设备凭据及 Keystore 实现，不需要额外 callback 端口。
- 生产 APK 的 applicationId、签名配置、外部 app-specific files 目录保持原样。正常覆盖安装不应清除旧 `models`、RAM/Flash/快照或配置；请保留原签名并备份机型。独立 debug 包使用原有 `.debug` 后缀，数据目录与正式版不同。Debug 插件 APK 同样使用独立的发现 action，不会与正式 APK 的同名插件冲突。
- 渲染进程退出后自动重建一次，10 秒内再次退出会显示错误并停止重试。恢复时若找不到实例且本地目录中没有对应机型，则返回启动器。
- 原生提示从 APK 的 `assets/locales` 读取翻译，网页使用构建时打包的翻译。升级时无需覆盖或清理外部目录的旧语言文件。

## 连接与状态

每条浏览器 WebSocket 或桌面 IPC 实例连接绑定一个实例，使用 MessagePack 并自动推送完整帧。桌面端将管理请求和实例数据分开传输。管理请求的大包分块传输。实例数据由前端逐包确认。

- Windows WebView2 优先使用只读共享缓冲区。
- Linux WebKitGTK 和 macOS WKWebView 都通过进程内的 `casioemu://app/_packet/<channel>` 读取当前通道尚未确认的数据包，前端用 `ArrayBuffer` 接收。Linux 的关联窗口共享消息处理器，宿主为每个文档分配标识，用它路由脚本消息。读取数据包时，宿主还会核对请求来源窗口和 `?view=<文档标识>`，拒绝来自旧文档的请求。

宿主保留未确认的二进制包，读取失败或长度不符时用 Base64 重发当前包，本次连接后续也使用 Base64。普通 IPC 管理请求的二进制体仍可分块使用 Base64；浏览器的 `.package` 导入和导出保持 HTTP 二进制请求/下载，不经过 WebSocket。

Windows、macOS、Linux 及 Android 原生 WebView 宿主通过 `native-files` 能力提供系统文件选择器。导入 `.package` 时宿主直接有界读取所选文件（Android 使用 SAF 文档描述符），保留单次读取的内容用于密码预检和重试；页面只收到名称、大小、加密提示及临时选择编号。`model_transfer` 和原有 256 MiB 导入上限由原生业务层继续执行，格式、加密及导入校验不变。导出 `.package` 与诊断日志先在宿主生成数据，再通过系统保存选择器直接写入，不经过页面 Blob/Base64。桌面写入使用同目录临时文件替换；Android 遵循选定文档提供者的写入与关闭结果。页面自行生成的截图、录屏等文件仍使用既有下载方式。旧宿主未声明该能力时保留原文件选择和分块 IPC 路径。

CPU 调试按请求编号返回快照，读写和单步由原生模拟线程执行。可见的调试面板订阅寄存器、内存视窗、栈帧等数据。服务端按指定频率检查变化，写入与单步后立即复核。调试器通过 caps 查询支持的内存空间和工具，在可见页按需读取，根据各自的数据源刷新。代码、ROM 和 Flash 共享位置信息，快照树和编译器各自独立跟踪变化。断点、锁定和跟踪独立于前端生命周期。

宿主将命令排队，模拟线程在安全点执行并生成只读快照。暂停时仍处理命令。按键按序处理，断线时释放该连接持有的按键，实例继续保留。重连后重新订阅并获取完整状态。

原生桌面默认启用 LCD 时间响应。Android 和 WASM 默认直接显示目标亮度。独立 WASM 核心可调用 `casioemu_core_set_lcd_ghosting(1)` 开启拖影，传入 `0` 关闭。ImGui 和独立 WASM 不读取服务端的 LCD 设置。

显示使用带序号的完整亮度帧，常规采样默认 60 Hz，可在系统设置中调整 LCD 帧率上限和拖影模拟。两项设置由服务端保存并下发给所有实例，不改变 CPU 速度和调试订阅周期。慢连接只保留最新待发显示帧和各订阅的最新快照，调试请求的应答独立排队。

## 前端组织

网页前端位于仓库根目录的 `frontend/`。

| 目录 | 职责 |
| --- | --- |
| `packages/sdk/` | 独立 TypeScript 客户端，封装协议、重连和订阅，不依赖 Vue 或 DOM |
| `packages/renderer/` | 浏览器 LCD 绘制和状态图标 |
| `packages/app/` | Vue 3、TypeScript、Vite 官方前端 |

## 本地机型管理

目录和多文件导入共用 `POST /api/local/import-files`，遵循 `model_transfer` 开关，原生请求上限为 256 MiB。请求体首行为 UTF-8 JSON（`{"folder":"名称","files":[["相对路径",字节数],...]}`），换行后按顺序拼接文件原始字节。原生端在内存中解析配置，校验后将全部选中文件按相对路径写入新目录，包括配置未引用的文件。

删除本地机型使用 `DELETE /api/local/models/{id}`。目录名仅由前端核对，请求不带路径。服务端按 ID 定位机型，检查目录归属及运行状态，运行中返回 409。删除会移除整个机型目录及存档。

HTTP 导入和导出的密码使用 `X-CasioEmu-Package-Password-Base64` 传递，内容为 UTF-8 字节的 Base64 编码。此编码仅用于请求头传输，包格式不变。

启动器支持重扫、编辑、导入和导出。编辑器使用保存时的版本检查避免覆盖外部修改。传统贴图与 SVG 面板沿用原生机型配置。导出沿用桌面 .package 格式，可设置密码。SVG 机型保留编译布局和界面资源，不额外打包独立的原始 board.svg。

## 可选在线模型库

在支持在线功能的构建中，打开启动器的「在线机型」，填写并保存服务地址后再登录。
地址和 ImGui 一样保存在 `online_api.cfg`，不需要启动参数；留空可清除地址。
未登录时打开面板或保存地址都不会连接服务。在线客户端沿用现有的发布构建配置。

桌面 WebView 登录时会打开系统浏览器，并临时监听本机回环地址接收授权回调。授权完成、取消或超时后关闭监听。Headless 模式使用主服务接收授权回调。

在线模型只在内存中传给原生工作进程，不写入模型库，也不能用本地导出接口下载。
浏览器启动器可重新进入和停止运行中的在线模型。授权后，原生服务沿用桌面版的安全凭据存储，在相同用户、工作目录及服务地址下重启可恢复登录。无法使用安全存储时仅保持当前进程的会话。登出会停止全部在线实例、尝试撤销远端设备授权并清除本地凭据，本地机型继续运行。在线目录按提供方的机型 ID 合并运行状态，重复启动会复用已有实例。切换到在线页和手动刷新时获取提供方目录，定时刷新仅读取原生服务的缓存。

## 启动提示

打开或刷新机型页面会显示与桌面版共用的版权许可文字，可关闭或勾选“今日不再显示”。
“今日”按浏览器的本地日期计算；也可通过页面底部重新查看许可证。

原生服务与 ImGui 使用同一套上游 GitHub stable 检查、构建版本判断及一小时缓存，
不带账号凭据或机型信息。浏览器只读取服务结果；“今日不再提示”按发布版本和浏览器本地日期保存，
不改变桌面版偏好。检查失败不影响启动器，也不会自动下载或安装。
