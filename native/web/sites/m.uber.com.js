// Runs inside Uber's page for a ride, before its scripts. The code that draws the map is the biggest part of the
// page: 1.4 MB, for a map that the host leaves out (see m.uber.com.css). That one file is never fetched. Once the
// rest has come, the page gets a map in its place that draws nothing. Telling the page that the file failed would
// put "Something went wrong" where the map was. Should Uber number its files anew, this finds nothing and the code
// loads as before.
(() => {
  const MAP = /\/client-(35305)-[^/]*\.js$/, VIEW = "__fusion__b3eb5b5ee2", LATE = 10000;
  const { set, ...rest } = Object.getOwnPropertyDescriptor(HTMLScriptElement.prototype, "src");
  const without = (script, address, file, since = Date.now()) => {
    const files = self.webpackChunkFusion;
    if (files?.some(([, parts]) => parts && VIEW in parts)) {
      files.push([[file], { [VIEW]: (module, exports, need) => need.d(exports, { default: () => () => null }) }]);
      script.dispatchEvent(new Event("load"));
    } else if (Date.now() - since < LATE) setTimeout(without, 50, script, address, file, since);
    else set.call(script, address);
  };
  Object.defineProperty(HTMLScriptElement.prototype, "src", { ...rest, set(address) {
    const map = MAP.exec(address);
    if (map) without(this, address, +map[1]);
    else set.call(this, address);
  } });
  // Uber refuses a page narrower than 302 points. With the page made larger this screen is, and the page still fits.
  const { matchMedia } = window;
  window.matchMedia = query => matchMedia.call(window, query === "(max-width: 301px)" ? "not all" : query);
  // OK on a ride chooses it, and then the next step is the button that asks for it. It lies below all the other
  // rides. OK on the chosen one would open its details instead. Nobody gets a ride by pressing OK twice in a hurry.
  const RIDE = '[data-testid="product_selector.list_item"]', ASK = '[data-testid^="request_trip_button"]', HURRY = 800;
  let chosen = -HURRY;
  addEventListener("click", event => {
    const ride = event.target.closest?.(RIDE);
    const stop = ride ? ride.ariaSelected === "true" : event.target.closest?.(ASK) && performance.now() - chosen < HURRY;
    if (ride) {
      chosen = performance.now();
      document.querySelector(ASK)?.setAttribute("data-keypad-next", "");
    }
    if (stop) event.stopImmediatePropagation();
  }, true);
  // The highlight begins at the ride that Uber chose. Without any rides the phone says so, in Uber's words or its own.
  const FAULT = '[data-testid="product_selector.error.title"]', PATIENCE = 30000, EMPTY = "data-openflip-empty";
  let trip = null, since = 0, met = false;
  setInterval(() => {
    const now = location.pathname.startsWith("/go/product-selection") ? "" + new URLSearchParams(location.search).getAll("drop[0]") : null;
    if (now !== trip) [trip, since, met] = [now, performance.now(), false];
    const ride = now !== null && (document.querySelector(RIDE + "[aria-selected=true]") ?? document.querySelector(RIDE));
    if (ride && !met && !document.querySelector("[data-keypad]")) ride.setAttribute("data-keypad-next", "");
    if (ride) [since, met] = [performance.now(), true];
    const fault = document.querySelector(FAULT), root = document.documentElement;
    const empty = now === null || ride ? null : fault ? `${fault.textContent}\n${fault.nextElementSibling?.textContent ?? ""}` :
      performance.now() - since > PATIENCE ? "" : null;
    if (empty === root.getAttribute(EMPTY)) return;
    if (empty === null) root.removeAttribute(EMPTY);
    else root.setAttribute(EMPTY, empty);
  }, 500);
  // Uber's pages come with word of whether anybody is signed in. The phone's start screen wants to know.
  addEventListener("DOMContentLoaded", () => {
    for (const { textContent } of document.querySelectorAll('script[type="application/json"]')) {
      const said = /isLoggedIn(?:"|\\u0022):(true|false)/.exec(textContent);
      if (said) document.documentElement.dataset.openflipAccount = said[1] === "true" ? "in" : "out";
    }
  });
})();
