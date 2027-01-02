// Tells the host where on the page the film is: see film.h. Of several videos it
// is the one that started last, as in film-sink.c. A frame tells the page around
// it, which adds its own place. Runs apart from the page's own scripts.
//
// It also does what the page's menu and the keys want of the film. A page's own
// buttons for that are made for a finger, and hide while the film runs.
(() => {
    "use strict";
    const TAG = "openflip-film ", EVERY = 250, FULL = "openflip-full", WORDS = "data-openflip-subtitles";
    const JUMP = 10, SHOWN = 2500, LOOK = 2000;
    let source = null, inner = "", sent = "", timer = 0, words = 1, looked = 0;

    // 1 without subtitles, 2 if they are off and 3 if they are on. A player that draws its own
    // has an answer from the site's script, see sites/m.youtube.com.js.
    function subtitles(turn) {
        looked = Date.now();
        // One dot of the screen, for the size of the letters in film_follow(). WebKit forgets
        // a page's zoom for letters that are measured in vmin. A frame can be narrower.
        document.documentElement.style.setProperty("--openflip-dot", Math.max(1, Math.min(innerWidth, innerHeight) / 240) + "px");
        source.dispatchEvent(new Event(turn ? "openflip-subtitles-turn" : "openflip-subtitles", { bubbles: true }));
        if (source.hasAttribute(WORDS)) return +source.getAttribute(WORDS);
        const all = [...source.textTracks].filter(t => t.kind === "subtitles" || t.kind === "captions");
        const on = all.filter(t => t.mode === "showing"), short = t => t.language.slice(0, 2);
        if (!turn) return !all.length ? 1 : on.length ? 3 : 2;
        const mine = all.find(t => short(t) === navigator.language.slice(0, 2)) || all[0];
        if (on.length) for (const t of on) t.mode = "disabled";
        else if (mine) mine.mode = "showing";
        return !all.length ? 1 : on.length ? 2 : 3;
    }

    function place() {
        if (!source?.isConnected) return "";
        const r = source.getBoundingClientRect(), style = getComputedStyle(source);
        if (style.visibility === "hidden" || !r.width || !r.height) return "";
        if (source.localName === "video") {
            if (Date.now() - looked > LOOK) words = subtitles();
            const across = source.videoWidth || r.width, down = source.videoHeight || r.height;
            return [r.x, r.y, r.width, r.height, style.objectFit, words, across > down * 1.2 ? 1 : 0].join(" ");
        }
        const [x, y, ...rest] = inner.split(" ");
        return rest.length ? [r.x + source.clientLeft + +x, r.y + source.clientTop + +y, ...rest].join(" ") : "";
    }

    function tell() {
        const now = document.visibilityState === "hidden" ? "" : place();
        if (!now && open()) sheet.hidePopover();
        if (now === sent) return;
        sent = now;
        if (window === window.top) window.webkit.messageHandlers.film.postMessage(now);
        else window.parent.postMessage(TAG + now, "*");
    }

    // A page can move its video without any event, but not often.
    function follow(e) {
        if (e !== source) looked = 0;
        source = e;
        if (e && !timer) timer = setInterval(tell, EVERY);
        if (!e) timer = clearInterval(timer) || 0;
        tell();
    }

    const video = e => e.target?.localName === "video" ? e.target : null;
    const listen = (name, run) => window.addEventListener(name, run, { capture: true, passive: true });
    listen("playing", e => video(e) && follow(video(e)));
    listen("loadeddata", e => video(e) && !source?.isConnected && follow(video(e)));
    listen("emptied", e => video(e) && source === video(e) && follow(null));
    for (const name of ["scroll", "resize", "fullscreenchange", "visibilitychange"]) listen(name, () => source && tell());
    // First of all listeners, so the page never sees these messages.
    listen("message", e => {
        if (typeof e.data !== "string" || !e.data.startsWith(TAG)) return;
        e.stopImmediatePropagation();
        if (e.source === window.parent && window !== top) {
            const [what, step] = e.data.slice(TAG.length).split(" ");
            if (source) run(what, +step);
            return;
        }
        const frame = [...document.querySelectorAll("iframe")].find(f => f.contentWindow === e.source);
        if (!frame) return;
        inner = e.data.slice(TAG.length);
        if (inner) follow(frame);
        else if (source === frame) follow(null);
    });

    // The events of a video inside a shadow tree stay in there. The host asks for
    // this when it has pictures and no place for them.
    function* videos(root) {
        for (const e of root.querySelectorAll("*")) {
            if (e.localName === "video") yield e;
            if (e.shadowRoot) yield* videos(e.shadowRoot);
        }
    }
    function find() {
        if (source?.isConnected) return;
        const all = [...videos(document)].filter(e => e.readyState > 1);
        const found = all.find(e => !e.paused) || all[0];
        if (found) follow(found);
    }

    // For a moment after each key, and in full screen as long as the film stands still: the
    // time, above everything else on the page. At the top, as subtitles are further down.
    let sheet = null, time = null, part = null, hide = 0;
    const clock = s => [s / 3600, s / 60 % 60, s % 60].map(n => String(Math.floor(n)).padStart(2, "0")).join(":").replace(/^00:0?/, "");
    const open = () => sheet?.matches(":popover-open");
    function draw() {
        const { currentTime: now, duration: end } = source;
        time.textContent = clock(now) + (end < Infinity ? " / " + clock(end) : "");
        time.className = source.paused ? "still" : "";
        part.style.width = (end < Infinity ? 100 * now / end : 100) + "%";
    }
    function show() {
        if (!sheet) {
            const style = new CSSStyleSheet(), bar = document.createElement("div");
            const host = { position: "fixed", inset: "0 0 auto", "box-sizing": "border-box", width: "100%", "max-width": "none", height: "auto",
                margin: 0, border: 0, padding: "2vmin 4vmin 3.5vmin", background: "rgba(0,0,0,.65)", color: "#fff", font: "bold 6vmin/8vmin sans-serif" };
            style.replaceSync(":host{" + Object.entries(host).map(([name, value]) => `${name}:${value}!important;`).join("") + "}p{margin:0}" +
                ".still::before{content:'';display:inline-block;width:1.5vmin;height:5vmin;border:solid;border-width:0 1.5vmin;margin-right:3vmin;vertical-align:-.7vmin}" +
                "div{height:1vmin;margin-top:1vmin;background:rgba(255,255,255,.35)}i{display:block;height:100%;background:#fff}");
            sheet = document.createElement("div");
            sheet.popover = "manual";
            time = document.createElement("p");
            part = document.createElement("i");
            bar.append(part);
            const inside = sheet.attachShadow({ mode: "closed" });
            inside.adoptedStyleSheets = [style];
            inside.append(time, bar);
        }
        draw();
        if (!sheet.isConnected) document.documentElement.append(sheet);
        if (!open()) sheet.showPopover();
        clearTimeout(hide);
        if (!source.paused || !document.fullscreenElement) hide = setTimeout(() => open() && sheet.hidePopover(), SHOWN);
    }
    listen("timeupdate", e => e.target === source && open() && draw());
    listen("playing", e => e.target === source && open() && show());

    // What the film is full of: itself, and what the site lays over it, such as its
    // subtitles. That is everything around it that is no larger.
    function player(film) {
        if (film.localName !== "video") return film;
        const r = film.getBoundingClientRect();
        let whole = film;
        for (let e = film; (e = e.parentElement || e.getRootNode().host) && e !== document.body;) {
            const b = e.getBoundingClientRect();
            if (b.width > r.width + 2 || b.height > r.height + 2) break;
            if (b.width > r.width - 2 && b.height > r.height - 2) whole = e;
        }
        return whole;
    }

    let filled = [];
    function run(what, step) {
        if (source.localName !== "video") source.contentWindow?.postMessage(`${TAG}${what} ${step}`, "*");
        else if (what === "ready") filled = [source, player(source)];      // while they have their own sizes
        else if (what === "fill") {
            filled.forEach(e => e.setAttribute(FULL, ""));
            if (filled[1] === source) {
                source.popover = "manual";
                source.showPopover();
            }
        } else if (what === "leave") {
            filled.forEach(e => e.removeAttribute(FULL));
            if (filled[1] === source) source.removeAttribute("popover");
            filled = [];
            if (open()) sheet.hidePopover();
        } else if (what === "subtitles") {
            words = subtitles(true);
            tell();
        } else {
            const all = source.seekable, last = all.length - 1;
            if (what === "pause") source.paused ? source.play().catch(() => {}) : source.pause();
            else if (last >= 0) source.currentTime = Math.min(Math.max(source.currentTime + step * JUMP, all.start(0)), all.end(last));
            show();
        }
    }
    listen("fullscreenchange", () => source && !document.fullscreenElement && run("leave", 0));

    globalThis.openflipFilm = {
        find,
        subtitles: () => source && run("subtitles", 0),
        // False if the page doesn't let it.
        async full() {
            if (!source?.isConnected) return false;
            // A film alone would get WebKit's own buttons, which need a finger. So the page
            // gets the screen, and the film goes over all of it.
            run("ready", 0);
            const whole = player(source), alone = whole === source && source.localName === "video";
            try { await (alone ? document.documentElement : whole).requestFullscreen(); } catch { return false; }
            run("fill", 0);
            return true;
        },
        // For OK on the film itself, or with nothing highlighted: false if that means something else.
        pause(e) {
            if (!source?.isConnected) return false;
            const r = source.getBoundingClientRect(), b = e ? e.getBoundingClientRect() : r;
            if (r.bottom <= 0 || r.top >= innerHeight || !r.width) return false;
            if (e && !(e.contains(source) || player(source).contains(e)) || b.width * b.height < r.width * r.height * 0.7) return false;
            run("pause", 0);
            return true;
        },
        // The keys while a film fills the screen. OK stops it or lets it go on, and the
        // arrows jump. False if they belong to the page.
        key(step) {
            if (!document.fullscreenElement || !source?.isConnected) return false;
            const r = source.getBoundingClientRect();
            if (r.width < innerWidth * 0.9 && r.height < innerHeight * 0.9) return false;
            run(step ? "jump" : "pause", step);
            return true;
        }
    };
})();
