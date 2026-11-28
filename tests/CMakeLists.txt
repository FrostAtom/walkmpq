project(WalkMPQTests)

include(${CMAKE_SOURCE_DIR}/cmake/FetchFilesInFolder.cmake)

find_package(Boost REQUIRED COMPONENTS unit_test_framework)

FetchFilesInFolder(SRCS "Source")

set(MCP_DIR ${CMAKE_SOURCE_DIR}/src/WalkMPQMcp)

add_executable(
        ${PROJECT_NAME}
        ${SRCS}
        ${MCP_DIR}/Source/Encode.cpp
        ${MCP_DIR}/Source/Mcp.cpp
        ${MCP_DIR}/Source/Session.cpp
        ${MCP_DIR}/Source/Tools.cpp
        ${CMAKE_SOURCE_DIR}/cmake/Utf8Process.manifest
)

target_precompile_headers(
        ${PROJECT_NAME} PRIVATE
        ${MCP_DIR}/Include/Headers.h
        <boost/test/unit_test.hpp>
)

# BOOST_TEST_MODULE has to be defined before unit_test.hpp, which the PCH would include first.
set_source_files_properties(Source/Main.cpp PROPERTIES SKIP_PRECOMPILE_HEADERS ON)

target_include_directories(${PROJECT_NAME} PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/Source
        ${MCP_DIR}/Include
)

target_link_libraries(${PROJECT_NAME} PRIVATE
        MpqCore
        Boost::unit_test_framework
)

target_compile_definitions(${PROJECT_NAME} PRIVATE
        WALKMPQ_MCP_EXE="$<TARGET_FILE:WalkMPQMcp>"
        WALKMPQ_CLI_EXE="$<TARGET_FILE:WalkMPQ>"
        WALKMPQ_UI_EXE="$<TARGET_FILE:WalkMPQUI>"
)

# The fixture builds its archives with StormLib, an ANSI build; see src/MpqCore/CMakeLists.txt.
target_compile_options(${PROJECT_NAME} PRIVATE
        /UUNICODE /U_UNICODE
        /utf-8
        /bigobj
)

target_link_options(${PROJECT_NAME} PRIVATE
        /SUBSYSTEM:CONSOLE
)

add_dependencies(${PROJECT_NAME} WalkMPQ WalkMPQMcp WalkMPQUI)

add_test(NAME ${PROJECT_NAME} COMMAND ${PROJECT_NAME} --log_level=error)
