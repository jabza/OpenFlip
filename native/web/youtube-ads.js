// Runs inside YouTube's own pages, before their scripts. The answer that names a
// film also names the ads before and in it, from the same server, so no list of
// addresses can tell them apart. The player never sees that part of the answer.
// Goes with "Block ads" in the page's menu.
(() => {
  const ADS = ['adPlacements', 'adSlots', 'playerAds', 'adBreakHeartbeatParams'];
  const clean = answer => {
    if (!answer || typeof answer !== 'object') return answer;
    for (const name of ADS) if (name in answer) delete answer[name];
    if (answer.playerResponse) clean(answer.playerResponse);
    return answer;
  };
  const parse = JSON.parse, json = Response.prototype.json;
  JSON.parse = function (...given) { return clean(parse.apply(this, given)); };
  Response.prototype.json = function () { return json.call(this).then(clean); };
  let first;
  Object.defineProperty(window, 'ytInitialPlayerResponse', {
    configurable: true, enumerable: true, get: () => first, set: answer => { first = clean(answer); }
  });
})();
