// What native/web/sites does to Uber's pages, and how native/web/ahead.js goes on inside one. The
// pages here are small ones of the same build. Needs Playwright. Chromium stands in for WebKit.
const assert = require('node:assert/strict');
const { readFileSync } = require('node:fs');
const path = require('node:path');
const { chromium } = require('playwright');

const file = name => readFileSync(path.join(__dirname, '../../native/web', name), 'utf8');
const html = body => ({ contentType: 'text/html', body: `<!DOCTYPE html><meta charset=utf-8><body>${body}` });

const store = id => ({ storeUuid: id, title: { text: id }, actionUrl: `/store/${id}`, image: { items: [{ url: '/big', width: 550 }, { url: '/small', width: 240 }] } });
const place = id => ({ type: 'REGULAR_STORE', uuid: id, store: store(id) });
const row = (...ids) => ({ type: 'REGULAR_CAROUSEL', carousel: { stores: ids.map(store) } });
const many = (from, to) => Array.from({ length: to - from }, (_, i) => place(`s${from + i}`));
const answer = (items, meta) => ({ status: 'success', data: { currency: 'GBP', feedItems: items, meta } });
const feeds = {
  '/feed': answer([{ type: 'ANNOUNCEMENT' }, row('near', 's3'), row('advert'), { type: 'NOTICE' }, ...many(0, 45)], { offset: 47, hasMore: true }),
  47: answer(many(45, 50), { offset: 52, hasMore: false }),
  '/other': answer([{ type: 'NOTICE' }], { offset: 1, hasMore: false })
};

(async () => {
  const browser = await chromium.launch();

  // Food: one list, 20 at a time, and the server is asked only once that has run out.
  const food = await browser.newPage();
  const asked = [];
  await food.clock.install();
  await food.addInitScript(file('sites/www.ubereats.com.js'));
  await food.route('https://eats.test/**', route => {
    const url = new URL(route.request().url());
    if (!url.pathname.endsWith('/getFeedV1')) return route.fulfill(html('<main></main>'));
    const body = route.request().postDataJSON();
    asked.push(body.pageInfo?.offset || 'first');
    return route.fulfill({ json: feeds[body.pageInfo?.offset || body.page] });
  });
  await food.goto('https://eats.test/feed');
  const first = page => food.evaluate(async page => (await (await fetch('/_p/api/getFeedV1?localeCode=en', { method: 'POST', body: JSON.stringify({ page }) })).json()).data, page);
  const more = offset => food.evaluate(offset => new Promise(done => {
    const request = new XMLHttpRequest();
    request.open('POST', '/_p/api/getFeedV1');
    request.onreadystatechange = () => { if (request.readyState === 4) done(JSON.parse(request.status === 200 && request.responseText).data); };
    request.send(JSON.stringify({ pageInfo: { offset, pageSize: 80 } }));
  }), offset);
  const ids = data => data.feedItems.map(item => item.store?.storeUuid || item.type);
  let data = await first('/feed');
  assert.deepEqual(ids(data), ['near', 's3', 'NOTICE', 's0', 's1', 's2', ...many(4, 18).map(item => item.uuid)]);
  assert.ok(data.feedItems.every(item => item.type === 'NOTICE' || item.type === 'MINI_STORE' && item.store.image.items.length === 1 && item.store.image.items[0].width === 240));
  assert.deepEqual([data.meta, data.currency], [{ offset: 47, hasMore: true }, 'GBP']);
  data = await more(47);
  assert.deepEqual([ids(data)[0], ids(data).length, data.meta.hasMore], ['s18', 20, true]);
  data = await more(47);
  assert.deepEqual([ids(data)[0], ids(data).length, data.meta], ['s38', 7, { offset: 47, hasMore: true }]);
  assert.deepEqual(asked, ['first']);
  data = await more(47);
  assert.deepEqual([ids(data), data.feedItems[0].type, data.meta], [many(45, 50).map(item => item.uuid), 'MINI_STORE', { offset: 52, hasMore: false }]);
  assert.deepEqual(asked, ['first', 47]);
  // An answer without places is as it came.
  assert.deepEqual(await first('/other'), feeds['/other'].data);
  assert.equal(await food.evaluate(() => document.createElement('img').loading), 'lazy');
  // A page that shows nothing of the list gets its answers as they come.
  await first('/feed');
  await Promise.all([food.waitForEvent('load'), food.clock.fastForward(6000)]);
  assert.equal((await first('/feed')).feedItems.length, feeds['/feed'].data.feedItems.length);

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
