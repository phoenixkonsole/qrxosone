// Copyright (C) 2026 QRX OS One contributors
// SPDX-License-Identifier: LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include "qaroswindow.h"
#include "qarosintegration.h"
#include "qarosnative.h"

#include <QtGui/qwindow.h>
#include <QtGui/qguiapplication.h>
#include <qpa/qwindowsysteminterface.h>

QT_BEGIN_NAMESPACE

QArosWindow::QArosWindow(QWindow *window)
    : QPlatformWindow(window)
{
}

QArosWindow::~QArosWindow()
{
    closeNative();
    if (QArosIntegration *i = QArosIntegration::instance())
        i->unregisterWindow(this);
}

void QArosWindow::initialize()
{
    QArosIntegration::instance()->registerWindow(this);
    QRect g = initialGeometry(window(), window()->geometry(), 320, 240);
    m_normalGeometry = g;
    QPlatformWindow::setGeometry(g);
}

bool QArosWindow::borderless() const
{
    const Qt::WindowFlags f = window()->flags();
    const Qt::WindowType t = window()->type();
    return (f & Qt::FramelessWindowHint) || t == Qt::Popup || t == Qt::ToolTip || t == Qt::SplashScreen
            || t == Qt::Drawer || (f & Qt::BypassWindowManagerHint);
}

QMargins QArosWindow::frameMargins() const
{
    int l, t, r, b;
    if (m_native)
        qa_borders(m_native, &l, &t, &r, &b);
    else
        qa_frame_guess(borderless(), &l, &t, &r, &b);
    return QMargins(l, t, r, b);
}

void QArosWindow::open()
{
    if (m_native)
        return;
    const QRect g = geometry();
    const Qt::WindowType t = window()->type();
    // popups and tooltips never take the focus: the window they belong to keeps getting the
    // mouse and the keys (Qt routes them to the popup itself)
    const bool activate = !(t == Qt::Popup || t == Qt::ToolTip) && !(window()->flags() & Qt::WindowDoesNotAcceptFocus)
            && window()->type() != Qt::SplashScreen;
    const bool resizable = window()->minimumSize() != window()->maximumSize();
    m_native = qa_open_window(this, g.x(), g.y(), g.width(), g.height(), borderless(), resizable, activate,
                              window()->title().toUtf8().constData());
    if (!m_native) {
        qWarning("qpa-aros: cannot open a window of %dx%d", g.width(), g.height());
        return;
    }
    propagateSizeHints();
    // Intuition may have moved it (AutoAdjust)
    int x, y, w, h;
    qa_inner_geometry(m_native, &x, &y, &w, &h);
    const QRect actual(x, y, w, h);
    if (actual != g) {
        QPlatformWindow::setGeometry(actual);
        QWindowSystemInterface::handleGeometryChange(window(), actual);
    }
    QWindowSystemInterface::handleExposeEvent(window(), QRect(QPoint(), actual.size()));
    if (activate) {
        m_active = true;
        QWindowSystemInterface::handleFocusWindowChanged(window(), Qt::ActiveWindowFocusReason);
    }
}

void QArosWindow::closeNative()
{
    if (!m_native)
        return;
    qa_close_window(m_native);
    m_native = nullptr;
    m_shown = nullptr;
    if (m_active) {
        m_active = false;
        QWindowSystemInterface::handleFocusWindowChanged(nullptr, Qt::ActiveWindowFocusReason);
    }
}

void QArosWindow::setVisible(bool visible)
{
    if (visible == m_visible)
        return;
    m_visible = visible;
    if (visible) {
        open();
    } else {
        closeNative();
        QWindowSystemInterface::handleExposeEvent(window(), QRegion());
    }
    QWindowSystemInterface::flushWindowSystemEvents(QEventLoop::ExcludeUserInputEvents);
}

void QArosWindow::setGeometry(const QRect &rect)
{
    QRect r = rect;
    if (r.width() < 1) r.setWidth(1);
    if (r.height() < 1) r.setHeight(1);
    if (window()->windowState() == Qt::WindowNoState)
        m_normalGeometry = r;
    QPlatformWindow::setGeometry(r);
    if (m_native) {
        qa_set_geometry(m_native, r.x(), r.y(), r.width(), r.height());
        // the real geometry comes back as IDCMP_NEWSIZE/CHANGEWINDOW (nativeResized)
    }
    QWindowSystemInterface::handleGeometryChange(window(), r);
}

void QArosWindow::nativeResized(const QRect &inner)
{
    const QRect old = geometry();
    if (inner == old)
        return;
    QPlatformWindow::setGeometry(inner);
    QWindowSystemInterface::handleGeometryChange(window(), inner);
    if (inner.size() != old.size())
        QWindowSystemInterface::handleExposeEvent(window(), QRect(QPoint(), inner.size()));
}

void QArosWindow::setWindowTitle(const QString &title)
{
    if (m_native)
        qa_set_title(m_native, title.toUtf8().constData());
}

void QArosWindow::setWindowFlags(Qt::WindowFlags flags)
{
    // borders are chosen when the window opens: reopen if that changes
    const bool wasBorderless = m_native && borderless();
    QPlatformWindow::setWindowFlags(flags);
    if (m_native && wasBorderless != borderless()) {
        closeNative();
        open();
    }
}

void QArosWindow::setWindowState(Qt::WindowStates state)
{
    int sw, sh, depth, dpi;
    qa_screen_info(&sw, &sh, &depth, &dpi);
    if (state & (Qt::WindowMaximized | Qt::WindowFullScreen)) {
        const QMargins m = (state & Qt::WindowFullScreen) ? QMargins() : frameMargins();
        // the screen's title bar stays visible for maximised windows
        const QRect avail = QArosIntegration::instance()->screen()->availableGeometry();
        QRect r = (state & Qt::WindowFullScreen) ? QRect(0, 0, sw, sh) : avail;
        r = r.marginsRemoved(m);
        QPlatformWindow::setGeometry(r);
        if (m_native)
            qa_set_geometry(m_native, r.x(), r.y(), r.width(), r.height());
        QWindowSystemInterface::handleGeometryChange(window(), r);
    } else if (state == Qt::WindowNoState && m_normalGeometry.isValid()) {
        QPlatformWindow::setGeometry(m_normalGeometry);
        if (m_native)
            qa_set_geometry(m_native, m_normalGeometry.x(), m_normalGeometry.y(), m_normalGeometry.width(),
                            m_normalGeometry.height());
        QWindowSystemInterface::handleGeometryChange(window(), m_normalGeometry);
    }
    // minimised: AROS has no iconify for windows here; it stays as it is
}

void QArosWindow::raise()
{
    if (m_native)
        qa_to_front(m_native);
}

void QArosWindow::lower()
{
    if (m_native)
        qa_to_back(m_native);
}

void QArosWindow::requestActivateWindow()
{
    if (m_native && !borderless())
        qa_activate(m_native);
}

void QArosWindow::propagateSizeHints()
{
    if (!m_native || borderless())
        return;
    const QSize mn = window()->minimumSize(), mx = window()->maximumSize();
    qa_set_limits(m_native, mn.width(), mn.height(), mx.width(), mx.height());
}

QPoint QArosWindow::mapToGlobal(const QPoint &pos) const
{
    return pos + geometry().topLeft();
}

QPoint QArosWindow::mapFromGlobal(const QPoint &pos) const
{
    return pos - geometry().topLeft();
}

void QArosWindow::blit(const QImage &image, const QRegion &region, const QPoint &offset)
{
    if (!m_native || image.isNull())
        return;
    // region is in window coordinates, the image is offset by offset
    for (const QRect &r : region) {
        const QRect src = r.translated(offset).intersected(image.rect());
        if (src.isEmpty())
            continue;
        qa_blit(m_native, image.constBits(), int(image.bytesPerLine()), src.x(), src.y(),
                src.x() - offset.x(), src.y() - offset.y(), src.width(), src.height());
    }
}

void QArosWindow::refresh()
{
    // simple refresh windows: a revealed part is copied again from the last frame
    if (m_shown && !m_shown->isNull())
        blit(*m_shown, QRect(QPoint(), geometry().size()), QPoint());
    else
        QWindowSystemInterface::handleExposeEvent(window(), QRect(QPoint(), geometry().size()));
}

QT_END_NAMESPACE
