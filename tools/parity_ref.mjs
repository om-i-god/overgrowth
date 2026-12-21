#!/usr/bin/env node
// Render the reference mockup (docs/superpowers/specs/pixel-reference.html) at 480x270 for a list of states,
// as ref_<i>.ppm in <out_dir>, to compare with pixel.effect's Draw. Same approach as tools/dump_reference.mjs:
// headless Google Chrome over the DevTools protocol, no npm dependencies (Node >= 22).
//
//   node tools/parity_ref.mjs <out_dir> [states_file]     (default tools/parity_states.txt)
//   CHROME=/path/to/chrome overrides the browser (default /Applications/Google Chrome.app, macOS).
//
// The plugin side of the comparison (index i = line i of the states file):
//   og_host_test <plugin> <out> compile  with  OG_PIXEL_STATES=@tools/parity_states.txt  -> compile_draw_<i>.ppm
//   python3 tools/ppm_diff.py <out_dir>/ref_%d.ppm <out>/compile_draw_%d.ppm <count>
// A state line is "place,time,season,weather,t" (setView's place/time/season/weather; t = seconds, camZ =
// 300 + t * 1.6). Chrome hangs on large batches, so the page is reloaded every 3 states.
import { spawn } from 'node:child_process';
import { mkdtempSync, readFileSync, writeFileSync, rmSync, existsSync, mkdirSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, dirname, resolve } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const refUrl = pathToFileURL(join(root, 'docs/superpowers/specs/pixel-reference.html')).href;
const outDir = process.argv[2];
if (!outDir) { console.error('usage: parity_ref.mjs <out_dir> [states_file]'); process.exit(2); }
mkdirSync(outDir, { recursive: true });
const states = readFileSync(process.argv[3] || join(root, 'tools/parity_states.txt'), 'utf8')
  .split(/\r?\n/).map(l => l.trim()).filter(Boolean).map(l => l.split(',').map(Number));
const chrome = process.env.CHROME || '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome';
if (!existsSync(chrome)) { console.error(`chrome not found: ${chrome}`); process.exit(1); }

// runs inside the page: setView each state, read the canvas back top row first, base64 RGB
const pageRender = (list) => list.map(d => {
  setView({ place: d[0], time: d[1], season: d[2], weather: d[3], t: d[4], res: 480, journey: false });
  const w = cv.width, h = cv.height, px = new Uint8Array(w * h * 4);
  gl.readPixels(0, 0, w, h, gl.RGBA, gl.UNSIGNED_BYTE, px);
  let b = '';
  for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) for (let k = 0; k < 3; k++) b += String.fromCharCode(px[((h - 1 - y) * w + x) * 4 + k]);
  return { w, h, data: btoa(b) };
});

async function batch(list, first) {
  const prof = mkdtempSync(join(tmpdir(), 'og-parity-'));
  const proc = spawn(chrome, ['--headless=new', '--remote-debugging-port=0', `--user-data-dir=${prof}`, '--use-angle=metal',
    '--enable-webgl', '--ignore-gpu-blocklist', '--no-first-run', '--no-default-browser-check', 'about:blank'], { stdio: ['ignore', 'ignore', 'pipe'] });
  try {
    const wsUrl = await new Promise((res, rej) => {
      let buf = '';
      proc.stderr.on('data', d => { buf += d; const m = buf.match(/DevTools listening on (ws:\/\/\S+)/); if (m) res(m[1]); });
      proc.on('exit', c => rej(new Error(`chrome exited ${c}: ${buf}`)));
      setTimeout(() => rej(new Error('chrome did not start')), 20000);
    });
    const port = new URL(wsUrl).port;
    const page = (await (await fetch(`http://127.0.0.1:${port}/json/list`)).json()).find(t => t.type === 'page');
    const ws = new WebSocket(page.webSocketDebuggerUrl);
    await new Promise(r => ws.addEventListener('open', r, { once: true }));
    let id = 0; const pending = new Map();
    ws.addEventListener('message', ev => { const m = JSON.parse(ev.data); if (m.id && pending.has(m.id)) { pending.get(m.id)(m); pending.delete(m.id); } });
    const send = (method, params = {}) => new Promise(r => { const i = ++id; pending.set(i, r); ws.send(JSON.stringify({ id: i, method, params })); });
    await send('Page.enable'); await send('Runtime.enable');
    await send('Page.navigate', { url: refUrl });
    for (let i = 0; i < 100; i++) {
      await new Promise(r => setTimeout(r, 100));
      const r = await send('Runtime.evaluate', { expression: 'typeof window.setView==="function" && !window.SHADER_ERR', returnByValue: true });
      if (r.result?.result?.value === true) break;
    }
    const r = await send('Runtime.evaluate', { expression: `(${pageRender.toString()})(${JSON.stringify(list)})`, returnByValue: true });
    if (r.result.exceptionDetails) throw new Error(JSON.stringify(r.result.exceptionDetails));
    r.result.result.value.forEach((f, i) => writeFileSync(join(outDir, `ref_${first + i}.ppm`),
      Buffer.concat([Buffer.from(`P6\n${f.w} ${f.h}\n255\n`), Buffer.from(f.data, 'base64')])));
    ws.close();
  } finally {
    proc.kill(); await new Promise(r => setTimeout(r, 300)); rmSync(prof, { recursive: true, force: true });
  }
}

for (let i = 0; i < states.length; i += 3) await batch(states.slice(i, i + 3), i);
console.log(`wrote ${states.length} reference frames to ${outDir}`);
