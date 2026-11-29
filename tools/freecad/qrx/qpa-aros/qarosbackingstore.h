// Copyright (C) 2026 QRX OS One contributors
// SPDX-License-Identifier: LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#ifndef QAROSBACKINGSTORE_H
#define QAROSBACKINGSTORE_H

#include <QtGui/private/qrasterbackingstore_p.h>

QT_BEGIN_NAMESPACE

// Qt's raster backing store (an image in the screen's format, RGB32: A R G B bytes on this
// big-endian CPU, which WritePixelArray(RECTFMT_ARGB) reads as it is); a flush copies the
// changed rectangles into the Intuition window.
class QArosBackingStore : public QRasterBackingStore
{
public:
    explicit QArosBackingStore(QWindow *window);
    ~QArosBackingStore() override;
    void flush(QWindow *window, const QRegion &region, const QPoint &offset) override;
};

QT_END_NAMESPACE

#endif
