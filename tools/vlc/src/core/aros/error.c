/*****************************************************************************
 * aros/error.c: error messages for QRX OS One 64
 *****************************************************************************
 * Copyright (C) 2026 QRX OS One
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation; either version 2.1 of the License, or
 * (at your option) any later version.
 *
 * AROS has neither strerror_l nor per-thread locales; its strerror() returns
 * entries of a constant table, which is safe to share between threads.
 *****************************************************************************/

#ifdef HAVE_CONFIG_H
# include "config.h"
#endif

#include <string.h>
#include <vlc_common.h>

const char *vlc_strerror_c(int errnum)
{
    const char *msg = strerror(errnum);
    return (msg != NULL) ? msg : "Unknown error";
}

const char *vlc_strerror(int errnum)
{
    return vlc_strerror_c(errnum);
}
