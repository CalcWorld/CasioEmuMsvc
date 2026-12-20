cmake_minimum_required(VERSION 3.20)
project(CasioPlugins LANGUAGES C CXX)

# Release builds use the same static runtime as the Windows executable.
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

add_subdirectory(../ServerPlugins server)
if(WIN32)
    add_subdirectory(../McpPlugin desktop-mcp)
endif()
