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
        "#truste-consent-required", ".trustarc-declineall-btn", "#sp-cc-rejectall-link", "#gdpr-banner-decline", "#W0wltc",
        ".ccc-reject-button", "#cookiescript_reject", "[data-tid=banner-decline]", ".t-declineAllButton", ".pd-cp-ui-rejectAll",
        ".cm__btn[data-role=necessary]", ".cc-deny", ".cc-nb-reject", ".iub-btn-reject", "#rejectAll", "#cm-acceptNone",
        ".fides-reject-all-button", "[data-cookiefirst-action=reject]", ".ch2-deny-all-btn", ".cn-decline", ".ncmp__btn-danger",
        "#adopt-reject-all-button", ".cassie-reject-all", "#ensRejectAll", ".amgdprcookie-button.-decline", ".dg-button.reject_all",
        ".eu-cookie-compliance-banner .decline-button", ".glue-cookie-notification-bar__reject", "#CookieBoxSaveButton[data-cookie-refuse]",
        "[data-testid=reject-all-cookies]", "[data-testid=cookie-policy-banner-decline]"].join();
    const BOX = ["#onetrust-consent-sdk", "#CybotCookiebotDialog", "#didomi-host", "#usercentrics-root", "#usercentrics-cmp-ui",
        "#qc-cmp2-container", ".fc-consent-root", "#truste-consent-track", "#cmpbox", "#iubenda-cs-banner", ".cky-consent-container",
        "#tarteaucitronRoot", "#axeptio_overlay", ".osano-cm-window", "#shopify-pc__banner", "[id^=sp_message_container]",
        "#ccc", "#cookiescript_injected", "#termly-code-snippet-support", ".pd-cookie-banner-window",
        "#cc-main", "#lanyard_root", ".eu-cookie-compliance-banner", "#__tealiumGDPRecModal", "#fides-overlay", ".cookiefirst-root", ".ch2-container",
        ".klaro", "#ensNotifyBanner", "#adopt-controller-button", ".cassie-cookie-module", ".truste_cm_outerdiv", ".trustarc_newcm_container", "#ncmp__tool",
        ".cmplz-cookiebanner", ".moove-gdpr-info-bar-container", "#cookie-law-info-bar", "#cookie-notice", "#CookieBox", "#BorlabsCookieBox", "csm-cookie-consent",
        "pie-cookie-banner", "ikea-cookie-consent", "ccm-notification", "cookie-banner", "cookie-consent", "consent-banner"].join();
    // Anything else that calls itself that, or that lies over the page. Its words decide.
    const MAYBE = BOX + "," + ["cookie", "consent", "gdpr", "cmp-", "privacy"].map(w => `[id*="${w}" i],[class*="${w}" i]`).join() +
        ",dialog[open],[role=dialog],[role=alertdialog],[aria-modal=true]";
    const PRESS = "button,a,[role=button],input[type=button],input[type=submit]";

    // In the languages of the phone: en de es fr it nl pl pt.
    const whole = list => new RegExp(`^(${list.join("|")})$`, "i");
    const ABOUT = /cookie|ciastecz|traceurs/i;
    const COSTS = /\bpay|subscri|\babo\b|abonn|abbon|suscr|assin|zahl|payer|pagar|\bpaga|zap\u0142a|\u20ac|\u00a3|\$/i;
    const NEEDED = "(strictly |technically |absolutely )?(necessary|essential|required|functional|mandatory|minimum|minimal)( ones)?( cookies)?( (and|&)? ?(close|continue|proceed))?";
    const REFUSE = whole([
        "(no,? )?(i )?(reject|decline|deny|refuse|disagree|disable|turn off)( (to )?(all|everything|them|these|any|other|the use of|use of|optional|additional|non.?essential|non.?necessary|unnecessary|analytics|analytical|performance|tracking|marketing|advertising|third.?party))*( cookies| tracking| consent)?( (and|&) (close|continue|save|proceed))?", "reject all (but|except) .*",
        `(no,? )?(thanks?,? )?(i )?((only|just) )?(accept|use|allow|keep|continue with|agree to|only|just)( only| just)?( the)?( use of)? ${NEEDED}( only)?`, `${NEEDED} only`, "(strictly )?(necessary|essential) only cookies", "strictly necessary",
        "(continue|proceed|browse) without .*", "(no,? )?(i )?(do not|don.?t) (accept|agree|consent|allow|enable|track|use)( .*)?", "(continue|proceed) (and|&) (reject|decline)( .*)?", "no,? thanks?( you)?", "no", "opt.?out( of all)?",
        "(alles? |ich )?(anderen? |optionalen? |weiteren? |zus\u00e4tzlichen? |nicht (notwendigen?|erforderlichen?|essen[zt]iellen?) )?(cookies? |einwilligung |zustimmung )?(ablehnen|verweigern|lehne ab|deaktivieren|ablehnung)( (und|&) .*)?",
        "(nur|ausschlie\u00dflich|mit) .*(notwendig|erforderlich|essen[zt]iell|n\u00f6tig|funktional|funktionell|technisch).*", "(unbedingt |technisch )?(notwendige|erforderliche|essen[zt]ielle) (cookies )?(akzeptieren|annehmen|zulassen|erlauben)", "technisch notwendig", "((weiter|fortfahren) )?ohne (einwilligung|zustimmung|zu akzeptieren|akzeptieren|annehmen).*( .*)?", "nicht (zustimmen|einverstanden|akzeptieren)", "nein(,? danke)?",
        "(rechazar(las)?|denegar|deniega|denega|declinar|rechazo)( (todo|todas|cookies|las|opcionales|adicionales|y|cerrar|continuar|no|necesarias|esenciales))*", "(aceptar |usar |permitir )?(solo|s\u00f3lo|\u00fanicamente) .*(necesari|esencial|t\u00e9cnic|imprescindib).*", "(continuar|seguir) sin .*", "no acept(o|ar)( .*)?", "no,? gracias", "(aceptar |solo )?(cookies )?(estrictamente|s\u00f3lo|solo) .*necesari.*",
        "(je )?(tout )?(refuser|refuse|rejeter|interdire|d\u00e9sactiver|d\u00e9cliner)( (tout|tous|toutes|et|fermer|continuer|les|ces|cookies|traceurs|optionnels|non|n\u00e9cessaires|essentiels))*", "continuer sans .*", "(accepter |utiliser |autoriser )?(uniquement|seulement) .*(n\u00e9cessaire|essentiel|technique).*", "non,? merci", "ne pas accepter( .*)?", "je n.?accepte (pas|rien)( .*)?", "cookies n\u00e9cessaires (uniquement|seulement)",
        "(rifiuta|nega|rifiuto|rifiutare|declina)( (tutto|tutti|i|cookie|e|chiudi|continua|prosegui|opzionali|non|necessari|essenziali|tecnici))*", "non (accetto|accettare)( .*)?", "continua senza .*", "(accetta |usa |consenti )?(solo|soltanto|solamente) .*(necessari|essenzial|tecnic).*", "no,? grazie",
        "(ik )?(alles |alle )?(optionele |overige |andere |cookies )*(weigeren|afwijzen|verwerpen|weiger|niet (accepteren|toestaan)|liever niet|liever geen cookies)( .*)?", "(ik ga )?niet akkoord", "minimale cookies", "(accepteer |gebruik )?(noodzakelijke|functionele|vereiste) cookies (accepteren|toestaan)", "accepteer (noodzakelijke|functionele)( cookies)?", "(nee,? )?(accepteer |gebruik )?(alleen|enkel) .*(noodzakelijk|essenti|functione|vereist|basis|strikt).*", "(doorgaan|verder) zonder .*", "nee,? (bedankt|dank (je|u)|liever niet|weigeren)", "nee",
        "(odrzu\u0107|odrzuca\u0107|odrzucenie|odm\u00f3w|odmowa|odmawiam|odrzucam)( .*)?", "(akceptuj\u0119? |zaakceptuj |zezw\u00f3l |korzystaj |u\u017cywaj )?(na )?(tylko|jedynie|wy\u0142\u0105cznie) .*(niezb\u0119dn|konieczn|wymagan).*", "(akceptuj\u0119?|zaakceptuj|potwierdzam) (niezb\u0119dne|konieczne|wymagane)( .*)?", "kontynuuj bez .*", "nie,? dzi\u0119kuj\u0119", "nie (zgadzam si\u0119|akceptuj\u0119|wyra\u017cam zgody)",
        "(rejeitar|recusar|recuso|negar)( (tudo|todos|todas|os|cookies|opcionais|e|fechar|n\u00e3o|necess\u00e1rios))*", "(aceitar |usar |permitir )?(apenas|somente|s\u00f3) .*(necess\u00e1ri|essencia).*", "continuar sem .*", "n\u00e3o (aceito|aceitar|concordo)( .*)?", "n\u00e3o,? obrigad[oa]", "declinar"]);
    // What leads to a site's settings: only such words, and at least one of the first kind. "Manage bookings" doesn't.
    const SET = ("manage customi[sz]e personali[sz]e change set adjust choose review configure configuration settings? preferences? options choices? " +
        "purposes [a-z\u00e4\u00f6\u00fc\u00df]*einstellungen [a-z\u00e4\u00f6\u00fc\u00df]*optionen anpassen verwalten konfigurieren " +
        "einstellen \u00e4ndern pr\u00e4ferenzen zwecke configurar configuraci\u00f3n gestionar gesti\u00f3n administrar opciones " +
        "preferencias personalizar ajustes ajustar cambiar elegir elecci\u00f3n finalidades prop\u00f3sitos param\u00e9trer param\u00e8tres " +
        "personnaliser personnalise g\u00e9rer gestion pr\u00e9f\u00e9rences configurer choisir modifier r\u00e9glages finalit\u00e9s " +
        "gestisci personalizza preferenze impostazioni opzioni scegli modifica scelte finalit\u00e0 [a-z]*instellingen aanpassen beheren " +
        "voorkeuren instellen opties kiezen wijzigen pas ustawienia ustawie\u0144 ustawieniach dostosuj zarz\u0105dzaj preferencje " +
        "preferencjami opcje opcji opcjami spersonalizuj zmie\u0144 cele gerir gerenciar defini\u00e7\u00f5es prefer\u00eancias " +
        "op\u00e7\u00f5es escolher alterar configura\u00e7\u00f5es choix manager cent(?:er|re) ustawieniami select personalizuj d.?options").split(" ").join("|");
    const WITH = ("partners vendors here aqu\u00ed mes vos i no nee nein non cookie.?s? privacy consent data tracking more advanced individual " +
        "individually custom detailed all my your our the and & or let me take to show view see go learn about datenschutz " +
        "privatsph\u00e4re individuelle[n]? individuell erweiterte[n]? mehr alle meine ihre selbst und oder anzeigen zeigen einwilligungs " +
        "mich auswahl m\u00e1s mis las los la de el y o sus tus mi ver mostrar privacidad consentimiento avanzadas avanzada plus les des du " +
        "le et ou mon voir afficher confidentialit\u00e9 consentement toutes avanc\u00e9s je e pi\u00f9 altre mostra vedi dei sui sulla " +
        "avanzate tue mie zelf meer mijn uw jouw en of toon bekijk tonen weergeven geavanceerde aan stel in cookievoorkeuren wi\u0119cej " +
        "moje swoje plik\u00f3w plikami dotycz\u0105ce prywatno\u015bci zaawansowane zaawansowanych zobacz poka\u017c zgody zgodami mais as " +
        "os minhas suas privacidade avan\u00e7adas d.?options? ansehen weitere page pliki aufrufen jetzt information informationen further").split(" ").join("|");
    const OPEN = new RegExp(`^(?=(?:.*[ -])?(?:${SET})(?:[ -]|$))(?:(?:${SET}|${WITH})(?:,? |-|$)){1,7}$`, "i");
    const DETAILS = /^((show|view|see|more|cookies?|mehr|alle|plus de|ver|mostrar|m\u00e1s|voir|afficher|les|mostra|toon|bekijk|meer|poka\u017c|zobacz)[ -])*(details|detalles|d\u00e9tails|dettagli|detalhes|szczeg\u00f3\u0142y)( (anzeigen|zeigen|tonen|weergeven|section))?$/i;
    const FEW = /essen|necess|n\u00e9cess|notwend|erforder|noodz|niezb/i;
    const KEEP = /^(save|confirm|submit|apply|speichern|(auswahl|einstellungen) .*(speichern|best\u00e4tigen)|guardar|confirmar|enregistrer|confirmer|valider|salva|conferma|opslaan|bevestigen|(selectie|voorkeuren|keuze).* (opslaan|bevestigen)|zapisz|potwierd\u017a|salvar)( .{1,30})?$/i;
    const YES = /accept|agree|allow all|got it|^ok(ay)?$|akzept|zustimm|einverstanden|acept|autoris|accett|accepte|akkoord|toestaan|akcept|zg(a|o)dz|przejd|aceit|concord/i;
    const AWAY = /^(hide|close|dismiss|x|\u00d7|schlie\u00dfen|cerrar|fermer|chiudi|sluiten|zamknij|fechar)( (this|the|cookie|cookies|message|banner|notice)){0,3}$/i;

    // The host hides the known boxes until the page carries this mark. So most of
    // them are never seen, and one that needs its owner shows up a moment later.
    const MARK = "data-keypad-asked";
    const CHECKS = 30, PRESSES = 6, TRIES = 10;
    let checks = 0, presses = 0, tries = 0, opened = false, refused = false, timer = 0, patience = 0, notices = 0, last = null, pressed = null, met = false;

    const box = e => { const r = e.getBoundingClientRect(); return r.width > 4 && r.height > 4; };
    const shown = e => box(e) && e.checkVisibility() && !e.disabled;
    const words = e => (e.innerText || e.value || e.ariaLabel || e.title || "").replace(/[^\p{L}\p{N}&$\u20ac\u00a3\u00d7'.,-]+/gu, " ").trim().replace(/[.,-]+$/, "");
    const show = after => setTimeout(() => document.documentElement?.setAttribute(MARK, ""), after);

    // What lies over the page in its middle, at the bottom and at the top. Some boxes have a name that says nothing.
    function over() {
        const found = new Set();
        for (const part of [.5, .92, .08]) {
            const top = document.elementFromPoint(innerWidth / 2, innerHeight * part);
            if (top?.shadowRoot) found.add(top);
            for (let e = top; e && e !== document.body && e !== document.documentElement; e = e.parentElement)
                if (/fixed|sticky/.test(getComputedStyle(e).position)) { found.add(e); break; }
        }
        return found;
    }

    // The buttons may be beside the part that has the name.
    function around(e) {
        for (let up = e, i = 0; up && i < 4 && up !== document.body && up.textContent.length < 3000; up = up.parentElement, i++)
            if (up.querySelector(PRESS)) return up;
        return e;
    }

    // Some services keep their box in a shadow tree, one or two deep.
    function* trees(root, depth = 0) {
        yield root;
        if (depth > 2) return;
        const hosts = root === document ? [...document.querySelectorAll(BOX + ",body > *,body > * > *"), ...over()] : root.querySelectorAll("*");
        for (const host of hosts) if (host.shadowRoot) yield* trees(host.shadowRoot, depth + 1);
    }

    function press(e) {
        presses++;
        last = e;
        e.click();
        return true;
    }

    // Presses the same button once more, as the OK key would. Only if nothing lies over it, and in no frame,
    // because that doesn't know its place on the screen.
    function finger(e) {
        if (self !== top) return false;
        document.documentElement.setAttribute(MARK, "");    // behind it the box takes no presses
        let r = e.getBoundingClientRect();
        // At the end of a long text in a box of its own. A box that is part of the page stays where its reader has it.
        if (r.top < 0 || r.bottom > innerHeight) {
            let up = e;
            while (up && getComputedStyle(up).position !== "fixed") up = up.parentElement || up.getRootNode().host;
            if (!up || up === document.body) return false;
            e.scrollIntoView({ block: "center", behavior: "instant" });
            r = e.getBoundingClientRect();
        }
        const x = r.x + r.width / 2, y = r.y + r.height / 2, at = e.getRootNode().elementFromPoint(x, y);
        if (!at || !e.contains(at) || x < 0 || y < 0 || x > innerWidth || y > innerHeight) return false;
        globalThis.webkit?.messageHandlers?.press?.postMessage([x, y]);
        return true;
    }

    // One question, in one box. True once something was pressed.
    function answer(question, text) {
        const parts = question.getRootNode() === document ? question.querySelectorAll(PRESS)
            : [...question.querySelectorAll("*")].filter(e => e.matches(PRESS) || /-(button|link)$/.test(e.localName));
        const all = [...parts].filter(e => e !== pressed && shown(e)).map(e => [e, words(e)]).filter(([, name]) => name && name.length < 70);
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
        const stays = e => !/^(https?:|\/)/.test(e.getAttribute("href") || "");
        const settings = yes && [OPEN, DETAILS].map(way => buttons.find(([e, name]) => way.test(name) && !YES.test(name) && stays(e))?.[0]).find(Boolean);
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
            // Also where the service's own "no" got another word: one site had "Accept recommended" on it.
            const known = !refused && [...tree.querySelectorAll(NO)].find(e => shown(e) && !COSTS.test(words(e)) && (REFUSE.test(words(e)) || !YES.test(words(e))));
            if (known) return refused = press(known);
            const boxes = alone && tree === document ? [document.body] : [...tree.querySelectorAll(MAYBE)].map(around);
            if (tree !== document) boxes.push(...tree.children);
            else if (!alone) boxes.push(...over());
            for (const e of new Set(boxes)) {
                // To ask for the visible text makes the page work out its layout. Most names have nothing to do with cookies.
                if (!opened && !ABOUT.test(e.textContent) && !FEW.test(e.textContent)) continue;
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
        if (last?.isConnected && shown(last)) {
            if (patience++ < 2) return later();
            patience = 0;
            // YouTube shows its button seconds before it listens, and some take nothing but a real press. The host has
            // one. So a no comes again both ways, and ever more rarely, until the box is gone.
            if (REFUSE.test(words(last)) && tries < TRIES) {
                if (tries++ % 2 || !finger(last)) last.click();
                return later();
            }
            pressed = last;
        }
        patience = 0;
        if (look() && presses < PRESSES) { if (refused) show(1500); return later(); }
        if (++checks >= CHECKS || presses >= PRESSES) { watch.disconnect(); show(0); } else if (notices && !refused) later();
    }
    // A slow page asks late. So the longer it takes, the rarer this looks. All tries together take a minute.
    function later() { if (!timer && checks < CHECKS && presses < PRESSES) timer = setTimeout(check, 500 + 100 * checks + 300 * tries); }

    const watch = new MutationObserver(later);
    watch.observe(document, { childList: true, subtree: true });
    later();
})();
