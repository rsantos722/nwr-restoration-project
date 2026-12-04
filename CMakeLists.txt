cmake_minimum_required(VERSION 3.24)

project(nwr-restoration
    VERSION 0.0.1
    DESCRIPTION "Restoration of NASCAR Web Racing (EA.com, 2001)"
    LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(NWR_WITH_SDL3 "Build the SDL3 window front end" ON)
option(NWR_WITH_JPEG "Decode textures with libjpeg(-turbo)" ON)

if(MSVC)
    add_compile_options(/W4)
else()
    add_compile_options(-Wall -Wextra -Wpedantic)
endif()

# Format parsers: no third-party dependencies except optional libjpeg.
add_library(nwr_formats STATIC
    src/formats/ai.cpp
    src/formats/grd.cpp
    src/formats/jpc.cpp
    src/formats/jpeg.cpp
    src/formats/obj.cpp)
target_include_directories(nwr_formats PUBLIC src)

if(NWR_WITH_JPEG)
    find_package(JPEG)
    if(JPEG_FOUND)
        target_link_libraries(nwr_formats PRIVATE JPEG::JPEG)
        target_compile_definitions(nwr_formats PRIVATE NWR_HAVE_JPEG)
    else()
        message(WARNING "libjpeg not found: texture decoding disabled")
    endif()
endif()

add_library(nwr_render STATIC src/render/soft_raster.cpp)
target_include_directories(nwr_render PUBLIC src)

add_executable(nwr-dump tools/nwr-dump/main.cpp)
target_link_libraries(nwr-dump PRIVATE nwr_formats)

add_executable(nwr-trackview tools/nwr-trackview/main.cpp)
target_link_libraries(nwr-trackview PRIVATE nwr_formats nwr_render)
if(NWR_WITH_SDL3)
    find_package(SDL3 CONFIG)
    if(SDL3_FOUND)
        target_link_libraries(nwr-trackview PRIVATE SDL3::SDL3)
        target_compile_definitions(nwr-trackview PRIVATE NWR_HAVE_SDL3)
    else()
        message(WARNING "SDL3 not found: nwr-trackview supports --shot only")
    endif()
endif()

enable_testing()
add_executable(nwr-tests tests/test_formats.cpp)
target_link_libraries(nwr-tests PRIVATE nwr_formats)
add_test(NAME formats COMMAND nwr-tests)
set(_nwr_data "${CMAKE_SOURCE_DIR}/unpacked/NASCAR/NASCARHiQ/data")
if(EXISTS "${_nwr_data}")
    set_tests_properties(formats PROPERTIES ENVIRONMENT "NWR_DATA_DIR=${_nwr_data}")
endif()
