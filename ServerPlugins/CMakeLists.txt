cmake_minimum_required(VERSION 3.20)
project(CasioServerPlugins LANGUAGES C CXX)

include(../Plugins/sdk/ServerPlugin.cmake)

install(FILES ../Plugins/sdk/Plugin.h ../Plugins/sdk/Plugin.hpp ../Plugins/sdk/Instance.hpp
    ../Plugins/sdk/ServerPlugin.cmake ../CasioEmuMsvc/third_party/nlohmann/json.hpp
    DESTINATION sdk COMPONENT ServerPluginSDK EXCLUDE_FROM_ALL)

# Per-plugin manifests opt into Android; desktop CMake keeps all existing targets.
# New plugin directories with a manifest and CMakeLists are discovered automatically.
file(GLOB plugin_dirs RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}" CONFIGURE_DEPENDS "*")
foreach(plugin IN LISTS plugin_dirs)
    if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${plugin}/plugin.json" OR
       NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${plugin}/CMakeLists.txt")
        continue()
    endif()
    if(ANDROID)
        if(DEFINED CASIOEMU_ANDROID_PLUGIN AND NOT CASIOEMU_ANDROID_PLUGIN STREQUAL plugin)
            continue()
        endif()
        file(READ "${CMAKE_CURRENT_SOURCE_DIR}/${plugin}/plugin.json" manifest)
        string(JSON supported ERROR_VARIABLE error GET "${manifest}" android)
        if(error OR NOT supported)
            continue()
        endif()
    endif()
    add_subdirectory("${plugin}")
endforeach()
