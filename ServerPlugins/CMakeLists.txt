cmake_minimum_required(VERSION 3.20)
project(CasioServerPlugins LANGUAGES C CXX)

include(../Plugins/sdk/ServerPlugin.cmake)

install(FILES ../Plugins/sdk/Plugin.h ../Plugins/sdk/Plugin.hpp ../Plugins/sdk/Instance.hpp
    ../Plugins/sdk/ServerPlugin.cmake ../CasioEmuMsvc/third_party/nlohmann/json.hpp
    DESTINATION sdk COMPONENT ServerPluginSDK EXCLUDE_FROM_ALL)

add_subdirectory(ExamplePlugin)
add_subdirectory(MCP)
add_subdirectory(PythonPlugin)
