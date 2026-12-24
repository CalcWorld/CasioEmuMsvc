# Android WebView 接入评估

本文为设计建议。当前 APK 仍从 [Game.java](../app/src/main/java/com/tele/u8emulator/Game.java) 进入 SDLActivity 和 ImGui。首版建议采用单 Activity、单 WebView、单个本机模拟实例，先验证离线机型和内嵌调试器。保留当前 Android 构建作为回归基线。

## 先解决实例生命周期

桌面 [AppRuntime](../CasioEmuMsvc/src/Server/AppRuntime.cpp) 持有机型目录、实例管理、插件监听和路由。[CoreProcess.hpp](../CasioEmuMsvc/src/Server/CoreProcess.hpp) 在 POSIX 平台通过 `posix_spawnp` 再启动一次可执行文件。Android 构建输出原生共享库，顶层 CMake 也明确关闭了 `CASIOEMU_WITH_NATIVE_SERVER`。直接打开这个开关不能得到可用的 Android 宿主。

建议先在原生层跑通以下链路。

1. 从 [Worker.cpp](../CasioEmuMsvc/src/Server/Worker.cpp) 抽出接收命令、推进模拟、采集 LCD、发布订阅的公共循环。桌面继续用管道适配，Android 在专用线程持有 [NativeSession](../CasioEmuMsvc/src/API/NativeSession.hpp)。启动、停止、切换机型串行处理。JNI 和 UI 线程只投递请求，不能直接读写模拟器。
2. 优先复用模型库、命令类型、MessagePack 帧和调试协议。把启动进程、网络监听和插件加载留在桌面适配层。先让 Android 编译最小会话目标，核对 CMake 源文件、链接依赖及 SDL 引用，再决定哪些管理路由可以原样复用。
3. 单进程内先停止旧会话、唤醒并退出工作线程、释放设备、保存 RAM，再创建下一台。用实例代号丢弃旧回调。重点检查 [RuntimeState](../CasioEmuMsvc/src/Core/RuntimeState.cpp) 的全局指针、按键、LCD 历史、调试回调和计时基准。桌面子进程退出时由系统清理的状态，在同一进程重开机型时必须显式复位。

**首个验收条件**是在同一 Android 进程内重复执行 A → B → A，验证首帧、按键、暂停、单步、RAM 回读和线程回收。若无法可靠重建，优先评估应用私有进程中的绑定服务承载单个核心。暂不支持同进程多实例。

## 页面与 IPC

- Gradle 复用现有 Vite 构建，把产物加入生成的 assets。用 [WebViewAssetLoader](https://developer.android.com/reference/androidx/webkit/WebViewAssetLoader) 提供稳定的本地 HTTPS 来源，确保根路径、深链接、动态模块、机型面板和字体都能加载。APK 不开本地 HTTP/WS 端口。
- 在 [transport.ts](../frontend/packages/sdk/transport.ts) 接入 [AndroidX WebKit 消息桥](https://developer.android.com/reference/androidx/webkit/WebViewCompat)。限定应用资源来源和主框架，外部链接交给系统浏览器。按安装的 WebView 能力检查消息监听及二进制支持。优先 ArrayBuffer，缺少二进制支持时复用已有分块传输。保持请求编号、逐包确认和慢消费者只保留最新 LCD 帧。渲染进程重建后注销旧通道并重新获取完整首帧。
- [host.ts](../frontend/packages/app/host.ts) 当前通过原生桥判断是否拥有桌面窗口。把传输方式与弹窗能力分开。Android 用同页导航复用启动器、Device 和调试面板。检查启动回执、独立 LCD、调试器、登录、关闭、导出等所有依赖 `window.open`、`opener` 和 `window.close` 的入口。不可用的独立窗口操作应收起或改成内嵌视图。
- 返回键依次处理弹窗、调试面板、模拟器和启动器。返回列表默认保留实例，切换机型前明确提示停止旧实例。旋转、进入后台和渲染进程异常不等同于主动关闭。失焦释放按键并静音，后台暂停并保存，恢复时保留用户此前主动暂停的状态，避免补跑后台时间。

## Android 现有能力

| 项目 | 接入前需要处理 |
|---|---|
| 机型和存档 | 沿用现有应用外部文件目录。显式传入目录，核对 models、roms.db、RAM、Flash、快照和 config。验证覆盖安装能看到原有数据。 |
| 文件和分享 | 将文件选择、成对取消回调、导入密码、下载、截图和录屏接到系统文档选择器或 MediaStore。按流处理 content URI，不能把它当作本地路径。 |
| 登录和更新 | [OnlineModelClient.cpp](../CasioEmuMsvc/src/StartupUi/OnlineModelClient.cpp) 通过 SDL 获取 Activity 和 JNI 环境。先把 Game 中的网络、身份及令牌存储提取成可复用的 Android 服务，再接外部浏览器授权和回跳。 |
| 其他入口 | 保留震动、桌面机型快捷方式、外部打开文件和现有 singleTask 重入。核查旧插件资产与新插件管理器差异，首版隐藏没有宿主能力的入口。 |
| 设置 | 语言、主题等继续使用前端偏好。LCD 拖影和帧率由原生会话管理，Android 默认关闭拖影。切换到 WebView 后需单独评估帧率与耗电。 |

## 验证顺序

先做无页面的会话重建测试，再打通一个真实本地机型的开机、按键、LCD 和内嵌调试，之后验证文件、登录及旧数据兼容。保留 ARMv7、ARM64 构建，使用实际设备验证多点触控、输入法、窄屏、旋转、返回手势、后台恢复和 WebView 渲染进程重建。最终切换默认入口前，覆盖无网络启动和已有用户升级路径。
