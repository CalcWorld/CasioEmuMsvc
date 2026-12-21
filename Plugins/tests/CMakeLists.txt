cmake_minimum_required(VERSION 3.20)
project(ServerPluginTests LANGUAGES CXX)
enable_testing()

set(EMU_SDK "${CMAKE_CURRENT_SOURCE_DIR}/../sdk" CACHE PATH "Server SDK")
set(src "${CMAKE_CURRENT_SOURCE_DIR}/../../CasioEmuMsvc/src")
add_subdirectory(../template template)
include("${EMU_SDK}/ServerPlugin.cmake")
server_plugin(Probe)
add_executable(plugin_tests tests.cpp "${src}/Server/Plugins.cpp")
target_compile_features(plugin_tests PRIVATE cxx_std_20)
target_include_directories(plugin_tests PRIVATE "${src}")
target_link_libraries(plugin_tests PRIVATE ${CMAKE_DL_LIBS})
foreach(id CpuBadge Probe)
    add_dependencies(plugin_tests ${id})
    set(dest "$<TARGET_FILE_DIR:plugin_tests>/plugins/${id}")
    add_custom_target(stage_${id} ALL DEPENDS ${id}
        COMMAND ${CMAKE_COMMAND} -E make_directory "${dest}"
        COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:${id}>" "${dest}"
        COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_PROPERTY:${id},SOURCE_DIR>/plugin.json" "${dest}")
endforeach()
add_test(NAME server_plugins COMMAND plugin_tests)
