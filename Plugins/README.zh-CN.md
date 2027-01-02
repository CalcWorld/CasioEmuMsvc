# 原生插件 ABI v1

[English](README.md) | **简体中文**

根目录的 CMake 工程构建模拟器和插件加载接口。插件使用独立的构建目录，只在安装时指定模拟器所在目录。插件的架构要与宿主一致。

| 平台 | `Plugins` 默认构建 | 相对安装路径 |
| --- | --- | --- |
| Windows、Linux、macOS | 声明对应平台的 ExamplePlugin、MCP、PythonPlugin、DiscordRPC | `plugins/<id>/` 下的动态库和 plugin.json |
| Android | 声明 `platforms` 含 `android` 的插件 | 每插件一个独立 APK，由宿主发现 |

插件统一使用 原生服务插件 ABI v1。WebView 和 Headless 支持服务插件和实例插件，调试器通过 SDUI 展示插件标签页。ImGui 模式仅提供内置功能。

## 构建和安装

在仓库根目录执行。以 Windows x64 为例，以下命令直接安装插件；CI 则将插件安装到单独 staging 目录，再分别打包。

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release --parallel

cmake -S Plugins -B build-plugins -A x64
cmake --build build-plugins --config Release --parallel
cmake --install build-plugins --config Release --prefix build/CasioEmuMsvc/Release
```

Linux 使用 `cmake -S Plugins -B build-plugins -G Ninja -DCMAKE_BUILD_TYPE=Release` 配置插件，安装前缀为 `build/CasioEmuMsvc`。macOS 通用构建另传 `-DCMAKE_OSX_ARCHITECTURES="x86_64;arm64"`，安装到 `build/CasioEmuMsvc`（即 `.app` 旁边的 `plugins/`），避免修改签名后的应用包。

只更新单个插件时，在配置插件工程后指定目标和安装组件。Windows 上安装前关闭已加载该 DLL 的进程。

```powershell
cmake --build build-plugins --config Release --target MCP
cmake --install build-plugins --config Release --component MCP --prefix build/CasioEmuMsvc/Release
```

第三方作者可使用[独立插件模板及 SDK](template/README.zh-CN.md)。模板和测试插件不会随正常构建安装。

服务插件的目标名和组件名均为插件 ID。重新构建宿主不会删除已安装的插件。

## 独立发行包

插件使用 `CasioEmuMsvc-Plugin-<id>-<platform>-<arch>-<shortsha>.zip` 独立 ZIP，直接解压到宿主 EXE 所在目录（macOS 解压到 .app 同级目录）。主包不含可选插件。GitHub Actions 自动枚举安装成功的插件，不需为每个插件添加 workflow；Actions 每平台/架构的插件组包含独立 ZIP，Release 逐个发布实际文件。

## 插件源码与平台

所有随仓库构建的插件放在 `Plugins/modules/<id>/`，各自提供 CMakeLists.txt 和 plugin.json，可附带 card.json。CMake、Gradle、打包工具与宿主读取同一份清单，自动选择目标平台的插件，不需要修改 Actions。每个插件必须用字符串数组 `platforms` 显式声明支持的平台，允许值为 `windows`、`linux`、`macos`、`android`，例如：

```json
{"platforms": ["windows", "linux", "macos", "android"]}
```

本地使用 Visual Studio 或 Xcode 的 CMake 工程时，新增/删除模块或修改其 platforms 后，先重新配置 CMake 并加载新生成的工程，再构建；IDE 可能在构建开始时已读取旧的目标列表。CI 每次都会先配置，不需要改 workflow 或手工维护插件清单。

ExamplePlugin 和 MCP 支持以上四个平台，PythonPlugin 和 DiscordRPC 目前支持 Windows、Linux、macOS。模板和 SDK 测试不在 modules 中，不参与常规发行。第三方作者也可[独立使用 SDK 开发插件](template/README.zh-CN.md)。

## Discord Rich Presence

DiscordRPC 是默认启用的桌面服务插件。将独立 ZIP 解压到模拟器目录，启动 WebView 或 Headless 后，插件通过本机 Discord IPC 显示活动。无需监听 HTTP 端口。Discord 稍后启动或断线后会自动重连。旧 ImGui 仍使用自己的内置实现和主题设置。

没有运行中的机型时显示选机状态，一个实例时显示机型名称，多个实例时显示数量。计时从当前最早启动的运行实例算起。插件管理页可分别关闭机型名称、计时和仓库按钮。重载插件不会停止实例。禁用或退出时清空活动并断开连接。

选机文案由插件自己的 `plugin.json` 在各语言下定义 `choosingModel`，切换语言时保留计时。单机型名称与 ImGui 一样完整传给 RPC 库。

## Android 插件 APK

- 支持 Android 的模块需提供 ABI 1、id、scope、enabled 等现有字段；id 必须匹配目录名，版本采用数字 major.minor.patch。APK 版本号、标签及包名由清单派生（标签优先 name、en_US.name 或 ID），包名为 `com.tele.u8emulator.plugin.<小写id>`，连字符转下划线。
- CMakeLists 使用 SDK 的 `server_plugin` helper，输出自包含的 `lib<id>.so`。依赖可静态链接或使用 Android 公共系统库，无需嵌入宿主、SDL、ImGui 或其他动态依赖。
- `./gradlew :Plugins:android:assembleRelease` 为各模块生成一个 ARM64+ARMv7 APK，构建模块源码位于 `Plugins/android/`。安装/卸载后重启宿主重新扫描。插件与宿主拥有相同权限，只安装信任的插件。MCP 默认禁用，不会自动监听端口。见 [Android 宿主说明](../docs/native-frontend.zh-CN.md#android-webview-宿主)。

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

## 清单和运行设置

只加载导出 `casio_plugin_v1` 的插件。WebView 或 Headless 的插件与宿主进程拥有相同权限，只安装信任的本地库。

每个目录含 `plugin.json` 和同名的 `<id>.dll` 或 `<id>.so`。参考 [ExamplePlugin 清单](modules/ExamplePlugin/plugin.json)。id 以英文字母开头，后续允许英文字母、数字、下划线、连字符，总长度不超过 40。清单指定 ABI 1、platforms、版本、作者、描述、作用域、默认启用状态和设置字段。描述与按钮可使用本地化键或纯文本。

启动页按插件保存配置到工作目录的 `config/plugins/<id>.json`。服务启动时加载 service 插件，配置变更后可单独重载，机型启动时在其工作进程加载 instance 插件。关闭网页不会卸载插件。服务级插件切换端口失败时原监听继续工作。初始化失败时宿主尝试用上次生效的配置重新初始化，插件内部临时状态可能重置。若恢复也失败，插件会停止并报告错误。已保存的配置保留，供修正或重试。刷新管理页会重新扫描磁盘，已有进程不会热重载。更换库前先停止对应进程。刷新插件管理页会显示服务和运行实例的加载错误、后台任务异常及对应机型。单次动作错误在标签页短暂提示。采样错误只结束当前订阅，可在标签页重试。tick 或 event 抛出异常时，宿主停止该插件的轮询和回调，重启所在实例可重新加载。原生崩溃不在异常捕获范围内。

### 设置升级与校验

[独立模板](template/README.zh-CN.md) 演示以下字段。settings 中每项声明 type、default。布尔值可直接简写为 true 或 false。

```json
{
  "settings": {
    "showCount": true,
    "prefix": {"type":"string","default":"CPU"},
    "rate": {"type":"integer","min":1,"max":10,"default":2},
    "scale": {"type":"number","min":0.5,"max":2,"default":1},
    "color": {"type":"enum","options":["green","blue"],"default":"green"}
  }
}
```

min、max 为可选闭区间边界，枚举值是字符串。字段标签使用 settings.字段名，枚举选项使用 settings.字段名.选项值。init 收到校验后的值对象，不含字段声明。读取已保存的插件配置时，缺失、越界、类型错误或无效的枚举选项回退到当前清单的默认值，不在当前清单中的字段忽略。下次保存才写回。文件语法或顶层结构损坏会报错，避免意外覆盖。管理接口只接受完整、合法的值对象。

## 插件本地化

在插件自己的 `plugin.json` 中添加可选的 `locales`。每种语言对应一份字符串字典，键只在当前插件内有效。完整示例见 [ExamplePlugin](modules/ExamplePlugin/plugin.json)。

```json
{
  "description": "description",
  "settings": {"hex": true},
  "locales": {
    "zh_CN": {"name": "示例插件", "description": "查看寄存器", "settings.hex": "十六进制"},
    "en_US": {"name": "Example Plugin", "description": "Inspect registers", "settings.hex": "Hexadecimal"}
  }
}
```

管理页用 `name` 显示插件名，使用 `settings.<键名>` 显示设置名。未翻译时分别显示插件 ID 和原始键名。清单的 description、标签的 title、卡片的 strings 映射可引用插件词条。客户端先查当前语言，再查 en_US，随后尝试宿主语言资源，最后显示原文。例如 ExamplePlugin 的刷新和复位按钮直接复用 `Button.Refresh` 和 `Web.Reset`。动态读数、寄存器名、操作标识和停靠布局 ID 保持原样。

管理页刷新时读取最新清单。调试器通过实例的 `plugins` 响应获得启动时的字典，切换语言无需重启或重新采样。修改已有翻译只需更新安装目录中的清单，并重新启动需要更新的实例。

## 接口

只需 [Plugin.h](sdk/Plugin.h) 的 C ABI。导出 `casio_plugin_v1`，宿主串行调用同一模块，参数和结果均为 UTF-8 JSON。插件保有结果内存直到下次调用。调用期间可以同步调用宿主 request，返回对象包含 result 或 error。不要保留宿主指针、跨 ABI 抛出异常或在实例回调中等待外部 I/O。[Plugin.hpp](sdk/Plugin.hpp) 是可选的 C++ 包装，使用仓库的 json.hpp。

- `init` 收到设置对象，返回可选的 `{"tab":{"renderer":"divkit","title":"name"}}`。正常卸载时调用 `shutdown`。
- 实例插件可以请求 `cpu` 获取 architecture、paused 和 registers（每行依次为名称、值、掩码）。可用 `host.request("card")` 读取插件安装目录下的 card.json，或自行生成文档。详见下文。
- 服务插件可在 `init` 中调用 `host.request("tick", 1000)` 申请定时回调。宿主在该模块的独立线程上立即调用一次 `tick`，随后按设置的毫秒间隔再次调用。可以在 `tick` 中修改间隔（1 到 60000）或传 0 停止。未申请的插件不会创建定时线程。回调与同模块的其他调用串行执行，卸载前等待回调退出。抛出异常后停止定时调用并在管理页报告错误。
- 服务插件在 `init` 或 `tick` 中调用 `host.request("activity")`，可按启动顺序读取正在运行的本地和在线机型摘要。返回数组，每项包含 `name` 和 Unix 秒数 `startedAt`。不含面板资源或调试数据。
- 服务插件在 `init` 或 `tick` 中调用 `host.request("locale")` 获取启动器语言，例如 `zh_CN`。桌面 WebView、Android 和 Headless 浏览器启动器通过 `PUT /api/settings/locale` 同步语言代码。首次连接、切换语言或从机型列表或在线状态响应中检测到 `serviceId` 变化时，启动器同步一次当前语言。同一服务的多个客户端共用最近一次同步的语言，服务启动后首次同步前使用 `en_US`。
- 插件可以在初始化时调用 `host.request("locales")` 读取自身清单中的翻译字典。未声明 `locales` 时返回空对象。
- 服务插件可声明单段 `endpoint`，接受 HTTP POST。提供端点时，必须用 `listener.portSetting` 指定监听端口设置键，取值范围为 1～65535 的整数。宿主以 `post` 传入原始请求体字符串，限制 64 KiB，插件返回 status 和可选 JSON body。宿主提供 instances、models、launch（modelId）、stop（instanceId）、debug（instanceId 和 command）。command 沿用[调试协议](../docs/protocol/native-v1.zh-CN.md)，通过工作进程管道获取定向响应。

服务插件还可按 instanceId 请求 `keyboard`（op 为 tap、hold 或 release）、`display`（op 为 status、keys、screenshot 或 record）和 `snapshot`。按键和 LCD 帧由实例宿主管理。插件自行选择图片编码、文件名和保存位置。

大块数据使用 [CE_Stream](sdk/Plugin.h)。C 插件先用普通 request 查询 `stream.v1`，仅当 result 为 true 时才能读取 CE_Host 末尾的 stream 指针。C++ 包装的 `host.request(method, args, &io)` 已包含检查。回调在本次调用内同步执行，缓冲区仅在回调期间有效，成功返回 1，失败返回 0，禁止跨 ABI 抛异常。

- `display` 截图或停止录制时，每帧调用一次 write，内容为按行排列的 width × height 个 LCD 透明度字节，tag 为帧持续毫秒数（截图为 0）。width、height 和状态信息随 JSON 结果返回。开始录制用普通请求传 op=record、start=true。
- `snapshot` 通过实例工作进程原有的快照协议分块传输。import=true 时指定 size，宿主调用 read 依次读取指定长度。import=false 时指定 id 和 subtree，宿主调用 write，tag 为字节偏移。返回值包含总字节数 size。

## Python 控制台

[PythonPlugin](modules/PythonPlugin) 默认关闭，使用仓库子模块提供的 libuv，编译无需 Python 开发包。运行时需在服务进程的 PATH 中提供 Python 3（Windows 为 python.exe，其他平台为 python3）。在插件管理页启用，再启动机型或重启已有实例。请在代理层保护插件管理接口和 WebSocket 握手。脚本以服务账户的权限执行，没有沙箱，只运行可信代码。

每个实例在首次执行时启动一个解释器。Ctrl+Enter 或 Cmd+Enter 运行编辑器脚本。下方命令行按 Enter 执行，↑/↓ 调取历史。两者共享变量。清空只清除输出，停止会结束解释器并释放脚本按键，下次执行重新初始化。切换标签或关闭调试器不会终止脚本。输出保留最近约 24–32 KiB。

```python
import emulator as e
e.pause()
try:
    print(hex(e.read_register("PC")))
    print(e.get_battery_voltage(), e.get_solar_voltage())
finally:
    e.resume()
```

另有 is_paused()、read_memory(address)、write_memory(address, value)、raise_interrupt(index)、key_press(ki, ko)、key_release(ki, ko)、key_press_code(code)、key_release_code(code)、key_release_all()。内存按调试器映射读写，硬件功能取决于机型。可在脚本主线程和回调线程中调用模拟器。已预置 emulator 和 emu。命令行输入 help 查看接口，clear 清空输出。

### 同步回调

每个事件保留一个回调。传入 None 取消，重新注册则替换。回调在独立 Python 线程中执行，可以在脚本等待期间触发。脚本结束后注册仍然有效，可点停止结束解释器并移除全部回调。以下示例只在下一条指令完成时暂停一次。

```python
def once(pc_before, pc_after):
    emu.set_instruction_callback(None)
    print(hex(pc_before), "->", hex(pc_after))
    return {"should_break": True}

emu.set_instruction_callback(once)
emu.resume()
```

| 接口 | 参数 | 返回值 |
|---|---|---|
| set_instruction_callback | pc_before, pc_after | should_break 为 True 时暂停 |
| set_call_callback、set_return_callback | pc, lr | 忽略 |
| set_memory_read_callback | offset, value | handled 为 True 时跳过原读取，可用 value 指定返回字节 |
| set_memory_write_callback | offset, value | handled 为 True 时阻止原写入 |
| set_brk_callback、set_interrupt_callback | index | handled 为 True 时请求拦截 |
| set_reset_callback | 无 | 忽略 |

结果可用字典、同名属性对象或布尔值。True 等同于对应标志为真。返回 None 不干预。回调只接收核心实际提供的事件。nX 读取在总线访问前触发，初始 value 为 0，可用 emu.read_memory(offset) 查看映射内容。调试器读写不递归触发总线回调。ePS 的中断仅通知，T4x 只提供函数调用、返回和复位事件。

逐条指令或内存访问都需要解释器往返，调试时会降低运行速度。回调中不要等待模拟器继续执行。回调异常会输出堆栈并移除该回调，单次响应超过设置的超时（默认 500 ms）会终止解释器并撤销所有回调。

可以在原生侧过滤地址，未命中的事件不会发给 Python。pc 匹配执行前的完整地址。start 和 end 必须成对出现，范围包含 start，不包含 end。

```python
emu.set_instruction_callback(lambda before, after: True, pc=0x1200)
emu.set_memory_write_callback(lambda addr, val: print(hex(addr), val), start=0xd000, end=0xd100)
emu.set_instruction_callback(None)
```

### 后台调度和采样

调用 host.request("tick", 毫秒数) 设定实例的最小调度间隔，范围 1 到 60000，传 0 关闭。Python 控制台启动解释器前和停止后不轮询，运行时约 1 ms，空闲时约 100 ms。回调直接由核心事件触发。管理器可调超时与输出刷新率。

实例插件的 init 可以返回布尔字段 tick，请求在 CPU 批次之间调用 tick，即使暂停或没有订阅也继续。tick 必须非阻塞。宿主请求 hooks 接收事件名数组，空数组解除全部订阅。instruction、memory_read、memory_write 也接受对象，例如 `{"name":"instruction","start":4608,"end":4609}`，地址区间左闭右开。宿主同步调用 event 并传入 event 和 args，事件名对应上表中去掉 set_ 和 _callback 的部分。实例宿主提供 cpu、hardware、pause（布尔）、memory（address 和可选 value）、irq（编号）、key（code 或 ki/ko，加 down）、release。参考 [控制台实现](modules/PythonPlugin/plugin.cpp)。

```sh
node frontend/test/python-plugin.mjs "fx-991CN X_emu"
```

测试使用 EMU_URL 指向本机服务，要求 ExamplePlugin 已启用。它会暂时启用 PythonPlugin，并在结束时恢复启用状态。

## DivKit 调试器标签页

宿主在渲染前合并 [公共 DivKit 模板](../frontend/packages/sdk/divkit.json)。插件直接引用模板即可跟随系统设置中的外观，无需声明主题变量、监听切换或重新加载卡片。

```json
{
  "type": "emu_primary_button",
  "text": "@{run}",
  "action": { "log_id": "run", "url": "emu://action/run" }
}
```

- `emu_panel`、`emu_select` 提供面板和下拉框。下拉框仍由插件提供选项和绑定变量。
- `emu_title`、`emu_text`、`emu_caption`、`emu_error` 分别用于标题、正文、辅助说明和错误。
- `emu_button`、`emu_primary_button`、`emu_danger_button` 分别用于普通、主要和危险操作。
- 自定义元素可使用 `@{emu_color_text}` 等颜色。可用后缀为 `text`、`muted`、`secondary`、`accent`、`surface`、`control`、`border`、`outline`、`primary`、`on_primary`、`danger`（文字）和 `danger_fill`（填充）。特殊需求可读取布尔值 `emu_dark`。宿主负责初始赋值与更新，插件不要声明或写入这些保留名称。

参考 [卡片](modules/ExamplePlugin/card.json)、[原生回调](modules/ExamplePlugin/plugin.cpp) 和 [DivKit 文档](https://divkit.tech/docs/en/)。`server_plugin` 会将源码目录中的 card.json 与插件一起安装。新增文件后重新配置 CMake。ExamplePlugin 在 init 时读取卡片，修改部署目录中的卡片后重启实例即可生效。在其他客户端或 DivKit Playground 预览时，需先合并公共模板并提供上述变量。模拟器动作由宿主处理。

1. 插件在 init 声明 renderer 和 title。客户端取到标签信息后，首次打开才加载 DivKit 并发送 `{"action":"open","values":{}}`。插件返回 document（含 card 和可选 templates 的标准 DivKit JSON）、可选 variables（初始值）和 strings（变量名到翻译键）。变量须预先在 `card.variables` 中声明类型和默认值。示例插件在下发前按 CPU 架构替换模板中的寄存器选项。
2. 用 DivKit 的 action.url 指定 `emu://action/动作名`，动作名使用英文字母、数字、下划线、点或连字符，保留 open 用于初始化。payload 显式传递需要的参数。例如以下动作让插件读取当前选中的寄存器。

   ```json
   {
     "log_id": "sample",
     "url": "emu://action/sample",
     "payload": { "reg": "@{reg}" }
   }
   ```

3. 选择 SP 时，插件收到 `{"action":"sample","values":{"reg":"SP"}}`。返回 `{"variables":{"reading":"0xEDDE","samples":"#1"}}` 即可。客户端按顺序提交动作，每个视图使用独立的 DivKit 变量控制器写入数据，代码和输出中的 `@{...}` 保持原文。保持类型一致。无需重复发送布局。未绑定的本地输入由卡片自身管理。
4. 切换语言时只更新 strings 对应的字符串变量。卡片可声明布尔变量 `emu_visible`（默认 false），宿主在标签显示和隐藏时更新它。ExamplePlugin 用 variable_triggers 在显示或切换寄存器时读取最新值，inspect 不增加采样计数。

客户端不执行随卡片下发的 JS。专用控件由各渲染端注册。卡片随调试器视图销毁，实例保留插件状态。

### 编辑器和实时控制台

[ExamplePlugin](modules/ExamplePlugin/card.json) 的寄存器监视器展示了两种自定义控件。编辑器接受 1–8 个寄存器名，可用空格或换行分隔，行内 `#` 后的内容视为注释。点击监视或按 Ctrl+Enter（macOS 为 Cmd+Enter）开始或重新应用列表。输出行首为采样时钟的毫秒值。监视独立于手动采样计数。

```json
[
  {
    "type": "custom", "custom_type": "emu.code-editor",
    "height": { "type": "fixed", "value": 160 },
    "custom_props": {
      "data-variable": "source", "data-label": "editorLabel",
      "data-submit": "run", "data-language": "python"
    }
  },
  {
    "type": "custom", "custom_type": "emu.console",
    "height": { "type": "fixed", "value": 160 },
    "custom_props": { "data-variable": "output", "data-label": "outputLabel" }
  }
]
```

- 上述组件可放入容器 items。source、output 和标签均为预先声明的字符串变量。data-label 指向无障碍名称变量，可在 strings 中绑定本地化键。
- `emu.command` 使用 data-submit 发送单行命令，支持 data-busy 绑定布尔变量和上下键历史。`emu.console` 设置 data-mode 为 snapshot 可用完整文本替换输出，默认追加。
- 编辑器双向绑定 data-variable。输入只更新本地变量，快捷键按 data-submit 指定的动作提交 `{"source":"当前内容"}`。省略 data-submit 可关闭快捷键。Web 端按需加载 CodeMirror，python 只切换语法高亮，脚本运行仍由插件实现。
- 控制台收到不同的字符串值时追加纯文本，换行符由插件提供。空字符串清屏。最多保留 1000 个文本块或 262144 个 UTF-16 码元。向上滚动时暂停自动跟随，滚回底部恢复。

### 实时数据订阅

实例插件在 init 的 tab 中声明 `"stream":true`。open 或普通操作可返回 `"stream":{"hz":4,"key":"PC SP"}` 启动或替换当前视图的一条订阅。省略 stream 保留当前订阅，返回 `"stream":null` 停止。隐藏标签或浏览器页面会释放订阅，恢复可见后重新订阅。不同视图可使用各自的 key。

宿主在 CPU 批次间调用独立的 `sample` 方法，传入 `{"key":"PC SP","now":1250}`。插件直接返回变量对象，例如 `{"output":"1250 ms  PC=0x9368  SP=0xEDDE\n"}`。校验 key，保持回调只读且快速，避免阻塞 CPU。订阅包含完整编码最多 128 字节，大文本应通过普通 action 提交。单一 key 的插件在已有快照且内容不变时可返回 null 复用最近一次相同 key 的快照。切换 key 后应返回完整变量对象。保留 $error 用于报告异常。相同查询共享采样，重复快照不发送，慢连接仅保留最新快照。需要逐字无损输出的插件应另行保留日志并提供按游标读取的动作。

## MCP

在启动页启用 MCP，然后确认重载插件。默认地址为 `http://127.0.0.1:8796/mcp`，可在插件设置中修改端口。

- 桌面模式下 MCP 单独监听 `127.0.0.1`。
- Headless 模式下，端口相同时使用主服务的 `/mcp`，同时沿用主服务的监听地址。主服务若监听 `0.0.0.0`，MCP 也会对外开放。端口不同时 MCP 仅在本机独立端口提供服务。
- 修改端口后重载插件，运行中的机型不受影响。新端口绑定失败时保留当前监听和插件配置，已保存的修改处于待重试状态。插件列表的 `activePort` 表示实际使用的端口。监听端口默认值为 8796，设置范围为 1～65535。

插件默认关闭，首次启用默认只读。取消只读并重载插件后可以操作实例。客户端使用 HTTP POST `/mcp`，根据实际监听端口连接；切换模式或只读设置后重新连接并调用 `tools/list` 获取当前工具及其参数。普通结果同时提供 JSON 文本和 structuredContent，数组或标量在 structuredContent 中包为 result。

1. 调用 `list_instances`。仅一个实例时可省略 instanceId，多个时必须传列表中的字符串 id。没有实例时可用 `list_models` 选取本地机型并用 `launch` 传入 modelId，或在启动页手动启动。
2. 通过 `get_status` 和 `get_capabilities` 确认暂停状态、架构和地址空间。内存读写使用空间名和绝对地址。`write_memory` 提交 value 或 bytes 二选一，批量写入失败可能已有部分单元生效。`read_code` 和 `write_code` 用字节地址，前者返回 16 位指令字，后者按低字节在前写入。反汇编按机型 unit 寻址。
   `get_capabilities` 还提供 `architecture`、`limits` 和 `codeMap`。`codeMap` 的每段为 `[空间名, 指令地址起点, 内存绝对字节地址起点, 字节长度, 每指令地址字节数]`，表示普通 ROM/Flash 映射；未映射的地址没有目标，别名反向定位采用首个匹配段。实时 `read_code` / `write_code` 使用当前核心映射（包括 nX 的硬件重映射），原始 Rom/Flash 内存空间仍直接按字节访问。
3. 通过 `list_keys` 查找键码，`press_key` 点按，`keyboard_code` 或 `keyboard_key` 按住及释放。`keyboard_release_all` 仅释放服务插件持有的按键。
4. 调试工具覆盖寄存器、反汇编、执行和访存断点、命中记录、调用栈、调用记录、地址锁、标签、变量、快照、硬件、显示配置及二维码。可用操作受机型和 CPU 状态限制。

`request_screenshot` 返回 MCP 图片内容（LCD 像素 PNG），另附 statusAlpha 指示符透明度。图像不含面板及独立段码，纯段码机型可能看不到读数。`set_recording` 以 start=true 开始，false 结束并写入服务工作目录的 `mcp/`（多帧 APNG，单帧 PNG）。每实例最多缓存 3600 个变化帧或 32 MiB，达到上限后需结束录制取回文件，检查 truncated。

`export_snapshots` 和 `import_snapshots` 也使用服务端 `mcp/`。path 只传文件名，例如 `before-test.snapshot`，使用英文字母、数字、点、下划线或连字符，不以点开头，最长 120 字符。导出不覆盖已有文件，导入上限 128 MiB。

服务重启在原进程中完成，保留启动参数，重新创建监听器、机型列表和插件宿主。确认重启实例时，工作进程退出并重新加载插件，在线机型复用已加载的机型包。两种重启都不会保留临时调试状态。

可在测试服务上运行 `node frontend/test/server-plugins.mjs "目录一" "目录二"`。需设置 EMU_URL、安装 Playwright 并提供两个未运行的不同机型。测试按当前 MCP 配置检查关闭、只读或可写模式，结束时停止测试启动的实例。
