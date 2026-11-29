/******************************************************************************
    qrx-capture: capture sources of QRX OS One 64
    Copyright (C) 2026 QRX OS One

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 2 of the License, or
    (at your option) any later version.
******************************************************************************/

#include <obs-module.h>

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("qrx-capture", "en-US")

MODULE_EXPORT const char *obs_module_description(void)
{
	return "Screen capture for QRX OS One 64";
}

extern struct obs_source_info qrx_screen_capture_info;

bool obs_module_load(void)
{
	obs_register_source(&qrx_screen_capture_info);
	return true;
}
