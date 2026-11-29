// Copyright (C) 2026 QRX OS One contributors
// SPDX-License-Identifier: LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#ifndef QAROSGLCONTEXT_H
#define QAROSGLCONTEXT_H

#include <qpa/qplatformopenglcontext.h>
#include <qpa/qplatformoffscreensurface.h>
#include <QtGui/qsurfaceformat.h>

QT_BEGIN_NAMESPACE

// OpenGL on the host: a context of the board's GL 2.1 door (service 8, tools/qrxgl68k/guest).
// The host draws into a framebuffer object of the window's size; swapBuffers reads the frame back
// (A R G B bytes, top row first: QImage::Format_RGB32 here) and puts it into the Intuition window.
class QArosGLContext : public QPlatformOpenGLContext
{
public:
    explicit QArosGLContext(QOpenGLContext *context);
    ~QArosGLContext() override;

    QSurfaceFormat format() const override { return m_format; }
    void swapBuffers(QPlatformSurface *surface) override;
    bool makeCurrent(QPlatformSurface *surface) override;
    void doneCurrent() override;
    bool isSharing() const override { return m_share != 0; }
    bool isValid() const override { return m_ctx != 0; }
    QFunctionPointer getProcAddress(const char *procName) override;

    unsigned id() const { return m_ctx; }

private:
    unsigned m_ctx = 0;
    unsigned m_share = 0;
    QSize m_size;
    QSurfaceFormat m_format;
};

class QArosOffscreenSurface : public QPlatformOffscreenSurface
{
public:
    explicit QArosOffscreenSurface(QOffscreenSurface *s) : QPlatformOffscreenSurface(s) {}
    QSurfaceFormat format() const override;
    bool isValid() const override { return true; }
};

QT_END_NAMESPACE

#endif
