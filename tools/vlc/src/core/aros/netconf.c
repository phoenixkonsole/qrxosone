/*****************************************************************************
 * aros/netconf.c: network proxy for QRX OS One 64
 *****************************************************************************
 * Copyright (C) 2026 QRX OS One
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation; either version 2.1 of the License, or
 * (at your option) any later version.
 *
 * There is no libproxy and no posix_spawn: the proxy comes from the
 * http_proxy environment variable only (ENV:http_proxy), as elsewhere.
 *****************************************************************************/

#ifdef HAVE_CONFIG_H
# include "config.h"
#endif

#include <stdlib.h>
#include <string.h>
#include <vlc_common.h>
#include <vlc_network.h>

char *vlc_getProxyUrl(const char *url)
{
    (void) url;
    const char *p = getenv("http_proxy");
    return (p != NULL && *p != '\0') ? strdup(p) : NULL;
}
