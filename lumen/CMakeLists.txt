# SPDX-FileCopyrightText: 2026 Phosphor Works Team
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The Lumen application: the window's QML module (Lumen, a static
# library that the program and the tests both link), the program, and its
# desktop entry and AppStream metadata. Code that another program could use
# goes to a library in libs/ instead.

qt_add_library(lumen_ui STATIC)
qt_add_qml_module(lumen_ui
    URI Lumen
    VERSION 1.0
    QML_FILES
        qml/Main.qml
)
target_link_libraries(lumen_ui PUBLIC Qt6::Quick LumenCore::LumenCore)

qt_add_executable(lumen src/main.cpp)
target_link_libraries(lumen PRIVATE Qt6::Gui Qt6::Qml Qt6::Quick lumen_uiplugin LumenCore::LumenCore)
install(TARGETS lumen RUNTIME DESTINATION ${KDE_INSTALL_BINDIR})

install(FILES data/org.phosphor_works.Lumen.desktop DESTINATION ${KDE_INSTALL_APPDIR})
install(FILES data/org.phosphor_works.Lumen.metainfo.xml DESTINATION ${KDE_INSTALL_METAINFODIR})

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
