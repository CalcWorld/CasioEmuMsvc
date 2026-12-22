find_program(NODE_EXECUTABLE NAMES node REQUIRED)
find_program(NPM_EXECUTABLE NAMES npm.cmd npm REQUIRED)

# Keep Vite output separate from the developer's frontend/dist and other build trees.
set(dist "${CMAKE_CURRENT_BINARY_DIR}/dist")
set(bundle "${CMAKE_CURRENT_BINARY_DIR}/FrontendData.inc")
set(installed "${CMAKE_CURRENT_SOURCE_DIR}/node_modules/.casioemu-installed")
add_custom_command(OUTPUT "${installed}"
    COMMAND "${NPM_EXECUTABLE}" ci --prefer-offline --no-audit --no-fund
    COMMAND "${CMAKE_COMMAND}" -E touch "${installed}"
    DEPENDS package.json package-lock.json
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    COMMENT "Installing frontend dependencies" VERBATIM)

file(GLOB_RECURSE inputs CONFIGURE_DEPENDS "packages/*" "public/*" "../CasioEmuMsvc/locales/*.lc")
# A removed source no longer appears in DEPENDS. Track the list itself as well.
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/frontend-inputs.txt" CONTENT "${inputs}")
add_custom_command(OUTPUT "${bundle}"
    COMMAND "${NPM_EXECUTABLE}" run build -- --outDir "${dist}" --emptyOutDir
    COMMAND "${NODE_EXECUTABLE}" embed.mjs "${dist}" "${bundle}"
    DEPENDS "${installed}" "${CMAKE_CURRENT_BINARY_DIR}/frontend-inputs.txt"
            ${inputs} index.html vite.config.ts tsconfig.json embed.mjs ../CasioEmuMsvc/icon.ico
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    COMMENT "Building and compressing the embedded frontend" VERBATIM)

add_library(CasioFrontend STATIC ../CasioEmuMsvc/src/Server/FrontendAssets.cpp "${bundle}")
target_compile_features(CasioFrontend PRIVATE cxx_std_20)
target_include_directories(CasioFrontend PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" "../CasioEmuMsvc/src")
target_link_libraries(CasioFrontend PRIVATE zlibstatic)
