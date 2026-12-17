# SPDX-FileCopyrightText: 2026 Phosphor Works Team
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# LumenCore: the first library of Lumen. It configures alone from this
# directory too, with its own project().

cmake_minimum_required(VERSION 3.16)

set(LUMENCORE_VERSION "0.1.0")

# The Qt floor this library requires and advertises in its Config file: the
# tree's QT_MIN_VERSION in-tree, its own value standalone.
if(DEFINED QT_MIN_VERSION)
    set(LUMENCORE_QT_MIN ${QT_MIN_VERSION})
else()
    set(LUMENCORE_QT_MIN "6.10.0")
endif()

if(NOT PROJECT_VERSION)
    project(LumenCore VERSION ${LUMENCORE_VERSION} LANGUAGES CXX)
    set(CMAKE_CXX_STANDARD 20)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
endif()

include(GenerateExportHeader)

find_package(Qt6 ${LUMENCORE_QT_MIN} REQUIRED COMPONENTS Core)

add_library(LumenCore SHARED
    src/AudioSpectrum.cpp
    src/MediaProbe.cpp
    src/PlaybackSession.cpp
    src/PlaylistQueue.cpp
    src/SidebandClient.cpp
    src/SidebandProtocol.cpp
    src/TuiRenderer.cpp
    src/Version.cpp
)
add_library(LumenCore::LumenCore ALIAS LumenCore)

generate_export_header(LumenCore
    EXPORT_FILE_NAME lumencore_export.h
    EXPORT_MACRO_NAME LUMENCORE_EXPORT
)

if(NOT DEFINED KDE_INSTALL_INCLUDEDIR)
    include(GNUInstallDirs)
    set(KDE_INSTALL_INCLUDEDIR ${CMAKE_INSTALL_INCLUDEDIR})
endif()

target_include_directories(LumenCore
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}>
        $<INSTALL_INTERFACE:${KDE_INSTALL_INCLUDEDIR}>
)

target_compile_features(LumenCore PUBLIC cxx_std_20)
target_compile_definitions(LumenCore PRIVATE
    LUMENCORE_VERSION_STRING="${LUMENCORE_VERSION}"
    QT_NO_KEYWORDS
    QT_NO_CAST_FROM_ASCII
)

target_link_libraries(LumenCore
    PUBLIC
        Qt6::Core
)

# Install

if(NOT DEFINED KDE_INSTALL_LIBDIR)
    include(GNUInstallDirs)
    set(KDE_INSTALL_LIBDIR ${CMAKE_INSTALL_LIBDIR})
endif()
if(NOT DEFINED KDE_INSTALL_BINDIR)
    include(GNUInstallDirs)
    set(KDE_INSTALL_BINDIR ${CMAKE_INSTALL_BINDIR})
endif()

set_target_properties(LumenCore PROPERTIES
    VERSION ${LUMENCORE_VERSION}
    SOVERSION 0
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)

install(TARGETS LumenCore
    EXPORT LumenCoreTargets
    LIBRARY DESTINATION ${KDE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${KDE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${KDE_INSTALL_BINDIR}
)
install(DIRECTORY include/LumenCore
    DESTINATION ${KDE_INSTALL_INCLUDEDIR}
)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/lumencore_export.h"
    DESTINATION ${KDE_INSTALL_INCLUDEDIR}/LumenCore
)
install(EXPORT LumenCoreTargets
    FILE LumenCoreTargets.cmake
    NAMESPACE LumenCore::
    DESTINATION ${KDE_INSTALL_LIBDIR}/cmake/LumenCore
)

include(CMakePackageConfigHelpers)
configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/LumenCoreConfig.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/LumenCoreConfig.cmake"
    INSTALL_DESTINATION ${KDE_INSTALL_LIBDIR}/cmake/LumenCore
)
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/LumenCoreConfigVersion.cmake"
    VERSION ${LUMENCORE_VERSION}
    COMPATIBILITY SameMajorVersion
)
install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/LumenCoreConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/LumenCoreConfigVersion.cmake"
    DESTINATION ${KDE_INSTALL_LIBDIR}/cmake/LumenCore
)

# Tests

if(CMAKE_PROJECT_NAME STREQUAL "LumenCore")
    option(BUILD_TESTING "Build the LumenCore test suite" ON)
endif()

if((CMAKE_PROJECT_NAME STREQUAL "LumenCore" OR LUMEN_TOP_LEVEL) AND BUILD_TESTING)
    enable_testing()
    add_subdirectory(tests)
endif()
