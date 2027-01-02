// What native/web/sites does to the pages of Southern's ticket site. The pages here are small ones with the names that
// its own have. Needs Playwright. Chromium stands in for WebKit.
const assert = require('node:assert/strict');
const { readFileSync } = require('node:fs');
const path = require('node:path');
const { chromium } = require('playwright');

const file = name => readFileSync(path.join(__dirname, '../../native/web', name), 'utf8'), site = 'sites/ticket.southernrailway.com';
const shared = file(site + '.css'), style = shared + file(site + '.tool.css'), script = file(site + '.js'), focus = file('focus.js');
const LIST = '/journeys-list/YRK/LDS/2027-01-12T09%3A05//1//';
const station = (time, code) => `<div class=service-summary__station><time>${time}</time><div><span style="display:none">Name</span>${code}</div></div>`;
const train = (n, price, tag = '') => `<li><div class="service-list__card service-fare" style="padding:20px"><div class=service-list__card--primary>
  <div class="service-summary sr-container"><h4 style="display:none">Words</h4><div class=service-summary__header><div class=service-summary__stations>${station(`09:0${n}`, 'YRK')}${station(`09:4${n}`, 'LDS')}</div></div>
  <div class=service-summary__journey><span>On time</span><span>32m</span><span class=service-summary__journey-changes>Direct</span></div></div>
  <div class=service-fare__journey-more-info><button id=info${n}>Journey info and seating</button></div></div>
  <div class=service-list__card--secondary><div class=sr-container><h5>Featured fare</h5><div class=service-fare__fare>${tag}<div class=service-fare__fare-details><div class=service-fare__fare-meta>
  <span class=service-fare__fare-name>Advance Single</span><button class=fare-item__more-info>More info</button></div><button class="action-btn btn-continue" id=train${n} style="min-height:60px"><span>${price}</span></button></div>
  <div class=service-fare__fare-post><button class=service-fare__other-fares id=other${n}>Other fares available</button></div></div></div></div></div></li>`;
const basket = words => `<header class=header style="height:60px;border:1px solid"><nav class=header__nav><ul class=nav-list><li class="nav-list__item nav-list__item--basket"><button class="navlink__basket btn" aria-label="${words}"><i>1</i></button></li></ul></nav></header>`;
const EMPTY = 'Basket is empty', FULL = '1 journey in basket totalling £6.90. Open basket.';
const page_of = (words, body) => `<div class=brand-southern><div class=banner--message id=news style="height:150px">Engineering work</div><div class=fixed-container>${basket(words)}<section id=route__content>${body}</section></div></div>`;
const trains = `<div class=service-list__body><div class=service-list__results><div class=service-list__results-children><div class=service-list__nav style="height:90px"><div class=service-list__add-return><button id=return>Add return</button></div></div>
  <div class=service-list__addons id=bus style="height:120px">PlusBus</div><ul class=service-list-v2__services style="list-style:none;padding:0">${[train(1, '£6.90'), train(2, '£6.90'), train(3, '£6.70'), train(4, '£5.10', '<span class="info-tag info-tag--cheapest">Cheapest</span>')].join('')}</ul></div></div></div>`;
const delivery = `<div class=delivery-container><div class=main-column><div class=delivery-service__header><h1>Select a delivery option</h1></div><fieldset>${['Download eTicket', 'Collect ticket from station'].map(s => `<div class=fulfilment-option style="min-height:190px"><div class=delivery-radio><label>${s}</label></div></div>`).join('')}</fieldset></div>
  <div class=mobile-fixed-bottom><div class=action-btn-fixed-bottom><div><button class=action-btn>Continue</button></div></div></div></div>`;
// Like the real one, this chooses the card again once it has loaded.
const payment = `<div class=payment-wrapper id=otrl-payment><div class=payment-container><div class=payment-container__main-row><div class=main-column><h1 class=payment__header>Choose your payment method</h1>
  <div id=paypal-container role=button tabindex=0 class="payment__selector payment__selector--paypal" style="height:60px"><div class=payment__selector__paypal-wrapper><span class=payment__selector__radio-icon style="position:absolute;width:20px;height:20px">o</span><div class=payment__selector__logo style="height:32px">PayPal</div></div></div>
  <div class=card-details><div class=card-selector id=card role=button tabindex=0><h2 class=card-selector__title>Pay by card</h2></div><input class=form-control type=email></div></div>
  <div class=side-column style="display:none">York to Leeds £6.90</div></div><div class="payment__google-pay-button">GPay</div><div class=payment-order__controls--mobile><button class=action-btn id=pay>Pay £6.90</button></div></div></div>
  <script>{ const paypal = document.getElementById('paypal-container'), choose = on => { paypal.classList.toggle('payment__selector--selected', on); window.chosen = on ? 'paypal' : 'card'; }; choose(false);
  paypal.onclick = () => choose(true); document.getElementById('card').onclick = () => choose(false); setTimeout(choose, 800, false); }</script>`;
const pages = { '/search': '<h1>Search</h1>', '/delivery': page_of(FULL, delivery), '/payment': page_of(FULL, payment), '/else': '<h1>Something new</h1><button>Go</button>' };

(async () => {
  const browser = await chromium.launch();
  const open = async (css, js, words = EMPTY) => {
    const page = await browser.newPage({ viewport: { width: 320, height: 389 } });
    page.setDefaultTimeout(5000);
    if (js) await page.addInitScript(js);
    await page.route('https://rail.test/**', route => {
      const at = new URL(route.request().url()).pathname;
      return route.fulfill({ contentType: 'text/html', body: `<!DOCTYPE html><meta charset=utf-8><style>*{box-sizing:border-box}body,ul{margin:0;padding:0}${css}</style><body>${pages[at] ?? page_of(words, trains)}` });
    });
    page.to = async where => { await page.goto('https://rail.test' + where); await page.evaluate(focus); await page.evaluate(() => document.body.append(' ')); };    // The real one goes on building, too.
    page.box = selector => page.locator(selector).boundingBox();
    page.at = () => page.evaluate(() => { const e = document.querySelector('[data-keypad]'); return e && (e.id || e.textContent.trim()); });
    page.step = async (x, y) => { await page.evaluate(([x, y]) => openflip.move(x, y), [x, y]); return page.at(); };
    return page;
  };
  const page = await open(style, script);

  // Four trains on the screen, and the highlight starts on the first price. A train is one step, with what else there
  // is about it beside the price. What the site puts before the trains comes after them.
  await page.to(LIST);
  await page.waitForFunction(() => document.querySelector('[data-keypad]')?.id === 'train1');
  assert.ok((await page.box('li:nth-child(4)')).y + 60 <= 389);
  assert.deepEqual([await page.step(0, 1), await page.step(-1, 0), await page.step(1, 0), await page.step(1, 0), await page.step(-1, 0)], ['train2', 'info2', 'train2', 'other2', 'train2']);
  assert.deepEqual([await page.step(0, 1), await page.step(0, 1)], ['train3', 'train4']);
  assert.ok((await page.box('#news')).y > (await page.box('#bus')).y && (await page.box('#bus')).y > (await page.box('#train4')).y);
  for (const gone of ['#return', '.header', 'h5', 'li:nth-child(1) .fare-item__more-info']) assert.equal(await page.isVisible(gone), false, gone);
  const colour = id => page.evaluate(id => getComputedStyle(document.getElementById(id)).backgroundColor, id);
  assert.notEqual(await colour('train4'), await colour('train3'));

  // A basket with something in it says so at the foot of the trains.
  const full = await open(style, script, FULL);
  await full.to(LIST);
  await full.waitForFunction(() => document.querySelector('[data-keypad]'));
  const bar = await full.box('.navlink__basket');
  assert.ok(bar.y + bar.height === 389 && bar.width === 320 && bar.height < 40, JSON.stringify(bar));

  // Back from the delivery leads to the site's own form, and from there to the trains again.
  await full.evaluate(html => { history.pushState(0, '', '/search'); history.pushState(0, '', '/delivery'); document.getElementById('route__content').innerHTML = html; }, delivery);
  await full.waitForTimeout(250);
  await full.evaluate(() => { addEventListener('popstate', () => document.getElementById('route__content').innerHTML = '<h1>Search</h1>'); history.back(); });
  await full.waitForURL('https://rail.test' + LIST);
  await full.to('/search');                 // Who opens the form on purpose stays there.
  await full.waitForTimeout(300);
  assert.equal(new URL(full.url()).pathname, '/search');

  // Both ways to get a ticket and the next step on one screen
  await page.to('/delivery');
  const last = await page.box('.fulfilment-option:last-child');
  assert.ok(last.y + last.height <= (await page.box('.action-btn')).y + 8, JSON.stringify(last));

  // PayPal is chosen, also after the page took it back. The price and the button to pay are in view.
  await page.to('/payment');
  await page.waitForFunction(() => chosen === 'paypal');
  await page.waitForFunction(() => chosen === 'card');
  await page.waitForFunction(() => chosen === 'paypal');
  assert.equal(await page.at(), 'paypal-container');
  const pay = await page.box('#pay'), price = await page.box('.side-column');
  assert.ok(pay.y + pay.height <= 389 && price.y < (await page.box('#paypal-container')).y && price.height > 0);
  assert.equal(await page.isVisible('.payment__google-pay-button'), false);
  // Whoever takes the card keeps it.
  await page.click('#card');
  await page.waitForTimeout(1200);
  assert.equal(await page.evaluate(() => chosen), 'card');

  // Browser has the style without the script and without what the phone's own form replaces.
  const browsing = await open(shared);
  await browsing.to(LIST);
  assert.equal(await browsing.isVisible('#return'), true);
  assert.ok((await browsing.box('li:nth-child(4)')).y + 60 <= 389);

  // A page without any of it stays as it is.
  const plain = await open('', script);
  await plain.to('/else');
  await plain.click('button');
  assert.equal(await plain.evaluate(() => [...document.body.children].filter(e => /H1|BUTTON/.test(e.tagName)).map(e => e.outerHTML.replace(/ data-keypad[^ >]*/g, '')).join('')), pages['/else']);

  await browser.close();
  console.log('OPENFLIP_WEB_TRAINS_OK');
})().catch(error => { console.error(error); process.exit(1); });
