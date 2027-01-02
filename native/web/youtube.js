// Runs inside YouTube's own pages, before their scripts. The site asks what the
// browser can play and then picks. The phone's video decoder knows H.264 and its
// screen is 240 dots wide, so that is all the answer names: no VP9 or AV1, and
// nothing above 240p or 30 pictures a second. Sound is left alone.
(() => {
  const EDGE = 426, RATE = 30, LEVEL = 30;
  const small = (width, height, rate) => !(Math.max(width || 0, height || 0) > EDGE || rate > RATE);
  const film = type => {
    type = String(type);
    if (!/^\s*video\//i.test(type)) return true;
    const codecs = /codecs\s*=\s*"?([^";]*)/i.exec(type);
    if (codecs && !codecs[1].split(',').every(name => {
      name = name.trim();
      const avc = /^avc[13]\.[0-9a-f]{4}([0-9a-f]{2})$/i.exec(name);
      return avc ? parseInt(avc[1], 16) <= LEVEL : /^(mp4a|opus)\b/i.test(name);
    })) return false;
    const number = name => +(new RegExp(`\\b${name}\\s*=\\s*"?([\\d.]+)`, 'i').exec(type) || [])[1];
    return small(number('width'), number('height'), number('framerate'));
  };
  const wrap = (owner, name, make) => {
    const old = owner && owner[name];
    if (typeof old === 'function') owner[name] = make(old);
  };
  for (const source of [window.MediaSource, window.ManagedMediaSource])
    wrap(source, 'isTypeSupported', old => function (type) { return film(type) && old.call(source, type); });
  wrap(window.HTMLMediaElement && HTMLMediaElement.prototype, 'canPlayType',
    old => function (type) { return film(type) ? old.call(this, type) : ''; });
  wrap(window.MediaCapabilities && MediaCapabilities.prototype, 'decodingInfo', old => function (wanted) {
    const video = wanted && wanted.video;
    if (!video || film(video.contentType) && small(video.width, video.height, +video.framerate)) return old.call(this, wanted);
    return Promise.resolve({ supported: false, smooth: false, powerEfficient: false, configuration: wanted });
  });
  // The player measures its speed and may still go up, and it starts with 144p, which is
  // a blur here. It has a call for the limits.
  document.addEventListener('loadstart', event => {
    const player = event.target.closest && event.target.closest('.html5-video-player');
    if (player && typeof player.setPlaybackQualityRange === 'function') player.setPlaybackQualityRange('small', 'small');
  }, true);
  // For film.js, which can't call the player: are there subtitles, and turn them on or off.
  let shown, some;
  const words = event => {
    const player = event.target.closest && event.target.closest('.html5-video-player');
    if (!player || typeof player.toggleSubtitles !== 'function') return;
    if (event.type.endsWith('-turn')) player.toggleSubtitles();
    const now = player.getVideoData && player.getVideoData().video_id;
    if (now !== shown) {
      const answer = player.getPlayerResponse && player.getPlayerResponse();
      const tracks = answer && answer.captions && answer.captions.playerCaptionsTracklistRenderer;
      some = !!(tracks && tracks.captionTracks && tracks.captionTracks.length);
      shown = now;
    }
    event.target.setAttribute('openflip-subtitles', !some ? 1 : player.isSubtitlesOn && player.isSubtitlesOn() ? 3 : 2);
  };
  document.addEventListener('openflip-subtitles', words, true);
  document.addEventListener('openflip-subtitles-turn', words, true);
})();
