set(SX_CYMCP_SOURCE_DIR "${CMAKE_SOURCE_DIR}/../CyMCPSDK" CACHE PATH "Local CyMCPSDK source checkout")
set(SX_CYMCP_PIN "721df76c33e49d7d7b05bb55dc388e2b2207184b")
option(CYMCP_BUILD_CODE_MODE "Embed the optional CyMCPSDK JavaScript engine" ON)

# Add only the modules used by the editor. Local models use existing model servers.
set(CYMCP_BUILD_HTTP ON)
set(CYMCP_BUILD_PLATFORM ON)
set(CYMCP_BUILD_MCP ON)
set(CYMCP_BUILD_AI ON)
set(CYMCP_BUILD_CHAT_UI OFF)
set(CYMCP_BUILD_LOCAL OFF)
set(CYMCP_BUILD_EXAMPLES OFF)
set(CYMCP_BUILD_TESTS OFF)
set(CYMCP_BUILD_BENCHMARKS OFF)
set(CYMCP_BUILD_CHAT_APP OFF)

if(EXISTS "${SX_CYMCP_SOURCE_DIR}/CMakeLists.txt")
    get_filename_component(SX_CYMCP_SOURCE_DIR "${SX_CYMCP_SOURCE_DIR}" REALPATH)
    # SDK 0.7.4+ uses libcurl. Prefer its local Windows development install when
    # present; explicit CURL_ROOT/CURL_DIR choices continue to take precedence.
    if(WIN32 AND NOT DEFINED CURL_ROOT AND NOT DEFINED CURL_DIR AND
       EXISTS "${SX_CYMCP_SOURCE_DIR}/.tools/curl/windows-x64/lib/cmake/CURL/CURLConfig.cmake")
        set(CURL_ROOT "${SX_CYMCP_SOURCE_DIR}/.tools/curl/windows-x64")
    endif()
    add_subdirectory("${SX_CYMCP_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/cymcp" EXCLUDE_FROM_ALL)
else()
    include(FetchContent)
    FetchContent_Declare(shaderixel_cymcp GIT_REPOSITORY https://github.com/MrMybal/CyMCPSDK.git
        GIT_TAG "${SX_CYMCP_PIN}")
    FetchContent_MakeAvailable(shaderixel_cymcp)
    set(SX_CYMCP_SOURCE_DIR "${shaderixel_cymcp_SOURCE_DIR}")
endif()

if(NOT TARGET CyMCP::Insight OR NOT EXISTS "${SX_CYMCP_SOURCE_DIR}/Docs/DocumentationIndex.md")
    message(FATAL_ERROR "Shaderixel requires CyMCPSDK 0.8.0 or later")
endif()

function(sx_mcp_application target)
    cymcp_insight_application(${target})
endfunction()

# Keep the optional interpreter's compile definitions on the integration module.
# Toggling Code Mode must not recompile the editor's unrelated GPU/format code.
add_library(ShaderixelMcpTools STATIC "${CMAKE_SOURCE_DIR}/src/ai/ToolSurface.cpp")
target_include_directories(ShaderixelMcpTools PUBLIC "${CMAKE_SOURCE_DIR}/src")
target_link_libraries(ShaderixelMcpTools PUBLIC CyMCP::Core PRIVATE CyMCP::Insight)
if(CYMCP_BUILD_CODE_MODE)
    target_link_libraries(ShaderixelMcpTools PRIVATE CyMCP::CodeMode)
    set_source_files_properties("${CMAKE_SOURCE_DIR}/src/ui/AiPanel.cpp"
        "${CMAKE_SOURCE_DIR}/tests/McpGateway.cpp" PROPERTIES COMPILE_DEFINITIONS CYMCP_HAS_CODE_MODE=1)
endif()
if(MSVC)
    target_compile_options(ShaderixelMcpTools PRIVATE /utf-8)
endif()

execute_process(COMMAND "${GIT_EXECUTABLE}" -c "safe.directory=${SX_CYMCP_SOURCE_DIR}"
    -C "${SX_CYMCP_SOURCE_DIR}" rev-parse HEAD
    OUTPUT_VARIABLE SX_CYMCP_REVISION OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${GIT_EXECUTABLE}" -c "safe.directory=${SX_CYMCP_SOURCE_DIR}"
    -C "${SX_CYMCP_SOURCE_DIR}" status --porcelain --untracked-files=no
    OUTPUT_VARIABLE SX_CYMCP_CHANGES OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
if(SX_CYMCP_CHANGES)
    string(APPEND SX_CYMCP_REVISION "-dirty")
endif()
message(STATUS "Shaderixel CyMCPSDK source revision: ${SX_CYMCP_REVISION}")
# Shaderixel's locked CyUI lacks the SDK panel's message composer and image
# types. Reuse the UI-independent controller, which owns Conversation and I/O.
add_library(ShaderixelChatController STATIC "${SX_CYMCP_SOURCE_DIR}/src/chat_controller.cpp")
target_link_libraries(ShaderixelChatController PUBLIC CyMCP::AI)
if(MSVC)
    target_compile_options(ShaderixelChatController PRIVATE /utf-8)
endif()
file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/generated")
file(CONFIGURE OUTPUT "${CMAKE_BINARY_DIR}/generated/ShaderixelMcpVersion.h"
    CONTENT "#pragma once\n#define SX_CYMCP_REVISION \"@SX_CYMCP_REVISION@\"\n" @ONLY)
set(SX_CYMCP_NOTICES "${CMAKE_BINARY_DIR}/cymcp-licenses")
foreach(notice IN ITEMS LICENSE THIRD_PARTY_NOTICES.md third_party/nlohmann/LICENSE.MIT
        third_party/httplib/LICENSE third_party/picosha2/LICENSE third_party/curl/COPYING)
    configure_file("${SX_CYMCP_SOURCE_DIR}/${notice}" "${SX_CYMCP_NOTICES}/${notice}" COPYONLY)
endforeach()
if(CYMCP_BUILD_CODE_MODE)
    get_target_property(SX_QUICKJS_SOURCES cymcp_js_engine SOURCES)
    list(GET SX_QUICKJS_SOURCES 0 SX_QUICKJS_SOURCE)
    get_filename_component(SX_QUICKJS_DIRECTORY "${SX_QUICKJS_SOURCE}" DIRECTORY)
    configure_file("${SX_QUICKJS_DIRECTORY}/LICENSE" "${SX_CYMCP_NOTICES}/QuickJS-NG-MIT.txt" COPYONLY)
endif()
if(CYMCP_ENABLE_INSIGHT)
    configure_file("${SX_CYMCP_SOURCE_DIR}/third_party/cyinsightlib/LICENSE"
        "${SX_CYMCP_NOTICES}/CyInsightLib-MIT.txt" COPYONLY)
endif()
