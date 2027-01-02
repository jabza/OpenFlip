// Move the highlight of native/web/focus.js through small pages. Needs Playwright.
// Chromium stands in for WebKit here: the script only uses what both have.
const assert = require('node:assert/strict');
const { readFileSync } = require('node:fs');
const path = require('node:path');
const { chromium } = require('playwright');

const script = readFileSync(path.join(__dirname, '../../native/web/focus.js'), 'utf8');
const base = '<!doctype html><meta name=viewport content="width=device-width"><style>body{margin:0}' +
  'button,a,p{display:block;margin:0 0 10px;height:40px;width:200px}</style>';
const filler = '<p style="height:900px">Text</p>';

(async () => {
  const browser = await chromium.launch();
  const page = await browser.newPage({ viewport: { width: 320, height: 346 } });
  await page.addInitScript(script);
  const load = html => page.setContent(base + html).then(() => page.evaluate(script));
  // The text of what is highlighted after each arrow. "-" means that nothing moved.
  const go = keys => page.evaluate(keys => keys.split('').map(key => {
    const places = () => [document.scrollingElement, ...document.querySelectorAll('*')].map(e => e.scrollTop).join();
    const before = places(), old = current();
    const moved = openflip.move(...{ u: [0, -1], d: [0, 1], l: [-1, 0], r: [1, 0] }[key]);
    const e = current();
    return moved !== true ? moved || '-' : e && e !== old ? e.id || e.textContent.trim() : places() !== before ? 'scrolled' : '?';
    function current() { return find(document); }
    function find(root) { return root.querySelector('[data-keypad]') ||
      [...root.querySelectorAll('*')].map(e => e.shadowRoot && find(e.shadowRoot)).find(Boolean); }
  }).join(' '), keys);
  const tap = async () => {
    const at = await page.evaluate(() => openflip.target());
    if (typeof at === 'string' && at) await page.mouse.click(...at.split(' ').map(Number));
    return at;
  };
  const clicks = 'addEventListener("click", e => window.hit = e.composedPath()[0].id)';

  // In order, and no further than the page goes.
  await load(`<button id=a></button><a id=b href="#x">b</a><button id=c></button><script>${clicks}</script>`);
  assert.equal(await go('dddduuu'), 'a b c - b a -');
  assert.ok(await tap());
  assert.equal(await page.evaluate(() => window.hit), 'a');

  // Not what is hidden, switched off or only holds other things.
  await load(`<button id=a></button><button id=no style="visibility:hidden"></button><button disabled id=off></button>
    <div tabindex=0 id=group><button id=b></button></div><a>Just text</a><div tabindex=-1 id=never>x</div><div tabindex=0 id=c>c</div>`);
  assert.equal(await go('dddd'), 'a b c -');

  // Left and Right stay in their row.
  const row = 'display:inline-block;width:80px;margin:0 5px 10px 0';
  await load(`<button id=a style="${row}"></button><button id=b style="${row}"></button><button id=c></button>`);
  assert.equal(await go('drrldr'), 'a b - a c -');

  // Inside shadow trees. WebKit's own navigation leaves those out.
  await load(`<button id=a></button><x-y id=host></x-y><button id=d></button><script>
    const one = host.attachShadow({mode: "open"});
    one.innerHTML = '<style>button{display:block;height:40px;width:200px}</style><button id=b></button><div></div>';
    one.querySelector('div').attachShadow({mode: 'open'}).innerHTML = '<button id=c style="height:40px;width:200px"></button>';
    ${clicks}</script>`);
  assert.equal(await go('dddd'), 'a b c d');
  await go('u');
  await tap();
  assert.equal(await page.evaluate(() => window.hit), 'c');

  // A dialog keeps the highlight until it closes.
  await load(`<button id=a></button><button id=b></button>
    <div id=dialog style="position:fixed;inset:0;background:#fff"><button id=yes onclick="dialog.remove()"></button><button id=no></button></div>`);
  assert.equal(await go('dddu'), 'yes no - yes');
  await tap();
  assert.match(await go('d'), /^[ab]$/);

  // A long page scrolls until something comes near. Its fixed bar is last.
  await load(`<button id=a></button>${filler}<button id=b style="margin-bottom:60px"></button>
    <div style="position:fixed;bottom:0;left:0;right:0;height:50px;background:#fff"><button id=bar></button></div>`);
  const down = await go('ddddddd');
  assert.match(down, /^a (scrolled )+b bar/);
  assert.ok(await page.evaluate(() => scrollY > 500));

  // What opens under a bar moves out from behind it.
  await load(`<div style="position:sticky;top:0;height:60px;background:#fff;z-index:1"></div>${filler}<button id=a></button><button id=b></button>${filler}`);
  await page.evaluate(() => { scrollTo(0, 960 + 40); });
  await go('d');
  const at = await tap();
  assert.ok(Number(at.split(' ')[1]) > 60, at);

  // A list with its own scrolling.
  await load(`<div id=list style="height:200px;overflow:auto"><button id=a></button>${filler}<button id=b></button></div><button id=c></button>`);
  const inner = await go('ddddddddd');
  assert.match(inner, /^a (scrolled )+b c/);

  // Sites draw their own checkbox over an invisible one. The mark goes where it shows.
  await load(`<label id=box style="display:block;height:40px;width:200px"><input type=checkbox id=real
    style="opacity:0;position:absolute;width:20px;height:20px">Yes</label>`);
  assert.equal(await go('d'), 'box');
  await tap();
  assert.ok(await page.evaluate(() => real.checked));

  // Some only have a pointer shape to tell.
  await load('<div id=a style="height:60px;cursor:pointer"><span>Open</span></div><div id=b style="height:60px">Text</div>');
  assert.equal(await go('dd'), 'a -');

  // A page that draws itself again keeps the place.
  await load('<button id=a></button><button id=b></button><button id=c></button>');
  await go('dd');
  await page.evaluate(() => { document.body.innerHTML = document.body.innerHTML.replace(/data-keypad(="")?/g, ''); });
  assert.equal(await go('d'), 'c');
  // OK still means the same thing, also when it has moved.
  await load('<div id=box><button id=a>One</button><button id=b>Two</button></div>');
  await go('dd');
  await page.evaluate(() => { box.innerHTML = '<p style="height:90px">News</p><button id=a>One</button><button id=b>Two</button>'; });
  assert.ok(await page.evaluate(() => { const [x, y] = openflip.target().split(' '); return document.elementFromPoint(x, y) === b; }));
  // On what is another page by now, it starts at the top.
  await load('<div id=box><p style="height:200px">Code</p><button id=a>Use a number</button></div>');
  await go('d');
  await page.evaluate(() => { box.innerHTML = '<button id=b>Country</button><input id=c style="display:block;height:40px"><p style="height:80px"></p><button id=d>Next</button>'; });
  assert.equal(await go('d'), 'b');

  // Number keys write numbers where a telephone number goes, whatever the page calls it.
  await load(`<style>input{display:block;height:30px}</style><input id=a value="+1 "><input id=b aria-label="Your phone number"><input id=c placeholder="Phone"><input id=d inputmode=email aria-label="Phone number">`);
  await go('dddd');
  assert.deepEqual(await page.evaluate(() => [a, b, c, d].map(e => e.inputMode)), ['tel', 'tel', '', 'email']);

  // A field that the page focuses itself is the next starting point.
  await load('<button id=a></button><input id=field style="display:block;height:40px"><button id=b></button>');
  await page.evaluate(() => field.focus());
  assert.equal(await go('d'), 'b');
  assert.equal(await page.evaluate(() => document.activeElement === document.body), true);

  // The host waits for the tap to land before it hands over a letter.
  await load('<button id=a style="height:40px">Search</button><input id=field>');
  await page.evaluate(() => { a.onclick = () => { for (const t = performance.now(); performance.now() - t < 200;); field.focus(); }; });
  await go('d');
  const spot = await page.evaluate(() => openflip.target());
  const done = page.evaluate(() => openflip.landed().then(() => document.activeElement.id));
  await page.mouse.click(...spot.split(' ').map(Number));
  assert.equal(await done, 'field');
  // A tap that never clicks holds nothing up for long.
  await page.evaluate(() => openflip.target());
  await page.evaluate(() => openflip.landed());

  // A map moves under a finger. What lies under the middle of the page decides.
  const drag = () => page.evaluate(() => openflip.drag());
  await load('<div id=map style="position:fixed;inset:0;touch-action:none"><canvas></canvas></div>');
  const middle = await page.evaluate(() => `${innerWidth / 2} ${innerHeight / 2}`);
  assert.equal(await drag(), middle);
  await load(`<div style="position:fixed;inset:0;touch-action:none"><div style="height:100%;overflow:auto">${filler}</div></div>`);
  assert.equal(await drag(), '');
  await load(filler);
  assert.equal(await drag(), '');

  // The arrows move a map that fills the page, and OK and 5 find the phone on it.
  const map = (inner, rest = '') => `<div id=map style="position:fixed;inset:0;touch-action:none">${inner}</div>${rest}`;
  const move = () => page.evaluate(() => openflip.move(0, 1)), locate = () => page.evaluate(() => openflip.locate());
  await load(map('<a href="#" id=who>Who made it</a><button aria-label="Show My Location" style="position:absolute;right:0;top:0;width:40px;height:40px"></button>'));
  assert.equal(await move(), middle);
  const corner = await page.evaluate(() => `${innerWidth - 20} 20`);
  assert.equal(await locate(), corner);
  assert.equal(await page.evaluate(() => openflip.target()), corner);
  await load(map('', '<button id=go style="position:fixed;left:0;bottom:0;width:90px;height:30px">Go</button>'));
  assert.equal(await go('d'), 'go');
  assert.equal(await locate(), '');

  // Inside a frame the host sends Tab instead.
  await load('<button id=a></button><iframe id=frame srcdoc="<button>x</button>" style="height:100px"></iframe><button id=b></button>');
  assert.equal(await go('ddd'), 'a frame tab');
  assert.equal(await tap(), '');

  // YouTube's Shorts: Up and Down are YouTube's, and "-" is a key that goes to the page. Right leads
  // to the buttons, Left to the name, and the way back to the film. OK stops the film.
  const beside = (y, id) => `<button id=${id} style="position:absolute;right:0;top:${y}px;width:40px;height:30px;margin:0">${id}</button>`;
  await page.route('https://m.youtube.com/**', route => route.fulfill({ contentType: 'text/html', body: base +
    `<body class=page-shorts><shorts-carousel><div style="position:fixed;inset:0;overflow:hidden" id=wrap><div style="height:900px">
    <div style="position:absolute;inset:0" id=one><reel-action-bar-view-model>${beside(60, 'heart')}${beside(110, 'words')}</reel-action-bar-view-model>
    <yt-reel-metapanel-view-model><a id=who href="#" style="position:absolute;left:0;bottom:0;width:90px;margin:0">Who</a></yt-reel-metapanel-view-model></div>
    <button id=next style="position:absolute;top:500px">Next</button></div></div></shorts-carousel>
    <div style="position:fixed;top:0;left:0;right:0;height:40px"><button id=search style="float:right;width:40px">search</button></div>
    <script>window.openflipFilm = { key: () => false, pause: () => (window.paused = !window.paused, true) }</script>` }));
  await page.goto('https://m.youtube.com/shorts/a');
  assert.equal(await go('dud'), '- - -');
  assert.equal(await page.evaluate(() => [openflip.target(), window.paused].join()), 'true,true');
  assert.equal(await go('rrdul'), 'heart ? words heart ?');
  assert.equal(await go('drdd'), '- heart words -');
  assert.equal(await go('dlr'), '- who ?');
  assert.equal(await go('rudl'), 'heart search heart ?');
  assert.equal(await page.evaluate(() => document.getElementById('wrap').scrollTop), 0);
  await go('r');
  assert.match(await page.evaluate(() => openflip.target()), /^\d+ \d+$/);
  await page.evaluate(() => document.body.insertAdjacentHTML('beforeend', '<div style="position:fixed;inset:100px 0 0;background:#fff"><button id=no>No</button><button id=yes>Yes</button></div>'));
  assert.equal(await go('ddd'), 'no yes ?');         // and not to the next Short
  // Back closes what has a shade behind it.
  const opened = () => page.evaluate(() => openflip.opened()), shut = () => page.evaluate(() => openflip.shut());
  assert.deepEqual([await opened(), await shut()], [false, false]);
  await page.evaluate(() => document.body.insertAdjacentHTML('beforeend',
    '<ytw-scrim style="position:fixed;inset:0" onclick="this.remove()"><button style="opacity:0"></button></ytw-scrim>'));
  assert.deepEqual([await opened(), await shut(), await opened()], [true, true, false]);
  await page.goto('about:blank');

  await browser.close();
  console.log('OPENFLIP_WEB_FOCUS_OK');
})().catch(error => { console.error(error); process.exit(1); });
