# 独立构建插件

根目录的 CMake 工程构建模拟器和插件加载接口。插件使用独立的构建目录，只在安装时指定模拟器所在目录。插件的架构要与宿主一致。

| 平台 | `Plugins` 默认构建 | 相对安装路径 |
| --- | --- | --- |
| Windows、Linux、macOS | 服务插件 ExamplePlugin、MCP、PythonPlugin | `plugins/<id>/` 下的动态库和 plugin.json |
| 仅 Windows | 桌面版 MCP | `CasioEmuMsvc.Plugin.McpPlugin.dll`，与 EXE 同级 |

未接入 CMake 的旧 Visual Studio 插件（包括旧版 ImGui PythonPlugin）不参与此构建。仅构建服务插件可使用 [ServerPlugins](../ServerPlugins/README.md)，仅构建 Windows 桌面 MCP 可使用 [McpPlugin](../McpPlugin/README.md)。

## 构建和安装

在仓库根目录执行。以 Windows x64 为例，以下命令与 CI 的顺序相同。

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release --parallel

cmake -S Plugins -B build-plugins -A x64
cmake --build build-plugins --config Release --parallel
cmake --install build-plugins --config Release --prefix build/CasioEmuMsvc/Release
```

Linux 使用 `cmake -S Plugins -B build-plugins -G Ninja -DCMAKE_BUILD_TYPE=Release` 配置插件，安装前缀为 `build/CasioEmuMsvc`。macOS 通用构建另传 `-DCMAKE_OSX_ARCHITECTURES="x86_64;arm64"`，在签名前安装到 `build/CasioEmuMsvc/CasioEmuMsvc.app/Contents/MacOS`。

只更新单个插件时，在配置插件工程后指定目标和安装组件。Windows 上安装前关闭已加载该 DLL 的进程。

```powershell
cmake --build build-plugins --config Release --target MCP
cmake --install build-plugins --config Release --component MCP --prefix build/CasioEmuMsvc/Release
```

服务插件的目标名和组件名均为插件 ID。桌面 MCP 的目标名为 `CasioEmuMsvcMcpPlugin`，组件名为 `DesktopMCP`。重新构建宿主不会删除已安装的插件。
