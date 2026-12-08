#!/usr/bin/env python3
"""Writes ENV:Sys/ahi.prefs (FORM PREF, AHIU chunks) so that the device's default unit (0) and the
low-level API (AHI_NO_UNIT, AHI_DEFAULT_ID) use qrxhost.audio's mode at 48 kHz.
   make-ahiprefs.py OUT"""
import struct, sys
MODE = 0x00510001      # QRXHost:16 bit stereo++ (QRXHOST.s)
def chunk(cid, body):
    return cid + struct.pack('>I', len(body)) + body + (b'\0' if len(body) & 1 else b'')
def unit(n, channels):
    # struct AHIUnitPrefs: Unit, Obsolete, Channels, AudioMode, Frequency, MonitorVolume, InputGain,
    # OutputVolume, Input, Output
    return chunk(b'AHIU', struct.pack('>BBHIIIIIII', n, 0, channels, MODE, 48000, 0, 0x10000, 0x10000, 0, 0))
pref = b'PREF' + unit(0, 8) + unit(255, 0)
open(sys.argv[1], 'wb').write(b'FORM' + struct.pack('>I', len(pref)) + pref)
