# CasioEmuMsvc 原生构建矩阵

由原生 C++ 执行模拟。HTML 负责绘制、转发输入和调试命令，不使用 WASM 代替工作进程。原生核心 `CasioEmuNativeCore` 不链接桌面库。桌面窗口、ImGui、鼠标及触摸命中测试、声卡、截图、录制和镜像都在桌面适配层。

|配置|结果|
|---|---|
|默认 `CASIOEMU_BUILD_DESKTOP=ON`、`CASIOEMU_BUILD_SERVER=ON`|Windows、Linux 和 macOS 共用同一套启动参数。不带参数打开桌面，`headless=1` 启动服务，服务用同一程序启动工作进程|
|Windows MSVC、Linux 或 macOS 桌面，同时启用原生服务|默认打开 [本地 WebView](../frontend/README.md#桌面窗口)，使用 IPC、不启动 HTTP/WS；`imgui=1` 仍可打开原界面。可用 `-DCASIOEMU_BUILD_WEBVIEW=OFF` 排除宿主。启用 Linux WebView 时必须具备 pkg-config、GTK 3 和 WebKitGTK 4.1（≥2.40）的开发依赖。默认嵌入前端资源|
|`-DCASIOEMU_BUILD_DESKTOP=OFF -DCASIOEMU_BUILD_SERVER=ON`|只构建原生核心和服务。不需要 SDL、SDL_image、ImGui、桌面启动器或插件实现。运行服务可省略 `headless=1`|
|`-DCASIOEMU_BUILD_DESKTOP=ON -DCASIOEMU_BUILD_SERVER=OFF`|保留桌面与调试器，不编原生 HTTP/WS，不需要 Node 或网页分发目录。仍支持桌面的在线机型和更新|
|两个都关闭|无应用目标，CMake 明确拒绝|
|Android|构建原生共享库，使用 SDLActivity 和 ImGui，不编原生服务。参见 [Android WebView 评估](android-webview.zh-CN.md)|
|现有两种 Emscripten 目标|不编原生服务。保留 WASM 键盘 C ABI，由适配器映射到机型键码|

启用原生服务时，CMake 默认使用 Node.js 22.12+ 和 npm 构建并嵌入网页。配置 `-DCASIOEMU_EMBED_FRONTEND=OFF` 可取消此依赖，运行时仍可显式指定 `webroot`。

根项目构建宿主和加载接口。需要插件时，按[插件构建说明](../Plugins/README.md)单独编译并安装到可执行文件所在目录。

纯服务示例：

```sh
cmake -S . -B build-server -DCASIOEMU_BUILD_DESKTOP=OFF -DCASIOEMU_BUILD_SERVER=ON
cmake --build build-server --config Release -j
./build-server/CasioEmuMsvc/CasioEmuMsvc port=8796 models=/path/to/models
```

服务的监听地址、WebSocket 协议和网页打包方式不变。测试请用机型目录副本；避免多个进程同时写同一存档目录。旧 SNAP v1 保持兼容，桌面 BMP 与网页 LCD 预览仍可互读。

## 网络依赖

服务构建使用 CMake 3.18 或更高版本。µWebSockets、zlib 和 Windows 使用的 libuv 由 Git 子模块锁定版本，µSockets 由 µWebSockets 的子模块锁定。

已有仓库若尚未初始化这组依赖，在仓库根目录执行以下命令。非 Windows 平台可略去 libuv。已递归初始化全部子模块的仓库无需重复执行。

```sh
git submodule update --init CasioEmuMsvc/third_party/uWebSockets CasioEmuMsvc/third_party/zlib CasioEmuMsvc/third_party/libuv
git -C CasioEmuMsvc/third_party/uWebSockets submodule update --init uSockets
```

[主项目的 CMake 配置](../CasioEmuMsvc/CMakeLists.txt) 直接编译这些源码，配置时不再下载这组依赖。

## 回归

- 启动服务，安装网页依赖后执行 `node frontend/test/ws-compression.mjs "fx-991CN X_emu"`。指定一个空闲的机型目录。脚本核对协商、RSV1、解压、双向消息和无扩展回退，最后停止测试实例。

- 在没有 SDL、SDL_image、ImGui 源码、开发头文件和库的 Linux 环境，准备好核心依赖后，从空目录构建纯服务。检查编译依赖、链接 map、原生核心和服务端未剥离符号以及 ELF 动态依赖。
- 安装前端依赖后，运行 `python3 CasioEmuMsvc/tests/native_server_smoke.py BUILD/CasioEmuMsvc/CasioEmuMsvc --server-only`。它用临时目录中生成的 CWII、SVG、5800P 配置和全零测试 ROM 验证 HTTP/WS、键状态、快照、蜂鸣器和自动存盘，不访问用户机型。
- Linux Ninja 桌面构建使用 `-DCMAKE_EXPORT_COMPILE_COMMANDS=ON`。运行 `python3 CasioEmuMsvc/tests/desktop_render_smoke.py BUILD`，从原目标单独链接探针，在 SDL 离屏窗口中验证皮肤和 ImGui 实际绘制及按键，不更改发布程序。
- Windows 和 WASM 按各自工具链构建。Linux 离屏测试不能替代 Windows 原生运行、Android 触摸或 WASM 运行回归。

## 桌面窗口生命周期回归

`CasioEmuMsvc/tests/window_lifecycle.cpp` 可用 C++20 单独编译运行，覆盖渲染进程重试间隔、主动关闭、异常关闭和退出应用的处理规则。测试使用断言，编译时请勿定义 `NDEBUG`。

Windows 端启动空闲的 WebView2 启动器并开启远程调试，将 `WEBVIEW_CDP` 设为该调试地址。安装 Playwright 后，运行 `node frontend/test/windows-webview.mjs "<机型目录名 A>" "<机型目录名 B>"`。第二个机型可选，指定时会同时启动两个不同的机型，反复关闭和重开第一个窗口，再验证两个实例能独立停止。

## WebKit 桌面回归

在现有 Linux 和 macOS 构建任务中，正式插件安装后运行 `CasioEmuMsvc/tests/webkit_smoke.py`。脚本从构建目录的 `CasioEmuMsvc/frontend/dist` 复制前端到临时目录，注入测试脚本并生成测试固件。回环 HTTP 仅用于接收测试进度，机型启动、按键和 LCD 仍走真实桌面 IPC。测试在临时配置中关闭拖影并设置 30 FPS，核对启动器设置页，再检查面板、按下时 LCD 变化、松键后画面恢复原状、独立调试器以及关窗停止实例。

- Linux 要求模拟器窗口至少收到 3 个二进制包，调试器窗口至少收到 1 个。测试核对每个包的类型和长度，发现无效包或回退到 Base64 时判定失败。
- macOS 记录模拟器窗口使用的传输方式，允许回退到 Base64。

```sh
# Linux，需 Xvfb、xauth 和 dbus-run-session
xvfb-run -a dbus-run-session -- python3 CasioEmuMsvc/tests/webkit_smoke.py build/CasioEmuMsvc/CasioEmuMsvc build/CasioEmuMsvc/frontend/dist
# macOS，在图形会话中运行
python3 CasioEmuMsvc/tests/webkit_smoke.py build/CasioEmuMsvc/CasioEmuMsvc.app/Contents/MacOS/CasioEmuMsvc build/CasioEmuMsvc/frontend/dist
```

失败时请检查 `webkit-logs/host.log` 和可用的桌面截图。测试程序与临时页面不参与打包。
