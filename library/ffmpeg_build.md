# Playback-only FFmpeg for 3DS

The ARM archives are checked in. To rebuild, use devkitARM and the
[dependencies](./_devkitpro_install.md) through dav1d. Run from the repository
root in an MSYS2 or Linux shell. Set DEPS to your installed dependencies if
you are rebuilding them too. Use paths without spaces.

```bash
set -e
export LC_ALL=C
export PATH="$DEVKITARM/bin:$PATH"
repo="$PWD"
deps="${DEPS:-$repo/library}"
work="$(mktemp -d)"
out="$work/out"
git clone -b 3ds https://github.com/Core-2-Extreme/FFmpeg_for_3DS "$work/ffmpeg"
cd "$work/ffmpeg"
git checkout --detach 2a054b87a7bacf3bc55690f621cf56ed9cf1ba5d
./configure \
    --enable-cross-compile \
    --cross-prefix=$DEVKITARM/bin/arm-none-eabi- \
    --prefix="$out" \
    --cpu=armv6k \
    --arch=arm \
    --target-os=linux \
    --extra-cflags="-mfloat-abi=hard -mtune=mpcore -mtp=cp15 -Wno-error=incompatible-pointer-types -I$deps/include" \
    --extra-ldflags="-mfloat-abi=hard -L$deps/lib  -specs=3dsx.specs" \
    --extra-libs="-lctru" \
    --enable-optimizations \
    --disable-filters \
    --disable-devices \
    --disable-bsfs \
    --disable-parsers \
    --enable-parser="aac,h264,mpegvideo" \
    --disable-hwaccels \
    --disable-debug \
    --disable-stripping \
    --disable-programs \
    --disable-avdevice \
    --disable-postproc \
    --disable-avfilter \
    --disable-decoders \
    --disable-demuxers \
    --disable-encoders \
    --disable-muxers \
    --enable-inline-asm \
    --enable-vfp \
    --enable-armv5te \
    --enable-armv6 \
    --disable-neon \
    --disable-protocols \
    --disable-txtpages \
    --disable-podpages \
    --disable-manpages \
    --disable-htmlpages \
    --disable-doc \
    --enable-decoder="aac,ac3,flac,h261,h262,h263,h264,hevc,jpeg,jpeg2000,libdav1d,theora,mjpeg,mp1,mp2,mp3,mpeg1video,mpeg2video,mpeg4,msmpeg4*,opus,*pcm*,vorbis,vp9,webp,dvdsub,subrip,subviewer*,movtext,cook,ra_144,ra_288,rv10,rv20,rv30,rv40" \
    --enable-demuxer="aac,ac3,avi,h261,h262,h263,h264,hevc,matroska,m4v,mjpeg,mjpeg_2000,mpegvideo,mpjpeg,mp3,mov,mpegts,mpegps,*pcm*,ogg,vp8,vp9,wav,srt,subviewer*,rm" \
    --enable-protocol="file" \
    --enable-libdav1d \
    --enable-gpl \
    --enable-pthreads \
    --disable-autodetect \
    --enable-zlib
make -j8
make install
cd "$repo"
cp "$out"/lib/*.a library/lib/
cp -R "$out"/include/* library/include/
python -B scripts/check_ffmpeg.py
```

The check compares the ARM symbols with the playback set in tag 0.12.4.1.
The desktop video conversion scripts use their own FFmpeg installation.
