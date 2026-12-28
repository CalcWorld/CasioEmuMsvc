# HTML 启动器与原生模拟器

Windows 下使用 Visual Studio 2022 的 x64 Developer PowerShell，从仓库根目录运行下列命令。需要 CMake、Node.js 22.12 或更高版本和 npm。其他平台参见[原生构建矩阵](../docs/native-build-matrix.zh-CN.md)。

```powershell
cmake -S . -B out/build/x64-Release -G "Visual Studio 17 2022" -A x64 -DBUILD_EXECUTABLE=ON
cmake --build out/build/x64-Release --config Release --parallel
```

将机型目录放在 `out/build/x64-Release/CasioEmuMsvc/Release/models/` 下。默认构建会安装前端依赖、编译 Vue 并将 gzip 资源嵌入可执行文件。发布时无需复制前端目录。以下命令以 Release 目录为工作目录启动独立服务。

```powershell
Push-Location .\out\build\x64-Release\CasioEmuMsvc\Release
try {
    .\CasioEmuHeadless.ps1 port=8796
} finally {
    Pop-Location
}
```

### 桌面窗口

Windows MSVC、Linux 和 macOS 的默认桌面构建使用 HTML 启动器。可加 `"model=models/fx-991CN X_emu"` 直接打开机型，或用 `imgui=1` 进入原生 ImGui。未编入 WebView 的桌面构建使用 ImGui。关闭 `CASIOEMU_BUILD_IMGUI` 的桌面构建仅支持 WebView 与服务模式。

调试器「硬件」页的「工厂测试模式」复选框读写 `hardware.factory_test`，调用 `configure("factory_test", 0 或 1)`。普通键盘模拟 KI3 与 KI4，真实硬件模式的 TI MathPrint 切换诊断并发送 0xfe。EPS、TI MultiView 和已固定使用模拟按键的非真实硬件 TI MathPrint 省略该字段。TI MathPrint 快照恢复诊断状态，普通机型保留当前开关。网页 F11 仍用于代码调试。

「本地机型」和「最近使用」的机型卡片通过「选项」菜单进入编辑和导出。Windows 和 Linux 桌面窗口还可以创建快捷方式，名称默认取自机型，可自行指定图标路径。同名快捷方式不会被覆盖。Windows 另支持在资源管理器中显示机型目录。普通浏览器不提供这些系统操作。

桌面窗口使用进程内资源和 IPC，无需启动 HTTP/WS 主服务。Windows WebView2 支持共享缓冲区时通过只读映射接收实例数据。Linux WebKitGTK 和 macOS WKWebView 都通过进程内的 `casioemu://app/_packet/<channel>` 读取二进制数据包。二进制传输不可用时回退到 Base64。

各窗口共享当前桌面的模拟器实例，另一进程启动的 `headless=1` 服务不与它共享实例。在线授权时会临时绑定操作系统分配的本机回调端口，授权结束后关闭。启用 [MCP](../ServerPlugins/README.md#mcp) 后默认监听 `127.0.0.1:8796`。Headless 模式下同端口复用主服务的地址与端口，不同端口仅在本机独立监听。关闭启动器可保留模拟器窗口；关闭模拟器时关闭其调试窗口，默认保留实例。

“关闭时停止实例”只适用于主动关闭模拟器窗口。渲染进程异常退出时，宿主会尝试重新加载页面。若 10 秒内再次异常退出，宿主关闭故障窗口并保留实例，可从启动器重新进入。退出整个应用时实例一并结束。

浏览器和桌面 WebView 共用启动器的「系统设置」。外观默认跟随系统，也可固定为浅色或深色。切换外观不会改变计算器面板、LCD 和截图的颜色。语言、外观、启动时检查更新、蜂鸣器音量和「关闭模拟器窗口时停止实例」保存在当前客户端的本地存储中。同源窗口之间会同步偏好。浏览器中自动停止需要保留打开模拟器弹窗的启动器页面。桌面 WebView 隐藏默认浏览菜单，输入区只显示平台支持的常用编辑命令，模拟器和调试器保留自定义菜单。浮动和停靠模式直接在内嵌调试面板切换。音量设为 0 即可静音，模拟器内的蜂鸣器状态仍会正常推进。

桌面启动器在编辑机型时仍是同一个窗口，关闭前会询问是否放弃未保存的修改。再次打开已有的模拟器、独立调试器或 LCD 会恢复对应窗口。普通网页链接通过系统浏览器打开，在线登录使用独立授权窗口。

桌面窗口身份和父子关系由 [WindowManager.hpp](../CasioEmuMsvc/src/WebView/WindowManager.hpp) 管理。宿主适配器负责创建原生窗口、处理弹窗及恢复最小化窗口。前端通过 [host.ts](packages/app/host.ts) 请求激活目标窗口。关闭启动器前，宿主向页面派发可取消的 `emu-before-close` 事件，页面可调用 `preventDefault()` 保留窗口。

macOS 使用系统的 AppKit 和 WKWebView，WebView 宿主要求 macOS 11.3 或更高版本。WebView 和 ImGui 都以应用包的 `Contents/MacOS/` 为工作目录，默认读取其中的 `models/`。WebView 可用 `models=/path/to/models` 指定其他机型目录。

Windows MSVC 使用固定版本的 WebView2 SDK，运行需 Microsoft Edge WebView2 Runtime。Linux 使用 GTK 3 和 WebKitGTK 4.1（≥2.40；Debian/Ubuntu 构建包为 `libwebkit2gtk-4.1-dev`，运行包为 `libwebkit2gtk-4.1-0`）。启用 Linux WebView 时，缺少 pkg-config、GTK 3 或符合版本要求的 WebKitGTK 开发包会导致 CMake 配置失败。可用 `-DCASIOEMU_BUILD_WEBVIEW=OFF` 排除宿主；纯服务不需要这些桌面库。

### 独立服务

桌面 WebView 在 Debug 构建中启用网页检查器，Release 构建中关闭（macOS 13.3 起可显式设置）。Windows Release 还关闭 WebView2 的刷新、打印、另存为等浏览器快捷键。文本编辑、机型按键绑定和模拟器调试器保持可用。独立浏览器的快捷键由浏览器自行管理。

默认使用内嵌网页。配置 `-DCASIOEMU_EMBED_FRONTEND=OFF` 可跳过 Node.js 和前端构建，此时独立服务只提供 API 和 WebSocket，桌面 WebView 需要显式指定网页目录。

开发时可在仓库根目录执行 `npm.cmd --prefix frontend run build` 生成 `frontend/dist`。如未安装依赖，先执行 `npm.cmd --prefix frontend ci`。启动桌面或服务时传入 `webroot=<该目录的绝对路径>`，后续重新构建网页并刷新即可，无需重新链接 EXE。显式目录完全替代内嵌资源，缺少文件时返回 404。

例如 `.\CasioEmuMsvc.exe headless=1 host=0.0.0.0 port=8796 max_instances=6` 在所有 IPv4 接口监听，本地和在线实例合计最多 6 个。省略 `max_instances` 或设为 0 时不限制。默认仅监听 127.0.0.1。服务不内置访问认证。在线机型仅限本机直连。

**部署边界**

反向代理需覆盖所有页面、HTTP API、MCP 和 WebSocket 握手。对浏览器请求校验 Origin，并限制对上游端口的直接访问。仅绑定回环地址不能阻止其他网站从本机浏览器发起连接。启用 Python 后，可访问调试器的客户端可用服务账户权限执行脚本。请勿将未受保护的服务暴露给不可信客户端。

打开 [本机启动器](http://127.0.0.1:8796/)。搜索名称、目录或系列，点击卡片打开独立计算器。浏览器决定是否用弹窗或标签页，阻止弹窗时会在当前页面打开。

- 默认读取工作目录的 `models`，没有该目录时查找 EXE 旁的 `models`。启动时扫描一级子目录。可指定 `models=<目录>`。支持本地编辑、重扫及带密码的包导入导出。在线机型需要支持在线功能的构建，登出会结束所有在线实例。
- 本地机型的「选项」菜单支持编辑、导出和删除。删除前先停止实例，再输入完整目录名。原生端删除机型目录及其中的存档，WASM 版只删除浏览器内的副本。
- 启动 HTML 服务时加 `model_transfer=0`（例如 `CasioEmuMsvc headless=1 model_transfer=0`），可同时禁用本地机型的所有导入方式和 `.package` 导出。启动器隐藏这些入口，服务端拒绝直接请求；省略参数或设为 `1` 时照常开放。不影响现有机型的启动、编辑、重扫、在线机型或 ImGui。
- 可加 `"model=models/fx-991CN X_emu"` 预启动某个机型。不同机型目录分别启动同一个 EXE 的无窗口子进程。重复打开同一目录会连接到同一个实例。关闭页面后仍运行，在启动器点「停止」退出该实例。请避免同时用桌面端打开同一存档。
- 默认绑定本机 8796 端口。通过 `host=<地址>`、`port=<端口>` 或 `webroot=<网页目录>` 覆盖默认值。显式指定的 `webroot` 必须是有效目录，仅应包含可公开读取的静态文件。
- 开发时另开终端执行 `npm.cmd --prefix frontend run dev`。Vite 会将 API、面板和 WebSocket 代理至 8796。测试在线机型需直接打开 http://127.0.0.1:8796/ 。登录回调固定使用服务监听端口的 127.0.0.1 地址。反向代理请保留外部 Host 或设置 X-Forwarded-For，避免服务将本机代理误认为直连。

## 诊断日志

- Windows Release 桌面程序使用 GUI 子系统（无独立黑框）；Debug 桌面保留终端与文件。发布目录中的 `CasioEmuHeadless.ps1 [参数...]` 默认传入 `headless=1`，沿用调用者的工作目录并等待服务退出。按 Ctrl+C 时服务会正常保存并关闭。若中断后 10 秒内仍未退出，脚本会强制结束本次启动的服务进程树，未保存的数据可能丢失。
- 宿主记录 WebView 导航失败、渲染进程退出、资源和 IPC 错误。工作进程异常退出时记录可获得的退出码或信号。Android 若仅收到 Binder 断开通知，会注明未收到退出状态。
- Headless 主服务默认输出至终端；加 `log_file=1` 同时保存宿主文件。无论是否启用宿主文件，模拟器 Worker 都独立写入会话目录中的 `worker-<实例ID>-<PID>.log`（PID 重用时加后缀）。桌面宿主写 `host.log`，每行含时间、级别、模块及实例。Release 为 Info，Debug 为 Debug；Android 同时写入 Logcat 和应用内部日志目录，WASM 仍为浏览器控制台。
- 优先使用工作目录的 `logs/`。不可用时尝试 Windows LocalAppData/CasioEmu/logs、macOS Application Support/CasioEmu/logs、Linux XDG_STATE_HOME/casioemu/logs（默认 ~/.local/state/casioemu/logs）。每个宿主进程拥有独立 `session-...` 目录，Worker 使用该宿主实际的绝对路径。目录均不可用时仍可启动；给非特权服务账户一个可写的 `logs/` 即可启用文件日志。
- 每个日志文件为 5 MiB、保留 3 个历史滚动文件。每个宿主会话保留最近 3 组已退出 Worker 日志，日志根目录保留最近 3 个已结束会话；活跃宿主、活跃 Worker 以及仍有活跃 Worker 的会话不会被清除。 正常完成或宿主等待到 Worker 退出时记录完成时间；无法直接观察的异常退出按首次确认已退出的时间排序，而不是启动时间。
- 「系统设置」中可导出 `CasioEmu-diagnostics.txt`，原生桌面还可打开实际日志目录。导出仅包含本宿主会话和最近 3 个已结束会话，而非其他活跃宿主；不包含 ROM、RAM、配置原件、授权/包密码、令牌、原始插件输出或崩溃转储。Headless 的固定 `GET /api/settings/logs/export` 同样可匿名下载；该接口不接受文件路径。快照读取时不长时间阻塞日志写入，合并文本最多 8 MiB，截断或有缺失记录时在文件中标明。
- 统一诊断使用固定 spdlog v1.15.3（MIT，附带 {fmt}），克隆后执行正常的 `git submodule update --init --recursive`。独立日志回归参见 `CasioEmuMsvc/tests/diagnostic_logging.py`。

## 多语言

在系统设置中可切换语言。同源的模拟器和调试器窗口会同步更新。选择保存在浏览器中，首次访问按浏览器语言匹配，无匹配时使用英语。Android 原生提示直接读取 APK 内的同一套 .lc 文件，记住手动选择的语言，以便在 WebView 尚未启动时使用。未手动选择时跟随系统语言。桌面端的 locale.txt 不受影响。

Vite 构建时直接读取仓库的 `CasioEmuMsvc/locales/*.lc` 和 `CasioEmuMsvc/icon.ico`。优先复用桌面端的键，网页特有文案放在每个文件的 `Web.*` 下，保持在末尾的 placeholder2 之前。Vue 组件从 `./i18n` 导入 `t`，例如 `t('CodeViewer.Pause')`。当前支持普通键值和原生转义，复数规则及 printf 格式化尚未接入。修改后运行 `node --test frontend/test/locale.mjs` 并重新构建前端。

## 操作

本地机型的标题沿用配置名称。版本行按「ROM 版本 · 识别名称」显示，多个候选用「 / 」分隔，都可搜索。手动替换 ROM 后点击「重新扫描」刷新识别结果。编辑器中点击候选名称可填入名称栏，保存后才会修改配置。

- 鼠标左键、触摸和实体键盘都能操作。快捷键使用机型配置信息中的 keyname，未配置的键仍可点击。重复绑定采用第一个匹配项。浏览器或系统保留的快捷键可能无法传给网页。
- 按下时反色，松开时恢复。用鼠标、手指或触控笔按下，滑出按键后松开即可锁定。鼠标也可右键锁定。再次点按解除。移动端支持多点触摸，长按不会锁定。
- 通过模拟器标题栏的菜单按钮可释放按键、调整大小或打开调试面板。进入「大小缩放」后可用滑条或双指调整至 90%～130%，点 ✓ 后恢复按键操作。缩放比例按机型保存在本机。
- 调试器「实例」页可调节字号（7–21 px，默认 13 px），寄存器格子和代码行距随之调整。同一站点的调试窗口共享字号，重启后保留。
- 调试器「实例」页可分别设置操作调试器和操作模拟器时的浮窗不透明度。停靠和独立窗口保持不透明。
- WebView 关闭启动器时使用页面内确认框。启用「关闭模拟器窗口时停止实例」后，点击模拟器返回或关闭原生窗口也需要确认。浏览器直接关闭模拟器标签页时使用浏览器离开提示，是否显示由浏览器决定。浏览器启动器只在编辑器有未保存内容时拦截离开。暂停和复位位于监视页。
- 内嵌面板首次打开时浮动。拖动标题栏移动，拖动右下角缩放，可折叠或停靠。停靠后拖动分隔条调整宽度或高度。同一浏览器中的机型共用浮窗位置、大小、停靠模式和横向、纵向停靠比例。独立窗口优先在模拟器旁打开，实际位置受浏览器和屏幕可用空间限制。弹窗被拦截时自动显示内嵌面板。
- 输入事件即时发给原生端。硬件需要一定采样时间，原生端保留短按和两次独立按键之间的扫描间隔。组合键的按下状态可以重叠，固件对多键的响应随机型而异。

## 插件管理

启动页的「插件管理」列出服务器安装的原生插件。卡片右下角的启用或禁用按钮直接保存状态。「设置」打开独立弹窗，取消时丢弃本次编辑。

实例级插件的改动影响正在运行的机型时，可确认重启列出的实例。重启沿用原 ID，模拟器和调试器会自动重连，临时调试状态会丢失。服务级插件的更改需要重启服务，确认后所有实例都会结束，不会自动恢复。选择「稍后」只保存配置，仍可点击卡片上的 ↻ 再次确认重启服务。

刷新列表只重新读取清单。独立和内嵌调试器使用同一组插件标签页，均可停靠。首次打开 DivKit 标签页时按需加载渲染器，插件的卡片和数据由当前模拟器实例提供。支持 `emu.code-editor`、`emu.console` 和 `emu.command`。示例插件中可输入寄存器名，按 Ctrl+Enter 或 Cmd+Enter 开始监视。

[安装插件](../Plugins/README.md)后，ExamplePlugin 默认启用。在调试器选择寄存器，点击刷新采样。重置只清除该实例的计数。PythonPlugin 默认关闭，启用后可用 Ctrl+Enter 或 Cmd+Enter 执行脚本，底部输入框用 Enter 执行单行命令。MCP 默认关闭，启用并重启后，把支持 Streamable HTTP 的客户端指向 `http://127.0.0.1:8796/mcp`。工具默认只读。详见[原生服务插件](../ServerPlugins/README.md)。

## 调试器分屏

- 拖动标签到标签栏可排序或跨组移动。拖到内容区四边可向对应方向拆分，拖到另一组中央可并入该组。最后一个标签移出后自动收回空组。
- 每组右上角的布局菜单提供四向拆分、合并所有面板和恢复默认布局。合并保留自定义顺序，恢复默认布局按原生窗口顺序排列。可拖动分隔条调整比例。
- 浏览器按可用标签集合保存分组、比例、顺序和选中页，同类机型的独立窗口与内嵌面板共用上次保存的布局。已打开的窗口各自操作。空间不足时临时合并显示，放大后自动恢复。损坏的存储记录回退到默认布局。
- 每个可见页独立刷新，页面快捷键仅由当前操作的面板处理。跳转会选中目标所在组。标签内容保留在固定的组件实例中，移动标签不重建编辑器。刷新网页不保留未提交的草稿。
- [布局实现](./packages/app/docking.ts)和[浏览器测试](./test/docking-ui.mjs)覆盖多级拆分、拖拽、分隔条、窄屏折叠、焦点、跨组跳转、无效布局及恢复。测试须将 `EMU_URL` 指向使用机型副本的独立服务。

## 实时刷新

启动器每 2.5 秒检查一次本地列表。上一次请求尚未返回时跳过本次轮询，启动、停止和保存等操作触发的刷新会合并到下一次请求。弹窗按当前页面的实例 ID 确认归属，手动切换实例后停止原实例不会关闭当前窗口。

「系统设置」中的 LCD 拖影模拟和 LCD 帧率上限由原生服务保存在工作目录的 `config/lcd.json`，对已运行及新启动的实例生效。桌面默认开启拖影，关闭后直接显示当前目标亮度，保留液晶底色和扫描效果。帧率可选 15、30、60、90、120、144 FPS。按键、复位及调试状态变化可触发额外刷新。录制仍以 30 FPS 为目标。

LCD 和状态栏默认按 60 Hz 采样。当前可见页的寄存器、PC、内存、断点和地址监视默认按 30 Hz 订阅，调用栈为 15 Hz，ePS 跟踪为 10 Hz。服务端只推送有变化的快照。暂停后写入和单步仍会更新。切换标签页、隐藏页面或断开连接会释放订阅。滚动时复用内存预读范围，ROM 和反汇编按需更新。每条连接提供 32 个订阅槽。代码页、ROM 和 Flash 共享一条 PC/LR 订阅。快照列表和编译器状态在首次订阅及各自数据变化时更新，普通单步不会触发重新读取。

## CPU 调试

「监视」对应桌面端 Watch 窗口的寄存器区域，提供暂停、继续、单步和复位。暂停后点击可写寄存器，输入不带 0x 的十六进制值，按 Enter 或移开焦点写入，按 Esc 取消。切换到「实例」标签页可查看机型、CPU 架构、运行状态、LCD 尺寸、帧序号和按键码。绿色标记最近一次操作改变的寄存器。点击单步执行一条指令并保持暂停。多个窗口共享同一核心，复位、写入和执行控制会影响全部窗口。

部分机型在等待按键时会进入硬件待机，此时可能无法单步。需要从启动代码开始时，可在暂停状态下复位，然后单步进入首条指令。复位会重置当前运行状态。「监视」可查看调用栈和栈内存，ePS 提供指令跟踪。

「代码」支持反汇编、地址定位、查找和导出。点击行首圆点切换执行断点，右键打开断点配置，点击分支目标跟随引用。F5 暂停或继续，F10 步过，F11 步入，Shift+F11 步出，Ctrl+G 定位 PC，Ctrl+F 查找，F3 查找下一个。浏览器保留的按键可用页面按钮替代。

硬件页可截取带状态栏的 PNG、弹出独立 LCD、调整倍数和背景色、录制屏幕、设置 CPS 和重载 ROM。nX 另有闪烁阈值、亮度、缓冲区、PD 和中断。录像使用浏览器 MediaRecorder，输出格式由浏览器决定，计数按约 30 帧每秒提交的画面计算。切换标签页时继续录制，关闭调试窗口前请停止录像并保存文件。

快照页选中根目录或某个节点后保存分支。右键节点可以保存子节点、加载或删除子树。核心自动保存到机型目录的 `snapshots.snapshot`，日常操作无需上传下载。需要移到另一台机器时可导出单节点、子树或全部，再在相同机型和 ROM 上导入。导入会保留已有分支。

二维码页显示当前内容、版本、字节数和历史。使用 REAL ROM 时保持二维码页可见，依次展示各页以完成多页采集。完整内容支持复制和打开 HTTP 或 HTTPS 链接。

变量页按机型显示实部、虚部、原始十六进制和地址，点击地址进入内存。可从映射内存的右键菜单跳到位图页，按位调整起点和行宽。fx-5800P 的文件页可浏览目录，点击文件名复制六位十六进制地址，点击地址进入 PRam。

函数调用页可按调用者的返回地址和被调用函数地址筛选。点击次数查看各次调用的参数和历史栈，点击地址进入代码页。录制随实例持续，切走标签页后仍会继续。重新开始会清空上次记录。超过 65536 条或调用栈文本超过 32 MiB 时自动停止。

注入器页提供 X "an" 输入、十六进制多条目注入、输入区编辑和自定义配置应用。自定义配置直接粘贴 `name = { address = "AA BB" }` 文本后加载，再按名称应用。

自定义配置可以只读打开最多 256 KiB 的 UTF-8 文本，或下载注释模板后在外部编辑。桌面 WebView 由宿主读取用户选择的文件，WASM 与 Headless 浏览器在支持文件系统访问 API 的安全上下文中使用只读文件句柄。普通浏览器文件输入需要重新选择修改后的文件。Android 通过系统文档选择器读取原文件。开启自动重载时，可见的自定义页每秒检查一次内容。读取或格式错误会保留原列表，文件变化不会自动执行条目。支持持久读取的平台每次选择文件时默认勾选「记住此文件」，所有机型共用最近一次选择，进入自定义页时恢复。桌面 WebView 将路径保存在系统用户配置目录，Android 保留系统文档只读授权，WASM 和 Headless 浏览器将句柄保存在当前站点的 IndexedDB 中。浏览器可能需要点击重新加载再次授权，普通文件输入仅当前页有效。取消勾选、切回手动编辑或另选文件会释放旧授权。Android 重启恢复后取消记忆会同时断开文件。若提供方不支持长期授权，仍可在当前会话读取。若文件被替换后原文档授权失效，请重新选择。

桌面 WebView 的「导入模型文件夹」通过系统目录选择器直接读取并导入，不经网页上传。沿用原有导入校验和大小限制，最多 128 个文件，不跟随符号链接或 Windows 重解析点。浏览器和 Android 继续使用各自的目录选择流程。

Rop Compiler 页提供源码编译、十六进制输出、诊断、数据库文件/文本加载和编译结果注入。可选择本地文件或编辑文本，支持 F5/Ctrl+Enter、十六进制编辑器、十六进制文本/原始字节视图、复制源码/Hex、清空输出、数据库重选、卸载和结果失效。HTML 与 ImGui 共用 Rop 编译器、数据库解析器和注入语义；重新选择文件和清空文本只影响本地草稿，不会自动更改核心状态。

内存页随实例变化，地址栏输入十六进制地址。运行中或暂停时均可点击单元格编辑，方向键移动，输满一格自动提交并前进。内存、代码和 ePS 跟踪支持滚轮、拖动滚动条和 Home / End 定位。内存页标记指针、符号范围和近期变化。右键或通过地址旁的菜单设置读写监视。断点页可选命中暂停或只记录，点击记录中的 PC 返回代码。地址页锁定和监视由原生实例维持，切换或关闭调试窗口后继续生效。

## 验证

以下脚本从仓库根目录调用。先设置 `$env:EMU_URL = "http://127.0.0.1:8796"`。协议测试核对原生与 SDK 的消息名、大小限制和真实 HTTP 错误响应。

```powershell
node --experimental-strip-types --test frontend/test/input.mjs frontend/test/protocol.mjs frontend/test/buzzer.mjs
node frontend/test/debug.mjs 'fx-991CN X_emu' 'fx-5800p'
node frontend/test/smoke.mjs 'fx-991CN X_emu' 'fx-999CN' 'fx-570ES' 'ti30xpro-multiview'
```

联调测试使用真实的机型存档并会发送按键。参数为机型目录全名或唯一前缀。测试启动、按键组合、不同连接持有同一个按键、断开释放、暂停重连、屏幕变化及停止。默认地址可通过环境变量 EMU_URL 指定。测试命令不提供机型参数时会按硬件类别抽样。

在空闲服务上运行 `node frontend/test/settings.mjs` 可检查设置页、语言切换和保存失败回滚。运行 `node frontend/test/lcd-settings.mjs "fx-991CN X (VerF) [CY239FR]" "fx-999CN CW II [FY528R]"` 可验证运行中和暂停实例的设置更新。首台机型需在启动后显示闪烁光标。两个测试都会临时更改服务的 LCD 设置，结束时恢复原值。

调试测试只接受完整目录名，需要未运行的机型，会读写并还原测试寄存器、复位、单步、恢复运行和停止实例。建议使用独立的测试服务。默认还会验证内存边界、写入恢复、实际执行断点和机型专属能力。设置 DEBUG_TOOLS=0 可只运行旧版 CPU 测试。

要验证 Vue 启动器、模型编辑器与真实原生进程（无需真实机型），先构建前端，再运行合成夹具：

```sh
python3 CasioEmuMsvc/tests/native_server_smoke.py BUILD/CasioEmuMsvc/CasioEmuMsvc --browser
```

运行 `node frontend/test/embedded-assets.mjs [构建目录/CasioEmuMsvc/frontend/dist]` 可验证内嵌页面、gzip、ETag 与条件请求，传入构建产物目录会逐文件校验内容。默认连接 8796，可用 EMU_URL 指定地址。

纯服务构建可加 `--server-only`。需要 Playwright 和 Chromium；可用 `CHROMIUM` 指定 Chromium 路径。夹具检查实际首帧、按键改变 LCD、当前实例保留原配置、重启加载新配置；Linux 另验证延迟退出时的 202 和正常存盘，不访问在线机型服务。

浏览器测试为 `node frontend/test/debug-ui.mjs`，需要 Playwright 和 Chromium。默认连接本地 18796，可用 EMU_URL 指定测试服务，CHROMIUM 指定可执行文件，CAPTURE 指定截图目录。

运行 `node frontend/test/virtual-ui.mjs` 可验证虚拟滚动、内存编辑和背景取色。使用同样的浏览器配置，需要空闲的 FY528R、CY239FR 和 ELW550TG。测试会修改 RAM、ROM 和 SP，请使用机型副本。

使用 Playwright 运行 `node frontend/test/launcher-lifecycle.mjs`，覆盖慢请求、窗口导航和手动关闭。运行 `node frontend/test/debug-refresh.mjs` 检查编译器空闲通信、跨窗口同步和多面板布局，需空闲的 `fx-991CN X (VerF) [CY239FR]` 和 `fx-5800p`。通过 `EMU_URL` 指定服务地址。

使用 Node 22.6+ 运行 `node --experimental-strip-types frontend/test/subscriptions.mjs` 测试订阅。默认连接本地 18796，需独立的 ti30xb-svg 副本。测试会临时改写内存和 ROM、执行循环、断线重连并复位。

参见 [MessagePack 协议](../docs/protocol/native-v1.md)。

在独立服务上设置 EMU_URL 后，运行 `node frontend/test/analysis.mjs` 和 `node frontend/test/analysis-ui.mjs` 验证上述四页。两者默认遍历该服务的所有机型，会复位实例并临时写入内存，须使用可丢弃的机型副本。浏览器测试还会在 fx-5800P 的 PRam 中构造嵌套目录并在测试后恢复。

设备与快照测试也须设置 EMU_URL 并使用独立副本。运行 `node frontend/test/devices.mjs` 检查各机型保存、加载和重启，运行 `node frontend/test/devices-ui.mjs` 验证浏览器交互。运行 `node --experimental-strip-types frontend/test/device-sync.mjs` 检查双实例、双客户端、LCD 显存和大文件分块，需要空闲的 ClassWiz 与 ClassWiz II。
