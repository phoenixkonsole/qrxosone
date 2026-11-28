/*****************************************************************************
 * aros/dirs.c: directories for QRX OS One 64 (AROS on the 68100EC64)
 *****************************************************************************
 * Copyright (C) 2026 QRX OS One
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation; either version 2.1 of the License, or
 * (at your option) any later version.
 *
 * The App Store installs the player into APPS:vlc; everything it reads and
 * writes stays there (PROGDIR:), so removing the folder removes all of it.
 * Paths are AmigaDOS paths: VLC's file:// URIs carry them as /Volume/dir
 * (see the AROS part of src/text/url.c).
 *****************************************************************************/

#ifdef HAVE_CONFIG_H
# include "config.h"
#endif

#include <vlc_common.h>
#include "../libvlc.h"
#include "config/configuration.h"

#include <stdlib.h>
#include <string.h>

char *config_GetDataDir (void)
{
    const char *path = getenv ("VLC_DATA_PATH");
    return strdup ((path != NULL) ? path : "PROGDIR:share");
}

char *config_GetLibDir (void)
{
    return strdup ("PROGDIR:");
}

static char *dir_or_home (const char *dir)
{
    return strdup (dir);
}

char *config_GetUserDir (vlc_userdir_t type)
{
    switch (type)
    {
        case VLC_CONFIG_DIR:
            return dir_or_home ("PROGDIR:config");
        case VLC_DATA_DIR:
            return dir_or_home ("PROGDIR:data");
        case VLC_CACHE_DIR:
            return dir_or_home ("PROGDIR:cache");
        case VLC_HOME_DIR:
        default:
        {
            const char *home = getenv ("HOME");
            return strdup (home != NULL ? home : "SYS:");
        }
    }
}
