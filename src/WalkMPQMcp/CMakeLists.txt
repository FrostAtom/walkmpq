project(WalkMPQMcp)

include(${CMAKE_SOURCE_DIR}/cmake/FetchFilesInFolder.cmake)

# build
FetchFilesInFolder(HDRS "Include")
FetchFilesInFolder(SRCS "Source")

add_executable(
        ${PROJECT_NAME}
        ${HDRS}
        ${SRCS}
        ${CMAKE_SOURCE_DIR}/cmake/Utf8Process.manifest
)

target_precompile_headers(
        ${PROJECT_NAME} PRIVATE
        Include/Headers.h
)

target_compile_definitions(
        ${PROJECT_NAME} PRIVATE
        APP_NAME="WalkMPQMcp"
        APP_VERSION="1.0.0"
)

target_include_directories(${PROJECT_NAME} PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/Include
)

target_link_libraries(${PROJECT_NAME} PRIVATE
        MpqCore
)

target_compile_options(${PROJECT_NAME} PRIVATE
        /utf-8
        /bigobj
        $<$<CONFIG:Release>:/Zi>
)

target_link_options(${PROJECT_NAME} PRIVATE
        /SUBSYSTEM:CONSOLE
        $<$<CONFIG:Release>:/DEBUG /OPT:REF /OPT:ICF>
)
