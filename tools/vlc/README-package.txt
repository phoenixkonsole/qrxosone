KittyPlay 1.0 for QRX OS One 64
===============================

KittyPlay is QRX OS One's media player: VLC media player 3.0.24
(VideoLAN, https://www.videolan.org/vlc/) with FFmpeg 7.1.1, ported to
QRX OS One 64 (64-bit AROS on the 68100EC64), with its own player window.
KittyPlay is not made or endorsed by VideoLAN; "VLC" is VideoLAN's trademark.

Start: "Start" in this folder, or from a shell:
    Stack 1000000
    APPS:kittyplay/KittyPlay [file or URL ...]
Files: the Open button (ASL requester), the command line, or drag them
from the desktop onto the window.

Keys:  Space play/pause   S stop   N/P next/previous   O open
       Left/Right -10/+10 s (with Shift -1/+1 min)   Up/Down volume
       M mute   F or double click: full screen   Esc leave full screen
       Q quit

Plays: MP4/MOV, Matroska/WebM, AVI, MPEG-PS/TS, FLV, Ogg, ASF/WMV, MP3,
AAC, FLAC, WAV and more; video H.264, HEVC, MPEG-1/2/4, VP8, VP9, VC-1,
Theora; audio AAC, MP3, AC-3, E-AC-3, FLAC, Vorbis, Opus, ALAC, PCM.
No subtitles rendering yet (no FreeType), no streaming output.

Faster on slow machines (settings in APPS:kittyplay/config, or on the command line):
    --avcodec-skiploopfilter=4   skip H.264/HEVC deblocking entirely
    --avcodec-skip-frame=1       skip non-reference frames
    --qrx-aout-latency=300       more audio buffer against drop-outs
Several cores: with the machine's QRX_EC64_SMP_SPREAD=1 the decoder
threads (one per core) run on all cores.
This build uses the 68100EC64's FPU: it needs a QRX OS One 64 that saves
the FPU with each task (from November 29, 2026).

Licences: VLC is GPL-2.0-or-later (libVLC LGPL-2.1-or-later), FFmpeg is
LGPL-2.1-or-later; see the COPYING files. The complete source, with the
QRX OS One changes as separate patches, is in the QRX OS One repository:
tools/vlc (build scripts, patches, the QRX modules) and upstream/vlc
(the unchanged VLC and FFmpeg release archives).
