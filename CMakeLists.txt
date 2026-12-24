# SPDX-FileCopyrightText: 2026 Phosphor Works Team
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Lumen: A terminal media player built on the Afterglow sideband media protocol. It builds on phosphor-libs, the commit
# cmake/LumenDependencies.cmake pins.
#
# Standalone (`cmake --workflow --preset dev`) this tree adds phosphor-libs and
# then its own code. An app or the workspace superbuild that adds it as a
# subproject has added phosphor-libs already, and its pin is the one in use.

# 3.23: the phosphor-libs tree added below asks for it (target_sources with
# FILE_SET). The presets (CMakePresets.json) need 3.25.
cmake_minimum_required(VERSION 3.23)

project(Lumen VERSION 0.1.0 LANGUAGES C CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(LUMEN_TOP_LEVEL ON)
else()
    set(LUMEN_TOP_LEVEL OFF)
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOMOC_PARALLEL_ENABLED ON)

if(LUMEN_TOP_LEVEL)
    find_program(CCACHE_PROGRAM ccache)
    if(CCACHE_PROGRAM)
        set(CMAKE_CXX_COMPILER_LAUNCHER "${CCACHE_PROGRAM}")
        set(CMAKE_C_COMPILER_LAUNCHER "${CCACHE_PROGRAM}")
    endif()
endif()

if(NOT DEFINED QT_MIN_VERSION)
    set(QT_MIN_VERSION "6.10.0")
endif()
if(NOT DEFINED KF_MIN_VERSION)
    set(KF_MIN_VERSION "6.26.0")
endif()

find_package(ECM ${KF_MIN_VERSION} REQUIRED NO_MODULE)
list(APPEND CMAKE_MODULE_PATH ${ECM_MODULE_PATH})

# Before KDECMakeSettings, which includes CTest and locks BUILD_TESTING
# into the cache as ON.
option(BUILD_TESTING "Build the test suite" OFF)

include(KDEInstallDirs)
include(KDECMakeSettings)
include(KDECompilerSettings NO_POLICY_SCOPE)
include(FeatureSummary)

# The Qt6 string-literal rule as a compile error: no implicit const char*
# to QString.
add_compile_definitions(QT_NO_CAST_FROM_ASCII)

if(LUMEN_TOP_LEVEL)
    include(KDEClangFormat)
    file(GLOB_RECURSE LUMEN_CLANG_FORMAT_FILES
        ${CMAKE_CURRENT_SOURCE_DIR}/libs/*.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/libs/*.h
        ${CMAKE_CURRENT_SOURCE_DIR}/lumen/*.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/lumen/*.h
    )
    kde_clang_format(${LUMEN_CLANG_FORMAT_FILES})
endif()

find_package(Qt6 ${QT_MIN_VERSION} REQUIRED COMPONENTS Core)

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/LumenDependencies.cmake")
lumen_add_phosphor_libs()
# The suite folder's name (PHOSPHOR_SUITE_DIRECTORY_NAME) and the shared test
# helpers (PhosphorTestIsolation, PhosphorTestPch) come from phosphor-libs.
include("${PHOSPHOR_LIBS_CMAKE_DIR}/PhosphorSuite.cmake")
list(APPEND CMAKE_MODULE_PATH "${PHOSPHOR_LIBS_CMAKE_DIR}")

# The application's own libraries, then the application.
add_subdirectory(libs/lumen-core)
add_subdirectory(lumen)

if(LUMEN_TOP_LEVEL)
    if(BUILD_TESTING)
        include(PhosphorTestIsolation)
        phosphor_check_test_isolation()
    endif()

    feature_summary(WHAT REQUIRED_PACKAGES_FOUND REQUIRED_PACKAGES_NOT_FOUND
                         OPTIONAL_PACKAGES_FOUND OPTIONAL_PACKAGES_NOT_FOUND
                    FATAL_ON_MISSING_REQUIRED_PACKAGES)
endif()
