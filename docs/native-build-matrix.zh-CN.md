# CasioEmuMsvc 原生构建矩阵

[English](native-build-matrix.md) | **简体中文**

由原生 C++ 执行模拟。HTML 负责绘制、转发输入和调试命令，不使用 WASM 代替工作进程。原生核心 `CasioEmuNativeCore` 不链接桌面库。桌面窗口、ImGui、鼠标及触摸命中测试、声卡、截图、录制和镜像都在桌面适配层。

|配置|结果|
|---|---|
|默认 `CASIOEMU_BUILD_IMGUI=ON`、`CASIOEMU_BUILD_DESKTOP=ON`、`CASIOEMU_BUILD_SERVER=ON`|Windows、Linux 和 macOS 共用同一套启动参数。不带参数打开桌面，`headless=1` 启动服务，服务用同一程序启动工作进程|
|Windows MSVC、Linux 或 macOS 桌面，同时启用原生服务|默认打开 [本地 WebView](../frontend/README.zh-CN.md#桌面窗口)，使用 IPC、不启动 HTTP/WS；`imgui=1` 仍可打开原界面。可用 `-DCASIOEMU_BUILD_WEBVIEW=OFF` 排除宿主。启用 Linux WebView 时必须具备 pkg-config、GTK 3 和 WebKitGTK 4.1（≥2.40）的开发依赖。默认嵌入前端资源|
|`-DCASIOEMU_BUILD_IMGUI=OFF`|仅编入 WebView 桌面、服务和工作进程，保留 Sentry，排除 SDL、ImGui 和内置 Discord RPC。独立的 DiscordRPC 插件仍可使用。要求启用原生服务与受支持的 WebView。请求 `imgui=1` 返回 2。仅供独立构建验证，发行包仍用默认配置。|
|`-DCASIOEMU_BUILD_DESKTOP=OFF -DCASIOEMU_BUILD_SERVER=ON`|只构建原生核心和服务。不需要 SDL、SDL_image、ImGui、桌面启动器或插件实现。运行服务可省略 `headless=1`|
|`-DCASIOEMU_BUILD_DESKTOP=ON -DCASIOEMU_BUILD_SERVER=OFF`|保留桌面与调试器，不编原生 HTTP/WS，不需要 Node 或网页分发目录。仍支持桌面的在线机型和更新|
|两个都关闭|无应用目标，CMake 明确拒绝|
|Android|Gradle 打包原生共享库与网页资源，使用[系统 WebView](native-frontend.zh-CN.md#android-webview-宿主) 和独立工作进程，不编译 SDL 或 ImGui|
|Emscripten|[WEB 和 CORE_WEB](../CasioEmuMsvc/web/README.md) 共享 WASM 核心和 Vue 调试器，不编译原生服务、SDL 或 ImGui|

启用原生服务时，CMake 默认使用 Node.js 22.12+ 和 npm 构建并嵌入网页。配置 `-DCASIOEMU_EMBED_FRONTEND=OFF` 可取消此依赖，运行时仍可显式指定 `webroot`。

根项目构建宿主和加载接口。需要插件时，按[插件构建说明](../Plugins/README.zh-CN.md)单独编译并安装到可执行文件所在目录。

桌面程序在分发到 WebView、ImGui、Headless 或 worker 之前初始化 Sentry。各进程独立关闭 SDK，使用进程角色标签。离线测试前设置环境变量 `CASIOEMU_DISABLE_SENTRY=1`，子进程继承该设置。Windows 在禁用或初始化失败时使用本地 MiniDump。纯服务构建不链接 Sentry。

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

## Android 构建与分发

需要 JDK 21、Node.js 22/npm、Python 3（测试/打包）、Android SDK 35、Build Tools 35.0.1、NDK 27.3.13750724（r27d）和 CMake 4.1.2。Gradle 自动构建 Vite 页面与资源。Debug 原生代码保留调试符号并启用 `-O2`，便于验证实时输入。

```sh
./gradlew :app:assembleRelease :Plugins:android:assembleRelease
python3 scripts/package_android.py --sha "$(git rev-parse --short HEAD)" \
  --sdk "$ANDROID_HOME" --host-output app/build/outputs/apk/release \
  --plugin-output Plugins/android/build/outputs/apk --output packages
```

主 APK 提供 ARM64、ARMv7 和两种 ABI 的 universal 版本；不内置可选插件。打包脚本核对 APK 签名、各 ABI、资源、ELF 及 ZIP 的 16 KiB 对齐。每个支持 Android 的插件是单独的 universal APK。安装插件后重新启动模拟器，在插件管理器中查看/设置。仅加载声明 ABI 1 且 platforms 包含 android 的插件。

### Android 验证

`scripts/android_webview_test.sh` 在具有 KVM 的全新 Android 35 x86_64 模拟器上构建、安装 Debug 宿主、所有声明支持 Android 的插件和 instrumentation APK。这个测试 ABI 不进入生产 APK。测试使用生成的合成模型、真实 Activity/WebView、真实二进制 IPC、LCD/按键、DivKit、MCP 监听启停、后台存档和跨机型 Worker 重建。物理 ARM64/ARMv7 真机仍需检查升级、快捷方式、外部浏览器真实授权、系统文档提供者、录屏、多点触控、输入法和各厂商 WebView/后台行为；实际运行不能由静态 APK 检查替代。

## 共享调试工具回归

用 Linux Ninja Release 构建时加 `-DCMAKE_EXPORT_COMPILE_COMMANDS=ON`。以下测试会生成临时机型数据，不读取用户 ROM：

```sh
python3 -B CasioEmuMsvc/tests/desktop_render_smoke.py BUILD
python3 -B CasioEmuMsvc/tests/d1_local_regression.py BUILD
python3 -B CasioEmuMsvc/tests/native_server_smoke.py SERVER_BUILD/CasioEmuMsvc/CasioEmuMsvc --server-only
python3 -B CasioEmuMsvc/tests/d1_native_regression.py SERVER_BUILD/CasioEmuMsvc/CasioEmuMsvc
```
