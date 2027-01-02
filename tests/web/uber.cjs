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

  // Rides: no code for the map while a ride is chosen, and then the button that asks for it.
  const ride = await browser.newPage();
  await ride.addInitScript(file('sites/m.uber.com.js'));
  await ride.route('https://ride.test/**', route => route.request().url().endsWith('.js')
    ? route.fulfill({ contentType: 'text/javascript', body: 'window.ran = (window.ran || 0) + 1;' })
    : route.fulfill(html('<ul><li data-testid="product_selector.list_item"><b>UberX</b></li></ul><button data-testid=request_trip_button>Request</button>')));
  const load = name => ride.evaluate(name => new Promise(done => {
    const script = document.createElement('script');
    script.onload = () => done('load');
    script.onerror = () => done('error');
    script.src = name;
    document.head.append(script);
  }), name);
  await ride.goto('https://ride.test/go/product-selection?drop=1');
  assert.deepEqual([await load('/web/client-35305-0a1b.js'), await load('/web/client-1133-0a1b.js')], ['error', 'load']);
  await ride.click('b');
  assert.equal(await ride.getAttribute('button', 'data-keypad-next'), '');
  await ride.goto('https://ride.test/go/trips');
  assert.equal(await load('/web/client-35305-0a1b.js'), 'load');
  // Whether anybody is signed in, in the words that Uber's pages bring along. Without them nothing is said.
  const account = () => ride.evaluate(() => document.documentElement.dataset.openflipAccount);
  assert.equal(await account(), undefined);
  for (const [said, is] of [['\\u0022isLoggedIn\\u0022:false,\\u0022a\\u0022:1', 'out'], ['"isLoggedIn":true', 'in']]) {
    await ride.route('https://ride.test/go/home', route => route.fulfill(html(`<script type="application/json">{${said}}</script>`)));
    await ride.goto('https://ride.test/go/home');
    assert.equal(await account(), is);
  }

  // Going on inside a page: true once the old one has gone, and false where nothing happens.
  const on = await browser.newPage();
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
