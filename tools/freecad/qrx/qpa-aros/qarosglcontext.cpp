// Copyright (C) 2026 QRX OS One contributors
// SPDX-License-Identifier: LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include "qarosglcontext.h"
#include "qaroswindow.h"

#include <QtGui/qopenglcontext.h>
#include <QtGui/qwindow.h>
#include <qpa/qplatformsurface.h>

extern "C" {
#include "qgl_api.h"
}

QT_BEGIN_NAMESPACE

static QSurfaceFormat doorFormat(const QSurfaceFormat &requested)
{
    QSurfaceFormat f = requested;
    f.setRenderableType(QSurfaceFormat::OpenGL);
    f.setVersion(2, 1);
    f.setProfile(QSurfaceFormat::NoProfile);
    f.setRedBufferSize(8);
    f.setGreenBufferSize(8);
    f.setBlueBufferSize(8);
    f.setAlphaBufferSize(8);
    f.setDepthBufferSize(24);
    f.setStencilBufferSize(8);
    f.setSwapBehavior(QSurfaceFormat::DoubleBuffer);
    return f;
}

QArosGLContext::QArosGLContext(QOpenGLContext *context)
{
    m_format = doorFormat(context->format());
    if (QOpenGLContext *s = context->shareContext())
        if (QArosGLContext *ps = static_cast<QArosGLContext *>(s->handle()))
            m_share = ps->id();
    if (qgl_available())
        m_ctx = qgl_create_context(m_share);
    if (!m_ctx)
        qWarning("qpa-aros: no OpenGL context (the machine has no GL door)");
}

QArosGLContext::~QArosGLContext()
{
    if (m_ctx)
        qgl_destroy_context(m_ctx);
}

bool QArosGLContext::makeCurrent(QPlatformSurface *surface)
{
    if (!m_ctx)
        return false;
    QSize size = m_size;
    if (surface->surface()->surfaceClass() == QSurface::Window) {
        size = static_cast<QPlatformWindow *>(surface)->geometry().size();
    } else if (!size.isValid()) {
        size = QSize(1, 1);   // an offscreen surface: whatever was current, else a pixel (FBOs do the work)
    }
    if (size.width() < 1) size.setWidth(1);
    if (size.height() < 1) size.setHeight(1);
    m_size = size;
    return qgl_make_current(m_ctx, size.width(), size.height()) != 0;
}

void QArosGLContext::doneCurrent()
{
    qgl_make_current(0, 0, 0);
}

void QArosGLContext::swapBuffers(QPlatformSurface *surface)
{
    if (surface->surface()->surfaceClass() != QSurface::Window)
        return;
    QArosWindow *w = static_cast<QArosWindow *>(surface);
    const QSize size = w->geometry().size();
    QImage &frame = w->glFrame();
    if (frame.size() != size)
        frame = QImage(size, QImage::Format_RGB32);
    if (m_size != size)   // a resize between makeCurrent and swap: the host frame has the old size
        return;
    qgl_read_frame(frame.bits(), int(frame.bytesPerLine()), size.width(), size.height());
    w->setShownImage(&frame);
    w->blit(frame, QRect(QPoint(), size), QPoint());
}

QFunctionPointer QArosGLContext::getProcAddress(const char *procName)
{
    return reinterpret_cast<QFunctionPointer>(qgl_GetProcAddress(procName));
}

QSurfaceFormat QArosOffscreenSurface::format() const
{
    return doorFormat(offscreenSurface()->requestedFormat());
}

QT_END_NAMESPACE
