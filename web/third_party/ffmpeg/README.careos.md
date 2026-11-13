# FFmpeg in CareOS (decoders only)

Source: FFmpeg 7.1 release tarball (https://ffmpeg.org/releases/ffmpeg-7.1.tar.xz),
licensed LGPL 2.1 or later (COPYING.LGPLv2.1, LICENSE.md). No GPL or nonfree
parts are enabled. Only the files the build below uses are kept here.

What is built: decoders for H.264, VP8, VP9, Theora (video) and AAC, Opus,
Vorbis, MP3 (sound); demuxers for MP4/MOV, Matroska/WebM and Ogg; libswresample
for sample-format conversion. No encoders, muxers, protocols, filters,
hardware acceleration, threads or assembly. apps/av_play.c is the only user.

FFmpeg's configure was not run. `careos_gen.js` (node) reads the unpacked
tarball's `configure` and Makefiles and writes config.h, config_components.h,
libavutil/avconfig.h, libavutil/ffversion.h, the codec/parser/demuxer/bsf
lists and careos_srcs.txt (the .c files the kernel Makefile compiles):

    node careos_gen.js <ffmpeg-7.1 dir>

The component choice is the `seeds` table at its top. After regenerating,
copy the files the sources include (gcc -MM) into this directory.

Kernel build (Makefile, FF_OBJ): FP flags (SSE2), builtins on,
`-include web/third_party/ffmpeg_careos.h` (errno values, PRI macros and
prototypes CareOS's small libc lacks); the missing C library functions are in
web/third_party/ffmpeg_shim.c, built with -fno-builtin (gcc would otherwise
turn sincos()'s own sin+cos into a call to sincos).

Host test under AddressSanitizer: `bash qa/next/av.sh [files]`.
