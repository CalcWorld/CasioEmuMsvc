# 独立构建插件

根目录的 CMake 工程构建模拟器和插件加载接口。插件使用独立的构建目录，只在安装时指定模拟器所在目录。插件的架构要与宿主一致。

| 平台 | `Plugins` 默认构建 | 相对安装路径 |
| --- | --- | --- |
| Windows、Linux、macOS | 服务插件 ExamplePlugin、MCP、PythonPlugin | `plugins/<id>/` 下的动态库和 plugin.json |
| Android | 声明 `android: true` 的新版插件 | 每插件一个独立 APK，由宿主发现 |
| 仅 Windows | 桌面版 MCP | `CasioEmuMsvc.Plugin.McpPlugin.dll`，与 EXE 同级 |

未接入 CMake 的旧 Visual Studio 插件（包括旧版 ImGui PythonPlugin）不参与此构建。仅构建服务插件可使用 [ServerPlugins](../ServerPlugins/README.md)，仅构建 Windows 桌面 MCP 可使用 [McpPlugin](../McpPlugin/README.md)。

## 构建和安装

在仓库根目录执行。以 Windows x64 为例，以下命令直接安装插件；CI 则将现代插件安装到单独 staging 目录，再分别打包。

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release --parallel

cmake -S Plugins -B build-plugins -A x64
cmake --build build-plugins --config Release --parallel
cmake --install build-plugins --config Release --prefix build/CasioEmuMsvc/Release
```

Linux 使用 `cmake -S Plugins -B build-plugins -G Ninja -DCMAKE_BUILD_TYPE=Release` 配置插件，安装前缀为 `build/CasioEmuMsvc`。macOS 通用构建另传 `-DCMAKE_OSX_ARCHITECTURES="x86_64;arm64"`，安装到 `build/CasioEmuMsvc`（即 `.app` 旁边的 `plugins/`），避免修改签名后的应用包。仍兼容旧 `.app/Contents/MacOS/plugins` 内部目录，外部同 ID 插件优先。

只更新单个插件时，在配置插件工程后指定目标和安装组件。Windows 上安装前关闭已加载该 DLL 的进程。

```powershell
cmake --build build-plugins --config Release --target MCP
cmake --install build-plugins --config Release --component MCP --prefix build/CasioEmuMsvc/Release
```

第三方作者可使用[独立插件模板及 SDK](template/README.md)。模板和测试插件不会随正常构建安装。

服务插件的目标名和组件名均为插件 ID。桌面 MCP 的目标名为 `CasioEmuMsvcMcpPlugin`，组件名为 `DesktopMCP`。重新构建宿主不会删除已安装的插件。

## 独立发行包

现代插件使用 `CasioEmuMsvc-Plugin-<id>-<platform>-<arch>-<shortsha>.zip` 独立 ZIP，直接解压到宿主 EXE 所在目录（macOS 解压到 .app 同级目录）。主包不含现代可选插件；Windows 原来的桌面 MCP DLL 仍随主包分发。GitHub Actions 自动枚举安装成功的插件，不需为每个插件添加 workflow；Actions 每平台/架构的插件组包含独立 ZIP，Release 逐个发布实际文件。

Android 插件独立 APK 由 Gradle 自动发现。插件在 `ServerPlugins/<id>/` 有自己的 CMakeLists.txt、plugin.json，且清单声明 `"android": true`。见 [ServerPlugins 插件开发说明](../ServerPlugins/README.md) 和 [Android 宿主说明](../docs/native-frontend.zh-CN.md#android-webview-宿主)。

## 回归测试

SDK 的 CTest 使用独立工作目录，不需要模拟器、ROM 或浏览器。覆盖清单升级、设置校验、动态加载、采样失败隔离、回调地址过滤、定时调用和故障上报。相同命令用于 Windows、Linux 和 macOS CI。

```sh
cmake -S Plugins/tests -B build-sdk-tests -DCMAKE_BUILD_TYPE=Release
cmake --build build-sdk-tests --config Release
ctest --test-dir build-sdk-tests -C Release --output-on-failure
```

浏览器测试另需本机测试服务、Playwright 及对应机型，使用 EMU_URL 指定服务地址。模板测试需要先安装 CpuBadge。Python 测试会在测试实例内临时修改 ROM 和寄存器，选用未启动的测试机型。

```sh
node frontend/test/plugin-template.mjs "fx-991CN X_emu"
node frontend/test/python-plugin.mjs "fx-991CN X_emu"
node frontend/test/server-plugins.mjs "fx-991CN X_emu" "ti30xb-svg"
```
