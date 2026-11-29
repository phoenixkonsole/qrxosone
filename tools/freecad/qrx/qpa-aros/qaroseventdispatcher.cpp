// Copyright (C) 2026 QRX OS One contributors
// SPDX-License-Identifier: LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include "qaroseventdispatcher.h"
#include "qarosintegration.h"
#include "qarosnative.h"

#include <QtCore/qthread.h>
#include <QtCore/private/qcore_unix_p.h>
#include <qpa/qwindowsysteminterface.h>

QT_BEGIN_NAMESPACE

// qcore_unix.cpp (QRX patch): qt_safe_poll calls this on the thread that set it
extern Q_CORE_EXPORT int (*qt_aros_poll_hook)(struct pollfd *, nfds_t, QDeadlineTimer);
extern Q_CORE_EXPORT void *qt_aros_poll_hook_thread;

static int arosPoll(struct pollfd *fds, nfds_t nfds, QDeadlineTimer deadline)
{
    for (;;) {
        // the descriptors first (the dispatcher's wake-up pipe, sockets), without waiting
        int r = ::poll(fds, nfds, 0);
        if (r != 0)
            return r;
        if (qa_pending())
            return 0;
        if (deadline.hasExpired())
            return 0;
        qint64 left = deadline.isForever() ? 10 : deadline.remainingTime();
        qa_wait(left > 10 ? 10 : int(left) + 1);
    }
}

QArosEventDispatcher::QArosEventDispatcher(QObject *parent)
    : QEventDispatcherUNIX(parent)
{
    qt_aros_poll_hook_thread = QThread::currentThreadId();
    qt_aros_poll_hook = arosPoll;
}

QArosEventDispatcher::~QArosEventDispatcher()
{
    qt_aros_poll_hook = nullptr;
}

bool QArosEventDispatcher::processEvents(QEventLoop::ProcessEventsFlags flags)
{
    if (QArosIntegration *i = QArosIntegration::instance())
        i->processNativeEvents();
    const bool didSend = QWindowSystemInterface::sendWindowSystemEvents(flags);
    // with window system events delivered, do not block: the caller loops
    if (didSend)
        flags &= ~QEventLoop::WaitForMoreEvents;
    const bool did = QEventDispatcherUNIX::processEvents(flags);
    return did || didSend;
}

QT_END_NAMESPACE
