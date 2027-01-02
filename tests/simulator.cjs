// Press through the page that "scripts/simulator.py --page out/simulator.html" wrote.
const assert = require('node:assert/strict');
const { createHash } = require('node:crypto');
const path = require('node:path');
const { pathToFileURL } = require('node:url');
const { chromium } = require('playwright');

(async () => {
  const browser = await chromium.launch();
  const page = await browser.newPage({ viewport: { width: 1180, height: 860 } });
  const errors = [];
  page.on('pageerror', e => errors.push(e.message));
  page.on('request', r => { if (!/^(file|data|blob):/.test(r.url())) errors.push(r.url()); });
  await page.clock.setFixedTime(new Date('2027-01-01T09:41:00Z'));
  await page.goto(pathToFileURL(path.resolve(process.argv[2] || 'out/simulator.html')).href);
  const screen = async () => {
    await page.waitForTimeout(60);
    return createHash('sha1').update(await page.evaluate(() => document.getElementById('screen').toDataURL())).digest('hex');
  };
  // The phone network, or a passing line, takes a moment.
  const becomes = async (wanted, message) => {
    for (let i = 0; i < 100 && await screen() !== wanted; ++i);
    assert.equal(await screen(), wanted, message);
  };
  const press = async (...keys) => { for (const key of keys) await page.keyboard.press(key); return screen(); };

  await page.waitForTimeout(2200); // The start screen
  await page.click('#themes button:nth-child(3)'); // Stands still, so that pictures compare
  // The first start: another language changes the page, then Wi-Fi, a city and no PIN.
  const hello = await screen();
  assert.notEqual(await press('ArrowDown'), hello);
  assert.equal(await press('ArrowUp'), hello);
  await press('e', 'e', 'e', 'e', 'e'); // The right softkey alone leads through it
  const home = await screen();
  const tools = await press('Enter');
  assert.notEqual(tools, home);
  assert.equal(await press('ArrowDown', 'ArrowUp'), tools);

  // A call and the lid leave the tool as it was.
  await press('i');
  await page.waitForTimeout(600); // Until then a key was meant for the page before
  assert.notEqual(await press('a'), tools);
  await press('Escape');
  await becomes(tools, 'The tool is as it was after a call');
  const cover = await press('f');
  assert.equal(await page.evaluate(() => document.getElementById('screen').height / document.getElementById('screen').width), 1);
  assert.equal(await press('5'), cover, 'The keypad is inside the closed phone');
  assert.equal(await press('f'), tools);

  // The envelope key opens Messages.
  await press('Escape');
  const before = await screen();
  assert.notEqual(await press('s'), before);
  assert.equal(await press('Escape'), before);

  // Holding the side button switches the torch, also with the phone closed. A short press doesn't.
  const torch = () => page.evaluate(() => document.getElementById('state').textContent === 'The torch is on.');
  const hold = async ms => {
    await page.keyboard.down('t');
    await page.waitForTimeout(ms);
    await page.keyboard.up('t');
    return torch();
  };
  assert.equal(await hold(100), false);
  assert.equal(await hold(900), true);
  await press('f');
  assert.equal(await hold(900), false);
  await press('f');

  // End goes Home at once. Held for three seconds it asks about the power, and Back cancels.
  const rest = await press('Enter', 'Escape');
  await page.keyboard.down('Escape');
  await page.waitForTimeout(2500);
  assert.equal(await screen(), rest);
  await page.waitForTimeout(700);
  const ask = await screen();
  assert.notEqual(ask, rest);
  await page.keyboard.up('Escape');
  assert.equal(await screen(), ask);
  assert.equal(await press('Backspace'), rest);

  // A digit shows while its key is still down. Held, a 0 becomes a plus.
  await press('Escape');
  await page.keyboard.down('0');
  const zero = await screen();
  assert.notEqual(zero, home);
  await page.waitForTimeout(600);
  assert.notEqual(await screen(), zero, 'A held 0 becomes a plus');
  await page.keyboard.up('0');

  // A ride shows on Home until it's over.
  await press('Escape');
  const calm = await screen(), steps = new Set();
  for (let i = 0; i < 6; ++i) steps.add(await press('r'));
  await page.waitForTimeout(5100);
  assert.ok(steps.size === 6 && !steps.has(calm));
  assert.equal(await press('r'), calm);

  // A message, then a PIN that survives a reload and opens with the right digits only.
  await press('Escape');
  assert.notEqual(await press('m'), home);
  await press('ArrowUp', ...Array(5).fill('ArrowDown'), 'Enter', 'Enter', ...'2580', 'Enter', ...'2580', 'Enter', 'Escape');
  await page.reload();
  await page.waitForTimeout(2200);
  const locked = await screen();
  assert.notEqual(locked, home);
  assert.notEqual(await press('Enter', ...'1111', 'Enter'), home);
  await page.waitForTimeout(1500);
  assert.equal(await press(...'2580'), home); // The last digit opens it

  await page.click('#reset');
  await page.waitForTimeout(2200);
  assert.deepEqual(await page.evaluate(() => Object.keys(localStorage)), []);
  assert.deepEqual(errors, []);
  await browser.close();
  console.log('OPENFLIP_SIMULATOR_OK');
})();
