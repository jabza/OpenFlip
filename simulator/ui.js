const $ = selector => document.querySelector(selector);
const { initial, items, themes, send, elapsedMs, webTool, previewUrl } = OpenFlip;
const screenPanel = $('.screen');
const page = $('#page');
let theme = 0;
try {
  const stored = localStorage.getItem('openflip-theme');
  const name = stored === 'Paper' ? 'One Bit' : stored === 'Amber' ? 'Minimal' : stored;
  theme = Math.max(0, themes.findIndex(t => t.name === name));
} catch {}
let bookmarks = [];
try { bookmarks = JSON.parse(localStorage.getItem('openflip-bookmarks') || '[]'); } catch {}
let state = initial(theme, bookmarks);
const COVER_AWAKE_MS = 6000;
let coverTimer, rainTimer, stopwatchTimer;
const ctx = $('#rain').getContext('2d');
function drawMark(canvas, colour = '#fff') {
  const p = canvas.getContext('2d');
  p.clearRect(0, 0, canvas.width, canvas.height);
  const left = Math.floor((canvas.width - Math.max(...OPENFLIP_LOGO.map(r => r.length))) / 2);
  const top = Math.floor((canvas.height - OPENFLIP_LOGO.length) / 2);
  p.fillStyle = colour;
  OPENFLIP_LOGO.forEach((line, y) => {
    [...line].forEach((ch, x) => {
      if (ch !== ' ') p.fillRect(left + x, top + y, 1, 1);
    });
  });
}

function drawSplash(canvas, cover) {
  const scale = cover ? 3 : 4;
  const stroke = OPENFLIP_LOGO[0].length * scale;
  const bar = OPENFLIP_LOGO.at(-1).indexOf('_') * scale;
  canvas.width = Math.max(...OPENFLIP_LOGO.map(row => row.length)) * scale;
  canvas.height = OPENFLIP_LOGO.length * scale;
  canvas.style.left = Math.floor((240 - canvas.width) / 2) + 'px';
  canvas.style.top = Math.floor(((cover ? 204 : 276) - canvas.height) / 2) + 'px';
  canvas.textContent = 'OpenFlip';
  const ctx = canvas.getContext('2d');
  ctx.fillStyle = '#fff';
  for (let y = 0; y < canvas.height; ++y)
    ctx.fillRect(Math.min(y, canvas.height - 1 - y), y, stroke, 1);
  ctx.fillRect(bar, canvas.height - stroke, canvas.width - bar, stroke);
}
drawMark($('#replay canvas'));
const splash = $('#splash');
let splashTimer;
function hideSplash() {
  if (splash.hidden) return;
  clearTimeout(splashTimer);
  splash.hidden = true;
  rain();
}
function showSplash() {
  if (state.call) return;
  clearTimeout(splashTimer);
  drawSplash($('#splash canvas'), state.closed);
  splash.hidden = false;
  rain();
  splashTimer = setTimeout(hideSplash, 1950);
}
$('#replay').onclick = showSplash;
const bootCaption = 'OpenFlip ' + OPENFLIP_VERSION;
$('#splash .version span').textContent = bootCaption;
splash.style.setProperty('--line', bootCaption.length+'ch');
splash.style.setProperty('--chars', bootCaption.length);
splash.style.setProperty('--typing', bootCaption.length*34+'ms');

function node(tag, text, className = '') {
  const el = document.createElement(tag);
  el.textContent = text;
  el.className = className;
  return el;
}
function log(message) {
  const entry = node('li', message);
  entry.prepend(node('time', new Date().toTimeString().slice(0,8)));
  $('#events').prepend(entry);
  if ($('#events').children.length > 4) $('#events').lastChild.remove();
}
function sizePhone() {
  const small = window.innerWidth <= 620;
  const available = Math.min(840, Math.max(small ? 440 : 520, window.innerHeight - (small ? 240 : 116)));
  const scale = Math.min(available / 787, (window.innerWidth - 28) / 312);
  $('.stage').style.setProperty('--scale', scale);
  $('.stage').style.setProperty('--stage', 787 * scale + 'px');
}
window.addEventListener('resize', sizePhone);
sizePhone();

const reducedMotion = matchMedia('(prefers-reduced-motion: reduce)');
let wallpaper, rainTick;
function drawRain(force = false) {
  if (!wallpaper) {
    wallpaper = new PhoneRain(30, 26);
    wallpaper.falling = new URLSearchParams(location.search).get('rain') === 'fall';
    rainTick = Math.floor(performance.now()) >>> 0;
    wallpaper.start(rainTick);
  } else if (!force) {
    // Quantize the interval to OX62's clock. A browser callback arriving
    // one millisecond early must not cause move() to skip the whole tick.
    rainTick = (rainTick + FullRain.frameMs) >>> 0;
  }
  wallpaper.move(rainTick);
  wallpaper.drawHome(ctx, new Date().toTimeString().slice(0, 5), state.closed);
}
function rain() {
  clearInterval(rainTimer);
  ctx.clearRect(0, 0, 240, 320);
  if (document.hidden || !splash.hidden || state.call || !themes[state.theme].rain ||
      (state.closed ? !state.cover : state.screen !== 'Home')) return;
  drawRain(true);
  if (!reducedMotion.matches) rainTimer = setInterval(drawRain, FullRain.frameMs);
}
reducedMotion.addEventListener('change', rain);
document.addEventListener('visibilitychange', rain);
document.addEventListener('visibilitychange', () => {
  if (state.screen === 'Stopwatch') render();
});
function soft(left, right) {
  $('#soft').replaceChildren(node('span',left), node('span',right));
  for (const [side, action, shortcut] of [['Left',left,'Q'],['Right',right,'E']]) {
    const key = side.toLowerCase();
    const label = action ? side + ' · ' + action : side + ' softkey';
    const hotkey = editing() ? 'Alt+' + shortcut : shortcut;
    const button = $('[data-key="' + key + 'Soft"]');
    button.title = label + ' (' + hotkey + ')';
    button.setAttribute('aria-keyshortcuts', hotkey);
    $('#' + key + '-action').textContent = label;
    $('#' + key + '-shortcut').textContent = hotkey;
  }
}
function inkText(text, colour, scale = 1, font = OPENFLIP_INK.body) {
  const canvas = document.createElement('canvas');
  canvas.width = text.length * font.width * scale;
  canvas.height = font.height * scale;
  const pen = canvas.getContext('2d');
  pen.fillStyle = colour;
  [...text].forEach((ch, index) => {
    font.rows[ch].forEach((bits, y) => {
      for (let i = 0; i < font.width; i++)
        if (bits & (1 << (font.width - 1 - i)))
          pen.fillRect((index * font.width + i) * scale, y*scale, scale, scale);
    });
  });
  canvas.setAttribute('aria-hidden', 'true');
  canvas.className = 'ink-text';
  return canvas;
}
function inkLabels() {
  // Preserve the original text for screen readers. Long or multilingual fields
  // use the system typeface to retain line wrapping and missing glyphs.
  const palette = themes[state.theme];
  const matrix = palette.name === 'Matrix';
  if (!matrix && palette.name !== 'One Bit') return;
  for (const el of screenPanel.querySelectorAll('#page .row, #page h3, #page section, #page strong, #soft > span, #page .date, #soft .date')) {
    const text = el.textContent;
    if (el.children.length || !text || text.length > 23 || [...text].some(c => !OPENFLIP_INK.body.rows[c])) continue;
    const inverse = el.matches('.selected,.alert');
    let colour = inverse ? palette.bg : palette.ink;
    let label = text;
    if (matrix) {
      if (el.matches('h3,.date,#soft span,.alert')) label = text.toUpperCase();
      if (el.matches('h3,.date,#soft span')) colour = palette.accent;
      else if (el.matches('.alert')) colour = palette.alert;
      else if (el.matches('section')) colour = palette.muted;
      if (el.matches('.selected,#soft span:first-child')) label = '> ' + label;
      if (el.matches('#soft span:last-child')) label += ' <';
    }
    el.replaceChildren(node('span', text, 'accessible'), inkText(label, colour));
  }
}
function clock() {
  const now = new Date();
  const time = now.toTimeString().slice(0,5);
  const date = node('div', now.toLocaleDateString('en-GB', { weekday: 'short', day: '2-digit', month:'short' }), 'date');
  const palette = themes[state.theme];
  if (palette.rain) {
    date.setAttribute('aria-label', time + ', ' + date.textContent);
    if (state.closed) page.replaceChildren(node('span', time, 'accessible'));
    else {
      const bar = $('#soft');
      bar.querySelector('.date')?.remove();
      bar.insertBefore(date, bar.lastElementChild);
    }
    if (wallpaper && splash.hidden) wallpaper.drawHome(ctx, time, state.closed);
  } else {
    const face = node('div', time, 'clock');
    if (palette.name === 'One Bit') {
      face.replaceChildren(inkText(time, palette.ink, 2, OPENFLIP_INK.clock));
      face.setAttribute('role', 'img');
      face.setAttribute('aria-label', time);
    }
    page.replaceChildren(face, date);
  }
  inkLabels();
}
function stopwatch(s) {
  const value = node('strong', '');
  const running = s.started !== null;
  function tick() {
    const seconds = Math.floor(elapsedMs(s, performance.now()) / 1000);
    value.textContent = [Math.floor(seconds / 3600), Math.floor(seconds / 60) % 60, seconds % 60]
      .map(n => String(n).padStart(2, '0')).join(':');
  }
  tick();
  if (running && !document.hidden) stopwatchTimer = setInterval(() => { tick(); inkLabels(); }, 1000);
  page.append(node('section', 'Stopwatch'), value,
    node('section', running ? 'Running' : s.elapsed ? '#  Reset' : 'OK to start'));
  soft('Back', running ? 'Pause' : s.elapsed ? 'Resume' : 'Start');
}
function toolIcon(icon, palette) {
  const rows = OpenFlipWebTools.icons[icon];
  const canvas = node('canvas', '', 'app-icon');
  canvas.setAttribute('aria-hidden', 'true');
  canvas.dataset.icon = icon;
  canvas.width = rows[0].length;
  canvas.height = rows.length;
  const pen = canvas.getContext('2d');
  pen.fillStyle = palette.accent;
  rows.forEach((row, y) => [...row].forEach((pixel, x) => {
    if (pixel === '#') pen.fillRect(x, y, 1, 1);
  }));
  return canvas;
}
function browserScreen(s) {
  const b = s.browser;
  const app = webTool(s);
  const hint = text => node('section', text, 'hint');
  const title = node('h3', app?.name ?? s.screen);
  if (app) {
    title.dataset.tool = app.id;
    title.dataset.display = app.display;
  }
  page.append(title);
  if (b.view === 'edit') {
    page.append(hint(app ? app.search.label : 'Search or address'),
      node('div', (b.text.length > 44 ? '…' : '') + b.text.slice(-44) + '▏', 'address'),
      hint(OpenFlipBrowser.modes[b.mode] + '   # Mode   * Dot'),
      hint('Hold a key for its digit'),
      b.error ? node('section', app ? 'Enter search text' : 'Enter text or HTTPS', 'hint alert') : hint('← Delete   → Next letter'));
    soft('Back', 'Go');
  } else if (app) {
    const arrows = { down: '↓', up: '↑', left: '←', right: '→' };
    const url = previewUrl(s);
    if (b.view === 'start') {
      page.append(toolIcon(app.icon, themes[s.theme]));
      if (app.search) page.append(node('strong', arrows[app.keypad.search] + ' ' + app.search.label));
    } else {
      page.append(hint(app.search.label), node('strong', b.text, 'destination'));
    }
    page.append(hint(url ? new URL(url).host : 'Outside this app'), hint('Opens in host browser'));
    soft('Back', url ? 'Preview' : '');
  } else if (b.view === 'preview') {
    const url = new URL(b.url);
    page.append(node('strong', url.host, 'destination'));
    if (url.pathname !== '/' || url.search) {
      const path = url.pathname + url.search + url.hash;
      page.append(hint(path.length > 22 ? path.slice(0, 21) + '…' : path));
    }
    page.append(hint(b.bookmarks.includes(b.url) ? '# Remove bookmark' : '# Bookmark'));
    page.append(hint('Opens in host browser'));
    soft('Back', 'Open site');
  } else {
    const first = Math.max(0, b.selection - 4);
    if (!b.bookmarks.length) page.append(toolIcon('globe', themes[s.theme]));
    OpenFlipBrowser.choices(b).slice(first, first + 5).forEach((label, i) => {
      page.append(node('div', label, 'row' + (b.selection === i + first ? ' selected' : '')));
    });
    if (!b.bookmarks.length) page.append(hint('No bookmarks yet'));
    soft('Back', 'Select');
  }
}
function render() {
  clearInterval(stopwatchTimer);
  const s = state;
  const palette = themes[s.theme];
  drawMark($('#mark'), palette.accent);
  const network = $('#status span');
  if (palette.name === 'Matrix' && !network.children.length) {
    const label = network.textContent;
    network.replaceChildren(node('span', label, 'accessible'), inkText(label, palette.accent));
  } else if (palette.name !== 'Matrix' && network.children.length) {
    network.textContent = network.textContent;
  }
  screenPanel.classList.toggle('minimal', palette.name === 'Minimal');
  screenPanel.classList.toggle('matrix', palette.rain);
  screenPanel.classList.toggle('cover-clock', s.closed && !s.call && palette.rain);
  screenPanel.classList.toggle('one-bit', palette.name === 'One Bit');
  for (const token of ['bg','accent','ink','muted','alert'])
    screenPanel.style.setProperty('--' + token, palette[token]);
  $('.phone').classList.toggle('closed', s.closed);
  screenPanel.classList.toggle('sleep', s.closed && !s.cover && !s.call);
  $('#flip span').textContent = s.closed ? 'Open flip' : 'Close flip';
  $('#ring').disabled = Boolean(s.call);
  $('#size').textContent = s.closed ? 'Cover · 240 × 240' : 'Main · 240 × 320';
  $('#volume').textContent = s.muted ? 'Ringer muted' : 'Volume  ' + s.volume + ' / 8';
  Array.from($('#themes').children).forEach((el,i) => el.setAttribute('aria-pressed', i === s.theme));
  page.replaceChildren();
  rain();
  if (s.call) {
    page.append(node('section', s.call, s.call === 'Incoming call' ? 'alert' : ''),
      node('strong', s.caller), node('section', s.muted && s.call === 'Incoming call' ? 'Muted' : 'Simulated'));
    if (s.call === 'Incoming call') soft('Decline', 'Answer');
    else soft('End', '');
  } else if (s.closed || s.screen === 'Home') {
    soft('Tools','Camera');
    clock();
  } else if (s.screen === 'Camera') {
    page.append(node('h3', s.photo ? 'Photo preview' : 'Camera'),
      node('div', '', 'viewfinder'), node('section', s.photo ? 'Simulated · Not saved' : 'Simulated viewfinder', 'hint'));
    soft('Back', s.photo ? 'Retake' : 'Capture');
  } else if (s.screen === 'Stopwatch') {
    stopwatch(s);
  } else if (webTool(s) || s.screen === 'Browser') {
    browserScreen(s);
  } else if (s.screen === 'Dial') {
    page.append(node('section','Dial number'), node('strong', s.digits));
    soft('Back', 'Call');
  } else {
    const options = items(s);
    page.append(node('h3',s.screen));
    if (options.length) {
      const first = Math.max(0, s.focus - 7);
      options.slice(first,first+8).forEach((label,i) =>
        page.append(node('div',label,'row' + (s.focus === first+i ? ' selected' : ''))));
    } else if (s.screen === 'Device info') {
      for (const text of ['OpenFlip · Simulator','ARMv7 · target','512 MB · target', 'Theme · ' + palette.name])
        page.append(node('section',text));
    } else if (s.screen === 'Recents' && s.recent.length) {
      s.recent.forEach(text => page.append(node('div', text, 'row')));
    } else page.append(node('section',s.screen === 'Messages' ? 'No messages' : 'No calls yet'));
    soft('Back', options.length ? (s.screen === 'Contacts' ? 'Call' : 'Select') : '');
  }
  inkLabels();
}
function press(key) {
  cancelDigit();
  hideSplash();
  const before = state;
  const url = (key === 'ok' || key === 'rightSoft') && previewUrl(before);
  if (url) {
    // Only a confirmed preview opens an external tab. No WPE runs in this simulator.
    window.open(url, '_blank', 'noopener,noreferrer');
    return;
  }
  state = send(state, key, performance.now());
  if (before.browser.bookmarks !== state.browser.bookmarks) saveBookmarks();
  if (state.theme !== before.theme) saveTheme();
  render();
  const wake = key === 'flip' || key === 'vol+' || key === 'vol-' || before.call !== state.call;
  if (!state.closed || !state.cover || state.call || wake) clearTimeout(coverTimer);
  if (state.closed && state.cover && !state.call && wake)
    coverTimer = setTimeout(() => press('sleep'), COVER_AWAKE_MS);
  const label = state.closed ? (state.cover ? 'Cover' : 'Closed') : webTool(state)?.name ?? state.screen;
  log(state.call || label + ' · ' + (/^[0-9*#]$/.test(key) ? 'digit' : key));
  const btn = document.querySelector('[data-key="' + key + '"]');
  if (btn) {
    btn.classList.add('pressed');
    setTimeout(() => btn.classList.remove('pressed'), 105);
  }
}
function saveTheme() {
  try { localStorage.setItem('openflip-theme',themes[state.theme].name); } catch {}
}
function saveBookmarks() {
  try { localStorage.setItem('openflip-bookmarks', JSON.stringify(state.browser.bookmarks)); } catch {}
}
themes.forEach((theme,i) => {
  const btn = node('button', theme.name);
  const swatch = node('i','');
  swatch.style.background = theme.name === 'One Bit' ? theme.bg : theme.accent;
  btn.prepend(swatch);
  btn.onclick = () => {
    hideSplash();
    state.theme = i;
    if (state.screen === 'Themes') state.focus = i;
    saveTheme();
    log('Theme · ' + theme.name);
    render();
  };
  $('#themes').append(btn);
});
// Wait for release before sending a multi-tap key. A hold inserts exactly
// one literal digit without replacing a letter that was already entered.
const HOLD_MS = 500;
let pendingDigit;
function cancelDigit() {
  if (!pendingDigit) return;
  clearTimeout(pendingDigit.timer);
  pendingDigit = null;
}
function beginDigit(source, key) {
  if (pendingDigit) finishDigit(pendingDigit.source);
  const started = performance.now();
  const timer = setTimeout(() => finishDigit(source, true), HOLD_MS);
  pendingDigit = {source, key, started, timer};
}
function finishDigit(source, held = false) {
  if (pendingDigit?.source !== source) return;
  const {key, started} = pendingDigit;
  cancelDigit();
  if (editing() && (held || performance.now() - started >= HOLD_MS)) insert(key);
  else press(key);
}
window.addEventListener('blur', cancelDigit);
document.addEventListener('visibilitychange', cancelDigit);
'123456789*0#'.split('').forEach((digit,i) => {
  const btn = node('button', digit);
  btn.dataset.key = digit;
  btn.append(node('small', ['','ABC','DEF','GHI','JKL','MNO','PQRS','TUV','WXYZ','','+',''][i]));
  $('#digits').append(btn);
});
document.querySelectorAll('[data-key]').forEach(btn => {
  const key = btn.dataset.key;
  if (!/^\d$/.test(key)) {
    btn.addEventListener('click', () => press(key));
    return;
  }
  btn.addEventListener('pointerdown', e => {
    if (e.button !== 0 || !e.isPrimary) return;
    btn.setPointerCapture(e.pointerId);
    beginDigit(e.pointerId, key);
  });
  btn.addEventListener('pointerup', e => finishDigit(e.pointerId));
  btn.addEventListener('lostpointercapture', e => {
    if (pendingDigit?.source === e.pointerId) cancelDigit();
  });
  btn.addEventListener('contextmenu', e => e.preventDefault());
  // Pointer events above already handled clicks from a mouse or touchscreen.
  btn.addEventListener('click', e => { if (!e.detail) press(key); });
});
$('#reset').onclick = () => {
  cancelDigit();
  clearTimeout(coverTimer);
  state = initial();
  saveTheme();
  saveBookmarks();
  $('#events').replaceChildren();
  log('Simulator reset');
  render();
  showSplash();
};
const mapping = {ArrowLeft:'left', ArrowRight:'right', ArrowUp:'up', ArrowDown:'down', Enter:'ok',
  Backspace:'back', Escape:'end', q:'leftSoft', e:'rightSoft', f:'flip', i:'ring', a:'call',
  '+':'vol+', '=':'vol+', '-':'vol-'};
function editing() {
  return !state.call && !state.closed && state.browser.view === 'edit';
}
function insert(text) {
  cancelDigit();
  state.browser = OpenFlipBrowser.type(state.browser, text);
  render();
}
document.addEventListener('paste', e => {
  if (!editing()) return;
  e.preventDefault();
  insert(e.clipboardData.getData('text/plain').trim());
});
document.addEventListener('keydown', e => {
  if (editing() && e.altKey && !e.ctrlKey && !e.metaKey && /^[qe]$/i.test(e.key)) {
    e.preventDefault();
    if (!e.repeat) press(mapping[e.key.toLowerCase()]);
    return;
  }
  if (e.altKey || e.ctrlKey || e.metaKey) return;
  if (editing() && e.key.length === 1) {
    e.preventDefault();
    if (/^\d$/.test(e.key)) {
      if (e.repeat) return;
      if (e.code.startsWith('Numpad')) {
        beginDigit(e.code, e.key);
        return;
      }
    }
    insert(e.key);
    return;
  }
  const key = mapping[e.key] || mapping[e.key.toLowerCase()] || (/^[0-9*#]$/.test(e.key) && e.key);
  if (!key || (e.repeat && !e.key.startsWith('Arrow'))) return;
  e.preventDefault();
  press(key);
});
document.addEventListener('keyup', e => finishDigit(e.code));
function nextMinute() {
  setTimeout(() => {
    if (!document.hidden && !state.call && (state.closed ? state.cover : state.screen === 'Home')) clock();
    nextMinute();
  }, 60000 - Date.now() % 60000);
}
nextMinute();
log('Simulator ready');
render();
showSplash();
