// Runs inside OpenStreetMap's page in Maps, before its scripts. Once the phone knows where it is, the map goes there
// by itself, as if the owner had pressed the button for it: with the dot, and around it how sure that is. Not if they
// pulled the map first, and not on a page about another place or a way. Should the site change its button, the map
// stays where it opened, which is where the phone was last.
(() => {
  if (location.pathname !== "/" || /[?&]mlat=/.test(location.search)) return;
  const BUTTON = ".control-locate a", NEAR = 17, GONE = 60000;
  const button = () => document.querySelector(BUTTON);
  const on = () => button()?.parentElement.matches(".active, .requesting");
  let wanted = true, known = false, hidden = 0;
  // The button would go as near as the place is sure. With satellites that is one house, without the street.
  const limit = () => {
    const map = self.L?.Map?.prototype, fit = map?.fitBounds;
    if (!fit || fit.limited) return;
    map.fitBounds = function (bounds, options) {
      return fit.call(this, bounds, options?.maxZoom > NEAR ? { ...options, maxZoom: NEAR } : options);
    };
    map.fitBounds.limited = true;
  };
  const go = () => {
    if (!wanted || !known) return;
    if (!button()) return void setTimeout(go, 200);
    limit();
    if (!on()) button().click();
    wanted = false;
  };
  const moved = event => { if (event.isTrusted) wanted = false; };
  for (const kind of ["pointerdown", "touchstart"]) addEventListener(kind, moved, { capture: true, passive: true });
  // A second press would switch it off. Here it always leads back to the phone.
  addEventListener("click", event => {
    if (event.isTrusted && event.target.closest?.(BUTTON)) limit(), on() && setTimeout(() => button().click());
  }, true);
  // The button asks for itself. What listens already would keep the news from it, so this one ends.
  const first = navigator.geolocation.watchPosition(() => {
    navigator.geolocation.clearWatch(first);
    known = true;
    go();
  }, () => {});
  // Opened again later, it begins again. After a short look at something else it's as it was left.
  addEventListener("visibilitychange", () => {
    if (document.hidden) hidden = performance.now();
    else if (performance.now() - hidden > GONE) {
      wanted = true;
      if (on()) button().click();
      go();
    }
  }, true);
})();
