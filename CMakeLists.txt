cmake_minimum_required(VERSION 3.21)
project(QuirewisePdfRender VERSION 0.42.0 LANGUAGES C)

# Quirewise PDF render: content stream -> versioned display list (v1 subset).
# Depends on the view package for document handles and decoded page content.

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
include(CTest)

option(QUIREWISE_PDF_RENDER_BUILD_SHARED "Build as a shared library" OFF)
option(QUIREWISE_PDF_RENDER_BUILD_TOOL "Build the pdfrenderdump golden tool" ON)

if(QUIREWISE_PDF_RENDER_BUILD_SHARED)
    set(QW_LIBRARY_TYPE SHARED)
else()
    set(QW_LIBRARY_TYPE STATIC)
endif()

if(NOT TARGET Quirewise::Types)
    if(QUIREWISE_TYPES_SOURCE_DIR)
        add_subdirectory("${QUIREWISE_TYPES_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/quirewise-types")
    else()
        find_package(QuirewiseTypes CONFIG REQUIRED)
    endif()
endif()
if(NOT TARGET Quirewise::Core)
    if(QUIREWISE_CORE_SOURCE_DIR)
        add_subdirectory("${QUIREWISE_CORE_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/quirewise-core")
    else()
        find_package(QuirewiseCore CONFIG REQUIRED)
    endif()
endif()
if(NOT TARGET Quirewise::Pdf)
    if(QUIREWISE_PDF_SOURCE_DIR)
        add_subdirectory("${QUIREWISE_PDF_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/quirewise-pdf")
    else()
        find_package(QuirewisePdf CONFIG REQUIRED)
    endif()
endif()
if(NOT TARGET Quirewise::PdfView)
    if(QUIREWISE_PDF_VIEW_SOURCE_DIR)
        add_subdirectory("${QUIREWISE_PDF_VIEW_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/quirewise-pdf-view")
    else()
        find_package(QuirewisePdfView CONFIG REQUIRED)
    endif()
endif()

add_library(quirewise_pdf_render ${QW_LIBRARY_TYPE}
    src/pdf_render.c)
add_library(Quirewise::PdfRender ALIAS quirewise_pdf_render)
set_target_properties(quirewise_pdf_render PROPERTIES
    EXPORT_NAME PdfRender
    OUTPUT_NAME quirewise_pdf_render
    POSITION_INDEPENDENT_CODE ON
    C_STANDARD 11
    C_STANDARD_REQUIRED ON)
target_link_libraries(quirewise_pdf_render
    PUBLIC Quirewise::Types Quirewise::Core Quirewise::Pdf Quirewise::PdfView)
target_compile_features(quirewise_pdf_render PUBLIC c_std_11)
target_include_directories(quirewise_pdf_render
    PUBLIC
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
        "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
if(MSVC)
    target_compile_options(quirewise_pdf_render PRIVATE /W4)
else()
    target_compile_options(quirewise_pdf_render PRIVATE -Wall -Wextra -Wpedantic
        -Wshadow -Wstrict-prototypes -Wmissing-prototypes)
endif()
if(UNIX)
    target_link_libraries(quirewise_pdf_render PUBLIC m)
endif()

install(TARGETS quirewise_pdf_render EXPORT QuirewisePdfRenderTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(EXPORT QuirewisePdfRenderTargets
    NAMESPACE Quirewise::
    FILE QuirewisePdfRenderTargets.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/QuirewisePdfRender)

configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/QuirewisePdfRenderConfig.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/QuirewisePdfRenderConfig.cmake"
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/QuirewisePdfRender)
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/QuirewisePdfRenderConfigVersion.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion)
install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/QuirewisePdfRenderConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/QuirewisePdfRenderConfigVersion.cmake"
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/QuirewisePdfRender)

if(QUIREWISE_PDF_RENDER_BUILD_TOOL)
    add_executable(pdfrenderdump tools/pdfrenderdump.c)
    target_compile_features(pdfrenderdump PRIVATE c_std_11)
    target_link_libraries(pdfrenderdump PRIVATE Quirewise::PdfRender)
    if(MSVC)
        target_compile_options(pdfrenderdump PRIVATE /W4)
    else()
        target_compile_options(pdfrenderdump PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endif()

if(BUILD_TESTING)
    add_executable(quirewise_pdf_render_test tests/pdf_render_test.c)
    target_compile_features(quirewise_pdf_render_test PRIVATE c_std_11)
    target_link_libraries(quirewise_pdf_render_test PRIVATE Quirewise::PdfRender)
    if(MSVC)
        target_compile_options(quirewise_pdf_render_test PRIVATE /W4)
    else()
        target_compile_options(quirewise_pdf_render_test PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME quirewise_pdf_render_test COMMAND quirewise_pdf_render_test)
    set_tests_properties(quirewise_pdf_render_test PROPERTIES
        ENVIRONMENT "QW_PDF_RENDER_DATA_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/pdf")

    add_executable(quirewise_pdf_render_fuzz_smoke tests/pdf_render_fuzz_smoke.c)
    target_compile_features(quirewise_pdf_render_fuzz_smoke PRIVATE c_std_11)
    target_link_libraries(quirewise_pdf_render_fuzz_smoke PRIVATE Quirewise::PdfRender)
    if(MSVC)
        target_compile_options(quirewise_pdf_render_fuzz_smoke PRIVATE /W4)
    else()
        target_compile_options(quirewise_pdf_render_fuzz_smoke PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME quirewise_pdf_render_fuzz_smoke
        COMMAND quirewise_pdf_render_fuzz_smoke)
    set_tests_properties(quirewise_pdf_render_fuzz_smoke PROPERTIES
        ENVIRONMENT "QW_PDF_RENDER_DATA_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/pdf")
    if(TARGET pdfrenderdump)
        find_package(Python3 COMPONENTS Interpreter QUIET)
        if(Python3_Interpreter_FOUND)
            add_test(NAME quirewise_pdf_render_golden
                COMMAND "${Python3_EXECUTABLE}"
                        "${CMAKE_CURRENT_SOURCE_DIR}/tests/pdf_render_golden.py"
                        "$<TARGET_FILE:pdfrenderdump>"
                        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/pdf"
                        "${CMAKE_CURRENT_SOURCE_DIR}/tests/golden")
        else()
            message(STATUS "Python3 not found; quirewise_pdf_render_golden is skipped")
        endif()
    endif()
endif()
