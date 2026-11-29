/*****************************************************************************
 * aros/rand.c: random numbers for QRX OS One 64
 *****************************************************************************
 * Copyright (C) 2026 QRX OS One
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation; either version 2.1 of the License, or
 * (at your option) any later version.
 *
 * There is no /dev/urandom: the bytes come from the host's getentropy
 * through the board (arc4random_buf of libqrxaroscompat), which aborts
 * rather than give guessable numbers when the host door is missing.
 *****************************************************************************/

#ifdef HAVE_CONFIG_H
# include "config.h"
#endif

#include <stddef.h>
#include <vlc_common.h>
#include <vlc_rand.h>

void arc4random_buf(void *, size_t);

void vlc_rand_bytes (void *buf, size_t len)
{
    arc4random_buf (buf, len);
}
