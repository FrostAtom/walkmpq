project(MpqCore)

include(${CMAKE_SOURCE_DIR}/cmake/FetchFilesInFolder.cmake)

find_package(Boost REQUIRED)
find_package(fmt CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(rapidfuzz CONFIG REQUIRED)
find_package(SPNG CONFIG REQUIRED)
find_package(Stb REQUIRED)
find_path(DRLIBS_INCLUDE_DIRS "dr_mp3.h" REQUIRED)
find_path(TINYGLTF_INCLUDE_DIRS "tiny_gltf.h" REQUIRED)
find_package(StormLib CONFIG REQUIRED)
find_package(uni-algo CONFIG REQUIRED)
find_package(unofficial-libsquish CONFIG REQUIRED)
find_package(unofficial-sqlite3 CONFIG REQUIRED)

FetchFilesInFolder(HDRS "Include")
FetchFilesInFolder(SRCS "Source")

add_library(
        ${PROJECT_NAME} STATIC
        ${HDRS}
        ${SRCS}
)

target_precompile_headers(
        ${PROJECT_NAME} PRIVATE
        Include/MpqCore/Headers.h
)

target_include_directories(${PROJECT_NAME} PUBLIC
        ${Boost_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/Include
)

target_include_directories(${PROJECT_NAME} PRIVATE
        ${Stb_INCLUDE_DIR}
        ${DRLIBS_INCLUDE_DIRS}
        ${TINYGLTF_INCLUDE_DIRS}
)

target_link_libraries(${PROJECT_NAME} PUBLIC
        fmt::fmt
        nlohmann_json::nlohmann_json
        StormLib::storm
        uni-algo::uni-algo
        unofficial::sqlite3::sqlite3
)

target_link_libraries(${PROJECT_NAME} PRIVATE
        rapidfuzz::rapidfuzz
        $<IF:$<TARGET_EXISTS:spng::spng>,spng::spng,spng::spng_static>
        unofficial::libsquish::squish
)

target_compile_definitions(${PROJECT_NAME} PUBLIC
        STORMLIB_NO_AUTO_LINK
)

# vcpkg's StormLib is an ANSI build (TCHAR = char) while the global flags define UNICODE;
# undo it here so StormLib.h prototypes match the library ABI.
target_compile_options(${PROJECT_NAME} PRIVATE
        /UUNICODE /U_UNICODE
        /utf-8
        $<$<CONFIG:Release>:/Zi>
)
