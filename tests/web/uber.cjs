// What native/web/sites does to Uber's pages, and how native/web/ahead.js goes on inside one. The
// pages here are small ones of the same build. Needs Playwright. Chromium stands in for WebKit.
const assert = require('node:assert/strict');
const { readFileSync } = require('node:fs');
const path = require('node:path');
const { chromium } = require('playwright');

const file = name => readFileSync(path.join(__dirname, '../../native/web', name), 'utf8');
const html = body => ({ contentType: 'text/html', body: `<!DOCTYPE html><meta charset=utf-8><body>${body}` });

(async () => {
  const browser = await chromium.launch();

  // The code for the map is never fetched. Once the other parts are there, the page gets a map that draws nothing.
  // Only without them it loads after all, as it would without the script.
  const ride = await browser.newPage({ reducedMotion: 'reduce', viewport: { width: 240, height: 292 } });
  const fetched = [];
  await ride.clock.install();
  await ride.addInitScript(file('sites/m.uber.com.js'));
  const rides = (...chosen) => chosen.map((on, i) => `<li data-testid="product_selector.list_item" aria-selected=${on}><b>Ride ${i}</b></li>`).join('');
  const list = body => `<ul>${body}</ul><button data-testid=request_trip_button>Request</button>
    <script>hits = []; addEventListener('click', e => hits.push(e.target.textContent))</script>`;
  await ride.route('https://ride.test/**', route => route.request().url().endsWith('.js')
    ? (fetched.push(/\d+/.exec(route.request().url())[0]), route.fulfill({ contentType: 'text/javascript', body: '' }))
    : route.fulfill(html(list(rides(true, false)))));
  await ride.goto('https://ride.test/go/product-selection?drop%5B0%5D=1');
  const load = name => ride.evaluate(name => {
    const script = document.createElement('script');
    script.onload = () => (self.came ??= []).push(name);
    script.src = name;
    document.head.append(script);
  }, name);
  const came = () => ride.evaluate(() => self.came ?? []);
  await load('/web/client-35305-0a1b.js');
  await load('/web/client-1133-0a1b.js');
  await ride.waitForFunction(() => self.came?.length);
  assert.deepEqual([await came(), fetched], [['/web/client-1133-0a1b.js'], ['1133']]);
  await ride.evaluate(() => { self.webpackChunkFusion = [[[1], { __fusion__b3eb5b5ee2: 0 }]]; });
  await ride.clock.runFor(100);
  assert.deepEqual([(await came()).length, fetched.length], [2, 1]);
  assert.equal(await ride.evaluate(() => {
    const exports = {}, [[file], parts] = self.webpackChunkFusion.at(-1);
    parts.__fusion__b3eb5b5ee2(null, exports, { d: (to, from) => { to.default = from.default(); } });
    return file + String(exports.default());
  }), '35305null');
  await ride.goto('https://ride.test/go/trips');
  await load('/web/client-35305-0a1b.js');
  await ride.clock.runFor(11000);
  await ride.waitForFunction(() => self.came?.length);
  assert.deepEqual(fetched, ['1133', '35305']);
  // This screen isn't too narrow, as far as the page hears.
  assert.deepEqual(await ride.evaluate(() => [301, 300].map(n => matchMedia(`(max-width: ${n}px)`).matches)), [false, true]);

  // OK on a ride leads to the button that asks for it. A second OK at once asks for nothing, and one on the ride that
  // is chosen already doesn't open its details.
  await ride.goto('https://ride.test/go/product-selection?drop%5B0%5D=1');
  const next = () => ride.evaluate(() => { const e = document.querySelector('[data-keypad-next]'); e?.removeAttribute('data-keypad-next'); return e?.textContent ?? null; });
  const hits = () => ride.evaluate(() => hits.splice(0));
  await ride.clock.runFor(600);
  assert.equal(await next(), 'Ride 0');               // where the highlight begins
  await ride.clock.runFor(600);
  assert.equal(await next(), null);
  await ride.click('text=Ride 1');
  await ride.click('button');
  assert.deepEqual([await next(), await hits()], ['Request', ['Ride 1']]);
  await ride.clock.runFor(1000);
  await ride.click('button');
  await ride.click('text=Ride 0');
  assert.deepEqual([await next(), await hits()], ['Request', ['Request']]);

  // A page without rides says so: at once in Uber's words, or after a while in none. With rides it takes that back.
  const lacks = () => ride.evaluate(() => document.documentElement.getAttribute('data-openflip-empty'));
  const show = body => ride.evaluate(body => { document.querySelector('ul').innerHTML = body; }, body);
  await show('');
  await ride.clock.runFor(29000);
  assert.equal(await lacks(), null);
  await ride.clock.runFor(2000);
  assert.equal(await lacks(), '');
  await show('<p data-testid="product_selector.error.title">None</p><p>Try later</p>');
  await ride.clock.runFor(600);
  assert.equal(await lacks(), 'None\nTry later');
  await show(rides(true));
  await ride.clock.runFor(600);
  assert.equal(await lacks(), null);

  // Whether anybody is signed in, in the words that Uber's pages bring along. Without them nothing is said.
  const account = () => ride.evaluate(() => document.documentElement.dataset.openflipAccount);
  assert.equal(await account(), undefined);
  for (const [said, is] of [['\\u0022isLoggedIn\\u0022:false,\\u0022a\\u0022:1', 'out'], ['"isLoggedIn":true', 'in']]) {
    await ride.route('https://ride.test/go/home', route => route.fulfill(html(`<script type="application/json">{${said}}</script>`)));
    await ride.goto('https://ride.test/go/home');
    assert.equal(await account(), is);
  }

  // Going on inside a page: true once the old one has gone, and false where nothing happens.
  const on = await browser.newPage({ reducedMotion: 'reduce' });
  await on.route('https://on.test/**', route => route.fulfill(html('<main><div><p>Home</p><p>Places</p></div></main>')));
  const go = (how, to) => on.evaluate(([code, how, to]) => new Function('how', 'to', code)(how, to), [file('ahead.js'), how, to]);
  await on.goto('https://on.test/go/home');
  assert.equal(await go('pushState', '/go/rides?to=1'), false);
  await on.evaluate(() => addEventListener('popstate', () => setTimeout(() => {
    document.querySelector('main div').innerHTML = `<p>${location.pathname + location.search}</p>`;
  }, 50)));
  assert.equal(await go('replaceState', '/go/rides?to=2'), true);
  assert.equal(await on.innerText('main'), '/go/rides?to=2');

  await browser.close();
  console.log('OPENFLIP_WEB_UBER_OK');
})().catch(error => { console.error(error); process.exit(1); });
