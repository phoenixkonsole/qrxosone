// Copyright (C) 2026 QRX OS One contributors
// SPDX-License-Identifier: LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#ifndef QAROSINTEGRATION_H
#define QAROSINTEGRATION_H

#include <qpa/qplatformintegration.h>
#include <qpa/qplatformscreen.h>
#include <qpa/qplatformservices.h>
#include <QtCore/qset.h>

struct qa_event;
#include <QtCore/qscopedpointer.h>

QT_BEGIN_NAMESPACE

class QArosWindow;
class QPlatformFontDatabase;

class QArosScreen : public QPlatformScreen
{
public:
    QArosScreen();
    QRect geometry() const override { return m_geometry; }
    QRect availableGeometry() const override;
    int depth() const override { return m_depth; }
    QImage::Format format() const override { return QImage::Format_RGB32; }
    QSizeF physicalSize() const override;
    QString name() const override { return QStringLiteral("Workbench"); }
    QPlatformCursor *cursor() const override { return nullptr; }
    QWindow *topLevelAt(const QPoint &point) const override;

private:
    QRect m_geometry;
    int m_depth = 32;
    int m_dpi = 96;
};

class QArosIntegration : public QPlatformIntegration
{
public:
    explicit QArosIntegration(const QStringList &parameters);
    ~QArosIntegration() override;

    bool hasCapability(Capability cap) const override;
    QPlatformWindow *createPlatformWindow(QWindow *window) const override;
    QPlatformBackingStore *createPlatformBackingStore(QWindow *window) const override;
#if QT_CONFIG(opengl)
    QPlatformOpenGLContext *createPlatformOpenGLContext(QOpenGLContext *context) const override;
    QPlatformOffscreenSurface *createPlatformOffscreenSurface(QOffscreenSurface *surface) const override;
#endif
    QAbstractEventDispatcher *createEventDispatcher() const override;
    void initialize() override;
    QPlatformFontDatabase *fontDatabase() const override;
    QPlatformServices *services() const override;
    QStringList themeNames() const override;
    QPlatformTheme *createPlatformTheme(const QString &name) const override;
    QVariant styleHint(StyleHint hint) const override;

    static QArosIntegration *instance() { return s_instance; }
    QArosScreen *screen() const { return m_screen; }

    // the Intuition message pump, run by the event dispatcher on the GUI thread
    void processNativeEvents();
    void registerWindow(QArosWindow *w) { m_windows.insert(w); }
    void unregisterWindow(QArosWindow *w);
    bool isOurs(QArosWindow *w) const { return m_windows.contains(w); }
    QArosWindow *mouseWindow() const { return m_mouseWindow; }

private:
    void handleKey(QArosWindow *w, const qa_event &ev);
    Qt::KeyboardModifiers modifiers(unsigned qual) const;

    static QArosIntegration *s_instance;
    QArosScreen *m_screen = nullptr;
    mutable QScopedPointer<QPlatformFontDatabase> m_fontDatabase;
    mutable QScopedPointer<QPlatformServices> m_services;
    QSet<QArosWindow *> m_windows;
    QArosWindow *m_mouseWindow = nullptr;
    Qt::MouseButtons m_buttons;
};

QT_END_NAMESPACE

#endif
