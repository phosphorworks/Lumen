# SPDX-FileCopyrightText: 2026 Phosphor Works Team
# SPDX-License-Identifier: GPL-3.0-or-later

find_package(Qt6 REQUIRED COMPONENTS Test)

include(PhosphorTestIsolation)

function(lumen_add_test _name)
    add_executable(${_name} ${ARGN})
    add_dependencies(${_name} lumen)
    set_target_properties(${_name} PROPERTIES AUTOMOC ON)
    target_compile_features(${_name} PRIVATE cxx_std_20)
    target_link_libraries(${_name} PRIVATE Qt6::Test Qt6::Core LumenCore::LumenCore)
    target_compile_definitions(${_name} PRIVATE LUMEN_BIN_PATH="$<TARGET_FILE:lumen>")
    add_test(NAME ${_name} COMMAND ${_name})
    phosphor_apply_test_isolation(${_name})
    phosphor_append_test_environment(${_name} "AFTERGLOW_SOCKET=" "AFTERGLOW_MEDIA_SOCKET=" "AFTERGLOW_MEDIA_TOKEN=")
endfunction()

lumen_add_test(test_lumen_cli test_lumen_cli.cpp)
