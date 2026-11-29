// Copyright (C) 2026 QRX OS One contributors
// SPDX-License-Identifier: LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#ifndef QAROSEVENTDISPATCHER_H
#define QAROSEVENTDISPATCHER_H

#include <QtCore/private/qeventdispatcher_unix_p.h>

QT_BEGIN_NAMESPACE

// The GUI thread's dispatcher: Qt's Unix dispatcher (timers, posted events, descriptors), whose
// wait also returns when Intuition messages arrive (qt_aros_poll_hook, set for this thread), and
// which turns those messages into window system events first.
class QArosEventDispatcher : public QEventDispatcherUNIX
{
    Q_OBJECT
public:
    explicit QArosEventDispatcher(QObject *parent = nullptr);
    ~QArosEventDispatcher() override;
    bool processEvents(QEventLoop::ProcessEventsFlags flags) override;
};

QT_END_NAMESPACE

#endif
