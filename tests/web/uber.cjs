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

  // The code for the map is never fetched, and the page gets small parts in its place at once.
  const ride = await browser.newPage({ reducedMotion: 'no-preference', viewport: { width: 240, height: 292 } });
  const fetched = [];
  await ride.clock.install();
  await ride.addInitScript(() => Object.defineProperty(Document.prototype, 'hidden', { configurable: true, get: () => !!self.away }));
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
  for (const name of ['35305', '1133', '35306']) await load(`/web/client-${name}-0a1b.js`);
  await ride.clock.runFor(100);
  await ride.waitForFunction(() => self.came?.length === 3);
  assert.deepEqual(fetched.sort(), ['1133', '35306']);

  // Those parts, with a stand-in for Uber's React that draws once and keeps what it was given
  const drawn = await ride.evaluate(() => {
    const [[[number], parts]] = self.webpackChunkFusion;
    const React = {
      Component: class {}, Fragment: 'fragment', Children: { map: (all, draw) => [all].flat().map(draw) },
      createElement: (type, props, ...children) => ({ type, props: { ...props, ...children.length && { children } } }),
      cloneElement: (one, props) => ({ type: one.type, props: { ...one.props, ...props } }),
      useRef: () => ({}), useState: () => [[240, 160], () => {}], useLayoutEffect() {},
    };
    const need = Object.assign(name => name === '__fusion__95b4ba69e5' ? React : null, { d: (to, from) => { for (const name in from) Object.defineProperty(to, name, { get: from[name] }); } });
    const part = id => { const module = { exports: {} }; parts[id](module, module.exports, need); return module.exports; };
    const flat = one => one == null || typeof one !== 'object' ? [] : Array.isArray(one) ? one.flatMap(flat) :
      typeof one.type === 'function' && !one.type.prototype?.render ? flat(one.type(one.props)) : [one, ...flat(one.props.children)];
    // From the station to the airport
    const [from, to] = [[-2.2369, 53.4810], [-2.2728, 53.3650]], { Dy: Mark, uA: Marks } = part(69847), { A: Line } = part(10770);
    const view = part(77808).A({ bounds: [[to[0], to[1]], [from[0], from[1]]], width: 240, height: 160 });
    const mark = coordinates => React.createElement(Mark, { coordinates });
    const way = new Line({ id: 'way', data: [{ path: [from, to] }] }).clone({ type: 'Polyline' });
    const all = flat(React.createElement(part(81502).A, { initialViewState: view, layers: [way, null].filter(Boolean) },
      ({ viewport }) => React.createElement(Marks, { viewport }, mark(from), mark(to), mark([0, 0]), mark([-10, 60]))));
    const line = part(19663);
    return {
      number, modules: Object.keys(parts).length, zoom: view.zoom,
      pictures: all.filter(({ type }) => type === 'img').map(({ props: { src, style } }) => [src, style.left, style.top, style.width]),
      way: all.find(({ type }) => type === 'polyline').props.points.split(' ').map(at => at.split(',').map(Number)),
      marks: all.map(({ props }) => /translate\((.*)px, (.*)px\)/.exec(props.style?.transform)).filter(Boolean).map(([, ...at]) => at.map(Number)),
      ground: all.find(({ props }) => props.className === 'openflip-ground').props.children.flat().map(({ type }) => type),
      source: all.find(({ type }) => type === 'small').props.children[0],
      metres: part(46045).A({ geometry: { coordinates: [from, to] } }),
      line: [line.decode('_p~iF~ps|U_ulLnnqC_mqNvxq`@'), line.encode([[38.5, -120.2], [40.7, -120.95], [43.252, -126.453]])],
    };
  });
  assert.equal(drawn.number, 35305);
  assert.equal(drawn.source, '© OpenStreetMap');
  // Both ends are on the map and not at its rim. The way goes from one to the other, and a place elsewhere isn't drawn.
  assert.equal(drawn.marks.length, 2);
  assert.deepEqual(drawn.way, drawn.marks);
  for (const [x, y] of drawn.marks) assert.ok(x >= 25 && x <= 215 && y >= 29 && y <= 147, `${x} ${y}`);
  assert.ok(Math.abs(drawn.marks[0][1] - drawn.marks[1][1]) > 50, 'as large as it fits, in whole steps');
  // OpenStreetMap's pictures cover all of it, each dot on one of the screen's
  const { pictures } = drawn, size = 256 / 0.75;
  assert.deepEqual(drawn.ground, pictures.map(() => 'img'));       // these are in greys, and nothing else is
  assert.ok(pictures.every(([src, , , width]) => /^https:\/\/tile\.openstreetmap\.org\/\d+\/\d+\/\d+\.png$/.test(src) && width === size));
  for (const [x, y] of [[0, 0], [239, 0], [0, 159], [239, 159]])
    assert.equal(pictures.filter(([, left, top]) => left <= x && x < left + size && top <= y && y < top + size).length, 1);
  // And they are the right ones: the station is in the picture that OpenStreetMap has for it.
  const level = +pictures[0][0].split('/')[3], turn = 53.4810 * Math.PI / 180;
  const spot = [(180 - 2.2369) / 360, (1 - Math.asinh(Math.tan(turn)) / Math.PI) / 2].map(part => part * 2 ** level);
  const [, left, top] = pictures.find(([src]) => src.endsWith(`/${level}/${spot.map(Math.floor).join('/')}.png`));
  const station = [left, top].map((edge, i) => edge + spot[i] % 1 * size);
  assert.ok(drawn.marks.some(at => at.every((n, i) => Math.abs(n - station[i]) < 1)), `${station} ${drawn.marks}`);
  assert.ok(Math.abs(drawn.metres - 13100) < 100, `${drawn.metres}`);
  assert.deepEqual(drawn.line, [[[38.5, -120.2], [40.7, -120.95], [43.252, -126.453]], '_p~iF~ps|U_ulLnnqC_mqNvxq`@']);

  // If the page wants what these parts don't have, it loads once more, with Uber's own code for the map. That lasts for
  // that file and that day.
  const parts = (file = '0a1b') => load(`/web/client-35305-${file}.js`).then(() => ride.clock.runFor(100));
  for (const [want, expected] of [
    [parts => { const known = { 1: () => 'one' }; parts[2]({ m: known }); return [known[1](), known.toString === Object.prototype.toString, known[99](1, {})]; }, ['one', true, undefined]],
    [(parts, need) => { const module = { exports: {} }; parts[1][10770](module, module.exports, need); return [module.exports.then, module.exports.B]; }, [undefined, undefined]],
    [(parts, need) => { const module = { exports: {} }; parts[1][77808](module, module.exports, need); try { module.exports.A({}); } catch { return 'thrown'; } }, 'thrown'],
  ]) {
    await ride.evaluate(() => localStorage.clear());
    await ride.goto('https://ride.test/go/product-selection');
    fetched.length = 0;
    await parts();
    assert.deepEqual(fetched, []);
    const again = ride.waitForEvent('load');
    const got = await ride.evaluate(`(${want})(self.webpackChunkFusion[0], Object.assign(() => ({ createElement() {}, Component: class {} }), { d: (to, from) => { for (const name in from) Object.defineProperty(to, name, { get: from[name] }); } }))`);
    assert.deepEqual(got, expected);
    await again;
    await parts('ffff');
    assert.deepEqual(fetched, []);
    await parts();
    assert.deepEqual(fetched, ['35305']);
  }
  await ride.evaluate(() => localStorage.setItem('openflip-map', localStorage.getItem('openflip-map').replace(/^\d+/, day => day - 1)));
  await parts();
  assert.deepEqual(fetched, ['35305']);

  // Uber's newer way to show a ride is on, whatever Uber says, and the rest stays. What can't be read stays as it was.
  const given = async text => {
    await ride.route('https://ride.test/go/map', route => route.fulfill(html(`<script type="application/json" id="__FUSION_PLUGIN_PARAMETERS__">${text}</script><script>read = document.getElementById('__FUSION_PLUGIN_PARAMETERS__').textContent</script>`)));
    await ride.goto('https://ride.test/go/map');
    return ride.evaluate(() => read);
  };
  const FOLLOW = 'web-plan.enable.map.improvements.m1';
  for (const before of ['{"parameters":{"a.b":{"value":1}}}', `{"parameters":{"a.b":{"value":1},"${FOLLOW}":{"value":false}}}`]) {
    const { parameters } = JSON.parse(await given(before.replaceAll('"', '\\u0022')));
    assert.deepEqual([parameters['a.b'].value, parameters[FOLLOW].value], [1, true]);
  }
  assert.equal(await given('{\\u0022other\\u0022:1}'), '{\\u0022other\\u0022:1}');

  // This screen isn't too narrow, as far as the page hears.
  assert.deepEqual(await ride.evaluate(() => [301, 300].map(n => matchMedia(`(max-width: ${n}px)`).matches)), [false, true]);
  // The car moves once for each answer, not 20 times a second.
  assert.equal(await ride.evaluate(() => matchMedia('(prefers-reduced-motion: reduce)').matches), true);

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

  // What the phone says about a ride comes from Uber's answers. Until the first one the page says nothing.
  let status = null, asked = 0;
  await ride.route('https://ride.test/go/graphql', route => (++asked, route.fulfill({ contentType: 'application/json', body: typeof status === 'string' ? status : JSON.stringify({ data: { status } }) })));
  await ride.goto('https://ride.test/go/on-trip');
  const said = () => ride.evaluate(() => document.documentElement.getAttribute('data-openflip-live'));
  const answer = (name = 'GetStatus') => ride.evaluate(name => new Promise(done => {
    const call = new XMLHttpRequest();
    call.onload = done;
    call.open('POST', '/go/graphql');
    call.send(JSON.stringify({ operationName: name, query: `query ${name}($a: Float!) { x }` }));
  }).then(() => {}), name);
  const says = async (clientStatus, trip) => { status = { clientStatus, trip: trip && { clientStatus, ...trip } }; await answer(); return said(); };
  const vehicle = { licensePlate: 'AB12 CDE', description: 'Toyota Prius', colorTranslatedName: 'Grey' };
  const ends = { waypoints: [{ type: 'Pickup', title: 'Piccadilly Gardens' }, { type: 'Dropoff', title: 'Shop' }, { type: 'Dropoff', title: 'Manchester\n Airport' }] };
  const driver = { name: 'Sam', status: 'Accepted' };
  status = { clientStatus: 'OnTrip', trip: { clientStatus: 'OnTrip' } };
  await answer('GetOther');
  status = { clientStatus: null };
  await answer();
  status = 'Too many requests';
  await answer();
  assert.equal(await said(), null);
  assert.equal(await says('Dispatching', { ...ends, driver: null, vehicle: null, eta: 3 }), 'search -1\nManchester Airport');
  assert.equal(await says('WaitingForPickup', { ...ends, driver, vehicle, eta: 4 }), 'coming 4\nAB12 CDE · Grey Toyota Prius');
  assert.equal(await says('WaitingForPickup', { ...ends, driver, vehicle: { ...vehicle, description: 'grey Toyota' }, eta: null }), 'coming -1\nAB12 CDE · grey Toyota');
  assert.equal(await says('WaitingForPickup', { ...ends, driver: { ...driver, status: 'Arrived' }, vehicle, eta: 1 }), 'here -1\nAB12 CDE · Grey Toyota Prius');
  assert.equal(await says('ArrivingAtPickup', { ...ends, driver, vehicle, eta: 1 }), 'coming 1\nAB12 CDE · Grey Toyota Prius');
  assert.equal(await says('ArrivingAtPickup', { ...ends, driver: { ...driver, status: 'Arrived' }, vehicle, eta: 1 }), 'here -1\nAB12 CDE · Grey Toyota Prius');
  assert.equal(await says('OnTrip', { ...ends, driver: { ...driver, status: 'Arrived' }, vehicle, etaToDestination: 1490 }), 'riding 25\nManchester Airport');
  assert.equal(await says('OnTrip', { waypoints: [{ type: 'Dropoff', title: 'é'.repeat(60) }] }), 'riding -1\n' + 'é'.repeat(39));

  // Out of sight Uber asks no more by itself. During a ride it may look for a moment after 15 seconds.
  await ride.evaluate(() => {
    self.seen = [];
    addEventListener('visibilitychange', () => seen.push([document.hidden, document.visibilityState]));
    self.away = true;
  });
  const looks = () => ride.evaluate(() => seen.splice(0).map(([hidden]) => !hidden));
  await ride.clock.runFor(14000);
  assert.deepEqual(await looks(), []);
  await ride.clock.runFor(3000);
  assert.deepEqual(await looks(), [true]);
  assert.equal(await ride.evaluate(() => document.visibilityState), 'visible');
  await answer();
  await ride.clock.runFor(1000);
  assert.deepEqual(await looks(), [false]);
  await ride.clock.runFor(12000);
  await ride.evaluate(() => { self.away = false; });
  await ride.clock.runFor(30000);
  assert.deepEqual(await looks(), []);
  // Once the ride is over the page says so, and sleeps.
  assert.equal(await says('Looking', null), '');
  await ride.evaluate(() => { self.away = true; });
  await ride.clock.runFor(60000);
  assert.deepEqual(await looks(), []);

  // A ride's page has a layout of its own, the others don't.
  const layout = () => ride.evaluate(() => document.documentElement.hasAttribute('data-openflip-ride'));
  for (const [where, is] of [['on-trip', true], ['dispatching', true], ['trips', false]]) {
    await ride.evaluate(where => history.pushState(null, '', `/go/${where}`), where);
    await ride.clock.runFor(600);
    assert.equal(await layout(), is, where);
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
