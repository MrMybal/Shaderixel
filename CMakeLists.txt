cmake_minimum_required(VERSION 3.24)
project(Shaderixel LANGUAGES C CXX)

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/VERSION")
file(READ "${CMAKE_SOURCE_DIR}/VERSION" SX_APP_VERSION)
string(STRIP "${SX_APP_VERSION}" SX_APP_VERSION)
set(SX_TEST_APP_VERSION "" CACHE STRING "Version for isolated updater test builds; never for release packaging")
if(SX_TEST_APP_VERSION)
    if(NOT SX_BUILD_UPDATE_TESTS)
        message(FATAL_ERROR "SX_TEST_APP_VERSION requires SX_BUILD_UPDATE_TESTS")
    endif()
    set(SX_APP_VERSION "${SX_TEST_APP_VERSION}")
endif()
if(NOT SX_APP_VERSION MATCHES "^([0-9]+)\\.([0-9]+)\\.([0-9]+)")
    message(FATAL_ERROR "VERSION must start with a semantic version")
endif()
set(SX_VERSION_MAJOR "${CMAKE_MATCH_1}")
set(SX_VERSION_MINOR "${CMAKE_MATCH_2}")
set(SX_VERSION_PATCH "${CMAKE_MATCH_3}")
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Ninja must recognize /showIncludes exactly, regardless of the host VS language.
# A misdecoded localized prefix otherwise drops header dependencies and permits
# stale, ABI-incompatible objects after model/header changes. No C++ modules are used.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
if(MSVC AND CMAKE_GENERATOR MATCHES "Ninja")
    add_compile_options(/utf-8)
    foreach(language C CXX)
        set(SX_COMPILER_LAUNCHER ${CMAKE_${language}_COMPILER_LAUNCHER})
        set(CMAKE_${language}_COMPILER_LAUNCHER "${CMAKE_COMMAND}" -E env VSLANG=1033)
        if(SX_COMPILER_LAUNCHER)
            list(APPEND CMAKE_${language}_COMPILER_LAUNCHER ${SX_COMPILER_LAUNCHER})
        endif()
    endforeach()
    # Some VS installations have no English compiler resources. Probe the actual
    # bytes instead of relying on CMake's locale-dependent auto-decoding.
    file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/generated")
    file(WRITE "${CMAKE_BINARY_DIR}/generated/SXHeaderProbe.h" [=[// Dependency prefix probe
]=])
    file(WRITE "${CMAKE_BINARY_DIR}/generated/SXHeaderProbe.cpp" [=[#include "SXHeaderProbe.h"
]=])
    execute_process(COMMAND "${CMAKE_COMMAND}" -E env VSLANG=1033 "${CMAKE_CXX_COMPILER}"
        /nologo /showIncludes /c /utf-8 "/Fo${CMAKE_BINARY_DIR}/generated/SXHeaderProbe.obj"
        "${CMAKE_BINARY_DIR}/generated/SXHeaderProbe.cpp"
        OUTPUT_VARIABLE SX_INCLUDE_PROBE ERROR_VARIABLE SX_INCLUDE_PROBE_ERROR
        RESULT_VARIABLE SX_INCLUDE_PROBE_RESULT ENCODING NONE)
    if(NOT SX_INCLUDE_PROBE_RESULT EQUAL 0)
        message(FATAL_ERROR "Cannot determine MSVC header dependency prefix: ${SX_INCLUDE_PROBE_ERROR}")
    endif()
    string(APPEND SX_INCLUDE_PROBE "${SX_INCLUDE_PROBE_ERROR}")
    string(REPLACE "\r\n" "\n" SX_INCLUDE_PROBE "${SX_INCLUDE_PROBE}")
    string(REPLACE "\n" ";" SX_INCLUDE_LINES "${SX_INCLUDE_PROBE}")
    unset(SX_INCLUDE_PREFIX)
    foreach(line IN LISTS SX_INCLUDE_LINES)
        if(line MATCHES "[A-Za-z]:[/\\\\]")
            string(FIND "${line}" "${CMAKE_MATCH_0}" SX_INCLUDE_PATH_OFFSET)
            string(SUBSTRING "${line}" 0 ${SX_INCLUDE_PATH_OFFSET} SX_INCLUDE_PREFIX)
            break()
        endif()
    endforeach()
    if(NOT DEFINED SX_INCLUDE_PREFIX OR SX_INCLUDE_PREFIX STREQUAL "")
        message(FATAL_ERROR "MSVC /showIncludes returned no dependency prefix")
    endif()
    set(CMAKE_CL_SHOWINCLUDES_PREFIX "${SX_INCLUDE_PREFIX}")
endif()

if(NOT WIN32 AND NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "Shaderixel supports Windows and Linux.")
endif()

set(EXT ${CMAKE_SOURCE_DIR}/external)
set(IMGUI_DIR ${EXT}/imgui)
if(WIN32)
    set(SLANG_DIR ${EXT}/slang CACHE PATH "Slang SDK (native binaries and headers)")
    set(SX_IMGUI_PLATFORM ${IMGUI_DIR}/backends/imgui_impl_win32.cpp)
else()
    set(SLANG_DIR ${EXT}/slang-linux CACHE PATH "Slang SDK (native binaries and headers)")
    find_package(SDL2 REQUIRED CONFIG)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(SX_LINUX REQUIRED IMPORTED_TARGET lcms2 libpng libtiff-4 libwebp libheif fontconfig)
    find_package(OpenSSL REQUIRED)
    find_library(SX_GIF_LIBRARY gif REQUIRED)
    if(NOT EXISTS "${EXT}/bcdec/bcdec.h")
        message(FATAL_ERROR "Linux dependencies missing. Run: python3 tools/fetch_linux_deps.py")
    endif()
    add_compile_definitions(SX_VULKAN=1 VK_NO_PROTOTYPES)
    include_directories(${EXT}/volk ${EXT}/vulkan-headers/include)
    add_library(shaderixel_os STATIC src/platform/ProcessLinux.cpp)
    target_include_directories(shaderixel_os PUBLIC src)
    set(SX_IMGUI_PLATFORM ${IMGUI_DIR}/backends/imgui_impl_sdl2.cpp)
endif()

# ---------------------------------------------------------------- Dear ImGui
# Shaderixel patch: relative slider/drag behavior with speed modifiers (tools/patches).
file(READ ${IMGUI_DIR}/imgui_widgets.cpp SX_IMGUI_WIDGETS)
string(FIND "${SX_IMGUI_WIDGETS}" "GSXRelativeDragFrame" SX_IMGUI_PATCHED)
if(SX_IMGUI_PATCHED EQUAL -1)
    execute_process(COMMAND git apply --ignore-whitespace ${CMAKE_SOURCE_DIR}/tools/patches/imgui_relative_drag.patch
                    WORKING_DIRECTORY ${IMGUI_DIR} RESULT_VARIABLE SX_IMGUI_PATCH_RESULT)
    if(NOT SX_IMGUI_PATCH_RESULT EQUAL 0)
        message(FATAL_ERROR "Could not apply tools/patches/imgui_relative_drag.patch to ${IMGUI_DIR}")
    endif()
endif()
# Shaderixel patch: interface translation hook on the text drawing / measuring functions (tools/patches).
file(READ ${IMGUI_DIR}/imgui.cpp SX_IMGUI_CORE)
string(FIND "${SX_IMGUI_CORE}" "GSXTranslateFn" SX_IMGUI_I18N_PATCHED)
if(SX_IMGUI_I18N_PATCHED EQUAL -1)
    execute_process(COMMAND git apply --ignore-whitespace ${CMAKE_SOURCE_DIR}/tools/patches/imgui_i18n.patch
                    WORKING_DIRECTORY ${IMGUI_DIR} RESULT_VARIABLE SX_IMGUI_I18N_RESULT)
    if(NOT SX_IMGUI_I18N_RESULT EQUAL 0)
        message(FATAL_ERROR "Could not apply tools/patches/imgui_i18n.patch to ${IMGUI_DIR}")
    endif()
endif()
# Shaderixel patch: per-window text filter (Unreal-like) on the labeled widgets (tools/patches).
file(READ ${IMGUI_DIR}/imgui_widgets.cpp SX_IMGUI_WIDGETS)
string(FIND "${SX_IMGUI_WIDGETS}" "GSXFilterFn" SX_IMGUI_FILTER_PATCHED)
if(SX_IMGUI_FILTER_PATCHED EQUAL -1)
    execute_process(COMMAND git apply --ignore-whitespace ${CMAKE_SOURCE_DIR}/tools/patches/imgui_filter.patch
                    WORKING_DIRECTORY ${IMGUI_DIR} RESULT_VARIABLE SX_IMGUI_FILTER_RESULT)
    if(NOT SX_IMGUI_FILTER_RESULT EQUAL 0)
        message(FATAL_ERROR "Could not apply tools/patches/imgui_filter.patch to ${IMGUI_DIR}")
    endif()
endif()

# Shared numeric input for every slider/drag, including vertical/vector controls.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_SOURCE_DIR}/tools/patches/imgui_numeric_entry.patch")
file(READ ${IMGUI_DIR}/imgui_widgets.cpp SX_IMGUI_WIDGETS)
string(FIND "${SX_IMGUI_WIDGETS}" "SXManualNumericEntryV1" SX_IMGUI_NUMERIC_PATCHED)
if(SX_IMGUI_NUMERIC_PATCHED EQUAL -1)
    execute_process(COMMAND git apply --ignore-whitespace ${CMAKE_SOURCE_DIR}/tools/patches/imgui_numeric_entry.patch
                    WORKING_DIRECTORY ${IMGUI_DIR} RESULT_VARIABLE SX_IMGUI_NUMERIC_RESULT)
    if(NOT SX_IMGUI_NUMERIC_RESULT EQUAL 0)
        message(FATAL_ERROR "Could not apply tools/patches/imgui_numeric_entry.patch to ${IMGUI_DIR}")
    endif()
endif()

add_library(imgui STATIC
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/imgui_demo.cpp
    ${SX_IMGUI_PLATFORM}
    ${IMGUI_DIR}/misc/cpp/imgui_stdlib.cpp)
target_include_directories(imgui PUBLIC ${IMGUI_DIR} ${IMGUI_DIR}/backends ${IMGUI_DIR}/misc/cpp)
# Test engine hooks: every item drawn is reported (labels, boxes) to the search index (src/ui/Search.cpp).
target_compile_definitions(imgui PUBLIC IMGUI_DEFINE_MATH_OPERATORS IMGUI_ENABLE_TEST_ENGINE)
if(NOT WIN32)
    target_link_libraries(imgui PUBLIC SDL2::SDL2)
endif()

include(cmake/CyUI.cmake)
include(cmake/CyMCP.cmake)
include(cmake/CyModelHub.cmake)

# ---------------------------------------------------------------- xatlas (automatic UV unwrapping, MIT)
# Build a generated copy with relative diagnostic filenames; keep upstream sources untouched.
set(XA_SOURCE ${EXT}/xatlas/source/xatlas/xatlas.cpp)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${XA_SOURCE})
file(READ ${XA_SOURCE} SX_XATLAS_SOURCE)
string(REPLACE "__FILE__" "\"xatlas.cpp\"" SX_XATLAS_SOURCE "${SX_XATLAS_SOURCE}")
file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/generated)
file(WRITE ${CMAKE_BINARY_DIR}/generated/xatlas.cpp "${SX_XATLAS_SOURCE}")
add_library(xatlas STATIC ${CMAKE_BINARY_DIR}/generated/xatlas.cpp)
target_include_directories(xatlas PUBLIC ${EXT}/xatlas/source/xatlas)
if(MSVC)
    target_compile_options(xatlas PRIVATE /W0 /O2)
endif()

# ---------------------------------------------------------------- ufbx (FBX loading, MIT)
add_library(ufbx STATIC ${EXT}/ufbx/ufbx.c)
target_include_directories(ufbx PUBLIC ${EXT}/ufbx)
if(MSVC)
    target_compile_options(ufbx PRIVATE /W0 /O2)
endif()

# ---------------------------------------------------------------- LibRaw (camera RAW decoding, LGPL 2.1 / CDDL 1.0), optional
set(SX_HAVE_LIBRAW OFF)
if(EXISTS ${EXT}/LibRaw/libraw/libraw.h)
    file(GLOB_RECURSE LIBRAW_SOURCES ${EXT}/LibRaw/src/*.cpp)
    # Files #included by others (not separate translation units).
    list(FILTER LIBRAW_SOURCES EXCLUDE REGEX "src/.*_ph\\.cpp$")
    add_library(libraw STATIC ${LIBRAW_SOURCES})
    target_include_directories(libraw PUBLIC ${EXT}/LibRaw)
    target_compile_definitions(libraw PUBLIC LIBRAW_NODLL PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
    if(WIN32)
        target_link_libraries(libraw PUBLIC ws2_32)
    endif()
    if(MSVC)
        target_compile_options(libraw PRIVATE /W0 /O2 /EHsc /MP)
    endif()
    set(SX_HAVE_LIBRAW ON)
endif()

# ---------------------------------------------------------------- Slang (prebuilt)
add_library(slang SHARED IMPORTED)
if(WIN32)
    set_target_properties(slang PROPERTIES IMPORTED_LOCATION ${SLANG_DIR}/bin/slang.dll IMPORTED_IMPLIB ${SLANG_DIR}/lib/slang.lib)
else()
    find_library(SX_SLANG_LIBRARY NAMES slang PATHS ${SLANG_DIR}/lib NO_DEFAULT_PATH REQUIRED)
    set_target_properties(slang PROPERTIES IMPORTED_LOCATION "${SX_SLANG_LIBRARY}")
endif()
set_target_properties(slang PROPERTIES INTERFACE_INCLUDE_DIRECTORIES ${SLANG_DIR}/include)

# ---------------------------------------------------------------- App (one executable per GPU backend)
file(GLOB_RECURSE SX_SOURCES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/*.cpp ${CMAKE_SOURCE_DIR}/src/*.h)
list(FILTER SX_SOURCES EXCLUDE REGEX "src/gpu/Device(D3D12|Vulkan)\.cpp$")
list(FILTER SX_SOURCES EXCLUDE REGEX "src/ai/ToolSurface[.]cpp$")
if(WIN32)
    list(FILTER SX_SOURCES EXCLUDE REGEX "Linux[.]cpp$")
else()
    list(FILTER SX_SOURCES EXCLUDE REGEX "src/platform/ProcessLinux[.]cpp$")
    list(FILTER SX_SOURCES EXCLUDE REGEX "src/(platform/(Platform|Splash)|core/SysStats|io/(WicLoad|ColorMgmt|GifWriter|VideoWriter)|io/uasset/gpu_decode)[.]cpp$")
endif()

# Runtime DLLs: Slang + DXC (DXIL backend used by Slang) next to the exe.
set(WINSDK_BIN "")
file(GLOB WINSDK_BINS "C:/Program Files (x86)/Windows Kits/10/bin/10.*")
list(SORT WINSDK_BINS COMPARE NATURAL ORDER DESCENDING)
foreach(dir ${WINSDK_BINS})
    if(EXISTS "${dir}/x64/dxcompiler.dll")
        set(WINSDK_BIN "${dir}/x64")
        break()
    endif()
endforeach()

# Keep dictionaries next to both executables, including dictionary-only updates.
add_custom_target(ShaderixelLanguages ALL
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_SOURCE_DIR}/library/lang ${CMAKE_BINARY_DIR}/lang
    COMMENT "Copying interface dictionaries")

# Generate the pinned CyDoc reader and copy the complete offline export.
find_package(Python3 COMPONENTS Interpreter REQUIRED)
option(SX_BUILD_MANUAL "Build offline help (disable only to bootstrap the compiled node catalog)" ON)
if(SX_BUILD_MANUAL)
add_custom_target(ShaderixelDocumentation ALL
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/.CyDocBuild/build_manual.py
        --ensure --output-dir ${CMAKE_BINARY_DIR}
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    COMMENT "Generating and staging local CyDoc documentation")
else()
    add_custom_target(ShaderixelDocumentation)
endif()

function(sx_app target)
    if(WIN32)
        set(SX_RESOURCE ${CMAKE_SOURCE_DIR}/assets/shaderixel.rc)
    endif()
    add_executable(${target} WIN32 ${SX_SOURCES} ${ARGN} ${SX_RESOURCE})
    target_include_directories(${target} PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/sdk/include ${EXT}/stb ${EXT}/bcdec "${CMAKE_BINARY_DIR}/generated")
    target_link_libraries(${target} PRIVATE CyUI::Core CyUI::Nodes CyUI::Images CyUI::Curves CyUI::Plots CyUI::CodeEditor slang xatlas ufbx)
    if(WIN32)
        target_link_libraries(${target} PRIVATE comdlg32 shell32 shlwapi ole32 d3d11 windowscodecs advapi32 pdh)
    else()
        target_link_libraries(${target} PRIVATE shaderixel_os SDL2::SDL2 PkgConfig::SX_LINUX ${CMAKE_DL_LIBS})
        target_link_libraries(${target} PRIVATE ${SX_GIF_LIBRARY})
        set_target_properties(${target} PROPERTIES BUILD_RPATH "${SLANG_DIR}/lib" INSTALL_RPATH "$ORIGIN/lib")
    endif()
    target_link_libraries(${target} PRIVATE CyMCP::MCP ShaderixelChatController ShaderixelMcpTools)
    sx_mcp_application(${target})
    target_link_libraries(${target} PRIVATE CyModelHub::Client)
    target_compile_definitions(${target} PRIVATE
        NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE SX_APP_VERSION="${SX_APP_VERSION}"
        SX_VERSION_MAJOR=${SX_VERSION_MAJOR} SX_VERSION_MINOR=${SX_VERSION_MINOR} SX_VERSION_PATCH=${SX_VERSION_PATCH})
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /wd4100 /wd4201 /wd4324 /permissive- /utf-8 /MP)
    endif()
    if(WIN32)
      add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${SLANG_DIR}/bin/slang.dll ${SLANG_DIR}/bin/slang-compiler.dll
            ${SLANG_DIR}/bin/slang-glslang.dll ${SLANG_DIR}/bin/slang-rt.dll
            $<TARGET_FILE_DIR:${target}>)
    endif()
    add_dependencies(${target} ShaderixelExamplePlugin ShaderixelPalettePlugin ShaderixelScriptPlugins ShaderixelLanguages ShaderixelDocumentation)
    if(SX_HAVE_LIBRAW)
        target_link_libraries(${target} PRIVATE libraw)
        target_compile_definitions(${target} PRIVATE SX_LIBRAW=1)
    endif()
endfunction()

# Meshes and skin textures on the CPU: the headless CLI shares them with the editor.
file(GLOB SX_SKIN_SOURCES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/skin/*.cpp)
list(APPEND SX_SKIN_SOURCES src/mesh/Mesh.cpp src/mesh/Gltf.cpp src/mesh/Fbx.cpp src/mesh/UvUnwrap.cpp src/mesh/PhotoView.cpp
    src/mesh/MeshBake.cpp src/mesh/SurfaceAnalysis.cpp src/mesh/SurfaceStudio.cpp src/mesh/SurfaceLabels.cpp
    src/mesh/HybridRecognition.cpp src/render/Inpaint.cpp src/core/Memory.cpp)
add_executable(ShaderixelCli tools/mcp/ShaderixelCli.cpp src/core/AppPaths.cpp src/core/Json.cpp src/core/Common.cpp
    src/ai/Character.cpp src/ai/CharacterPhoto.cpp src/ai/CharacterSkin.cpp src/ai/Comfy.cpp src/ai/ModelHub.cpp src/ai/Net.cpp
    src/core/Deflate.cpp src/core/StbImpl.cpp src/io/PngWriter.cpp ${SX_SKIN_SOURCES})
target_link_libraries(ShaderixelCli PRIVATE CyMCP::MCP CyModelHub::Client xatlas ufbx)
sx_mcp_application(ShaderixelCli)
if(WIN32)
    target_link_libraries(ShaderixelCli PRIVATE shell32 ole32 crypt32)
else()
    target_link_libraries(ShaderixelCli PRIVATE OpenSSL::Crypto shaderixel_os)
endif()
target_include_directories(ShaderixelCli PRIVATE src ${EXT}/stb "${CMAKE_BINARY_DIR}/generated")
target_compile_definitions(ShaderixelCli PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE SX_APP_VERSION="${SX_APP_VERSION}")
if(MSVC)
    target_compile_options(ShaderixelCli PRIVATE /utf-8 /W4 /permissive-)
endif()

option(SX_BUILD_MCP_TESTS "Build the SDK local MCP probe used by integration tests" OFF)
if(SX_BUILD_MCP_TESTS)
    enable_testing()
    add_executable(ShaderixelMcpGatewayTests tests/McpGateway.cpp)
    target_include_directories(ShaderixelMcpGatewayTests PRIVATE src)
    target_link_libraries(ShaderixelMcpGatewayTests PRIVATE ShaderixelMcpTools)
    sx_mcp_application(ShaderixelMcpGatewayTests)
    add_test(NAME shaderixel_mcp_gateway COMMAND ShaderixelMcpGatewayTests)
    set_tests_properties(shaderixel_mcp_gateway PROPERTIES TIMEOUT 45)
    add_executable(ShaderixelMcpProbe tests/McpProbe.cpp)
    target_link_libraries(ShaderixelMcpProbe PRIVATE CyMCP::MCP)
    if(MSVC)
        target_compile_options(ShaderixelMcpProbe PRIVATE /utf-8)
        target_compile_options(ShaderixelMcpGatewayTests PRIVATE /utf-8)
    endif()
endif()

# Example plugin (sdk/examples): built into <exe dir>/plugins/Exemple with its manifest.
add_library(ShaderixelExamplePlugin SHARED ${CMAKE_SOURCE_DIR}/sdk/examples/example_plugin/example_plugin.cpp)
target_include_directories(ShaderixelExamplePlugin PRIVATE ${CMAKE_SOURCE_DIR}/sdk/include)
set_target_properties(ShaderixelExamplePlugin PROPERTIES OUTPUT_NAME "example_plugin"
    PREFIX ""
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/plugins/Exemple
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/plugins/Exemple
    RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_BINARY_DIR}/plugins/Exemple)
if(MSVC)
    target_compile_options(ShaderixelExamplePlugin PRIVATE /W4 /utf-8)
endif()
add_custom_command(TARGET ShaderixelExamplePlugin POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_SOURCE_DIR}/sdk/examples/example_plugin/plugin.json ${CMAKE_BINARY_DIR}/plugins/Exemple/plugin.json)
# Script plugin example: copied at every build (no compilation step to trigger it).
add_custom_target(ShaderixelScriptPlugins ALL
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/sdk/examples/script_plugin ${CMAKE_BINARY_DIR}/plugins/ExempleScript)

# Palette plugin (shipped): dominant colors of the active layer.
add_library(ShaderixelPalettePlugin SHARED ${CMAKE_SOURCE_DIR}/sdk/examples/palette_plugin/palette_plugin.cpp)
target_include_directories(ShaderixelPalettePlugin PRIVATE ${CMAKE_SOURCE_DIR}/sdk/include)
set_target_properties(ShaderixelPalettePlugin PROPERTIES OUTPUT_NAME "palette_plugin"
    PREFIX ""
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/plugins/Palette
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/plugins/Palette
    RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_BINARY_DIR}/plugins/Palette)
if(MSVC)
    target_compile_options(ShaderixelPalettePlugin PRIVATE /W4 /utf-8)
endif()
add_custom_command(TARGET ShaderixelPalettePlugin POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_SOURCE_DIR}/sdk/examples/palette_plugin/plugin.json ${CMAKE_BINARY_DIR}/plugins/Palette/plugin.json)

# D3D12
if(WIN32)
sx_app(Shaderixel ${CMAKE_SOURCE_DIR}/src/gpu/DeviceD3D12.cpp ${IMGUI_DIR}/backends/imgui_impl_dx12.cpp)
target_link_libraries(Shaderixel PRIVATE d3d12 dxgi dxguid)
if(WINSDK_BIN)
    add_custom_command(TARGET Shaderixel POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${WINSDK_BIN}/dxcompiler.dll" "${WINSDK_BIN}/dxil.dll"
            $<TARGET_FILE_DIR:Shaderixel>)
else()
    message(WARNING "dxcompiler.dll not found in Windows SDK; Slang DXIL output will fail at runtime.")
endif()
endif()

# Vulkan (headers + volk loader; no SDK needed at runtime beyond the driver's vulkan-1.dll)
if(EXISTS ${EXT}/vulkan-headers/include/vulkan/vulkan.h AND EXISTS ${EXT}/volk/volk.c)
    if(WIN32)
        set(SX_VULKAN_TARGET ShaderixelVk)
        set(SX_VULKAN_PLATFORM VK_USE_PLATFORM_WIN32_KHR)
    else()
        set(SX_VULKAN_TARGET Shaderixel)
    endif()
    sx_app(${SX_VULKAN_TARGET} ${CMAKE_SOURCE_DIR}/src/gpu/DeviceVulkan.cpp ${EXT}/volk/volk.c ${IMGUI_DIR}/backends/imgui_impl_vulkan.cpp)
    target_include_directories(${SX_VULKAN_TARGET} PRIVATE ${EXT}/vulkan-headers/include ${EXT}/volk)
    target_compile_definitions(${SX_VULKAN_TARGET} PRIVATE SX_VULKAN=1 ${SX_VULKAN_PLATFORM} VK_NO_PROTOTYPES IMGUI_IMPL_VULKAN_USE_VOLK)
    if(NOT WIN32)
        target_link_options(Shaderixel PRIVATE -Wl,--disable-new-dtags)
        target_link_options(ShaderixelCli PRIVATE -Wl,--disable-new-dtags)
        set_target_properties(ShaderixelCli PROPERTIES INSTALL_RPATH "$ORIGIN/lib")
        install(TARGETS Shaderixel ShaderixelCli RUNTIME DESTINATION .)
        add_custom_target(ShaderixelLinuxContent ALL
            COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/lib
            COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/shaders ${CMAKE_BINARY_DIR}/shaders
            COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/tools/ai ${CMAKE_BINARY_DIR}/ai
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_SOURCE_DIR}/assets/logo.png ${CMAKE_BINARY_DIR}/logo.png)
        file(GLOB SX_SLANG_RUNTIME "${SLANG_DIR}/lib/libslang*.so*")
        foreach(runtime IN LISTS SX_SLANG_RUNTIME)
            if(NOT runtime MATCHES "llvm|[.]debug$")
                add_custom_command(TARGET ShaderixelLinuxContent POST_BUILD
                    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${runtime}" "${CMAKE_BINARY_DIR}/lib/")
            endif()
        endforeach()
        foreach(folder functions templates scenes smartmaterials swatches layouts IA)
            if(IS_DIRECTORY "${CMAKE_SOURCE_DIR}/library/${folder}")
                add_custom_command(TARGET ShaderixelLinuxContent POST_BUILD
                    COMMAND ${CMAKE_COMMAND} -E copy_directory
                        "${CMAKE_SOURCE_DIR}/library/${folder}" "${CMAKE_BINARY_DIR}/${folder}")
            endif()
        endforeach()
        add_dependencies(Shaderixel ShaderixelLinuxContent)
    endif()
else()
    message(STATUS "Vulkan headers/volk not found in external/: ShaderixelVk not built.")
endif()
if(MSVC)
    target_compile_options(imgui PRIVATE /utf-8 /MP)
    set_source_files_properties(${IMGUI_DIR}/backends/imgui_impl_dx12.cpp ${IMGUI_DIR}/backends/imgui_impl_vulkan.cpp ${EXT}/volk/volk.c
        PROPERTIES COMPILE_OPTIONS "/W0")
endif()

# Optional headless interaction tests: no native input devices or GPU are used.
option(SX_BUILD_UI_TESTS "Build Shaderixel's CyUI integration tests" OFF)
if(SX_BUILD_UI_TESTS)
    enable_testing()
    add_executable(ShaderixelTextureExportTests tests/TextureExport.cpp tests/TextCarets.cpp src/io/TextureExportPlan.cpp src/io/TextRaster.cpp
        src/core/Common.cpp src/mesh/Mesh.cpp src/mesh/MeshTileSize.cpp src/mesh/UvUnwrap.cpp)
    target_include_directories(ShaderixelTextureExportTests PRIVATE ${CMAKE_SOURCE_DIR}/src ${IMGUI_DIR} ${EXT}/stb)
    target_compile_definitions(ShaderixelTextureExportTests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_link_libraries(ShaderixelTextureExportTests PRIVATE xatlas)
    target_compile_options(ShaderixelTextureExportTests PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
    add_test(NAME shaderixel_texture_export COMMAND ShaderixelTextureExportTests)
    add_test(NAME shaderixel_text COMMAND ShaderixelTextureExportTests text)
    add_executable(ShaderixelUiTests tests/CyUiIntegration.cpp
        src/ui/CodeEdit.cpp src/ui/Theme.cpp src/ui/ToneCurve.cpp src/ui/Dimensions.cpp src/ui/BlendIf.cpp
        tests/NumericEntry.cpp tests/Documentation.cpp src/ui/Documentation.cpp)
    target_include_directories(ShaderixelUiTests PRIVATE ${CMAKE_SOURCE_DIR}/src)
    target_compile_definitions(ShaderixelUiTests PRIVATE NOMINMAX IMGUI_DEFINE_MATH_OPERATORS)
    target_link_libraries(ShaderixelUiTests PRIVATE CyUI::Core CyUI::CodeEditor CyUI::Images CyUI::Nodes CyUI::Curves CyUI::Plots)
    if(WIN32)
        target_link_libraries(ShaderixelUiTests PRIVATE shlwapi)
    endif()
    if(MSVC)
        target_compile_options(ShaderixelUiTests PRIVATE /utf-8 /EHsc)
    endif()
    add_test(NAME shaderixel_cyui_interactions COMMAND ShaderixelUiTests)
endif()

option(SX_BUILD_PROJECT_TESTS "Build project persistence and mesh import tests" OFF)
option(SX_BUILD_MODELHUB_TESTS "Build the application model catalogue integration tests" OFF)
if(SX_BUILD_MODELHUB_TESTS)
    enable_testing()
    add_executable(ShaderixelModelHubTests tests/ModelHub.cpp src/ai/ModelHub.cpp)
    target_include_directories(ShaderixelModelHubTests PRIVATE src)
    target_link_libraries(ShaderixelModelHubTests PRIVATE CyModelHub::Client)
    if(MSVC)
        target_compile_options(ShaderixelModelHubTests PRIVATE /utf-8 /EHsc)
    endif()
    set(SX_CYMODELHUB_TEST_SERVICE "${SX_CYMODELHUB_SOURCE_DIR}/build/release/CyModelHubService${CMAKE_EXECUTABLE_SUFFIX}"
        CACHE FILEPATH "Existing CyModelHub service used only with isolated test profiles")
    add_test(NAME shaderixel_modelhub COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_SOURCE_DIR}/tools/test_modelhub.py" --probe "$<TARGET_FILE:ShaderixelModelHubTests>"
        --service "${SX_CYMODELHUB_TEST_SERVICE}" --output "${CMAKE_BINARY_DIR}/modelhub-results.json")
    set_tests_properties(shaderixel_modelhub PROPERTIES TIMEOUT 240)
    add_test(NAME shaderixel_subject_shared_path COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_SOURCE_DIR}/tests/test_subject_shared_path.py")
endif()
if(SX_BUILD_PROJECT_TESTS)
    enable_testing()
    add_executable(ShaderixelProjectTests tests/ProjectPersistence.cpp
        src/doc/ProjectContainer.cpp src/doc/MeshFile.cpp src/core/Json.cpp src/core/Common.cpp
        src/core/Deflate.cpp src/core/StbImpl.cpp src/ai/Net.cpp
        src/mesh/Mesh.cpp src/mesh/Gltf.cpp src/mesh/Fbx.cpp src/mesh/UvUnwrap.cpp)
    target_include_directories(ShaderixelProjectTests PRIVATE ${CMAKE_SOURCE_DIR}/src ${EXT}/stb)
    target_compile_definitions(ShaderixelProjectTests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_compile_options(ShaderixelProjectTests PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
    target_link_libraries(ShaderixelProjectTests PRIVATE xatlas ufbx CyMCP::Http)
    add_test(NAME shaderixel_project_persistence COMMAND ShaderixelProjectTests)
    add_executable(ShaderixelUnrealExportTests tests/UnrealEffectExport.cpp
        src/doc/EffectGraph.cpp src/core/Json.cpp src/core/Common.cpp)
    target_include_directories(ShaderixelUnrealExportTests PRIVATE src)
    target_compile_definitions(ShaderixelUnrealExportTests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_compile_options(ShaderixelUnrealExportTests PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
    add_test(NAME shaderixel_unreal_effect_export COMMAND ShaderixelUnrealExportTests)
    add_test(NAME shaderixel_character_packs COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_SOURCE_DIR}/tests/test_character.py" "$<TARGET_FILE:ShaderixelCli>")
    set_tests_properties(shaderixel_character_packs PROPERTIES TIMEOUT 300)
    if(EXISTS "${SLANG_DIR}/bin/slangc${CMAKE_EXECUTABLE_SUFFIX}")
        add_test(NAME shaderixel_character_slang COMMAND "${Python3_EXECUTABLE}" -B
            "${CMAKE_SOURCE_DIR}/tests/test_character_slang.py" "${SLANG_DIR}/bin/slangc${CMAKE_EXECUTABLE_SUFFIX}")
    endif()
    set(SX_BAKE_SOURCES src/mesh/MeshBake.cpp src/mesh/PhotoView.cpp src/mesh/SurfaceAnalysis.cpp src/mesh/SurfaceStudio.cpp
        src/mesh/SurfaceLabels.cpp src/mesh/HybridRecognition.cpp src/core/Json.cpp src/core/Common.cpp src/core/Memory.cpp)
    add_executable(ShaderixelBakeTests tests/MeshBake.cpp ${SX_BAKE_SOURCES})
    target_include_directories(ShaderixelBakeTests PRIVATE ${CMAKE_SOURCE_DIR}/src)
    target_compile_definitions(ShaderixelBakeTests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_compile_options(ShaderixelBakeTests PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
    add_test(NAME shaderixel_bake_picking COMMAND ShaderixelBakeTests)
    add_executable(ShaderixelPhotoCameraTests tests/PhotoCamera.cpp ${SX_BAKE_SOURCES})
    target_include_directories(ShaderixelPhotoCameraTests PRIVATE ${CMAKE_SOURCE_DIR}/src)
    target_compile_definitions(ShaderixelPhotoCameraTests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_compile_options(ShaderixelPhotoCameraTests PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
    add_test(NAME shaderixel_photo_camera COMMAND ShaderixelPhotoCameraTests)
    add_executable(ShaderixelSkinTests tests/Skin.cpp ${SX_SKIN_SOURCES} src/io/PngWriter.cpp src/ai/Net.cpp
        src/core/Json.cpp src/core/Common.cpp src/core/Deflate.cpp src/core/StbImpl.cpp)
    target_include_directories(ShaderixelSkinTests PRIVATE ${CMAKE_SOURCE_DIR}/src ${EXT}/stb ${EXT}/ufbx)
    target_link_libraries(ShaderixelSkinTests PRIVATE xatlas ufbx)
    if(NOT WIN32)
        target_link_libraries(ShaderixelSkinTests PRIVATE OpenSSL::Crypto shaderixel_os CyMCP::Http)
    endif()
    target_compile_definitions(ShaderixelSkinTests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_compile_options(ShaderixelSkinTests PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
    foreach(part project flatten fill review maps clean mix)
        add_test(NAME shaderixel_skin_${part} COMMAND ShaderixelSkinTests ${part})
    endforeach()
endif()

option(SX_BUILD_UPDATE_TESTS "Build CyInstaller process adapter tests" OFF)
option(SX_BUILD_LINUX_TESTS "Build Linux codec and Unicode path tests" OFF)
if(SX_BUILD_LINUX_TESTS AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    enable_testing()
    add_executable(ShaderixelLinuxTests tests/Linux.cpp
        src/core/Common.cpp src/core/Json.cpp src/core/AppPaths.cpp src/core/Deflate.cpp src/core/StbImpl.cpp
        src/io/WicLoadLinux.cpp src/io/ColorMgmtLinux.cpp src/io/ColorMgmtCommon.cpp
        src/io/GifWriterLinux.cpp src/io/VideoWriterLinux.cpp src/io/TextRaster.cpp src/io/uasset/gpu_decodeLinux.cpp)
    target_include_directories(ShaderixelLinuxTests PRIVATE src ${EXT}/stb ${EXT}/bcdec)
    target_link_libraries(ShaderixelLinuxTests PRIVATE shaderixel_os PkgConfig::SX_LINUX ${SX_GIF_LIBRARY} CyMCP::Platform)
    add_test(NAME shaderixel_linux_codecs COMMAND ShaderixelLinuxTests)
endif()
if(SX_BUILD_UPDATE_TESTS)
    enable_testing()
    add_executable(ShaderixelUpdateTests tests/CyInstallerAdapter.cpp src/core/Updates.cpp src/core/AppPaths.cpp src/core/Json.cpp src/core/Common.cpp)
    target_include_directories(ShaderixelUpdateTests PRIVATE ${CMAKE_SOURCE_DIR}/src)
    target_compile_definitions(ShaderixelUpdateTests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN SX_APP_VERSION="${SX_APP_VERSION}")
    target_link_libraries(ShaderixelUpdateTests PRIVATE CyMCP::Platform)
    if(WIN32)
        target_link_libraries(ShaderixelUpdateTests PRIVATE shell32 ole32)
    else()
        target_link_libraries(ShaderixelUpdateTests PRIVATE shaderixel_os SDL2::SDL2)
    endif()
    if(MSVC)
        target_compile_options(ShaderixelUpdateTests PRIVATE /utf-8)
    endif()
    add_executable(ShaderixelCyInstallerFixture tests/CyInstallerFixture.cpp src/core/Json.cpp src/core/Common.cpp)
    target_include_directories(ShaderixelCyInstallerFixture PRIVATE ${CMAKE_SOURCE_DIR}/src)
    target_compile_definitions(ShaderixelCyInstallerFixture PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    if(MSVC)
        target_compile_options(ShaderixelCyInstallerFixture PRIVATE /utf-8)
    endif()
    add_test(NAME shaderixel_updates COMMAND ShaderixelUpdateTests $<TARGET_FILE:ShaderixelCyInstallerFixture>)
endif()
