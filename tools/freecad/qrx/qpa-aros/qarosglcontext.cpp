// Copyright (C) 2026 QRX OS One contributors
// SPDX-License-Identifier: LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include "qarosglcontext.h"
#include "qaroswindow.h"

#include <QtGui/qopenglcontext.h>
#include <QtGui/qwindow.h>
#include <qpa/qplatformsurface.h>
#include <QtGui/qopengl.h>

extern "C" {
#include "qgl_api.h"
}

QT_BEGIN_NAMESPACE

// QRX_QPA_DEBUG=1: the context's work on stderr (make current, swap, functions the door lacks)
static bool glDebug()
{
    static const bool on = qEnvironmentVariableIntValue("QRX_QPA_DEBUG") > 0;
    return on;
}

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

// The context current in this program (0: none), for code below Qt that asks the platform, such as
// Coin's coin_gl_current_context() (the GL door itself has no such query)
extern "C" { unsigned qrx_qgl_current = 0; }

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
    const bool ok = qgl_make_current(m_ctx, size.width(), size.height()) != 0;
    qrx_qgl_current = ok ? m_ctx : 0;
    if (glDebug())
        qDebug("qpa-aros: makeCurrent ctx %u %dx%d (%s) -> %d", m_ctx, size.width(), size.height(),
               surface->surface()->surfaceClass() == QSurface::Window ? "window" : "offscreen", ok);
    return ok;
}

void QArosGLContext::doneCurrent()
{
    qgl_make_current(0, 0, 0);
    qrx_qgl_current = 0;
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
    if (glDebug())
        qDebug("qpa-aros: swap ctx %u %dx%d", m_ctx, size.width(), size.height());
    qgl_read_frame(frame.bits(), int(frame.bytesPerLine()), size.width(), size.height());
    w->setShownImage(&frame);
    w->blit(frame, QRect(QPoint(), size), QPoint());
}

// The GL door passes the host's strings through (e.g. "4.5 (Compatibility Profile) Mesa"), but it
// carries OpenGL 2.1 only: Qt's RHI would take the version at its word and call GL 3/4 functions the
// door does not have. Qt asks for glGetString through getProcAddress, so it gets this one, which
// reports what the door can do.
typedef const GLubyte *(*GetStringFn)(GLenum);
static GetStringFn doorGetString;
static const GLubyte *QOPENGLF_APIENTRY arosGetString(GLenum name)
{
    const GLubyte *s = doorGetString(name);
    if (name == GL_VERSION) {
        static QByteArray v;
        if (v.isEmpty())
            v = QByteArray("2.1 (QRX GL door: ") + (s ? reinterpret_cast<const char *>(s) : "") + ")";
        return reinterpret_cast<const GLubyte *>(v.constData());
    }
    if (name == 0x8B8C /* GL_SHADING_LANGUAGE_VERSION */)
        return reinterpret_cast<const GLubyte *>("1.20");
    if (name == GL_EXTENSIONS && s) {
        // the host's extensions, less those whose entry points the door does not carry: Qt (and Coin)
        // take an extension's name as the promise that its functions exist
        static QByteArray filtered;
        if (filtered.isEmpty()) {
            static const struct { const char *ext, *fn; } needs[] = {
                { "GL_ARB_invalidate_subdata", "glInvalidateFramebuffer" },
                { "GL_EXT_discard_framebuffer", "glDiscardFramebufferEXT" },
                { "GL_ARB_vertex_array_object", "glBindVertexArray" },
                { "GL_APPLE_vertex_array_object", "glBindVertexArrayAPPLE" },
                { "GL_OES_vertex_array_object", "glBindVertexArrayOES" },
                { "GL_ARB_texture_storage", "glTexStorage2D" },
                { "GL_EXT_texture_storage", "glTexStorage2DEXT" },
                { "GL_ARB_texture_storage_multisample", "glTexStorage2DMultisample" },
                { "GL_ARB_texture_multisample", "glTexImage2DMultisample" },
                { "GL_ARB_map_buffer_range", "glMapBufferRange" },
                { "GL_ARB_timer_query", "glQueryCounter" },
                { "GL_EXT_timer_query", "glGetQueryObjecti64vEXT" },
                { "GL_KHR_debug", "glDebugMessageCallback" },
                { "GL_ARB_debug_output", "glDebugMessageCallbackARB" },
                { "GL_ARB_texture_buffer_object", "glTexBufferARB" },
                { "GL_EXT_framebuffer_blit", "glBlitFramebufferEXT" },
                { "GL_EXT_framebuffer_multisample", "glRenderbufferStorageMultisampleEXT" },
                { "GL_ARB_framebuffer_object", "glBlitFramebuffer" },
                { "GL_ARB_geometry_shader4", "glProgramParameteriARB" },
                { "GL_ARB_uniform_buffer_object", "glBindBufferBase" },
                { "GL_ARB_sync", "glFenceSync" },
                { "GL_ARB_instanced_arrays", "glVertexAttribDivisorARB" },
                { "GL_ARB_draw_instanced", "glDrawArraysInstancedARB" },
                { "GL_ARB_get_program_binary", "glGetProgramBinary" },
                { "GL_ARB_compute_shader", "glDispatchCompute" },
                { "GL_ARB_shader_image_load_store", "glBindImageTexture" },
                { "GL_ARB_tessellation_shader", "glPatchParameteri" },
                { "GL_ARB_vertex_attrib_binding", "glBindVertexBuffer" },
                { "GL_ARB_copy_image", "glCopyImageSubData" },
                { "GL_ARB_buffer_storage", "glBufferStorage" },
                { "GL_ARB_draw_elements_base_vertex", "glDrawElementsBaseVertex" },
                { "GL_ARB_base_instance", "glDrawArraysInstancedBaseInstance" },
                { "GL_ARB_multi_draw_indirect", "glMultiDrawArraysIndirect" },
                { "GL_ARB_draw_indirect", "glDrawArraysIndirect" },
                { "GL_ARB_clear_texture", "glClearTexImage" },
                { "GL_ARB_direct_state_access", "glCreateBuffers" },
                { "GL_EXT_direct_state_access", "glNamedBufferDataEXT" },
                { "GL_ARB_texture_view", "glTextureView" },
                { "GL_KHR_blend_equation_advanced", "glBlendBarrierKHR" },
                { "GL_NV_blend_equation_advanced", "glBlendBarrierNV" },
            };
            // core-profile and GLES-only features the door's 2.1 context does not have at all
            static const char *const never[] = { "GL_ARB_ES3_compatibility", "GL_ARB_ES3_1_compatibility",
                "GL_ARB_ES3_2_compatibility", "GL_OVR_multiview", "GL_OVR_multiview2",
                "GL_KHR_blend_equation_advanced_coherent", "GL_NV_blend_equation_advanced_coherent",
                "GL_ARB_gl_spirv", "GL_ARB_spirv_extensions" };
            for (const QByteArray &e : QByteArray(reinterpret_cast<const char *>(s)).split(' ')) {
                if (e.isEmpty())
                    continue;
                bool keep = true;
                for (const char *n : never)
                    if (e == n)
                        keep = false;
                for (const auto &r : needs)
                    if (keep && e == r.ext && !qgl_GetProcAddress(r.fn))
                        keep = false;
                if (keep) {
                    filtered += e;
                    filtered += ' ';
                } else if (glDebug()) {
                    qDebug("qpa-aros: extension %s left out (the door lacks its functions)", e.constData());
                }
            }
        }
        return reinterpret_cast<const GLubyte *>(filtered.constData());
    }
    return s;
}

QFunctionPointer QArosGLContext::getProcAddress(const char *procName)
{
    if (!qstrcmp(procName, "glGetString")) {
        doorGetString = reinterpret_cast<GetStringFn>(qgl_GetProcAddress("glGetString"));
        return doorGetString ? reinterpret_cast<QFunctionPointer>(arosGetString) : nullptr;
    }
    void *f = qgl_GetProcAddress(procName);
    if (!f && glDebug())
        qDebug("qpa-aros: the GL door has no %s", procName);
    return reinterpret_cast<QFunctionPointer>(f);
}

QSurfaceFormat QArosOffscreenSurface::format() const
{
    return doorFormat(offscreenSurface()->requestedFormat());
}

QT_END_NAMESPACE
