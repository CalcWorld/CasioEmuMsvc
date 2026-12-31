cmake_minimum_required(VERSION 3.20)
project(ServerPluginTests LANGUAGES CXX)
enable_testing()

set(EMU_SDK "${CMAKE_CURRENT_SOURCE_DIR}/../sdk" CACHE PATH "Server SDK")
set(src "${CMAKE_CURRENT_SOURCE_DIR}/../../CasioEmuMsvc/src")
add_subdirectory(../template template)
include("${EMU_SDK}/ServerPlugin.cmake")
server_plugin(Probe)
# The standalone SDK test exercises the real plugin host, including its
# diagnostic calls. Link the same native logger implementation as the app.
set(spdlog_include "${CMAKE_CURRENT_SOURCE_DIR}/../../CasioEmuMsvc/third_party/spdlog/include")
if(NOT EXISTS "${spdlog_include}/spdlog/spdlog.h")
    message(FATAL_ERROR "Missing spdlog. Run git submodule update --init --recursive.")
endif()
find_package(Threads REQUIRED)
add_executable(plugin_tests tests.cpp "${src}/Server/Plugins.cpp" "${src}/Platform/Diagnostics.cpp")
target_compile_features(plugin_tests PRIVATE cxx_std_20)
target_include_directories(plugin_tests PRIVATE "${src}" "${spdlog_include}")
target_link_libraries(plugin_tests PRIVATE ${CMAKE_DL_LIBS} Threads::Threads)
if(MSVC)
    # Match CasioEmuNativeCore when compiling the same Diagnostics.cpp.
    # spdlog's bundled fmt requires a UTF-8 execution character set.
    target_compile_options(plugin_tests PRIVATE /utf-8 /Zm200 /bigobj)
    target_compile_definitions(plugin_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
if(WIN32)
    target_link_libraries(plugin_tests PRIVATE shell32 ole32)
endif()
foreach(id CpuBadge Probe)
    add_dependencies(plugin_tests ${id})
    set(dest "$<TARGET_FILE_DIR:plugin_tests>/plugins/${id}")
    add_custom_target(stage_${id} ALL DEPENDS ${id}
        COMMAND ${CMAKE_COMMAND} -E make_directory "${dest}"
        COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:${id}>" "${dest}"
        COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_PROPERTY:${id},SOURCE_DIR>/plugin.json" "${dest}")
endforeach()
add_test(NAME server_plugins COMMAND plugin_tests)

# Test the actual ABI entry point without touching a developer's Discord IPC.
add_executable(discord_presence_tests discord_presence.cpp ../modules/DiscordRPC/plugin.cpp)
target_compile_features(discord_presence_tests PRIVATE cxx_std_20)
target_include_directories(discord_presence_tests PRIVATE "${EMU_SDK}"
    "${src}/../third_party/nlohmann" ../../discord-rpc/include)
target_compile_definitions(discord_presence_tests PRIVATE DISCORD_DISABLE_IO_THREAD)
if(MSVC)
    target_compile_options(discord_presence_tests PRIVATE /utf-8)
endif()
add_test(NAME discord_presence COMMAND discord_presence_tests
    "${CMAKE_CURRENT_SOURCE_DIR}/../modules/DiscordRPC/plugin.json")


# Exercise the actual module discovery CMake entry point in a private fixture,
# including manifest edits and newly added modules in an existing build tree.
if(CMAKE_SYSTEM_NAME MATCHES "^(Windows|Linux|Darwin)$")
    add_test(NAME plugin_platform_discovery
        COMMAND "${CMAKE_COMMAND}"
            "-DPLUGIN_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/.."
            "-DTEST_ROOT=${CMAKE_CURRENT_BINARY_DIR}"
            "-DTEST_PLATFORM=${CMAKE_SYSTEM_NAME}"
            "-DTEST_GENERATOR=${CMAKE_GENERATOR}"
            "-DTEST_GENERATOR_PLATFORM=${CMAKE_GENERATOR_PLATFORM}"
            "-DTEST_GENERATOR_TOOLSET=${CMAKE_GENERATOR_TOOLSET}"
            "-DTEST_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
            "-DTEST_MAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}"
            "-DTEST_OSX_ARCHITECTURES=${CMAKE_OSX_ARCHITECTURES}"
            "-DTEST_CONFIG=$<CONFIG>"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/platform_discovery.cmake")
endif()
