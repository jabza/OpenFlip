const {test} = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');

const {PhoneRain, ink, digits} = vm.runInNewContext(
  ['brand.js', 'rain.js'].map(name => fs.readFileSync('simulator/' + name, 'utf8')).join('\n') +
  '\n;({PhoneRain, ink:OPENFLIP_MATRIX.ink, digits:OPENFLIP_MATRIX.digits})');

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
  assert.ok(Math.min(...periods) >= 70 && Math.max(...periods) <= 118);
  const meanRate = periods.reduce((sum, ms) => sum + 1000/ms, 0) / periods.length;
  assert.ok(meanRate > 11 && meanRate < 11.5, 'seeded mean rows per second');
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
  assert.equal(Math.max(...peaks), 63);
  assert.ok(Math.min(...peaks) >= 60, 'all four bright tips survive RGB565');
});

test('every stream has three progressively dimmer head signs before the body', () => {
  const rain = new PhoneRain(30,26);
  rain.start(0);
  const c = rain.columns[0];
  for (let peak = 0; peak < PhoneRain.heads; peak++) {
    c.peak = peak;
    c.age = 0;
    let previous = 64;
    for (let offset = 0; offset < 4; offset++) {
      rain.feed(c, 0);
      const kind = c.greenInk[0];
      if (offset < 3) assert.equal(kind, offset * PhoneRain.heads + peak);
      else assert.ok(kind >= PhoneRain.body && kind < PhoneRain.clockInk);
      const light = (rgb565(ink[kind]) >> 5) & 63;
      assert.ok(light < previous);
      previous = light;
    }
  }
});

test('extra character swaps affect settled clock signs without changing light or timing', () => {
  const rain = new PhoneRain(30,26), control = new PhoneRain(30,26);
  const ctx = { clearRect() {}, drawImage() {} };
  for (const layer of [rain,control]) {
    layer.tile = {};
    layer.start(0);
  }
  let extra = 0;
  for (let ms = 0; ms < 10000; ms += 66) {
    // Reset just the control letters to isolate changes during this step.
    for (const [i,c] of control.columns.entries()) {
      c.clockRows = 0;
      c.sign.set(rain.columns[i].sign);
    }
    rain.move(ms);
    control.move(ms);
    rain.columns.forEach((c,i) => {
      const other = control.columns[i];
      assert.equal(c.due, other.due);
      assert.deepEqual(c.glow, other.glow);
      assert.deepEqual(c.greenInk, other.greenInk);
      for (let r = 0; r < rain.rows; r++) if (c.sign[r] !== other.sign[r]) {
        assert.ok(c.clockRows & (1 << r));
        assert.ok(c.greenInk[r] >= PhoneRain.body && c.glow[r] >= PhoneRain.clockInk+PhoneRain.heads);
        extra++;
      }
    });
    rain.drawHome(ctx, '09:41');
  }
  assert.ok(extra > 10 && extra < 60);
});

test('clock hits use the four stream greens and settled glyphs vary without flicker', () => {
  for (let peak = 0; peak < PhoneRain.heads; peak++) {
    assert.equal(rgb565(ink[peak]), rgb565(ink[PhoneRain.clockInk+peak]));
    const [r,g,b] = Buffer.from(ink[peak], 'hex');
    assert.ok(g >= 240 && g - r >= 90 && r > b && r - b <= 56);
  }
  for (let level = 0; level < 5; ++level) {
    const samples = Array.from({length:8}, (_,sign) => PhoneRain.texture(level,4,2,sign));
    assert.ok(new Set(samples).size >= 2);
    assert.ok(samples.every(v => v >= 0 && v <= 4 && Math.abs(level-v) <= 1));
  }
});

test('digit edges face the upper left and all five shades survive RGB565', () => {
  const zero = digits[0];
  assert.equal(PhoneRain.light(zero, 8, 0), 4);
  assert.equal(PhoneRain.light(zero, 16, 3), 3);
  assert.equal(PhoneRain.light(zero, 8, 3), 1);
  assert.equal(PhoneRain.light(zero, 2, 6), 0);
  const base = ink[PhoneRain.clockInk + 12];
  const levels = [0,1,2,3,4].map(shade => rgb565(PhoneRain.tint(base, shade)));
  assert.equal(levels[2], rgb565(base));
  for (let i = 1; i < levels.length; i++) assert.ok(levels[i] > levels[i-1]);
});

test('shimmer moves a few settled characters one pixel, never a head or a drip', () => {
  for (const cover of [false,true]) {
    const rain = new PhoneRain(30,26);
    rain.start(0);
    rain.shades = [0,1,2,3,4];
    rain.tile = 2;
    const directions = new Set();
    let settled = 0, shifted = 0;
    const ctx = {
      clearRect() {},
      drawImage(tile, sx, sy, w, h, x, y) {
        const col = Math.round(x/w), row = Math.round((y-(cover ? 0 : 28))/h);
        const dx = x - col*w, dy = y - (cover ? 0 : 28) - row*h;
        const c = rain.columns[col];
        if (!(c.clockRows & (1 << row))) {
          assert.equal(tile, 2);
          assert.equal(Math.abs(dx) + Math.abs(dy), 0);
          return;
        }
        settled++;
        if (!dx && !dy) return;
        assert.equal(Math.abs(dx) + Math.abs(dy), 1);
        assert.ok(sy/h >= PhoneRain.clockInk + PhoneRain.heads + 6);
        assert.equal(sx/w, c.sign[row]);
        assert.equal(sy/h, c.glow[row]);
        directions.add(dx + ',' + dy);
        shifted++;
      }
    };
    for (let ms = 0; ms < 12000; ms += 66) {
      rain.move(ms);
      rain.drawHome(ctx, '09:41', cover);
    }
    assert.equal(directions.size, 4);
    assert.ok(shifted > settled/20 && shifted < settled/6);
    rain.falling = true;
    const before = shifted;
    rain.drawHome(ctx, '09:41', cover);
    assert.equal(shifted, before);
  }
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
        // Count lit signs behind the tip, excluding clock cells and dim tails.
        if (kind < PhoneRain.heads || kind >= PhoneRain.body+3) return;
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
  layer.shades = [0,1,2,3,4];
  layer.tile = 2;
  const lengths = new Set(), intervals = new Set(), gaps = new Set();
  const green = layer.shades.map(level =>
    ink.map(colour => (rgb565(PhoneRain.tint(colour, level)) >> 5) & 63));
  let frames = 0, visibleRain = 0, brightClock = 0;
  let cells, highlights, low = 780, high = 0, dim = 780, bright = 0;
  const ctx = {
    clearRect() { cells = highlights = 0; frames++; },
    drawImage(tile, x, y) {
      cells++;
      // Count visible tips and tails separately from the clock. A dim
      // character can remain occupied well after it fades.
      const kind = y/10;
      if (kind >= PhoneRain.clockInk) {
        highlights++;
        if (green[tile][kind] >= 42) brightClock++;
      } else if (green[tile][kind] >= 12) visibleRain++;
    }
  };
  for (let ms = 0; ms < 300000; ms += 66) {
    layer.move(ms);
    lengths.add(layer.columns[5].green);
    intervals.add(layer.columns[5].span);
    gaps.add(layer.columns[5].span - layer.columns[5].len);
    layer.drawHome(ctx, '09:41');
    low = Math.min(low, cells);
    high = Math.max(high, cells);
    dim = Math.min(dim, highlights);
    bright = Math.max(bright, highlights);
  }
  t.diagnostic(`Occupied cells ${low}–${high} of 780, highlighted ${dim}–${bright} at 09:41`);
  assert.ok(low > 680 && high < 770 && high-low < 74);
  assert.ok(dim >= 30 && dim <= 54 && bright >= 73, 'let strokes vanish between passes');
  t.diagnostic(`Visible rain signs per frame: ${(visibleRain/frames).toFixed(1)}`);
  assert.ok(visibleRain/frames > 234 && visibleRain/frames < 251, 'leave space around the time');
  t.diagnostic(`Bright clock signs per frame after shading: ${(brightClock/frames).toFixed(1)}`);
  assert.ok(brightClock/frames > 47 && brightClock/frames < 53, 'brighten the middle of each reveal');
  assert.ok(gaps.has(0) && gaps.has(1) && gaps.has(6), 'mix close arrivals with occasional pauses');
  assert.ok(Math.min(...intervals) <= 15 && Math.max(...intervals) >= 27, 'vary the interval between heads');
  assert.ok(lengths.size > 10 && Math.min(...lengths) === 4 && Math.max(...lengths) >= 20);
});

function rgb565(value) {
  const [r,g,b] = Buffer.from(value, 'hex');
  return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
}

test('a head reveals the clock, dims immediately and returns to plain rain before the gap', () => {
  const layer = new PhoneRain(30,26);
  layer.start(0);
  layer.tile = {};
  const c = layer.columns[2]; // left stroke of the zero in 09:41
  for (let peak = 0; peak < PhoneRain.heads; peak++) for (let len = PhoneRain.minTrail; len <= PhoneRain.maxTrail; len++) {
    c.peak = peak;
    c.age = 0;
    c.len = len;
    c.span = len+2;
    const reach = len - Math.floor(len/4);
    let lastGreen = 64;
    for (let behind = 0; behind < c.span; behind++) {
      layer.feed(c, 11);
      let light = 0;
      layer.drawHome({
        clearRect() {},
        drawImage(tile, x, y, width, height, destX, destY) {
          if (Math.round(destX/8) === 2 && Math.round((destY-28)/10) === 11)
            light = rgb565(ink[y/10]);
        }
      }, '09:41');
      const green = (light >> 5) & 63;
      if (behind === 0) assert.equal(light, rgb565(ink[PhoneRain.clockInk + peak]));
      if (behind === 1) assert.ok(lastGreen - green >= 3, 'visible first step');
      if (behind === Math.floor(reach/2))
        assert.ok(green >= 47 && green <= 50, 'keep a readable midtone halfway through the reveal');
      if (behind === Math.floor(3*reach/4)) assert.ok(green <= 43);
      if (behind === reach-1) assert.equal(light, rgb565(ink.at(-1)));
      if (behind >= len) assert.equal(light, 0);
      else if (behind >= reach) {
        assert.equal(light, rgb565(ink[c.greenInk[11]]));
        assert.equal(c.clockRows & (1 << 11), 0);
      } else assert.ok(green < lastGreen, 'green fades on every step');
      lastGreen = green;
    }
  }
});

test('colon dots linger to the end of the trail with a black row between them', () => {
  for (const cover of [false, true]) {
    const rain = new PhoneRain(30,26);
    rain.start(0);
    rain.tile = {};
    const gap = cover ? 11 : 12;
    const cells = new Map();
    const ctx = {
      clearRect() { cells.clear(); },
      drawImage(tile, x, y, w, h, dx, dy) {
        const col = Math.round(dx/w), row = Math.round((dy-(cover ? 0 : 28))/h);
        if (col === 14 || col === 15) cells.set(col*100 + row, y/h);
      }
    };
    for (const len of [PhoneRain.minTrail, PhoneRain.maxTrail]) {
      for (let age = 0; age <= len; age++) {
        for (const col of [14,15]) {
          const c = rain.columns[col];
          // Force a full-bright tip into the spacer, even in the tail.
          c.greenInk[gap] = 0;
          c.glow[gap] = PhoneRain.clockInk;
          for (const row of [gap-1,gap+1]) {
            Object.assign(c, {len, age, peak:0, span:len+1});
            rain.feed(c, row);
          }
        }
        rain.drawHome(ctx, '09:41', cover);
        for (const col of [14,15]) {
          const centre = col*100 + gap;
          assert.ok(!cells.has(centre));
          for (const key of [centre-1,centre+1]) {
            if (!age) assert.equal(cells.get(key), PhoneRain.clockInk);
            else if (age === len) assert.ok(!cells.has(key));
            else if (age === len-1) assert.equal(cells.get(key), ink.length-1);
            else assert.ok(cells.get(key) >= PhoneRain.clockInk + PhoneRain.heads);
          }
        }
        rain.drawHome(ctx, null, cover);
        for (const col of [14,15]) assert.equal(cells.get(col*100 + gap), 0);
      }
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
  // Compare channels after handset quantisation. Packed RGB565 values
  // sort primarily by red, which cannot tell us if the tip is brighter.
  const green = kind => (rgb565(ink[kind]) >> 5) & 63;
  const body = green(PhoneRain.body);
  for (let peak = 0; peak < PhoneRain.heads; peak++) {
    const hit = PhoneRain.clockInk + peak;
    assert.equal(ink[peak], ink[hit], 'tip colour must not change as it crosses a digit');
    const pixel = rgb565(ink[peak]);
    const red = (pixel >> 11) / 31, blue = (pixel & 31) / 31;
    assert.ok(green(peak)/63 - red >= 0.40, 'retain a saturated green tip');
    assert.ok(red > blue && red-blue <= 0.10, 'match the slightly warm clock green');
    if (peak) assert.ok(green(peak) < green(peak-1));
    assert.ok(green(peak) - body >= 36, 'separate even the dimmest head from the brightest trail');
  }
  // Even the brightest facet must keep a green afterglow.
  const trail = ink.slice(PhoneRain.clockInk + PhoneRain.heads);
  for (const [i,shade] of trail.entries()) {
    const [r,g,b] = Buffer.from(shade, 'hex');
    assert.ok(g > r && r > b && r-b <= 26, 'green afterglow without a blue cast');
    if (i >= 6) assert.ok(r/g < 0.44 && b/g < 0.34, 'saturated green midtones');
    for (let level = 0; level < 5; level++) {
      const pixel = rgb565(PhoneRain.tint(shade, level));
      assert.ok((pixel >> 11) >= (pixel & 31), 'no blue cast after RGB565 conversion');
    }
  }
  // A tip energises only a stroke. The holes in 00:00 and the
  // surrounding cells keep the ordinary tip brightness.
  for (const col of [2,3,5,6,8,9,11,12,17,18,20,21,23,24,26,27])
    assert.equal(line[col], ink[PhoneRain.clockInk]);
  for (const col of [0,1,4,7,10,13,16,19,22,25,28,29]) assert.equal(line[col], ink[0]);
  for (const col of [14,15]) assert.equal(line[col], undefined, 'a tip cannot fill the colon gap');
});

test('a connected strip peels off, fades and refills on both panels', () => {
  let darkGap = false, immediateRefill = false, interrupted = false, fullFade = false;
  // Long pause, empty tail during the fade, and a closely following head.
  for (const cover of [false,true]) for (const start of [0,26,110]) {
    const rain = new PhoneRain(30,26), base = cover ? 14 : 15;
    rain.start(start);
    rain.tile = {};
    const grid = Array.from({length:30}, () => Array(26));
    const ctx = {
      clearRect() { for (const column of grid) column.fill(null); },
      drawImage(tile,x,y,w,h,dx,dy) {
        grid[Math.round(dx/w)][Math.round((dy-(cover ? 0 : 28))/h)] = {sign:x/w, ink:y/h};
      }
    };
    let source, released, followed = false, refilled = false;
    for (let ms = start; ms < start + 6000; ms += 66) {
      rain.move(ms);
      rain.drawHome(ctx, '09:41', cover);
      const {col,born} = rain.drip;
      if (!released && col >= 0) {
        assert.ok(ms - start >= 1100);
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
        if (!rain.columns[source].glow[base]) {
          // A gap in the rain always wins, even during an afterimage.
          assert.equal(after, null);
          interrupted = true;
          continue;
        }
        assert.equal(after.sign, strip[n-1].sign);
        const brightness = rgb565(ink[after.ink]);
        assert.ok(brightness < released.previous);
        released.previous = brightness;
        if (fade === 3) fullFade = true;
        continue;
      }
      // A close pair can put the next head on the first frame after
      // the four-step afterimage. Until it arrives the gap must be black.
      const next = rain.columns[source].greenInk[base];
      if (next >= PhoneRain.heads) {
        assert.equal(grid[source][base], null);
        darkGap = true;
        continue;
      }
      assert.equal(grid[source][base].ink, PhoneRain.clockInk + next);
      if (fade === 4) immediateRefill = true;
      refilled = true;
      break;
    }
    assert.ok(followed && refilled);
  }
  assert.ok(darkGap && immediateRefill && interrupted && fullFade);
});
