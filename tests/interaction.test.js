const { test } = require('node:test');
const assert = require('node:assert/strict');
const { initial, send, items, webTool, previewUrl } = require('../simulator/model.js');
const browser = require('../simulator/browser.js');

function keys(state, ...sequence) {
  return sequence.reduce((s, key, i) => send(s, key, (i + 1) * 100), state);
}

function tool(name, bookmarks = []) {
  const list = keys(initial(0, bookmarks), 'leftSoft');
  const index = items(list).indexOf(name);
  assert.ok(index >= 0, name);
  return keys(list, ...Array(index).fill('down'), 'ok');
}

test('answering a silenced ring restores volume controls without changing the level', () => {
  for (const answer of ['call', 'rightSoft']) {
    const muted = keys(initial(), 'flip', 'sleep', 'ring', 'vol-');
    assert.equal(muted.muted, true);
    const active = keys(muted, 'flip', answer);
    assert.equal(active.call, 'In call');
    assert.equal(active.muted, false);
    assert.equal(active.volume, muted.volume);
    assert.equal(send(active, 'vol+').volume, muted.volume + 1);
  }
});

test('a ring or lid closure commits a pending multi-tap letter even within 800 ms', () => {
  for (const interruption of [['ring', 'end'], ['flip', 'flip']]) {
    const state = keys(tool('Browser'), 'ok', '2', ...interruption, '2');
    assert.equal(state.browser.view, 'edit');
    assert.equal(state.browser.text, 'aa', interruption.join(' '));
  }
});

test('keypad actions during a call or with the lid closed cannot alter a bookmark preview', () => {
  const saved = ['https://example.org/one', 'https://example.net/two'];
  const preview = keys(tool('Browser', saved), 'up', 'ok');
  assert.equal(preview.browser.url, saved[1]);
  const interrupted = keys(preview, 'flip', 'sleep', 'ok', '#', 'ring', 'flip',
    'ok', '#', 'call', '#', 'back', 'down', 'end');
  assert.deepEqual(interrupted.browser, preview.browser);
  assert.equal(interrupted.call, null);
  const list = keys(interrupted, '#', 'back');
  assert.equal(list.browser.view, 'start');
  assert.deepEqual(list.browser.bookmarks, [saved[0]]);
  assert.equal(send(list, 'ok').browser.url, saved[0]);
});

test('leaving Browser clears its private draft and keeps only explicitly saved bookmarks', () => {
  const saved = ['https://example.org/'];
  const editor = keys(tool('Browser', saved), 'ok');
  const text = 'private draft';
  const typed = { ...editor, browser: browser.type(editor.browser, text) };
  const preview = send(typed, 'ok');
  assert.equal(new URL(preview.browser.url).searchParams.get('q'), text);
  assert.equal(send(preview, 'back').browser.text, text);
  const home = send(preview, 'end');
  assert.equal(home.screen, 'Home');
  assert.deepEqual(home.browser, browser.initial(saved));
  assert.equal(JSON.stringify(home).includes(text), false);
});

test('WhatsApp is a standalone tool with a fixed origin, no address editor and call priority', () => {
  const chat = tool('WhatsApp', ['https://example.org/']);
  assert.equal(chat.screen, 'web:whatsapp');
  assert.equal(previewUrl(chat), 'https://web.whatsapp.com/');
  const profile = webTool(chat);
  assert.deepEqual(profile.origins, ['https://web.whatsapp.com']);
  assert.equal(profile.keypad.navigation, 'focus');
  assert.equal(browser.destination('example.org',profile), null);
  assert.equal(keys(chat,'down','2','#').browser.view, 'start');
  assert.equal(previewUrl(keys(chat,'ring')), null);
  assert.equal(previewUrl(keys(chat,'flip')), null);
  assert.equal(previewUrl(keys(chat,'ring','end')), profile.url);
  const list = keys(chat,'back');
  assert.equal(items(list)[list.focus], 'WhatsApp');
});

test('a domain-like Wikipedia query stays within the site search and Back returns to its row', () => {
  const editor = keys(tool('Wikipedia'), 'right');
  const query = 'example.org/path?a=b&c=d';
  const preview = send({ ...editor, browser: browser.type(editor.browser, query) }, 'ok');
  const url = new URL(preview.browser.url);
  assert.equal(url.origin, 'https://en.wikipedia.org');
  assert.equal(url.searchParams.get('search'), query);
  const list = keys(preview, 'leftSoft', 'leftSoft', 'leftSoft');
  assert.equal(list.screen, 'Tools');
  assert.equal(items(list)[list.focus], 'Wikipedia');
});

test('Uber is the third standalone web tool and only previews the rider or sign-in site', () => {
  const ride = tool('Uber');
  assert.equal(ride.screen, 'web:uber');
  assert.equal(webTool(ride).icon, 'car');
  assert.equal(previewUrl(ride), 'https://m.uber.com/');
  assert.equal(keys(ride,'down','2','#').browser.view, 'start');
  const preview = url => previewUrl({ ...ride, browser: { view:'preview', url } });
  assert.equal(preview('https://auth.uber.com/'), 'https://auth.uber.com/');
  for (const bad of ['https://auth.uber.com.example.org/', 'http://m.uber.com/', 'https://www.uber.com/'])
    assert.equal(preview(bad), null);
  assert.equal(previewUrl(keys(ride, 'ring')), null);
  assert.equal(previewUrl(keys(ride, 'flip')), null);
  const list = keys(ride, 'back');
  assert.deepEqual(items(list).slice(list.focus - 2, list.focus + 2),
    ['WhatsApp', 'Wikipedia', 'Uber', 'Browser']);
});

test('left softkey backs out of every tool and restores the selected row', () => {
  const list = keys(initial(), 'leftSoft');
  for (const [focus, name] of items(list).entries()) {
    const opened = send({ ...list, focus }, 'rightSoft');
    assert.notEqual(opened.screen, 'Tools', name);
    const restored = send(opened, 'leftSoft');
    assert.equal(restored.screen, 'Tools', name);
    assert.equal(restored.focus, focus, name);
    assert.equal(send(restored, 'leftSoft').screen, 'Home', name);
  }
});

test('right softkey selects and submits while Backspace edits and left softkey returns', () => {
  const editor = keys(tool('Browser'), 'rightSoft', '2', '3');
  assert.equal(editor.browser.text, 'ad');
  assert.equal(send(editor, 'back').browser.text, 'a');
  const preview = send(editor, 'rightSoft');
  assert.equal(preview.browser.view, 'preview');
  const restored = send(preview, 'leftSoft');
  assert.equal(restored.browser.view, 'edit');
  assert.equal(restored.browser.text, 'ad');
  assert.equal(send(restored, 'leftSoft').browser.view, 'start');
  for (const name of ['Messages', 'Recents', 'Device info', 'WhatsApp', 'Wikipedia', 'Uber']) {
    const page = tool(name);
    assert.equal(send(page, 'rightSoft').screen, page.screen, name);
  }
});

test('web apps have their own identity, survive interruptions and cannot change bookmarks', () => {
  const saved = ['https://www.wikipedia.org/', 'https://example.org/'];
  const app = tool('Wikipedia', saved);
  assert.equal(app.screen, 'web:wikipedia');
  assert.equal(webTool(app).id, 'wikipedia');
  assert.equal(previewUrl(app), saved[0]);
  assert.equal(previewUrl(keys(app, 'down')), saved[0]);
  assert.equal(previewUrl(keys(app, 'right')), null);
  const ready = keys(app, 'right', '2', 'ok');
  assert.equal(previewUrl(ready), 'https://en.wikipedia.org/w/index.php?search=a');
  assert.equal(previewUrl(keys(ready, 'flip')), null);
  assert.equal(previewUrl(keys(ready, 'ring', 'call')), null);
  const back = keys(ready, '#', 'flip', 'ok', 'flip', 'ring', 'call', 'end');
  assert.equal(previewUrl(back), previewUrl(ready));
  assert.deepEqual(back.browser.bookmarks, saved);
  const hostile = { ...ready.browser, url: saved[1] };
  assert.equal(previewUrl({ ...ready, browser: hostile }), null);
  const exited = keys(back, 'end');
  assert.equal(webTool(exited), undefined);
  assert.deepEqual(exited.browser, browser.initial(saved));
  const browserPage = keys(tool('Browser', saved), 'down', 'ok');
  assert.equal(previewUrl(browserPage), saved[0]);
  assert.equal(webTool(browserPage), undefined);
  assert.deepEqual(keys(browserPage, '#').browser.bookmarks, [saved[1]]);
});
