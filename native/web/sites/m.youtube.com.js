// Runs inside YouTube's pages, before their scripts. YouTube sends each list and each film as one answer, and
// its scripts draw all that is in there. So what the phone has no use for is taken out before they see it:
// Shorts, comments, chapters, the films it would lay over the end of this one, and a menu and a badge for every
// row. That is most of the page. Should YouTube name its parts anew, they come back and nothing breaks.
(() => {
  const PARTS = new Set(["gridShelfViewModel", "reelShelfRenderer", "shortsLockupViewModel", "companionSlotRenderer", "adSlotRenderer",
    "videoMetadataCarouselViewModel", "searchSubMenuRenderer"]);
  const NAMES = new Set(["menu", "badges", "channelThumbnail", "pageVisualEffects", "endScreen", "fullscreenEngagement", "decoratedPlayerBarRenderer",
    "quickActions", "autonavToggle"]);
  // A row's picture is 90 dots wide. This one has 120, and is a tenth of the smallest that YouTube names.
  const picture = film => [{ url: `https://i.ytimg.com/vi/${film}/default.jpg`, width: 120, height: 90 }];
  // The phone has no little pictures among its letters, and would show a box for each.
  const plain = text => text.replace(/[\u{1F000}-\u{1FAFF}][\uFE0F\u200D]*|\uFE0F/gu, "").replace(/ {2,}/g, " ").trim() || text;
  const signed = () => window.ytcfg?.get?.("LOGGED_IN");
  const less = part => {
    if (Array.isArray(part)) {
      for (let i = part.length; i--;) {
        const name = part[i] && typeof part[i] === "object" && Object.keys(part[i])[0];
        // Subscribe, and the menu with Save and Like. They are nothing without an account.
        const keys = name === "compactifyVideoActionBarViewModel" && part[i][name];
        if (keys?.buttons) keys.buttons = keys.buttons.filter(({ buttonViewModel: key }) => key?.overflowMenuButtonViewModel);
        if (PARTS.has(name) || keys && !signed()) part.splice(i, 1);
        else if (name) less(part[i]);
      }
      return;
    }
    for (const title of [part.headline, part.title]) {
      for (const run of title?.runs || []) run.text = plain(run.text);
      if (title?.content) title.content = plain(title.content);
    }
    if (part.videoId && part.thumbnail?.thumbnails) part.thumbnail.thumbnails = picture(part.videoId);
    for (const name in part) {
      if (NAMES.has(name)) delete part[name];
      else if (part[name] && typeof part[name] === "object") less(part[name]);
    }
  };
  // What the maker wrote below the film. YouTube opens a sheet for it, with the chapters, the words that are
  // spoken and more, and Back doesn't close it. Here the title shows and hides the text, in the page itself.
  let words = "";
  const about = page => {
    words = "";
    for (const panel of page.engagementPanels)
      for (const item of panel.engagementPanelSectionListRenderer?.content?.structuredDescriptionContentRenderer?.items || [])
        words ||= item.expandableVideoDescriptionBodyRenderer?.attributedDescriptionBodyText?.content || "";
    page.engagementPanels = [];
    document.getElementById("openflip-about")?.remove();
  };
  addEventListener("click", event => {
    const title = event.target.closest?.("yt-video-metadata-view-model");
    if (!title) return;
    event.stopImmediatePropagation();
    event.preventDefault();
    const shown = document.getElementById("openflip-about");
    if (shown) return shown.remove();
    const text = title.parentElement.insertBefore(document.createElement("p"), title.nextSibling);
    text.id = "openflip-about";
    text.textContent = plain(words);
  }, true);
  const LISTS = /^(contents|continuationContents|onResponseReceived\w+)$/;
  const trim = answer => {
    if (!answer || typeof answer !== "object") return answer;
    const page = answer.watchNextResponse || answer.response || answer;
    if (Object.keys(page).some(name => LISTS.test(name))) {
      if (page.engagementPanels) about(page);
      less(page);
    }
    return answer;
  };
  const parse = JSON.parse, json = Response.prototype.json;
  JSON.parse = function (...given) { return trim(parse.apply(this, given)); };
  Response.prototype.json = function () { return json.call(this).then(trim); };
  // YouTube draws its own subtitles. film.js asks for them: 1 without any, 2 off, 3 on.
  for (const name of ["openflip-subtitles", "openflip-subtitles-turn"]) addEventListener(name, ({ type, target }) => {
    const player = target.closest(".html5-video-player");
    if (!player?.toggleSubtitles) return;
    if (type.endsWith("-turn")) player.toggleSubtitles();
    const some = player.getPlayerResponse?.()?.captions?.playerCaptionsTracklistRenderer?.captionTracks?.length;
    target.dataset.openflipSubtitles = !some ? 1 : player.isSubtitlesOn?.() ? 3 : 2;
  }, true);
  addEventListener("DOMContentLoaded", () => {
    if (typeof signed() === "boolean") document.documentElement.dataset.openflipAccount = signed() ? "in" : "out";
  });
})();
