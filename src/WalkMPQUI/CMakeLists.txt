project(WalkMPQUI)

include(${CMAKE_SOURCE_DIR}/cmake/FetchFilesInFolder.cmake)

# build
FetchFilesInFolder(HDRS "Include")
FetchFilesInFolder(SRCS "Source")

add_executable(
        ${PROJECT_NAME} WIN32
        ${HDRS}
        ${SRCS}
        Source/Resources/Resources.rc
)

set_property(SOURCE Source/Resources/Resources.rc APPEND PROPERTY OBJECT_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/Source/Resources/WalkMPQUI.manifest)

target_precompile_headers(
        ${PROJECT_NAME} PRIVATE
        Include/Headers.h
)

target_include_directories(${PROJECT_NAME} PRIVATE
        ${CMAKE_SOURCE_DIR}/deps
        ${CMAKE_CURRENT_SOURCE_DIR}/Include
)

target_link_libraries(${PROJECT_NAME} PRIVATE
        MpqCore
        imgui
        d3d9
        ole32
)

target_compile_options(${PROJECT_NAME} PRIVATE
        /utf-8
        $<$<CONFIG:Release>:/Zi>
)

# manifest comes from Resources.rc
target_link_options(${PROJECT_NAME} PRIVATE
        /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup /MANIFEST:NO
        $<$<CONFIG:Release>:/DEBUG /OPT:REF /OPT:ICF>
)

add_dependencies(${PROJECT_NAME} WalkMPQ)
