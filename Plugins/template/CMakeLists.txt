cmake_minimum_required(VERSION 3.20)
project(CpuBadge LANGUAGES CXX)

if(NOT COMMAND server_plugin)
    set(EMU_SDK "" CACHE PATH "Directory containing ServerPlugin.cmake")
    include("${EMU_SDK}/ServerPlugin.cmake")
endif()
server_plugin(CpuBadge)
