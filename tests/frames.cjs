// Convert LVGL's raw RGB565 test display to standalone PNGs using Node's built-ins.
const fs = require('node:fs');
const path = require('node:path');
const zlib = require('node:zlib');
const assert = require('node:assert/strict');
const folder = process.argv[2] || 'out/frames';
const read = name => fs.readFileSync(path.join(folder, name + '.rgb565'));
const caption = read('splash');
for (let i = 0; i <= 18; ++i) {
  const step = read('type-' + String(i).padStart(2,'0'));
  assert.equal(step.readUInt16LE(2*(288*240 + 59 + 7*i)), 0xffff, 'cursor follows character ' + i);
  assert.ok(step.subarray(0, 280*240*2).equals(caption.subarray(0,280*240*2)), 'Prompt stays fixed');
  assert.ok(step.subarray(310*240*2).every(byte=>byte===0), 'clear bottom margin');
}
assert.deepEqual(read('tools'), read('restored'), 'restored selection must be pixel-identical');
const {icons, tools} = require('../simulator/web-tools.js');
const accent = require('../simulator/model.js').themes[0].accent;
const [red, green, blue] = Buffer.from(accent.slice(1), 'hex');
const badge = ((red >> 3) << 11) | ((green >> 2) << 5) | (blue >> 3);
for (const [name, icon] of [...tools.map(tool => [tool.id,tool.icon]), ['browser','globe']]) {
  const frame = read(name);
  for (let y = 0; y < 42; y++) for (let x = 0; x < 63; x++) {
    const pixel = frame.readUInt16LE(2 * ((82 + y) * 240 + 88 + x));
    const rows = icons[icon], scale = 42 / rows.length;
    const left = Math.ceil((63 - scale * rows[0].length) / 2);
    assert.equal(pixel, rows[Math.floor(y / scale)][Math.floor((x - left) / scale)] === '#' ? badge : 0, name);
  }
}
// Compare ARM output with the browser's actual drawing decisions. Keep the
// LVGL date and status text out of the comparison.
const {PhoneRain, marks, ink, logo} = require('node:vm').runInNewContext(
  ['brand.js', 'rain.js'].map(file => fs.readFileSync('simulator/' + file, 'utf8')).join('\n') +
  '\n;({PhoneRain,logo:OPENFLIP_LOGO,...OPENFLIP_MATRIX})');
for (const [theme,name] of ['home','one-bit','minimal'].entries()) {
  const frame = read(name);
  const [r,g,b] = Buffer.from(require('../simulator/model.js').themes[theme].accent.slice(1), 'hex');
  const tint = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
  const left = 3 + Math.floor((24 - Math.max(...logo.map(row => row.length))) / 2);
  const top = 5 + Math.floor((16 - logo.length) / 2);
  logo.forEach((row, y) => [...row].forEach((ch, x) => {
    if (ch !== ' ') assert.equal(frame.readUInt16LE(2*((top+y)*240+left+x)), tint, name+' status mark');
  }));
}
const palette = ink.map(hex => {
  const [r,g,b] = Buffer.from(hex, 'hex');
  return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
});
const rain = new PhoneRain(30,26);
rain.shades = [0,1,2,3,4];
rain.tile = 2;
const shaded = rain.shades.map(level => ink.map(hex => {
  const [r,g,b] = Buffer.from(PhoneRain.tint(hex, level), 'hex');
  return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
}));
rain.start(0);
for (const [name, ms] of [['home',0], ['rain',2442], ['cover-home',2442], ['cover-rain',2574]]) {
  const actual = read(name), expected = Buffer.alloc(actual.length);
  const cover = name.startsWith('cover-'), end = cover ? 240 : 288;
  rain.move(ms);
  rain.drawHome({
    clearRect() {},
    drawImage(tile, sx, sy, w, h, x, y) {
      const kind = sy/h, colour = shaded[tile][kind], mark = marks[sx/w];
      const phase = kind - PhoneRain.clockInk, bold = phase >= 0;
      const head = kind < PhoneRain.heads || (bold && phase < PhoneRain.heads);
      if (bold && phase < 10) {
        const edge = palette[head ? 2*PhoneRain.heads + phase :
          PhoneRain.body + 1 + Math.floor((phase-PhoneRain.heads)/2)];
        for (let j = 0; j < 7; j++) for (let i = 0; i < 5; i++) {
          if (!(mark[j] & (16 >> i))) continue;
          for (let v = 0; v < (head ? 2 : 1); v++) for (let u = 0; u < 2; u++) {
            const p = 2*((y+j+1+v)*240 + x+i+1+u);
            for (const off of [-480,-2,2,480]) expected.writeUInt16LE(edge, p+off);
          }
        }
      }
      for (let j = 0; j < 7; j++) for (let i = 0; i < 5; i++)
        if (mark[j] & (16 >> i)) {
          const offset = 2*((y+j+1)*240+x+i+1);
          expected.writeUInt16LE(colour, offset);
          if (bold) expected.writeUInt16LE(colour, offset+2);
          if (head) {
            expected.writeUInt16LE(colour, offset+480);
            if (bold) expected.writeUInt16LE(colour, offset+482);
          }
        }
    }
  }, '09:41', cover);
  for (let y = cover ? 0 : 28; y < end; y++) for (let x = 0; x < 240; x++) {
    const offset = (240*y+x)*2;
    const gap = cover ? 110 : 148;
    if (x >= 112 && x < 128 && y >= gap && y < gap+10)
      assert.equal(actual.readUInt16LE(offset), 0, name + ' lit colon gap');
    if (actual.readUInt16LE(offset) !== expected.readUInt16LE(offset)) {
      assert.fail(`${name} rain at (${x},${y}) differs from simulator`);
    }
  }
  if (!cover) {
    let date = 0;
    for (let y = 292; y < 312; y++) for (let x = 64; x < 176; x++)
      if (actual.readUInt16LE(2*(y*240+x))) date++;
    assert.ok(date > 80, name + ' bottom date missing');
  }
}
const u32 = n => {
  const b = Buffer.alloc(4);
  b.writeUInt32BE(n >>> 0);
  return b;
};
function chunk(tag, data) {
  const bytes = Buffer.concat([Buffer.from(tag), data]);
  let crc = 0xffffffff;
  for (const byte of bytes) {
    crc ^= byte;
    for (let n = 0; n < 8; ++n) crc = (crc >>> 1) ^ ((crc & 1) ? 0xedb88320 : 0);
  }
  return Buffer.concat([u32(data.length), bytes, u32(~crc)]);
}
for (const name of ['splash','splash-start','splash-typing','cover-splash','cover-home','probe','home','rain','tools','cover-call','call','one-bit','minimal','minimal-tools','camera','restored','whatsapp-tools','uber-tools',...tools.map(t => t.id),'browser']) {
  const pixels = read(name);
  const width = 240;
  const height = name.startsWith('cover-') ? 240 : 320;
  assert.equal(pixels.length, width * height * 2);
  if (name.startsWith('splash') || name === 'cover-splash') {
    assert.equal(pixels.subarray((height - 10)*width*2).some(Boolean), false, 'no splash scrollbar');
    // Check the full mark. Adjacent rows overlap even at the tip.
    const cover = height === 240;
    const scale = cover ? 3 : 4, w = 21 * scale, h = 14 * scale;
    const top = ((cover ? 204 : 276) - h) / 2;
    const left = Math.floor((width - w) / 2);
    for (let y = 0; y < h; ++y) {
      const start = Math.min(y, h - 1 - y);
      for (let x = 0; x < w; ++x) {
        const stroke = x >= start && x < start + 2 * scale;
        const bar = y >= 12 * scale && x >= 11 * scale;
        assert.equal(pixels.readUInt16LE(((top+y)*width + left+x)*2), stroke || bar ? 0xffff : 0,
          name + ' mark at ' + x + ',' + y);
      }
    }
    const cursor = name === 'splash-start' ? 59 : name === 'splash-typing' ? 115 : 185;
    assert.equal(pixels.readUInt16LE(((height-32)*width + cursor)*2), 0xffff, 'white cursor near bottom');
    assert.equal(pixels.readUInt16LE(((height-10)*width + 185)*2), 0, 'clear bottom margin');
  }
  const stride = 1 + width * 3;
  const rgb = Buffer.alloc(stride * height);
  for (let y = 0; y < height; y++) {
    for (let x = 0; x < width; x++) {
      const p = pixels.readUInt16LE(2 * (width * y + x));
      const dst = y * stride + 1 + 3 * x;
      rgb[dst] = Math.round(255 * (p >> 11) / 31);
      rgb[dst+1] = Math.round(255 * ((p >> 5) & 63) / 63);
      rgb[dst+2] = Math.round(255 * (p & 31) / 31);
      if (name.endsWith('splash')) {
        assert.ok(Math.abs(rgb[dst] - rgb[dst+1]) <= 8 && rgb[dst] === rgb[dst+2], 'neutral splash');
      }
    }
  }
  const header = Buffer.concat([u32(width),u32(height),Buffer.from([8,2,0,0,0])]);
  const png = Buffer.concat([Buffer.from('89504e470d0a1a0a','hex'),chunk('IHDR',header),
    chunk('IDAT', zlib.deflateSync(rgb)),chunk('IEND',Buffer.alloc(0))]);
  fs.writeFileSync(path.join(folder, name + '.png'), png);
}
console.log('Verified ARM display dimensions and pixel-identical return from call');
