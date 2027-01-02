// What native/web/sites/www.openstreetmap.org.js does in Maps. The page here is a small one with the same button,
// which starts, follows and stops as the site's own does. Needs Playwright. Chromium stands in for WebKit.
const assert = require('node:assert/strict');
const { readFileSync } = require('node:fs');
const path = require('node:path');
const { chromium } = require('playwright');

const script = readFileSync(path.join(__dirname, '../../native/web/sites/www.openstreetmap.org.js'), 'utf8');
const site = late => `<!DOCTYPE html><meta charset=utf-8><body><div id=map style="height:200px">Map</div><script>
  L = { Map: function () {} };
  L.Map.prototype.fitBounds = (place, options) => went.push([place, options.maxZoom]);
  went = [];
  map = new L.Map();
  setTimeout(() => {
    const control = document.body.appendChild(document.createElement('div'));
    control.className = 'control-locate';
    control.innerHTML = '<a>Show my location</a>';
    let watch = 0;
    control.firstChild.addEventListener('click', () => {
      if (watch) return navigator.geolocation.clearWatch(watch), watch = 0, control.className = 'control-locate';
      control.className += ' requesting';
      watch = navigator.geolocation.watchPosition(p => {
        control.className = 'control-locate active';
        map.fitBounds(p.coords.latitude, { maxZoom: Infinity });
      });
    });
  }, ${late});
</script>`;

(async () => {
  const browser = await chromium.launch();
  const open = async (address, late = 0) => {
    const page = await browser.newPage();
    await page.clock.install();
    // One place for all who ask, told once to each and again when it changes.
    await page.addInitScript(() => {
      const watches = new Map();
      let place, last = 0;
      const tell = (id, hear) => setTimeout(() => place && watches.has(id) && hear({ coords: { latitude: place } }));
      self.move = to => { place = to; watches.forEach((hear, id) => tell(id, hear)); };
      self.asks = () => watches.size;
      Object.defineProperty(navigator, 'geolocation', { value: {
        watchPosition: hear => (watches.set(++last, hear), tell(last, hear), last),
        clearWatch: id => watches.delete(id),
      } });
    });
    await page.addInitScript(script);
    await page.route('https://maps.test/**', route => route.fulfill({ contentType: 'text/html', body: site(late) }));
    await page.goto('https://maps.test' + address);
    page.went = () => page.evaluate(() => went.splice(0));
    page.place = async to => { await page.evaluate(to => move(to), to); await page.clock.runFor(1000); };
    return page;
  };

  // Nobody presses anything. The map goes there as soon as the phone knows, near enough to read the streets, and
  // nobody else asks for the place any more.
  let page = await open('/');
  await page.clock.runFor(5000);
  assert.deepEqual(await page.went(), []);
  await page.place(51);
  assert.deepEqual([await page.went(), await page.evaluate(() => asks())], [[[51, 17]], 1]);
  await page.place(52);
  assert.deepEqual(await page.went(), [[52, 17]]);
  // A press leads back to the phone, and never ends it.
  await page.locator('.control-locate a').click();
  await page.clock.runFor(1000);
  assert.deepEqual([await page.went(), await page.evaluate(() => asks())], [[[52, 17]], 1]);
  // Opened again after a while it begins again, but not after a short look at something else.
  const away = async time => {
    for (const hidden of [true, false]) {
      await page.evaluate(hidden => {
        Object.defineProperty(document, 'hidden', { configurable: true, value: hidden });
        document.dispatchEvent(new Event('visibilitychange'));
      }, hidden);
      await page.clock.runFor(hidden ? time : 1000);
    }
    return page.went();
  };
  assert.deepEqual([await away(5000), await away(90000)], [[], [[52, 17]]]);
  await page.close();

  // The button may come after the place.
  page = await open('/', 3000);
  await page.place(51);
  assert.deepEqual(await page.went(), []);
  await page.clock.runFor(3000);
  assert.deepEqual(await page.went(), [[51, 17]]);
  await page.close();

  // Whoever moved the map first keeps it. The button is still there for them.
  page = await open('/');
  await page.locator('#map').click();
  await page.place(51);
  assert.deepEqual(await page.went(), []);
  await page.locator('.control-locate a').click();
  await page.clock.runFor(1000);
  assert.deepEqual(await page.went(), [[51, 17]]);
  await page.close();

  // A map of another place stays there.
  for (const address of ['/?mlat=40&mlon=3#map=16/40/3', '/directions?to=40,3']) {
    page = await open(address);
    await page.place(51);
    assert.deepEqual(await page.went(), [], address);
    await page.close();
  }
  await browser.close();
  console.log('OPENFLIP_WEB_MAPS_OK');
})().catch(error => { console.error(error); process.exit(1); });
