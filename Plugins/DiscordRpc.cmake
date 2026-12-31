set(BUILD_EXAMPLES OFF)
add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/../discord-rpc" "${CMAKE_CURRENT_BINARY_DIR}/discord-rpc" EXCLUDE_FROM_ALL)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    # The executable's regular link cannot consume the dependency's ThinLTO archive.
    set_property(TARGET discord-rpc PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE FALSE)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    # The pinned dependency also links the correctly spelled AppKit.
    # Drop only its malformed duplicate, including on static consumers.
    set(_bad_discord_appkit "-framework AppKit, -mmacosx-version-min=10.10")
    foreach(_property IN ITEMS LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
        get_property(_links TARGET discord-rpc PROPERTY ${_property})
        list(REMOVE_ITEM _links "${_bad_discord_appkit}" "$<LINK_ONLY:${_bad_discord_appkit}>")
        set_property(TARGET discord-rpc PROPERTY ${_property} "${_links}")
    endforeach()
endif()
