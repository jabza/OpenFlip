// Runs inside Uber Eats' own page, before its scripts. The first answer with places near you is 1 to 2 MB: some
// 20 rows to scroll sideways, with the same places again and again, and then 80 places below each other. All that
// became a page of 30,000 pixels, drawn from a phone's memory. Here it is one list: the places of the first row
// and then the others, each once, in the short form that the page has for places as well. It gets 20 at a time.
// "Show more" takes the next ones from what has already come, and asks the server after that.
(() => {
  const FEED = /\/getFeedV1\b/, AT_ONCE = 20, PLAIN = "openflip-plain";
  const LEFT_OUT = ["REGULAR_CAROUSEL", "FEATURED_STORES", "CATALOG_ITEMS_CAROUSEL_PAYLOAD", "DIVIDER", "SECTION_HEADER", "ANNOUNCEMENT"];
  if (sessionStorage.getItem(PLAIN)) return;
  let waiting = null;

  function list(items) {
    const seen = new Set(), rows = [], first = items.find(item => item.type === "REGULAR_CAROUSEL");
    const add = (store, item) => {
      if (!store || seen.has(store.storeUuid)) return;
      seen.add(store.storeUuid);
      // The smallest picture is 240 wide, which is more than a row shows. The page took one of 550.
      const small = (store.image?.items || []).sort((a, b) => a.width - b.width)[0];
      if (small) store.image.items = [small];
      rows.push({ ...item, uuid: store.storeUuid, type: "MINI_STORE", store });
    };
    for (const item of items) {
      if (item === first) item.carousel.stores.forEach(store => add(store, {}));
      else if (item.type === "REGULAR_STORE") add(item.store, item);
      else if (!LEFT_OUT.includes(item.type)) rows.push(item);
    }
    return rows;
  }

  // The page believes that there is more for as long as some of it is still here.
  function next() {
    const { answer, rows } = waiting, { meta } = answer.data;
    const data = { ...answer.data, feedItems: rows.splice(0, AT_ONCE), meta: rows.length ? { ...meta, hasMore: true } : meta };
    if (!rows.length) waiting = null;
    return JSON.stringify({ ...answer, data });
  }

  // What came from the server, as the page shall see it. Anything unknown stays as it is.
  function tidy(text) {
    try {
      const answer = JSON.parse(text), rows = list(answer.data.feedItems);
      if (!rows.some(row => row.type === "MINI_STORE")) return text;
      answer.data.feedItems = [];
      waiting = { answer, rows };
      return next();
    } catch {
      return text;
    }
  }

  // Uber may change its page. If nothing of the list shows, it gets its answers as they come.
  function check() {
    if (document.querySelector('a[href*="/store/"]')) return;
    if (document.hidden) { setTimeout(check, 5000); return; }
    sessionStorage.setItem(PLAIN, 1);
    location.reload();
  }

  // Pictures come when they are about to show. Here are 30 for kinds of food in a row that is left out.
  const { createElement } = Document.prototype;
  Document.prototype.createElement = function (name) {
    const made = createElement.apply(this, arguments);
    if (name === "img") made.loading = "lazy";
    return made;
  };

  const { fetch } = window, { open, send } = XMLHttpRequest.prototype;
  // The first ones
  window.fetch = async function (address) {
    const answer = await fetch.apply(this, arguments);
    if (!FEED.test(address) || !answer.ok) return answer;
    const text = tidy(await answer.text());
    if (waiting) setTimeout(check, 5000);
    return new Response(text, { headers: { "Content-Type": "application/json" } });
  };
  // And more of them
  const say = (request, text) => ["response", "responseText"].forEach(name => Object.defineProperty(request, name, { value: text }));
  XMLHttpRequest.prototype.open = function (method, address) {
    this.feed = FEED.test(address);
    if (this.feed) this.addEventListener("readystatechange", () => {
      if (this.readyState === 4 && this.status === 200 && !this.given) say(this, tidy(this.responseText));
    });
    return open.apply(this, arguments);
  };
  XMLHttpRequest.prototype.send = function (body) {
    const from = this.feed && waiting && (JSON.parse(body || "{}").pageInfo || {}).offset;
    if (!from || from !== waiting.answer.data.meta.offset) return send.apply(this, arguments);
    this.given = true;
    say(this, next());
    Object.entries({ readyState: 4, status: 200, statusText: "OK" }).forEach(([name, value]) => Object.defineProperty(this, name, { value }));
    setTimeout(() => ["readystatechange", "load", "loadend"].forEach(name => this.dispatchEvent(new ProgressEvent(name))));
  };
})();
