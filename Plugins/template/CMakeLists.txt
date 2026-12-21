cmake_minimum_required(VERSION 3.20)
project(CpuBadge LANGUAGES CXX)

set(EMU_SDK "" CACHE PATH "Directory containing ServerPlugin.cmake")
include("${EMU_SDK}/ServerPlugin.cmake")
server_plugin(CpuBadge)
