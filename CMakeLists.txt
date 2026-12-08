cmake_minimum_required(VERSION 3.21)
project(QuirewiseXps VERSION 0.9.0 LANGUAGES C)

# XPS/OpenXPS FixedPage reader built on the v0.4 core ZIP/XML utilities.

option(QUIREWISE_BUILD_SHARED "Build Quirewise libraries as shared libraries" OFF)
if(QUIREWISE_BUILD_SHARED)
    set(QW_LIBRARY_TYPE SHARED)
else()
    set(QW_LIBRARY_TYPE STATIC)
endif()

include(CTest)

if(NOT TARGET Quirewise::Core)
    if(QUIREWISE_CORE_SOURCE_DIR)
        add_subdirectory("${QUIREWISE_CORE_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/quirewise-core")
    else()
        find_package(QuirewiseCore CONFIG REQUIRED)
    endif()
endif()

add_library(quirewise_xps ${QW_LIBRARY_TYPE} src/xps_provider.c)
add_library(Quirewise::Xps ALIAS quirewise_xps)
set_target_properties(quirewise_xps PROPERTIES
    EXPORT_NAME Xps
    POSITION_INDEPENDENT_CODE ON
    C_STANDARD 11
    C_STANDARD_REQUIRED ON)
target_compile_features(quirewise_xps PUBLIC c_std_11)
target_include_directories(quirewise_xps
    PUBLIC
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>")
target_link_libraries(quirewise_xps PUBLIC Quirewise::Core Quirewise::Types)

if(MSVC)
    target_compile_options(quirewise_xps PRIVATE /W4)
else()
    target_compile_options(quirewise_xps PRIVATE -Wall -Wextra -Wpedantic
        -Wshadow -Wstrict-prototypes -Wmissing-prototypes)
endif()

if(BUILD_TESTING)
    add_executable(quirewise_xps_test tests/xps_test.c)
    target_compile_features(quirewise_xps_test PRIVATE c_std_11)
    target_link_libraries(quirewise_xps_test PRIVATE Quirewise::Xps)
    target_compile_definitions(quirewise_xps_test PRIVATE
        QW_XPS_TEXT_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/sample.xps"
        QW_XPS_IMAGE_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image.xps")
    add_test(NAME quirewise_xps COMMAND quirewise_xps_test)
endif()
