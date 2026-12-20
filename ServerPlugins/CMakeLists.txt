cmake_minimum_required(VERSION 3.20)
project(CasioServerPlugins LANGUAGES CXX)

function(server_plugin id)
    add_library(${id} MODULE ${id}/plugin.cpp)
    target_compile_features(${id} PRIVATE cxx_std_20)
    target_include_directories(${id} PRIVATE sdk ../McpPlugin)
    if(MSVC)
        target_compile_options(${id} PRIVATE /utf-8)
    endif()
    set_target_properties(${id} PROPERTIES PREFIX "")
    set(manifest "${CMAKE_CURRENT_SOURCE_DIR}/${id}/plugin.json")
    if(TARGET CasioEmuMsvc)
        set(dir "$<TARGET_FILE_DIR:CasioEmuMsvc>/plugins/${id}")
        add_custom_target(stage_${id}
            COMMAND ${CMAKE_COMMAND} -E make_directory "${dir}"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:${id}>" "${manifest}" "${dir}"
            DEPENDS ${id} VERBATIM)
        add_dependencies(CasioEmuMsvc stage_${id})
    endif()
    install(TARGETS ${id} LIBRARY DESTINATION plugins/${id})
    install(FILES "${manifest}" DESTINATION plugins/${id})
endfunction()

server_plugin(ExamplePlugin)
server_plugin(MCP)
