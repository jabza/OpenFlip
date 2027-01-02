// QR codes on a page, as the sites draw them, and pictures that only look like one. native/web/code.js has to make
// the first fill the screen, and nothing else. Needs Playwright.
const { chromium } = require('playwright');
const { readFileSync } = require('node:fs');
const path = require('node:path');
const assert = require('node:assert/strict');

const scripts = ['focus', 'code'].map(name => readFileSync(path.join(__dirname, `../../native/web/${name}.js`), 'utf8')).join('\n');
// "https://openflip.test/a" as a QR code, and a ticket as an Aztec code. Each row is a number.
const rows = (n, text) => text.split(' ').map(row => BigInt('0x' + row).toString(2).padStart(n, '0'));
const QR = rows(25, '1fd557f 104f041 175ca5d 175dc5d 175365d 1046d41 1fd557f 0005000 1e5749d 1fb55a2 1e4fda0 15acd1c 00ddcd7 ' +
    '0b133f1 0aead96 17ae3f1 04e9fff 0010115 1fc4d57 104a311 17485fa 175c3df 17586d6 1057cd4 1fd703f');
// One with many more dots, as Uber's sign-in has
const BIG = rows(49, '1fd4483ad117f 104d6341dc741 17523a721fb5d 175c2dda4b25d 1753f77e0885d 104b0b46e1c41 1fd555555557f 00017dc521e00 ' +
    '1e5e89ffcaa9d 070f40baeb0ca 05cdbbc2d4252 142ed452115bd 18ece57a4bd25 15b14f1631e01 004b184f4a656 0eb56e01d0a71 ' +
    '06fff8e238d5c 010edce927bb7 106b3efe37e05 0607c09dcd540 0cd990032e60a 0295aa22d28e2 15ff717ed53fc 13131246b591c ' +
    '1559b7d6ef55f 151c25c592517 0bfa50fde85f0 1bbc729fba52b 14c5baf67ac64 0080be628d0eb 0071d5012e667 02a729dba17fa ' +
    '0afe215964979 058b68b450be4 07f459f65611c 000c3044f92e5 02c11f002fedd 0b8de54f18c13 08fd28f171c12 0e0a1ae77a580 ' +
    '1c577a7c9adf4 00165e468e11b 1fc3e75627d57 104d07450fb19 174e4bff8aff3 1755004343172 17508186fd0b3 105c00623501c ' +
    '1fd49794c5237');
const AZTEC = rows(37, '1eb417d626 191bb1c850 1555555555 0258910220 0e2145b5ef 0bdd710a22 04fc7e4c3c 0af76320ba 1ca88ff8e6 021818a718 ' +
    '0676c5e4ce 109b202bc9 07bbfff806 0a0100162a 14a77fd1ce 09b74052f3 04c55f5044 001f515a0a 1555555555 13ef515358 ' +
    '14d95f5bff 0a39405bfb 14537fd784 012f001ccb 1de5fffeb5 1840b0c7a9 1f4d97654c 104228f9e1 05b0e7e205 1b6f02e772 ' +
    '0ff5b41b8c 037ab9ef73 0d05afad87 08dd88408b 1555555555 131101246a 0daf5d850c');

// The same dots, in each of the ways that a page can show them.
const draw = (code, size, [dark, light] = ['#1a1a1a', '#fff'], margin = 0) => `(c => { const code = ${JSON.stringify(code)}, n = code.length + 2 * ${margin}, pen = c.getContext('2d');
  c.width = c.height = ${size};
  pen.fillStyle = '${light}'; pen.fillRect(0, 0, ${size}, ${size}); pen.fillStyle = '${dark}'; pen.scale(${size} / n, ${size} / n);
  code.forEach((row, y) => [...row].forEach((dot, x) => dot === '1' && pen.fillRect(x + ${margin}, y + ${margin}, 1, 1))); return c; })`;
const svg = (code, more = '') => `<svg xmlns="http://www.w3.org/2000/svg" ${more} viewBox="0 0 ${code.length} ${code.length}"><path d="${
  code.map((row, y) => [...row].map((dot, x) => dot === '1' ? `M${x} ${y}h1v1h-1z` : '').join('')).join('')}"/></svg>`;
const canvas = (code, size, ...more) => `<canvas id=code></canvas><script>${draw(code, size, ...more)}(document.getElementById('code'))</script>`;
const SIZE = 'style="width:140px;height:140px"';

// [what it is, the page, the dots to expect, or an address, or nothing]
const cases = [
  ['a canvas', canvas(QR, 150), QR],
  ['soft edges, where a dot has 5.2 pixels', canvas(QR, 130), QR],
  ['a margin of its own, in the colours of the site', canvas(QR, 200, ['#123a8c', '#f4f0e6'], 4), QR],
  ['light on dark', canvas(QR, 200, ['#fff', '#000'], 2), QR],
  ['a train ticket', canvas(AZTEC, 185), AZTEC],
  ['a drawing', svg(QR, SIZE), QR],
  ['a drawing with many dots', svg(BIG, SIZE), BIG],
  ['a picture of a drawing', `<img ${SIZE} src="data:image/svg+xml,${encodeURIComponent(svg(QR))}">`, QR],
  ['a picture that the page may not read', `<div class=qr-code><img ${SIZE} src="https://other.test/1.svg"></div>`, 'https://other.test/1.svg'],
  ['in a box that cuts it off', `<div style="position:relative;transform:scale(1);overflow:hidden;height:150px">${canvas(QR, 150)}</div>`, QR],
  // What has to stay as it is.
  ['any other picture from elsewhere', `<img ${SIZE} src="https://other.test/1.svg">`],
  ['a photo', `<canvas id=code></canvas><script>{ const c = document.getElementById('code'), pen = c.getContext('2d'); c.width = c.height = 150;
    for (let i = 0; i < 900; i++) { pen.fillStyle = 'hsl(' + i * 77 + ',60%,' + i * 31 % 100 + '%)'; pen.fillRect(i % 30 * 5, (i / 30 | 0) * 5, 5, 5); } }</script>`],
  ['a target', `<svg ${SIZE} viewBox="0 0 10 10"><circle cx=5 cy=5 r=5 /><circle cx=5 cy=5 r=3 fill=white /><circle cx=5 cy=5 r=1 /></svg>`],
  ['a tiny one', canvas(QR, 50)],
];

(async () => {
  const browser = await chromium.launch({ args: ['--no-sandbox'] });
  const open = async html => {
    const page = await browser.newPage({ reducedMotion: 'reduce', viewport: { width: 320, height: 390 } });
    await page.addInitScript(() => {
      window.said = [];
      window.webkit = { messageHandlers: { code: { postMessage: open => said.push(open) } } };
      const attach = Element.prototype.attachShadow;
      Element.prototype.attachShadow = function () { return attach.call(this, { mode: 'open' }); };
      // What fills the screen: its rows, or the address of a picture.
      window.full = () => {
        const shown = document.querySelector(':popover-open')?.shadowRoot.querySelector('canvas,img');
        if (!shown) return null;
        const r = shown.getBoundingClientRect();
        if (r.x || r.width !== innerWidth || r.height !== innerWidth || r.y < 0 || r.bottom > innerHeight) return 'not as wide as the screen';
        if (shown.localName === 'img') return shown.src;
        const n = shown.width, { data } = shown.getContext('2d').getImageData(0, 0, n, n);
        const all = Array.from({ length: n }, (_, y) => Array.from({ length: n }, (_, x) => +(data[4 * (y * n + x)] < 128)).join(''));
        const edge = '0'.repeat(n);
        if ([all[0], all[1], all[n - 1], all[n - 2]].some(row => row !== edge)) return 'no margin';
        return all.slice(2, -2).map(row => row.slice(2, -2));
      };
    });
    await page.route('https://other.test/**', route => route.fulfill({ contentType: 'image/svg+xml', body: svg(QR) }));
    await page.route('https://site.test/', route => route.fulfill({ contentType: 'text/html', body: `<!DOCTYPE html><meta charset=utf-8><p>Scan this</p>${html}<p style="height:900px">` }));
    await page.goto('https://site.test/');
    await page.evaluate(scripts);
    return page;
  };
  const wait = (page, wanted) => page.waitForFunction(wanted => JSON.stringify(full()) === wanted, JSON.stringify(wanted), { timeout: 8000, polling: 50 });
  await Promise.all(cases.map(async ([name, html, wanted = null]) => {
    const page = await open(html);
    if (wanted) await wait(page, wanted).catch(async () => assert.deepEqual(await page.evaluate(() => full()), wanted, name));
    else {
      await page.waitForTimeout(2500);
      assert.deepEqual(await page.evaluate(() => [full(), said]), [null, []], name);
    }
    await page.close();
  }));

  // Any key gives the page back, and only that. OK on the code shows it again.
  const page = await open(canvas(QR, 150)), key = (x, y) => page.evaluate(([x, y]) => openflip.move(x, y), [x, y]);
  await wait(page, QR);
  assert.equal(await key(0, 1), true);
  assert.deepEqual(await page.evaluate(() => [full(), said, scrollY]), [null, [true, false], 0]);
  await page.waitForTimeout(1500);
  assert.equal(await page.evaluate(() => full()), null);
  await key(0, 1);
  assert.equal(await page.evaluate(() => document.querySelector('[data-keypad]').id), 'code');
  await page.evaluate(() => openflip.target());
  await wait(page, QR);
  // The next code in the same place, and then none, because somebody has read it.
  await page.evaluate(`${draw(AZTEC, 185)}(document.getElementById('code'))`);
  await wait(page, AZTEC);
  await page.evaluate(() => document.getElementById('code').remove());
  await wait(page, null);
  assert.deepEqual(await page.evaluate(() => said), [true, false, true, false]);

  // One further down waits until it is in view.
  const low = await open(`<p style="height:900px">Text</p>${canvas(QR, 150)}`);
  await low.waitForTimeout(1500);
  assert.equal(await low.evaluate(() => full()), null);
  await low.evaluate(() => document.getElementById('code').scrollIntoView({ block: 'center' }));
  await wait(low, QR);

  // A film that fills the screen keeps it. The code comes afterwards.
  const film = await open(`<div id=film>Film</div><div id=below></div>`);
  await film.evaluate(() => document.getElementById('film').requestFullscreen());
  await film.evaluate(`document.getElementById('film').innerHTML = '<canvas id=code></canvas>'; ${draw(QR, 150)}(document.getElementById('code'))`);
  await film.waitForTimeout(1500);
  assert.deepEqual(await film.evaluate(() => [full(), said]), [null, []]);
  await film.evaluate(() => document.exitFullscreen());
  await wait(film, QR);

  // A page of photos gets a glance each, and a key has its turn between any two.
  const shop = await open(Array.from({ length: 6 }, (_, n) => `<canvas class=photo width=600 height=600 style="width:90px;height:90px" data-n=${n}></canvas>`).join('') +
    `<script>for (const c of document.querySelectorAll('.photo')) { const pen = c.getContext('2d'), sky = pen.createLinearGradient(0, 0, 600, 600);
      sky.addColorStop(0, '#000'); sky.addColorStop(1, '#fff'); pen.fillStyle = sky; pen.fillRect(0, 0, 600, 600); }
    window.reads = []; window.turn = 0; setInterval(() => turn++, 5);
    const get = CanvasRenderingContext2D.prototype.getImageData;
    CanvasRenderingContext2D.prototype.getImageData = function (x, y, w, h) { reads.push([w * h, turn]); return get.call(this, x, y, w, h); };</script>`);
  await shop.waitForFunction(() => reads.length >= 6, null, { timeout: 8000 });
  const reads = await shop.evaluate(() => reads);
  assert.ok(reads.every(([pixels]) => pixels <= 1024), `${reads}`);
  assert.equal(new Set(reads.map(([, turn]) => turn)).size, reads.length);
  await browser.close();
  console.log('OPENFLIP_WEB_CODE_OK');
})().catch(error => { console.error(error); process.exit(1); });
