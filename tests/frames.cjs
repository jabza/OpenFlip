// Check the frames that the ARM shell drew, then write a PNG of each.
const fs = require('node:fs');
const path = require('node:path');
const assert = require('node:assert/strict');
const {execFileSync} = require('node:child_process');
const folder = process.argv[2] || 'out/frames';
const read = name => fs.readFileSync(path.join(folder, name + '.rgb565'));
const names = fs.readdirSync(folder).filter(f => f.endsWith('.rgb565')).map(f => f.slice(0, -7));
for (const name of names)
  assert.equal(read(name).length, 240 * (name.startsWith('cover-') ? 240 : 320) * 2, name);
assert.deepEqual(read('stopwatch'), read('restored'), 'a call must leave no trace on the app below it');

// The bootloader shows the last start frame, so its mark and caption may not move.
const mark = (pixels, name) => {
  for (let y = 0; y < 56; ++y) for (let x = 0; x < 84; ++x) {
    const start = Math.min(y, 55 - y), on = (x >= start && x < start + 8) || (y >= 48 && x >= 44);
    assert.equal(pixels.readUInt16LE(2 * ((110 + y) * 240 + 78 + x)), on ? 0xffff : 0, `${name} mark at ${x},${y}`);
  }
};
const splash = read('splash');
mark(splash, 'splash');
const typed = names.filter(n => n.startsWith('type-')).sort();
assert.ok(typed.length > 18);
typed.forEach((name, i) => {
  const step = read(name), column = 59 + 7 * Math.min(i, 18);
  assert.ok(step.subarray(0, 280*480).equals(splash.subarray(0, 280*480)), name + ' mark stays fixed');
  if (i <= 18) assert.equal(step.readUInt16LE(2 * (288*240 + column)), 0xffff, 'cursor follows character ' + i);
  assert.ok(step.subarray(310*480).every(byte => !byte), name + ' clear bottom margin');
});
execFileSync('python3', [path.join(__dirname, '../scripts/frame-png.py'), folder]);
console.log(`Verified ${names.length} frames`);
