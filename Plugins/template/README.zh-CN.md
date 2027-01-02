# 独立插件模板

[English](README.md) | **简体中文**

CpuBadge 是实例插件。它显示 CPU 架构和寄存器数量，演示设置、本地化、DivKit 和采样。只需要 CMake 3.20+、C++20 编译器和 SDK 目录。请使用和宿主相同的平台及 CPU 架构。

## 获取 SDK

已拿到 SDK 的开发者可以跳过这一步。在主仓库配置好插件构建后单独导出头文件和 CMake 函数。此操作不编译主程序，也不安装运行时插件。

```sh
cmake -S Plugins -B build-plugins
cmake --install build-plugins --component ServerPluginSDK --prefix export
```

将 export/sdk 和本模板目录分别复制到任意位置。模板不需要链接模拟器库。开发时也可直接把 EMU_SDK 指向完整仓库的 Plugins/sdk。

## 独立构建

在模板目录内执行以下命令。把路径换成 SDK 和宿主可执行文件所在目录。

```sh
cmake -S . -B build -DEMU_SDK=/absolute/path/to/sdk -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
cmake --install build --config Release --prefix /path/to/server
```

在首页插件管理中刷新，打开 CPU 信息并启用，再启动机型。在调试器中打开对应标签页。修改设置后重启目标实例。Windows 替换动态库前需先停止加载它的实例。

## 开发自己的插件

1. 同步修改 CMakeLists.txt 的项目名、server_plugin 参数和 plugin.json 的 id。保持 ABI 为 1。在 plugin.json 的 platforms 数组声明实际支持的平台；复制到主仓库 Plugins/modules/<id>/ 后会自动参与对应平台的构建。
2. 在 plugin.json 声明默认设置和语言词条。宿主按当前清单校验设置值并读取已保存的配置。
3. 在 card.json 声明布局及变量。插件的 open 返回文档，sample 只返回变量。插件宿主不执行外部 JS。
4. plugin.cpp 的 invoke 只在当前调用中借用 Host。init 接收设置值，shutdown 负责释放资源。Instance 包装了 CPU、内存、按键和定时调用。不要将 Host 或 Instance 保存到下次调用。

回归模板可在主仓库使用 frontend/test/plugin-template.mjs。更多接口见[主仓库插件文档](../README.zh-CN.md)。
