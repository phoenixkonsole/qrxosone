// Copyright (C) 2026 QRX OS One contributors
// SPDX-License-Identifier: LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#ifndef QAROSWINDOW_H
#define QAROSWINDOW_H

#include <qpa/qplatformwindow.h>
#include <QtGui/qimage.h>

QT_BEGIN_NAMESPACE

struct qa_window;

class QArosWindow : public QPlatformWindow
{
public:
    explicit QArosWindow(QWindow *window);
    ~QArosWindow() override;

    void initialize() override;
    void setGeometry(const QRect &rect) override;
    QMargins frameMargins() const override;
    void setVisible(bool visible) override;
    void setWindowTitle(const QString &title) override;
    void setWindowFlags(Qt::WindowFlags flags) override;
    void setWindowState(Qt::WindowStates state) override;
    WId winId() const override { return WId(this); }
    void raise() override;
    void lower() override;
    bool isExposed() const override { return m_native != nullptr; }
    bool isActive() const override { return m_active; }
    void requestActivateWindow() override;
    void propagateSizeHints() override;
    QPoint mapToGlobal(const QPoint &pos) const override;
    QPoint mapFromGlobal(const QPoint &pos) const override;

    qa_window *native() const { return m_native; }
    bool borderless() const;
    // the last frame shown (the backing store's image or the GL frame), drawn again on refresh
    void setShownImage(const QImage *image) { m_shown = image; }
    void blit(const QImage &image, const QRegion &region, const QPoint &offset);
    void refresh();
    void nativeResized(const QRect &inner);
    void setActiveFlag(bool active) { m_active = active; }
    QImage &glFrame() { return m_glFrame; }

private:
    void open();
    void closeNative();

    qa_window *m_native = nullptr;
    const QImage *m_shown = nullptr;
    QImage m_glFrame;
    QRect m_normalGeometry;
    bool m_active = false;
    bool m_visible = false;
};

QT_END_NAMESPACE

#endif
