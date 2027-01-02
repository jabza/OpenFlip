// Tells the host where on the page the film is: see film.h. Of several videos it
// is the one that started last, as in film-sink.c. A frame tells the page around
// it, which adds its own place. Runs apart from the page's own scripts.
(() => {
    "use strict";
    const TAG = "openflip-film ", EVERY = 250;
    let source = null, inner = "", sent = "", timer = 0;

    function place() {
        if (!source?.isConnected) return "";
        const r = source.getBoundingClientRect(), style = getComputedStyle(source);
        if (style.visibility === "hidden" || !r.width || !r.height) return "";
        if (source.localName === "video") return [r.x, r.y, r.width, r.height, style.objectFit].join(" ");
        const [x, y, width, height, fit] = inner.split(" ");
        return fit ? [r.x + source.clientLeft + +x, r.y + source.clientTop + +y, width, height, fit].join(" ") : "";
    }

    function tell() {
        const now = document.visibilityState === "hidden" ? "" : place();
        if (now === sent) return;
        sent = now;
        if (window === window.top) window.webkit.messageHandlers.film.postMessage(now);
        else window.parent.postMessage(TAG + now, "*");
    }

    // A page can move its video without any event, but not often.
    function follow(e) {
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
    globalThis.openflipFilm = () => {
        if (source?.isConnected) return;
        const all = [...videos(document)].filter(e => e.readyState > 1);
        const found = all.find(e => !e.paused) || all[0];
        if (found) follow(found);
    };
})();
