const $ = selector => document.querySelector(selector);
const { initial, items, themes, send, elapsedMs, webTool } = OpenFlip;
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
let coverTimer, rainTimer, stopwatchTimer;
const ctx = $('#rain').getContext('2d');
function drawMark(canvas, black = false) {
  const p = canvas.getContext('2d');
  p.clearRect(0, 0, canvas.width, canvas.height);
  const left = Math.floor((canvas.width - Math.max(...OPENFLIP_LOGO.map(r => r.length))) / 2);
  const top = Math.floor((canvas.height - OPENFLIP_LOGO.length) / 2);
  p.fillStyle = black ? '#000' : '#fff';
  OPENFLIP_LOGO.forEach((line, y) => {
    [...line].forEach((ch, x) => {
      if (ch !== ' ') p.fillRect(left + x, top + y, 1, 1);
    });
  });
}

function drawSplash(canvas, cover) {
  const dx = cover ? 3 : 4, dy = cover ? 4 : 5;
  canvas.width = Math.max(...OPENFLIP_SPLASH.map(row => row.length)) * dx;
  canvas.height = OPENFLIP_SPLASH.length * dy;
  canvas.style.top = Math.floor(((cover ? 204 : 276) - canvas.height) / 2) + 'px';
  canvas.textContent = OPENFLIP_SPLASH.join('\n');
  const ctx = canvas.getContext('2d');
  const grey = n => 'rgb(' + Array(3).fill(Math.min(255, Math.round(n))).join(',') + ')';
  OPENFLIP_SPLASH.forEach((line, j) => {
    [...line].forEach((ch, i) => {
      if (ch === ' ') return;
      const glyph = OPENFLIP_GLYPHS[ch];
      ctx.fillStyle = grey(glyph[0] * .48);
      ctx.fillRect(i * dx, j * dy, dx, dy);
      ctx.fillStyle = grey(glyph[0] * 1.18);
      for (let y = 0; y < dy; y++) {
        for (let x = 0; x < 3; x++) {
          if (glyph[y+1] & (4 >> x)) ctx.fillRect(i * dx + x, j * dy + y, 1, 1);
        }
      }
    });
  });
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
$('#splash .version span').textContent = 'OpenFlip ' + OPENFLIP_VERSION;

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
  soft(running ? 'Pause' : s.elapsed ? 'Resume' : 'Start', 'Back');
}
function browserScreen(s) {
  const b = s.browser;
  const site = webTool(s);
  const hint = text => node('section', text, 'hint');
  page.append(node('h3', s.screen));
  if (b.view === 'edit') {
    page.append(hint(site ? 'Search articles' : 'Search or address'),
      node('div', (b.text.length > 44 ? '…' : '') + b.text.slice(-44) + '▏', 'address'),
      hint(OpenFlipBrowser.modes[b.mode] + '   # Mode   * Dot'),
      b.error ? node('section', 'Enter text or HTTPS', 'hint alert') : hint('← Delete   → Next letter'));
    soft('Go', 'Cancel');
  } else if (b.view === 'preview' || site) {
    const url = new URL(b.view === 'preview' ? b.url : site.url);
    page.append(node('strong', url.host, 'destination'));
    if (url.pathname !== '/' || url.search) {
      const path = url.pathname + url.search + url.hash;
      page.append(hint(path.length > 22 ? path.slice(0, 21) + '…' : path));
    }
    if (!site) page.append(hint(b.bookmarks.includes(b.url) ? '# Remove bookmark' : '# Bookmark'));
    else if (b.view === 'start') page.append(hint('↓ Search articles'));
    page.append(hint('Opens in host browser'));
    soft('Open site', 'Back');
  } else {
    const first = Math.max(0, b.selection - 4);
    OpenFlipBrowser.choices(b).slice(first, first + 5).forEach((label, i) => {
      page.append(node('div', label, 'row' + (b.selection === i + first ? ' selected' : '')));
    });
    if (!b.bookmarks.length) page.append(hint('No bookmarks yet'));
    soft('Select', 'Back');
  }
}
function render() {
  clearInterval(stopwatchTimer);
  const s = state;
  const palette = themes[s.theme];
  drawMark($('#mark'), palette.name === 'One Bit');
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
    soft(s.call === 'Incoming call' ? 'Answer' : '', 'End');
  } else if (s.closed || s.screen === 'Home') {
    soft('Tools','Camera');
    clock();
  } else if (s.screen === 'Camera') {
    page.append(node('h3', s.photo ? 'Photo preview' : 'Camera'),
      node('div', '', 'viewfinder'), node('section', s.photo ? 'Simulated · Not saved' : 'Simulated viewfinder', 'hint'));
    soft(s.photo ? 'Retake' : 'Capture', 'Back');
  } else if (s.screen === 'Stopwatch') {
    stopwatch(s);
  } else if (webTool(s) || s.screen === 'Browser') {
    browserScreen(s);
  } else if (s.screen === 'Dial') {
    page.append(node('section','Dial number'), node('strong', s.digits));
    soft('Call', 'Delete');
  } else {
    const options = items(s);
    page.append(node('h3',s.screen));
    if (options.length) {
      options.forEach((label,i) => page.append(node('div',label,'row' + (s.focus === i ? ' selected' : ''))));
    } else if (s.screen === 'Device info') {
      for (const text of ['OpenFlip · Simulator','ARMv7 · target','512 MB · target', 'Theme · ' + palette.name])
        page.append(node('section',text));
    } else if (s.screen === 'Recents' && s.recent.length) {
      s.recent.forEach(text => page.append(node('div', text, 'row')));
    } else page.append(node('section',s.screen === 'Messages' ? 'No messages' : 'No calls yet'));
    soft(options.length ? (s.screen === 'Contacts' ? 'Call' : 'Select') : '', 'Back');
  }
  inkLabels();
}
function press(key) {
  hideSplash();
  const before = state;
  const b = before.browser;
  const url = b.view === 'preview' ? b.url : b.view === 'start' && webTool(before)?.url;
  if (!before.closed && !before.call && url && (key === 'ok' || key === 'leftSoft')) {
    // Only a confirmed preview opens an external tab. No WPE runs in this simulator.
    if (OpenFlipBrowser.https(url)) window.open(url, '_blank', 'noopener,noreferrer');
    return;
  }
  state = send(state, key, performance.now());
  if (before.browser.bookmarks !== state.browser.bookmarks) saveBookmarks();
  if (state.theme !== before.theme) saveTheme();
  if (key === 'flip' || state.cover || state.call) clearTimeout(coverTimer);
  if (state.closed && state.cover && !state.call)
    coverTimer = setTimeout(() => press('sleep'), 8000);
  render();
  const label = state.closed ? (state.cover ? 'Cover' : 'Closed') : state.screen;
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
'123456789*0#'.split('').forEach((digit,i) => {
  const btn = node('button', digit);
  btn.dataset.key = digit;
  btn.append(node('small', ['','ABC','DEF','GHI','JKL','MNO','PQRS','TUV','WXYZ','','+',''][i]));
  $('#digits').append(btn);
});
document.querySelectorAll('[data-key]').forEach(btn => btn.addEventListener('click', () => press(btn.dataset.key)));
$('#reset').onclick = () => {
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
  state.browser = OpenFlipBrowser.type(state.browser, text);
  render();
}
document.addEventListener('paste', e => {
  if (!editing()) return;
  e.preventDefault();
  insert(e.clipboardData.getData('text/plain').trim());
});
document.addEventListener('keydown', e => {
  if (e.altKey || e.ctrlKey || e.metaKey) return;
  if (editing() && e.key.length === 1) {
    e.preventDefault();
    insert(e.key);
    return;
  }
  const key = mapping[e.key] || mapping[e.key.toLowerCase()] || (/^[0-9*#]$/.test(e.key) && e.key);
  if (!key || (e.repeat && !e.key.startsWith('Arrow'))) return;
  e.preventDefault();
  press(key);
});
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
