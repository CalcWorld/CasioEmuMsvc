server_plugin(DiscordRPC)

# The host schedules IPC on the service timer. No second RPC thread or
# separately installed library is needed.
set(BUILD_SHARED_LIBS OFF)
set(ENABLE_IO_THREAD OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
include(../../DiscordRpc.cmake)
# The pinned library uses lock_guard even when its I/O thread (and the
# conditional include of <mutex>) is disabled.
set_property(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../../../discord-rpc/src/discord_rpc.cpp"
    TARGET_DIRECTORY discord-rpc APPEND PROPERTY COMPILE_OPTIONS "$<IF:$<CXX_COMPILER_ID:MSVC>,/FImutex,-includemutex>")
target_include_directories(DiscordRPC PRIVATE ../../../discord-rpc/include)
target_link_libraries(DiscordRPC PRIVATE discord-rpc)
