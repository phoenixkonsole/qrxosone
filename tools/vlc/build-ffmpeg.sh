#!/bin/bash
# Builds FFmpeg (libavcodec, libavformat, libavutil, libswscale) statically for m68k64-unknown-aros
# into $VLC_WORK/sysroot. Only what VLC's avcodec, avformat and swscale modules use; fixed-point
# decoders where FFmpeg has them (aac_fixed, ac3_fixed, mp1/mp2/mp3 fixed): without the FPU every float
# operation is a call into the soft-float builtins. With QRX_FPU=1 the float decoders come too.
# -U__STRICT_ANSI__: newer AROS 64 headers hide POSIX functions (sysconf, getcwd) under __STRICT_ANSI__,
# which clang sets for FFmpeg's -std=c17.
# No --enable-gpl/--enable-version3: nothing used needs them, FFmpeg stays LGPL-2.1-or-later.
set -eu
. "$(dirname "$0")/env.sh"
qrx_mk_toolchain
S=$VLC_WORK/src/ffmpeg-$FFMPEG_VERSION; B=$VLC_WORK/build/ffmpeg
[ -f "$S/configure" ] || { echo "no $S: run fetch.sh first"; exit 1; }
mkdir -p "$B"; cd "$B"
VDEC=h264,hevc,mpeg1video,mpeg2video,mpeg4,h263,h263p,h263i,flv,msmpeg4v1,msmpeg4v2,msmpeg4v3,mjpeg,vp3,theora,vp6,vp6f,vp6a,vp8,vp9,wmv1,wmv2,wmv3,vc1,svq1,svq3,rv10,rv20,rv30,rv40,cinepak,msvideo1,huffyuv,ffvhuff,dvvideo,indeo3,indeo5,gif,png,bmp
ADEC=aac_fixed,ac3_fixed,eac3,mp1,mp2,mp3,flac,alac,vorbis,opus,wmav1,wmav2,cook,ra_144,ra_288,ape,wavpack,tta,dca,mlp,truehd,adpcm_ima_wav,adpcm_ms,adpcm_ima_qt,gsm,gsm_ms,amrnb,amrwb,speex,pcm_alaw,pcm_mulaw
# With the FPU (QRX_FPU=1) FFmpeg's float decoders come too; FFmpeg registers them before the
# fixed-point ones, so VLC gets aac, ac3 and mp3float then.
[ "${QRX_FPU:-0}" = 1 ] && ADEC=aac,ac3,mp1float,mp2float,mp3float,$ADEC
PARSERS=h264,hevc,mpeg4video,mpegvideo,mpegaudio,aac,ac3,flac,vorbis,opus,vp3,vp8,vp9,vc1,dca,mlp,mjpeg,h263,png,gif,cook
DEMUX=matroska,mov,avi,flv,mpegts,mpegps,ogg,wav,mp3,aac,flac,asf,rm,ape,wv,tta,dts,ac3,eac3,h264,hevc,m4v,mpegvideo,nut,aiff,au,caf,ivf,mxf,amr
"$S/configure" --prefix="$PREFIX" --enable-cross-compile --arch=m68k --cpu=generic --target-os=aros \
  --cc=m68k64-aros-clang --cxx=m68k64-aros-clang++ --ar=m68k64-aros-ar --ranlib=m68k64-aros-ranlib \
  --nm=m68k64-aros-nm --strip=m68k64-aros-strip --pkg-config=m68k64-aros-pkg-config \
  --enable-static --disable-shared \
  --disable-programs --disable-doc --disable-network --disable-avdevice --disable-avfilter --disable-postproc \
  --enable-swscale --enable-swresample --disable-everything --enable-pthreads --disable-runtime-cpudetect \
  --disable-debug --disable-iconv --disable-zlib --disable-bzlib --disable-lzma --disable-sdl2 \
  --disable-xlib --disable-libxcb --disable-vulkan --disable-hwaccels \
  --optflags="$QRX_CFLAGS -fno-math-errno" --extra-cflags=-U__STRICT_ANSI__ \
  --enable-decoder=$VDEC,$ADEC --enable-parser=$PARSERS --enable-demuxer=$DEMUX \
  --enable-bsf=h264_mp4toannexb,hevc_mp4toannexb,vp9_superframe_split,aac_adtstoasc --enable-protocol=file
make -j"$(nproc)"
make install
echo "FFmpeg $FFMPEG_VERSION installed into $PREFIX"
