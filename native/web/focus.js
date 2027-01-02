// Moves a highlight between the things on a page that can be tapped. The host
// calls it for the arrow keys and then taps what is highlighted for OK, so a
// page made for fingers works without a pointer on the screen. It is the same
// for every site and runs apart from the page's own scripts.
//
// Only what can be seen and isn't covered counts. A dialog therefore keeps the
// highlight until it is closed.
(() => {
    "use strict";
    const MARK = "data-keypad", FAR = 0.3, STEP = 0.6, READ = 0.85, TEXT = 200;
    const NAMED = "a[href],area[href],button,input:not([type=hidden]),select,textarea,summary,label,iframe,video," +
        "[contenteditable=''],[contenteditable=true],[onclick],[data-openflip-code]," +
        ["button", "link", "tab", "option", "checkbox", "radio", "switch", "slider", "combobox", "textbox",
            "searchbox", "menuitem", "menuitemcheckbox", "menuitemradio", "treeitem", "gridcell"].map(r => `[role=${r}]`).join();
    const CONTROLS = NAMED + ",[tabindex]";
    let current = null, marked = null, last = null, name = "", area = null, inside = false, entered = false, tapped = null;

    const parent = e => e.assignedSlot || e.parentElement || e.getRootNode().host || null;
    const holds = (a, b) => { for (; b; b = parent(b)) if (a === b) return true; return false; };
    function* up(e) { for (; e; e = parent(e)) yield e; }

    function under(x, y) {
        let e = document.elementFromPoint(x, y);
        while (e?.shadowRoot) {
            const inner = e.shadowRoot.elementFromPoint(x, y);
            if (!inner || inner === e) break;
            e = inner;
        }
        return e;
    }

    function box(e) {
        let best = null;
        // A link that runs over two lines has two boxes with nothing in the corners.
        for (const r of e.getClientRects()) if (!best || r.width * r.height > best.width * best.height) best = r;
        return best && best.width >= 4 && best.height >= 4 ? best : null;
    }

    // True if e has been scrolled out of a box that is inside of outer, so that it can't be seen at this point.
    function cut(e, outer, x, y) {
        for (const p of up(parent(e))) {
            if (p === outer) return false;
            if (getComputedStyle(p).overflow === "visible") continue;
            const r = p.getBoundingClientRect();
            if (x < r.left || x > r.right || y < r.top || y > r.bottom) return true;
        }
        return false;
    }

    // A point where a tap reaches e, or null if something else is on top of it.
    function point(e, r = box(e)) {
        if (!r) return null;
        const left = Math.max(r.left, 0), right = Math.min(r.right, innerWidth);
        const top = Math.max(r.top, 0), bottom = Math.min(r.bottom, innerHeight);
        if (right - left < 2 || bottom - top < 2) return null;
        const y = (top + bottom) / 2, edge = Math.min(8, (right - left) / 4);
        let near = null;
        for (const x of [(left + right) / 2, left + edge, right - edge]) {
            const hit = under(x, y);
            if (!hit || hit === document.body || hit === document.documentElement) continue;
            if (holds(e, hit) || hit.control === e || e.control && hit === e.control) return { x, y };
            // The row around it takes the tap, as with a fade drawn over a strip
            // of tabs. Nothing covers it, but it needs a click of its own.
            if (holds(hit, e) && !cut(e, hit, x, y)) near = { x, y, click: true };
        }
        return near;
    }

    const whole = (e, r = box(e)) => r.top >= 0 && r.bottom <= innerHeight && !!point(e, r);

    // A key that scrolls takes the page there in a few steps instead of one, so that the eye can follow. The first comes
    // at once, and the host shows 20 pictures a second. Time decides how far each one goes, so a slow page makes fewer
    // and is there no later. One that can't keep up goes without for a while.
    const GLIDE = 250, PACE = 50, REST = 10000;
    const still = matchMedia("(prefers-reduced-motion: reduce)"), now = () => performance.now();
    let way = null, starts = new Map(), rest = 0;
    const note = p => { if (!starts.has(p)) starts.set(p, [p.scrollLeft, p.scrollTop]); };
    const go = (p, left, top) => p.scrollTo({ left, top, behavior: "instant" });
    const near = (p, left, top) => Math.abs(p.scrollLeft - left) < 3 && Math.abs(p.scrollTop - top) < 3;

    // To the end of the way at once, as the next key looks at the page and a tap has to hit. The next way starts from
    // what was on the screen.
    function arrive() {
        starts = new Map();
        for (const { p, left, top } of way?.parts || []) {
            note(p);
            go(p, left, top);
        }
        way = null;
    }

    function step() {
        const at = now(), t = Math.min(1, (at - way.since + PACE) / GLIDE), togo = (1 - t) * (1 - t);
        if (way.last && at - way.last > 3 * PACE) rest = at + REST;
        for (const part of way.parts) {
            const { p, left, top, dx, dy, x, y } = part;
            // The site scrolled meanwhile, or put something in above. Only see to it that the highlight shows.
            if (way.last && !near(p, x, y)) {
                way = null;
                if (current?.isConnected) reveal(current);
                return;
            }
            go(p, left - dx * togo, top - dy * togo);
            [part.x, part.y] = [p.scrollLeft, p.scrollTop];
            // A strip that only stops at its pictures can't stand in between.
            if (!near(p, left - dx * togo, top - dy * togo)) return arrive();
        }
        if (t === 1) return way = null;
        way.last = at;
        const mine = way;
        setTimeout(() => requestAnimationFrame(() => way === mine && step()), PACE - 16);
    }

    // Does what scrolls at once, and then goes back to let it be seen.
    function glide(act) {
        arrive();
        const done = act(), parts = [];
        for (const [p, [x, y]] of starts) {
            const left = p.scrollLeft, top = p.scrollTop, dx = left - x, dy = top - y, far = Math.max(Math.abs(dx), Math.abs(dy));
            if (far > 8 && far < 1.5 * innerHeight) parts.push({ p, left, top, dx, dy });
        }
        if (!parts.length || still.matches || now() < rest) return done;
        way = { parts, since: now(), last: 0 };
        step();
        return done;
    }

    // Brings e into view from behind the edges or under a bar that stays put.
    function reveal(e) {
        const r = box(e);
        if (whole(e, r)) return true;
        const before = [...up(e), document.scrollingElement].map(p => [p, p.scrollTop]);
        for (const [p] of before) note(p);
        for (const block of r.height > innerHeight ? ["nearest"] : ["center", "end", "start"]) {
            e.scrollIntoView({ block, inline: "nearest", behavior: "instant" });
            if (point(e)) return true;
        }
        for (const [p, top] of before) if (p.scrollTop !== top) p.scrollTop = top;
        return false;
    }

    // The fixed bar or dialog that e is part of, or null for the page itself.
    function layer(e) {
        for (const p of up(e)) if (/fixed|sticky/.test(getComputedStyle(p).position)) return p;
        return null;
    }

    // What the style for a site has to say: `--openflip-keys: none` for what isn't worth a stop, such as a second link
    // to the same page, and `read` for running text.
    const keys = e => getComputedStyle(e).getPropertyValue("--openflip-keys").trim();

    function usable(e) {
        if (e.disabled || e.ariaDisabled === "true" || !e.checkVisibility({ visibilityProperty: true }) || keys(e) === "none") return false;
        if (e.localName === "label") return !!e.control && !box(e.control);
        // A container that only takes the focus isn't a thing to tap.
        if (e.hasAttribute("tabindex") && !e.matches(NAMED)) return e.tabIndex >= 0 && !e.querySelector(CONTROLS);
        return true;
    }

    // The page and the shadow trees in it. Looking for those means a look at every
    // element, which takes longest of all, so what was found stays good for a while.
    let roots = [], counted = 0, until = 0;
    function trees() {
        const count = document.getElementsByTagName("*").length;
        if (count === counted && performance.now() < until) return roots;
        roots = [document];
        for (const root of roots) for (const e of root.querySelectorAll("*")) if (e.shadowRoot) roots.push(e.shadowRoot);
        counted = count;
        until = performance.now() + 5000;
        return roots;
    }

    // A long article has thousands of links, and to ask each for its place takes most of the time of a key. So what was
    // three screens away isn't asked again for a while, unless the page moved by more than one of them or changed.
    let far = new WeakSet(), known = {};
    addEventListener("scroll", e => { if (e.target !== document) known = {}; }, { capture: true, passive: true });
    function distant() {
        const { scrollTop: top, scrollHeight: height } = document.scrollingElement;
        if (height !== known.height || counted !== known.counted || Math.abs(top - known.top) > innerHeight || now() > known.until) {
            far = new WeakSet();
            known = { top, height, counted, until: now() + 5000 };
        }
        return far;
    }

    // What can be tapped, each with its box, no further than ahead from the screen.
    // Null for what is there but can't be used.
    function controls(ahead) {
        const found = new Map(), roots = trees(), skip = distant(), away = innerHeight * 3;
        for (const root of roots) for (const e of root.querySelectorAll(CONTROLS)) {
            if (ahead < Infinity && skip.has(e)) continue;
            // Ask for the place of a thing in a closed section, and WebKit lays all of it out.
            if (!e.checkVisibility()) continue;
            const whole = e.getBoundingClientRect();
            if (whole.bottom < -away || whole.top > innerHeight + away) skip.add(e);
            if (whole.right <= 0 || whole.left >= innerWidth || whole.bottom <= -ahead || whole.top >= innerHeight + ahead) continue;
            const r = box(e);
            if (r) found.set(e, usable(e) ? r : null);
        }
        return found;
    }

    // Some pages only say with the shape of the pointer that a tap does something.
    // So feel for that, in the gaps between the top and the bottom given here.
    function feel(found, top, bottom) {
        const boxes = [...found.values()].filter(r => r);
        for (let y = 12; y < innerHeight; y += 20) for (let x = 20; x < innerWidth; x += innerWidth / 5) {
            if (y < top - 20 || y > bottom + 20 || boxes.some(r => r.left <= x && r.right >= x && r.top <= y && r.bottom >= y)) continue;
            const e = under(x, y);
            let whole = null;
            if (!e || getComputedStyle(e).cursor !== "pointer") continue;
            for (const p of up(e)) {
                if (found.has(p)) { whole = null; break; }
                if (getComputedStyle(p).cursor === "pointer") whole = p;
                else break;
            }
            const r = whole && box(whole);
            if (!r) continue;
            found.set(whole, usable(whole) ? r : null);
            boxes.push(r);
        }
        return found;
    }

    const all = found => [...found].filter(([, r]) => r).map(([e, r]) => ({ e, r }));
    const things = (ahead = 0) => all(feel(controls(ahead), 0, innerHeight));

    // How far r is from o in one direction. Infinity if it isn't on that side.
    function distance(o, r, dx, dy) {
        const [a1, a2, b1, b2, c1, c2, d1, d2] = dy
            ? [o.top, o.bottom, r.top, r.bottom, o.left, o.right, r.left, r.right]
            : [o.left, o.right, r.left, r.right, o.top, o.bottom, r.top, r.bottom];
        const forward = dx + dy > 0;
        const slack = Math.min(a2 - a1, b2 - b1) / 3;
        const gap = forward ? b1 - a2 : a1 - b2;
        const inner = forward ? b1 > (a1 + a2) / 2 && b2 <= a2 : b2 < (a1 + a2) / 2 && b1 >= a1;
        if (gap < -slack && !inner) return Infinity;
        const aside = Math.max(0, d1 - c2, c1 - d2);
        if (dx && aside) return Infinity;       // Left and Right stay in their row
        return Math.max(0, gap) + aside * 0.5 + Math.abs(d1 - c1) * 0.02;
    }

    function scroller(e, dy) {
        const room = (s, height) => dy > 0 ? s.scrollTop + height < s.scrollHeight - 1 : s.scrollTop > 0;
        for (const p of up(e)) {
            if (p === document.body || p === document.documentElement) break;
            if (/auto|scroll/.test(getComputedStyle(p).overflowY) && room(p, p.clientHeight)) return p;
            if (getComputedStyle(p).position === "fixed") return null;
        }
        const page = document.scrollingElement;
        const fixed = /hidden|clip/.test(getComputedStyle(page).overflowY + getComputedStyle(document.body).overflowY);
        return !fixed && room(page, innerHeight) ? page : null;
    }

    // Many pages draw their own checkbox over an invisible real one. Mark what shows.
    function shown(e) {
        for (const p of [e, e.labels?.[0], parent(e)]) if (p && box(p) && getComputedStyle(p).opacity > 0.2) return p;
        return e;
    }

    function mark(e) {
        marked?.removeAttribute(MARK);
        current = e;
        marked = e && shown(e);
        marked?.setAttribute(MARK, "");
    }

    // A page that redraws itself puts a new element in the place of the old one.
    const words = e => `${e.localName} ${e.ariaLabel || e.textContent.slice(0, 200)}`;
    function again() {
        if (!current || current.isConnected) return;
        const same = things().map(({ e }) => e).filter(e => words(e) === name && point(e))
            .sort((a, b) => Math.abs(box(a).top - last?.top) - Math.abs(box(b).top - last?.top))[0];
        if (!same) return;
        mark(same);
        last = box(same);
    }

    // What a tap makes the next step, or what comes first on a page. The script for a site puts the mark there.
    const NEXT = "data-keypad-next", EMPTY = "data-openflip-empty", LIVE = "data-openflip-live";
    let left = null;
    function follow() {
        const e = document.querySelector(`[${NEXT}]`);
        e?.removeAttribute(NEXT);
        if (!e || e === current || !point(e)) return;
        left = current;
        choose(e);
    }

    function settle() {
        again();
        follow();
        let active = document.activeElement;
        while (active?.shadowRoot?.activeElement) active = active.shadowRoot.activeElement;
        if (inside) {
            if (active === current) return;
            inside = false;
        } else if (!active?.matches("input,textarea,[contenteditable=''],[contenteditable=true]")) return;
        if (active !== current && active !== document.body && point(active)) mark(active);
    }

    // A link in running text. Up and Down read on past it, and Left and Right go through such links.
    let prose = new Map();      // what is such a text, for this one key
    function reads(e) {
        if (!e.matches("a[href]") || layer(e)) return false;
        if (keys(e) === "read") return true;
        const block = e.closest(BLOCK);
        if (block && !prose.has(block)) prose.set(block, flows(block));
        return !!block && prose.get(block);
    }

    // The innermost block counts. A list of results, or a page in one table cell, isn't a text because all of it
    // together is long.
    const HEADS = "h1,h2,h3,h4,h5,h6", TEXTS = "p,li,dd,td,blockquote,figcaption", BLOCK = `${TEXTS},${HEADS},div`;
    function flows(block) {
        if (!block.matches(TEXTS) || block.textContent.length < TEXT || block.querySelector(`p,div,li,table,${HEADS}`)) return false;
        let text = block.textContent.length;
        for (const a of block.querySelectorAll("a")) text -= a.textContent.length;
        return text >= TEXT;
    }

    // Brings in the next such link with a line or two after it. In the middle of the screen the line that was being
    // read would be gone.
    function roll(e, by) {
        const r = box(e), list = !whole(e, r) && scroller(e, by), before = list?.scrollTop, room = innerHeight / 5;
        if (list) {
            note(list);
            list.scrollBy({ top: by > 0 ? Math.max(0, r.bottom + room - innerHeight) : Math.min(0, r.top - room), behavior: "instant" });
        }
        if (reveal(e)) return true;
        if (list) list.scrollTop = before;
        return false;
    }

    // The next one of those in the order of the page, up to a screen away. From nowhere, the first or the last in view.
    function turn(by) {
        const links = all(controls(innerHeight)).filter(({ e }) => reads(e)).map(({ e }) => e);
        const at = links.indexOf(current), from = by > 0 ? at + 1 : (at < 0 ? links.length : at) - 1;
        for (let i = from; i >= 0 && i < links.length; i += by) if (at < 0 ? whole(links[i]) : roll(links[i], by)) return choose(links[i]);
        return false;
    }

    // What a finger would drag from the middle of the page, as on a map, or null
    // where it would scroll.
    function surface() {
        for (const e of up(under(innerWidth / 2, innerHeight / 2))) {
            const s = getComputedStyle(e);
            if (s.touchAction === "none") return e;
            if (/auto|scroll/.test(s.overflowY) && e.scrollHeight > e.clientHeight + 1) break;
        }
        return null;
    }
    const drag = () => surface() ? `${innerWidth / 2} ${innerHeight / 2}` : "";

    // True if there is nothing but a map and the buttons on it.
    function filled() {
        const e = surface(), r = e?.getBoundingClientRect();
        return !!e && r.width * r.height > innerWidth * innerHeight * 0.8 && things(Infinity).every(c => holds(e, c.e));
    }

    // The button on a map that shows where the phone is.
    function locate() {
        const e = surface() && things().find(c => /\b(my|your) location\b/i.test(c.e.ariaLabel || c.e.title))?.e, p = e && point(e);
        return p ? `${p.x} ${p.y}` : "";
    }

    // True if the highlight or the page moved. "tab" asks the host for that key,
    // which is how the keys work inside a frame from another site. A point is
    // where the host should drag, because a map fills the page.
    function move(dx, dy) {
        prose = new Map();
        settle();
        if (inside) { entered = true; return "tab"; }
        if (!(current?.isConnected && point(current)) && filled()) return drag();
        // Go on from where a thing was, if there is another one now. Otherwise it is another page.
        const there = last && { x: last.left + last.width / 2, y: last.top + last.height / 2 };
        let origin = current && point(current) ? box(current) : current && !current.isConnected && there && things().some(({ r }) =>
            r.left <= there.x && r.right >= there.x && r.top <= there.y && r.bottom >= there.y) ? last : null;
        if (!origin || !current.isConnected) mark(null);
        if (!origin) {
            // Come in from the edge of whatever scrolled last, or of the page.
            const a = area?.isConnected ? area.getBoundingClientRect() : { left: 0, right: innerWidth, top: 0, bottom: innerHeight };
            const edge = dy > 0 ? a.top : dy < 0 ? a.bottom : dx > 0 ? a.left : a.right;
            origin = dy ? { left: a.left, right: a.right, top: edge, bottom: edge } : { left: edge, right: edge, top: a.top, bottom: a.bottom };
        }
        const text = current && reads(current);
        if (dx && (text || !current) && turn(dx)) return true;
        if (dx && text) return false;
        const middle = current || under(innerWidth / 2, innerHeight / 2) || document.body;
        const list = dy ? scroller(middle, dy) : null, page = document.scrollingElement;
        const home = layer(middle), ahead = dy ? innerHeight * FAR : 0, others = [];
        const ours = e => layer(e) === home && (!list || list === page || holds(list, e));
        const sort = found => all(found).filter(({ e }) => e !== current)
            .map(c => ({ ...c, d: distance(origin, c.r, dx, dy) })).filter(c => c.d < Infinity).sort((a, b) => a.d - b.d);
        // Nothing further away than the nearest of these matters.
        const found = controls(ahead);
        let read = false;
        if (dy) for (const [e, r] of found) if (r && reads(e)) found.set(e, null), read = true;
        const reach = dy ? sort(found).find(c => ours(c.e) && point(c.e))?.d ?? innerHeight : 0;
        const near = sort(feel(found, origin.top - (dy < 0 ? reach : 0), origin.bottom + (dy > 0 ? reach : 0)));
        for (const c of near) {
            if (!ours(c.e)) { others.push(c); continue; }
            // Scroll past a long text rather than jump over it.
            if (list && c.d > innerHeight * 0.8) break;
            if (reveal(c.e)) return choose(c.e);
        }
        if (list) {
            note(list);
            list.scrollBy({ top: dy * (list === page ? innerHeight : list.clientHeight) * (read ? READ : STEP), behavior: "instant" });
            // What went out of sight isn't what the next key goes on from, nor what OK opens.
            if (read || current && !point(current)) mark(null);
            last = null;
            area = list === page ? null : list;
            return true;
        }
        // Bars that stay on the screen come after everything that scrolls.
        for (const c of others) if (point(c.e)) return choose(c.e);
        return false;
    }

    // To the button that stays at the foot of the screen, such as "Add to order", and back to
    // where you were. Without one, to the top of the page.
    function foot() {
        settle();
        const low = e => { const r = layer(e)?.getBoundingClientRect(); return r && r.height < innerHeight / 2 && r.bottom > innerHeight - 8; };
        if (current?.isConnected && low(current) && left?.isConnected && reveal(left)) return choose(left);
        const button = things().filter(({ e }) => low(e) && point(e)).reduce((a, b) => a && a.r.width >= b.r.width ? a : b, null);
        if (button && button.e !== current) {
            left = current;
            return choose(button.e);
        }
        const middle = current || under(innerWidth / 2, innerHeight / 2) || document.body;
        for (let list; (list = scroller(middle, -1)); ) list.scrollTo({ top: 0, behavior: "instant" });
        mark(null);
        last = area = null;
        return true;
    }

    // Some fields for a telephone number look like any other to the keypad.
    function dial(e) {
        if (e.localName !== "input" || e.type !== "text" || e.inputMode) return;
        const label = e.ariaLabel || e.placeholder || e.labels?.[0]?.textContent || "";
        if (/^\+\d[\d ]*$/.test(e.value) || /\b(tele)?(phone|mobile) (number|no\.?)/i.test(label)) e.inputMode = "tel";
    }

    function choose(e) {
        dial(e);
        mark(e);
        last = box(e);
        name = words(e);
        area = null;
        inside = e.localName === "iframe";
        entered = false;
        if (inside) e.focus();
        else if (document.activeElement !== e) document.activeElement?.blur?.();
        return true;
    }

    // Where OK should tap, in the page's own pixels.
    function target() {
        settle();
        if (!inside && !current && filled()) return locate();
        if (!current?.isConnected) return "";
        if (inside) {
            // One as low as a button holds just that, such as PayPal's, or the field for a card's number.
            const p = !entered && box(current)?.height < 100 && point(current);
            return p ? `${p.x} ${p.y}` : "";
        }
        known = {};
        const p = point(current);
        if (p?.click) current.click();
        else if (p) tapped = new Promise(done => {
            addEventListener("click", () => setTimeout(done), { capture: true, once: true });
            setTimeout(done, 500);              // it was gone before the finger came up
        });
        return p?.click ? true : p ? `${p.x} ${p.y}` : "";
    }

    // Done when the page has dealt with the last tap, so that a field it opens
    // has the focus by then.
    const landed = () => tapped?.then(follow);

    // That script runs in the page and this one out of its sight, so attributes are how the two speak. The other
    // one is for a page that has come without what it's for. Its words say why, and the host tells the shell. The
    // last one tells of a ride that goes on, and is set again each time the page has looked: see ride.h.
    function hear(changes) {
        if (changes.some(c => c.attributeName === NEXT)) follow();
        const live = document.documentElement?.getAttribute(LIVE);
        if (live != null && changes.some(c => c.attributeName === LIVE)) globalThis.webkit?.messageHandlers?.live?.postMessage(live.slice(0, 200));
        if (changes.some(c => c.attributeName === EMPTY)) globalThis.webkit?.messageHandlers?.site?.postMessage(document.documentElement.getAttribute(EMPTY)?.slice(0, 200) ?? null);
    }
    new MutationObserver(changes => globalThis.openflip.hear(changes)).observe(document, { attributes: true, subtree: true, attributeFilter: [NEXT, EMPTY, LIVE] });

    // A film that fills the screen has the keys for itself: see film.js. On the page, OK stops it or lets it go
    // on, unless something else is highlighted.
    const film = step => globalThis.openflipFilm?.key(step);
    function pause() {
        settle();
        return !inside && !!globalThis.openflipFilm?.pause(current?.isConnected && point(current) ? current : null);
    }
    // A QR code that fills the screen goes with any key, and OK on the page's own one brings it back: see code.js.
    const code = () => !!globalThis.openflipCode?.close();
    function enlarge() {
        settle();
        if (inside || !current?.isConnected || !current.hasAttribute("data-openflip-code")) return false;
        globalThis.openflipCode.show(current);
        return true;
    }
    globalThis.openflip = {
        move: (dx, dy) => code() || film(dx + dy) || glide(() => move(dx, dy)),
        target: () => arrive() || code() || film(0) || pause() || enlarge() || target(),
        landed, hear, foot: () => arrive() || foot(), drag, locate, filled: () => !inside && filled()
    };
})();
