cmake_minimum_required(VERSION 3.20)

project(CasioEmuMsvcMcpPlugin LANGUAGES CXX)

add_library(CasioEmuMsvcMcpPlugin SHARED
    dllmain.cpp
    pch.cpp
)

set_target_properties(CasioEmuMsvcMcpPlugin PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED YES
    PREFIX ""
    OUTPUT_NAME "CasioEmuMsvc.Plugin.McpPlugin"
)

target_compile_definitions(CasioEmuMsvcMcpPlugin PRIVATE
    CASIOEMU_PLUGIN_API
    CASIOEMU_HEADLESS_PLUGIN
    _CRT_SECURE_NO_WARNINGS
)

target_compile_options(CasioEmuMsvcMcpPlugin PRIVATE /utf-8 /bigobj)

target_include_directories(CasioEmuMsvcMcpPlugin PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../CasioEmuMsvc/src
    ${CMAKE_CURRENT_SOURCE_DIR}/../CasioEmuMsvc/src/Gui/imgui
    ${CMAKE_CURRENT_SOURCE_DIR}/../CasioEmuMsvc/src/Plugin
)

target_link_libraries(CasioEmuMsvcMcpPlugin PRIVATE ws2_32)

install(TARGETS CasioEmuMsvcMcpPlugin RUNTIME DESTINATION . COMPONENT DesktopMCP)
if(MSVC)
    target_compile_options(CasioEmuMsvcMcpPlugin PRIVATE "$<$<CONFIG:Release>:/Zi>")
    target_link_options(CasioEmuMsvcMcpPlugin PRIVATE "$<$<CONFIG:Release>:/DEBUG;/OPT:REF;/OPT:ICF>")
    install(FILES "$<TARGET_PDB_FILE:CasioEmuMsvcMcpPlugin>" DESTINATION . COMPONENT DesktopMCP OPTIONAL)
endif()
