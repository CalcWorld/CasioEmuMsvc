cmake_minimum_required(VERSION 3.10...3.22)

project(CasioEmuMsvc)
include(FetchContent)
#set(CMAKE_MESSAGE_LOG_LEVEL NOTICE)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED True)
# Web CI configures this source directory directly, without the root options.
option(CASIOEMU_BUILD_DESKTOP "Build desktop application" ON)
option(CASIOEMU_BUILD_IMGUI "Include legacy SDL/ImGui desktop UI" ON)
option(CASIOEMU_WEB "Build the Emscripten/WebAssembly version" OFF)
option(CASIOEMU_CORE_WEB "Build the Emscripten/WebAssembly core API" OFF)
option(CASIOEMU_WEB_DEBUG_INFO "Enable heavier Emscripten runtime and source-map diagnostics" OFF)

if(CASIOEMU_CORE_WEB)
    set(CASIOEMU_WEB ON CACHE BOOL "Core web builds use the Emscripten/WebAssembly pipeline" FORCE)
endif()

if(EMSCRIPTEN OR CMAKE_SYSTEM_NAME STREQUAL "Emscripten")
    set(CASIOEMU_WEB ON CACHE BOOL "Build the Emscripten/WebAssembly version" FORCE)
    set(BUILD_EXECUTABLE ON CACHE BOOL "Web builds produce an executable html/js/wasm bundle" FORCE)
endif()

#set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -fms-extensions")
# set(CMAKE_CXX_EXTENSIONS OFF)
set(SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src")
set(THIRD_PARTY_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party")
set(ASMJIT_DIR "${THIRD_PARTY_DIR}/asmjit")
set(MINIZ_DIR "${THIRD_PARTY_DIR}/miniz")
set(TINYXML2_DIR "${THIRD_PARTY_DIR}/tinyxml2")
set(TEMP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/temp")

if(NOT DEFINED CASIOEMU_ONLINE_BUILD_KEY_ID AND DEFINED ENV{CASIOEMU_ONLINE_BUILD_KEY_ID})
    set(CASIOEMU_ONLINE_BUILD_KEY_ID "$ENV{CASIOEMU_ONLINE_BUILD_KEY_ID}")
endif()
if(NOT DEFINED CASIOEMU_ONLINE_BUILD_KEY_B64 AND DEFINED ENV{CASIOEMU_ONLINE_BUILD_KEY_B64})
    set(CASIOEMU_ONLINE_BUILD_KEY_B64 "$ENV{CASIOEMU_ONLINE_BUILD_KEY_B64}")
endif()
if(NOT DEFINED CASIOEMU_ONLINE_SERVER_KEY_ID AND DEFINED ENV{CASIOEMU_ONLINE_SERVER_KEY_ID})
    set(CASIOEMU_ONLINE_SERVER_KEY_ID "$ENV{CASIOEMU_ONLINE_SERVER_KEY_ID}")
endif()
if(NOT DEFINED CASIOEMU_ONLINE_SERVER_PUBLIC_KEY_B64 AND DEFINED ENV{CASIOEMU_ONLINE_SERVER_PUBLIC_KEY_B64})
    set(CASIOEMU_ONLINE_SERVER_PUBLIC_KEY_B64 "$ENV{CASIOEMU_ONLINE_SERVER_PUBLIC_KEY_B64}")
endif()
set(CASIOEMU_USE_SERVER_ONLINE OFF)
if(CASIOEMU_WITH_NATIVE_SERVER AND NOT CASIOEMU_WEB)
    set(CASIOEMU_USE_SERVER_ONLINE ON)
endif()
if((CASIOEMU_BUILD_DESKTOP OR CASIOEMU_USE_SERVER_ONLINE) AND NOT CASIOEMU_WEB)
set(CASIOEMU_ONLINE_BUILD_KEY_ID "${CASIOEMU_ONLINE_BUILD_KEY_ID}" CACHE STRING "Online API build key id")
set(CASIOEMU_ONLINE_BUILD_KEY_B64 "${CASIOEMU_ONLINE_BUILD_KEY_B64}" CACHE STRING "Online API build key in base64url form")
set(CASIOEMU_ONLINE_SERVER_KEY_ID "${CASIOEMU_ONLINE_SERVER_KEY_ID}" CACHE STRING "Online API server signing key id")
set(CASIOEMU_ONLINE_SERVER_PUBLIC_KEY_B64 "${CASIOEMU_ONLINE_SERVER_PUBLIC_KEY_B64}" CACHE STRING "Online API Ed25519 server public key in base64url form")
if((CASIOEMU_ONLINE_BUILD_KEY_ID AND NOT CASIOEMU_ONLINE_BUILD_KEY_B64) OR
   (CASIOEMU_ONLINE_BUILD_KEY_B64 AND NOT CASIOEMU_ONLINE_BUILD_KEY_ID))
    message(FATAL_ERROR "Both CASIOEMU_ONLINE_BUILD_KEY_ID and CASIOEMU_ONLINE_BUILD_KEY_B64 must be configured together")
endif()
if(CASIOEMU_ONLINE_BUILD_KEY_ID)
    string(LENGTH "${CASIOEMU_ONLINE_BUILD_KEY_ID}" CASIOEMU_ONLINE_BUILD_KEY_ID_LENGTH)
    if(CASIOEMU_ONLINE_BUILD_KEY_ID_LENGTH GREATER 64 OR NOT CASIOEMU_ONLINE_BUILD_KEY_ID MATCHES "^[A-Za-z0-9._-]+$")
        message(FATAL_ERROR "CASIOEMU_ONLINE_BUILD_KEY_ID must be 1-64 characters using only letters, digits, dot, underscore, or hyphen")
    endif()
endif()
if(CASIOEMU_ONLINE_BUILD_KEY_B64)
    string(LENGTH "${CASIOEMU_ONLINE_BUILD_KEY_B64}" CASIOEMU_ONLINE_BUILD_KEY_LENGTH)
    if(CASIOEMU_ONLINE_BUILD_KEY_LENGTH LESS 43 OR NOT CASIOEMU_ONLINE_BUILD_KEY_B64 MATCHES "^[A-Za-z0-9_-]+$")
        message(FATAL_ERROR "CASIOEMU_ONLINE_BUILD_KEY_B64 must be an unpadded base64url value containing at least 32 bytes")
    endif()
endif()
if((CASIOEMU_ONLINE_SERVER_KEY_ID AND NOT CASIOEMU_ONLINE_SERVER_PUBLIC_KEY_B64) OR
   (CASIOEMU_ONLINE_SERVER_PUBLIC_KEY_B64 AND NOT CASIOEMU_ONLINE_SERVER_KEY_ID))
    message(FATAL_ERROR "Both CASIOEMU_ONLINE_SERVER_KEY_ID and CASIOEMU_ONLINE_SERVER_PUBLIC_KEY_B64 must be configured together")
endif()
if(CASIOEMU_ONLINE_SERVER_KEY_ID)
    string(LENGTH "${CASIOEMU_ONLINE_SERVER_KEY_ID}" CASIOEMU_ONLINE_SERVER_KEY_ID_LENGTH)
    if(CASIOEMU_ONLINE_SERVER_KEY_ID_LENGTH GREATER 64 OR NOT CASIOEMU_ONLINE_SERVER_KEY_ID MATCHES "^[A-Za-z0-9._-]+$")
        message(FATAL_ERROR "CASIOEMU_ONLINE_SERVER_KEY_ID must be 1-64 characters using only letters, digits, dot, underscore, or hyphen")
    endif()
endif()
if(CASIOEMU_ONLINE_SERVER_PUBLIC_KEY_B64)
    string(LENGTH "${CASIOEMU_ONLINE_SERVER_PUBLIC_KEY_B64}" CASIOEMU_ONLINE_SERVER_PUBLIC_KEY_LENGTH)
    if(NOT CASIOEMU_ONLINE_SERVER_PUBLIC_KEY_LENGTH EQUAL 43 OR NOT CASIOEMU_ONLINE_SERVER_PUBLIC_KEY_B64 MATCHES "^[A-Za-z0-9_-]+$")
        message(FATAL_ERROR "CASIOEMU_ONLINE_SERVER_PUBLIC_KEY_B64 must be an unpadded base64url Ed25519 public key containing exactly 32 bytes")
    endif()
endif()

function(casioemu_mask_base64url INPUT_VALUE OUTPUT_DATA OUTPUT_MASK OUTPUT_LENGTH)
    set(_alphabet "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_")
    string(LENGTH "${INPUT_VALUE}" _length)
    if(_length EQUAL 0)
        set(${OUTPUT_DATA} "0" PARENT_SCOPE)
        set(${OUTPUT_MASK} "0" PARENT_SCOPE)
        set(${OUTPUT_LENGTH} "0" PARENT_SCOPE)
        return()
    endif()
    set(_data "")
    set(_masks "")
    set(_separator "")
    math(EXPR _last "${_length} - 1")
    foreach(_index RANGE 0 ${_last})
        string(SUBSTRING "${INPUT_VALUE}" ${_index} 1 _character)
        string(FIND "${_alphabet}" "${_character}" _character_index)
        if(_character_index LESS 0)
            message(FATAL_ERROR "Cannot mask non-base64url character in CASIOEMU_ONLINE_BUILD_KEY_B64")
        endif()
        string(RANDOM LENGTH 1 ALPHABET "${_alphabet}" _mask_character)
        string(FIND "${_alphabet}" "${_mask_character}" _mask_index)
        math(EXPR _masked_index "${_character_index} ^ ${_mask_index}")
        string(APPEND _data "${_separator}${_masked_index}")
        string(APPEND _masks "${_separator}${_mask_index}")
        set(_separator ", ")
    endforeach()
    set(${OUTPUT_DATA} "${_data}" PARENT_SCOPE)
    set(${OUTPUT_MASK} "${_masks}" PARENT_SCOPE)
    set(${OUTPUT_LENGTH} "${_length}" PARENT_SCOPE)
endfunction()

casioemu_mask_base64url("${CASIOEMU_ONLINE_BUILD_KEY_B64}"
    CASIOEMU_ONLINE_BUILD_KEY_MASKED_DATA
    CASIOEMU_ONLINE_BUILD_KEY_MASK_DATA
    CASIOEMU_ONLINE_BUILD_KEY_MASKED_LENGTH)
string(TIMESTAMP CASIOEMU_ONLINE_BUILD_TIMESTAMP "%Y%m%dT%H%M%SZ" UTC)
if(WIN32)
    set(CASIOEMU_ONLINE_BUILD_OS "Windows")
elseif(APPLE)
    set(CASIOEMU_ONLINE_BUILD_OS "macOS")
elseif(ANDROID)
    set(CASIOEMU_ONLINE_BUILD_OS "Android")
else()
    set(CASIOEMU_ONLINE_BUILD_OS "Linux")
endif()
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(CASIOEMU_ONLINE_BUILD_ARCH "x86_64")
else()
    set(CASIOEMU_ONLINE_BUILD_ARCH "x86")
endif()
if(ANDROID_ABI)
    set(CASIOEMU_ONLINE_BUILD_ARCH "${ANDROID_ABI}")
elseif(CMAKE_OSX_ARCHITECTURES MATCHES "arm64" AND CMAKE_OSX_ARCHITECTURES MATCHES "x86_64")
    set(CASIOEMU_ONLINE_BUILD_ARCH "universal")
elseif(CMAKE_OSX_ARCHITECTURES MATCHES "arm64")
    set(CASIOEMU_ONLINE_BUILD_ARCH "arm64")
endif()
endif()

set(ONLINE_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${ONLINE_GENERATED_DIR}")
execute_process(COMMAND git describe --tags --exact-match HEAD WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    OUTPUT_VARIABLE CASIOEMU_GIT_REF OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT CASIOEMU_GIT_REF)
    execute_process(COMMAND git branch --show-current WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        OUTPUT_VARIABLE CASIOEMU_GIT_REF OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
endif()
execute_process(COMMAND git rev-parse --short HEAD WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    OUTPUT_VARIABLE CASIOEMU_GIT_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
execute_process(COMMAND git log -1 --format=%cd --date=format:%Y-%m-%d WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    OUTPUT_VARIABLE CASIOEMU_GIT_COMMIT_DATE OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT CASIOEMU_GIT_REF)
    set(CASIOEMU_GIT_REF "detached")
endif()
string(REGEX REPLACE "[^A-Za-z0-9._-]" "_" CASIOEMU_GIT_REF "${CASIOEMU_GIT_REF}")
if(NOT CASIOEMU_GIT_COMMIT)
    set(CASIOEMU_GIT_COMMIT "0000000")
endif()
if(NOT CASIOEMU_GIT_COMMIT_DATE)
    set(CASIOEMU_GIT_COMMIT_DATE "1970-01-01")
endif()
if((CASIOEMU_BUILD_DESKTOP OR CASIOEMU_USE_SERVER_ONLINE) AND NOT CASIOEMU_WEB)
    configure_file(
        "${SOURCE_DIR}/Online/OnlineBuildConfig.h.in"
        "${ONLINE_GENERATED_DIR}/OnlineBuildConfig.h"
        @ONLY
    )
endif()
configure_file(
    "${SOURCE_DIR}/git_info.h.in"
    "${ONLINE_GENERATED_DIR}/git_info.h"
    @ONLY
)

set(ASMJIT_STATIC ON CACHE BOOL "Build AsmJit as a static library")
set(ASMJIT_BUILD_TEST OFF CACHE BOOL "Disable AsmJit tests")
set(ASMJIT_BUILD_EXAMPLES OFF CACHE BOOL "Disable AsmJit examples")

if(NOT CASIOEMU_WEB)
    message(STATUS "Attempting to add subdirectory: ${ASMJIT_DIR}")
    if(EXISTS "${ASMJIT_DIR}/CMakeLists.txt")
        message(STATUS "Found ${ASMJIT_DIR}/CMakeLists.txt")
        add_subdirectory(${ASMJIT_DIR})
        message(STATUS "Finished add_subdirectory(asmjit)")
    else()
        message(FATAL_ERROR "Could not find asmjit/CMakeLists.txt at ${ASMJIT_DIR}")
    endif()

    if(TARGET asmjit::asmjit)
        message(STATUS "Target asmjit::asmjit FOUND after add_subdirectory")
    else()
        message(WARNING "Target asmjit::asmjit NOT FOUND after add_subdirectory")
    endif()
else()
    message(STATUS "Web build: skipping AsmJit; the browser target uses the interpreter")
endif()

if(CASIOEMU_BUILD_DESKTOP AND NOT ANDROID AND NOT IOS AND NOT CASIOEMU_WEB)
    set(SENTRY_BUILD_SHARED_LIBS OFF CACHE BOOL "Disable Sentry shared lib" FORCE)
    set(SENTRY_BUILD_RUNTIMESTATIC ${BUILD_EXECUTABLE} CACHE BOOL "Static runtime for Sentry (MSVC /MT)" FORCE)
    set(SENTRY_BUILD_TESTS OFF CACHE BOOL "Disable Sentry tests" FORCE)
    set(SENTRY_BUILD_EXAMPLES OFF CACHE BOOL "Disable Sentry examples" FORCE)
    function(add_casioemu_sentry)
        if(CMAKE_SYSTEM_NAME STREQUAL "Darwin" AND CMAKE_OBJCXX_COMPILER_LOADED)
            # Crashpad uses C++17 in its .mm sources; do not set a standard
            # for other dependencies or replace the application's C++20.
            set(CMAKE_OBJCXX_STANDARD 17)
            set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
        endif()
        add_subdirectory("${CMAKE_SOURCE_DIR}/sentry-native" sentry-native-build)
    endfunction()
    add_casioemu_sentry()
endif()

# Collect project include directories into a variable; will be applied to the target only (not globally)
set(CORE_INCLUDE_DIRS
    "${SOURCE_DIR}"
    "${SOURCE_DIR}/Chipset"
    "${SOURCE_DIR}/Chipset/EPS6800Core"
    "${SOURCE_DIR}/Containers"
    "${SOURCE_DIR}/Ext"
    "${SOURCE_DIR}/JitU8"
    "${SOURCE_DIR}/Rop"
    "${SOURCE_DIR}/Peripheral"
    "${THIRD_PARTY_DIR}"
    "${MINIZ_DIR}"
)
set(PROJECT_INCLUDE_DIRS ${CORE_INCLUDE_DIRS})
if(CASIOEMU_BUILD_DESKTOP AND CASIOEMU_BUILD_IMGUI AND NOT CASIOEMU_WEB)
    list(APPEND PROJECT_INCLUDE_DIRS
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${SOURCE_DIR}/CrashHandler" "${SOURCE_DIR}/Ext/cam"
        "${SOURCE_DIR}/Gui" "${SOURCE_DIR}/Gui/imgui"
        "${SOURCE_DIR}/Plugin" "${SOURCE_DIR}/Online" "${SOURCE_DIR}/StartupUi" "${SOURCE_DIR}/locales"
    )
endif()

# find_library(SDL2 SDL2)

# find_library(SDL2_image SDL2_image)

# add_library(main SHARED)

# Search for all .cpp files in the CasioEmuMsvc directory 
# file(GLOB_RECURSE SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp)

# Use individual directories instead of all to avoid asmjit's file testing
file(GLOB MAIN_SOURCES_ROOT "${SOURCE_DIR}/*.cpp")
file(GLOB MAIN_SOURCES_MINIZ "${MINIZ_DIR}/*.c")
file(GLOB MAIN_SOURCES_TINYXML2 "${TINYXML2_DIR}/*.cpp")
file(GLOB MAIN_SOURCES_CHIPSET CONFIGURE_DEPENDS "${SOURCE_DIR}/Chipset/*.cpp")
file(GLOB MAIN_SOURCES_EPS6800_CORE "${SOURCE_DIR}/Chipset/EPS6800Core/*.c")
file(GLOB MAIN_SOURCES_CRASH "${SOURCE_DIR}/CrashHandler/*.cpp")
file(GLOB MAIN_SOURCES_EXT "${SOURCE_DIR}/Ext/*.cpp")
if(APPLE)
    file(GLOB MAIN_SOURCES_APPLE "${SOURCE_DIR}/Ext/*.mm")
    list(APPEND MAIN_SOURCES_EXT ${MAIN_SOURCES_APPLE})
endif()
file(GLOB MAIN_SOURCES_EXT_CAM "${SOURCE_DIR}/Ext/cam/*.cc")
file(GLOB MAIN_SOURCES_ROP "${SOURCE_DIR}/Rop/*.cpp")
file(GLOB MAIN_SOURCES_GUI "${SOURCE_DIR}/Gui/*.cpp")
file(GLOB MAIN_SOURCES_IMGUI "${SOURCE_DIR}/Gui/imgui/*.cpp")
file(GLOB MAIN_SOURCES_JIT "${SOURCE_DIR}/JitU8/*.cpp")
file(GLOB MAIN_SOURCES_PERIPHERAL CONFIGURE_DEPENDS "${SOURCE_DIR}/Peripheral/*.cpp")
file(GLOB MAIN_SOURCES_PLUGIN "${SOURCE_DIR}/Plugin/*.cpp")
file(GLOB MAIN_SOURCES_STARTUP CONFIGURE_DEPENDS "${SOURCE_DIR}/StartupUi/*.cpp")
file(GLOB MAIN_SOURCES_WEB "${SOURCE_DIR}/Web/*.cpp")

file(GLOB MAIN_SOURCES_DESKTOP CONFIGURE_DEPENDS "${SOURCE_DIR}/Desktop/*.cpp")
set(CORE_SOURCES
        "${SOURCE_DIR}/Emulator.cpp"
        "${SOURCE_DIR}/ModelConfig.cpp"
        "${SOURCE_DIR}/ModelResourceStore.cpp"
        "${SOURCE_DIR}/QrCode.cpp"
        "${SOURCE_DIR}/Snapshot.cpp"
        "${SOURCE_DIR}/SvgBoardModelLoader.cpp"
        "${SOURCE_DIR}/Core/RuntimeState.cpp"
        "${SOURCE_DIR}/Platform/Diagnostics.cpp"
        "${SOURCE_DIR}/Ext/Romu.cpp"
        "${SOURCE_DIR}/Ext/U8Disas.cpp"
        "${SOURCE_DIR}/Ext/ePSDisas.cpp"
        ${MAIN_SOURCES_CHIPSET} ${MAIN_SOURCES_EPS6800_CORE}
        ${MAIN_SOURCES_PERIPHERAL}
        ${MAIN_SOURCES_MINIZ} ${MAIN_SOURCES_TINYXML2}
    )
if(NOT CASIOEMU_WEB)
    find_package(Threads REQUIRED)
    add_library(CasioEmuNativeCore STATIC ${CORE_SOURCES} ${MAIN_SOURCES_JIT})
    set_target_properties(CasioEmuNativeCore PROPERTIES POSITION_INDEPENDENT_CODE ON)
    target_include_directories(CasioEmuNativeCore BEFORE PUBLIC "${ONLINE_GENERATED_DIR}")
    target_include_directories(CasioEmuNativeCore PUBLIC ${CORE_INCLUDE_DIRS})
    # Pinned spdlog (v1.15.3) is header-only in one native implementation TU.
    # Core callers see only the small facade, without SDL or spdlog headers.
    if(NOT EXISTS "${THIRD_PARTY_DIR}/spdlog/include/spdlog/spdlog.h")
        message(FATAL_ERROR "Missing spdlog. Run git submodule update --init --recursive.")
    endif()
    target_include_directories(CasioEmuNativeCore PRIVATE "${THIRD_PARTY_DIR}/spdlog/include")
    target_link_libraries(CasioEmuNativeCore PUBLIC asmjit::asmjit Threads::Threads)
    if(MSVC)
        target_compile_options(CasioEmuNativeCore PRIVATE /utf-8 /Zm200 /bigobj)
        target_compile_definitions(CasioEmuNativeCore PRIVATE _CRT_SECURE_NO_WARNINGS)
    endif()
endif()

if(CASIOEMU_WEB)
    set(MAIN_SOURCES ${CORE_SOURCES} "${SOURCE_DIR}/Web/core_api.cpp")
elseif(CASIOEMU_BUILD_DESKTOP)
    set(MAIN_SOURCES
        "${SOURCE_DIR}/casioemu.cpp"
        "${SOURCE_DIR}/Platform/ModelShortcut.cpp"
        ${MAIN_SOURCES_CRASH}
    )
    if(CASIOEMU_BUILD_IMGUI)
        list(FILTER MAIN_SOURCES_EXT EXCLUDE REGEX "(Romu|U8Disas|ePSDisas)\\.cpp$")
        list(APPEND MAIN_SOURCES
            "${SOURCE_DIR}/sdl_win32_extra.cpp"
            ${MAIN_SOURCES_EXT} ${MAIN_SOURCES_EXT_CAM}
            ${MAIN_SOURCES_GUI} ${MAIN_SOURCES_ROP} ${MAIN_SOURCES_IMGUI}
            ${MAIN_SOURCES_PLUGIN} ${MAIN_SOURCES_STARTUP} ${MAIN_SOURCES_DESKTOP}
        )
    else()
        list(APPEND MAIN_SOURCES "${SOURCE_DIR}/Ext/SysDialog.cpp" ${MAIN_SOURCES_APPLE})
    endif()
elseif(ANDROID)
    set(MAIN_SOURCES "${SOURCE_DIR}/Platform/AndroidRuntime.cpp")
else()
    set(MAIN_SOURCES "${SOURCE_DIR}/Server/main.cpp")
endif()

if(CASIOEMU_WITH_NATIVE_SERVER OR CASIOEMU_WEB)
    set(rom_db "${CMAKE_CURRENT_SOURCE_DIR}/roms.db")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${rom_db}")
    file(READ "${rom_db}" rom_bytes HEX)
    string(REGEX REPLACE "(..)" "0x\\1," rom_bytes "${rom_bytes}")
    file(GENERATE OUTPUT "${ONLINE_GENERATED_DIR}/RomDatabase.inc" CONTENT "${rom_bytes}\n")
    list(APPEND MAIN_SOURCES "${SOURCE_DIR}/Models/ModelLibrary.cpp")
endif()
if(CASIOEMU_WITH_NATIVE_SERVER)
    list(APPEND MAIN_SOURCES
        "${SOURCE_DIR}/Server/AppRuntime.cpp"
        "${SOURCE_DIR}/WebView/Bridge.cpp"
        "${SOURCE_DIR}/Server/Plugins.cpp"
        "${SOURCE_DIR}/Server/Worker.cpp")
    if(NOT ANDROID)
        list(APPEND MAIN_SOURCES "${SOURCE_DIR}/Server/WebServer.cpp")
    endif()
endif()

# target_sources(main PRIVATE ${MAIN_SOURCES})

if(BUILD_EXECUTABLE)
    message(STATUS "Building executable")
    if(CASIOEMU_WEB)
        set(TARGET_NAME "CasioEmuCore")
    else()
        set(TARGET_NAME "CasioEmuMsvc")
    endif()
    
    if(WIN32 AND CASIOEMU_BUILD_DESKTOP)
        set(WIN_RESOURCES ${CMAKE_CURRENT_SOURCE_DIR}/Resource.rc)
        if(MSVC)
            # SDL2main and the WebView-only entry both pass UTF-8 to filesystem APIs.
            list(APPEND WIN_RESOURCES "${CMAKE_CURRENT_SOURCE_DIR}/Desktop.manifest")
        endif()
    endif()

    if(APPLE AND CASIOEMU_BUILD_DESKTOP)
        set(MAC_RESOURCES ${CMAKE_CURRENT_SOURCE_DIR}/icon.icns)
        set_source_files_properties(${MAC_RESOURCES} PROPERTIES MACOSX_PACKAGE_LOCATION "Resources")
        add_executable(${TARGET_NAME} MACOSX_BUNDLE ${MAIN_SOURCES} ${WIN_RESOURCES} ${MAC_RESOURCES})
        set_target_properties(${TARGET_NAME} PROPERTIES
            MACOSX_BUNDLE_INFO_STRING "Casio nX-U8/100 & nX-U16/100 Emulator"
            MACOSX_BUNDLE_BUNDLE_NAME "CasioEmuMsvc"
            MACOSX_BUNDLE_IDENTIFIER "com.telecomadm1145.casioemumsvc"
            MACOSX_BUNDLE_GUI_IDENTIFIER "com.telecomadm1145.casioemumsvc"
            MACOSX_BUNDLE_BUNDLE_VERSION "1.0.0"
            MACOSX_BUNDLE_SHORT_VERSION_STRING "1.0.0"
            MACOSX_BUNDLE_COPYRIGHT "Copyright (C) 2024-2026 telecomadm1145"
            MACOSX_BUNDLE_ICON_FILE "icon.icns"
        )
    else()
        add_executable(${TARGET_NAME} ${MAIN_SOURCES} ${WIN_RESOURCES})
    endif()
    if(WIN32 AND CASIOEMU_BUILD_DESKTOP AND NOT CASIOEMU_WEB)
        # SDL2main or the UTF-8 Windows shim supplies both entry points.
        set_target_properties(${TARGET_NAME} PROPERTIES WIN32_EXECUTABLE "$<NOT:$<CONFIG:Debug>>")
    endif()
    if(WIN32 AND NOT CASIOEMU_WEB AND CASIOEMU_WITH_NATIVE_SERVER)
        add_custom_command(TARGET ${TARGET_NAME} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/CasioEmuHeadless.ps1" "$<TARGET_FILE_DIR:${TARGET_NAME}>/CasioEmuHeadless.ps1"
            VERBATIM)
    endif()
else()
    message(STATUS "Building shared library")
    set(TARGET_NAME "main")
    add_library(${TARGET_NAME} SHARED ${MAIN_SOURCES})
endif()

if(CMAKE_OBJCXX_COMPILER_LOADED)
    # SysDialog.mm is also built when the macOS WebView host is disabled.
    set_target_properties(${TARGET_NAME} PROPERTIES
        OBJCXX_STANDARD ${CMAKE_CXX_STANDARD} OBJCXX_STANDARD_REQUIRED ON)
endif()

if(NOT CASIOEMU_WEB)
    target_link_libraries(${TARGET_NAME} PRIVATE CasioEmuNativeCore)
    if(CASIOEMU_BUILD_DESKTOP AND NOT CASIOEMU_WITH_NATIVE_SERVER)
        set_source_files_properties("${SOURCE_DIR}/casioemu.cpp" PROPERTIES
            COMPILE_DEFINITIONS CASIOEMU_NO_NATIVE_SERVER)
    endif()
endif()

# Apply include dirs to target (scoped) to reduce global includes and compiler parsing
if(CASIOEMU_WITH_NATIVE_SERVER)
    # Keep third-party build options local to the transport.
    function(add_casio_transport)
        set(uws "${THIRD_PARTY_DIR}/uWebSockets")
        set(us "${uws}/uSockets/src")
        if(NOT EXISTS "${uws}/src/App.h" OR NOT EXISTS "${us}/libusockets.h"
           OR NOT EXISTS "${THIRD_PARTY_DIR}/zlib/CMakeLists.txt"
           OR (WIN32 AND NOT EXISTS "${THIRD_PARTY_DIR}/libuv/CMakeLists.txt"))
            message(FATAL_ERROR "Missing transport dependencies. Run git submodule update --init --recursive from the repository root.")
        endif()

        # zlib caches this flag globally even when its binary directory changes.
        if(NOT EXISTS "${CMAKE_CURRENT_BINARY_DIR}/third_party/zlib/zconf.h.cmakein")
            unset(ZLIB_CONF_WRITTEN CACHE)
        endif()
        set(ZLIB_BUILD_TESTING OFF)
        set(ZLIB_BUILD_SHARED OFF)
        set(ZLIB_INSTALL OFF)
        add_subdirectory(third_party/zlib EXCLUDE_FROM_ALL)

        add_library(CasioTransport STATIC "${SOURCE_DIR}/Server/Transport/Transport.cpp"
            "${us}/bsd.c" "${us}/context.c" "${us}/loop.c" "${us}/socket.c" "${us}/udp.c")
        target_include_directories(CasioTransport PRIVATE "${us}" "${uws}/src")
        target_compile_features(CasioTransport PRIVATE cxx_std_20 c_std_11)
        target_compile_definitions(CasioTransport PRIVATE LIBUS_NO_SSL NOMINMAX WIN32_LEAN_AND_MEAN)
        target_link_libraries(CasioTransport PRIVATE zlibstatic)
        if(WIN32)
            set(LIBUV_BUILD_SHARED OFF)
            set(LIBUV_BUILD_TESTS OFF)
            set(LIBUV_BUILD_BENCH OFF)
            add_subdirectory(third_party/libuv EXCLUDE_FROM_ALL)
            target_sources(CasioTransport PRIVATE "${us}/eventing/libuv.c")
            target_link_libraries(CasioTransport PRIVATE uv_a ws2_32)
        else()
            target_sources(CasioTransport PRIVATE "${us}/eventing/epoll_kqueue.c")
            find_package(Threads REQUIRED)
            target_link_libraries(CasioTransport PRIVATE Threads::Threads)
        endif()
    endfunction()
    add_casio_transport()
    option(CASIOEMU_EMBED_FRONTEND "Build and embed the HTML frontend" ON)
    if(CASIOEMU_EMBED_FRONTEND AND NOT ANDROID)
        add_subdirectory(../frontend "${CMAKE_CURRENT_BINARY_DIR}/frontend")
        target_link_libraries(${TARGET_NAME} PRIVATE CasioFrontend)
        set_property(SOURCE "${SOURCE_DIR}/Server/AppRuntime.cpp"
            APPEND PROPERTY COMPILE_DEFINITIONS CASIOEMU_EMBED_FRONTEND)
    endif()
    target_link_libraries(${TARGET_NAME} PRIVATE CasioTransport ${CMAKE_DL_LIBS})
endif()
if(CASIOEMU_BUILD_DESKTOP AND CASIOEMU_WITH_NATIVE_SERVER AND ((WIN32 AND MSVC) OR CMAKE_SYSTEM_NAME STREQUAL "Linux" OR CMAKE_SYSTEM_NAME STREQUAL "Darwin"))
    option(CASIOEMU_BUILD_WEBVIEW "Include the native WebView desktop host" ON)
endif()
if(CASIOEMU_BUILD_DESKTOP AND NOT CASIOEMU_WEB AND NOT CASIOEMU_BUILD_IMGUI)
    if(NOT BUILD_EXECUTABLE OR NOT CASIOEMU_BUILD_WEBVIEW OR NOT CASIOEMU_WITH_NATIVE_SERVER OR
       NOT ((WIN32 AND MSVC) OR CMAKE_SYSTEM_NAME MATCHES "^(Darwin|Linux)$"))
        message(FATAL_ERROR "Desktop without ImGui requires a supported WebView host and native server")
    endif()
    target_compile_definitions(${TARGET_NAME} PRIVATE CASIOEMU_NO_IMGUI)
endif()
if(WIN32 AND MSVC AND CASIOEMU_BUILD_DESKTOP AND CASIOEMU_WITH_NATIVE_SERVER)
    if(CASIOEMU_BUILD_WEBVIEW)
        FetchContent_Declare(webview2sdk
            URL https://api.nuget.org/v3-flatcontainer/microsoft.web.webview2/1.0.2903.40/microsoft.web.webview2.1.0.2903.40.nupkg
            URL_HASH SHA256=ef128016dd1e51c59178c827ed5b8aa3322c57afa8675d930f8109505542ad74)
        FetchContent_MakeAvailable(webview2sdk)
        set(wv_arch x64)
        if(CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "ARM64")
            set(wv_arch arm64)
        elseif(CMAKE_SIZEOF_VOID_P EQUAL 4)
            set(wv_arch x86)
        endif()
        set(wv_sdk "${webview2sdk_SOURCE_DIR}/build/native")
        target_sources(${TARGET_NAME} PRIVATE "${SOURCE_DIR}/WebView/Windows.cpp")
        set_property(SOURCE "${SOURCE_DIR}/casioemu.cpp" "${SOURCE_DIR}/WebView/Bridge.cpp" APPEND PROPERTY COMPILE_DEFINITIONS CASIOEMU_WEBVIEW_WINDOWS)
        set_property(SOURCE "${SOURCE_DIR}/WebView/Windows.cpp" APPEND PROPERTY INCLUDE_DIRECTORIES "${wv_sdk}/include")
        target_link_libraries(${TARGET_NAME} PRIVATE "${wv_sdk}/${wv_arch}/WebView2LoaderStatic.lib" shlwapi version ole32 shell32)
    endif()
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Darwin" AND CASIOEMU_BUILD_DESKTOP AND CASIOEMU_WITH_NATIVE_SERVER AND CASIOEMU_BUILD_WEBVIEW)
    find_library(WEBKIT_FRAMEWORK WebKit REQUIRED)
    target_sources(${TARGET_NAME} PRIVATE "${SOURCE_DIR}/WebView/MacOS.mm")
    set_property(SOURCE "${SOURCE_DIR}/casioemu.cpp" APPEND PROPERTY COMPILE_DEFINITIONS CASIOEMU_WEBVIEW_MACOS)
    set_property(SOURCE "${SOURCE_DIR}/WebView/MacOS.mm" APPEND PROPERTY COMPILE_OPTIONS -fobjc-arc)
    target_link_libraries(${TARGET_NAME} PRIVATE ${WEBKIT_FRAMEWORK})
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CASIOEMU_BUILD_DESKTOP AND CASIOEMU_WITH_NATIVE_SERVER AND CASIOEMU_BUILD_WEBVIEW)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(WEBKITGTK REQUIRED IMPORTED_TARGET "webkit2gtk-4.1>=2.40" gtk+-3.0)
    target_sources(${TARGET_NAME} PRIVATE "${SOURCE_DIR}/WebView/Linux.cpp")
    set_property(SOURCE "${SOURCE_DIR}/casioemu.cpp" "${SOURCE_DIR}/WebView/Bridge.cpp" APPEND PROPERTY COMPILE_DEFINITIONS CASIOEMU_WEBVIEW_LINUX)
    target_link_libraries(${TARGET_NAME} PRIVATE PkgConfig::WEBKITGTK)
endif()
target_include_directories(${TARGET_NAME} PRIVATE ${PROJECT_INCLUDE_DIRS})
target_include_directories(${TARGET_NAME} BEFORE PRIVATE "${ONLINE_GENERATED_DIR}")

if((CASIOEMU_BUILD_DESKTOP OR CASIOEMU_USE_SERVER_ONLINE) AND NOT CASIOEMU_WEB)
    target_sources(${TARGET_NAME} PRIVATE
        "${SOURCE_DIR}/Online/OnlineModelClient.cpp"
        "${SOURCE_DIR}/Online/OnlineDeviceIdentity.cpp"
        "${SOURCE_DIR}/Online/OnlineModelPackage.cpp"
        "${SOURCE_DIR}/Online/UpdateChecker.cpp")
    if(NOT ANDROID)
        target_sources(${TARGET_NAME} PRIVATE "${SOURCE_DIR}/Online/OnlineLoopbackServer.cpp")
    endif()
    FetchContent_Declare(monocypher
        GIT_REPOSITORY https://github.com/LoupVaillant/Monocypher.git
        GIT_TAG ab2b16dd619ad5f6979a4fbe69cfa324a6fcc35f
    )
    FetchContent_MakeAvailable(monocypher)
    target_sources(${TARGET_NAME} PRIVATE
        "${monocypher_SOURCE_DIR}/src/monocypher.c"
        "${monocypher_SOURCE_DIR}/src/optional/monocypher-ed25519.c"
    )
    target_include_directories(${TARGET_NAME} PRIVATE
        "${monocypher_SOURCE_DIR}/src"
        "${monocypher_SOURCE_DIR}/src/optional"
    )
endif()

if(UNIX AND NOT APPLE AND NOT ANDROID AND NOT CASIOEMU_WEB AND (CASIOEMU_BUILD_DESKTOP OR CASIOEMU_USE_SERVER_ONLINE))
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(LIBSECRET QUIET IMPORTED_TARGET libsecret-1)
        if(LIBSECRET_FOUND)
            target_link_libraries(${TARGET_NAME} PRIVATE PkgConfig::LIBSECRET)
            target_compile_definitions(${TARGET_NAME} PRIVATE CASIOEMU_HAS_LIBSECRET=1)
        endif()
    endif()
endif()

if(CASIOEMU_USE_SERVER_ONLINE)
    target_compile_definitions(${TARGET_NAME} PRIVATE CASIOEMU_SERVER_ONLINE)
    if(NOT CASIOEMU_BUILD_DESKTOP)
        if(NOT ANDROID)
            find_package(CURL REQUIRED)
            target_link_libraries(${TARGET_NAME} PRIVATE CURL::libcurl)
        endif()
        if(WIN32)
            target_link_libraries(${TARGET_NAME} PRIVATE crypt32)
        elseif(APPLE)
            find_library(ONLINE_SECURITY Security REQUIRED)
            find_library(ONLINE_COREFOUNDATION CoreFoundation REQUIRED)
            target_link_libraries(${TARGET_NAME} PRIVATE "${ONLINE_SECURITY}" "${ONLINE_COREFOUNDATION}")
        endif()
    endif()
endif()

if(CASIOEMU_WEB)
    target_compile_definitions(${TARGET_NAME} PRIVATE DISABLE_SENTRY ASMJIT_NO_JIT CASIOEMU_WEB)
else()
    target_compile_definitions(${TARGET_NAME} PRIVATE ASMJIT_STATIC)
endif()

if(WIN32)
    #target_link_options(${TARGET_NAME} PRIVATE "-mconsole")
    if(NOT MSVC)
        target_link_options(${TARGET_NAME} PRIVATE
            "-static-libgcc"
            "-static-libstdc++"
            "-static"
        )
    endif()
    target_compile_definitions(${TARGET_NAME} PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

if(MSVC)
    # Ensure UTF-8 and increase compiler heap and object limits for large translation units
    target_compile_options(${TARGET_NAME} PRIVATE /utf-8 /Zm200 /bigobj)
endif()

if(CASIOEMU_WEB)
    target_compile_options(${TARGET_NAME} PRIVATE -fexceptions)
    target_include_directories(${TARGET_NAME} PRIVATE "${ONLINE_GENERATED_DIR}" "${THIRD_PARTY_DIR}/spdlog/include")
    target_compile_definitions(${TARGET_NAME} PRIVATE CASIOEMU_ENABLE_KEYBOARD_KI_WRITE)
    target_link_options(${TARGET_NAME} PRIVATE
        -fexceptions
        -sDISABLE_EXCEPTION_CATCHING=0
        -sALLOW_MEMORY_GROWTH=1
        -sINITIAL_MEMORY=134217728
        -sSTACK_SIZE=8388608
        "SHELL:--post-js '${CMAKE_CURRENT_SOURCE_DIR}/web/bridge.js'"
        -sEXIT_RUNTIME=0
        -sFORCE_FILESYSTEM=1
        -sMODULARIZE=1
        -sEXPORT_NAME=CasioEmuCoreModule
        "SHELL:-sEXPORTED_RUNTIME_METHODS=['FS','IDBFS','ccall','cwrap','HEAPU8']"
        "SHELL:-sEXPORTED_FUNCTIONS=['_main','_malloc','_free','_casioemu_core_set_status_indicators','_casioemu_core_set_eps_config','_casioemu_core_set_ti_dram_banks','_casioemu_core_set_model_id','_casioemu_core_init_real_rom','_casioemu_core_init_real_rom_with_flash','_casioemu_core_init_sim_rom','_casioemu_core_shutdown','_casioemu_core_start','_casioemu_core_stop','_casioemu_core_reset','_casioemu_core_is_running','_casioemu_core_cpu_time','_casioemu_core_qr_update','_casioemu_core_qr_active','_casioemu_core_qr_version','_casioemu_core_qr_revision','_casioemu_core_qr_data','_casioemu_core_button_event','_casioemu_core_sdl_key_event','_casioemu_core_bind_sdl_key','_casioemu_core_set_display_color','_casioemu_core_set_screen_shadow','_casioemu_core_set_lcd_ghosting','_casioemu_core_update_frame','_casioemu_core_frame_ptr','_casioemu_core_frame_width','_casioemu_core_frame_height','_casioemu_core_status_alpha_ptr','_casioemu_core_status_alpha_len','_casioemu_core_set_solar_voltage','_casioemu_core_set_battery_voltage','_casioemu_core_persistent_ram_size','_casioemu_core_save_persistent_ram','_casioemu_core_load_persistent_ram','_casioemu_core_snapshot_ptr','_casioemu_core_snapshot_len','_casioemu_core_save_snapshot','_casioemu_core_load_snapshot','_casioemu_core_rom_version']"
        -lidbfs.js
    )
    set_property(TARGET ${TARGET_NAME} APPEND PROPERTY LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/web/bridge.js")
    if(CASIOEMU_WEB_DEBUG_INFO)
        target_compile_options(${TARGET_NAME} PRIVATE
            -gsource-map
            -fno-omit-frame-pointer
        )
        target_link_options(${TARGET_NAME} PRIVATE
            -gsource-map
            --profiling-funcs
            -sASSERTIONS=2
            -sSAFE_HEAP=1
            -sSTACK_OVERFLOW_CHECK=2
        )
    endif()
    set_target_properties(${TARGET_NAME} PROPERTIES SUFFIX ".js")
    add_subdirectory(../frontend "${CMAKE_CURRENT_BINARY_DIR}/frontend")
elseif(ANDROID)
    target_link_libraries(${TARGET_NAME} PRIVATE log android)
    target_link_options(${TARGET_NAME} PRIVATE "-Wl,-z,max-page-size=16384")
elseif(NOT CASIOEMU_BUILD_DESKTOP)
    if(WIN32)
        target_link_libraries(${TARGET_NAME} PRIVATE ws2_32 winmm shell32 ole32)
    endif()
elseif(BUILD_EXECUTABLE)
    target_link_libraries(${TARGET_NAME} PRIVATE
        $<$<BOOL:${CASIOEMU_BUILD_IMGUI}>:SDL2::SDL2>
        $<$<BOOL:${CASIOEMU_BUILD_IMGUI}>:SDL2_image::SDL2_image-static>
        #CpuFeatures::cpu_features
        asmjit::asmjit
    )
    find_package(CURL QUIET)
    if(NOT CURL_FOUND)
        include(FetchContent)
        set(BUILD_CURL_EXE OFF CACHE BOOL "" FORCE)
        set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
        set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
        set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
        if(WIN32)
            set(CURL_USE_SCHANNEL ON CACHE BOOL "" FORCE)
        endif()
        set(CURL_USE_LIBPSL OFF CACHE BOOL "" FORCE)
        set(CURL_USE_LIBSSH2 OFF CACHE BOOL "" FORCE)
        set(CURL_ZLIB OFF CACHE STRING "" FORCE)
        set(CURL_DISABLE_LDAP ON CACHE BOOL "" FORCE)
        set(CURL_DISABLE_LDAPS ON CACHE BOOL "" FORCE)
        FetchContent_Declare(curl
            GIT_REPOSITORY https://github.com/curl/curl.git
            GIT_TAG curl-8_11_1
            GIT_SHALLOW TRUE
        )
        FetchContent_MakeAvailable(curl)
    endif()
    target_link_libraries(${TARGET_NAME} PRIVATE CURL::libcurl)
    if(WIN32)
        target_link_libraries(${TARGET_NAME} PRIVATE
            $<$<BOOL:${CASIOEMU_BUILD_IMGUI}>:SDL2::SDL2main>
            winmm
            dwmapi
            dbghelp
            shell32
            ole32
            imm32
            crypt32
            bcrypt
            ws2_32
        )
        set_target_properties(${TARGET_NAME} PROPERTIES PREFIX "")
    elseif(APPLE)
        find_library(APPKIT_FRAMEWORK AppKit)
        find_library(SECURITY_FRAMEWORK Security REQUIRED)
        target_link_libraries(${TARGET_NAME} PRIVATE
            -lpthread
            -ldl
            -lm
            ${APPKIT_FRAMEWORK}
            ${SECURITY_FRAMEWORK}
        )
    else()
        target_link_libraries(${TARGET_NAME} PRIVATE
            -Wl,--start-group
            -lpthread
            -ldl
            -lrt
            -lm
            -Wl,--end-group
        )
    endif()
else()
    target_link_libraries(${TARGET_NAME} PRIVATE
        $<$<BOOL:${CASIOEMU_BUILD_IMGUI}>:SDL2::SDL2>
        SDL2_image::SDL2_image
        #CpuFeatures::cpu_features
        asmjit::asmjit
    )
    if(ANDROID)
        target_link_libraries(${TARGET_NAME} PRIVATE log mediandk)
    endif()
endif()

if(CASIOEMU_BUILD_DESKTOP AND NOT ANDROID AND NOT IOS AND NOT CASIOEMU_WEB)
    if(CASIOEMU_BUILD_IMGUI)
        target_include_directories(${TARGET_NAME} PRIVATE ${CMAKE_SOURCE_DIR}/discord-rpc/include)
        target_link_libraries(${TARGET_NAME} PRIVATE discord-rpc)
    endif()
    target_link_libraries(${TARGET_NAME} PRIVATE sentry::sentry)
    # The vendored Sentry SDK (unlike the legacy VS NuGet 0.10.0) can
    # explicitly suppress its logger callback after a crash.
    target_compile_definitions(${TARGET_NAME} PRIVATE CASIOEMU_SENTRY_CRASH_LOG_CONTROL)
endif()

file(GLOB LOCALE_FILES "${CMAKE_CURRENT_SOURCE_DIR}/locales/*.lc")

if(NOT ANDROID AND CASIOEMU_BUILD_DESKTOP AND BUILD_EXECUTABLE AND NOT CASIOEMU_WEB)
    add_custom_command(TARGET ${TARGET_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:${TARGET_NAME}>/locales)
    foreach(FILE_PATH ${LOCALE_FILES})
        add_custom_command(TARGET ${TARGET_NAME} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${FILE_PATH}
            $<TARGET_FILE_DIR:${TARGET_NAME}>/locales/)
    endforeach()

endif()


if(NOT WIN32 AND NOT ANDROID AND NOT IOS AND NOT CASIOEMU_WEB AND NOT APPLE)
    if(BUILD_EXECUTABLE)
        target_link_options(${TARGET_NAME} PRIVATE "-static-libgcc" "-static-libstdc++")
    endif()
endif()

if(CASIOEMU_BUILD_DESKTOP AND NOT ANDROID AND NOT IOS AND NOT CASIOEMU_WEB)
    if(TARGET crashpad_handler)
        add_custom_command(TARGET ${TARGET_NAME} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:crashpad_handler>
            $<TARGET_FILE_DIR:${TARGET_NAME}>/
        )
    endif()
endif()
