# Build a ffmpeg library for 3DS

It works on Ubuntu 24.04, it should also work on WSL. \
As of this writing, we are using `devkitARM r65-1`. \
For more information, see [README](../README.md#build).

* **⚠️Install [devkitpro](_devkitpro_install.md) first.⚠️**
* Note : This step is optional.
	* You may need to do this when :
		* You want to make a change to the library or
		* You want to change build config such as optimization and debug flag or
		* You want to use different revision of `devkitARM` as stated above

## Playback dependencies

The bundled ARMv6K archives use MPEG-TS and MPEG-PS demuxers and AAC,
H.264 and MPEG video parsers. Keep these options when rebuilding. MPEG-TS
also handles 192-byte M2TS packets. The decoder and demuxer lists are
independent. Selecting the MPEG-2 decoder alone does not enable TS or MPG.

The incremental build used the existing devkitARM r65 objects, rebuilt
`libavformat/{allformats,mpeg,mpegts,version}.o` and
`libavcodec/{parsers,h264_parser,mpegvideo_parser,aac_parser,aac_ac3_parser,version}.o`
with those components enabled, and replaced the corresponding archive members.
For a clean build, use the configure options below.

## All-in-one command
If you've done it before or experienced user, then just use this all-in-one command (and make an adjustment if needed such as -j value). \
If you want to know in detail, continue to the next section for step-by-step instructions.
```
git clone -b 3ds https://github.com/Core-2-Extreme/FFmpeg_for_3DS && cd FFmpeg_for_3DS && git reset --hard 2a054b87a7bacf3bc55690f621cf56ed9cf1ba5d && ./configure --enable-cross-compile --cross-prefix=/opt/devkitpro/devkitARM/bin/arm-none-eabi- --prefix=/opt/devkitpro/extra_lib --cpu=armv6k --arch=arm --target-os=linux --extra-cflags="-mfloat-abi=hard -mtune=mpcore -mtp=cp15 -Wno-error=incompatible-pointer-types -I/opt/devkitpro/extra_lib/include" --extra-ldflags="-mfloat-abi=hard -L/opt/devkitpro/extra_lib/lib  -specs=3dsx.specs" --extra-libs="-lctru" --enable-optimizations --disable-filters --disable-devices --disable-bsfs --disable-parsers --enable-parser="aac,h264,mpegvideo" --disable-hwaccels --disable-debug --disable-stripping --disable-programs --disable-avdevice --disable-postproc --disable-avfilter --disable-decoders --disable-demuxers --disable-encoders --disable-muxers --enable-inline-asm --enable-vfp --enable-armv5te --enable-armv6 --disable-neon --disable-protocols --disable-txtpages --disable-podpages --disable-manpages --disable-htmlpages --disable-doc --enable-decoder="aac,ac3,flac,h261,h262,h263,h264,hevc,jpeg,jpeg2000,libdav1d,theora,mjpeg,mp1,mp2,mp3,mpeg1video,mpeg2video,mpeg4,msmpeg4*,opus,*pcm*,vorbis,vp9,webp,dvdsub,subrip,subviewer*,movtext,cook,ra_144,ra_288,rv10,rv20,rv30,rv40" --enable-demuxer="aac,ac3,avi,h261,h262,h263,h264,hevc,matroska,m4v,mjpeg,mjpeg_2000,mpegvideo,mpjpeg,mp3,mov,mpegts,mpegps,*pcm*,ogg,vp8,vp9,wav,srt,subviewer*,rm" --enable-encoder="aac,ac3,libmp3lame,mp2,mpeg4,mjpeg,mpeg2video,libx264" --enable-muxer="mp4,mp3,mp2,ac3" --enable-protocol="file" --enable-libx264 --enable-libmp3lame --enable-libdav1d --enable-gpl --enable-pthreads && make -j 8 && sudo make install && cd ../ && echo Success.
```

## Clone and setup source code to specific version (commit)
Used commit : `Changed arg name` (`2a054b87a7bacf3bc55690f621cf56ed9cf1ba5d`).
```
git clone -b 3ds https://github.com/Core-2-Extreme/FFmpeg_for_3DS && cd FFmpeg_for_3DS && git reset --hard 2a054b87a7bacf3bc55690f621cf56ed9cf1ba5d
```

## Configure
```
./configure --enable-cross-compile --cross-prefix=/opt/devkitpro/devkitARM/bin/arm-none-eabi- --prefix=/opt/devkitpro/extra_lib --cpu=armv6k --arch=arm --target-os=linux --extra-cflags="-mfloat-abi=hard -mtune=mpcore -mtp=cp15 -Wno-error=incompatible-pointer-types -I/opt/devkitpro/extra_lib/include" --extra-ldflags="-mfloat-abi=hard -L/opt/devkitpro/extra_lib/lib  -specs=3dsx.specs" --extra-libs="-lctru" --enable-optimizations --disable-filters --disable-devices --disable-bsfs --disable-parsers --enable-parser="aac,h264,mpegvideo" --disable-hwaccels --disable-debug --disable-stripping --disable-programs --disable-avdevice --disable-postproc --disable-avfilter --disable-decoders --disable-demuxers --disable-encoders --disable-muxers --enable-inline-asm --enable-vfp --enable-armv5te --enable-armv6 --disable-neon --disable-protocols --disable-txtpages --disable-podpages --disable-manpages --disable-htmlpages --disable-doc --enable-decoder="aac,ac3,flac,h261,h262,h263,h264,hevc,jpeg,jpeg2000,libdav1d,theora,mjpeg,mp1,mp2,mp3,mpeg1video,mpeg2video,mpeg4,msmpeg4*,opus,*pcm*,vorbis,vp9,webp,dvdsub,subrip,subviewer*,movtext,cook,ra_144,ra_288,rv10,rv20,rv30,rv40" --enable-demuxer="aac,ac3,avi,h261,h262,h263,h264,hevc,matroska,m4v,mjpeg,mjpeg_2000,mpegvideo,mpjpeg,mp3,mov,mpegts,mpegps,*pcm*,ogg,vp8,vp9,wav,srt,subviewer*,rm" --enable-encoder="aac,ac3,libmp3lame,mp2,mpeg4,mjpeg,mpeg2video,libx264" --enable-muxer="mp4,mp3,mp2,ac3" --enable-protocol="file" --enable-libx264 --enable-libmp3lame --enable-libdav1d --enable-gpl --enable-pthreads
```

## Build and install
```
make -j 8 && sudo make install
```

## Go to parent directory
```
cd ../
```

Then, continue to : [finalize](copy_libraries.md)
