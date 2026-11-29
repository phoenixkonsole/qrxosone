/******************************************************************************
    The frontend's platform functions on QRX OS One 64 (m68k64-unknown-aros)
    Copyright (C) 2026 QRX OS One

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 2 of the License, or
    (at your option) any later version.

    What platform-x11.cpp does on Linux, without D-Bus, X11 and /proc: data files next to the
    program or under the install prefix (/APPS/<id>/share/obs/obs-studio), recordings in the
    user's home (HOME, else SYS:), the locale from LANG or AROS's locale.library preferences
    (env LANGUAGE set by the Start script).
******************************************************************************/

#include "platform.hpp"

#include <OBSApp.hpp>

#include <obs-config.h>
#include <util/bmem.h>
#include <util/platform.h>

#include <sstream>
#include <string>
#include <vector>
#include <unistd.h>
#include <stdlib.h>

using std::ostringstream;
using std::string;
using std::vector;

/* AROS runs each program once per start; there is no session-wide instance registry */
void CheckIfAlreadyRunning(bool &already_running)
{
	already_running = false;
}

static inline bool check_path(const char *data, const char *path, string &output)
{
	ostringstream str;
	str << path << data;
	output = str.str();

	blog(LOG_DEBUG, "Attempted path: %s", output.c_str());

	return (access(output.c_str(), R_OK) == 0);
}

#define INSTALL_DATA_PATH OBS_INSTALL_PREFIX "/" OBS_DATA_PATH "/obs-studio/"

bool GetDataFilePath(const char *data, string &output)
{
	char *data_path = getenv("OBS_DATA_PATH");
	if (data_path != NULL && check_path(data, data_path, output))
		return true;

	char *relative_data_path = os_get_executable_path_ptr("../" OBS_DATA_PATH "/obs-studio/");
	if (relative_data_path) {
		bool result = check_path(data, relative_data_path, output);
		bfree(relative_data_path);
		if (result)
			return true;
	}

	return check_path(data, INSTALL_DATA_PATH, output);
}

string GetDefaultVideoSavePath()
{
	const char *home = getenv("HOME");
	if (home && *home)
		return string(home);
	return string("/SYS");
}

vector<string> GetPreferredLocales()
{
	vector<string> matched;
	const char *env = getenv("LANGUAGE");
	if (!env || !*env)
		env = getenv("LANG");
	if (!env || !*env)
		return {};

	string messages = env;
	if (messages == "C" || messages == "POSIX")
		return {};
	/* AROS's language names (deutsch, english, ...) */
	if (messages == "deutsch")
		messages = "de-DE";
	else if (messages == "english")
		messages = "en-US";
	else if (messages == "français" || messages == "francais")
		messages = "fr-FR";
	else if (messages == "español" || messages == "espanol")
		messages = "es-ES";
	else if (messages == "italiano")
		messages = "it-IT";
	if (messages.size() > 2)
		messages[2] = '-';

	for (auto &locale_pair : GetLocaleNames()) {
		auto &locale = locale_pair.first;
		if (locale == messages.substr(0, locale.size()))
			return {locale};
		if (locale.substr(0, 2) == messages.substr(0, 2))
			matched.push_back(locale);
	}
	return matched;
}

bool IsAlwaysOnTop(QWidget *window)
{
	return (window->windowFlags() & Qt::WindowStaysOnTopHint) != 0;
}

void SetAlwaysOnTop(QWidget *window, bool enable)
{
	Qt::WindowFlags flags = window->windowFlags();
	if (enable)
		flags |= Qt::WindowStaysOnTopHint;
	else
		flags &= ~Qt::WindowStaysOnTopHint;
	window->setWindowFlags(flags);
	window->show();
}

bool SetDisplayAffinitySupported(void)
{
	return false;
}

void TaskbarOverlayInit() {}
void TaskbarOverlaySetStatus(TaskbarOverlayStatus) {}

bool HighContrastEnabled()
{
	return false;
}
