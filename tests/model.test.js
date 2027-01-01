const { test } = require('node:test');
const assert = require('node:assert/strict');
const { initial, send, themes, elapsedMs, items, webTool } = require('../simulator/model.js');
const press = (...keys) => keys.reduce(send, initial());
const browser = require('../simulator/browser.js');

test('Minimal is monochrome with no animated wallpaper', () => {
  assert.deepEqual(themes.map(t => t.name), ['Matrix', 'One Bit', 'Minimal']);
  const theme = themes[2];
  assert.equal(theme.rain, false);
  for (const k of ['bg', 'accent', 'ink', 'muted', 'alert']) {
    const rgb = theme[k].slice(1).match(/../g);
    assert.equal(new Set(rgb).size, 1);
  }
});

test('ordinary search, explicit HTTPS and Wikipedia use separate destinations', () => {
  assert.equal(browser.destination('example.org/docs'), 'https://example.org/docs');
  assert.equal(browser.destination('a b'), 'https://duckduckgo.com/?q=a+b');
  const wiki = press('ok', 'down', 'down', 'down', 'down', 'ok', 'down');
  assert.equal(wiki.browser.view, 'edit');
  assert.equal(browser.destination('nokia 2720', webTool(wiki)),
    'https://en.wikipedia.org/w/index.php?search=nokia+2720');
});

test('multi-tap entry, commit, delete, case and digit mode work from a keypad', () => {
  const keys = ['ok','2','2','right','2','left','#','2','#','7','*','ok'];
  const s = keys.reduce((b,k,i) => browser.press(b,k,i*100), browser.initial());
  assert.equal(s.text, 'bA7.');
  assert.equal(s.view, 'preview');
  const start = browser.press(browser.initial(), 'ok', 0);
  assert.equal(browser.press(browser.press(start,'3',5),'3',900).text, 'dd');
});

test('invalid schemes and embedded credentials cannot become web shortcuts', () => {
  for (const url of ['javascript:alert(1)', 'file:///etc/passwd', 'http://example.org', 'https://user:pass@example.com/']) {
    assert.equal(browser.destination(url), null);
    assert.deepEqual(browser.initial([url]).bookmarks, []);
  }
});

test('lid and call events preserve the browser editor without submitting', () => {
  const s = press('ok','up','up','up','ok','ok','2','flip','sleep','ring','flip','call','end');
  assert.equal(s.screen, 'Browser');
  assert.equal(s.browser.text, 'a');
  assert.equal(s.browser.view, 'edit');
  assert.equal(s.browser.url, null);
});

test('boot with Matrix, switch themes by keypad and restore Home', () => {
  assert.equal(themes[initial().theme].name, 'Matrix');
  const s = press('up', 'up', 'ok');
  assert.equal(s.theme, themes.length - 1);
  assert.equal(s.screen, 'Home');
});

test('ring while closed, wake cover, mute, answer, hang up, return to selection', () => {
  const s = press('ok','down','flip','sleep','ring','vol-');
  assert.equal(s.muted, true);
  assert.equal(send(s, 'call').call, 'Incoming call');
  const active = send(send(s, 'flip'), 'call');
  assert.equal(active.call, 'In call');
  const done = send(active, 'end');
  assert.equal(done.screen, 'Tools');
  assert.equal(done.focus, 1);
  assert.match(done.recent[0], /^Ended/);
});

test('cover sleeps, ignores keypad and wakes on the side button', () => {
  const s = press('flip','sleep','1','ok');
  assert.equal(s.digits, '');
  assert.equal(s.cover, false);
  assert.equal(send(s, 'vol+').cover, true);
});

test('an interruption preserves an unfinished number', () => {
  const s = press('1','2','3','back','ring','end');
  assert.equal(s.digits, '12');
  assert.equal(s.screen, 'Dial');
  assert.equal(send(s, 'call').caller, '12');
});

test('a second ring cannot replace an active call', () => {
  const s = press('right','down','call','ring');
  assert.equal(s.caller, 'Jamie Chen');
  assert.equal(s.call, 'In call');
});

test('softkey labels agree with dial, answer and end operations', () => {
  assert.equal(press('1','2','leftSoft').caller, '12');
  assert.equal(press('ring','leftSoft').call, 'In call');
  assert.equal(press('ring','rightSoft').call, null);
});

test('Tools opens with the left softkey, OK or Down and remembers the selection', () => {
  for (const key of ['leftSoft', 'ok', 'down']) {
    const s = press(key, 'down', 'ok', 'back');
    assert.equal(s.screen, 'Tools');
    assert.equal(items(s)[s.focus], 'Messages');
  }
  assert.equal(press('rightSoft', 'back').screen, 'Home');
});

test('right softkey opens Camera, right direction opens Contacts', () => {
  assert.equal(press('rightSoft').screen, 'Camera');
  assert.equal(press('rightSoft', 'ok').photo, true);
  assert.equal(press('rightSoft', 'ok', 'rightSoft').screen, 'Home');
  assert.equal(press('right').screen, 'Contacts');
});

test('stopwatch keeps time across lid and call events, pauses and resets', () => {
  let s = press('leftSoft', 'ok');
  assert.equal(s.screen, 'Stopwatch');
  s = send(s, 'leftSoft', 100);
  for (const key of ['flip','sleep','ring','flip','call','end','#']) s = send(s, key, 200);
  assert.equal(elapsedMs(s, 5100), 5000);
  s = send(s, 'ok', 6100);
  assert.equal(elapsedMs(s, 8100), 6000);
  s = send(s, 'ok', 9000);
  s = send(s, 'leftSoft', 10000);
  assert.equal(elapsedMs(s, 11000), 7000);
  assert.equal(send(s, '#').elapsed, 0);
});

test('web tools share navigation, yield to calls and restore focus', () => {
  const list = press('ok');
  const index = items(list).indexOf('Wikipedia');
  assert.ok(index >= 0);
  const site = send({ ...list, focus: index }, 'ok');
  assert.equal(webTool(site).url, 'https://www.wikipedia.org/');
  const restored = ['ring','call','end','back'].reduce(send, site);
  assert.equal(restored.screen, 'Tools');
  assert.equal(restored.focus, index);
});
