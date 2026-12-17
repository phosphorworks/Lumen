# SPDX-FileCopyrightText: 2026 Phosphor Works Team
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The Lumen TUI media player executable, desktop entry, and AppStream metadata.

add_executable(lumen src/main.cpp)
target_link_libraries(lumen PRIVATE Qt6::Core LumenCore::LumenCore)
install(TARGETS lumen RUNTIME DESTINATION ${KDE_INSTALL_BINDIR})

install(FILES data/org.phosphor_works.Lumen.desktop DESTINATION ${KDE_INSTALL_APPDIR})
install(FILES data/org.phosphor_works.Lumen.metainfo.xml DESTINATION ${KDE_INSTALL_METAINFODIR})

if(LUMEN_TOP_LEVEL AND BUILD_TESTING)
    add_subdirectory(tests)
endif()
