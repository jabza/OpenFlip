// Runs beside every page and its frames, where the page can't see it. When the
// site asks about cookies, this presses its "Reject all", or opens its settings
// and saves them with everything off. It never agrees to anything, and never
// presses what costs money. Goes with "Block ads" in the page's menu.
(() => {
    // The buttons of the services that most sites use. Each list is tried in this order.
    const NO = ["#onetrust-reject-all-handler", ".ot-pc-refuse-all-handler", "#CybotCookiebotDialogBodyButtonDecline",
        "#CybotCookiebotDialogBodyLevelButtonLevelOptinDeclineAll", "#didomi-notice-disagree-button",
        ".didomi-continue-without-agreeing", "[data-testid=uc-deny-all-button]", "#uc-btn-deny-banner",
        ".fc-cta-do-not-consent", ".iubenda-cs-reject-btn", ".cky-btn-reject", ".cmplz-deny", "#cn-refuse-cookie",
        "[data-cookie-refuse]", ".osano-cm-denyAll", ".osano-cm-deny", ".ccm--decline-cookies", "#cmpbntnotxt",
        "#tarteaucitronAllDenied2", "#axeptio_btn_dismiss", "[data-cc=necessary-all]", "#shopify-pc__banner__btn-decline",
        "#truste-consent-required", "#sp-cc-rejectall-link", "#gdpr-banner-decline", "#W0wltc"].join();
    const BOX = ["#onetrust-consent-sdk", "#CybotCookiebotDialog", "#didomi-host", "#usercentrics-root", "#usercentrics-cmp-ui",
        "#qc-cmp2-container", ".fc-consent-root", "#truste-consent-track", "#cmpbox", "#iubenda-cs-banner", ".cky-consent-container",
        "#tarteaucitronRoot", "#axeptio_overlay", ".osano-cm-window", "#shopify-pc__banner", "[id^=sp_message_container]",
        "pie-cookie-banner", "ikea-cookie-consent", "ccm-notification", "cookie-banner", "cookie-consent", "consent-banner"].join();
    // Anything else that calls itself that, or that lies over the page. Its words decide.
    const MAYBE = BOX + "," + ["cookie", "consent", "gdpr", "cmp-", "privacy"].map(w => `[id*="${w}" i],[class*="${w}" i]`).join() +
        ",dialog[open],[role=dialog],[role=alertdialog],[aria-modal=true]";
    const PRESS = "button,a,[role=button],input[type=button],input[type=submit]";

    // In the languages of the phone: en de es fr it nl pl pt.
    const whole = list => new RegExp(`^(${list.join("|")})$`, "i");
    const ABOUT = /cookie|ciastecz|traceurs/i;
    const COSTS = /\bpay|subscri|\babo\b|abonn|abbon|suscr|assin|zahl|payer|pagar|\bpaga|zap\u0142a|\u20ac|\u00a3|\$/i;
    const NEEDED = "(strictly |technically )?(necessary|essential|required)( ones)?( cookies)?";
    const REFUSE = whole([
        "(no,? )?(i )?(reject|decline|deny|refuse|disagree)( (to )?(all|everything|them|these|any|other|optional|additional|non.?essential|non.?necessary|unnecessary|analytics|tracking|marketing|advertising))*( cookies)?( (and|&) (close|continue|save))?",
        `((only|just) )?(accept|use|allow|keep|continue with|only|just)( only| just)?( the)? ${NEEDED}( only)?`, `${NEEDED} only`,
        "(continue|proceed|browse) without .*", "(i )?(do not|don.?t) (accept|agree|consent|allow)( .*)?", "no,? thanks?( you)?", "no", "opt.?out( of all)?",
        "(alles? |ich )?(optionale |weitere |nicht notwendige )?(cookies )?(ablehnen|verweigern|lehne ab)( (und|&) .*)?",
        "(nur|ausschlie\u00dflich) .*(notwendig|erforderlich|essen[zt]iell|n\u00f6tig).*", "(weiter )?ohne (einwilligung|zustimmung|zu akzeptieren|annehmen).*", "nicht (zustimmen|einverstanden|akzeptieren)", "nein(,? danke)?",
        "(rechazar|denegar|rechazo)( (todo|todas|cookies|las|opcionales|y|cerrar|no|necesarias))*", "(aceptar |usar |permitir )?(solo|s\u00f3lo|\u00fanicamente) .*(necesari|esencial|t\u00e9cnic|imprescindib).*", "(continuar|seguir) sin .*", "no acept(o|ar)",
        "(je )?(tout )?(refuser|refuse|rejeter)( (tout|tous|et|fermer|les|cookies|optionnels))*", "continuer sans .*", "(accepter |utiliser |autoriser )?(uniquement|seulement) .*(n\u00e9cessaire|essentiel|technique).*", "non,? merci",
        "(rifiuta|nega|rifiuto|rifiutare)( (tutto|tutti|i|cookie|e|chiudi|opzionali|non|necessari))*", "continua senza .*", "(accetta |usa |consenti )?(solo|soltanto|solamente) .*(necessari|essenzial|tecnic).*", "no,? grazie",
        "(alles |alle )?(optionele |cookies )*(weigeren|afwijzen|weiger)( .*)?", "(accepteer |gebruik )?(alleen|enkel) .*(noodzakelijk|essenti|functione).*", "(doorgaan|verder) zonder .*", "nee,? (bedankt|dank je)",
        "(odrzu\u0107|odm\u00f3w|odmawiam|odrzucam)( .*)?", "(akceptuj |zezw\u00f3l )?(tylko|jedynie) .*(niezb\u0119dn|konieczn|wymagan).*", "kontynuuj bez .*", "nie (zgadzam si\u0119|akceptuj\u0119|wyra\u017cam zgody)",
        "(rejeitar|recusar|recuso|negar)( (tudo|todos|todas|os|cookies|opcionais|e|fechar|n\u00e3o|necess\u00e1rios))*", "(aceitar |usar |permitir )?(apenas|somente|s\u00f3) .*(necess\u00e1ri|essencia).*", "continuar sem .*", "n\u00e3o (aceito|aceitar|concordo)"]);
    const OPEN = new RegExp("^(cookie.?|your |more |my |les |mes |as |las |die |de |le )*(let me choose|(manage|customi[sz]e|personali[sz]e|change|set|adjust|show|view|choose|review|settings|preferences|options|choices|purposes|partners|cookies?" +
        "|einstellungen|anpassen|verwalten|optionen|konfigurieren|configurar|configuraci\u00f3n|gestionar|opciones|preferencias|personalizar|ajustes" +
        "|param\u00e9trer|param\u00e8tres|personnaliser|g\u00e9rer|pr\u00e9f\u00e9rences|configurer|choisir|gestisci|personalizza|preferenze|impostazioni|opzioni" +
        "|instellingen|aanpassen|beheren|voorkeuren|instellen|ustawienia|dostosuj|zarz\u0105dzaj|preferencje|opcje|gerir|gerenciar|defini\u00e7\u00f5es|prefer\u00eancias|op\u00e7\u00f5es)" +
        "(.?cookies?)?)( .{1,24})?$", "i");
    const FEW = /essen|necess|n\u00e9cess|notwend|erforder|noodz|niezb/i;
    const KEEP = /^(save|confirm|submit|apply|speichern|(auswahl|einstellungen) .*(speichern|best\u00e4tigen)|guardar|confirmar|enregistrer|confirmer|valider|salva|conferma|opslaan|bevestigen|(selectie|voorkeuren|keuze).* (opslaan|bevestigen)|zapisz|potwierd\u017a|salvar)( .{1,30})?$/i;
    const YES = /accept|agree|allow all|got it|^ok(ay)?$|akzept|zustimm|einverstanden|acept|autoris|accett|accepte|akkoord|toestaan|akcept|zg(a|o)dz|przejd|aceit|concord/i;
    const AWAY = /^(hide|close|dismiss|x|\u00d7|schlie\u00dfen|cerrar|fermer|chiudi|sluiten|zamknij|fechar)( (this|the|cookie|cookies|message|banner|notice)){0,3}$/i;

    // The host hides the known boxes until the page carries this mark. So most of
    // them are never seen, and one that needs its owner shows up a moment later.
    const MARK = "data-keypad-asked";
    const CHECKS = 30, PRESSES = 6;
    let checks = 0, presses = 0, opened = false, refused = false, timer = 0, patience = 0, notices = 0, last = null, met = false;

    const box = e => { const r = e.getBoundingClientRect(); return r.width > 4 && r.height > 4; };
    const shown = e => box(e) && e.checkVisibility() && !e.disabled;
    const words = e => (e.innerText || e.value || e.ariaLabel || e.title || "").replace(/[^\p{L}\p{N}&$\u20ac\u00a3\u00d7'.,-]+/gu, " ").trim().replace(/[.,-]+$/, "");
    const show = after => setTimeout(() => document.documentElement?.setAttribute(MARK, ""), after);

    // Some services keep their box in a shadow tree, one or two deep.
    function* trees(root, depth = 0) {
        yield root;
        if (depth > 2) return;
        const hosts = root === document ? document.querySelectorAll(BOX + ",body > *,body > * > *") : root.querySelectorAll("*");
        for (const host of hosts) if (host.shadowRoot) yield* trees(host.shadowRoot, depth + 1);
    }

    function press(e) {
        presses++;
        last = e;
        e.click();
        return true;
    }

    // One question, in one box. True once something was pressed.
    function answer(question, text) {
        const parts = question.getRootNode() === document ? question.querySelectorAll(PRESS)
            : [...question.querySelectorAll("*")].filter(e => e.matches(PRESS) || /-(button|link)$/.test(e.localName));
        const all = [...parts].filter(shown).map(e => [e, words(e)]).filter(([, name]) => name && name.length < 70);
        const buttons = all.filter(([, name]) => !COSTS.test(name)), find = test => buttons.find(([, name]) => test(name))?.[0];
        const no = find(name => REFUSE.test(name) && (ABOUT.test(text) || opened || FEW.test(name)));
        if (no) return refused = press(no);
        // Either money or a yes: only the owner can answer that.
        if (all.length > buttons.length) { show(0); return false; }
        if (refused) {
            const away = find(name => AWAY.test(name));
            return !!away && press(away);
        }
        if (opened) {
            const keep = find(name => KEEP.test(name) && !YES.test(name));
            if (!keep) return false;
            for (const e of question.querySelectorAll("input[type=checkbox]:checked:enabled,[role=switch][aria-checked=true]:not([aria-disabled=true],[disabled])")) e.click();
            return refused = press(keep);
        }
        if (!ABOUT.test(text)) return false;
        // A yes beside it tells the question from a page's own settings.
        const yes = find(name => YES.test(name));
        const settings = yes && buttons.find(([e, name]) => OPEN.test(name) && !YES.test(name) && !/^(https?:|\/)/.test(e.getAttribute("href") || ""))?.[0];
        if (settings) return opened = press(settings);
        // A line that only wants an OK goes without one.
        if ((!yes && buttons.length > 3) || text.length > 700 || question.offsetHeight > innerHeight * .6 ||
            !/fixed|sticky/.test(getComputedStyle(question).position) || ++notices < 3) return false;
        const away = find(name => AWAY.test(name));
        if (away) return refused = press(away);
        question.style.setProperty("display", "none", "important");
        return refused = true;
    }

    const alone = self !== top || /^consent\./.test(location.hostname);
    function look() {
        for (const tree of trees(document)) {
            const known = !refused && [...tree.querySelectorAll(NO)].find(shown);
            if (known && !COSTS.test(words(known))) return refused = press(known);
            const boxes = alone && tree === document ? [document.body] : [...tree.querySelectorAll(MAYBE)];
            if (tree !== document) boxes.push(...tree.children);
            for (const e of boxes) {
                const text = (e.innerText || "").slice(0, 6000);
                // Some say "tailor your experience" and mean cookies. Their buttons tell.
                if (text && (ABOUT.test(text) || opened || FEW.test(text)) && answer(e, text)) return true;
            }
        }
        return false;
    }

    function check() {
        timer = 0;
        if (!document.body) return later();
        if (!met && document.querySelector(BOX)) { met = true; show(8000); }
        // The page gets a moment to take the box away before anything else is tried.
        if (last?.isConnected && shown(last) && patience++ < 2) return later();
        patience = 0;
        if (look() && presses < PRESSES) { if (refused) show(1500); return later(); }
        if (++checks >= CHECKS || presses >= PRESSES) { watch.disconnect(); show(0); } else if (notices && !refused) later();
    }
    // A slow page asks late. So the longer it takes, the rarer this looks.
    function later() { if (!timer && checks < CHECKS && presses < PRESSES) timer = setTimeout(check, 500 + 100 * checks); }

    const watch = new MutationObserver(later);
    watch.observe(document, { childList: true, subtree: true });
    later();
})();
