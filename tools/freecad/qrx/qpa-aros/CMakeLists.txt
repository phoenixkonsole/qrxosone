# Copyright (C) 2026 QRX OS One contributors
# SPDX-License-Identifier: BSD-3-Clause
# Qt's platform plugin for AROS (QRX OS One 64): Intuition windows, GL through the board's door.
# Copied into qtbase/src/plugins/platforms/aros by tools/freecad/pkgs/qt6-base.sh.

qt_find_package(WrapFreetype PROVIDED_TARGETS WrapFreetype::WrapFreetype)

qt_internal_add_plugin(QArosIntegrationPlugin
    OUTPUT_NAME qaros
    PLUGIN_TYPE platforms
    DEFAULT_IF ON
    SOURCES
        main.cpp
        qarosintegration.cpp qarosintegration.h
        qaroswindow.cpp qaroswindow.h
        qarosbackingstore.cpp qarosbackingstore.h
        qaroseventdispatcher.cpp qaroseventdispatcher.h
        qarosnative.cpp qarosnative.h
    DEFINES
        QT_NO_FOREACH
    INCLUDE_DIRECTORIES
        ${QRX_QGL_INCLUDE}
    LIBRARIES
        Qt::Core
        Qt::CorePrivate
        Qt::Gui
        Qt::GuiPrivate
        WrapFreetype::WrapFreetype
)

qt_internal_extend_target(QArosIntegrationPlugin CONDITION QT_FEATURE_opengl
    SOURCES
        qarosglcontext.cpp qarosglcontext.h
    LIBRARIES
        ${QRX_QGL_LIBRARY}
)
