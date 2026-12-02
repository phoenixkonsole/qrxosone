/*****************************************************************************
 * aros/plugin.c: no loadable modules on QRX OS One 64
 *****************************************************************************
 * Copyright (C) 2026 QRX OS One
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation; either version 2.1 of the License, or
 * (at your option) any later version.
 *
 * lld has no shared objects for m68k64 yet: every module is linked into
 * the program (vlc_static_modules, see tools/vlc/src/bin/qrxvlc.c).
 *****************************************************************************/

#ifdef HAVE_CONFIG_H
# include "config.h"
#endif

#include <vlc_common.h>
#include "modules/modules.h"

int module_Load (vlc_object_t *p_this, const char *path,
                 module_handle_t *p_handle, bool lazy)
{
    (void) p_this; (void) path; (void) p_handle; (void) lazy;
    return -1;
}

void module_Unload( module_handle_t handle )
{
    (void) handle;
}

void *module_Lookup( module_handle_t handle, const char *psz_function )
{
    (void) handle; (void) psz_function;
    return NULL;
}
