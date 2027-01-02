// A QR code on a page fills the screen once it comes into view, because on this
// small one a reader can't make out its dots otherwise. So does an Aztec code, as
// on train tickets. Back, OK or an arrow gives the page back, and OK on the code
// shows it again. It is drawn anew, dot by dot: dark on white, without blur, with
// the margin that readers need.
(() => {
    "use strict";
    const MARK = "data-openflip-code", NAMED = /\bqr|qr\b|qr[-_]?code|aztec|barcode/i, PICTURES = "canvas,img,svg";
    const SMALL = 56, TRIES = 6, MAX = 480, GLANCE = 32, BREATH = 50;
    const tell = open => globalThis.webkit?.messageHandlers?.code?.postMessage(open);

    // How light each pixel is, from 0 to 2550, or null if the page may not read the picture, because it comes from elsewhere.
    const ink = document.createElement("canvas").getContext("2d", { willReadFrequently: true });
    function light(source, w, h, smooth) {
        ink.canvas.width = w;
        ink.canvas.height = h;
        ink.imageSmoothingEnabled = smooth;
        ink.fillStyle = "#fff";
        ink.fillRect(0, 0, w, h);
        try {
            ink.drawImage(source, 0, 0, w, h);
            const { data } = ink.getImageData(0, 0, w, h), tones = new Uint16Array(w * h);
            for (let i = 0; i < tones.length; i++) tones[i] = data[4 * i] * 3 + data[4 * i + 1] * 6 + data[4 * i + 2];
            return tones;
        } catch {
            // What failed taints this canvas for good.
            ink.canvas.width = 0;
            return null;
        }
    }

    // A page has many pictures, and reading a whole one holds up the keys on this phone. A thousand of its pixels tell
    // most photos from a code, which has two tones and a good share of each.
    function photo(tones) {
        const low = Math.min(...tones), high = Math.max(...tones), part = (high - low) / 4;
        let dark = 0, bright = 0;
        for (const tone of tones) tone < low + part ? dark++ : tone > high - part && bright++;
        return high - low < 600 || Math.min(dark, bright) < tones.length / 10 || dark + bright < tones.length / 2;
    }

    // The picture as dark and light dots, null if the page may not read it, and no dots for a photo.
    // A drawing has no pixels to pick from. Drawn small, the dots of a code run into grey, so it is read whole.
    function read(source, w, h, drawing) {
        const tones = drawing ? [] : light(source, GLANCE, GLANCE, false);
        if (!tones || !drawing && photo(tones)) return tones && { w: 0, h: 0, dark: [] };
        const scale = Math.min(1, MAX / Math.max(w, h));
        w = Math.round(w * scale);
        h = Math.round(h * scale);
        const all = light(source, w, h, true);
        return all && { w, h, dark: all.map(tone => tone < 1280) };
    }

    // The rows of the code in such a picture, or null.
    function decode({ w, h, dark }, flip) {
        const at = (x, y) => dark[(y | 0) * w + (x | 0)] !== flip;
        let left = w, right = -1, top = h, bottom = -1;
        for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) if (at(x, y)) {
            if (x < left) left = x;
            if (x > right) right = x;
            if (y < top) top = y;
            bottom = y;
        }
        const width = right - left + 1, height = bottom - top + 1;
        if (width < 21 || Math.abs(width - height) > width * .06) return null;
        const grid = n => Array.from({ length: n }, (_, y) => Array.from({ length: n }, (_, x) =>
            +at(left + (x + .5) * width / n, top + (y + .5) * height / n)));
        // Three corners of a QR code have the same square, seven dots wide, and a dotted line runs between them.
        let run = 0;
        while (run < width && at(left + run, top + height * .01)) run++;
        const ring = (x, y) => Math.max(Math.abs(x - 3), Math.abs(y - 3)) !== 2;
        for (const near of [0, -1, 1, -2, 2]) {
            const n = 17 + 4 * (Math.round((width * 7 / run - 17) / 4) + near);
            if (!(n >= 21 && n <= 177 && n <= width)) continue;
            const rows = grid(n);
            let wrong = 0;
            for (let y = 0; y < 7; y++) for (let x = 0; x < 7; x++)
                wrong += (rows[y][x] !== +ring(x, y)) + (rows[y][n - 7 + x] !== +ring(x, y)) + (rows[n - 7 + y][x] !== +ring(x, y));
            for (let i = 8; i < n - 8; i++) wrong += (rows[6][i] === i % 2) + (rows[i][6] === i % 2);
            if (wrong <= 6 + n / 20) return rows;
        }
        // An Aztec code has rings around its middle, one dot wide each.
        const middle = [left + width / 2, top + height / 2], rings = [[1, 0], [-1, 0], [0, 1], [0, -1]].map(([dx, dy]) => {
            const ends = [];
            for (let i = 0, was = at(...middle); ends.length < 5 && i < width / 2 - 1; i++) {
                const now = at(middle[0] + dx * i, middle[1] + dy * i);
                if (now !== was) ends.push(i);
                was = now;
            }
            return ends;
        });
        if (!at(...middle) || rings.some(r => r.length < 5)) return null;
        const dot = rings.reduce((sum, r) => sum + r[4] / 4.5, 0) / 4;
        if (dot < 1 || rings.some(r => r.some((end, i) => Math.abs(end / dot - i - .5) > .45))) return null;
        const n = 2 * Math.round((width / dot - 1) / 2) + 1;
        return n >= 15 && n <= 151 ? grid(n) : null;
    }

    // What a canvas, a picture or a drawing shows: rows, a picture to enlarge as it is, or null.
    async function look(e) {
        let source = e, w = e.width, h = e.height, drawing = e.localName === "svg";
        if (e.localName === "img") {
            if (!e.complete || !e.naturalWidth) return null;
            // A drawing has no size of its own, or a tiny one.
            const wide = Math.max(e.naturalWidth, 480);
            drawing = /\.svg\b|^data:image\/svg/i.test(e.currentSrc);
            [w, h] = drawing ? [wide, wide * e.naturalHeight / e.naturalWidth] : [e.naturalWidth, e.naturalHeight];
        } else if (drawing) {
            const copy = e.cloneNode(true);
            copy.setAttribute("xmlns", "http://www.w3.org/2000/svg");
            copy.setAttribute("width", w = 480);
            copy.setAttribute("height", h = 480);
            source = new Image();
            source.src = "data:image/svg+xml," + encodeURIComponent(new XMLSerializer().serializeToString(copy));
            try { await source.decode(); } catch { return null; }
        }
        if (!w || !h) return null;
        const dots = read(source, w, h, drawing);
        if (dots) return decode(dots, 0) || decode(dots, 1);
        const about = [e.id, e.className, e.alt, e.src, e.ariaLabel, e.parentElement?.className, e.parentElement?.id].join(" ");
        return e.localName === "img" && NAMED.test(about) ? e.currentSrc : null;
    }

    let panel = null, paper = null, source = null, shows = "", timer = 0, left = "";
    function draw(code) {
        const text = typeof code === "string" ? code : code.map(row => row.join("")).join();
        if (text === shows) return;
        shows = text;
        let picture;
        if (typeof code === "string") {
            picture = new Image();
            picture.src = code;
        } else {
            const n = code.length, edge = 2, pen = (picture = document.createElement("canvas")).getContext("2d");
            picture.width = picture.height = n + 2 * edge;
            pen.fillStyle = "#fff";
            pen.fillRect(0, 0, n + 2 * edge, n + 2 * edge);
            pen.fillStyle = "#000";
            code.forEach((row, y) => row.forEach((dark, x) => dark && pen.fillRect(x + edge, y + edge, 1, 1)));
        }
        paper.replaceChildren(picture);
    }

    function open(e, code) {
        if (!panel) {
            const style = new CSSStyleSheet();
            const host = { position: "fixed", inset: 0, "box-sizing": "border-box", width: "100vw", "max-width": "none", height: "100vh",
                "max-height": "none", margin: 0, border: 0, padding: 0, background: "#fff", overflow: "hidden" };
            style.replaceSync(":host{" + Object.entries(host).map(([name, value]) => `${name}:${value}!important;`).join("") + "}" +
                "div{display:flex;height:100%;align-items:center}canvas,img{width:100vw;height:100vw;object-fit:contain;image-rendering:pixelated}");
            panel = document.createElement("div");
            panel.popover = "manual";
            paper = document.createElement("div");
            const inside = panel.attachShadow({ mode: "closed" });
            inside.adoptedStyleSheets = [style];
            inside.append(paper);
        }
        source = e;
        shows = "";
        draw(code);
        document.documentElement.append(panel);
        panel.showPopover();
        tell(true);
        // Many a code is only good for some seconds, and goes once it has been read.
        timer = setInterval(async () => {
            if (!source) return;
            const r = source.getBoundingClientRect(), now = source.isConnected && source.checkVisibility() && r.width > SMALL && await look(source);
            if (now) draw(now);
            else if (source && !gone++) return;
            else close();
            gone = 0;
        }, 1000);
    }
    let gone = 0;

    function close() {
        if (!source) return false;
        clearInterval(timer);
        source = null;
        left = location.href;
        panel.remove();
        tell(false);
        return true;
    }

    // Only what is in view gets looked at: most of it once, a canvas a few times, as it may still be empty.
    const tries = new WeakMap(), known = new WeakSet(), near = new Set();
    let busy = false;
    async function check() {
        if (busy) return;
        busy = true;
        for (const e of near) {
            // Keys go first. A film that fills the screen keeps it, and the code can wait.
            await new Promise(done => setTimeout(done, BREATH));
            if (document.fullscreenElement) break;
            const count = (tries.get(e) || 0) + 1, code = e.isConnected && count <= TRIES && await look(e);
            tries.set(e, count);
            if (!code) {
                if (e.localName !== "canvas" || count >= TRIES || !e.isConnected) near.delete(e);
                continue;
            }
            near.delete(e);
            e.setAttribute(MARK, "");
            if (!source && left !== location.href && e.checkVisibility()) open(e, code);
        }
        busy = false;
        if (near.size && !document.fullscreenElement) setTimeout(check, 1500);
    }
    document.addEventListener("fullscreenchange", () => { if (near.size) setTimeout(check, 300); });
    const sight = new IntersectionObserver(entries => {
        for (const { target: e, isIntersecting, intersectionRatio, boundingClientRect: r } of entries) {
            const square = r.width >= SMALL && Math.abs(r.width - r.height) < r.width * .15;
            if (isIntersecting && square && intersectionRatio > .7) near.add(e);
            else near.delete(e);
        }
        if (near.size) setTimeout(check, 300);
    }, { threshold: [0, .75] });

    let waiting = 0;
    function find() {
        waiting = 0;
        for (const e of document.querySelectorAll(PICTURES)) if (!known.has(e)) {
            known.add(e);
            sight.observe(e);
        }
    }
    const later = () => { waiting ||= setTimeout(find, 700); };
    new MutationObserver(later).observe(document, { childList: true, subtree: true });
    // Another picture in the same place.
    document.addEventListener("load", e => {
        if (e.target.localName !== "img" || !known.has(e.target)) return;
        tries.delete(e.target);
        sight.unobserve(e.target);
        sight.observe(e.target);
    }, true);
    later();

    globalThis.openflipCode = {
        close,
        // OK on a code that is on the page.
        async show(e) { const code = await look(e); if (code && !source && !document.fullscreenElement) open(e, code); }
    };
})();
