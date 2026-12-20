cmake_minimum_required(VERSION 3.20)
project(CasioServerPlugins LANGUAGES C CXX)

function(server_plugin id)
    add_library(${id} MODULE "${CMAKE_CURRENT_SOURCE_DIR}/plugin.cpp")
    target_compile_features(${id} PRIVATE cxx_std_20)
    target_include_directories(${id} PRIVATE
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../Plugins/sdk"
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../CasioEmuMsvc/third_party/nlohmann")
    if(MSVC)
        target_compile_options(${id} PRIVATE /utf-8)
    endif()
    set_target_properties(${id} PROPERTIES PREFIX "")
    set(manifest "${CMAKE_CURRENT_SOURCE_DIR}/plugin.json")
    install(TARGETS ${id} LIBRARY DESTINATION plugins/${id} COMPONENT ${id})
    install(FILES "${manifest}" DESTINATION plugins/${id} COMPONENT ${id})
endfunction()

add_subdirectory(ExamplePlugin)
add_subdirectory(MCP)
