cmake_minimum_required(VERSION 3.21)
project(foo_mpd CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(mpd_core STATIC src/mpd_client.cpp src/favorites.cpp)

if(NOT WIN32)
    # The foobar2000 component only builds on Windows; elsewhere, build the tests of the MPD part.
    target_compile_options(mpd_core PRIVATE -Wall -Wextra)
    add_executable(test_favorites tests/test_favorites.cpp)
    target_link_libraries(test_favorites PRIVATE mpd_core)
    enable_testing()
    add_test(NAME favorites COMMAND bash ${CMAKE_SOURCE_DIR}/tests/run.sh $<TARGET_FILE:test_favorites>)
    return()
endif()

enable_language(RC)
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "foo_mpd is built for x64: add \"-A x64\".")
endif()

set(FOOBAR2000_SDK "${CMAKE_SOURCE_DIR}/sdk" CACHE PATH "Folder of the extracted foobar2000 SDK")
if(NOT EXISTS "${FOOBAR2000_SDK}/foobar2000/SDK/foobar2000.h")
    message(FATAL_ERROR "foobar2000 SDK not found in ${FOOBAR2000_SDK} (see README.md).")
endif()

add_compile_options(/utf-8 /EHsc /MP)
add_compile_definitions(UNICODE _UNICODE NOMINMAX)
target_link_libraries(mpd_core PUBLIC ws2_32)

file(GLOB sdk_sources
    "${FOOBAR2000_SDK}/pfc/*.cpp"
    "${FOOBAR2000_SDK}/foobar2000/SDK/*.cpp"
    "${FOOBAR2000_SDK}/foobar2000/foobar2000_component_client/*.cpp")
list(FILTER sdk_sources EXCLUDE REGEX "/pfc/(nix-objects|synchro_nix|selftest)\\.cpp$")
add_library(foobar2000_sdk OBJECT ${sdk_sources})
target_include_directories(foobar2000_sdk SYSTEM PUBLIC "${FOOBAR2000_SDK}" "${FOOBAR2000_SDK}/foobar2000")

add_library(foo_mpd MODULE src/commands.cpp src/panel.cpp src/preferences.cpp src/foo_mpd.rc)
target_compile_options(foo_mpd PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/W4>)
target_link_libraries(foo_mpd PRIVATE mpd_core foobar2000_sdk "${FOOBAR2000_SDK}/foobar2000/shared/shared-x64.lib")

# A .fb2k-component is a zip; 64-bit files go in x64/.
add_custom_command(TARGET foo_mpd POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory package/x64
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:foo_mpd> package/x64/
    COMMAND ${CMAKE_COMMAND} -E chdir package ${CMAKE_COMMAND} -E tar cf ../foo_mpd.fb2k-component --format=zip x64
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
