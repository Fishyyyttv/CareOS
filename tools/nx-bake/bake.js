#!/usr/bin/env node
// Bake the CareOS Next app icons with a real browser engine so the OS shows
// exactly what the design canvas shows.
//
//   NODE_PATH=<dir with playwright-core + pngjs> node tools/nx-bake/bake.js > gui/nx_icon_data.c
//
// Every icon in icons.js is laid out as the canvas's NxIcon artboard lays it
// out (165deg two-stop gradient, 27 % corner, inset highlight, SVG layers),
// rendered by Chromium at each size in SIZES, and stored QOI-compressed.
// The Calendar tile is baked without its text; the weekday labels and the
// day numbers 1..31 are baked separately per size (cropped, QOI) and composed
// at run time, so the icon shows today's date like the canvas does.
'use strict';
const fs = require('fs');
const path = require('path');
const { chromium } = require('playwright-core');
const { PNG } = require('pngjs');
const { I, ORDER } = require('./icons');

const SIZES = [16, 18, 20, 22, 24, 26, 28, 30, 32, 36, 40, 44, 48, 52, 56, 64, 72, 76, 96, 128];
const GAP = 8;

function qoiEncode(w, h, rgba) {
  const out = [];
  const push32 = v => out.push((v >>> 24) & 255, (v >>> 16) & 255, (v >>> 8) & 255, v & 255);
  out.push(0x71, 0x6f, 0x69, 0x66); push32(w); push32(h); out.push(4, 0);
  const index = new Array(64).fill(0).map(() => [0, 0, 0, 0]);
  let pr = 0, pg = 0, pb = 0, pa = 255, run = 0;
  const n = w * h;
  for (let i = 0; i < n; i++) {
    let r = rgba[i * 4], g = rgba[i * 4 + 1], b = rgba[i * 4 + 2], a = rgba[i * 4 + 3];
    if (a === 0) { r = g = b = 0; }               // canonical transparent pixel
    if (r === pr && g === pg && b === pb && a === pa) {
      run++;
      if (run === 62 || i === n - 1) { out.push(0xc0 | (run - 1)); run = 0; }
      continue;
    }
    if (run) { out.push(0xc0 | (run - 1)); run = 0; }
    const h6 = (r * 3 + g * 5 + b * 7 + a * 11) % 64;
    const e = index[h6];
    if (e[0] === r && e[1] === g && e[2] === b && e[3] === a) out.push(h6);
    else {
      index[h6] = [r, g, b, a];
      if (a === pa) {
        const dr = ((r - pr + 384) & 255) - 128, dg = ((g - pg + 384) & 255) - 128, db = ((b - pb + 384) & 255) - 128;
        const drg = dr - dg, dbg = db - dg;
        if (dr >= -2 && dr <= 1 && dg >= -2 && dg <= 1 && db >= -2 && db <= 1)
          out.push(0x40 | ((dr + 2) << 4) | ((dg + 2) << 2) | (db + 2));
        else if (dg >= -32 && dg <= 31 && drg >= -8 && drg <= 7 && dbg >= -8 && dbg <= 7)
          out.push(0x80 | (dg + 32), ((drg + 8) << 4) | (dbg + 8));
        else out.push(0xfe, r, g, b);
      } else out.push(0xff, r, g, b, a);
    }
    pr = r; pg = g; pb = b; pa = a;
  }
  out.push(0, 0, 0, 0, 0, 0, 0, 1);
  return Buffer.from(out);
}

function tileHtml(name, s) {
  const e = I[name];
  const radius = Math.round(s * 0.27);
  const shadow = s < 24 ? 'inset 0 0 0 .5px rgba(0,0,0,.18)'
    : 'inset 0 1px 0 rgba(255,255,255,.28), inset 0 0 0 .5px rgba(0,0,0,.2), inset 0 -1px 0 rgba(0,0,0,.12)';
  const g = Math.round(s * e[2]);
  const paths = e[3].map(l => `<path d="${l.d}" fill="${l.f}" stroke="${l.s}" stroke-width="${l.w}" opacity="${l.o}" stroke-linecap="round" stroke-linejoin="round" fill-rule="evenodd"></path>`).join('');
  return `<div class="t" style="width:${s}px;height:${s}px;border-radius:${radius}px;background:linear-gradient(165deg, ${e[0]}, ${e[1]});box-shadow:${shadow};display:flex;align-items:center;justify-content:center;flex-shrink:0;overflow:hidden;position:relative">`
    + `<svg viewBox="0 0 48 48" style="width:${g}px;height:${g}px;display:block;overflow:visible">${paths}</svg></div>`;
}

const WK = ['SUN', 'MON', 'TUE', 'WED', 'THU', 'FRI', 'SAT'];
const FONTS = '<link rel="stylesheet" href="https://fonts.googleapis.com/css2?family=Bricolage+Grotesque:opsz,wght@12..96,700&family=Onest:wght@700&display=swap">';

async function shoot(browser, html, w, h) {
  const page = await browser.newPage({ viewport: { width: Math.max(w, 400), height: Math.max(h, 200) }, deviceScaleFactor: 1 });  // tiny viewports hang screenshot()
  // setContent() pages hang in screenshot() with this Chromium; a file works.
  const tmp = path.join(require('os').tmpdir(), 'nx-bake.html');
  fs.writeFileSync(tmp, `<!doctype html><html><head><meta charset="utf-8">${FONTS}<style>html,body{margin:0;background:transparent}</style></head><body>${html}</body></html>`);
  await page.goto('file:///' + tmp.replace(/\\/g, '/'), { waitUntil: 'networkidle' });
  await page.evaluate(() => document.fonts.ready);
  const buf = await page.screenshot({ omitBackground: true });
  await page.close();
  return PNG.sync.read(buf);
}

function crop(png, x, y, w, h) {
  const d = Buffer.alloc(w * h * 4);
  for (let r = 0; r < h; r++) png.data.copy(d, r * w * 4, ((y + r) * png.width + x) * 4, ((y + r) * png.width + x + w) * 4);
  return d;
}

function bbox(rgba, w, h) {
  let x0 = w, y0 = h, x1 = -1, y1 = -1;
  for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) if (rgba[(y * w + x) * 4 + 3]) {
    if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y;
  }
  return x1 < 0 ? null : { x: x0, y: y0, w: x1 - x0 + 1, h: y1 - y0 + 1 };
}

(async () => {
  const exe = process.env.CHROME || require('os').homedir() + '/AppData/Local/ms-playwright/chromium-1255/chrome-win64/chrome.exe';
  const browser = await chromium.launch({ executablePath: fs.existsSync(exe) ? exe : undefined });
  const page = await browser.newPage({ deviceScaleFactor: 1 });
  const entries = [];   // {kind, key, size, dx, dy, w, h, blob}

  for (const s of SIZES) {
    // one row per size: every icon, GAP apart
    const html = `<div style="display:flex;gap:${GAP}px;padding:${GAP}px">` + ORDER.map(n => tileHtml(n, s)).join('') + '</div>';
    const png = await shoot(browser, html, GAP + ORDER.length * (s + GAP), s + 2 * GAP);
    ORDER.forEach((n, i) => {
      const x = GAP + i * (s + GAP);
      entries.push({ kind: 0, key: i, size: s, dx: 0, dy: 0, w: s, h: s, blob: qoiEncode(s, s, crop(png, x, GAP, s, s)) });
    });

    // Calendar text, laid out exactly as NxIcon does it: weekday centred in the
    // top 31 %, the day centred in the rest.
    const wk = Math.max(5, s * 0.15), day = s * 0.46;
    const cell = (txt, top, bottom, css) => `<div style="position:relative;width:${s}px;height:${s}px;flex-shrink:0"><span style="position:absolute;left:0;right:0;top:${top};bottom:${bottom};display:flex;align-items:center;justify-content:center;line-height:1;${css}">${txt}</span></div>`;
    const wkCss = `color:#FFFFFF;font-family:'Onest',system-ui,sans-serif;font-weight:700;font-size:${wk}px;letter-spacing:.06em`;
    const dayCss = `color:#22262F;font-family:'Bricolage Grotesque','Onest',system-ui,sans-serif;font-weight:700;font-size:${day}px;letter-spacing:-0.04em`;
    const labels = WK.map(t => cell(t, '0', '69%', wkCss)).concat(Array.from({ length: 31 }, (_, d) => cell(String(d + 1), '31%', '0', dayCss)));
    const tpng = await shoot(browser, `<div style="display:flex;gap:${GAP}px;padding:${GAP}px">${labels.join('')}</div>`, GAP + labels.length * (s + GAP), s + 2 * GAP);
    labels.forEach((_, i) => {
      const x = GAP + i * (s + GAP);
      const full = crop(tpng, x, GAP, s, s);
      const b = bbox(full, s, s);
      if (!b) return;
      const part = Buffer.alloc(b.w * b.h * 4);
      for (let r = 0; r < b.h; r++) full.copy(part, r * b.w * 4, ((b.y + r) * s + b.x) * 4, ((b.y + r) * s + b.x + b.w) * 4);
      entries.push(i < 7 ? { kind: 1, key: i, size: s, dx: b.x, dy: b.y, w: b.w, h: b.h, blob: qoiEncode(b.w, b.h, part) }
                         : { kind: 2, key: i - 6, size: s, dx: b.x, dy: b.y, w: b.w, h: b.h, blob: qoiEncode(b.w, b.h, part) });
    });
  }
  await browser.close();

  // ---- emit C ----
  let total = 0;
  const o = [];
  o.push('/* gui/nx_icon_data.c -- GENERATED by tools/nx-bake/bake.js. Do not edit.');
  o.push(' * CareOS Next app icons rendered by Chromium from the design canvas\'s');
  o.push(' * NxIcon artboard, QOI-compressed. See gui/nx_icons.c. */');
  o.push('#include "nx_icon_data.h"', '');
  o.push('const u32 NX_ICON_SIZES[NX_ICON_SIZE_COUNT] = { ' + SIZES.join(', ') + ' };', '');
  o.push('static const u8 B[] = {');
  const offs = [];
  for (const e of entries) {
    offs.push(total);
    const b = e.blob;
    for (let i = 0; i < b.length; i += 24) o.push('  ' + Array.from(b.subarray(i, i + 24)).join(',') + ',');
    total += b.length;
  }
  o.push('};', '');
  o.push('const nx_icon_blob_t NX_ICON_BLOBS[NX_ICON_BLOB_COUNT] = {');
  entries.forEach((e, i) => o.push(`  { ${e.kind}, ${e.key}, ${e.size}, ${e.dx}, ${e.dy}, ${e.w}, ${e.h}, B + ${offs[i]}, ${e.blob.length} },`));
  o.push('};');
  const h = [
    '/* gui/nx_icon_data.h -- GENERATED by tools/nx-bake/bake.js. Do not edit. */',
    '#ifndef CAREOS_NX_ICON_DATA_H', '#define CAREOS_NX_ICON_DATA_H',
    '#include "kernel.h"',
    `#define NX_ICON_COUNT       ${ORDER.length}u`,
    `#define NX_ICON_SIZE_COUNT  ${SIZES.length}u`,
    `#define NX_ICON_BLOB_COUNT  ${entries.length}u`,
    `#define NX_ICON_CAL         ${ORDER.indexOf('cal')}u`,
    '/* kind 0: a whole tile (key = icon); 1: Calendar weekday label (key 0 = Sunday);',
    ' * 2: Calendar day number (key = 1..31). dx/dy place a label inside the tile. */',
    'typedef struct { u8 kind, key; u16 size; u16 dx, dy, w, h; const u8 *qoi; u32 len; } nx_icon_blob_t;',
    'extern const u32 NX_ICON_SIZES[NX_ICON_SIZE_COUNT];',
    'extern const nx_icon_blob_t NX_ICON_BLOBS[NX_ICON_BLOB_COUNT];',
    '#endif', ''];
  const outDir = process.argv[2] || path.join(__dirname, '..', '..', 'gui');
  fs.writeFileSync(path.join(outDir, 'nx_icon_data.c'), o.join('\n') + '\n');
  fs.writeFileSync(path.join(outDir, 'nx_icon_data.h'), h.join('\n'));
  // contact sheet for checking by eye
  console.error(`baked ${entries.length} images, ${total} bytes of QOI`);
})();
