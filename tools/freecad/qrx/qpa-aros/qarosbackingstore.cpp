// Copyright (C) 2026 QRX OS One contributors
// SPDX-License-Identifier: LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include "qarosbackingstore.h"
#include "qaroswindow.h"

#include <QtGui/qwindow.h>

QT_BEGIN_NAMESPACE

QArosBackingStore::QArosBackingStore(QWindow *window)
    : QRasterBackingStore(window)
{
}

QArosBackingStore::~QArosBackingStore()
{
    if (window() && window()->handle())
        static_cast<QArosWindow *>(window()->handle())->setShownImage(nullptr);
}

void QArosBackingStore::flush(QWindow *window, const QRegion &region, const QPoint &offset)
{
    QArosWindow *w = static_cast<QArosWindow *>(window->handle());
    if (!w)
        return;
    if (window == this->window())
        w->setShownImage(&m_image);
    w->blit(m_image, region, offset);
}

QT_END_NAMESPACE
