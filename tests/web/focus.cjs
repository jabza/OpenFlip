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
  const page = await browser.newPage({ reducedMotion: 'reduce', viewport: { width: 320, height: 346 } });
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

  // A link far below such a map isn't on it, also for the second key in a row.
  await load(`<div id=map style="position:fixed;inset:0;touch-action:none"></div>${filler.repeat(3)}${filler.repeat(3)}<a href="#x">link</a>`);
  assert.deepEqual(await page.evaluate(() => [openflip.filled(), openflip.filled()]), [false, false]);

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
  // One as low as a button is pressed as a whole, unless Tab has gone into it.
  await load('<iframe id=frame srcdoc="<button onclick=\'parent.frame.title=1\' style=position:fixed;inset:0;width:100%>Pay</button>" style="height:50px;width:200px"></iframe>');
  assert.equal(await go('d'), 'frame');
  assert.match(await tap(), /^\d+ \d+$/);
  await page.waitForFunction(() => frame.title === '1');

  // The left softkey goes to the button at the foot and back, or to the top where there is none.
  const foot = () => page.evaluate(() => openflip.foot() && (document.querySelector('[data-keypad]')?.id || scrollY));
  const bar = '<div style="position:fixed;left:0;right:0;bottom:0;display:flex"><button id=card style="width:90px">Card</button><button id=buy>Buy</button></div>';
  await load(`<button id=a></button><button id=b></button>${filler}${bar}`);
  assert.equal(await go('dd'), 'a b');
  assert.deepEqual([await foot(), await foot(), await foot()], ['buy', 'b', 'buy']);
  await load(`<button id=a></button><button id=b></button>${filler}<button id=c></button>`);
  assert.match(await go('ddddd'), /^a b scrolled/);
  assert.deepEqual([await foot(), await go('d')], [0, 'a']);

  // The script of a site can say what comes after a tap. The way back leads to what was tapped.
  await load(`<button id=a onclick="buy.setAttribute('data-keypad-next', '')"></button><button id=b></button>${filler}${bar}`);
  await go('d');
  await tap();
  await page.evaluate(() => openflip.landed());
  assert.equal(await page.evaluate(() => document.querySelector('[data-keypad]').id), 'buy');
  assert.equal(await foot(), 'a');
  // Or where the highlight begins. And that a page has come without what it's for, with why, which the shell shows.
  await load(`<button id=a></button><button id=b></button>`);
  assert.deepEqual(await page.evaluate(async () => {
    const said = [], root = document.documentElement, rest = () => new Promise(done => setTimeout(done));
    window.webkit = { messageHandlers: { site: { postMessage: text => text === said.at(-1) || said.push(text) } } };    // `load` has the script run twice
    b.setAttribute('data-keypad-next', '');
    await rest();
    for (const words of ['', 'None\nLater' + '.'.repeat(300)]) root.setAttribute('data-openflip-empty', words), await rest();
    root.removeAttribute('data-openflip-empty');
    await rest();
    return [document.querySelector('[data-keypad]').id, ...said.map(text => text?.length ?? text)];
  }), ['b', 0, 200, null]);
  // And of a ride that goes on, each time the page has looked, and not when it doesn't know any more.
  assert.deepEqual(await page.evaluate(async () => {
    const said = [], root = document.documentElement;
    window.webkit = { messageHandlers: { live: { postMessage: text => said.at(-1).add(text) } } };
    for (const words of ['coming 4\nAB12 CDE', 'coming 4\nAB12 CDE', '', null]) {
      said.push(new Set());
      if (words === null) root.removeAttribute('data-openflip-live');
      else root.setAttribute('data-openflip-live', words);
      await new Promise(done => setTimeout(done));
    }
    return said.map(all => [...all]);
  }), [['coming 4\nAB12 CDE'], ['coming 4\nAB12 CDE'], [''], []]);

  // Running text is read with Up and Down, a screen at a time, and Left and Right go through its links, also over
  // the edge of the screen. Other things on the way still take Up and Down. Short lines are no such text.
  const top = html => load(html).then(() => page.evaluate(() => scrollTo(0, 0)));
  const short = id => `<a id=${id} href="#x" style="display:inline">link</a>`;
  const text = id => `<p style="height:auto;width:300px">${'Some words to read. '.repeat(15)}<a id=${id} href="#x" style="display:inline">a link</a>${' And so on.'.repeat(40)}</p>`;
  await top(`${text('a')}${text('b')}<button id=c></button>${filler}`);
  assert.equal(await go('rrrl'), 'a b - a');
  await top(`${text('a')}${text('b')}<button id=c></button>${filler}`);
  assert.equal(await go('dr'), 'scrolled b');
  assert.equal(await go('dd'), 'c scrolled');
  await top(`<p>Some ${short("a")}</p><p>More ${short("b")}</p>${filler}`);
  assert.equal(await go('dd'), 'a b');
  await top(`<div style="--openflip-keys:read"><p>Some ${short("a")}</p><p>More ${short("b")}</p></div>${filler}${filler}`);
  assert.equal(await go('rrdl'), 'a b scrolled -');
  // Such a link comes in at the edge, with a line or two after it, so that what was being read stays in sight.
  await top(`${text('a')}${text('b')}${text('c')}${filler}`);
  const turn = by => page.evaluate(by => {
    const before = scrollY;
    openflip.move(by, 0);
    const e = document.querySelector('[data-keypad]'), r = e.getBoundingClientRect();
    return [e.id, Math.sign(scrollY - before), Math.round(by * (by > 0 ? innerHeight - r.bottom : -r.top) / innerHeight * 10)];
  }, by);
  await page.evaluate(() => scrollTo(0, 0));
  assert.equal(await go('r'), 'a');
  assert.deepEqual(await turn(1), ['b', 1, 2]);
  await page.evaluate(() => scrollTo(0, b.getBoundingClientRect().top + scrollY - 20));
  assert.deepEqual(await turn(-1), ['a', -1, 2]);
  // If it lies under something and can't be shown, the text stays where it is.
  await top(`${text('a')}<div style="position:relative">${text('b')}<div style="position:absolute;inset:0"></div></div>${filler}`);
  assert.equal(await go('r'), 'a');
  assert.deepEqual(await page.evaluate(() => { const before = scrollY; openflip.move(1, 0); return [scrollY - before, document.querySelector('[data-keypad]').id]; }), [0, 'a']);

  // What was scrolled out of its box isn't highlighted any more, and OK doesn't tap it. The box lies in one that
  // would take a tap in its place, as where YouTube asks about cookies.
  await load(`<div style="position:fixed;inset:0"><div style="height:140px"></div><div id=box style="height:150px;overflow:auto"><button id=a></button>${filler}<button id=b></button></div></div>`);
  assert.equal(await go('dd'), 'a scrolled');
  assert.deepEqual(await page.evaluate(() => [document.querySelector('[data-keypad]'), openflip.target()]), [null, '']);

  // A long page has a great many links, and each key only asks where the near ones are. One that comes nearer is
  // found, as in a menu that waits far above the page.
  await load(`<button id=a onclick="menu.style.top='60px'"></button><div id=menu style="position:absolute;top:-9999px;left:210px"><button id=m style="width:90px"></button></div>${'<a href="#x">link</a>'.repeat(900)}`);
  const asked = () => page.evaluate(() => {
    const { getBoundingClientRect: get } = Element.prototype;
    let count = 0;
    Element.prototype.getBoundingClientRect = function () { ++count; return get.call(this); };
    openflip.move(0, 1);
    Element.prototype.getBoundingClientRect = get;
    return count;
  });
  assert.ok(await asked() > 900);
  assert.ok(await asked() < 300);
  assert.equal(await go('u'), 'a');
  await tap();
  assert.equal(await go('dr'), 'link m');

  // A list isn't running text because each of its rows holds a long one: what was found, comments, or an old page
  // that lies in one cell of a table. And many links in one text are counted once.
  const long = 'Words about it. '.repeat(14);
  const four = row => [1, 2, 3, 4].map(row).join('');
  await top(`<ul>${four(i => `<li><h2><a id=r${i} href="#x">Title ${i}</a></h2><p style="height:auto">${long}</p></li>`)}</ul>${filler}`);
  assert.equal(await go('dddd'), 'r1 r2 r3 r4');
  await top(`<ul>${four(i => `<li><p style="height:auto">${long}</p><div><a id=r${i} href="#x">Reply</a></div></li>`)}</ul>${filler}`);
  assert.equal(await go('dddd'), 'r1 r2 r3 r4');
  await top(`<table><tr><td>${four(i => `<div><a id=r${i} href="#x">Page ${i}</a></div>`)}<p style="height:auto">${long}</p></td></tr></table>${filler}`);
  assert.equal(await go('dddd'), 'r1 r2 r3 r4');
  await top(`<p style="height:auto">${'Some words and <a href="#x" style="display:inline">a link</a>. '.repeat(1500)}</p>`);
  assert.equal(await page.evaluate(() => {
    const { get } = Object.getOwnPropertyDescriptor(Node.prototype, 'textContent');
    let whole = 0;
    Object.defineProperty(Node.prototype, 'textContent', { configurable: true, get() { whole += this.localName === 'p'; return get.call(this); } });
    openflip.move(0, 1);
    Object.defineProperty(Node.prototype, 'textContent', { configurable: true, get });
    return whole;
  }) < 5, true);

  // What the style for a site leaves out is no stop.
  await top(`<button id=a></button><button id=b style="--openflip-keys:none"></button><button id=c></button>`);
  assert.equal(await go('ddd'), 'a c -');
  await top('');

  // OK on a film stops it or lets it go on: film.js says which one. So it does with nothing highlighted, as long
  // as the film can be seen. What else is highlighted gets its tap, even on the film.
  await load(`<div style="position:relative;width:320px;height:180px"><video id=film muted style="width:100%;height:100%"></video>
    <button id=words style="position:absolute;right:0;bottom:0;width:40px;height:30px"></button></div><button id=a></button>${filler}${filler}`);
  await page.evaluate(readFileSync(path.join(__dirname, '../../native/web/film.js'), 'utf8').replace('window.webkit.messageHandlers.film.postMessage(now)', '0'));
  await page.evaluate(async () => {
    const canvas = document.createElement('canvas'), drawn = canvas.getContext('2d');
    setInterval(() => drawn.fillRect(0, 0, 9, 9), 40);
    film.srcObject = canvas.captureStream();
    await film.play();
  });
  const still = async () => [await page.evaluate(() => openflip.target()) === true, await page.evaluate(() => film.paused)];
  assert.deepEqual([await still(), await still()], [[true, true], [true, false]]);
  for (const [keys, name, stops] of [['d', 'film', true], ['r', 'words', false], ['d', 'a', false]]) {
    assert.equal(await go(keys), name);
    assert.deepEqual(await still(), [stops, true], name);
  }
  assert.equal(await go('dd'), 'scrolled scrolled');
  assert.deepEqual(await still(), [false, true]);

  // A key that scrolls takes the page there in steps, and ends where it would have been at once.
  const rows = Array.from({ length: 40 }, (_, n) => `<a id=r${n} href="#x">${n}</a>`).join('');
  const walk = async (motion, keys, body = rows, act = () => {}) => {
    const p = await browser.newPage({ reducedMotion: motion, viewport: { width: 320, height: 346 } });
    await p.setContent(base + body);
    await p.evaluate(script);
    await p.evaluate(() => {
      window.list = document.getElementById('list') || document.scrollingElement;
      window.seen = [];
      const watch = () => { if (seen.at(-1)?.[1] !== list.scrollTop) seen.push([performance.now(), list.scrollTop]); requestAnimationFrame(watch); };
      watch();
    });
    for (const [key, wait] of keys) {
      await p.evaluate(key => openflip.move(0, key === 'd' ? 1 : -1), key);
      if (wait) await p.waitForTimeout(wait);
    }
    const extra = await act(p);
    const result = await p.evaluate(() => ({ seen: seen.map(([, top]) => top), top: list.scrollTop, on: document.querySelector('[data-keypad]')?.id }));
    await p.close();
    return { ...result, extra };
  };
  const downs = (n, wait, last = 600) => Array.from({ length: n }, (_, i) => ['d', i === n - 1 ? last : wait]);
  for (const [name, body, keys] of [['a list', rows, downs(8, 0)], ['keys in a hurry', rows, downs(20, 20)], ['and back', rows, [...downs(12, 0), ['u', 30], ['u', 0], ['u', 0], ['u', 0], ['u', 0], ['u', 0], ['u', 600]]],
    ['a list in a box', `<div id=list style="height:200px;overflow:auto">${rows}</div>`, downs(9, 10)]]) {
    const atOnce = await walk('reduce', keys, body), glides = await walk('no-preference', keys, body);
    assert.ok(atOnce.top > 0);
    assert.deepEqual([glides.top, glides.on], [atOnce.top, atOnce.on], name);
  }
  const one = await walk('no-preference', downs(8, 0));
  assert.ok(one.seen.length >= 5 && one.seen.every((top, i) => !i || top > one.seen[i - 1]), `${one.seen}`);
  // OK on the way there hits what is highlighted, where it ends up.
  const early = await walk('no-preference', downs(8, 0, 0), rows, p => p.evaluate(() => {
    const [x, y] = openflip.target().split(' ').map(Number);
    return [document.elementFromPoint(x, y).id, document.scrollingElement.scrollTop];
  }));
  assert.deepEqual(early.extra, [one.on, one.top]);
  // A page that can't keep up is there with the next step, and then goes at once.
  const busy = await walk('no-preference', downs(8, 0, 0), rows, async p => {
    await p.evaluate(() => { const until = performance.now() + 400; while (performance.now() < until); });
    await p.waitForTimeout(200);
    return p.evaluate(() => { const before = document.scrollingElement.scrollTop; openflip.move(0, 1); return [before, document.scrollingElement.scrollTop]; });
  });
  assert.equal(busy.extra[0], one.top);
  assert.equal(busy.extra[1], (await walk('reduce', downs(9, 0))).top);
  // A strip that only stops at its rows, and a site that scrolls by itself in between
  const strip = `<style>#list{height:200px;overflow:auto;scroll-snap-type:y mandatory}#list a{scroll-snap-align:start}</style><div id=list>${rows}</div>`;
  assert.equal((await walk('no-preference', downs(9, 0), strip)).top, (await walk('reduce', downs(9, 0), strip)).top);
  const moved = await walk('no-preference', downs(8, 0, 60), rows, async p => {
    await p.evaluate(() => scrollTo(0, 0));
    await p.waitForTimeout(500);
    return p.evaluate(() => { const r = document.querySelector('[data-keypad]').getBoundingClientRect(); return r.top >= 0 && r.bottom <= innerHeight; });
  });
  assert.ok(moved.extra);

  await browser.close();
  console.log('OPENFLIP_WEB_FOCUS_OK');
})().catch(error => { console.error(error); process.exit(1); });
