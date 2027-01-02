#!/usr/bin/env bash
# Build openflip-media, which reads, draws and plays files, with MuPDF, libwebp and FFmpeg inside.
# Only their sources are used, and none of their programs are built.
# Fetching is an explicit setup step. Everything else runs offline.
set -euo pipefail
if [[ $# == 0 || $# == 1 || ($2 == --fetch && $# != 2) ]]; then
    echo 'Usage: bash scripts/media-build.sh WORK --fetch | OUTPUT_DIR [COMPILER [FLAG...]]' >&2
    exit 2
fi
here=$(dirname "$(dirname "$(realpath -e "$0")")")
work=$(realpath -e "$1")
mupdf=mupdf-1.28.7-source
webp=libwebp-1.6.0
ffmpeg=ffmpeg-9.0.3
pins=(
    "4052527c5064dc15033f8c2d842665afd409be520c9f52945ef703e5dec9d3ea $mupdf.tar.gz https://casper.mupdf.com/downloads/archive/$mupdf.tar.gz"
    "e4ab7009bf0629fd11982d4c2aa83964cf244cffba7347ecd39019a9e38c4564 $webp.tar.gz https://storage.googleapis.com/downloads.webmproject.org/releases/webp/$webp.tar.gz"
    "ca9648b3add91f598ae8fecdddc18d8e58adc210efff22fd14a3ed39664aa7da $ffmpeg.tar.xz https://ffmpeg.org/releases/$ffmpeg.tar.xz"
)
scratch=$(mktemp -d "$work/media-build.XXXXXX")
trap 'rm -rf -- "$scratch"' EXIT
for pin in "${pins[@]}"; do
    read -r digest name url <<< "$pin"
    if [[ $2 == --fetch && ! -e $work/$name && ! -L $work/$name ]]; then
        curl --proto '=https' --location --fail --silent --show-error --retry 3 --max-time 600 --max-filesize 134217728 "$url" -o "$scratch/$name"
        echo "$digest  $scratch/$name" | sha256sum --check --status || { echo "Wrong digest of $name" >&2; exit 1; }
        mv -n "$scratch/$name" "$work/$name" # Never over another download
    fi
    [[ -f $work/$name && ! -L $work/$name ]] || { echo "Missing $name. Run bash scripts/media-build.sh WORK --fetch" >&2; exit 1; }
    echo "$digest  $work/$name" | sha256sum --check --status || { echo "Wrong digest of $name" >&2; exit 1; }
done
if [[ $2 == --fetch ]]; then echo "OPENFLIP_MEDIA_SOURCE_OK"; exit 0; fi
mkdir -p "$2"
out=$(realpath -e "$2")
cc=${3:-$work/rootfs/host/bin/arm-linux-gcc}
if [[ $cc == cc ]]; then cxx=c++; else cxx=${cc%gcc}g++; fi
flags=("${@:4}")
if [[ $# -lt 4 ]]; then flags=(-O2 -mcpu=cortex-a7 -mfpu=neon-vfpv4); fi
ar=$("$cc" -print-prog-name=ar)
# The libraries are only built again if something about them changed.
key=$({ "$cc" --version; echo "$cc" "${flags[@]}"; cat "$0" "$here/scripts/media-build.patch"; } | sha256sum | cut -c 1-64)
if [[ ! -f $out/libraries.key || $(< "$out/libraries.key") != "$key" ]]; then
    rm -f "$out/libraries.key"
    for pin in "${pins[@]}"; do
        read -r _ name _ <<< "$pin"
        tar -xf "$work/$name" -C "$scratch" --no-same-owner
    done
    patch --directory="$scratch/$mupdf" --strip=1 --fuzz=0 --silent < "$here/scripts/media-build.patch"
    # Without scripts, colour profiles for print, ways to write files, hyphens for other
    # languages than English, and the letters of most languages that a file forgot to
    # bring. HarfBuzz is C++, but needs nothing of its library.
    off=(-DFZ_{ENABLE_{ICC,SPOT_RENDERING,OCR_OUTPUT,ODT_OUTPUT,DOCX_OUTPUT,OFFICE,TXT,HYPHEN_ALL},PLOTTERS_CMYK}=0)
    make -C "$scratch/$mupdf" -j"$(nproc)" -s build=release OUT="$scratch/mupdf" CC="$cc" CXX="$cxx" AR="$ar" LD=false \
        extract=no mujs=no brotli=no barcode=no tofu=yes tofu_cjk=yes \
        USE_SYSTEM_LIBS=no HAVE_X11=no HAVE_GLUT=no HAVE_CURL=no HAVE_OBJCOPY=no \
        XCFLAGS="-w ${flags[*]} ${off[*]} -DTOFU_HISTORIC -DTOFU_EMOJI" libs > /dev/null
    (
        cd "$scratch/$webp"
        mkdir o
        for source in src/dec/*.c src/demux/demux.c src/utils/*.c \
            src/dsp/{dec,dec_clip_tables,cpu,upsampling,yuv,rescaler,alpha_processing,filters,lossless}*.c; do
            echo "$source"
        done | xargs -P "$(nproc)" -I{} sh -c 'src=$1; shift; "$@" -I. -Isrc -c "$src" -o "o/$(basename "$src" .c).o"' sh {} "$cc" -O2 "${flags[@]}"
        "$ar" rcsD libwebp.a o/*.o
    )
    (
        # Only what a file is likely to have inside, and no way to write or fetch one. On the
        # phone its own ARM code does the work. Elsewhere plain C is enough, and a
        # sanitizer sees all of it.
        video=h264,hevc,vp8,vp9,mpeg4,h263,msmpeg4v2,msmpeg4v3,wmv1,wmv2,mjpeg,mpeg1video,mpeg2video
        sound=aac,mp1float,mp2float,mp3float,vorbis,opus,flac,alac,amrnb,amrwb,wmav1,wmav2,ac3,eac3,gsm,gsm_ms
        sound+=,adpcm_ima_wav,adpcm_ima_qt,adpcm_ms,pcm_s8,pcm_u8,pcm_s16le,pcm_s16be,pcm_s24le,pcm_s24be,pcm_s32le,pcm_f32le,pcm_alaw,pcm_mulaw
        files=mov,matroska,avi,asf,mpegts,mpegps,mpegvideo,mp3,aac,ogg,flac,wav,aiff,amr,caf,ac3
        parts=h264,hevc,vp8,vp9,mpeg4video,h263,mjpeg,mpegvideo,aac,mpegaudio,vorbis,opus,flac,ac3,gsm
        target=(--disable-asm)
        if [[ $("$cc" -dumpmachine) == arm* ]]; then
            target=(--enable-cross-compile --target-os=linux --arch=arm --cpu=cortex-a7 --cross-prefix="${cc%gcc}")
        fi
        mkdir "$scratch/ffmpeg"
        cd "$scratch/ffmpeg"
        "$scratch/$ffmpeg/configure" --prefix="$scratch/player" --cc="$cc" "${target[@]}" --enable-pic \
            --extra-cflags="${flags[*]} -ffunction-sections -fdata-sections" --extra-ldflags="${flags[*]}" \
            --disable-{everything,autodetect,programs,doc,network,avdevice,avfilter,debug,iconv} --enable-decoder=$video,$sound \
            --enable-demuxer=$files --enable-parser=$parts --enable-bsf=h264_mp4toannexb,vp9_superframe_split > configure.log ||
            { tail -n 20 configure.log >&2; exit 1; }
        make -j"$(nproc)" -s V=0 install-libs install-headers > make.log 2>&1 || { tail -n 20 make.log >&2; exit 1; }
    )
    rm -rf "$out/include"
    mkdir -p "$out/include/webp"
    cp "$scratch/mupdf/libmupdf.a" "$scratch/mupdf/libmupdf-third.a" "$scratch/$webp/libwebp.a" "$scratch/player/lib/"*.a "$out/"
    cp -r "$scratch/$mupdf/include/mupdf" "$out/include/"
    cp "$scratch/$webp/src/webp/"*.h "$out/include/webp/"
    cp -r "$scratch/player/include/"* "$out/include/"
    cp "$scratch/$mupdf/COPYING" "$out/mupdf.LICENSE"
    cp "$scratch/$webp/COPYING" "$out/libwebp.LICENSE"
    cp "$scratch/$ffmpeg/COPYING.LGPLv2.1" "$out/ffmpeg.LICENSE"
    echo "$key" > "$out/libraries.key"
fi
"$cc" -std=c11 -D_FILE_OFFSET_BITS=64 -Wall -Wextra -Werror "${flags[@]}" -I"$out/include" -I"$here/native" \
    "$here/native/media/"{host,check,code,kind,page,office,odf,rich,old,sheet,book,cells,letters,tar,film}.c "${OPENFLIP_CHIP_SOURCE:-$here/native/media/chip.c}" "$out/libmupdf.a" "$out/libmupdf-third.a" "$out/libwebp.a" \
    "$out/libav"{format,codec}.a "$out/libsw"{resample,scale}.a "$out/libavutil.a" -pthread -Wl,--gc-sections -lm -o "$out/openflip-media.new"
if [[ " ${flags[*]} " != *" -g "* ]]; then "$("$cc" -print-prog-name=strip)" "$out/openflip-media.new"; fi
mv "$out/openflip-media.new" "$out/openflip-media"
echo "OPENFLIP_MEDIA_BUILD_OK $(stat -c %s "$out/openflip-media")"
