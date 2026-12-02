ARES AV for QRX OS One 64
=========================

The antivirus of QRX OS One 64 (64-bit AROS on the 68100EC64, SMP), with the ClamAV 1.5.4 scanning
engine (libclamav). QRX OS One 64 brings ARES AV in SYS:ARES; this App Store package brings newer
versions between system releases. Both copies use the same folder SYS:ARES for signatures,
quarantine and settings.

Start
-----
  Start menu "ARES AV", the home menu, the terminal ("ares"), or:
  SYS:ARES/ARESAV                    the window (a second start brings it to the front)
  SYS:ARES/ARESAV SCAN path...       scan in the shell, all cores (QUARANTINE: move finds away)
  SYS:ARES/ARESAV file               one file: CLEAN/FOUND, return code 0 or 10
  SYS:ARES/ARESAV UPDATE             new signatures through the host
  SYS:ARES/ARESAV INFO               engine and signature databases
  SYS:ARES/ARESAV DAEMON             the engine without a window (see "Keep ready from boot")

Window: 1-5 switch the views, Esc closes, cursor up/down scrolls lists.

Signatures
----------
The official ClamAV databases (main.cvd, daily.cvd, bytecode.cvd) by Cisco Talos. "Update now"
asks the host (Raspberry Pi image: /qrx/netctl ares-update) to download them into
SYS:ARES/Signatures; libclamav checks the digital signature of every database when it loads it.
Without a host: copy the .cvd files into SYS:ARES/Signatures by hand.
The full databases need about 1 GB of RAM once loaded and take a while to load on the EC64:
"Keep ready from boot" loads them once in the background and every scan starts at once.
ARES AV checks the free memory first and does not load when there is too little (QRX OS One 64 would
stop when its memory runs out): give the guest more RAM (QRX64_RAM=4096) for the full databases.

RAR
---
RAR archives (1.5 to 4.x and RAR5, also solid) are unpacked with libarchive's free RAR readers instead of
the non-free UnRAR. Encrypted RAR entries are reported as encrypted, not unpacked.

Quarantine
----------
Finds moved there are scrambled (XOR) in SYS:ARES/Quarantine: they cannot run and are not reported
again. Restore puts a file back where it was (as "<name>.restored" if that name is taken again).

Source
------
github.com/phoenixkonsole/qrxosone, branch claude/qrx-22.5.11:
  upstream/clamav/   ClamAV 1.5.4, OpenSSL 3.5.5, libmspack 0.11 unchanged, with SHA256SUMS
  tools/aresav/      patches, ARES AV's own code, build scripts (README.md)

Licences
--------
ARES AV is based on ClamAV(R), (c) Cisco Systems, Inc. and contributors, GPL-2.0 (COPYING-ClamAV-*).
ClamAV is a registered trademark of Cisco Systems, Inc.; ARES AV is not made or endorsed by Cisco.
OpenSSL 3.5.5: Apache-2.0. libarchive 3.8.11 (RAR): BSD-2-Clause. ARES AV's own code: GPL-2.0 like ClamAV.
