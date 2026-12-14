# HTML 调试器功能对照与迁移计划

本文记录源码盘点结果和待验收项。以常规原生桌面构建为基准，入口见 [CreateDebuggerGuiWindows](../CasioEmuMsvc/src/Gui/Ui.cpp#L303) 和 [GetEditors](../CasioEmuMsvc/src/Gui/Editors.cpp#L177)。表中为各机型的并集，注册窗口不代表当前机型具备窗口内的全部能力。

阶段 0–4 已接入监视、代码、断点、标签、地址、动态内存、变量、位图、函数调用、文件、硬件、快照和二维码页；Rop 与 Rop Compiler 已完成 HTML 接入及编译、注入执行路径验收，保留网页附加的实例页。见 [CpuPanel.vue](../frontend/packages/app/CpuPanel.vue)、[原生调试服务](../CasioEmuMsvc/src/API/DebugSession.hpp) 和 [协议](protocol/native-v1.md)。主题、插件、拖拽停靠及标签拆分仍待实现。

已覆盖 Windows 原生构建、前端构建、WASM 核心构建、按硬件系列的协议测试及浏览器回归。尚未逐条验证全部 ROM 的指令帮助、外设读取副作用、实体触屏和插件运行时兼容性。网页对代码、内存、位图、调用记录和 ePS 跟踪使用虚拟滚动。nX、ePS 和 T4x 均支持运行中编辑内存。桌面仍保留窗口后端，已共享栈帧、返回地址和 ePS 分支目标计算。

## 一、内置窗口对照

下表的 nX 指注册条件中排除 ePS 系列和 T4x 后的机型。实现文件默认位于 [Gui](../CasioEmuMsvc/src/Gui/)。阶段编号见后文。

|原窗口与来源|适用范围|功能与交互验收项|阶段|
|---|---|---|---|
|Watch 监视 · WatchWindow.cpp|全部|保留已有操作。补 CPU 运行模式、寄存器组合值、调用栈、返回地址、符号与栈内存。各架构差异见下文|1–2|
|Code 代码 · CodeViewer.cpp|全部|反汇编、机器码、标签、当前 PC 跟随、选中行、引用跳转、按地址定位、回到 PC、按十六进制或指令搜索、查找下一个、指令帮助、导出。暂停、继续、步入、步过、步出、行首切换执行断点。ePS/T4x 另有自由运行、运行到光标、断点启用、跳过次数及命中计数|1|
|Breakpoints 断点 · MemBreakPoint.cpp|全部|保留 Memory 和 Register 子页。内存读写分别监视，添加、删除、命中暂停或只记录、查看和清空记录。nX 查看命中现场和调用栈。ePS/T4x 支持启用、数据比较、掩码和跳过次数。寄存器条件见下文|2|
|Labels 标签 · LabelViewer.cpp|非 T4x|通用符号与 SFR 分组、搜索、描述、复制地址、跳转。模型缺少 labels.txt 时保留仍可用的数据源|1–2|
|Addrs 地址 · AddressWindow.cpp|非 T4x|添加地址、实时字节值、十六进制编辑、锁定和解锁、跳转。检查锁定时的读写行为，切走页面后锁定仍然有效|2|
|Funcs 调用分析 · CallAnalysis.cpp|全部|开始、停止、清空，调用者和被调者独立过滤，按函数统计次数，展开单次调用查看地址、参数寄存器及当时的栈。区分历史现场和当前栈|3|
|Variables 变量 · VariableWindow.cpp|有变量表的 ES PLUS、ClassWiz、ClassWiz II|按机型变量表解码，显示实部、自动或固定显示虚部，切换原始十六进制和地址列，点击跳转。核对复数模式下 PreAns 和 ClassWiz II 的 Theta。变量表为空时不展示错误数值|3|
|Bitmap 位图 · BitmapViewer.cpp|非 T4x|十六进制及数值地址输入、位宽、像素大小、位偏移、上下键和翻页键浏览，核对末端地址和位序|3|
|Files 文件 · 5800FileSystem.cpp|仅 fx-5800P|目录进入与返回、当前位置、条目名称与计数、悬停看地址、点击文件复制地址。原版范围为浏览|3|
|Hardware 硬件 · HwController.cpp|全部，部分选项限 nX|LCD 截图、独立屏幕、录制启停与帧数、倍率、背景色、CPS 和实际频率或参考速度、ROM 热重载及错误反馈。nX 另有闪烁阈值、亮度、缓冲区选择、PD 位和中断|4|
|Snapshot 快照 · SnapshotWindow.cpp|常规原生构建|树形分支、标签、时间、预览、保存根或子节点、加载、删除子树及确认、右键操作、单节点/子树/全量导出、导入、持久化恢复、错误提示|4|
|QR Code 二维码 · QrCodeWindow.cpp|nX 原生|活动和完成状态、版本、长度、REAL ROM 进度、内容和历史展开、复制、打开链接|4|
|Theme 主题 · Theme.cpp|全部，按平台细分|明暗、低性能模式、振动开关、缩放、语言及更新、背景、资源文件选择、自动取色与种子色、高级样式、保存。记录 Discord RPC 等宿主集成的可用性|5|
|Plugin Manager 插件管理 · PluginLogWindow.cpp|常规原生构建|Loaded Plugins 显示 ID、名称、版本、作者和描述。Loader Log 区分级别、复制和清空。插件自行创建的窗口单独登记|5|
|Rop · Injector.cpp|有输入区的 nX|X "an" 输入、十六进制多条目注入、输入区编辑、自定义配置文本加载与按名称应用。核心校验地址和数据范围，网页用订阅回读输入区|5|
|Rop Compiler · [RopCompilerUI.cpp](../CasioEmuMsvc/src/Rop/RopCompilerUI.cpp)|有输入区的 nX|HTML 与 ImGui 共用 `lc::Compiler` 和 [DatabaseParser](../CasioEmuMsvc/src/Rop/DatabaseParser.h)，默认基址、`home/org`、数据库解析、输出字节和 MMU 注入路径一致。HTML 支持源码编辑、F5/Ctrl+Enter 编译、结构化诊断、数据库文件/文本加载、重载、卸载、十六进制编辑器、复制和结果注入|5|

TEST_BUILD 不注册 Snapshot、Plugin Manager 和 Rop Compiler。CASIOEMU_CORE_WEB 另有编译条件。HTML 连接原生服务时，以所连实例实际公布的功能为准。

## 二、机型差异与动态内存页

|系列|监视和断点差异|内存页|
|---|---|---|
|nX-U8 / U16|区分暂停与 Run、Halt、Stop 等硬件状态。核对 R0–R15、寄存器对、PC/CSR、LR/LCSR、栈帧参数及 LR 失效标记。寄存器断点针对 SP|Rom、Ram、All。fx-5800P 增加 PRam 和 Flash|
|ePS|核对 ACC、STATUS、BSR、FSR 与 INDF 间接值、LCDAR、STKPTR、指令和周期计数。跟踪可启停、调容量、清空，记录含 PC、指令、下一 PC、A 和 STATUS。寄存器断点针对 5 位 STKPTR|Rom、有数据时的 Flash、Ram、Regs、VRam。按原版解包显示，区分代码字地址和字节偏移|
|T4x|字地址 PC、SP、64 个半字节寄存器、指令和周期计数、HALT、待处理中断、停止原因、CALL/IRQ 栈。无 Register 断点子页|Registers、WRAM 按半字节，DRAM、ROM 按字节。显示基址分别为 0、0x100、0x1000、0。网页和 ImGui 内存编辑器均可运行中写入，ROM 执行断点在 Code 设置|

- [十六进制编辑器](../CasioEmuMsvc/src/Gui/hex.hpp)逐项核对地址定位、方向键、连续录入、列数、ASCII、HexII、零值淡化、大小写、数据类型、大小端和数值预览。保留分段标签、SP/输入区/写入高亮及可用区域的右键读写监视。
- nX/ePS 栈内存查看范围为 64–2048。寄存器断点保留禁用、等于、不等于、大于、小于、大于等于、小于等于。避免把 SP 条件误呈现为任意寄存器条件。
- 地址跳转携带实例、空间、单位和位置。相同数值可能同时指向代码和数据。沿用原版默认跳转和右键选择代码或内存，目标页自动聚焦、滚动并高亮。返回原页恢复筛选、选中项和滚动位置。

## 三、交互与工程约束

- 默认单排标签，空间不足时可滚动并通过菜单直达任意页。内存空间各自保留标签和浏览位置。保留独立窗口、内嵌浮窗、缩放和收起。桌面可按需拆分并排查看代码、监视和内存，窄屏保留单页切换和窗口选择。运行状态、PC 和断点数就近放在相关页，无常驻大标题和控制区。
- 数值点击原位编辑，回车或失焦提交，Esc 取消。刷新不能覆盖草稿，跨页和双窗口切换不能重复提交。右键功能提供触屏菜单入口。提示放在悬停、焦点或错误反馈中。九种语言沿用仓库资源。
- Code 聚焦时核对 F5、F10、F11、Shift+F11、Ctrl+G、Ctrl+F、F3、Esc。截图和录制核对 F12、Ctrl+F12。检查模拟器 F11 诊断、Ctrl+F11 复位与其他编辑器快捷键冲突。按焦点分发，浏览器保留的快捷键提供按钮和可替代按键。
- 复用 [IDebugger](../CasioEmuMsvc/src/Plugin/PluginApi.h#L142) 和 [DebuggerTypes](../CasioEmuMsvc/src/Plugin/DebuggerTypes.h) 的语义。部分[插件实现](../CasioEmuMsvc/src/Plugin/PluginApi_Impl.cpp)直接引用 code_viewer、membp 等窗口对象。按阶段将相关逻辑移入实例级服务，桌面、插件和原生服务共享，保留插件兼容性。无界面运行不创建 ImGui 窗口。
- [现有协议](protocol/native-v1.md)已支持能力查询、调试工具和订阅，普通客户端命令限 128 字节，快照标签和文件分块另计，每连接最多 32 个未完成请求。小操作沿用请求应答，大范围读取分页。快照由核心端保存与恢复。协议、独立 TypeScript SDK 和测试同步更新。
- 原生端负责断点、锁定和记录。网页只订阅可见数据，隐藏页停止刷新，切页不停止记录。断点命中要保留现场，不能依赖 250 ms 轮询。内存查看须验证不会误触读断点或改变外设状态。复位、加载快照、改写代码或重载 ROM 后使相关缓存失效。断线重连恢复状态，不重放写入或单步。

硬件、快照和二维码的服务接口见 [DeviceTools.hpp](../CasioEmuMsvc/src/API/DeviceTools.hpp)。[协议回归](../frontend/test/devices.mjs)覆盖机型专属控制、存档和重启，[多客户端测试](../frontend/test/device-sync.mjs)覆盖实例隔离、LCD 显存恢复和分块传输，[浏览器测试](../frontend/test/devices-ui.mjs)覆盖截图、独立屏幕、录像、快照树和二维码分段采集。二维码使用写入 FY528R 副本的两段已知数据验证。录像帧数按浏览器提交给录制流的画面计数。

## 四、分阶段交付与验收

|阶段|交付内容|通过条件|
|---|---|---|
|0 基线|按机型记录原版入口、操作和样例结果，建立能力表、页签注册、地址导航和停止通知。先验证无界面可取得反汇编和命中事件|同一机型两实例隔离，同一实例两个窗口同步。旧客户端和桌面仍可使用|
|1 执行调试|Watch、Code、Labels 的代码跳转、执行断点|从符号定位代码，设断点后继续，命中时核对 PC、寄存器和调用栈，步入、步过、步出后恢复运行。验证搜索和导出|
|2 内存调试|所有动态内存页、栈内存、Breakpoints、Addrs 和数据地址跳转|从内存右键监视写入，命中后回到指令与现场，再修改、锁定、解锁并复核结果。验证不暂停只记录、跨页持续生效和地址边界|
|3 数据分析|Funcs、Variables、Bitmap、Files|调用统计可追溯到单次现场，变量地址能对照原始字节，位图逐像素比对，5800P 目录和地址与原版一致|
|4 设备与存档|Hardware、Snapshot、QR Code|快照分支导出再导入可恢复 CPU、内存和 LCD。验证双实例存档隔离、截图状态栏、录制帧数、热重载后反汇编刷新、二维码历史|
|5 扩展与收尾|主题、插件、机型专用工具、并排布局及全量回归|逐项标记通过、平台等效、机型不适用或仍缺失，附验证记录。仅有入口、空数据或无效果按钮均不算通过|

每阶段用相同 ROM、初始状态和按键序列对照原版，在相同停止点比较结果。至少覆盖 fx-991CN X (VerF)、fx-82ES PLUS A、ClassWiz II、fx-5800P、SOLAR II、TI MathPrint、ePS 有无 Flash 和 T4x。另测 REAL/EMU、窄屏触控、独立窗口、内嵌窗口、慢连接、断线和大列表。分别执行原生与前端构建、协议及浏览器联调，回归桌面、插件和现有 WASM 构建。

插件直接绘制的 ImGui 窗口、宿主系统集成和浏览器保留键需要单独验证。先登记可用替代交互及剩余差异，再判定覆盖程度。
