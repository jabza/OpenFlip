// The buttons, sound and storage around simulator/phone.c. What the phone
// shows or does is never decided here.
(() => {
'use strict';
const $ = id => document.getElementById(id);
// In the order of enum handset_key in native/keys.h.
const KEY = Object.fromEntries(('NONE UP DOWN LEFT RIGHT OK BACK LEFT_SOFT RIGHT_SOFT END CALL CLOSED OPENED ' +
  '0 1 2 3 4 5 6 7 8 9 STAR HASH POWER VOLUME_UP VOLUME_DOWN HOLD_0 HOLD_1 HOLD_2 HOLD_3 HOLD_4 HOLD_5 HOLD_6 HOLD_7 HOLD_8 HOLD_9 TORCH').split(' ').map((name, i) => [name, i]));
const KEYBOARD = { ArrowUp: 'UP', ArrowDown: 'DOWN', ArrowLeft: 'LEFT', ArrowRight: 'RIGHT', Enter: 'OK',
  Backspace: 'BACK', Escape: 'END', q: 'LEFT_SOFT', e: 'RIGHT_SOFT', a: 'CALL', '*': 'STAR', '#': 'HASH',
  '+': 'VOLUME_UP', '=': 'VOLUME_UP', '-': 'VOLUME_DOWN' };
const HOLD_MS = 500, TORCH_MS = 700, NEVER = 1e14;
const canvas = $('screen'), context = canvas.getContext('2d');
let phone, memory, timer, asleep, off, lastKey, missed = 0, unread = 0;

// --- what the phone keeps ---
const PREFIX = 'openflip/';
let files = {};
try {
  for (const name of Object.keys(localStorage))
    if (name.startsWith(PREFIX)) files[name.slice(PREFIX.length)] = localStorage[name];
} catch { /* A private window keeps nothing. */ }
const bytes = (at, size) => new Uint8Array(memory.buffer, at, size);
const text = at => { const all = new Uint8Array(memory.buffer); return new TextDecoder().decode(all.slice(at, all.indexOf(0, at))); };
function save(name, data, size) {
  name = text(name);
  files[name] = btoa(String.fromCharCode(...bytes(data, size)));
  try { localStorage[PREFIX + name] = files[name]; } catch { /* as above */ }
}
function erase() {
  for (const name of Object.keys(files)) try { localStorage.removeItem(PREFIX + name); } catch { /* as above */ }
  files = {};
}

// --- time zones ---
let parts, zoneName;
function zone(name) {
  zoneName = typeof name === 'number' ? text(name) : name;
  const options = { hourCycle: 'h23', year: 'numeric', month: 'numeric', day: 'numeric',
    hour: 'numeric', minute: 'numeric', second: 'numeric' };
  try { parts = new Intl.DateTimeFormat('en-US', { ...options, timeZone: zoneName || undefined }); }
  catch { parts = new Intl.DateTimeFormat('en-US', options); }
}
function local(seconds) {
  const t = Object.fromEntries(parts.formatToParts(seconds * 1000).map(p => [p.type, +p.value]));
  return [t.year, t.month - 1, t.day, t.hour, t.minute, t.second, new Date(Date.UTC(t.year, t.month - 1, t.day)).getUTCDay()];
}
function instant(...want) {
  const utc = Date.UTC(...want) / 1000;
  let at = utc;
  for (let i = 0; i < 2; ++i) at += utc - Date.UTC(...local(at).slice(0, 5)) / 1000;
  return at;
}

// --- the few system calls that a C library makes ---
const system = {
  clock_time_get(id, precision, out) {
    const ms = id ? performance.now() : Date.now();
    new DataView(memory.buffer).setBigUint64(out, BigInt(Math.round(ms * 1000)) * 1000n, true);
    return 0;
  },
  random_get(at, size) { crypto.getRandomValues(bytes(at, size)); return 0; },
  fd_write(fd, list, count, out) {
    const view = new DataView(memory.buffer);
    let size = 0, line = '';
    for (let i = 0; i < count; ++i) {
      const at = view.getUint32(list + i * 8, true), n = view.getUint32(list + i * 8 + 4, true);
      line += new TextDecoder().decode(bytes(at, n).slice());
      size += n;
    }
    console.log(line);
    view.setUint32(out, size, true);
    return 0;
  },
  fd_prestat_get: () => 8, // No files, and the list of them ends here
  proc_exit(code) { throw new Error(`The phone's code stopped with ${code}`); }
};
async function compile() {
  if (window.OPENFLIP_WASM)
    return WebAssembly.compile(Uint8Array.from(atob(window.OPENFLIP_WASM), c => c.charCodeAt(0)));
  return WebAssembly.compile(await (await fetch('phone.wasm')).arrayBuffer());
}
const ready = compile();
async function boot() {
  clearTimeout(timer);
  silence();
  const module = await ready;
  const imports = { page: { save, zone, instant, local(seconds, out) { new Int32Array(memory.buffer, out, 7).set(local(seconds)); } } };
  for (const { module: from, name } of WebAssembly.Module.imports(module)) {
    if (from === 'page') continue;
    (imports[from] ??= {})[name] = system[name] || (() => 52); // ENOSYS
  }
  const instance = await WebAssembly.instantiate(module, imports);
  phone = instance.exports;
  memory = phone.memory;
  zone('');
  phone._initialize();
  const give = (name, data) => {
    const label = new TextEncoder().encode(name + '\0'), at = phone.room(label.length + data.length);
    bytes(at, label.length).set(label);
    bytes(at + label.length, data.length).set(data);
    phone.store(at, at + label.length, data.length);
  };
  for (const [name, data] of Object.entries(files)) give(name, Uint8Array.from(atob(data), c => c.charCodeAt(0)));
  asleep = off = false;
  missed = unread = 0;
  lastKey = performance.now();
  phone.start(lastKey);
  pretend();
}

// --- the screen ---
// Each pixel becomes a block, which the browser then scales to any size evenly.
const SHARP = 4, small = Object.assign(document.createElement('canvas'), { width: 240, height: 320 });
const image = new ImageData(240, 320), pixels = new Uint32Array(image.data.buffer);
const COLOUR = new Uint32Array(65536);
for (let c = 0; c < 65536; ++c) {
  const r = c >> 11, g = c >> 5 & 63, b = c & 31;
  COLOUR[c] = (0xff000000 | (b << 3 | b >> 2) << 16 | (g << 2 | g >> 4) << 8 | r << 3 | r >> 2) >>> 0;
}
function draw() {
  clearTimeout(timer);
  const now = performance.now(), closed = !!phone.closed();
  const dark = lastKey + phone.lit() * 1000;
  if (phone.calling()) lastKey = now;
  else if (now >= dark) asleep = true;
  document.querySelector('.phone').classList.toggle('closed', closed);
  canvas.classList.toggle('sleep', asleep || off);
  $('flip').querySelector('span').textContent = closed ? 'Open flip' : 'Close flip';
  [...$('themes').children].forEach((b, i) => b.setAttribute('aria-pressed', i === phone.theme(-1)));
  $('state').textContent = off ? 'Switched off. Press End to start.' : asleep ?
    closed ? 'The outside display is dark. A volume key lights it.' : 'The display is dark. Any key lights it.' : phone.torch() ? 'The torch is on.' : '';
  if (asleep || off) return;
  const next = phone.draw(now), height = closed ? 240 : 320;
  const frame = new Uint16Array(memory.buffer, phone.frame(), 240 * height);
  for (let i = 0; i < frame.length; ++i) pixels[i] = COLOUR[frame[i]];
  small.getContext('2d').putImageData(image, 0, 0);
  canvas.width = 240 * SHARP;
  canvas.height = height * SHARP;
  context.imageSmoothingEnabled = false;
  context.drawImage(small, 0, 0, 240 * SHARP, 320 * SHARP);
  sounds();
  timer = setTimeout(draw, Math.max(0, Math.min(next, phone.calling() ? NEVER : dark, now + 60000) - performance.now()));
}
function press(name) {
  audio();
  if (off) { if (name === 'END' || name === 'POWER') boot(); return; }
  const lid = name === 'CLOSED' || name === 'OPENED', closed = phone.closed();
  if (closed && !lid && !name.startsWith('VOLUME') && name !== 'TORCH') return; // The keypad is inside
  const woke = asleep;
  asleep = false;
  lastKey = performance.now();
  if (!woke || lid) {
    phone.key(KEY[name], lastKey);
    if (!lid && phone.clicks()) play(0, 0);
    const asked = phone.power();
    if (asked) {
      if (asked === 3) erase();
      if (asked === 1) { off = true; silence(); } else return void boot();
    }
  }
  draw();
}
function pretend() {
  phone.battery(+$('battery').value, $('charger').checked);
  phone.signal(+$('signal').value);
  phone.waiting(missed, unread);
  if (!off) draw();
}

// --- sound, rendered by native/tones.c ---
let output, playing, played = 0, sounding = 0;
function audio() {
  if (!$('sound').checked) return;
  try { output ??= new AudioContext(); output.resume(); } catch { /* No sound here */ }
}
function silence() {
  playing?.stop();
  playing = null;
  sounding = 0;
}
function play(alert, volume) {
  if (!output || !$('sound').checked) return null;
  const rate = output.sampleRate, size = Math.ceil(phone.tone_ms(alert) * rate / 1000);
  const buffer = output.createBuffer(1, size, rate), to = buffer.getChannelData(0);
  for (let at = 0; at < size; at += 4096) {
    const from = new Int16Array(memory.buffer, phone.tone(alert, rate, at), 4096);
    for (let i = 0; i < 4096 && at + i < size; ++i) to[at + i] = from[i] / 32768;
  }
  const source = output.createBufferSource(), gain = output.createGain();
  source.buffer = buffer;
  source.loop = alert > 1;
  gain.gain.value = (volume || 40) / 100 * .5;
  source.connect(gain).connect(output.destination);
  source.start();
  return source;
}
function sounds() {
  const alert = phone.alert(), plays = phone.plays();
  if (alert === sounding && plays === played) return;
  silence();
  played = plays;
  sounding = alert;
  if (!alert) return;
  const volume = phone.volume(alert);
  playing = volume ? play(alert, volume) : null;
  if (alert === 1) { // A message sounds once
    const mine = plays;
    setTimeout(() => { if (phone.plays() === mine && phone.alert() === 1) { phone.quiet(); sounds(); } }, phone.tone_ms(alert));
  }
}

// --- keys ---
const held = new Map();
function down(name, button) {
  if (held.has(name) || !phone) return;
  button?.classList.add('pressed');
  const digit = /^\d$/.test(name) && !off && phone.typing();
  const light = name === 'VOLUME_UP' && setTimeout(() => press('TORCH'), TORCH_MS);
  held.set(name, { button, light, hold: digit && setTimeout(() => { held.get(name).hold = 0; press('HOLD_' + name); }, HOLD_MS) });
  if (!digit) press(name);
}
function up(name) {
  const key = held.get(name);
  if (!key) return;
  held.delete(name);
  clearTimeout(key.light);
  key.button?.classList.remove('pressed');
  if (key.hold) { clearTimeout(key.hold); press(name); }
}
const letters = ['+', '', 'abc', 'def', 'ghi', 'jkl', 'mno', 'pqrs', 'tuv', 'wxyz'];
for (const [name, label, small] of [...[1, 2, 3, 4, 5, 6, 7, 8, 9].map(n => [n, n, letters[n]]), ['STAR', '*', ''], [0, 0, '+'], ['HASH', '#', '']]) {
  const button = document.createElement('button');
  button.dataset.key = name;
  button.append(label);
  if (small) button.append(Object.assign(document.createElement('small'), { textContent: small }));
  $('digits').append(button);
}
for (const button of document.querySelectorAll('[data-key]')) {
  button.addEventListener('pointerdown', e => { if (!e.button) { button.setPointerCapture(e.pointerId); down(button.dataset.key, button); } });
  for (const end of ['pointerup', 'pointercancel']) button.addEventListener(end, () => up(button.dataset.key));
  button.addEventListener('click', e => { if (!e.detail) press(button.dataset.key); }); // A screen reader or the space bar
}
const lid = () => press(phone.closed() ? 'OPENED' : 'CLOSED');
function ring() {
  audio();
  if (off || phone.calling()) return;
  asleep = false;
  phone.ring();
  draw();
}
function message() {
  audio();
  if (off) return;
  ++unread;
  asleep = false;
  lastKey = performance.now();
  phone.message();
  pretend();
}
const PANEL = { f: lid, i: ring, m: message };
addEventListener('keydown', e => {
  if (e.ctrlKey || e.metaKey || e.altKey || !phone) return;
  const key = e.key.length === 1 ? e.key.toLowerCase() : e.key;
  const name = /^\d$/.test(key) ? key : KEYBOARD[key];
  if (e.target.matches('input') && key.startsWith('Arrow')) return;
  if (!name && !PANEL[key]) return;
  e.preventDefault();
  if (PANEL[key]) { if (!e.repeat) PANEL[key](); return; }
  const button = document.querySelector(`[data-key="${name}"]`);
  // Held arrows repeat, as they do on the phone.
  if (e.repeat && /^(UP|DOWN|LEFT|RIGHT)$/.test(name)) press(name);
  else if (!e.repeat) down(name, button);
});
addEventListener('keyup', e => {
  const key = e.key.length === 1 ? e.key.toLowerCase() : e.key;
  up(/^\d$/.test(key) ? key : KEYBOARD[key]);
});
addEventListener('blur', () => { for (const name of [...held.keys()]) up(name); });
$('flip').addEventListener('click', lid);
$('ring').addEventListener('click', ring);
$('message').addEventListener('click', message);
$('restart').addEventListener('click', boot);
$('reset').addEventListener('click', () => { erase(); boot(); });
$('sound').addEventListener('change', () => { silence(); played = -1; audio(); if (phone) sounds(); });
for (const id of ['battery', 'signal', 'charger']) $(id).addEventListener('input', pretend);
[...$('themes').children].forEach((button, i) => button.addEventListener('click', () => { phone.theme(i); if (!off) draw(); }));

let way = 0, tint = 0;
function matrix() {
  phone.theme(0);
  phone.rain_way(way, tint);
  for (const [id, on] of [['ways', way], ['tints', tint]])
    [...$(id).children].forEach((b, i) => b.setAttribute('aria-pressed', i === on));
  if (!off) { asleep = false; lastKey = performance.now(); draw(); }
}
[...$('ways').children].forEach((button, i) => button.addEventListener('click', () => { way = tint = i; matrix(); }));
[...$('tints').children].forEach((button, i) => button.addEventListener('click', () => { tint = i; matrix(); }));
// The phone keeps its shape and fills the height that there is.
function fit() {
  const stage = document.querySelector('.stage'), narrow = innerWidth <= 620;
  const scale = Math.max(.7, Math.min(narrow ? (innerWidth - 20) / 312 : 1.35, (innerHeight - (narrow ? 60 : 100)) / 796));
  stage.style.setProperty('--scale', scale);
  stage.style.setProperty('--stage', 796 * scale + 'px');
}
addEventListener('resize', fit);
fit();
boot().catch(error => { $('state').textContent = `The phone didn't start: ${error.message}`; throw error; });
})();
