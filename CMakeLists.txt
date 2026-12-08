cmake_minimum_required(VERSION 3.21)

project(GlowingMeshFix VERSION 1.1.0 LANGUAGES CXX)

set(COMMONLIBSSE_NG_DIR "" CACHE PATH "Path to a local CommonLibSSE-NG checkout")

if(NOT COMMONLIBSSE_NG_DIR AND DEFINED ENV{COMMONLIBSSE_NG_DIR})
    set(COMMONLIBSSE_NG_DIR "$ENV{COMMONLIBSSE_NG_DIR}")
endif()

if(COMMONLIBSSE_NG_DIR AND EXISTS "${COMMONLIBSSE_NG_DIR}/CMakeLists.txt")
    # Build against a local CommonLibSSE-NG clone when available.
    set(BUILD_TESTS OFF CACHE BOOL "Disable CommonLibSSE tests for plugin builds" FORCE)
    set(ENABLE_SKYRIM_VR OFF CACHE BOOL "This plugin targets Skyrim SE/AE only" FORCE)
    set(COMMONLIB_PREBUILT OFF CACHE BOOL "Build CommonLibSSE from source" FORCE)
    add_subdirectory("${COMMONLIBSSE_NG_DIR}" "${CMAKE_BINARY_DIR}/commonlibsse-ng" EXCLUDE_FROM_ALL)
    include("${COMMONLIBSSE_NG_DIR}/cmake/CommonLibSSE.cmake")
else()
    message(FATAL_ERROR "Set COMMONLIBSSE_NG_DIR to a local CommonLibSSE-NG checkout (alandtse fork, ng branch, v16.11.1+).")
endif()

add_commonlibsse_plugin(
    ${PROJECT_NAME}
    NAME "GlowingMeshFix"
    AUTHOR "micke.dahlgren"
    SOURCES
        src/main.cpp
)

target_compile_features(${PROJECT_NAME} PRIVATE cxx_std_23)
target_precompile_headers(${PROJECT_NAME} PRIVATE src/PCH.h)

if(DEFINED ENV{SKYRIM_MODS_FOLDER} AND IS_DIRECTORY "$ENV{SKYRIM_MODS_FOLDER}")
    set(OUTPUT_FOLDER "$ENV{SKYRIM_MODS_FOLDER}/${PROJECT_NAME}")
elseif(DEFINED ENV{SKYRIM_FOLDER} AND IS_DIRECTORY "$ENV{SKYRIM_FOLDER}/Data")
    set(OUTPUT_FOLDER "$ENV{SKYRIM_FOLDER}/Data")
endif()

if(DEFINED OUTPUT_FOLDER)
    set(DLL_FOLDER "${OUTPUT_FOLDER}/SKSE/Plugins")
    message(STATUS "SKSE plugin output folder: ${DLL_FOLDER}")

    add_custom_command(
        TARGET ${PROJECT_NAME}
        POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "${DLL_FOLDER}"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:${PROJECT_NAME}>" "${DLL_FOLDER}/$<TARGET_FILE_NAME:${PROJECT_NAME}>"
        VERBATIM
    )

    add_custom_command(
        TARGET ${PROJECT_NAME}
        POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_PDB_FILE:${PROJECT_NAME}>" "${DLL_FOLDER}/$<TARGET_PDB_FILE_NAME:${PROJECT_NAME}>"
        COMMAND_EXPAND_LISTS
        VERBATIM
    )
endif()
