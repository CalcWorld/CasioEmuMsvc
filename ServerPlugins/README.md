# 原生服务插件 v1

使用 HTTP/WS 服务的原生构建会生成两个独立动态库，放在可执行文件旁的 `plugins/<id>/`。ImGui 的旧插件和服务插件分别加载，二者 ABI 不通用。服务插件与宿主进程拥有相同权限，只安装信任的本地库。

## 安装和设置

也可以单独构建本目录，安装前缀指向可执行文件所在目录。

```sh
cmake -S ServerPlugins -B build-plugins
cmake --build build-plugins --config Release
cmake --install build-plugins --config Release --prefix /path/to/server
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

只需 [Plugin.h](sdk/Plugin.h) 的 C ABI。导出 `casio_plugin_v1`，宿主串行调用同一模块，参数和结果均为 UTF-8 JSON。插件保有结果内存直到下次调用。调用期间可以同步调用宿主 request，返回对象包含 result 或 error。不要保留宿主指针、跨 ABI 抛出异常或在实例回调中等待外部 I/O。[Plugin.hpp](sdk/Plugin.hpp) 是可选的 C++ 包装，使用仓库的 json.hpp。

- `init` 收到设置对象，返回可选的 `{"tab":{"title":"name"}}`。正常卸载时调用 `shutdown`。
- 实例插件可以请求 `cpu` 获取 architecture、paused 和 registers（每行依次为名称、值、掩码）。调试器显示标签时发 `action`，内容为 `{"action":"open","values":{}}`。插件返回控件数组。text 使用 text 字段，select 使用 key、options、value、action，button 使用 label、action。用户交互后发送对应 action 和当前 values，使用返回的新数组替换视图。客户端只渲染声明，不执行插件脚本。
- 服务插件可声明单段 endpoint，接受本机直连的 HTTP POST。宿主以 `post` 传入原始请求体字符串，限制 64 KiB，插件返回 status 和可选 JSON body。宿主提供 instances、models、launch（modelId）、stop（instanceId）、debug（instanceId 和 command）。command 沿用[调试协议](../docs/protocol/native-v1.md)，通过工作进程管道获取定向响应。

## MCP

在启动页启用 MCP，然后确认重启服务。使用 Streamable HTTP 地址 `http://127.0.0.1:8796/mcp` ，端口跟随服务。仅允许回环直连。支持无会话 JSON 响应、initialize、通知、ping、tools/list、tools/call。不提供 SSE 流、resources 或 prompts。

先用 list_instances 获取字符串 instanceId，再调用 get_status、list_registers、read_register、get_capabilities、read_memory、disassemble、list_breakpoints、get_backtrace、list_variables。空间名和绝对地址范围以 get_capabilities 为准。list_models 返回本地目录中的机型。

取消只读并重启后增加 launch、stop、pause、resume、reset、step_into、step_over、step_out、write_register、write_memory（单个单元）、add_execution_breakpoint、remove_execution_breakpoint。操作能力取决于机型和暂停状态。工具及参数以 tools/list 为准。

服务重启在原进程中完成，保留启动参数，重新创建监听器、机型列表和插件宿主。确认重启实例时，工作进程退出并重新加载插件，在线机型复用已加载的机型包。两种重启都不会保留临时调试状态。

可在测试服务上运行 `node frontend/test/server-plugins.mjs "目录一" "目录二"`。需设置 EMU_URL、安装 Playwright 并提供两个未运行的不同机型。测试按当前 MCP 配置检查关闭、只读或可写模式，结束时停止测试启动的实例。
