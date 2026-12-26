# Android WebView 宿主

Android APK 使用原生 `Game` Activity 与系统 WebView，不再构建 SDL/ImGui 或 SDLActivity。桌面 WebView、ImGui、headless HTTP/WS 入口保持原有行为。要求 Android 7.0（API 24）及以上、支持 AndroidX WebKit 消息监听的系统 WebView；建议更新 Android System WebView。

## 架构和生命周期

```text
Game Activity / WebView
    │ AndroidX WebMessage + JNI（虚拟 HTTPS 本地资源）
    ▼
AppRuntime / Bridge / Catalog（宿主进程）
    │ Binder 只传递控制信息和两个 ParcelFileDescriptor
    ▼
WorkerService :emu_worker（非导出，独立进程）
    │ 已有匿名管道及 MessagePack Worker
    ▼
NativeSession / 原生模拟核心
```

- WebViewAssetLoader 提供 `https://appassets.androidplatform.net/`，仅处理应用内静态资源与原生面板资源。管理接口使用现有 Bridge；实际帧使用 AndroidX ArrayBuffer（二进制 API 不支持或读取失败时走现有 Base64 回退），每个读取请求有独立编号。Vue 组件复用同一 SDK，不需要 HTTP/WS 或 WASM。
- 默认没有监听端口。已安装的 MCP 服务插件默认关闭；只有在插件管理器显式启用且确认生效后才会监听其配置的环回端口。现有插件端口/冲突行为保持一致。
- 启动器和模拟器共用一个 WebView 文档。返回时保留启动器滚动位置和筛选条件，更新实例状态。带版本号的本地机型面板可复用应用内最多 12 MiB 的图片字节缓存，在线机型不经过该缓存。
- 外观支持系统、浅色和深色。启动等待界面和状态栏使用已保存的外观偏好。
- 单个模拟实例，默认返回启动器可继续进入或停止，停止完成后再启动另一机型。调试器内嵌同一页面。后台/失焦释放按键；后台暂停模拟、立即保存持久存储（RAM/PRAM/Flash），恢复时尊重进入后台前的暂停状态。普通停止等待核心正常退出并保存，不把超时当成正常完成。进程被系统强制杀死不保证最后一个尚未完成的写入。
- 视图旋转/渲染进程重建不等同于停止模拟。旧的 `com.tele.u8emulator.Game` component、`model_path` 快捷方式参数以及 `u8emu://online-auth` 授权回跳仍使用原有应用入口；在线授权继续原有 Android HTTPS/设备凭据及 Keystore 实现，不需要额外 callback 端口。
- 生产 APK 的 applicationId、签名配置、外部 app-specific files 目录保持原样。正常覆盖安装不应清除旧 `models`、RAM/Flash/快照或配置；请保留原签名并备份机型。独立 debug 包使用原有 `.debug` 后缀，数据目录与正式版不同。Debug 插件 APK 同样使用独立的发现 action，不会与正式 APK 的同名插件冲突。
- `.package` 导入使用系统 OPEN_DOCUMENT，原生后端从 SAF 文档描述符有界读取一次，并尊重 AssetFileDescriptor 的偏移与长度（非 seekable 文档也可读取）。页面只传选择编号和用户输入的密码，重试不重新读取或传送整包。`.package` 和诊断日志导出由原生端生成，通过 CREATE_DOCUMENT 直接写入；快照、截图和录屏等页面生成的数据仍使用现有分块保存。URI 不需要转为实际路径，也不会交给页面。手机不提供桌面独立窗口/日志目录操作。

## 构建与分发

需要 JDK 21、Node.js 22/npm、Python 3（测试/打包）、Android SDK 35、Build Tools 35.0.1、NDK 27.3.13750724（r27d）和 CMake 4.1.2。Gradle 自动构建 Vite 页面与资源。

```sh
./gradlew :app:assembleRelease :android-plugins:assembleRelease
python3 scripts/package_android.py --sha "$(git rev-parse --short HEAD)" \
  --sdk "$ANDROID_HOME" --host-output app/build/outputs/apk/release \
  --plugin-output android-plugins/build/outputs/apk --output packages
```

主 APK 提供 ARM64、ARMv7 和两种 ABI 的 universal 版本；不内置新版可选插件。打包脚本核对 APK 签名、各 ABI、资源、ELF 及 ZIP 的 16 KiB 对齐。每个支持 Android 的插件是单独的 universal APK。安装插件后重新启动模拟器，在插件管理器中查看/设置。原 ImGui 插件 APK 的 `fPluginLoad` ABI 与新版不兼容，但不会删除原 APK 或用户数据。

## 验证

`scripts/android_webview_test.sh` 在具有 KVM 的全新 Android 35 x86_64 模拟器上构建、安装 Debug 宿主、所有声明支持 Android 的插件和 instrumentation APK。这个测试 ABI 不进入生产 APK。测试使用生成的合成模型、真实 Activity/WebView、真实二进制 IPC、LCD/按键、DivKit、MCP 监听启停、后台存档和跨机型 Worker 重建。物理 ARM64/ARMv7 真机仍需检查升级、快捷方式、外部浏览器真实授权、系统文档提供者、录屏、多点触控、输入法和各厂商 WebView/后台行为；实际运行不能由静态 APK 检查替代。
