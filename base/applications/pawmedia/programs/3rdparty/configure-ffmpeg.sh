#!/bin/bash
# The parts of FFmpeg that PawOS uses. Run it in an empty folder:
#   ZLIB_INCLUDE=... ZLIB_LIB=... PKG_CONFIG_LIBDIR=(where build-dav1d.sh put dav1d.pc) bash configure-ffmpeg.sh FFMPEG_SOURCE [more options]
# H.264, HEVC and the other formats with living patents are left out on purpose, see README.md.
# The list of decoders was checked against the one Fedora ships (rpms/ffmpeg, enable_decoders).
"$1/configure" --arch=x86_64 --target-os=mingw32 --cross-prefix=x86_64-w64-mingw32- --pkg-config=pkg-config \
 --disable-everything --disable-autodetect --enable-zlib --enable-libdav1d --disable-programs --disable-doc --disable-network --disable-avdevice --disable-avfilter \
 --disable-debug --enable-w32threads --disable-shared --enable-static --extra-cflags="-D_WIN32_WINNT=0x0601 -D__USE_MINGW_ANSI_STDIO=0 -I$ZLIB_INCLUDE" --extra-ldflags="-L$ZLIB_LIB" "${@:2}" \
 --enable-protocol=file --enable-bsf=h264_mp4toannexb,extract_extradata,vp9_superframe_split --enable-encoder=aac,opus --enable-muxer=mp4,webm \
 --enable-demuxer=aac,ac3,aiff,amr,ape,asf,au,avi,caf,flac,flv,h264,matroska,mov,mp3,mpegps,mpegts,mpegvideo,m4v,ogg,wav,w64,wv \
 --enable-parser=aac,aac_latm,ac3,flac,h264,mpeg4video,mpegaudio,mpegvideo,opus,vorbis,vp3,vp8,vp9,mjpeg,h263,av1 \
 --enable-decoder=aac,ac3,alac,amrnb,amrwb,ape,flac,mp1float,mp2float,mp3float,opus,vorbis,wavpack,wmav1,wmav2,gsm_ms,adpcm_ima_wav,adpcm_ms,adpcm_ima_qt,pcm_alaw,pcm_mulaw,pcm_s8,pcm_u8,pcm_s16le,pcm_s16be,pcm_s24le,pcm_s24be,pcm_s32le,pcm_s32be,pcm_f32le,pcm_f32be,pcm_f64le,pcm_bluray,pcm_dvd \
 --enable-decoder=mpeg1video,mpeg2video,mpeg4,msmpeg4v1,msmpeg4v2,msmpeg4v3,h263,flv,mjpeg,png,theora,vp3,vp6,vp6f,vp6a,vp8,vp9,wmv1,wmv2,cinepak,msvideo1,rawvideo,libdav1d
