// Run the bundled page's handlers without a browser, network or service APIs.
const { test } = require('node:test');
const assert = require('node:assert/strict');
const { readFileSync } = require('node:fs');
const vm = require('node:vm');
const { destination } = require('../simulator/browser.js');

function startPage() {
  const html = readFileSync(require.resolve('../native/web/browser-start.html'), 'utf8');
  const source = html.match(/<script nonce="[^"]+">([\s\S]+?)<\/script>/)[1];
  const visits = [], events = {}, attributes = new Map();
  const hint = { textContent: 'Search with DuckDuckGo' };
  const listen = (type, callback) => { events[type] = callback; };
  const field = {
    form: { addEventListener: listen }, addEventListener: listen,
    setAttribute: (key, value) => attributes.set(key, value),
    removeAttribute: key => attributes.delete(key)
  };
  let focus = 'entry';
  field.focus = () => { focus = 'entry'; };
  const quick = name => ({
    focus() { focus = name; },
    addEventListener(type, callback) { events[name+type] = callback; }
  });
  const controls = { entry: field, hint, wiki: quick('wiki'), video: quick('video') };
  const document = { querySelector: selector => controls[selector.slice(1)], addEventListener: listen };
  vm.runInNewContext(source, { document, URL, location: { assign: url => visits.push(url) } });
  const submit = value => {
    field.value = value;
    events.input();
    assert.equal(attributes.has('aria-invalid'), false);
    assert.equal(hint.textContent, 'Search with DuckDuckGo');
    let prevented = false;
    events.submit({ preventDefault: () => { prevented = true; } });
    assert.ok(prevented);
    if (!visits.length) {
      assert.equal(attributes.get('aria-invalid'), 'true');
      assert.match(hint.textContent, /HTTPS/);
    }
    return visits.splice(0);
  };
  submit.press = key => {
    if (key === 'Enter') events[focus+'click']();
    else events.keydown({key,target:controls[focus],preventDefault() {}});
    return [focus,visits.splice(0)];
  };
  return submit;
}

test('quick links wait for activation and support directional focus', () => {
  const {press} = startPage();
  assert.deepEqual(press('ArrowDown'), ['wiki',[]]);
  assert.deepEqual(press('ArrowRight'), ['video',[]]);
  assert.deepEqual(press('Enter'), ['video',['https://m.youtube.com/']]);
  assert.deepEqual(press('ArrowLeft'), ['wiki',[]]);
  assert.deepEqual(press('Enter'), ['wiki',['https://www.wikipedia.org/']]);
  assert.deepEqual(press('ArrowUp'), ['entry',[]]);
  assert.deepEqual(press('ArrowLeft'), ['entry',[]]);
});

test('Browser start accepts a bare host or full HTTPS address and encodes word searches', () => {
  const submit = startPage();
  for (const text of [' example.org/path ', 'https://example.org', 'HTTPS://Example.org/a?x=1#top'])
    assert.deepEqual(submit(text), [destination(text)]);
  assert.deepEqual(submit(' C++ & Linux '), ['https://html.duckduckgo.com/html/?q=C%2B%2B+%26+Linux']);
});

test('invalid addresses and credentials stay local, then editing clears the error', () => {
  const submit = startPage();
  for (const input of [
    '', '  ', 'javascript:alert(1)', 'file:///report', 'http://example.org/', '//example.org',
    'https://', 'https:///example.org', 'https://not a host/', 'https://a..b/', 'example.org\\path',
    'https://user:password@example.org/', 'https://@example.org/', 'name@example.org',
    'name:password@localhost', 'name@localhost', 'name%40localhost', 'name @ example.org'
  ]) {
    assert.deepEqual(submit(input), [], input);
    assert.equal(destination(input), null, input);
  }
  assert.deepEqual(submit('example.org'), ['https://example.org/']);
});
