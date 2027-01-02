// Writes down what a page does, for docs/web-tool-host.md#tests. It runs out of the page's sight and changes nothing.
// What it says can be shown to others: no text of the page, nothing typed, no query and no number from an address.
(() => {
  const say = (...words) => webkit.messageHandlers.diary.postMessage(`${Math.round(performance.now())} ${words.join(" ")}`);
  const place = address => {
    try {
      const { host, pathname } = new URL(address, location.href);
      return host + (/\.(js|css)$/.test(pathname) ? pathname : pathname.replace(/[^/]*\d[^/]*/g, "*"));
    } catch { return "?"; }
  };
  const plain = text => String(text ?? "?").replace(/https?:\S+/g, place).replace(/\d{4,}/g, "*").slice(0, 200);
  const name = e => e.getAttribute("data-testid")?.replace(/\d{4,}/g, "*") ?? e.localName;
  addEventListener("error", e => say("error", e.target?.src ? "load " + place(e.target.src) : plain(e.message) + " " + place(e.filename) + ":" + e.lineno), true);
  addEventListener("unhandledrejection", e => say("rejected", plain(e.reason?.message)));
  new PerformanceObserver(list => {
    for (const e of list.getEntries()) {
      const odd = e.responseStatus >= 400 || e.duration > 5000;
      if (odd || /^(fetch|xmlhttprequest)$/.test(e.initiatorType)) say("net", e.responseStatus || "-", Math.round(e.duration) + "ms", place(e.name));
    }
  }).observe({ type: "resource", buffered: true });

  // What is on the page, whenever that changes: marked parts and buttons, which are off or chosen, and the highlight.
  const outline = () => [...document.querySelectorAll("[data-testid],button,input,iframe,[role=dialog]")].filter(e => e.checkVisibility?.() ?? true).map(e =>
    name(e) + (e.disabled ? "(off)" : "") + (e.ariaSelected === "true" ? "(chosen)" : "") + (e.hasAttribute("data-keypad") ? "(here)" : "")).join(" ").slice(0, 1500);
  let at = "", before = "", last = performance.now();
  setInterval(() => {
    const now = performance.now(), here = place(location.href), is = outline();
    if (now - last > 2000) say("busy", Math.round(now - last - 500) + "ms");
    last = now;
    if (here !== at) say("at", at = here);
    if (is !== before) say("shows", before = is);
  }, 500);
  say("page", place(location.href));
})();
