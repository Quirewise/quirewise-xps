cmake_minimum_required(VERSION 3.21)
project(QuirewiseXps VERSION 0.9.0 LANGUAGES C)

# XPS/OpenXPS FixedPage reader built on the v0.4 core ZIP/XML utilities.

option(QUIREWISE_BUILD_SHARED "Build Quirewise libraries as shared libraries" OFF)
option(QUIREWISE_XPS_BUILD_QWIR
    "Build the optional M5 QWIR dialect and Graphics projection target" OFF)
set(QUIREWISE_IR_SOURCE_DIR "" CACHE PATH
    "quirewise-ir source tree used by the optional QWIR target")
set(QUIREWISE_GRAPHICS_SOURCE_DIR "" CACHE PATH
    "quirewise-graphics source tree used by the optional QWIR target")
set(QUIREWISE_FONT_SOURCE_DIR "" CACHE PATH
    "quirewise-font source tree used by the optional QWIR target")
set(QUIREWISE_RENDER_SOURCE_DIR "" CACHE PATH
    "quirewise-render source tree used by the optional QWIR tests")
set(QUIREWISE_RASTER_SOURCE_DIR "" CACHE PATH
    "quirewise-raster source tree used by the optional QWIR tests")
if(QUIREWISE_BUILD_SHARED)
    set(QW_LIBRARY_TYPE SHARED)
else()
    set(QW_LIBRARY_TYPE STATIC)
endif()

include(CTest)
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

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
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
        "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_link_libraries(quirewise_xps PUBLIC Quirewise::Core Quirewise::Types)

if(MSVC)
    target_compile_options(quirewise_xps PRIVATE /W4)
else()
    target_compile_options(quirewise_xps PRIVATE -Wall -Wextra -Wpedantic
        -Wshadow -Wstrict-prototypes -Wmissing-prototypes)
endif()

install(TARGETS quirewise_xps EXPORT QuirewiseXpsTargets
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(DIRECTORY include/ DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
    PATTERN "xps_ir.h" EXCLUDE)
install(FILES LICENSE README.md
    DESTINATION "${CMAKE_INSTALL_DATADIR}/doc/QuirewiseXps")
install(EXPORT QuirewiseXpsTargets
    FILE QuirewiseXpsTargets.cmake
    NAMESPACE Quirewise::
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/QuirewiseXps")
configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/QuirewiseXpsConfig.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/QuirewiseXpsConfig.cmake"
    INSTALL_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/QuirewiseXps")
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/QuirewiseXpsConfigVersion.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion)
install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/QuirewiseXpsConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/QuirewiseXpsConfigVersion.cmake"
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/QuirewiseXps")

if(BUILD_TESTING)
    add_executable(quirewise_xps_test tests/xps_test.c)
    target_compile_features(quirewise_xps_test PRIVATE c_std_11)
    target_link_libraries(quirewise_xps_test PRIVATE Quirewise::Xps)
    target_compile_definitions(quirewise_xps_test PRIVATE
        QW_XPS_TEXT_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/sample.xps"
        QW_XPS_IMAGE_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image.xps")
    add_test(NAME quirewise_xps COMMAND quirewise_xps_test)
endif()

# Optional M5 candidate surface.  The legacy provider, its target and its
# installed headers/config above stay unchanged when this option is OFF.
if(QUIREWISE_XPS_BUILD_QWIR)
    if(NOT TARGET Quirewise::Ir)
        if(QUIREWISE_IR_SOURCE_DIR)
            add_subdirectory("${QUIREWISE_IR_SOURCE_DIR}"
                "${CMAKE_CURRENT_BINARY_DIR}/quirewise-ir")
        else()
            find_package(QuirewiseIr CONFIG REQUIRED)
        endif()
    endif()
    if(NOT TARGET Quirewise::Graphics)
        if(QUIREWISE_GRAPHICS_SOURCE_DIR)
            add_subdirectory("${QUIREWISE_GRAPHICS_SOURCE_DIR}"
                "${CMAKE_CURRENT_BINARY_DIR}/quirewise-graphics")
        else()
            find_package(QuirewiseGraphics CONFIG REQUIRED)
        endif()
    endif()
    if(NOT TARGET Quirewise::Font)
        if(QUIREWISE_FONT_SOURCE_DIR)
            add_subdirectory("${QUIREWISE_FONT_SOURCE_DIR}"
                "${CMAKE_CURRENT_BINARY_DIR}/quirewise-font")
        else()
            find_package(QuirewiseFont CONFIG REQUIRED)
        endif()
    endif()

    add_library(quirewise_xps_qwir ${QW_LIBRARY_TYPE}
        src/xps_ir_dialect.c
        src/xps_ir_import.c
    src/xps_ir_util.c
        src/xps_ir_graphics.c
        src/xps_ir_export.c)
    add_library(Quirewise::XpsQwir ALIAS quirewise_xps_qwir)
    set_target_properties(quirewise_xps_qwir PROPERTIES
        EXPORT_NAME XpsQwir
        OUTPUT_NAME quirewise_xps_qwir
        POSITION_INDEPENDENT_CODE ON
        C_STANDARD 11
        C_STANDARD_REQUIRED ON
        C_EXTENSIONS OFF)
    target_compile_features(quirewise_xps_qwir PUBLIC c_std_11)
    target_include_directories(quirewise_xps_qwir
        PUBLIC
            "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
            "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
    target_link_libraries(quirewise_xps_qwir
        PUBLIC Quirewise::Ir Quirewise::Graphics Quirewise::Font Quirewise::Core
        PRIVATE Quirewise::Types)
    if(QUIREWISE_BUILD_SHARED)
        target_compile_definitions(quirewise_xps_qwir
            PRIVATE QUIREWISE_XPS_IR_EXPORTS
            PUBLIC QUIREWISE_XPS_IR_SHARED)
        if(NOT WIN32)
            set_target_properties(quirewise_xps_qwir PROPERTIES
                C_VISIBILITY_PRESET hidden
                VISIBILITY_INLINES_HIDDEN ON)
        endif()
    endif()
    if(MSVC)
        target_compile_options(quirewise_xps_qwir PRIVATE /W4)
    else()
        target_compile_options(quirewise_xps_qwir PRIVATE -Wall -Wextra -Wpedantic
            -Wshadow -Wstrict-prototypes -Wmissing-prototypes)
    endif()
    if(NOT WIN32)
        target_link_libraries(quirewise_xps_qwir PRIVATE m)
    endif()

    install(TARGETS quirewise_xps_qwir EXPORT QuirewiseXpsQwirTargets
        ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
        LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
        RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
    install(FILES include/quirewise/xps/xps_ir.h
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/quirewise/xps")
    install(EXPORT QuirewiseXpsQwirTargets
        FILE QuirewiseXpsQwirTargets.cmake
        NAMESPACE Quirewise::
        DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/QuirewiseXpsQwir")
    configure_package_config_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/cmake/QuirewiseXpsQwirConfig.cmake.in"
        "${CMAKE_CURRENT_BINARY_DIR}/QuirewiseXpsQwirConfig.cmake"
        INSTALL_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/QuirewiseXpsQwir")
    write_basic_package_version_file(
        "${CMAKE_CURRENT_BINARY_DIR}/QuirewiseXpsQwirConfigVersion.cmake"
        VERSION ${PROJECT_VERSION}
        COMPATIBILITY SameMajorVersion)
    install(FILES
        "${CMAKE_CURRENT_BINARY_DIR}/QuirewiseXpsQwirConfig.cmake"
        "${CMAKE_CURRENT_BINARY_DIR}/QuirewiseXpsQwirConfigVersion.cmake"
        DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/QuirewiseXpsQwir")
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/docs/M5-XPS-QWIR.md")
        install(FILES docs/M5-XPS-QWIR.md
            DESTINATION "${CMAKE_INSTALL_DATADIR}/doc/QuirewiseXps")
    endif()

    if(BUILD_TESTING)
        if(NOT TARGET Quirewise::Render)
            if(QUIREWISE_RENDER_SOURCE_DIR)
                add_subdirectory("${QUIREWISE_RENDER_SOURCE_DIR}"
                    "${CMAKE_CURRENT_BINARY_DIR}/quirewise-render")
            else()
                find_package(QuirewiseRender CONFIG REQUIRED)
            endif()
        endif()
        add_executable(quirewise_xps_qwir_test tests/xps_qwir_test.c)
        target_compile_features(quirewise_xps_qwir_test PRIVATE c_std_11)
        target_link_libraries(quirewise_xps_qwir_test PRIVATE
            Quirewise::XpsQwir Quirewise::Render)
        target_compile_definitions(quirewise_xps_qwir_test PRIVATE
            QW_XPS_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
        if(MSVC)
            target_compile_options(quirewise_xps_qwir_test PRIVATE /W4)
        else()
            target_compile_options(quirewise_xps_qwir_test PRIVATE -Wall -Wextra -Wpedantic)
        endif()
        add_test(NAME quirewise_xps_qwir COMMAND quirewise_xps_qwir_test)

        if(NOT TARGET Quirewise::Raster)
            if(QUIREWISE_RASTER_SOURCE_DIR)
                add_subdirectory("${QUIREWISE_RASTER_SOURCE_DIR}"
                    "${CMAKE_CURRENT_BINARY_DIR}/quirewise-raster")
            else()
                find_package(QuirewiseRaster CONFIG REQUIRED)
            endif()
        endif()
        add_executable(quirewise_xps_render_consumer
            tests/xps_render_consumer.c)
        target_compile_features(quirewise_xps_render_consumer PRIVATE c_std_11)
        target_link_libraries(quirewise_xps_render_consumer PRIVATE
            Quirewise::XpsQwir Quirewise::Render Quirewise::Raster)
        target_compile_definitions(quirewise_xps_render_consumer PRIVATE
            QW_XPS_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
        if(MSVC)
            target_compile_options(quirewise_xps_render_consumer PRIVATE /W4)
        else()
            target_compile_options(quirewise_xps_render_consumer PRIVATE
                -Wall -Wextra -Wpedantic)
        endif()
        add_test(NAME quirewise_xps_render_consumer
            COMMAND quirewise_xps_render_consumer)
    endif()
endif()
