# Standalone plugin template

**English** | [简体中文](README.zh-CN.md)

CpuBadge is an instance plugin. It displays the CPU architecture and register count, demonstrating settings, localization, DivKit, and sampling. All you need is CMake 3.20+, a C++20 compiler, and the SDK directory. Use the same platform and CPU architecture as the host.

## Obtaining the SDK

Developers who already have the SDK can skip this step. After configuring the plugin build in the main repository, export only the headers and CMake functions. This does not build the host executable or install runtime plugins.

```sh
cmake -S Plugins -B build-plugins
cmake --install build-plugins --component ServerPluginSDK --prefix export
```

Copy `export/sdk` and this template directory to any location, separately. The template does not need to link against the emulator library. During development, you can also point `EMU_SDK` directly at `Plugins/sdk` in the full repository.

## Standalone build

Run the following commands from the template directory. Replace the paths with the SDK directory and the directory containing the host executable.

```sh
cmake -S . -B build -DEMU_SDK=/absolute/path/to/sdk -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
cmake --install build --config Release --prefix /path/to/server
```

Refresh the plugin management page in the launcher, open **CPU badge**, enable it, and then launch a model. Open the corresponding tab in the debugger. Restart the target instance after changing settings. On Windows, stop any instance that has loaded the dynamic library before replacing it.

## Developing your own plugin

1. Update the project name and `server_plugin` argument in `CMakeLists.txt`, and the id in `plugin.json`, to match. Keep the ABI at 1. Declare the platforms your plugin actually supports in the platforms array of `plugin.json`. After copying the module into `Plugins/modules/<id>/` in the main repository, it will automatically be included in builds for the corresponding platforms.
2. Declare default settings and localization entries in `plugin.json`. The host validates settings values and reads saved configuration according to the current manifest.
3. Declare the layout and variables in `card.json`. The plugin's open returns a document, while sample returns only variables. The plugin host does not execute external JS.
4. invoke in `plugin.cpp` borrows Host only for the current call. init receives settings values, and shutdown releases resources. Instance wraps CPU, memory, keyboard, and timer calls. Do not retain Host or Instance across calls.

Run the template regression test in the main repository using `frontend/test/plugin-template.mjs`. For more interfaces, see the [main repository's plugin documentation](../README.md).
