// Runs inside Southern's ticket site, before its scripts. It buys nothing. It tells the keypad where the trains and the
// tickets begin, and proposes PayPal, which asks for no email address and no card number on this page.
(() => {
  const FIRST = ".service-list-v2__services .btn-continue, .fare-list .btn-continue";
  let begun = "", at = "", trains = "", back = false, proposed = 0;
  // The page chooses the card again while it loads. Whoever presses a key has the choice.
  function propose(times) {
    const paypal = document.querySelector('#paypal-container:not([aria-hidden="true"])');
    if (location.pathname !== "/payment" || proposed !== 1 || !times) return;
    if (paypal && !paypal.classList.contains("payment__selector--selected")) {
      paypal.click();
      paypal.scrollIntoView({ block: "nearest" });
      paypal.setAttribute("data-keypad-next", "");
    }
    setTimeout(propose, 500, times - 1);
  }
  for (const kind of ["keydown", "pointerdown"]) addEventListener(kind, e => { if (e.isTrusted && proposed) proposed = 2; }, true);
  function look() {
    const { pathname, href } = location, first = document.querySelector(FIRST);
    // Back from the ways to get a ticket leads to the site's own search form. The phone has one, so open the trains again.
    if (pathname === "/search" && back && trains) location.replace(trains);
    if (first) back = false, trains = href.replace(/&step=[^&]*/, "");
    at = pathname;
    if (pathname !== "/payment") proposed = 0;
    else if (!proposed) proposed = 1, propose(20);
    if (!first || href === begun) return;
    begun = href;
    if (!document.querySelector("[data-keypad]")) first.setAttribute("data-keypad-next", "");
  }
  addEventListener("popstate", () => { back = at === "/delivery"; });
  addEventListener("DOMContentLoaded", () => {
    let due = 0;
    new MutationObserver(() => { due ||= setTimeout(() => { due = 0; look(); }, 100); }).observe(document.body, { childList: true, subtree: true });
  });
})();
