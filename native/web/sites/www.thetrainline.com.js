// Runs inside Trainline's own page, before its scripts. It chooses and buys nothing. It tells the keypad what one
// step is and where the next one is, and shuts the two boxes that explain something new once.
(() => {
  const NEXT = '[data-test="cjs-button-continue"]', text = e => e?.textContent.trim() ?? "";

  // A train is a button with another one in it, for its changes. Here it is one step: the same is on the next page too.
  // Its stations only matter if they aren't those of the title, as for "London (any station)".
  function trains(title) {
    for (const row of document.querySelectorAll('[data-test^="column-result-"]')) {
      const names = [...row.querySelectorAll('[data-test$="bound-station-name"]')].map(text).join("");
      row.toggleAttribute("data-openflip-names", !!names && !title.includes(names));
      for (const inner of row.querySelectorAll('[data-test="resultEvents"]:not([aria-disabled="true"])')) inner.ariaDisabled = "true";
    }
  }

  function explained() {
    for (const box of document.querySelectorAll('[role="dialog"], dialog[open]')) {
      if (!box.querySelector('[data-testid="price-prediction-modal-title"]') && !/SplitSave/.test(text(box.querySelector("h1, h2")))) continue;
      [...box.querySelectorAll("button")].find(b => /^(Close|Okay, got it!)$/.test(text(b) || b.ariaLabel))?.click();
    }
  }

  let due = 0;
  function look() {
    due = 0;
    const title = document.querySelector('[data-test="mobile-header-wrapper"] + div');
    if (!title) return;
    // The way back has the title the other way round
    const names = [...title.querySelectorAll("span")].filter(e => !e.children.length).map(text);
    trains(names.join("") + "\n" + names.reverse().join(""));
    explained();
  }
  addEventListener("DOMContentLoaded", () => {
    new MutationObserver(() => { due ||= setTimeout(look, 100); }).observe(document.body, { childList: true, subtree: true });
    look();
  });

  // With a ticket chosen, or no to the insurance, the next step is the button below, once the page has taken that in
  addEventListener("click", ({ target }) => {
    if (target.closest?.('#ticket-types-panel [role="button"], #travel-extras-form [data-testid="panel-layout"]') && !target.closest("a, button"))
      setTimeout(() => document.querySelector(NEXT)?.setAttribute("data-keypad-next", ""));
  }, true);
})();
