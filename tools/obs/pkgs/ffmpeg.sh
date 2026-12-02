# FFmpeg 7.1.1 for PawCast: the KittyPlay port's archive and AROS patch (upstream/vlc, tools/vlc/patches),
# here with what OBS needs beyond playback: the encoders and muxers of recording (MP4, MOV, MKV, FLV,
# MPEG-TS, HLS segments), image decoding for the image source, avfilter and avdevice (obs-ffmpeg links
# them, without filters or devices). x264 is OBS's own encoder (obs-x264), not through libavcodec.
# FPU float decoders and encoders (the 68100EC64 FPU, -mhard-float through the GIMP wrapper).
# No --enable-gpl/--enable-version3: FFmpeg stays LGPL-2.1-or-later.
VDEC=h264,hevc,mpeg1video,mpeg2video,mpeg4,h263,flv,mjpeg,vp8,vp9,theora,vp3,png,gif,bmp,tiff,webp,targa,qtrle,rawvideo,ffv1,utvideo,prores
ADEC=aac,ac3,eac3,mp1float,mp2float,mp3float,flac,alac,vorbis,opus,pcm_s16le,pcm_s16be,pcm_s24le,pcm_f32le,pcm_s32le,pcm_alaw,pcm_mulaw
VENC=png,mjpeg,ffv1,utvideo,rawvideo,mpeg4,gif
AENC=aac,flac,alac,pcm_s16le,pcm_s24le,pcm_f32le,opus,ac3
MUX=mp4,mov,matroska,webm,flv,mpegts,hls,segment,adts,wav,flac,mp3,ogg,null,image2
DEMUX=matroska,mov,avi,flv,mpegts,mpegps,ogg,wav,mp3,aac,flac,h264,hevc,image2,png_pipe,jpeg_pipe,gif,bmp_pipe,webp_pipe,tiff_pipe,image_webp_pipe,concat,hls,mpegvideo,m4v,ivf,nut
PARSERS=h264,hevc,mpeg4video,mpegvideo,mpegaudio,aac,ac3,flac,vorbis,opus,vp8,vp9,mjpeg,png,gif,webp,bmp
BSF=h264_mp4toannexb,hevc_mp4toannexb,aac_adtstoasc,extract_extradata,dump_extradata,h264_metadata,hevc_metadata,vp9_superframe
mkdir -p "$B"; cd "$B"
"$S/configure" --prefix="$OBS_PREFIX" --enable-cross-compile --arch=m68k --cpu=generic --target-os=aros \
  --cc="$CROSS/m68k64-aros-cc" --cxx="$CROSS/m68k64-aros-c++" --ar="$CROSS/m68k64-aros-ar" \
  --ranlib="$CROSS/m68k64-aros-ranlib" --nm="$CROSS/m68k64-aros-nm" --strip="$CROSS/m68k64-aros-strip" \
  --pkg-config="$CROSS_PKG_CONFIG" --enable-static --disable-shared \
  --disable-programs --disable-doc --disable-network --disable-postproc --disable-everything \
  --enable-avdevice --enable-avfilter --enable-swscale --enable-swresample --enable-pthreads \
  --disable-runtime-cpudetect --disable-debug --disable-iconv --enable-zlib --disable-bzlib --disable-lzma \
  --disable-sdl2 --disable-xlib --disable-libxcb --disable-vulkan --disable-hwaccels \
  --optflags="$OBS_OPT_CFLAGS" --extra-cflags="-I$OBS_STAGE/include" --extra-ldflags="-L$OBS_STAGE/lib" \
  --enable-decoder=$VDEC,$ADEC --enable-encoder=$VENC,$AENC --enable-muxer=$MUX --enable-demuxer=$DEMUX \
  --enable-parser=$PARSERS --enable-bsf=$BSF --enable-protocol=file,pipe \
  --enable-filter=scale,format,null,anull,aresample,aformat,buffer,buffersink,abuffer,abuffersink
make -j"$(nproc)"
make install DESTDIR="$OBS_DESTDIR"
