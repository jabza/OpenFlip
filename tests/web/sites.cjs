// The scripts for single sites: what native/web/youtube.js lets YouTube play, and
// where native/web/whatsapp.js starts. Needs Playwright. Chromium plays more than
// the phone, so every refusal here comes from the script.
const assert = require('node:assert/strict');
const { readFileSync } = require('node:fs');
const path = require('node:path');
const { chromium } = require('playwright');

const script = readFileSync(path.join(__dirname, '../../native/web/youtube.js'), 'utf8');
const types = {
  'video/mp4; codecs="avc1.4d4015"; width=426; height=240; framerate=30; bitrate=300000': true,
  'video/mp4; codecs="avc1.42001E, mp4a.40.2"': true,
  'audio/mp4; codecs="mp4a.40.2"': true,
  'audio/webm; codecs="opus"': true,
  'video/mp4; codecs="avc1.4d4015"; width=240; height=426; framerate=30': true,
  'video/mp4; codecs="avc1.4d401e"; width=640; height=360; framerate=30': false,
  'video/mp4; codecs="avc1.4d4015"; width=426; height=240; framerate=60': false,
  'video/mp4; codecs="avc1.640028"': false,
  'video/webm; codecs="vp9"': false,
  'video/webm; codecs="vp09.00.10.08"; width=256; height=144': false,
  'video/mp4; codecs="av01.0.00M.08"': false,
  'video/webm; codecs="vp8, vorbis"': false,
};

(async () => {
  const browser = await chromium.launch();
  const page = await browser.newPage();
  // Chromium here may lack H.264. Then this stands in for an engine that plays all.
  await page.addInitScript(() => {
    MediaSource.isTypeSupported = () => true;
    HTMLMediaElement.prototype.canPlayType = () => 'probably';
    MediaCapabilities.prototype.decodingInfo = async () => ({ supported: true });
  });
  await page.addInitScript(script);
  await page.goto('data:text/html,<div class=html5-video-player><video></video></div>');
  for (const [type, allowed] of Object.entries(types)) {
    assert.equal(await page.evaluate(type => MediaSource.isTypeSupported(type), type), allowed, type);
    assert.equal(await page.evaluate(type => document.createElement('video').canPlayType(type), type),
      allowed ? 'probably' : '', type);
  }
  const info = (contentType, width, height, framerate) => page.evaluate(video => navigator.mediaCapabilities
    .decodingInfo({ type: 'media-source', video }).then(i => i.supported), { contentType, width, height, framerate, bitrate: 1 });
  assert.equal(await info('video/mp4; codecs="avc1.4d4015"', 426, 240, 30), true);
  assert.equal(await info('video/mp4; codecs="avc1.4d401e"', 640, 360, 30), false);
  assert.equal(await info('video/webm; codecs="vp9"', 426, 240, 30), false);
  assert.deepEqual(await page.evaluate(() => new Promise(done => {
    document.querySelector('div').setPlaybackQualityRange = (...range) => done(range);
    document.querySelector('video').dispatchEvent(new Event('loadstart'));
  })), ['small', 'small']);
  // Subtitles for the page's menu: 1 if the film has none, 2 if they are off, 3 if on.
  const subtitles = (id, tracks, turn) => page.evaluate(([id, tracks, turn]) => {
    const video = document.querySelector('video'), player = video.parentElement;
    player.getVideoData = () => ({ video_id: id });
    player.getPlayerResponse = () => tracks && { captions: { playerCaptionsTracklistRenderer: { captionTracks: tracks } } };
    player.isSubtitlesOn = () => player.on;
    player.toggleSubtitles = () => { player.on = !player.on; };
    video.dispatchEvent(new Event(turn ? 'openflip-subtitles-turn' : 'openflip-subtitles', { bubbles: true }));
    return +video.getAttribute('openflip-subtitles');
  }, [id, tracks, turn]);
  assert.equal(await subtitles('a', null), 1);
  assert.equal(await subtitles('b', [{}]), 2);
  assert.equal(await subtitles('b', [{}], true), 3);
  assert.equal(await subtitles('b', [{}]), 3);
  assert.equal(await subtitles('b', [{}], true), 2);
  assert.equal(await subtitles('c', []), 1);

  // WhatsApp: the page with the code until a number is linked, and never in circles.
  const visit = async (linked, back) => {
    const context = await browser.newContext(), chat = await context.newPage();
    const seen = [];
    await chat.route('**/*', route => {
      const where = new URL(route.request().url()).pathname;
      if (where !== '/favicon.ico') seen.push(where);
      const body = where === '/login/' && back ? '<script>location.replace("/")</script>' : '<p>Page';
      return route.fulfill({ contentType: 'text/html', body });
    });
    await chat.goto('https://web.whatsapp.com/robots');
    if (linked) await chat.evaluate(() => localStorage.setItem('last-wid-md', '"0"'));
    seen.length = 0;
    await chat.addInitScript('globalThis.openflip = {};' + readFileSync(path.join(__dirname, '../../native/web/whatsapp.js'), 'utf8'));
    await chat.goto('https://web.whatsapp.com/').catch(() => {});
    await chat.waitForTimeout(400);
    await context.close();
    return seen.join(' ');
  };
  assert.equal(await visit(false, false), '/ /login/');
  assert.equal(await visit(true, false), '/');
  assert.equal(await visit(false, true), '/ /login/ /');
  // Back closes what is open in WhatsApp, and leaves when nothing is.
  const talk = await browser.newPage();
  await talk.setContent('<div id=app></div>');
  await talk.evaluate('globalThis.openflip = {};' + readFileSync(path.join(__dirname, '../../native/web/whatsapp.js'), 'utf8'));
  const list = '<div id=side style="position:fixed;inset:0"><div contenteditable=true></div></div>';
  for (const [inside, open] of [['<canvas></canvas>', false], [list, false], [list + '<div id=main></div>', true],
    [list + '<div style="position:fixed;inset:0">Settings</div>', true], [list + '<div role=menu></div>', true],
    [list.replace('true>', 'true>Anna'), true]])
    assert.equal(await talk.evaluate(html => { app.innerHTML = html; return openflip.opened(); }, inside), open, inside);
  // The ads that come in the same answer as the film, by each way that it arrives.
  const ads = readFileSync(path.join(__dirname, '../../native/web/youtube-ads.js'), 'utf8');
  const tube = await browser.newPage();
  await tube.addInitScript(ads);
  const answer = { videoDetails: { title: 'A film' }, adPlacements: [1], adSlots: [2], playerAds: [3] };
  await tube.route('https://m.youtube.test/**', route => route.request().url().endsWith('/player')
    ? route.fulfill({ json: { ...answer, playerResponse: answer } })
    : route.fulfill({ contentType: 'text/html', body: `<script>var ytInitialPlayerResponse = ${JSON.stringify(answer)};</script>` }));
  await tube.goto('https://m.youtube.test/watch');
  const kept = { videoDetails: { title: 'A film' } };
  assert.deepEqual(await tube.evaluate(() => window.ytInitialPlayerResponse), kept);
  assert.deepEqual(await tube.evaluate(async () => (await fetch('/player')).json()), { ...kept, playerResponse: kept });
  assert.deepEqual(await tube.evaluate(async () => JSON.parse(await (await fetch('/player')).text())), { ...kept, playerResponse: kept });
  assert.deepEqual(await tube.evaluate(() => [JSON.parse('null'), JSON.parse('"adSlots"'), JSON.parse('[1]', (key, value) => value)]), [null, 'adSlots', [1]]);
  await browser.close();
  console.log('OPENFLIP_WEB_SITES_OK');
})().catch(error => { console.error(error); process.exit(1); });
