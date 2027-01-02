// What native/web/sites does to YouTube's answers and to the page of a film. The answers here are short ones of
// the same build. Needs Playwright. Chromium stands in for WebKit.
const assert = require('node:assert/strict');
const { readFileSync } = require('node:fs');
const path = require('node:path');
const { chromium } = require('playwright');

const file = name => readFileSync(path.join(__dirname, '../../native/web/sites', name), 'utf8');
const film = (id, title) => ({ videoWithContextRenderer: { headline: { runs: [{ text: title }] }, videoId: id, menu: { a: 1 }, badges: [1],
  channelThumbnail: { a: 1 }, thumbnail: { thumbnails: [{ url: 'large', width: 360, height: 202 }] } } });
const row = (id, title) => ({ videoWithContextRenderer: { headline: { runs: [{ text: title }] }, videoId: id,
  thumbnail: { thumbnails: [{ url: `https://i.ytimg.com/vi/${id}/default.jpg`, width: 120, height: 90 }] } } });
const list = rows => ({ contents: { sectionListRenderer: { contents: [{ itemSectionRenderer: { contents: rows } }] } } });
const sent = list([{ gridShelfViewModel: {} }, film('a', '🎬 Trains 🚂🚃 at 5'), { adSlotRenderer: {} }, film('b', '🎉'), { compactChannelRenderer: {} }]);
const kept = list([row('a', 'Trains at 5'), row('b', '🎉'), { compactChannelRenderer: {} }]);
const keys = { compactifyVideoActionBarViewModel: { buttons: [{ buttonViewModel: { likeButtonViewModel: {} } }, { buttonViewModel: { overflowMenuButtonViewModel: {} } }] } };
const watch = words => ({ watchNextResponse: {
  contents: { results: [{ slimVideoMetadataSectionRenderer: { contents: [{ videoMetadataViewModel: { title: { content: 'Trains' } } }, keys] } },
    { itemSectionRenderer: { contents: [{ videoMetadataCarouselViewModel: {} }] } }] },
  playerOverlays: { playerOverlayRenderer: { endScreen: {}, fullscreenEngagement: {}, shareButton: 1 } }, pageVisualEffects: [1],
  engagementPanels: [{ engagementPanelSectionListRenderer: { content: { macroMarkersListRenderer: {} } } },
    { engagementPanelSectionListRenderer: { content: { structuredDescriptionContentRenderer: { items: [{ a: 1 },
      { expandableVideoDescriptionBodyRenderer: { attributedDescriptionBodyText: { content: words } } }] } } } }]
} });
const page = '<!DOCTYPE html><meta charset=utf-8><body><section><yt-video-metadata-view-model><h2>Trains</h2></yt-video-metadata-view-model>' +
  '<p>Next</p></section><div class=html5-video-player><video></video></div>';

(async () => {
  const browser = await chromium.launch();
  const tab = await browser.newPage({ reducedMotion: 'reduce' });
  await tab.addInitScript(file('m.youtube.com.js'));
  const open = signed => tab.route('https://tube.test/**', route => route.fulfill({ contentType: 'text/html', body: page +
    `<script>window.ytcfg = { get: name => name === 'LOGGED_IN' ? ${signed} : undefined }</script>` })).then(() => tab.goto('https://tube.test/'));
  const parse = answer => tab.evaluate(text => JSON.parse(text), JSON.stringify(answer));
  const account = () => tab.evaluate(() => document.documentElement.dataset.openflipAccount);

  // A list, as the page brings it, as it comes later, and when YouTube changes its page by itself.
  await open(false);
  assert.equal(await account(), 'out');
  assert.deepEqual(await parse(sent), kept);
  assert.deepEqual(await parse({ page: 'search', response: sent }), { page: 'search', response: kept });
  assert.deepEqual(await tab.evaluate(text => new Response(text).json(), JSON.stringify(sent)), kept);
  // Anything else stays as it is.
  for (const other of [null, 7, 'menu', [1, { menu: 1 }], { menu: 1, badges: 2 }]) assert.deepEqual(await parse(other), other);

  // A film: what lies over it and below it goes. The keys for an account are only there with one.
  const rest = { contents: { results: [{ slimVideoMetadataSectionRenderer: { contents: [{ videoMetadataViewModel: { title: { content: 'Trains' } } }] } },
    { itemSectionRenderer: { contents: [] } }] }, playerOverlays: { playerOverlayRenderer: { shareButton: 1 } }, engagementPanels: [] };
  assert.deepEqual((await parse(watch('All about trains'))).watchNextResponse, rest);

  // The title shows what the maker wrote, and hides it. The next film has its own.
  const tap = async () => { await tab.click('h2'); return tab.evaluate(() => [...document.querySelectorAll('section p')].map(e => e.textContent)); };
  assert.deepEqual([await tap(), await tap(), await tap()], [['All about trains', 'Next'], ['Next'], ['All about trains', 'Next']]);
  await parse(watch('🚌 Buses'));
  assert.deepEqual([await tap(), await tap()], [['Buses', 'Next'], ['Next']]);

  // Subtitles, in the words of film.js: 1 without any, 2 off, 3 on.
  const ask = name => tab.evaluate(name => {
    const video = document.querySelector('video');
    video.dispatchEvent(new Event(name, { bubbles: true }));
    return video.dataset.openflipSubtitles;
  }, name);
  assert.equal(await ask('openflip-subtitles'), undefined);
  await tab.evaluate(() => {
    let on = false;
    window.tracks = [];
    Object.assign(document.querySelector('.html5-video-player'), { toggleSubtitles: () => { on = !on; }, isSubtitlesOn: () => on,
      getPlayerResponse: () => ({ captions: { playerCaptionsTracklistRenderer: { captionTracks: tracks } } }) });
  });
  assert.equal(await ask('openflip-subtitles'), '1');
  await tab.evaluate(() => { tracks = ['en']; });
  assert.deepEqual([await ask('openflip-subtitles'), await ask('openflip-subtitles-turn'), await ask('openflip-subtitles-turn')], ['2', '3', '2']);

  await open(true);
  assert.equal(await account(), 'in');
  const bar = (await parse(watch(''))).watchNextResponse.contents.results[0].slimVideoMetadataSectionRenderer.contents[1];
  assert.deepEqual(bar, { compactifyVideoActionBarViewModel: { buttons: [{ buttonViewModel: { overflowMenuButtonViewModel: {} } }] } });

  await browser.close();
  console.log('OPENFLIP_WEB_YOUTUBE_OK');
})().catch(error => { console.error(error); process.exit(1); });
