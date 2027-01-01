const {test} = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');

const {PhoneRain, ink} = vm.runInNewContext(
  ['brand.js', 'rain.js'].map(name => fs.readFileSync('simulator/' + name, 'utf8')).join('\n') +
  '\n;({PhoneRain, ink:OPENFLIP_MATRIX.ink})');

test('fall and print share the same pace across timer wrap and late frames', () => {
  const a = new PhoneRain(30,26), b = new PhoneRain(30,26);
  assert.equal(b.falling, false);
  a.falling = true;
  let now = 0xffffff00;
  a.start(now);
  b.start(now);
  let mutations = 0, moves = 0;
  for (let frame = 0; frame < 250; frame++) {
    const before = a.columns.map(c => ({due:c.due, glow:c.glow.slice(), sign:c.sign.slice()}));
    const print = b.columns.map(c => c.sign.slice());
    a.move(now);
    b.move(now);
    for (const [i, c] of a.columns.entries()) {
      const old = before[i], p = b.columns[i];
      assert.deepEqual(c.glow, p.glow);
      if (c.due === old.due) {
        assert.deepEqual(c.sign, old.sign);
        continue;
      }
      assert.deepEqual(c.glow.slice(1), old.glow.slice(0,-1));
      let turned = 0, replaced = 0;
      for (let row = 1; row < 26; row++) {
        if (c.sign[row] !== old.sign[row-1]) turned++;
        if (p.greenInk[row] >= PhoneRain.heads && p.sign[row] !== print[i][row]) replaced++;
      }
      assert.ok(turned <= 1 && replaced <= 1);
      mutations += turned;
      moves++;
    }
    now = (now + (frame === 150 ? 1000 : 66)) >>> 0;
  }
  assert.ok(moves > 3000 && mutations > moves/12 && mutations < moves/4);
});

test('columns keep independent rates and each new head picks a brightness', () => {
  const rain = new PhoneRain(30,26);
  rain.start(0);
  const periods = rain.columns.map(c => c.period);
  assert.ok(Math.min(...periods) >= 74 && Math.max(...periods) <= 126);
  assert.ok(Math.max(...periods) - Math.min(...periods) >= 40);
  const peaks = new Set();
  for (let ms = 0; ms < 12000; ms += 66) {
    rain.move(ms);
    rain.columns.forEach((c,i) => {
      assert.equal(c.period, periods[i]);
      if (c.greenInk[0] >= PhoneRain.heads) return;
      const level = c.greenInk[0];
      assert.equal(c.glow[0], PhoneRain.clockInk + level);
      peaks.add((rgb565(ink[level]) >> 5) & 63);
    });
  }
  assert.equal(peaks.size, 4);
  assert.ok(Math.max(...peaks) < 60 && Math.max(...peaks) - Math.min(...peaks) >= 12);
});

test('lit trails occasionally change a sign behind the tip without flickering', t => {
  for (const cover of [false,true]) {
    const rain = new PhoneRain(30,26);
    rain.start(0);
    rain.tile = {};
    let visible = 0, turns = 0;
    const ctx = {
      clearRect() {},
      drawImage(tile, sx, sy, w, h, x, y) {
        const kind = sy/h;
        // Measure ordinary lit trails only. Ignore the head, clock, and
        // last two shades that can be nearly invisible on the LCD.
        if (kind < PhoneRain.heads || kind >= PhoneRain.heads+3) return;
        const c = rain.columns[x/w], row = (y-(cover ? 0 : 28))/h;
        if (c.greenInk[row] < PhoneRain.heads) return;
        visible++;
        if (c.previous[row] !== sx/w) turns++;
      }
    };
    for (let ms = 0; ms < 60000; ms += 66) {
      for (const c of rain.columns) c.previous = c.sign.slice();
      rain.move(ms);
      rain.drawHome(ctx, '09:41', cover);
    }
    const ratio = turns/visible;
    t.diagnostic(`${cover ? 'Cover' : 'Main'}: ${(turns/60).toFixed(1)} changes/s, ${(ratio*100).toFixed(2)}% of lit trail signs per frame`);
    assert.ok(ratio > 0.005 && ratio < 0.01);
  }
});

test('five minutes of rain stay patchy and reveal time from the first frame', t => {
  const layer = new PhoneRain(30,26);
  layer.start(0);
  layer.tile = {}; // Inspect the actual atlas draw calls without a browser.
  const lengths = new Set();
  const green = ink.map(colour => (rgb565(colour) >> 5) & 63);
  let frames = 0, visibleTrail = 0, brightClock = 0;
  let cells, highlights, low = 780, high = 0, dim = 780, bright = 0;
  const ctx = {
    clearRect() { cells = highlights = 0; frames++; },
    drawImage(tile, x, y) {
      cells++;
      // Count ordinary tails separately from their bright tips. A dim
      // background character can remain occupied well after it fades.
      const kind = y/10;
      if (kind >= PhoneRain.clockInk) {
        highlights++;
        if (green[kind] >= 42) brightClock++;
      } else if (kind >= PhoneRain.heads && green[kind] >= 12) visibleTrail++;
    }
  };
  for (let ms = 0; ms < 300000; ms += 66) {
    layer.move(ms);
    lengths.add(layer.columns[5].green);
    layer.drawHome(ctx, '09:41');
    low = Math.min(low, cells);
    high = Math.max(high, cells);
    dim = Math.min(dim, highlights);
    bright = Math.max(bright, highlights);
  }
  t.diagnostic(`Occupied cells ${low}–${high} of 780, highlighted ${dim}–${bright} at 09:41`);
  assert.ok(low > 680 && high < 770 && high-low < 74);
  assert.ok(dim >= 55 && bright >= 76);
  assert.ok(visibleTrail/frames > 210 && visibleTrail/frames < 260, 'longer trails with dark gaps');
  assert.ok(brightClock/frames > 58, 'retain the brighter part of the clock fade');
  assert.ok(lengths.size > 10 && Math.min(...lengths) === 4 && Math.max(...lengths) >= 20);
});

function rgb565(value) {
  const [r,g,b] = Buffer.from(value, 'hex');
  return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
}

test('clock catches the head, dims immediately and fades to dark green before the gap', () => {
  const layer = new PhoneRain(30,26);
  layer.start(0);
  layer.tile = {};
  const c = layer.columns[14]; // upper colon dot, inner row eleven
  for (let peak = 0; peak < PhoneRain.heads; peak++) for (let len = PhoneRain.minTrail; len <= PhoneRain.maxTrail; len++) {
    c.peak = peak;
    c.age = 0;
    c.len = len;
    c.span = len+2;
    let lastGreen = 64;
    for (let behind = 0; behind < c.span; behind++) {
      layer.feed(c, 11);
      let light = 0;
      layer.drawHome({
        clearRect() {},
        drawImage(tile, x, y, width, height, destX, destY) {
          if (destX === 14*8 && destY === 28+11*10)
            light = rgb565(ink[y/10]);
        }
      }, '09:41');
      const green = (light >> 5) & 63;
      if (behind === 0) assert.equal(light, rgb565(ink[PhoneRain.clockInk + peak]));
      if (behind === 1) assert.ok(lastGreen - green >= 3, 'visible first step');
      if (behind === Math.floor(len/2))
        assert.ok(green >= 46, 'clock stays bright through the middle of the fade');
      if (behind === len-1) assert.equal(light, rgb565(ink.at(-1)));
      if (behind >= len) assert.equal(light, 0);
      else assert.ok(green < lastGreen, 'green fades on every step');
      lastGreen = green;
    }
  }
});

test('intense heads travel through the digits and leave a softer green trail', () => {
  const layer = new PhoneRain(30,26);
  layer.start(0);
  layer.tile = {};
  const row = 12;
  for (const c of layer.columns) {
    c.glow[row] = PhoneRain.clockInk;
    c.greenInk[row] = 0;
  }
  const line = [];
  layer.drawHome({
    clearRect() {},
    drawImage(tile,x,y,w,h,dx,dy) {
      if (dy === 28 + row*10) line[dx/8] = ink[y/10];
    }
  }, '00:00');
  for (let peak = 0; peak < PhoneRain.heads; peak++) {
    const [r,g,b] = Buffer.from(ink[PhoneRain.clockInk + peak], 'hex');
    assert.ok(g > r && g >= 235 && b >= 120 && r-b <= 36, 'bright green tip without yellow');
    const tip = rgb565(ink[peak]);
    if (peak) assert.ok(tip < rgb565(ink[peak-1]));
    assert.ok(tip <= rgb565(ink[PhoneRain.clockInk + peak]));
  }
  for (const shade of ink.slice(PhoneRain.clockInk + PhoneRain.heads)) {
    const [r,g,b] = Buffer.from(shade, 'hex');
    assert.equal(r, Math.round(g * 157/255));
    assert.equal(b, Math.round(g * 115/255));
  }
  // A tip energises only a stroke. The holes in 00:00 and the
  // surrounding cells keep the ordinary tip brightness.
  for (const col of [2,3,5,6,8,9,11,12,17,18,20,21,23,24,26,27])
    assert.equal(line[col], ink[PhoneRain.clockInk]);
  for (const col of [0,1,4,7,10,13,14,15,16,19,22,25,28,29]) assert.equal(line[col], ink[0]);
});

test('a connected strip peels off, fades and refills on both panels', () => {
  for (const cover of [false,true]) {
    const rain = new PhoneRain(30,26), base = cover ? 14 : 15;
    rain.start(0);
    rain.tile = {};
    const grid = Array.from({length:30}, () => Array(26));
    const ctx = {
      clearRect() { for (const column of grid) column.fill(null); },
      drawImage(tile,x,y,w,h,dx,dy) {
        grid[dx/w][(dy-(cover ? 0 : 28))/h] = {sign:x/w, ink:y/h};
      }
    };
    let source, released, followed = false, refilled = false;
    for (let ms = 0; ms < 6000; ms += 66) {
      rain.move(ms);
      rain.drawHome(ctx, '09:41', cover);
      const {col,born} = rain.drip;
      if (!released && col >= 0) {
        assert.ok(ms >= 1100);
        const c = rain.columns[col];
        const head = grid[col][base];
        assert.ok(c.glow[base] >= PhoneRain.clockInk+PhoneRain.heads);
        assert.ok(c.greenInk[base+7] < PhoneRain.heads);
        assert.equal(head.sign, c.sign[base]);
        assert.equal(head.ink, PhoneRain.clockInk + c.greenInk[base+7]);
        source = col;
        const n = rain.drip.count;
        assert.ok(n === 2 || n === 3);
        const strip = grid[col].slice(base-n+1,base+1);
        assert.deepEqual(strip.map(item => item.sign), Array.from(c.sign.slice(base-n+1,base+1)));
        released = {strip,born,n,previous:65536};
      }
      if (!released) continue;
      const {strip,n} = released;
      const age = (ms - released.born)/66;
      if (age <= 7) {
        const tip = base+PhoneRain.dripPath[age];
        assert.deepEqual(grid[source].slice(tip-n+1,tip+1),strip);
        if (age === 7) followed = true;
      }
      const fade = age - 2*n;
      if (fade < 0) continue;
      if (fade < 4) {
        const after = grid[source][base];
        assert.equal(after.sign, strip[n-1].sign);
        const brightness = rgb565(ink[after.ink]);
        assert.ok(brightness < released.previous);
        released.previous = brightness;
        continue;
      }
      if (fade === 4) assert.equal(grid[source][base], null);
      if (grid[source][base]) {
        assert.ok(rain.columns[source].greenInk[base] < PhoneRain.heads);
        refilled = true;
        break;
      }
    }
    assert.ok(followed && refilled);
  }
});
