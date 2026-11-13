// Generate FFmpeg config headers + component lists + source list without running configure.
// node ffgen.js <ffmpeg-dir>
const fs = require('fs'), path = require('path');
const D = process.argv[2];
const cfg = fs.readFileSync(path.join(D, 'configure'), 'utf8');

const seeds = {
  decoder: ['h264', 'hevc', 'mpeg4', 'vp8', 'vp9', 'theora', 'aac', 'opus', 'vorbis', 'mp3float', 'ac3', 'eac3'],
  demuxer: ['mov', 'matroska', 'ogg'],
  parser: ['h264', 'hevc', 'mpeg4video', 'vp8', 'vp9', 'aac', 'ac3', 'opus', 'vorbis', 'mpegaudio'],
  bsf: [],
};
const base = ['avutil', 'avcodec', 'avformat', 'swresample', 'small', 'safe_bitstream_reader'];

// name_select="a b c" (and multi-line); also _deps for info
const sel = {}, deps = {};
for (const m of cfg.matchAll(/^([a-z0-9_]+)_(select|deps)="([^"]*)"/gm)) {
  (m[2] === 'select' ? sel : deps)[m[1]] = m[3].split(/\s+/).filter(Boolean);
}
const on = new Set();
function enable(n) {
  if (on.has(n)) return;
  on.add(n);
  for (const s of sel[n] || []) enable(s);
  for (const s of deps[n] || []) { if (!/^(zlib|bzlib|lzma|iconv|pthreads|threads|gpl|nonfree|version3)$/.test(s)) enable(s); }
}
base.forEach(enable);
for (const [k, list] of Object.entries(seeds)) for (const x of list) enable(`${x}_${k}`);
enable('safe_bitstream_reader');

// collect every CONFIG_/HAVE_/ARCH_ token used in the libraries
const libs = ['libavutil', 'libavcodec', 'libavformat', 'libswresample', 'compat'];
const archDirs = /\/(x86|arm|aarch64|mips|ppc|loongarch|riscv|neon|alpha|sh4|sparc|bfin|avr32|tests|vulkan|cuda|d3d12va|opencl|hwcontext_.*)\//;
const tokens = { CONFIG: new Set(), HAVE: new Set(), ARCH: new Set() };
function walk(dir) {
  for (const e of fs.readdirSync(dir, { withFileTypes: true })) {
    const p = path.join(dir, e.name);
    if (e.isDirectory()) { walk(p); continue; }
    if (!/\.(c|h)$/.test(e.name)) continue;
    const t = fs.readFileSync(p, 'utf8');
    for (const m of t.matchAll(/\b(CONFIG|HAVE|ARCH)_([A-Z0-9_]+)\b/g)) tokens[m[1]].add(m[2]);
  }
}
libs.forEach(l => walk(path.join(D, l)));
// configure's own lists too
for (const m of cfg.matchAll(/\b(HAVE|ARCH)_LIST\b/g)) {}

const have1 = new Set(`
FAST_UNALIGNED FAST_64BIT FAST_CLZ FAST_CMOV LOCAL_ALIGNED SIMD_ALIGN_16 SIMD_ALIGN_32 SIMD_ALIGN_64
ATTRIBUTE_PACKED ATTRIBUTE_MAY_ALIAS PRAGMA_DEPRECATED STRUCT_TIMESPEC
CBRT CBRTF COPYSIGN COSF ERF EXP2 EXP2F EXPF HYPOT ISFINITE ISINF ISNAN LDEXPF LLRINT LLRINTF LOG2 LOG2F
LOG10F LRINT LRINTF POWF RINT ROUND ROUNDF SINF TRUNC TRUNCF ATANF ATAN2F
`.split(/\s+/).filter(Boolean));

const C = n => n.toUpperCase();
let out = `/* Generated for CareOS by ffgen.js (FFmpeg configure was not run). */
#ifndef FFMPEG_CONFIG_H
#define FFMPEG_CONFIG_H
#define FFMPEG_CONFIGURATION "careos-decoders"
#define FFMPEG_LICENSE "LGPL version 2.1 or later"
#define CONFIG_THIS_YEAR 2024
#define FFMPEG_DATADIR "/system/ffmpeg"
#define AVCONV_DATADIR "/system/ffmpeg"
#define CC_IDENT "gcc"
#define OS_NAME careos
#define EXTERN_PREFIX ""
#define EXTERN_ASM
#define BUILDSUF ""
#define SLIBSUF ""
#define SWS_MAX_FILTER_SIZE 256
#define av_restrict restrict
#define HAVE_AV_CONFIG_H 1
`;
for (const a of [...tokens.ARCH].sort()) out += `#define ARCH_${a} 0\n`;
for (const h of [...tokens.HAVE].sort()) if (h !== 'AV_CONFIG_H') out += `#define HAVE_${h} ${have1.has(h) ? 1 : 0}\n`;
const cfgOn = new Set([...on].map(C));
for (const c of [...tokens.CONFIG].sort()) {
  if (c === 'THIS_YEAR') continue;
  out += `#define CONFIG_${c} ${cfgOn.has(c) ? 1 : 0}\n`;
}
out += '#endif\n';
fs.writeFileSync(path.join(D, 'config.h'), out);
fs.writeFileSync(path.join(D, 'config_components.h'), '#include "config.h"\n');
fs.mkdirSync(path.join(D, 'libavutil'), { recursive: true });
fs.writeFileSync(path.join(D, 'libavutil/avconfig.h'), '#ifndef AVUTIL_AVCONFIG_H\n#define AVUTIL_AVCONFIG_H\n#define AV_HAVE_BIGENDIAN 0\n#define AV_HAVE_FAST_UNALIGNED 1\n#endif\n');
fs.writeFileSync(path.join(D, 'libavutil/ffversion.h'), '#ifndef AVUTIL_FFVERSION_H\n#define AVUTIL_FFVERSION_H\n#define FFMPEG_VERSION "7.1-careos"\n#endif\n');

// component lists: use the declaration order from allcodecs.c etc.
function list(file, rx, type, arr, name, enabled) {
  const src = fs.readFileSync(path.join(D, file), 'utf8');
  const items = [];
  for (const m of src.matchAll(rx)) if (enabled(m[1])) items.push(m[1]);
  return `static const ${type} * const ${arr}[] = {\n${items.map(i => `    &${i},`).join('\n')}\n    NULL };\n`;
}
const isOn = (suffix) => (sym) => { const m = sym.match(/^ff_(.+)$/); return m && on.has(m[1]); };
fs.writeFileSync(path.join(D, 'libavcodec/codec_list.c'),
  list('libavcodec/allcodecs.c', /extern const FFCodec\s+(ff_[a-z0-9_]+);/g, 'FFCodec', 'codec_list', 0, isOn()));
fs.writeFileSync(path.join(D, 'libavcodec/parser_list.c'),
  list('libavcodec/parsers.c', /extern const AVCodecParser\s+(ff_[a-z0-9_]+);/g, 'AVCodecParser', 'parser_list', 0, isOn()));
fs.writeFileSync(path.join(D, 'libavcodec/bsf_list.c'),
  list('libavcodec/bitstream_filters.c', /extern const FFBitStreamFilter\s+(ff_[a-z0-9_]+);/g, 'FFBitStreamFilter', 'bitstream_filters', 0, isOn()));
fs.writeFileSync(path.join(D, 'libavformat/demuxer_list.c'),
  list('libavformat/allformats.c', /extern const FFInputFormat\s+(ff_[a-z0-9_]+);/g, 'FFInputFormat', 'demuxer_list', 0, isOn()));
fs.writeFileSync(path.join(D, 'libavformat/muxer_list.c'), 'static const FFOutputFormat * const muxer_list[] = { NULL };\n');
fs.writeFileSync(path.join(D, 'libavformat/protocol_list.c'), 'static const URLProtocol * const url_protocols[] = { NULL };\n');

// object list from the Makefiles
function makeObjs(lib) {
  const objs = new Set();
  function parse(file, prefix) {
    let t = fs.readFileSync(file, 'utf8').replace(/\\\r?\n/g, ' ');
    for (const line of t.split(/\r?\n/)) {
      let m;
      if ((m = line.match(/^include \$\(SRC_PATH\)\/(\S+)/))) {
        const sub = path.join(D, m[1]);
        if (!archDirs.test('/' + m[1]) && fs.existsSync(sub)) parse(sub, path.dirname(m[1]).replace(/^lib[a-z]+\/?/, ''));
        continue;
      }
      if ((m = line.match(/^(?:STLIB)?OBJS\s*\+?=\s*(.*)$/))) { m[1].split(/\s+/).filter(x => x.endsWith('.o')).forEach(o => objs.add(o)); continue; }
      if ((m = line.match(/^(?:STLIB)?OBJS-\$\(CONFIG_([A-Z0-9_]+)\)\s*\+?=\s*(.*)$/))) {
        if (cfgOn.has(m[1])) m[2].split(/\s+/).filter(x => x.endsWith('.o')).forEach(o => objs.add(o));
      }
    }
  }
  parse(path.join(D, lib, 'Makefile'));
  return [...objs].map(o => path.posix.join(lib, o.replace(/\.o$/, '.c')));
}
let srcs = [];
for (const l of ['libavutil', 'libavcodec', 'libavformat', 'libswresample']) srcs.push(...makeObjs(l));
srcs = srcs.filter(s => !archDirs.test('/' + s) && !/hwcontext_|\.\.\/compat/.test(s));
const missing = srcs.filter(s => !fs.existsSync(path.join(D, s)));
srcs = srcs.filter(s => fs.existsSync(path.join(D, s)));
fs.writeFileSync(path.join(D, 'careos_srcs.txt'), srcs.join('\n') + '\n');
console.log('enabled', on.size, 'sources', srcs.length, 'missing', missing.join(' '));
console.log([...on].sort().join(' '));
