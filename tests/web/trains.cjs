// What native/web/sites does to Trainline's pages. The pages here are small ones with the names that its own have.
// Needs Playwright. Chromium stands in for WebKit.
const assert = require('node:assert/strict');
const { readFileSync } = require('node:fs');
const path = require('node:path');
const { chromium } = require('playwright');

const file = name => readFileSync(path.join(__dirname, '../../native/web', name), 'utf8');
const shared = file('sites/www.thetrainline.com.css'), style = shared + file('sites/www.thetrainline.com.tool.css'), script = file('sites/www.thetrainline.com.js'), focus = file('focus.js');
const train = (n, from, to, tag = '') => `<li><button data-test="column-result-${n}" style="width:320px;height:180px"><div>${tag}<div data-test=changes-link>09:0${n}</div>
  <p data-test=platform>Plat. 1</p><p data-test=outbound-station-name>${from}</p><p data-test=inbound-station-name>${to}</p></div>
  <div data-test=mobile-price-ticket-container>£20</div><button data-test=resultEvents>2h, 0 changes</button></button></li>`;
const results = `<div data-test=mobile-container-wrapper><header style="height:60px">Basket</header>
  <div data-test=change-journey-header-container-wrapper><div data-test=mobile-header-wrapper><h1>Choose outbound</h1><button data-test=change-button>Edit search</button></div>
  <div><span>York</span><span><svg width=16 height=9></svg><span>Leeds</span></span></div></div></div><ul>LIST</ul>`;
const list = [train(1, 'York', 'Leeds'), train(2, 'Leeds', 'York'), train(3, 'York', 'Bradford Interchange'),
  train(4, 'York', 'Leeds', '<div data-test=availability-tag-LIMITED><div aria-label="Limited availability"><p>Limited availability</p></div></div>')].join('');
// HTML has no button in a button, but the page makes them with a script.
const build = `for (const row of document.querySelectorAll('li')) row.querySelector('[data-test^=column]').append(row.querySelector('[data-test=resultEvents]'), ...row.querySelectorAll(':scope > :not(:first-child)'));`;
const news = `<div role=dialog><h2 data-testid=price-prediction-modal-title>Prices</h2><button onclick="this.parentNode.remove()">Close</button></div>
  <div role=dialog id=other><h2>Your basket</h2><button onclick="this.parentNode.remove()">Close</button></div>`;
const foot = '<section data-test=trip-summary-with-cta-button style="position:sticky;bottom:0"><button data-test=cjs-button-continue>Continue</button></section>';
const options = `<div data-test=uk-ticket-options-container><main><div id=ticket-types-panel><div class=swiper><div class=swiper-wrapper style="display:flex">
  <div class=swiper-slide><div role=button id=one class="Card-module__selected"><div id=ticket-heading-container>Anytime</div><div><button data-test=more-info-button>Conditions</button></div></div></div>
  <div class=swiper-slide><div role=button id=two><div id=ticket-heading-container>Off-Peak</div><div><button data-test=more-info-button>Conditions</button></div></div></div>
  </div></div></div></main></div>${foot}`;
const extras = `<form id=travel-extras-form><div role=button data-testid=panel-layout><input type=radio name=a>Cover<section style="height:300px">What it covers</section></div>
  <div role=button data-testid=panel-layout><input type=radio name=a id=no data-testid=remove-insurance-button><label for=no>No</label><section>No refund</section></div></form>${foot}`;
const pages = { '/results': results.replace('LIST', list), '/options': options, '/extras': extras, '/else': '<h1>Something new</h1><button>Go</button>' };

(async () => {
  const browser = await chromium.launch();
  const page = await browser.newPage({ viewport: { width: 320, height: 389 } });
  page.setDefaultTimeout(5000);
  await page.addInitScript(script);
  await page.route('https://rail.test/**', route => route.fulfill({ contentType: 'text/html',
    body: `<!DOCTYPE html><meta charset=utf-8><style>body,ul{margin:0;padding:0}${style}</style><body>${pages[new URL(route.request().url()).pathname]}<script>${build}</script>` }));
  const open = async name => { await page.goto('https://rail.test/' + name); await page.evaluate(focus); };
  const box = selector => page.locator(selector).boundingBox();
  const stops = async () => {
    const found = [];
    for (let i = 0; i < 9; ++i) {
      await page.evaluate(() => openflip.move(0, 1));
      const at = await page.evaluate(() => { const e = document.querySelector('[data-keypad]'); return e && (e.dataset.test || e.id || e.textContent.trim()); });
      if (at === found.at(-1)) break;
      found.push(at);
    }
    return found;
  };

  // Each train is one step, and four of them fit on the screen with the title.
  await open('results');
  assert.deepEqual(await page.$$eval('[data-openflip-names]', rows => rows.map(row => row.dataset.test)), ['column-result-3']);
  assert.ok((await box('[data-test=column-result-4]')).y + 58 <= 389);
  assert.equal(await page.isVisible('header'), false);
  for (const gone of ['platform', 'outbound-station-name', 'availability-tag-LIMITED']) assert.equal(await page.isVisible(`[data-test=column-result-4] [data-test=${gone}]`), false, gone);
  assert.equal(await page.isVisible('[data-test=column-result-3] [data-test=inbound-station-name]'), true);
  assert.deepEqual(await stops(), ['change-button', 'column-result-1', 'column-result-2', 'column-result-3', 'column-result-4']);
  // The list is made anew for another day.
  await page.evaluate(([list, build]) => { document.querySelector('ul').innerHTML = list; eval(build); }, [list, build]);
  await page.waitForFunction(() => document.querySelectorAll('[data-test=resultEvents][aria-disabled=true]').length === 4);
  // Only the box that explains the site goes.
  await page.evaluate(news => document.body.insertAdjacentHTML('beforeend', news), news);
  await page.waitForFunction(() => document.querySelectorAll('[role=dialog]').length === 1);
  assert.equal(await page.isVisible('#other'), true);

  // Tickets below each other. With one chosen the next step is Continue, but not after a look at its conditions.
  await open('options');
  assert.deepEqual(await stops(), ['one', 'two', 'cjs-button-continue']);
  const [one, two] = [await box('#one'), await box('#two')];
  assert.ok(two.y >= one.y + one.height && two.x === one.x);
  assert.deepEqual([await page.isVisible('#one button'), await page.isVisible('#two button')], [true, false]);
  const next = () => page.waitForFunction(() => document.querySelector('[data-keypad]')?.textContent === 'Continue', null, { timeout: 2000 });
  await open('options');
  await page.click('#one button');
  await assert.rejects(page.waitForFunction(() => document.querySelector('[data-keypad]')?.textContent === 'Continue', null, { timeout: 300 }));
  await page.click('#two');
  await next();

  await open('extras');
  assert.equal((await stops()).length, 3);
  await open('extras');
  assert.equal(await page.isVisible('section:has-text("What it covers")'), false);
  await page.click('label');
  await next();

  // Browser has the style without the script, so there every train keeps its stations.
  const browsing = await browser.newPage({ viewport: { width: 320, height: 389 } });
  await browsing.setContent(`<style>body,ul{margin:0;padding:0}${shared}</style>${pages['/results']}<script>${build}</script>`);
  for (const end of ['outbound', 'inbound']) assert.equal(await browsing.isVisible(`[data-test=column-result-4] [data-test=${end}-station-name]`), true);
  assert.ok((await browsing.locator('[data-test=column-result-3]').boundingBox()).y + 76 <= 389);

  // A page without any of it stays as it is.
  const plain = await browser.newPage();
  await plain.addInitScript(script);
  await plain.route('https://rail.test/**', route => route.fulfill({ contentType: 'text/html', body: pages['/else'] }));
  await plain.goto('https://rail.test/else');
  await plain.click('button');
  assert.equal(await plain.evaluate(() => document.body.innerHTML.trim()), pages['/else']);

  await browser.close();
  console.log('OPENFLIP_WEB_TRAINLINE_OK');
})().catch(error => { console.error(error); process.exit(1); });
