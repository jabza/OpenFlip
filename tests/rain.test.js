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
    const before = a.columns.map(c => ({head:c.head, sign:c.sign.slice()}));
    const print = b.columns.map(c => c.sign.slice());
    a.move(now);
    b.move(now);
    for (const [i, c] of a.columns.entries()) {
      const old = before[i], p = b.columns[i];
      assert.equal(c.head, p.head);
      if (c.head === old.head) {
        assert.deepEqual(c.sign, old.sign);
        continue;
      }
      assert.equal(c.head, (old.head + 1) % c.span);
      let turned = 0, replaced = 0;
      for (let row = 1; row < 26; row++) {
        if (c.sign[row] !== old.sign[row-1]) turned++;
        if (row % p.span !== p.head && p.sign[row] !== print[i][row]) replaced++;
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
  let cells, highlights, low = 780, high = 0, dim = 780, bright = 0;
  const ctx = {
    clearRect() { cells = highlights = 0; },
    drawImage(tile, x, y) {
      cells++;
      if (y >= 60) highlights++;
    }
  };
  for (let ms = 0; ms < 300000; ms += 66) {
    layer.move(ms);
    layer.drawHome(ctx, '09:41');
    low = Math.min(low, cells);
    high = Math.max(high, cells);
    dim = Math.min(dim, highlights);
    bright = Math.max(bright, highlights);
  }
  t.diagnostic(`Occupied cells ${low}–${high} of 780, highlighted ${dim}–${bright} at 09:41`);
  assert.ok(low > 600 && high < 740 && high-low < 74);
  assert.ok(dim > 30 && bright > 50);
});

test('a clock sign fades one level per advance, then disappears in the gap', () => {
  const layer = new PhoneRain(30,26);
  layer.start(0);
  layer.tile = {};
  const c = layer.columns[14]; // upper colon dot, inner row eleven
  for (const len of [16, 17, 18]) {
    c.len = len;
    c.span = len+2;
    let last = 256;
    for (let behind = 0; behind < c.span; behind++) {
      c.head = (11+behind) % c.span;
      let light = 0;
      layer.drawHome({
        clearRect() {},
        drawImage(tile, x, y, width, height, destX, destY) {
          if (destX === 14*8 && destY === 28+11*10)
            light = parseInt(ink[y/10].slice(0,2), 16) >> 3;
        }
      }, '09:41');
      if (behind === 0) assert.equal(light, 31);
      if (behind < len * 0.7) assert.ok(light >= 18, 'retain a bright highlight through most of each trail');
      if (behind >= len) assert.equal(light, 0);
      else assert.ok(light < last, 'even the RGB565 red component fades at every step');
      last = light;
    }
  }
});
