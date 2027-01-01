// Optional integration check. Run with playwright-core and an installed browser.
const { chromium } = require('playwright-core');
const assert = require('node:assert/strict');
const fs = require('node:fs');

async function checkRain(browser, url) {
  const page = await browser.newPage({reducedMotion: 'no-preference'});
  await page.clock.install({time: new Date('2027-01-01T12:00:00Z')});
  await page.clock.pauseAt(new Date('2027-01-01T12:00:01Z'));
  await page.goto(url);
  const checksum = await page.evaluate(() => {
    // OX62 src/display/rain_test.cpp, still_the_original: normal Matrix at
    // 800 x 480. Hash every twentieth changed picture except its first row.
    const rain = new FullRain(50, 20);
    const canvas = document.createElement('canvas');
    canvas.width = 800;
    canvas.height = 480;
    const ctx = canvas.getContext('2d', {willReadFrequently: true});
    rain.start(1000000);
    let hash = 0, count = 0;
    for (let now = 1000000; count < 400 && now < 1100000; now += 10) {
      if (!rain.move(now) || count++ % 20) continue;
      rain.draw(ctx);
      const pixels = ctx.getImageData(0, 24, 800, 456).data;
      for (let i = 0; i < pixels.length; i += 4) {
        const rgb = pixels[i] << 16 | pixels[i+1] << 8 | pixels[i+2];
        hash = Math.imul(hash ^ rgb, 16777619);
      }
    }
    return hash >>> 0;
  });
  assert.equal(checksum, 1779148263, 'OX62 normal Matrix reference');
  await page.evaluate(() => {
    window.rainSteps = 0;
    const move = FullRain.prototype.move;
    FullRain.prototype.move = function(now) {
      window.rainSteps++;
      return move.call(this, now);
    };
  });
  async function checkFrames(count, state) {
    const before = await page.evaluate(() => window.rainSteps);
    await page.clock.runFor(990); // exactly fifteen 66 ms periods
    assert.equal(await page.evaluate(() => window.rainSteps) - before, count, state);
  }
  await checkFrames(0, 'splash');
  await page.clock.runFor(10000);
  await checkFrames(15, 'Matrix home after startup');
  assert.equal(await page.locator('#page .clock').count(), 0);
  assert.equal(await page.locator('#page .date').count(), 0);
  const bar = await page.locator('#soft > *').evaluateAll(els => els.map(el => {
    const {x, y, right, height} = el.getBoundingClientRect();
    return {x, right, center: y + height / 2};
  }));
  assert.equal(bar.length, 3);
  assert.ok(bar[0].right < bar[1].x && bar[1].right < bar[2].x);
  assert.ok(Math.abs(bar[0].center - bar[1].center) < 1);
  const check = await page.evaluate(() => {
    const canvas = document.createElement('canvas');
    canvas.width = 240;
    canvas.height = 320;
    const pen = canvas.getContext('2d', {willReadFrequently:true});
    const layer = new PhoneRain(30,26);
    layer.start(0);
    const capture = time => {
      layer.drawHome(pen, time);
      return pen.getImageData(0,0,240,320).data;
    };
    let peak = 0;
    for (let step = 0; step < 100; step++) {
      layer.move(66*step);
      if (step % 4) continue;
      const base = capture(null), shown = capture('09:41');
      let bright = 0;
      const drip = layer.drip, age = Math.floor((layer.moved - drip.born)/66);
      const tip = drip.base + PhoneRain.dripPath[age];
      for (let i = 0; i < base.length; i+=4) {
        // A travelling strip can replace a glyph. Settled clock letters
        // must preserve every original pixel at their one-pixel offset.
        const col = Math.floor((i/4)%240/8);
        const row = Math.floor((Math.floor(i/960) - 28)/10);
        if ((col === 14 || col === 15) && row === 12) {
          if (shown[i+3]) return 'lit colon gap';
          continue;
        }
        if (col === drip.col) {
          if (row <= drip.base && row > drip.base-drip.count) {
            if (age >= 2*drip.count+4 && row === drip.base && shown[i+3])
              return 'released strip stayed lit';
            continue;
          }
          if (row <= tip && row > tip-drip.count) continue;
        }
        if (base[i+3] && !shown[i+3]) {
          const c = layer.columns[col];
          if (!(c.clockRows & (1 << row))) return 'lost original glyph';
          const drift = PhoneRain.shimmer(col, row-9, c.sign[row], c.glow[row]);
          if (!drift || !shown[i + [0,-4,4,-960,960][drift] + 3]) return 'lost shifted glyph';
        }
        if (shown[i+3] && !base[i+3]) {
          // Bold can extend a stroke to the right, then the pulse reaches
          // just one neighbour. Neither may light an empty cell.
          const x = (i/4)%8, y = (Math.floor(i/960)-28)%10;
          const bold = (dx,dy) => x+dx >= 0 && x+dx < 8 && y+dy >= 0 && y+dy < 10 &&
            (base[i+4*dx+960*dy+3] || (x+dx > 0 && base[i+4*dx+960*dy-1]));
          if (!bold(0,0) && !bold(-1,0) && !bold(1,0) && !bold(0,-1) && !bold(0,1))
            return 'unrelated clock pixel';
          bright++;
        }
      }
      peak = Math.max(peak, bright);
    }
    if (!pen.getImageData(64,258,112,30).data.some(Boolean)) return 'empty block above softkeys';
    layer.drawHome(pen, '09:41', true);
    for (const y of [0,230])
      if (!pen.getImageData(0,y,240,10).data.some(Boolean)) return 'empty cover edge';
    return peak > 300 ? 'revealed' : 'no visible time';
  });
  assert.equal(check, 'revealed');
  await page.keyboard.press('Enter');
  await checkFrames(0, 'Tools');
  await page.keyboard.press('Escape');
  await page.keyboard.press('f');
  await checkFrames(15, 'lit cover');
  assert.equal(await page.locator('#status').isVisible(), false);
  assert.equal(await page.locator('#soft').isVisible(), false);
  assert.equal(await page.locator('.screen .date').count(), 0);
  await page.clock.runFor(7100);
  await checkFrames(0, 'sleeping cover');
  await page.keyboard.press('-');
  await checkFrames(15, 'volume wake');
  await page.keyboard.press('f');
  await page.evaluate(() => {
    Object.defineProperty(document, 'hidden', {value: true, configurable: true});
    document.dispatchEvent(new Event('visibilitychange'));
  });
  await checkFrames(0, 'background tab');
  await page.evaluate(() => {
    delete document.hidden;
    document.dispatchEvent(new Event('visibilitychange'));
  });
  await checkFrames(15, 'visible again');
  await page.evaluate(() => document.querySelector('#themes button:nth-child(2)').click());
  await checkFrames(0, 'One Bit');
  await page.emulateMedia({reducedMotion: 'reduce'});
  await page.evaluate(() => document.querySelector('#themes button').click());
  await checkFrames(0, 'reduced motion');
  await page.close();
}

(async () => {
  fs.mkdirSync('out', { recursive: true });
  const browser = await chromium.launch({channel: process.env.BROWSER_CHANNEL || 'msedge'});
  try {
    const page = await browser.newPage({viewport: {width: 1280, height: 900}});
    page.setDefaultTimeout(5000);
    const errors = [];
    page.on('pageerror', err => errors.push(err.message));
    await page.goto('http://127.0.0.1:2720/');
    const key = k => page.keyboard.press(k);
    const text = () => page.locator('#page').textContent();
    const button = name => page.getByRole('button', {name, exact:true}).click();
    async function checkSplash() {
      await page.waitForFunction(() => document.querySelector('#splash').getAnimations({subtree:true})
        .every(a => a.animationName !== 'print-logo' || a.playState === 'finished'));
      const screen = await page.locator('#splash').boundingBox();
      const art = await page.locator('#splash canvas').boundingBox();
      const caption = await page.locator('#splash .version span').boundingBox();
      assert.deepEqual(await page.locator('#splash .version').evaluate(el => [
        getComputedStyle(el).color, getComputedStyle(el, '::after').backgroundColor
      ]), ['rgb(181, 181, 181)', 'rgb(255, 255, 255)']);
      assert.ok(art.y >= screen.y && art.y + art.height < caption.y, 'caption clears the handset');
      assert.ok(Math.abs(art.x + art.width/2 - screen.x - screen.width/2) < 2, 'handset centred');
      const cover = Math.abs(screen.width - screen.height) < 1;
      const dimensions = await page.locator('#splash canvas').evaluate(c => [c.width, c.height]);
      assert.deepEqual(dimensions, cover ? [132,168] : [176,210]);
      const margin = screen.y + screen.height - caption.y - caption.height;
      assert.ok(margin >= 10 && margin <= 24, 'version near bottom of either display');
      for (const box of [art, caption]) {
        assert.ok(box.x >= screen.x && box.x + box.width <= screen.x + screen.width);
        assert.ok(box.y + box.height <= screen.y + screen.height);
      }
    }
    await page.locator('#soft .date').waitFor();
    await page.evaluate(() => document.fonts.ready);
    await page.locator('#splash').waitFor({state:'hidden'});
    await button('OpenFlip · Replay splash');
    assert.equal((await page.locator('#splash canvas').textContent()).split('\n').length, 42);
    assert.equal(await page.locator('#splash .version').textContent(), 'OpenFlip 1.0.0-dev');
    await checkSplash();
    await page.screenshot({path:'out/splash.png'});
    await key('Escape');
    assert.equal(await page.locator('#soft span').first().textContent(), 'Tools');
    assert.equal(await page.locator('#soft span').last().textContent(), 'Camera');
    await page.screenshot({path:'out/home.png'});
    assert.deepEqual(await page.locator('#themes button').allTextContents(), ['Matrix','One Bit','Minimal']);
    await button('Minimal');
    assert.equal(await page.locator('#rain').isVisible(), false);
    await page.screenshot({path:'out/minimal.png'});
    await key('Enter');
    await page.screenshot({path:'out/minimal-tools.png'});
    assert.ok(await page.locator('#page').evaluate(el => el.scrollHeight <= el.clientHeight));
    await key('Escape');
    await button('Matrix');
    await button('Right softkey');
    assert.match(await text(), /Camera/);
    await key('Enter');
    assert.match(await text(), /Photo preview/);
    await key('Backspace');
    await button('Left softkey');
    assert.equal(await page.locator('#page h3').textContent(), 'Tools');
    await page.screenshot({path:'out/tools.png'});
    assert.ok(await page.locator('#page').evaluate(el => el.scrollHeight <= el.clientHeight));
    await key('Enter');
    await key('Enter');
    assert.match(await text(), /Running/);
    await key('Escape');
    // Intercept the host preview without making any external requests.
    await page.evaluate(() => {
      window.previews = [];
      window.open = (...args) => window.previews.push(args);
    });
    await key('Enter');
    for (let i = 0; i < 4; i++) await key('ArrowDown');
    assert.equal(await page.locator('.selected').innerText(), 'Wikipedia');
    await key('Enter');
    assert.match(await text(), /www.wikipedia.org/);
    await key('i');
    await key('Enter');
    await key('Escape');
    assert.deepEqual(await page.evaluate(() => window.previews), []);
    await key('Enter');
    assert.deepEqual(await page.evaluate(() => window.previews),
      [['https://www.wikipedia.org/', '_blank', 'noopener,noreferrer']]);
    await key('Backspace');
    assert.equal(await page.locator('.selected').innerText(), 'Wikipedia');
    await key('ArrowDown');
    await key('Enter');
    assert.match(await text(), /Browser/);
    await key('Enter');
    await page.keyboard.type('example.org');
    await page.screenshot({path:'out/browser.png'});
    await key('Enter');
    await key('#');
    assert.match(await text(), /Remove bookmark/);
    await key('Enter');
    assert.equal(await page.evaluate(() => window.previews.at(-1)[0]), 'https://example.org/');
    await key('Escape');
    assert.equal(await page.locator('#rain').isVisible(), true);
    await button('One Bit');
    await page.reload();
    await page.locator('#splash').waitFor({state:'hidden'});
    await page.locator('.clock canvas.ink-text').waitFor();
    assert.equal(await page.locator('[aria-pressed=true]').innerText(), 'One Bit');
    await page.screenshot({path:'out/one-bit.png'});
    await key('Enter');
    await page.screenshot({path:'out/one-bit-tools.png'});
    assert.ok(await page.locator('#page').evaluate(el => el.scrollHeight <= el.clientHeight));
    for (let i = 0; i < 5; i++) await key('ArrowDown');
    await key('Enter');
    assert.match(await text(), /example.org/);
    await key('Escape');
    await button('Matrix');
    await button('Close flip');
    await button('OpenFlip · Replay splash');
    await checkSplash();
    await page.screenshot({path:'out/cover-splash.png'});
    await button('Incoming call');
    assert.match(await text(), /Incoming call/);
    await page.screenshot({path:'out/cover.png'});
    await key('f');
    await key('a');
    assert.match(await text(), /In call/);
    await key('Escape');
    await key('Enter');
    await key('ArrowDown');
    assert.equal(await page.locator('.selected').innerText(), 'Messages');
    await page.setViewportSize({width:390, height:844});
    await page.screenshot({path:'out/compact.png'});
    for (const [width,height] of [[390,844],[768,768],[1000,700],[1366,768]]) {
      await page.setViewportSize({width,height});
      // Wait for the resize handler and its resulting layout before sampling.
      await page.evaluate(() => new Promise(done => requestAnimationFrame(() => requestAnimationFrame(done))));
      const bounds = await page.locator('.phone').boundingBox();
      assert.ok(bounds.x >= 0 && bounds.x + bounds.width <= width, 'phone horizontal fit');
      assert.ok(bounds.y >= 0 && bounds.y + bounds.height <= height, JSON.stringify({width,height,bounds}));
    }
    assert.deepEqual(errors, []);
    await button('Reset');
    await checkRain(browser, page.url());
    console.log('Themes, incoming call, cover, keypad and layout passed');
  } finally {
    await browser.close();
  }
})().catch(err => { console.error(err); process.exitCode = 1; });
