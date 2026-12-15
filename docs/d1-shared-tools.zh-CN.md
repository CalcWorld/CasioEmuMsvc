# D1：桌面和原生网页共用的调试工具

D1 保留原有 ImGui 窗口、插件 v2 接口、网页协议和 WASM 入口。窗口不创建另一台模拟器，也不发送网页用的 JSON 命令；它们和原生服务分别调用同一份工具逻辑。模拟器的 CPU、周期调度、按键和 LCD 路径仍由原有核心推进。

| 功能 | 共用逻辑 | 留在前端 |
| --- | --- | --- |
| CPU、代码、栈、断点、地址锁和调用记录 | 寄存器写入规则；按架构解释程序地址及字/字节；断点计数、调试停止、锁和调用历史；ROM 更新时使缓存失效 | 表格、滚动、着色、快捷键、显示和导出格式 |
| RAM、ROM、位图、机型内存区域 | 使用绝对地址观察，不走来宾 CPU 的 DSR 和总线钩子；显式编辑走单独路径；共享机型内存尺寸与 ePS 字节序投影 | 十六进制编辑器、写入高亮和位图绘制 |
| Hardware Controller | 原始 Hz、指数换算、亮度范围、缓冲、PD、调试 IRQ 向量和 ROM 重新加载 | 滑杆、提示与截图/录制/投屏触发按钮 |
| Variables、5800P、QR、TI/ePS | 共用变量定位和格式、5800P 目录解析、QR 状态读取、TI/ePS 调试能力和 trace；仅 CW/CW II 声明 QR 捕获支持 | 预览、选项、链接/复制和专用呈现；Injector/ROP 原有路径不在此轮改动 |
| Snapshot | 每实例共用一棵持久树；共享兼容格式、导入 ID 重映射、恢复和失效通知 | 预览渲染、标签输入、文件选择和网络分片 |
| 生命周期 | 事件、调试会话、快照、调用记录和反汇编状态归属于模拟器，不归窗格或浏览器标签页 | 配色、窗口布局和编辑器高亮；部分旧设备状态仍以进程为边界 |

原生服务仍按机型运行独立 worker；本轮不主张单进程中所有设备状态已隔离。旧插件的 ePS 字节写入顺序保持为低字节优先；ImGui/原生网页内存编辑器显示高字节优先。两个方向不混用。

## 可复验检查

用 Linux Ninja Release 构建时加 `-DCMAKE_EXPORT_COMPILE_COMMANDS=ON`。以下测试会生成临时机型数据，不读取用户 ROM：

```sh
python3 -B CasioEmuMsvc/tests/desktop_render_smoke.py BUILD
python3 -B CasioEmuMsvc/tests/d1_local_regression.py BUILD
python3 -B CasioEmuMsvc/tests/native_server_smoke.py SERVER_BUILD/CasioEmuMsvc/CasioEmuMsvc --server-only --webroot frontend/dist
python3 -B CasioEmuMsvc/tests/d1_native_regression.py SERVER_BUILD/CasioEmuMsvc/CasioEmuMsvc
```

第一项从原应用入口验证皮肤和 ImGui 实际绘制、按键下/上及退出；第二项给现有 Code 窗口提交真实 ImGui F11 事件，检查 PC 前进、断点跨复位/重载、无副作用 UART 观察、5800P 目录边界及快照往返；第三项验证 SDL/ImGui 不参与的原生服务与前端协议。Linux 验证不替代 Windows DLL 插件、Android 触摸、各机型实机 ROM 或 WASM 浏览器交互回归。
