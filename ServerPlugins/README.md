# 原生服务插件 v1

[插件构建](../Plugins/README.md)生成 ExamplePlugin 和 MCP 两个独立动态库，安装在可执行文件旁的 `plugins/<id>/`。ImGui 的旧插件和服务插件分别加载，二者 ABI 不通用。服务插件与宿主进程拥有相同权限，只安装信任的本地库。

## 安装和设置

也可以在仓库中单独构建本目录，安装前缀指向可执行文件所在目录。MCP 使用仓库的 miniz 编码 PNG 和 APNG。

```sh
cmake -S ServerPlugins -B build-server-plugins -DCMAKE_BUILD_TYPE=Release
cmake --build build-server-plugins --config Release
cmake --install build-server-plugins --config Release --prefix /path/to/server
```

每个目录含 `plugin.json` 和同名的 `<id>.dll` 或 `<id>.so`。参考 [ExamplePlugin 清单](ExamplePlugin/plugin.json)。id 以英文字母开头，后续允许英文字母、数字、下划线、连字符，总长度不超过 40。清单指定 ABI 1、版本、作者、描述、作用域、默认启用状态和布尔设置。描述与按钮可使用本地化键或纯文本。

启动页按插件保存配置到工作目录的 `config/plugins/<id>.json`。服务重启时加载一次 service 插件，机型启动时在其工作进程加载 instance 插件。关闭网页不会卸载插件。刷新管理页会重新扫描磁盘，已有进程不会热重载。更换库前先停止对应进程。加载失败请查看服务输出，服务级错误也会显示在管理页。

## 插件本地化

在插件自己的 `plugin.json` 中添加可选的 `locales`。每种语言对应一份字符串字典，键只在当前插件内有效。完整示例见 [ExamplePlugin](ExamplePlugin/plugin.json)。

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

管理页用 `name` 显示插件名，使用 `settings.<键名>` 显示设置名。未翻译时分别显示插件 ID 和原始键名。清单的 description、标签的 title、按钮及其他控件的 label 可引用插件词条。客户端先查当前语言，再查 en_US，随后尝试宿主语言资源，最后显示原文。例如 ExamplePlugin 的刷新和复位按钮直接复用 `Button.Refresh` 和 `Web.Reset`。text 的动态值、寄存器名、操作标识和停靠布局 ID 保持原样。

管理页刷新时读取最新清单。调试器通过实例的 `plugins` 响应获得启动时的字典，切换语言无需重启或重新采样。修改已有翻译只需更新安装目录中的清单，并重新启动需要更新的实例。

## 接口

只需 [Plugin.h](../Plugins/sdk/Plugin.h) 的 C ABI。导出 `casio_plugin_v1`，宿主串行调用同一模块，参数和结果均为 UTF-8 JSON。插件保有结果内存直到下次调用。调用期间可以同步调用宿主 request，返回对象包含 result 或 error。不要保留宿主指针、跨 ABI 抛出异常或在实例回调中等待外部 I/O。[Plugin.hpp](../Plugins/sdk/Plugin.hpp) 是可选的 C++ 包装，使用仓库的 json.hpp。

- `init` 收到设置对象，返回可选的 `{"tab":{"title":"name"}}`。正常卸载时调用 `shutdown`。
- 实例插件可以请求 `cpu` 获取 architecture、paused 和 registers（每行依次为名称、值、掩码）。调试器显示标签时发 `action`，内容为 `{"action":"open","values":{}}`。插件返回控件数组。text 使用 text 字段，select 使用 key、options、value、action，button 使用 label、action。用户交互后发送对应 action 和当前 values，使用返回的新数组替换视图。客户端只渲染声明，不执行插件脚本。
- 服务插件可声明单段 endpoint，接受本机直连的 HTTP POST。宿主以 `post` 传入原始请求体字符串，限制 64 KiB，插件返回 status 和可选 JSON body。宿主提供 instances、models、launch（modelId）、stop（instanceId）、debug（instanceId 和 command）。command 沿用[调试协议](../docs/protocol/native-v1.md)，通过工作进程管道获取定向响应。

服务插件还可按 instanceId 请求 `keyboard`（op 为 tap、hold 或 release）、`display`（op 为 status、keys、screenshot 或 record）和 `snapshot`。按键和 LCD 帧由实例宿主管理。插件自行选择图片编码、文件名和保存位置。

大块数据使用 [CE_Stream](../Plugins/sdk/Plugin.h)。C 插件先用普通 request 查询 `stream.v1`，仅当 result 为 true 时才能读取 CE_Host 末尾的 stream 指针。C++ 包装的 `host.request(method, args, &io)` 已包含检查。回调在本次调用内同步执行，缓冲区仅在回调期间有效，成功返回 1，失败返回 0，禁止跨 ABI 抛异常。

- `display` 截图或停止录制时，每帧调用一次 write，内容为按行排列的 width × height 个 LCD 透明度字节，tag 为帧持续毫秒数（截图为 0）。width、height 和状态信息随 JSON 结果返回。开始录制用普通请求传 op=record、start=true。
- `snapshot` 通过实例工作进程原有的快照协议分块传输。import=true 时指定 size，宿主调用 read 依次读取指定长度。import=false 时指定 id 和 subtree，宿主调用 write，tag 为字节偏移。返回值包含总字节数 size。

## MCP

在启动页启用 MCP，然后确认重启服务。使用 Streamable HTTP 地址 `http://127.0.0.1:8796/mcp` ，端口跟随服务。仅允许回环直连。支持无会话 JSON 响应、initialize、通知、ping、tools/list、tools/call。不提供 SSE 流、resources 或 prompts。

插件默认关闭，首次启用默认只读。取消只读并重启服务后可以操作实例。切换模式或从桌面插件迁移后，请让客户端重新连接并调用 `tools/list`。旧工具名保留，参数和返回值以当前服务为准。普通结果同时提供 JSON 文本和 structuredContent，数组或标量在 structuredContent 中包为 result。

1. 调用 `list_instances`。仅一个实例时可省略 instanceId，多个时必须传列表中的字符串 id。没有实例时可用 `list_models` 选取本地机型并用 `launch` 传入 modelId，或在启动页手动启动。
2. 通过 `get_status` 和 `get_capabilities` 确认暂停状态、架构和地址空间。内存读写使用空间名和绝对地址。`write_memory` 提交 value 或 bytes 二选一，批量写入失败可能已有部分单元生效。`read_code` 和 `write_code` 用字节地址，前者返回 16 位指令字，后者按低字节在前写入。反汇编按机型 unit 寻址。
3. 通过 `list_keys` 查找键码，`press_key` 点按，`keyboard_code` 或 `keyboard_key` 按住及释放。`keyboard_release_all` 仅释放服务插件持有的按键。
4. 调试工具覆盖寄存器、反汇编、执行和访存断点、命中记录、调用栈、调用记录、地址锁、标签、变量、快照、硬件、显示配置及二维码。可用操作受机型和 CPU 状态限制。

`request_screenshot` 返回 MCP 图片内容（LCD 像素 PNG），另附 statusAlpha 指示符透明度。图像不含面板及独立段码，纯段码机型可能看不到读数。`set_recording` 以 start=true 开始，false 结束并写入服务工作目录的 `mcp/`（多帧 APNG，单帧 PNG）。每实例最多缓存 3600 个变化帧或 32 MiB，达到上限后需结束录制取回文件，检查 truncated。

`export_snapshots` 和 `import_snapshots` 也使用服务端 `mcp/`。path 只传文件名，例如 `before-test.snapshot`，使用英文字母、数字、点、下划线或连字符，不以点开头，最长 120 字符。导出不覆盖已有文件，导入上限 128 MiB。

服务重启在原进程中完成，保留启动参数，重新创建监听器、机型列表和插件宿主。确认重启实例时，工作进程退出并重新加载插件，在线机型复用已加载的机型包。两种重启都不会保留临时调试状态。

可在测试服务上运行 `node frontend/test/server-plugins.mjs "目录一" "目录二"`。需设置 EMU_URL、安装 Playwright 并提供两个未运行的不同机型。测试按当前 MCP 配置检查关闭、只读或可写模式，结束时停止测试启动的实例。
