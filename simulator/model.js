// Pure keypad and lid logic for the host simulator. No network or modem access.
const OpenFlip = (() => {
  const browser = typeof module !== 'undefined' ? require('./browser.js') : OpenFlipBrowser;
  const registry = typeof module !== 'undefined' ? require('./web-tools.js') : OpenFlipWebTools;
  const themes = [
    { name: 'Matrix', bg: '#000000', ink: '#bcffba', accent: '#31ff48', muted: '#66cf6d', alert: '#ff3a32', rain: true },
    { name: 'One Bit', bg: '#efece2', ink: '#000000', accent: '#000000', muted: '#000000', alert: '#000000', rain: false },
    { name: 'Minimal', bg: '#101010', ink: '#f4f4f4', accent: '#e0e0e0', muted: '#ababab', alert: '#ffffff', rain: false }
  ];
  const contacts = ['Alex Morgan', 'Jamie Chen', 'Riley Park'];
  // Use stable routes for apps. A bookmark or a renamed label cannot claim one.
  const apps = new Map(registry.tools.map(tool => ['web:' + tool.id, tool]));
  const tools = ['Stopwatch', 'Messages', 'Contacts', 'Recents',
    ...apps.keys(), 'Browser', 'Themes', 'Device info'];
  function webTool(s) {
    return apps.get(s.screen);
  }
  function previewUrl(s) {
    if (s.closed || s.call) return null;
    const { view, url } = s.browser;
    if (s.screen === 'Browser') return view === 'preview' ? browser.https(url) : null;
    const tool = webTool(s);
    if (!tool) return null;
    const target = view === 'start' ? tool.url : view === 'preview' ? url : null;
    return registry.allows(tool, target) ? target : null;
  }
  function initial(theme = 0, bookmarks = []) {
    return { theme, screen: 'Home', focus: 0, closed: false, cover: false, browser: browser.initial(bookmarks),
      call: null, caller: '', recent: [], digits: '', volume: 4, muted: false,
      fromTools: false, started: null, elapsed: 0, photo: false };
  }
  function items(s) {
    switch (s.screen) {
      case 'Tools': return tools.map(route => apps.get(route)?.name ?? route);
      case 'Themes': return themes.map(t => t.name);
      case 'Contacts': return contacts;
      default: return [];
    }
  }
  function go(s, screen) {
    if (webTool(s) || s.screen === 'Browser') s.browser = browser.initial(s.browser.bookmarks);
    s.photo = false;
    s.fromTools = s.screen === 'Tools' && tools.includes(screen);
    s.screen = screen;
    s.focus = screen === 'Themes' ? s.theme : 0;
  }
  function elapsedMs(s, now) {
    return s.elapsed + (s.started === null ? 0 : now - s.started);
  }
  function send(state, key, now = 0) {
    const s = { ...state };
    if (!s.closed && s.call && key === 'leftSoft') key = 'end';
    if (!s.closed && key === 'rightSoft' && (s.call || s.screen === 'Dial')) key = 'call';
    if (key === 'flip') {
      s.browser = { ...s.browser, tap: null };
      s.closed = !s.closed;
      s.cover = s.closed;
    } else if (key === 'sleep') {
      s.cover = false;
    } else if (key === 'ring' && !s.call) {
      s.browser = { ...s.browser, tap: null };
      s.call = 'Incoming call';
      s.caller = contacts[0];
      s.muted = false;
    } else if (key === 'vol+' || key === 'vol-') {
      if (s.closed) s.cover = true;
      if (s.call === 'Incoming call') s.muted = true;
      else s.volume = Math.max(0, Math.min(8, s.volume + (key === 'vol+' ? 1 : -1)));
    } else if (key === 'end' && s.call) {
      const action = s.call === 'Incoming call' ? 'Declined' : 'Ended';
      s.recent = [action + ' · ' + s.caller, ...s.recent].slice(0, 5);
      s.call = null;
      s.caller = '';
      s.muted = false;
      s.cover = s.closed;
    } else if (!s.closed) {
      if (s.call) {
        if (key === 'call' && s.call === 'Incoming call') {
          s.call = 'In call';
          s.muted = false;
        }
        return s;
      }
      const options = items(s);
      const app = webTool(s);
      const back = key === 'back' || key === 'leftSoft';
      const leave = back && s.browser.view === 'start';
      if ((app || s.screen === 'Browser') && !leave && key !== 'end' && key !== 'call') {
        s.browser = browser.press(s.browser, key, now, app);
        return s;
      }
      if (key === 'end') {
        go(s, 'Home');
        s.digits = '';
      } else if (s.screen === 'Home' && key === 'leftSoft') go(s, 'Tools');
      else if (s.screen === 'Home' && key === 'rightSoft') go(s, 'Camera');
      else if (back) {
        if (s.screen === 'Dial' && key === 'back' && s.digits.length > 1) s.digits = s.digits.slice(0, -1);
        else {
          s.digits = '';
          const parent = s.fromTools ? tools.indexOf(s.screen) : -1;
          go(s, parent < 0 ? 'Home' : 'Tools');
          if (parent >= 0) s.focus = parent;
        }
      } else if (key === 'call' || (s.screen === 'Contacts' && (key === 'ok' || key === 'rightSoft'))) {
        if (s.screen === 'Contacts' || s.digits) {
          s.caller = s.digits || contacts[s.focus];
          s.call = 'In call';
          s.digits = '';
          go(s, 'Home');
        } else go(s, 'Recents');
      } else if (s.screen === 'Stopwatch' && key === '#' && s.started === null) {
        s.elapsed = 0;
      } else if (/^[0-9*#]$/.test(key) && ['Home', 'Dial'].includes(s.screen)) {
        go(s, 'Dial');
        s.digits = (s.digits + key).slice(0, 20);
      } else if (key === 'ok' || key === 'rightSoft') {
        if (s.screen === 'Home') go(s, 'Tools');
        else if (s.screen === 'Tools') go(s, tools[s.focus]);
        else if (s.screen === 'Camera') s.photo = !s.photo;
        else if (s.screen === 'Stopwatch') {
          s.elapsed = elapsedMs(s, now);
          s.started = s.started === null ? now : null;
        }
        else if (s.screen === 'Themes') {
          s.theme = s.focus;
          go(s, 'Home');
        }
      } else if (key === 'up' || key === 'down' || key === 'left' || key === 'right') {
        if (options.length) {
          const delta = key === 'up' || key === 'left' ? -1 : 1;
          s.focus = (s.focus + delta + options.length) % options.length;
        } else if (s.screen === 'Home') {
          go(s, { up: 'Themes', down: 'Tools', left: 'Messages', right: 'Contacts' }[key]);
        }
      }
    }
    return s;
  }
  return { initial, items, send, themes, elapsedMs, webTool, previewUrl };
})();
if (typeof module !== 'undefined') module.exports = OpenFlip;
