# Follow the SDK integration: prefer a sibling source checkout, with a pinned Git fallback.
string(JSON SX_CYMODELHUB_PIN GET "${SX_DEPENDENCIES}" cymodelhub revision)
set(SX_CYMODELHUB_SOURCE_DIR "${CMAKE_SOURCE_DIR}/../CyModelHub" CACHE PATH "Local CyModelHub sources")
set(CYMODELHUB_BUILD_SERVICE OFF CACHE BOOL "" FORCE)
set(CYMODELHUB_BUILD_APP OFF CACHE BOOL "" FORCE)
set(CYMODELHUB_BUILD_TESTS OFF CACHE BOOL "" FORCE)
if(EXISTS "${SX_CYMODELHUB_SOURCE_DIR}/CMakeLists.txt")
    get_filename_component(SX_CYMODELHUB_SOURCE_DIR "${SX_CYMODELHUB_SOURCE_DIR}" REALPATH)
    add_subdirectory("${SX_CYMODELHUB_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/cymodelhub" EXCLUDE_FROM_ALL)
else()
    include(FetchContent)
    FetchContent_Declare(shaderixel_cymodelhub
        GIT_REPOSITORY https://github.com/MrMybal/CyModelHub.git GIT_TAG "${SX_CYMODELHUB_PIN}")
    FetchContent_MakeAvailable(shaderixel_cymodelhub)
    set(SX_CYMODELHUB_SOURCE_DIR "${shaderixel_cymodelhub_SOURCE_DIR}")
endif()
execute_process(COMMAND "${GIT_EXECUTABLE}" -c "safe.directory=${SX_CYMODELHUB_SOURCE_DIR}"
    -C "${SX_CYMODELHUB_SOURCE_DIR}" rev-parse HEAD
    OUTPUT_VARIABLE SX_CYMODELHUB_REVISION OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${GIT_EXECUTABLE}" -c "safe.directory=${SX_CYMODELHUB_SOURCE_DIR}"
    -C "${SX_CYMODELHUB_SOURCE_DIR}" status --porcelain --untracked-files=no
    OUTPUT_VARIABLE SX_CYMODELHUB_CHANGES OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
if(SX_CYMODELHUB_CHANGES)
    string(APPEND SX_CYMODELHUB_REVISION "-dirty")
endif()
message(STATUS "Shaderixel CyModelHub client sources: ${SX_CYMODELHUB_REVISION}")
set(SX_CYMODELHUB_PROVENANCE "revision=${SX_CYMODELHUB_REVISION}\n")
foreach(source CMakeLists.txt include/cymodelhub/client.hpp src/client.cpp src/platform.cpp src/platform.hpp
        third_party/nlohmann/json.hpp)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${SX_CYMODELHUB_SOURCE_DIR}/${source}")
    file(SHA256 "${SX_CYMODELHUB_SOURCE_DIR}/${source}" source_hash)
    string(APPEND SX_CYMODELHUB_PROVENANCE "${source_hash}  ${source}\n")
endforeach()
file(WRITE "${CMAKE_BINARY_DIR}/generated/ShaderixelModelHubSources.txt" "${SX_CYMODELHUB_PROVENANCE}")
foreach(notice LICENSE-MIT third_party/nlohmann/LICENSE.MIT)
    configure_file("${SX_CYMODELHUB_SOURCE_DIR}/${notice}"
        "${CMAKE_BINARY_DIR}/cymodelhub-licenses/${notice}" COPYONLY)
endforeach()
