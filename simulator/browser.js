// Shared keypad editor for the general browser and standalone web tools.
// Navigation stays local until the user confirms the preview on the host.
const OpenFlipBrowser = (() => {
  const registry = typeof module !== 'undefined' ? require('./web-tools.js') : OpenFlipWebTools;
  const letters = [' 0', './:-_1', 'abc2', 'def3', 'ghi4', 'jkl5', 'mno6', 'pqrs7', 'tuv8', 'wxyz9'];
  const modes = ['abc', 'ABC', '123'];
  function https(value) {
    try {
      if (!/^https:\/\/[^/?#@\s\\]+(?:[/?#]|$)/i.test(value)) return null;
      const url = new URL(value);
      if (!url.hostname.startsWith('[') && url.hostname.split('.').some(
          label => !/^[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?$/i.test(label))) return null;
      if (url.protocol === 'https:' && !url.username && !url.password) return url.href;
    } catch {}
    return null;
  }
  function destination(text, tool) {
    text = text.trim();
    if (!text) return null;
    if (tool) {
      if (!tool.search) return null;
      const url = new URL(tool.search.url);
      url.searchParams.set(tool.search.parameter, text);
      return registry.allows(tool, url.href) ? url.href : null;
    }
    if (/[\x00-\x1f\x7f\\]/.test(text)) return null;
    if (/^[a-z][a-z0-9+.-]*:/i.test(text)) return https(text);
    if (/^[^/\s?#]+\.[^/\s?#]+(?:[/?#]\S*)?$/.test(text)) return https('https://' + text);
    if (/[:/@]|%40|%3a/i.test(text)) return null;
    const url = new URL('https://html.duckduckgo.com/html/');
    url.searchParams.set('q', text);
    return url.href;
  }
  function initial(bookmarks = []) {
    const safe = Array.isArray(bookmarks) ? bookmarks.filter(v => typeof v === 'string' && https(v) === v) : [];
    return { bookmarks: safe, view: 'start', selection: 0, text: '', url: null,
      mode: 0, tap: null, error: false };
  }
  function choices(b) {
    return ['Search or address', ...b.bookmarks.map(url => new URL(url).host)];
  }
  function type(b, text) {
    return { ...b, text: (b.text + text).slice(0, 2048), error: false, tap: null };
  }
  function press(b, key, now, tool) {
    const next = { ...b, tap: null, error: false };
    const select = key === 'ok' || key === 'rightSoft';
    const back = key === 'back' || key === 'leftSoft';
    if (b.view === 'edit') {
      if (key === 'leftSoft' || (key === 'back' && !b.text)) return { ...next, view: 'start' };
      if (key === 'back' || key === 'left') return { ...next, text: b.text.slice(0, -1) };
      if (key === '#') return { ...next, mode: (b.mode + 1) % modes.length };
      if (key === '*') return type(b, '.');
      if (select) {
        const url = destination(b.text, tool);
        return url ? { ...next, url, view: 'preview', origin: 'edit' } : { ...next, error: true };
      }
      if (!/^[0-9]$/.test(key)) return next; // Right commits a repeated letter.
      if (b.mode === 2) return type(b, key);
      const chars = b.mode === 1 ? letters[key].toUpperCase() : letters[key];
      const repeat = b.tap?.key === key && now - b.tap.at < 800;
      const index = repeat ? (b.tap.index + 1) % chars.length : 0;
      if (repeat) next.text = b.text.slice(0, -1);
      return { ...type(next, chars[index]), tap: { key, index, at: now } };
    }
    if (b.view === 'preview') {
      if (back) return { ...next, view: b.origin };
      if (key === '#' && !tool) {
        next.bookmarks = b.bookmarks.includes(b.url)
          ? b.bookmarks.filter(url => url !== b.url) : [b.url, ...b.bookmarks];
        next.selection = Math.min(b.selection, next.bookmarks.length);
      }
      return next;
    }
    if (tool) {
      if (tool.search && key === tool.keypad.search) next.view = 'edit';
      return next;
    }
    if (select) {
      if (b.selection === 0) next.view = 'edit';
      else return { ...next, url: b.bookmarks[b.selection - 1], view: 'preview', origin: 'start' };
    }
    const count = b.bookmarks.length + 1;
    if (key === 'down') next.selection = (b.selection + 1) % count;
    if (key === 'up') next.selection = (b.selection + count - 1) % count;
    return next;
  }
  return { initial, press, type, choices, destination, modes, https };
})();
if (typeof module !== 'undefined') module.exports = OpenFlipBrowser;
