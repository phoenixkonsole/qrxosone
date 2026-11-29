// Copyright (C) 2026 QRX OS One contributors
// SPDX-License-Identifier: LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
//
// Qt's platform plugin for AROS (QRX OS One 64): Intuition windows on the Workbench screen, Qt's
// raster engine for widgets, OpenGL through the board's GL door, FreeType fonts from a directory.
#include "qarosintegration.h"
#include "qaroswindow.h"
#include "qarosbackingstore.h"
#include "qaroseventdispatcher.h"
#if QT_CONFIG(opengl)
#include "qarosglcontext.h"
#endif
#include "qarosnative.h"

#include <QtCore/qcoreapplication.h>
#include <QtCore/qdir.h>
#include <QtCore/qvariant.h>
#include <QtGui/qwindow.h>
#include <QtGui/qguiapplication.h>
#include <QtGui/private/qguiapplication_p.h>
#include <QtGui/private/qfreetypefontdatabase_p.h>
#include <qpa/qplatformtheme.h>
#include <qpa/qwindowsysteminterface.h>

extern "C" int qgl_available(void);

QT_BEGIN_NAMESPACE

QArosIntegration *QArosIntegration::s_instance = nullptr;

// ------------------------------------------------------------------ screen

QArosScreen::QArosScreen()
{
    int w, h;
    qa_screen_info(&w, &h, &m_depth, &m_dpi);
    m_geometry = QRect(0, 0, w, h);
}

QRect QArosScreen::availableGeometry() const
{
    // the screen's title bar (the desktop's menu bar) stays free
    int l, t, r, b;
    qa_frame_guess(0, &l, &t, &r, &b);
    return m_geometry.adjusted(0, t, 0, 0);
}

QSizeF QArosScreen::physicalSize() const
{
    return QSizeF(m_geometry.width() * 25.4 / m_dpi, m_geometry.height() * 25.4 / m_dpi);
}

QWindow *QArosScreen::topLevelAt(const QPoint &p) const
{
    QArosWindow *w = static_cast<QArosWindow *>(qa_window_at(p.x(), p.y()));
    QArosIntegration *i = QArosIntegration::instance();
    return w && i && i->isOurs(w) ? w->window() : nullptr;
}

// ------------------------------------------------------------------ fonts

// FreeType from QT_QPA_FONTDIR (the app's lib/fonts, set by its Start script), else Qt's lib/fonts
class QArosFontDatabase : public QFreeTypeFontDatabase
{
public:
    QFont defaultFont() const override { return QFont(QStringLiteral("DejaVu Sans"), 9); }
    QStringList fallbacksForFamily(const QString &family, QFont::Style style, QFont::StyleHint styleHint,
                                   QChar::Script script) const override
    {
        Q_UNUSED(family); Q_UNUSED(style); Q_UNUSED(script);
        if (styleHint == QFont::Monospace || styleHint == QFont::TypeWriter)
            return { QStringLiteral("DejaVu Sans Mono"), QStringLiteral("DejaVu Sans") };
        if (styleHint == QFont::Serif)
            return { QStringLiteral("DejaVu Serif"), QStringLiteral("DejaVu Sans") };
        return { QStringLiteral("DejaVu Sans") };
    }
};

// ------------------------------------------------------------------ integration

QArosIntegration::QArosIntegration(const QStringList &parameters)
{
    Q_UNUSED(parameters);
    s_instance = this;
    if (!qa_init())
        qFatal("qpa-aros: no public screen (intuition, cybergraphics and layers.library are needed)");
}

QArosIntegration::~QArosIntegration()
{
    if (m_screen)
        QWindowSystemInterface::handleScreenRemoved(m_screen);
    s_instance = nullptr;
}

void QArosIntegration::initialize()
{
    m_screen = new QArosScreen;
    QWindowSystemInterface::handleScreenAdded(m_screen);
}

bool QArosIntegration::hasCapability(Capability cap) const
{
    switch (cap) {
    case ThreadedPixmaps: return true;
    case MultipleWindows: return true;
    case WindowActivation: return true;
    case NonFullScreenWindows: return true;
    case WindowManagement: return true;
#if QT_CONFIG(opengl)
    case OpenGL: return qgl_available() != 0;
    case RhiBasedRendering: return qgl_available() != 0;   // QOpenGLWidget is composited with GL
    case ThreadedOpenGL: return false;                     // one command stream per program
#endif
    case PaintEvents: return true;
    default: return QPlatformIntegration::hasCapability(cap);
    }
}

QPlatformWindow *QArosIntegration::createPlatformWindow(QWindow *window) const
{
    QArosWindow *w = new QArosWindow(window);
    w->initialize();
    return w;
}

QPlatformBackingStore *QArosIntegration::createPlatformBackingStore(QWindow *window) const
{
    return new QArosBackingStore(window);
}

#if QT_CONFIG(opengl)
QPlatformOpenGLContext *QArosIntegration::createPlatformOpenGLContext(QOpenGLContext *context) const
{
    return new QArosGLContext(context);
}

QPlatformOffscreenSurface *QArosIntegration::createPlatformOffscreenSurface(QOffscreenSurface *surface) const
{
    return new QArosOffscreenSurface(surface);
}
#endif

QAbstractEventDispatcher *QArosIntegration::createEventDispatcher() const
{
    return new QArosEventDispatcher;
}

QPlatformFontDatabase *QArosIntegration::fontDatabase() const
{
    if (!m_fontDatabase)
        m_fontDatabase.reset(new QArosFontDatabase);
    return m_fontDatabase.data();
}

QPlatformServices *QArosIntegration::services() const
{
    if (!m_services)
        m_services.reset(new QPlatformServices);
    return m_services.data();
}

QStringList QArosIntegration::themeNames() const
{
    return { QStringLiteral("aros") };
}

// Fusion, Qt's own style, which needs nothing from the system
class QArosTheme : public QPlatformTheme
{
public:
    QVariant themeHint(ThemeHint hint) const override
    {
        switch (hint) {
        case StyleNames: return QStringList { QStringLiteral("Fusion") };
        case UseFullScreenForPopupMenu: return false;
        case DialogButtonBoxLayout: return QVariant(int(0));   // Windows order
        case KeyboardScheme: return QVariant(int(WindowsKeyboardScheme));
        default: return QPlatformTheme::themeHint(hint);
        }
    }
};

QPlatformTheme *QArosIntegration::createPlatformTheme(const QString &name) const
{
    Q_UNUSED(name);
    return new QArosTheme;
}

QVariant QArosIntegration::styleHint(StyleHint hint) const
{
    switch (hint) {
    case CursorFlashTime: return 1000;
    case ShowIsFullScreen: return false;
    default: return QPlatformIntegration::styleHint(hint);
    }
}

void QArosIntegration::unregisterWindow(QArosWindow *w)
{
    m_windows.remove(w);
    if (m_mouseWindow == w)
        m_mouseWindow = nullptr;
}

Qt::KeyboardModifiers QArosIntegration::modifiers(unsigned qual) const
{
    Qt::KeyboardModifiers m;
    if (qual & QA_MOD_SHIFT) m |= Qt::ShiftModifier;
    if (qual & QA_MOD_CONTROL) m |= Qt::ControlModifier;
    if (qual & QA_MOD_ALT) m |= Qt::AltModifier;
    if (qual & QA_MOD_META) m |= Qt::MetaModifier;
    if (qual & QA_MOD_KEYPAD) m |= Qt::KeypadModifier;
    return m;
}

static int qtKeyOf(int key)
{
    switch (key) {
    case QA_KEY_ESCAPE: return Qt::Key_Escape;
    case QA_KEY_BACKSPACE: return Qt::Key_Backspace;
    case QA_KEY_TAB: return Qt::Key_Tab;
    case QA_KEY_RETURN: return Qt::Key_Return;
    case QA_KEY_ENTER: return Qt::Key_Enter;
    case QA_KEY_DELETE: return Qt::Key_Delete;
    case QA_KEY_INSERT: return Qt::Key_Insert;
    case QA_KEY_HOME: return Qt::Key_Home;
    case QA_KEY_END: return Qt::Key_End;
    case QA_KEY_PAGEUP: return Qt::Key_PageUp;
    case QA_KEY_PAGEDOWN: return Qt::Key_PageDown;
    case QA_KEY_HELP: return Qt::Key_Help;
    case QA_KEY_UP: return Qt::Key_Up;
    case QA_KEY_DOWN: return Qt::Key_Down;
    case QA_KEY_LEFT: return Qt::Key_Left;
    case QA_KEY_RIGHT: return Qt::Key_Right;
    case QA_KEY_SHIFT: return Qt::Key_Shift;
    case QA_KEY_CONTROL: return Qt::Key_Control;
    case QA_KEY_ALT: return Qt::Key_Alt;
    case QA_KEY_META: return Qt::Key_Meta;
    case QA_KEY_CAPSLOCK: return Qt::Key_CapsLock;
    case QA_KEY_PAUSE: return Qt::Key_Pause;
    case QA_KEY_PRINT: return Qt::Key_Print;
    case QA_KEY_SCROLLLOCK: return Qt::Key_ScrollLock;
    case QA_KEY_NUMLOCK: return Qt::Key_NumLock;
    default:
        if (key >= QA_KEY_F1 && key <= QA_KEY_F12)
            return Qt::Key_F1 + (key - QA_KEY_F1);
        return 0;
    }
}

void QArosIntegration::handleKey(QArosWindow *w, const qa_event &ev)
{
    // keys go to the focus window (popups get them from Qt itself)
    QWindow *target = QGuiApplication::focusWindow();
    if (!target)
        target = w->window();
    const Qt::KeyboardModifiers mods = modifiers(ev.qual);
    const QEvent::Type type = ev.down ? QEvent::KeyPress : QEvent::KeyRelease;
    int key = qtKeyOf(ev.key);
    QString text;
    if (!key && ev.ch) {
        const QChar c(char16_t(ev.ch));   // Latin-1 from the keymap
        key = c.toUpper().unicode();
        if (!(mods & Qt::ControlModifier))
            text = QString(c);
    } else if (key == Qt::Key_Return || key == Qt::Key_Enter) {
        text = QStringLiteral("\r");
    } else if (key == Qt::Key_Tab) {
        text = QStringLiteral("\t");
    } else if (key == Qt::Key_Backspace) {
        text = QString(QChar(8));
    } else if (key == Qt::Key_Escape) {
        text = QString(QChar(27));
    }
    if (!key)
        return;
    QWindowSystemInterface::handleKeyEvent(target, ev.time_ms, type, key, mods, text);
}

void QArosIntegration::processNativeEvents()
{
    qa_event ev;
    while (qa_next_event(&ev)) {
        QArosWindow *w = static_cast<QArosWindow *>(ev.user);
        if (!w || !m_windows.contains(w))
            continue;
        QWindow *win = w->window();
        const Qt::KeyboardModifiers mods = modifiers(ev.qual);
        switch (ev.type) {
        case QA_EV_MOUSE_MOVE:
        case QA_EV_BUTTON: {
            if (m_mouseWindow != w) {
                QWindowSystemInterface::handleEnterLeaveEvent(win, m_mouseWindow ? m_mouseWindow->window() : nullptr,
                                                              QPointF(ev.x, ev.y), QPointF(ev.rx, ev.ry));
                m_mouseWindow = w;
            }
            Qt::MouseButton button = Qt::NoButton;
            QEvent::Type type = QEvent::MouseMove;
            if (ev.type == QA_EV_BUTTON) {
                button = ev.button == 1 ? Qt::LeftButton : ev.button == 2 ? Qt::MiddleButton : Qt::RightButton;
                if (ev.down) { m_buttons |= button; type = QEvent::MouseButtonPress; }
                else { m_buttons &= ~button; type = QEvent::MouseButtonRelease; }
            }
            QWindowSystemInterface::handleMouseEvent(win, ev.time_ms, QPointF(ev.x, ev.y), QPointF(ev.rx, ev.ry),
                                                     m_buttons, button, type, mods);
            break;
        }
        case QA_EV_WHEEL: {
            // one notch is 120 eighths of a degree, as on every other platform
            const QPoint angle(ev.hwheel * 120, ev.wheel * 120);
            QWindowSystemInterface::handleWheelEvent(win, ev.time_ms, QPointF(ev.x, ev.y), QPointF(ev.rx, ev.ry),
                                                     QPoint(), angle, mods);
            break;
        }
        case QA_EV_KEY:
            handleKey(w, ev);
            break;
        case QA_EV_ACTIVE:
            w->setActiveFlag(ev.down != 0);
            if (ev.down)
                QWindowSystemInterface::handleFocusWindowChanged(win, Qt::ActiveWindowFocusReason);
            else if (QGuiApplication::focusWindow() == win)
                QWindowSystemInterface::handleFocusWindowChanged(nullptr, Qt::ActiveWindowFocusReason);
            break;
        case QA_EV_RESIZED:
            w->nativeResized(QRect(ev.x, ev.y, ev.w, ev.h));
            break;
        case QA_EV_CLOSE:
            QWindowSystemInterface::handleCloseEvent(win);
            break;
        case QA_EV_REFRESH:
            w->refresh();
            break;
        default:
            break;
        }
    }
}

QT_END_NAMESPACE
