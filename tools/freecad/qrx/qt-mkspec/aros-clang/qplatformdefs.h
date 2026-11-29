// Copyright (C) 2026 QRX OS One contributors
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#ifndef QPLATFORMDEFS_H
#define QPLATFORMDEFS_H

// AROS (QRX OS One 64): the POSIX layer of AROS' C library (posixc) and libqrxaroscompat
#include "qglobal.h"

#include <unistd.h>
#include <pthread.h>
#include <dirent.h>
#include <fcntl.h>
#include <signal.h>

#include <sys/types.h>
#include <sys/time.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <netinet/in.h>

#include "../common/posix/qplatformdefs.h"

#define QT_SOCKLEN_T        socklen_t

#define QT_SNPRINTF         ::snprintf
#define QT_VSNPRINTF        ::vsnprintf
#undef QT_OPEN_LARGEFILE
#define QT_OPEN_LARGEFILE   0


#endif // QPLATFORMDEFS_H
