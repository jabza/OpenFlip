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
  assert.ok(visibleTrail/frames > 165 && visibleTrail/frames < 215, 'keep the rain sparse');
  assert.ok(brightClock/frames > 58, 'retain the brighter part of the clock fade');
  assert.ok(lengths.size > 10 && Math.min(...lengths) === 4 && Math.max(...lengths) >= 20);
});

function rgb565(value) {
  const [r,g,b] = Buffer.from(value, 'hex');
  return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
}

test('clock matches the head, dims immediately and fades to dark green before the gap', () => {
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
      if (behind === 0) assert.equal(light, rgb565(ink[peak]));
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

test('digit interiors soften a passing head, but no shading spans the clock', () => {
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
  for (let peak = 0; peak < PhoneRain.heads; peak++)
    assert.equal(ink[peak], ink[PhoneRain.clockInk + peak]);
  for (const shade of ink.slice(PhoneRain.clockInk)) {
    const [r,g,b] = Buffer.from(shade, 'hex');
    // An equal ratio across the ramp keeps the light lime as it dims.
    assert.equal(r, Math.round(g * 199/255));
    assert.equal(b, Math.round(g * 131/255));
  }
  for (const col of [0,2,7,8,13,14,15,16,22,28,29]) assert.equal(line[col], ink[0]);
  for (const col of [4,10,19,25]) assert.equal(line[col], ink[PhoneRain.heads+2]);
});
