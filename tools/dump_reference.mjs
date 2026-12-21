#!/usr/bin/env node
// Dump the reference mockup's CPU-side values (pathX, Gz, centerY, camera, buildPalette, timeBlend, particles
// and the uniforms draw() uploads) for 12 fixed states into tests/fixtures/reference.json, the fixture
// tests/test_world.c checks og_world against.
//
// No npm dependencies: drives headless Google Chrome over the DevTools protocol with Node's built-in
// WebSocket (Node >= 22). Usage: node tools/dump_reference.mjs [chrome-binary]
//   CHROME=/path/to/chrome also works. Default: /Applications/Google Chrome.app (macOS).
import { spawn } from 'node:child_process';
import { mkdtempSync, readFileSync, writeFileSync, rmSync, existsSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, dirname, resolve } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const refUrl = pathToFileURL(join(root, 'docs/superpowers/specs/pixel-reference.html')).href;
const outPath = join(root, 'tests/fixtures/reference.json');
const chrome = process.argv[2] || process.env.CHROME || '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome';
if (!existsSync(chrome)) { console.error(`chrome not found: ${chrome}`); process.exit(1); }

// 12 states: all 18 places (place or blended-in placeB), every time incl. 3.5 and 4.5, every season and
// weather, mid-band blends, camZ 300 (t=0) and 1e5 (t=62312.5, exact in float32). band: 'mid' = a band
// straddling the camera, so pAt/tint/backdrop all sit part-way through it.
const STATES = [
  { place: 0, time: 1, season: 1, weather: 0, t: 0 },
  { place: 1, time: 0, season: 0, weather: 1, t: 10 },
  { place: 2, placeB: 9, band: 'mid', time: 2, season: 2, weather: 2, t: 25 },
  { place: 3, time: 3, season: 3, weather: 3, t: 40 },
  { place: 4, placeB: 17, band: 'mid', time: 4, season: 1, weather: 4, t: 55 },
  { place: 5, time: 3.5, season: 0, weather: 0, t: 70 },
  { place: 6, placeB: 15, band: 'mid', time: 4.5, season: 1, weather: 0, t: 90 },
  { place: 7, placeB: 8, band: 'mid', time: 1, season: 0, weather: 4, t: 120 },
  { place: 10, time: 1.25, season: 3, weather: 3, t: 62312.5 },
  { place: 11, placeB: 12, band: 'mid', time: 2.7, season: 2, weather: 0, t: 200 },
  { place: 13, placeB: 14, band: 'mid', time: 0.6, season: 1, weather: 1, t: 300 },
  { place: 16, time: 3.2, season: 0, weather: 0, t: 62312.5 },
];

// runs inside the page (classic-script globals: S, PLACES, pathX, Gz, centerY, camera, buildPalette,
// timeBlend, particles, stateParams, draw, gl, U are all reachable by name)
const pageDump = (STATES) => {
  const names = new Map(Object.entries(U).map(([k, v]) => [v, k]));
  let cap = null;
  const wrap = (fn, conv) => { const o = gl[fn].bind(gl); gl[fn] = (loc, ...a) => { if (cap && names.has(loc)) cap[names.get(loc)] = conv(a); return o(loc, ...a); }; };
  wrap('uniform1f', a => a[0]); wrap('uniform1i', a => a[0]); wrap('uniform2f', a => a.slice(0, 2));
  wrap('uniform4f', a => a.slice(0, 4)); wrap('uniform4fv', a => Array.from(a[0])); wrap('uniform3fv', a => a[0].length);
  const states = STATES.map(d => {
    const o = { place: d.place, time: d.time, season: d.season, weather: d.weather, t: d.t, journey: false };
    if (d.placeB !== undefined) { const cz = 300 + d.t * BASE; o.placeB = d.placeB; o.band = [cz - 5, cz + 45]; }
    setView(o);
    const st = { ...S };
    const PP = stateParams(st);
    const cam = camera(st, PP);
    const zs = []; for (let k = 0; k < 10; k++) zs.push(st.camZ + k * 7.3 - 3);
    const bp = buildPalette(st, cam);
    const w = 480, h = 270, F = h * 0.9, HZp = (cam.hz * h) - cam.slope * F * 1.1;
    const parts = particles(st, cam, w, h, F, HZp, PP, bp.tp);
    const hw = 1920, hh = 1080, hF = hh * 0.9, hHZp = (cam.hz * hh) - cam.slope * hF * 1.1;
    const partsHD = particles(st, cam, hw, hh, hF, hHZp, PP, bp.tp);
    cap = {}; draw(st, w, h); const uni = cap; cap = null;
    delete uni.P; delete uni.PA; delete uni.PB; delete uni.PT; delete uni.PF;
    return {
      state: { place: st.place, placeB: st.placeB, time: st.time, season: st.season, weather: st.weather, speed: st.speed,
        camZ: st.camZ, T: st.T, band: st.band.slice() },
      pa: PP[0], pb: PP[1],
      z: zs, pathX: zs.map(pathX), Gz: zs.map(Gz), centerY: zs.map(z => centerY(st, z, PP)),
      camera: cam, pal: Array.from(bp.pal), fogCol: bp.fogCol,
      timeBlend: bp.tp,
      particles: { w, h, F, HZp, list: parts },
      particlesHD: { w: hw, h: hh, F: hF, HZp: hHZp, list: partsHD },
      uniforms: uni,
    };
  });
  const tb = []; for (let t = 0; t <= 5.0001; t += 0.125) tb.push({ t, r: timeBlend(t) });
  for (const t of [3.49, 3.51, 4.49, 4.51]) tb.push({ t, r: timeBlend(t) });
  const pz = []; for (let z = -50; z < 1e5 + 1; z += 997.3) pz.push([z, pathX(z), Gz(z)]);
  return JSON.stringify({ source: 'docs/superpowers/specs/pixel-reference.html', states, timeBlend: tb, path: pz });
};

const prof = mkdtempSync(join(tmpdir(), 'og-ref-'));
const proc = spawn(chrome, ['--headless=new', '--remote-debugging-port=0', `--user-data-dir=${prof}`, '--use-angle=metal',
  '--enable-webgl', '--ignore-gpu-blocklist', '--no-first-run', '--no-default-browser-check', 'about:blank'], { stdio: ['ignore', 'ignore', 'pipe'] });
const wsUrl = await new Promise((res, rej) => {
  let buf = '';
  proc.stderr.on('data', d => { buf += d; const m = buf.match(/DevTools listening on (ws:\/\/\S+)/); if (m) res(m[1]); });
  proc.on('exit', c => rej(new Error(`chrome exited ${c}: ${buf}`)));
  setTimeout(() => rej(new Error('chrome did not start')), 20000);
});
const port = new URL(wsUrl).port;
const targets = await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
const page = targets.find(t => t.type === 'page');
const ws = new WebSocket(page.webSocketDebuggerUrl);
await new Promise(r => ws.addEventListener('open', r, { once: true }));
let id = 0; const pending = new Map(); const events = [];
ws.addEventListener('message', ev => { const m = JSON.parse(ev.data); if (m.id && pending.has(m.id)) { pending.get(m.id)(m); pending.delete(m.id); } else events.push(m); });
const send = (method, params = {}) => new Promise(r => { const i = ++id; pending.set(i, r); ws.send(JSON.stringify({ id: i, method, params })); });
try {
  await send('Page.enable'); await send('Runtime.enable');
  await send('Page.navigate', { url: refUrl });
  for (let i = 0; i < 100; i++) { // wait for load + the page's globals
    await new Promise(r => setTimeout(r, 100));
    const r = await send('Runtime.evaluate', { expression: 'typeof window.setView==="function" && !window.SHADER_ERR', returnByValue: true });
    if (r.result?.result?.value === true) break;
  }
  const r = await send('Runtime.evaluate', { expression: `(${pageDump.toString()})(${JSON.stringify(STATES)})`, returnByValue: true });
  if (r.result.exceptionDetails) throw new Error(JSON.stringify(r.result.exceptionDetails));
  const json = JSON.parse(r.result.result.value);
  json.userAgent = (await send('Runtime.evaluate', { expression: 'navigator.userAgent', returnByValue: true })).result.result.value;
  writeFileSync(outPath, JSON.stringify(json) + '\n');
  console.log(`wrote ${outPath}: ${json.states.length} states, ${json.timeBlend.length} timeBlend samples`);
} finally {
  ws.close(); proc.kill(); await new Promise(r => setTimeout(r, 300)); rmSync(prof, { recursive: true, force: true });
}
