// Runs inside Southern's ticket site, before its scripts. It chooses and buys nothing. It tells the keypad where the
// trains and the tickets begin.
(() => {
  const FIRST = ".service-list-v2__services .btn-continue, .fare-list .btn-continue";
  let begun = "", at = "", trains = "", back = false;
  function look() {
    const { pathname, href } = location, first = document.querySelector(FIRST);
    // Back from the ways to get a ticket leads to the site's own search form. The phone has one, so open the trains again.
    if (pathname === "/search" && back && trains) location.replace(trains);
    if (first) back = false, trains = href.replace(/&step=[^&]*/, "");
    at = pathname;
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
