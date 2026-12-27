cmake_minimum_required(VERSION 3.10...3.22)

project(GAME)

set(_executable_default ON)
set(_server_default ON)
if(ANDROID OR IOS)
    set(_executable_default OFF)
    set(_server_default OFF)
elseif(EMSCRIPTEN OR CMAKE_SYSTEM_NAME STREQUAL "Emscripten" OR CASIOEMU_WEB OR CASIOEMU_CORE_WEB)
    set(_server_default OFF)
endif()
option(BUILD_EXECUTABLE "Build an executable rather than the mobile SDL entry library" ${_executable_default})
option(CASIOEMU_BUILD_DESKTOP "Build desktop application" ON)
option(CASIOEMU_BUILD_IMGUI "Include legacy SDL/ImGui desktop UI" ON)
option(CASIOEMU_BUILD_SERVER "Include the native HTTP/WebSocket simulator service" ${_server_default})
set(CASIOEMU_WITH_NATIVE_SERVER ${CASIOEMU_BUILD_SERVER})
if(ANDROID)
    # Android ships a JNI/WebView host. Compile the common runtime and optional
    # per-plugin transport, but not the SDL/ImGui presentation or a CLI server.
    set(CASIOEMU_BUILD_DESKTOP OFF CACHE BOOL "Build desktop application" FORCE)
    set(BUILD_EXECUTABLE OFF CACHE BOOL "Build an executable" FORCE)
    set(CASIOEMU_WITH_NATIVE_SERVER ON)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
elseif(IOS OR EMSCRIPTEN OR CMAKE_SYSTEM_NAME STREQUAL "Emscripten" OR CASIOEMU_WEB OR CASIOEMU_CORE_WEB)
    set(CASIOEMU_WITH_NATIVE_SERVER OFF)
endif()
if(NOT CASIOEMU_BUILD_DESKTOP)
    if(NOT CASIOEMU_WITH_NATIVE_SERVER)
        message(FATAL_ERROR "A server-only build requires CASIOEMU_BUILD_SERVER=ON on a supported native platform")
    endif()
    if(NOT BUILD_EXECUTABLE AND NOT ANDROID)
        message(FATAL_ERROR "The native server must be an executable (set BUILD_EXECUTABLE=ON)")
    endif()
endif()

if(BUILD_EXECUTABLE OR ANDROID)
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "Build shared libraries" FORCE)
    message(STATUS "Executable build enabled. Subprojects will be built as static libraries.")
else()
    set(BUILD_SHARED_LIBS ON CACHE BOOL "Build shared libraries" FORCE)
endif()

if(POLICY CMP0091)
    cmake_policy(SET CMP0091 NEW)
endif()
if(MSVC)
    if(BUILD_EXECUTABLE)
        set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    else()
        set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
    endif()

    # Enable PDB generation for Release build configuration
    string(REPLACE "/Zi" "" CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE}")
    string(REPLACE "/Z7" "" CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE}")
    set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} /Zi")

    string(REPLACE "/Zi" "" CMAKE_C_FLAGS_RELEASE "${CMAKE_C_FLAGS_RELEASE}")
    string(REPLACE "/Z7" "" CMAKE_C_FLAGS_RELEASE "${CMAKE_C_FLAGS_RELEASE}")
    set(CMAKE_C_FLAGS_RELEASE "${CMAKE_C_FLAGS_RELEASE} /Zi")

    string(REPLACE "/DEBUG" "" CMAKE_EXE_LINKER_FLAGS_RELEASE "${CMAKE_EXE_LINKER_FLAGS_RELEASE}")
    set(CMAKE_EXE_LINKER_FLAGS_RELEASE "${CMAKE_EXE_LINKER_FLAGS_RELEASE} /DEBUG /OPT:REF /OPT:ICF")

    string(REPLACE "/DEBUG" "" CMAKE_SHARED_LINKER_FLAGS_RELEASE "${CMAKE_SHARED_LINKER_FLAGS_RELEASE}")
    set(CMAKE_SHARED_LINKER_FLAGS_RELEASE "${CMAKE_SHARED_LINKER_FLAGS_RELEASE} /DEBUG /OPT:REF /OPT:ICF")
endif()

# armeabi-v7a requires cpufeatures library
#include(AndroidNdkModules)
#android_ndk_import_module_cpufeatures()


# A server-only configure does not discover or build graphics libraries.
if(CASIOEMU_BUILD_DESKTOP)
    if(CMAKE_SYSTEM_NAME STREQUAL "Darwin" AND NOT CASIOEMU_WEB AND NOT CASIOEMU_CORE_WEB)
        # Enable both languages before desktop dependencies: with OBJCXX
        # alone, CMake treats SDL's .m files as Objective-C++ even though
        # SDL explicitly compiles them as Objective-C.
        enable_language(OBJC OBJCXX)
    endif()
endif()
if(CASIOEMU_BUILD_DESKTOP AND CASIOEMU_BUILD_IMGUI AND NOT CASIOEMU_WEB AND NOT CASIOEMU_CORE_WEB)
    set(SDL_TEST OFF CACHE BOOL "Disable building the SDL_test library" FORCE)
    add_subdirectory(SDL)
    set(SDL2IMAGE_AVIF OFF CACHE BOOL "Disable AVIF" FORCE)
    set(SDL2IMAGE_WEBP OFF CACHE BOOL "Disable WEBP" FORCE)
    set(SDL2IMAGE_JXL OFF CACHE BOOL "Disable JXL" FORCE)
    set(SDL2IMAGE_TIF OFF CACHE BOOL "Disable TIFF" FORCE)
    add_subdirectory(SDL_image)
    if(NOT ANDROID AND NOT IOS)
        set(BUILD_EXAMPLES OFF CACHE BOOL "Disable discord-rpc examples" FORCE)
        add_subdirectory(discord-rpc)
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
    endif()
endif()

# Your game and its CMakeLists.txt are in a subfolder named "src"
add_subdirectory(CasioEmuMsvc)
