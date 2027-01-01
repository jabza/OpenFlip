// Pure keypad and lid logic for the host simulator. No network or modem access.
const OpenFlip = (() => {
  const browser = typeof module !== 'undefined' ? require('./browser.js') : OpenFlipBrowser;
  const themes = [
    { name: 'Matrix', bg: '#000000', ink: '#bcffba', accent: '#31ff48', muted: '#66cf6d', alert: '#ff3a32', rain: true },
    { name: 'One Bit', bg: '#efece2', ink: '#000000', accent: '#000000', muted: '#000000', alert: '#000000', rain: false },
    { name: 'Minimal', bg: '#101010', ink: '#f4f4f4', accent: '#e0e0e0', muted: '#ababab', alert: '#ffffff', rain: false }
  ];
  const contacts = ['Alex Morgan', 'Jamie Chen', 'Riley Park'];
  // A web tool is a named HTTPS destination in the same list as native tools.
  const websites = [{ name: 'Wikipedia', url: 'https://www.wikipedia.org/',
    search: 'https://en.wikipedia.org/w/index.php' }];
  const tools = ['Stopwatch', 'Messages', 'Contacts', 'Recents',
    ...websites.map(site => site.name), 'Browser', 'Themes', 'Device info'];
  function webTool(s) {
    return websites.find(site => site.name === s.screen);
  }
  function initial(theme = 0, bookmarks = []) {
    return { theme, screen: 'Home', focus: 0, closed: false, cover: false, browser: browser.initial(bookmarks),
      call: null, caller: '', recent: [], digits: '', volume: 4, muted: false,
      fromTools: false, started: null, elapsed: 0, photo: false };
  }
  function items(s) {
    switch (s.screen) {
      case 'Tools': return tools;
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
    if (!s.closed && s.call && key === 'rightSoft') key = 'end';
    if (!s.closed && key === 'leftSoft' && (s.call || s.screen === 'Dial')) key = 'call';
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
      const site = webTool(s);
      const leave = (key === 'back' || key === 'rightSoft') && s.browser.view === 'start';
      if ((site || s.screen === 'Browser') && !leave && key !== 'end' && key !== 'call') {
        s.browser = browser.press(s.browser, key, now, site);
        return s;
      }
      if (key === 'end') {
        go(s, 'Home');
        s.digits = '';
      } else if (key === 'back' || key === 'rightSoft') {
        if (s.screen === 'Home' && key === 'rightSoft') go(s, 'Camera');
        else if (s.screen === 'Dial' && s.digits.length > 1) s.digits = s.digits.slice(0, -1);
        else {
          s.digits = '';
          const parent = s.fromTools ? tools.indexOf(s.screen) : -1;
          go(s, parent < 0 ? 'Home' : 'Tools');
          if (parent >= 0) s.focus = parent;
        }
      } else if (key === 'call' || (s.screen === 'Contacts' && (key === 'ok' || key === 'leftSoft'))) {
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
      } else if (key === 'ok' || key === 'leftSoft') {
        if (s.screen === 'Home') go(s, 'Tools');
        else if (s.screen === 'Tools') go(s, options[s.focus]);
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
  return { initial, items, send, themes, elapsedMs, webTool };
})();
if (typeof module !== 'undefined') module.exports = OpenFlip;
