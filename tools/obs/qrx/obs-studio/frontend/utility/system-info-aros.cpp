/******************************************************************************
    System information for the frontend (multitrack video) on QRX OS One 64
    Copyright (C) 2026 QRX OS One

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 2 of the License, or
    (at your option) any later version.
******************************************************************************/

#include "system-info.hpp"
#include <util/platform.h>
#include <util/qrx-board.h>

void system_info(GoLiveApi::Capabilities &capabilities)
{
	capabilities.gpu = std::nullopt; /* the host's GPU is behind the GL door, no encoder of its own */

	auto &cpu = capabilities.cpu;
	cpu.physical_cores = os_get_physical_cores();
	cpu.logical_cores = os_get_logical_cores();
	cpu.name = "68100EC64";
	cpu.speed = 0;

	auto &memory = capabilities.memory;
	memory.total = os_get_sys_total_size();
	memory.free = os_get_sys_free_size();

	auto &system = capabilities.system;
	system.name = "QRX OS One 64";
	system.release = "22.5.11";
	system.version = "AROS 64 (m68k64)";
	system.bits = 64;
	system.arm = false;
	system.armEmulation = false;
}
