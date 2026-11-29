/******************************************************************************
    Window titles for the automatic scene switcher on QRX OS One 64
    Copyright (C) 2026 QRX OS One

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 2 of the License, or
    (at your option) any later version.

    The titles of the windows on the public screens (Intuition's list, read under LockIBase),
    and the title of the active window, as auto-scene-switcher-nix.cpp gets them from X11.
******************************************************************************/

#include <proto/intuition.h>
#include <intuition/intuitionbase.h>
#include <intuition/screens.h>
#undef Wait
#undef Read
#undef Write
#undef Close
#undef Open

#include <util/platform.h>
#include "auto-scene-switcher.hpp"

using namespace std;

void CleanupSceneSwitcher() {}

void GetWindowList(vector<string> &windows)
{
	windows.clear();
	ULONG lock = LockIBase(0);
	for (struct Screen *scr = IntuitionBase->FirstScreen; scr; scr = scr->NextScreen)
		for (struct Window *win = scr->FirstWindow; win; win = win->NextWindow)
			if (win->Title && win->Title[0])
				windows.emplace_back((const char *)win->Title);
	UnlockIBase(lock);
}

void GetCurrentWindowTitle(string &title)
{
	title.clear();
	ULONG lock = LockIBase(0);
	struct Window *win = IntuitionBase->ActiveWindow;
	if (win && win->Title)
		title = (const char *)win->Title;
	UnlockIBase(lock);
}
