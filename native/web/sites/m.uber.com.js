// Runs inside Uber's page for a ride, before its scripts. The code that draws the map is the biggest part of the
// page: 1.4 MB, for a map that the host leaves out (see m.uber.com.css). While a ride is chosen, that one file
// counts as failed, and the page does without. It is asked for again wherever else the page wants it. Should
// Uber number its files anew, this finds nothing and the code loads as before.
(() => {
  const MAP = /\/client-35305-[^/]*\.js$/, WITHOUT = /^\/go\/(home|product-selection)\b/;
  const { set, ...rest } = Object.getOwnPropertyDescriptor(HTMLScriptElement.prototype, "src");
  Object.defineProperty(HTMLScriptElement.prototype, "src", { ...rest, set(address) {
    if (MAP.test(address) && WITHOUT.test(location.pathname)) setTimeout(() => this.dispatchEvent(new Event("error")));
    else set.call(this, address);
  } });
  // With a ride chosen, the next step is the button that asks for it. It lies below all the other rides.
  addEventListener("click", ({ target }) => {
    if (target.closest?.('[data-testid="product_selector.list_item"]'))
      document.querySelector('[data-testid^="request_trip_button"]')?.setAttribute("data-keypad-next", "");
  }, true);
  // Uber's pages come with word of whether anybody is signed in. The phone's start screen wants to know.
  addEventListener("DOMContentLoaded", () => {
    for (const { textContent } of document.querySelectorAll('script[type="application/json"]')) {
      const said = /isLoggedIn(?:"|\\u0022):(true|false)/.exec(textContent);
      if (said) document.documentElement.dataset.openflipAccount = said[1] === "true" ? "in" : "out";
    }
  });
})();
