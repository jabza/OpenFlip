const { test } = require('node:test');
const assert = require('node:assert/strict');
const { initial, send, items } = require('../simulator/model.js');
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
  for (const answer of ['call', 'leftSoft']) {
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

test('a domain-like Wikipedia query stays within the site search and Back returns to its row', () => {
  const editor = keys(tool('Wikipedia'), 'down');
  const query = 'example.org/path?a=b&c=d';
  const preview = send({ ...editor, browser: browser.type(editor.browser, query) }, 'ok');
  const url = new URL(preview.browser.url);
  assert.equal(url.origin, 'https://en.wikipedia.org');
  assert.equal(url.searchParams.get('search'), query);
  const list = keys(preview, 'back', 'rightSoft', 'back');
  assert.equal(list.screen, 'Tools');
  assert.equal(items(list)[list.focus], 'Wikipedia');
});
