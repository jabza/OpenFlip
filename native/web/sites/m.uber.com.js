// Runs inside Uber's page for a ride, before its scripts.
(() => {
  // Uber draws the ground of its map in 3D. That code is the biggest part of the page, 1.4 MB, and the map then takes
  // more memory than all the rest. So that one file is never fetched, and the page gets these small parts in its place:
  // the ground is made of OpenStreetMap's pictures, and a way is a line on them. The places, the car, its time and
  // what of the map to show are still Uber's own. Should Uber number its files anew, this finds nothing and the code
  // loads as before. Should the page want something that these parts don't have, it loads again with Uber's own code,
  // for that file and that day.
  const MAP = /\/client-(35305)-[^/]*\.js$/, REACT = "__fusion__95b4ba69e5";
  // The page is drawn smaller than it says. With this size each dot of a picture is a dot of the screen. Uber's zoom
  // counts pictures of 512, so it's SHARP less than that of the pictures.
  const SIDE = 256 / 0.75, SHARP = Math.log2(512 / SIDE), EDGE = { left: 26, right: 26, top: 30, bottom: 14 };
  const flat = ([longitude, latitude], zoom) => {
    const all = 512 * 2 ** zoom, up = Math.sin(latitude * Math.PI / 180);
    return [all * (longitude + 180) / 360, all * (0.5 - Math.log((1 + up) / (1 - up)) / (4 * Math.PI))];
  };
  const round = ([x, y], zoom) => {
    const all = 512 * 2 ** zoom;
    return [x / all * 360 - 180, Math.atan(Math.sinh(Math.PI * (1 - 2 * y / all))) * 180 / Math.PI];
  };
  const sharp = zoom => Math.floor(zoom + SHARP + 0.01);
  class Layer {
    constructor(props) { this.props = props; this.id = props.id; }
    clone(props) { return new this.constructor({ ...this.props, ...props }); }
  }
  const parts = {
    // The ground, with the ways and then the places on it
    81502(React) {
      const { createElement: make, useState, useRef, useLayoutEffect } = React;
      const line = { fill: "none", stroke: "#000", strokeWidth: 5, strokeLinecap: "round", strokeLinejoin: "round" };
      const shapes = (project, metre) => ({
        Polyline: ({ path }) => make("polyline", { ...line, points: path.map(project).join(" ") }),
        Arc: ({ from, to }) => make("polyline", { ...line, points: [from.coordinates, to.coordinates].map(project).join(" ") }),
        Polygon: ({ points }) => make("polygon", { ...line, strokeWidth: 2, fill: "#276ef133", stroke: "#276ef1", points: points.map(project).join(" ") }),
        Scatterplot: ({ coordinates }) => { const [cx, cy] = project(coordinates); return make("circle", { cx, cy, r: 2.5 }); },
        GeoCircle: ({ position, radius }) => { const [cx, cy] = project(position); return make("circle", { ...line, strokeWidth: 2, fill: "#00000018", cx, cy, r: radius * metre }); },
      });
      return { A: ({ initialViewState: at, layers, children }) => {
        const box = useRef(null), [[width, height], fit] = useState([0, 0]);
        useLayoutEffect(() => {
          const look = () => fit([box.current.clientWidth, box.current.clientHeight]), sizes = new ResizeObserver(look);
          look();
          sizes.observe(box.current);
          return () => sizes.disconnect();
        }, []);
        const level = Math.max(0, Math.min(19, sharp(at.zoom))), zoom = level - SHARP, count = 2 ** level;
        const middle = flat([at.longitude, at.latitude], zoom), left = Math.round(middle[0] - width / 2), top = Math.round(middle[1] - height / 2);
        const project = place => { const [x, y] = flat(place, zoom); return [x - left, y - top]; };
        const viewport = { width, height, zoom, longitude: at.longitude, latitude: at.latitude, project, unproject: ([x, y]) => round([x + left, y + top], zoom) };
        const pictures = [];
        if (width) for (let y = Math.floor(top / SIDE); y * SIDE < top + height; ++y) for (let x = Math.floor(left / SIDE); x * SIDE < left + width; ++x) {
          if (y < 0 || y >= count) continue;
          const name = `${level}/${(x % count + count) % count}/${y}`;
          pictures.push(make("img", { key: name + x, alt: "", draggable: false, src: `https://tile.openstreetmap.org/${name}.png`,
            style: { position: "absolute", left: x * SIDE - left, top: y * SIDE - top, width: SIDE, height: SIDE, maxWidth: "none" } }));
        }
        const metre = 512 * 2 ** zoom / (40075017 * Math.cos(at.latitude * Math.PI / 180)), shape = shapes(project, metre);
        return make("div", { ref: box, className: "openflip-map", style: { position: "absolute", inset: 0, overflow: "hidden" } },
          make("div", { key: "ground", className: "openflip-ground" }, pictures),
          make("svg", { key: "ways", style: { position: "absolute", width: "100%", height: "100%" } }, (layers ?? []).flatMap(({ id, props }) =>
            (props.data ?? []).map((one, i) => React.cloneElement(shape[props.type]?.(one) ?? make("g"), { key: id + i })))),
          [children].flat().map((child, i) => make(React.Fragment, { key: i }, typeof child === "function" ? child({ viewport }) : child)),
          make("small", { key: "source", className: "openflip-source" }, "\u00a9 OpenStreetMap"));
      } };
    },
    36028: React => ({ A: class extends React.Component {
      componentDidMount() { this.props.onLoad?.(); }
      getMap() { return { on() {}, off() {}, once() {} }; }
      render() { return null; }
    } }),
    69847: React => ({
      uA: ({ viewport, zIndex, children }) => React.createElement("div", { style: { position: "absolute", inset: 0, pointerEvents: "none", overflow: "hidden", zIndex } },
        React.Children.map(children, child => {
          const [x, y] = viewport.project(child.props.coordinates);
          return x < 0 || y < 0 || x > viewport.width || y > viewport.height ? null : React.cloneElement(child, { x, y });
        })),
      Dy: ({ x, y, coordinates, style, children, ...rest }) => React.createElement("div", { style: { position: "absolute", transform: `translate(${x}px, ${y}px)` } },
        React.createElement("div", { ...rest, style: { userSelect: "none", ...style } }, children)),
    }),
    // What of the map to show, so that all of these places are on it
    77808: () => ({ A: ({ bounds, width, height }) => {
      const ends = bounds.map(place => flat(place, 0)), room = [width - EDGE.left - EDGE.right, height - EDGE.top - EDGE.bottom];
      const wanted = Math.min(...room.map((space, i) => Math.log2(Math.max(space, 20) / Math.max(Math.abs(ends[0][i] - ends[1][i]), 1e-5))));
      const zoom = sharp(wanted) - SHARP, all = 2 ** zoom;
      const [x, y] = [0, 1].map(i => (ends[0][i] + ends[1][i]) / 2 * all);
      const [longitude, latitude] = round([x + (EDGE.right - EDGE.left) / 2, y + (EDGE.bottom - EDGE.top) / 2], zoom);
      return { longitude, latitude, zoom };
    } }),
    10770: () => ({ A: class extends Layer {} }),
    11250: () => ({ A: class extends Layer {} }),
    56439: () => ({ A: class extends Layer {} }),
    79536: () => ({ A: class extends Layer {} }),
    14039: () => ({ A: class {} }),
    96538: () => ({ A: class {} }),
    48370: () => ({ y: () => "" }),
    53109: () => ({ A: () => {} }),
    24375: () => ({ A: class { setMap() {} setProps() {} finalize() {} } }),
    35302: () => ({ aH: class { load() { return new Promise(() => {}); } } }),
    // How long a way is, in metres
    46045: () => ({ A: ({ geometry }) => geometry.coordinates.reduce((all, to, i, { [i - 1]: from }) => from ? all + Math.hypot(to[1] - from[1],
      (to[0] - from[0]) * Math.cos(to[1] * Math.PI / 180)) * 111195 : 0, 0) }),
    77474: () => ({ uG: place => place.geometry?.coordinates ?? place.coordinates ?? place }),
  };
  // Google's way to write a line
  const written = {
    decode(text, digits = 5) {
      const places = [], at = [0, 0];
      for (let i = 0, n = 0; i < text.length; ++n) {
        let value = 0, shift = 0, byte;
        do value |= ((byte = text.charCodeAt(i++) - 63) & 31) << shift, shift += 5; while (byte >= 32);
        at[n % 2] += value & 1 ? ~(value >> 1) : value >> 1;
        if (n % 2) places.push(at.map(a => a / 10 ** digits));
      }
      return places;
    },
    encode(places, digits = 5) {
      let text = "", at = [0, 0];
      for (const place of places) for (const i of [0, 1]) {
        const next = Math.round(place[i] * 10 ** digits);
        let value = next - at[i] << 1;
        if (next < at[i]) value = ~value;
        at[i] = next;
        for (; value >= 32; value >>= 5) text += String.fromCharCode((32 | value & 31) + 63);
        text += String.fromCharCode(value + 63);
      }
      return text;
    },
  };
  const OWN = "openflip-map", today = file => `${Math.floor(Date.now() / 86400000)} ${file}`;
  let file = "";
  const lacking = () => {
    try {
      if (localStorage.getItem(OWN) === today(file)) return;
      localStorage.setItem(OWN, today(file));
      location.reload();
    } catch {}
  };
  const checked = value => typeof value !== "function" || /^class/.test(value) ? value : (...all) => {
    try { return value(...all); } catch (error) { lacking(); throw error; }
  };
  const { set, ...rest } = Object.getOwnPropertyDescriptor(HTMLScriptElement.prototype, "src");
  Object.defineProperty(HTMLScriptElement.prototype, "src", { ...rest, set(address) {
    const map = MAP.exec(address);
    if (!map || localStorage.getItem(OWN) === today(address)) return set.call(this, address);
    file = address;
    const modules = { 19663: module => { module.exports = written; }, 99043: module => { module.exports = ""; } };
    for (const [id, part] of Object.entries(parts)) modules[id] = (module, exports, need) => {
      for (const [name, value] of Object.entries(part(need(REACT)))) {
        const safe = checked(value);
        need.d(exports, { [name]: () => safe });
      }
      module.exports = new Proxy(exports, { get(all, name) {
        if (name.length < 3 && !(name in all)) lacking();
        return all[name];
      } });
    };
    // Parts that nobody has
    const others = ({ m: known }) => Object.setPrototypeOf(known, new Proxy(Object.prototype, { get: (all, name) => name in all ? all[name] : lacking }));
    (self.webpackChunkFusion = self.webpackChunkFusion ?? []).push([[+map[1]], modules, others]);
    setTimeout(() => this.dispatchEvent(new Event("load")));
  } });
  // Uber refuses a page narrower than 302 points. With the page made larger this screen is, and the page still fits.
  // And a car that moves 20 times a second would keep this phone's processor busy. Every four seconds is enough.
  const { matchMedia } = window, answers = { "(max-width: 301px)": "not all", "(prefers-reduced-motion: reduce)": "all" };
  window.matchMedia = query => matchMedia.call(window, answers[query] ?? query);
  // Uber has a newer way to show a ride, which it turns on for some people: the map follows the car, closer to you the
  // nearer it is, and the way behind it goes.
  const SWITCHES = "__FUSION_PLUGIN_PARAMETERS__", FOLLOW = { namespace: "web-plan", key: "enable.map.improvements.m1", value: true, valueType: "VALUE_TYPE_BOOL" };
  const switches = new MutationObserver(() => {
    const list = document.getElementById(SWITCHES);
    if (!list) return;
    switches.disconnect();
    try {
      const all = JSON.parse(list.textContent.replace(/\\u0022/g, '"'));
      all.parameters[`${FOLLOW.namespace}.${FOLLOW.key}`] = FOLLOW;
      list.textContent = JSON.stringify(all);
    } catch {}
  });
  switches.observe(document, { childList: true, subtree: true });
  addEventListener("DOMContentLoaded", () => switches.disconnect());
  // What the phone says about a ride while it goes on: see "While a ride goes on" in docs/web-tool-host.md.
  // A car is here once Uber's own title says so, which goes by the driver. ArrivingAtPickup can still have minutes to go.
  const STAGES = { Dispatching: "search", WaitingForPickup: "coming", ArrivingAtPickup: "coming", OnTrip: "riding" }, LIVE = "data-openflip-live";
  let riding = false, answered = 0;
  const report = status => {
    if (!status?.clientStatus) return;
    const ride = status.trip, stage = ride && (ride.driver?.status === "Arrived" && ride.clientStatus !== "OnTrip" ? "here" : STAGES[ride.clientStatus]);
    const number = stage === "coming" ? ride.eta : stage === "riding" ? ride.etaToDestination / 60 : NaN, { licensePlate, description, colorTranslatedName } = ride?.vehicle ?? {};
    const colour = description?.toLowerCase().includes(colorTranslatedName?.toLowerCase()) ? "" : colorTranslatedName;
    const car = [licensePlate, [colour, description].filter(Boolean).join(" ")].filter(Boolean).join(" \u00b7 ");
    const goal = ride?.waypoints?.findLast(({ type }) => type === "Dropoff")?.title ?? "";
    let words = (stage === "coming" || stage === "here" ? car : goal).replace(/\s+/g, " ");
    while (new TextEncoder().encode(words).length > 79) words = words.slice(0, -1);
    [riding, answered] = [!!stage, performance.now()];
    document.documentElement.setAttribute(LIVE, stage ? `${stage} ${number > 0 ? Math.round(number) : -1}\n${words}` : "");
  };
  const { send } = XMLHttpRequest.prototype;
  XMLHttpRequest.prototype.send = function (body) {
    if (typeof body === "string" && body.includes("query GetStatus(")) this.addEventListener("load", () => {
      try { report(JSON.parse(this.responseText).data.status); } catch {}
    });
    return send.call(this, body);
  };
  // Uber asks only while somebody sees the page. During a ride it may also look every 15 seconds while the phone shows
  // something else.
  let peeking = false;
  const hidden = Object.getOwnPropertyDescriptor(Document.prototype, "hidden").get;
  for (const [name, seen] of [["hidden", false], ["visibilityState", "visible"]]) {
    const { get, ...rest } = Object.getOwnPropertyDescriptor(Document.prototype, name);
    Object.defineProperty(Document.prototype, name, { ...rest, get() { return peeking ? seen : get.call(this); } });
  }
  setInterval(() => {
    const look = riding && hidden.call(document) && performance.now() - answered > 15000;
    if (look === peeking) return;
    peeking = look;
    document.dispatchEvent(new Event("visibilitychange", { bubbles: true }));
  }, 1000);
  // OK on a ride chooses it, and then the next step is the button that asks for it. It lies below all the other
  // rides. OK on the chosen one would open its details instead. Nobody gets a ride by pressing OK twice in a hurry.
  const RIDE = '[data-testid="product_selector.list_item"]', ASK = '[data-testid^="request_trip_button"]', HURRY = 800;
  let chosen = -HURRY;
  addEventListener("click", event => {
    const ride = event.target.closest?.(RIDE);
    const stop = ride ? ride.ariaSelected === "true" : event.target.closest?.(ASK) && performance.now() - chosen < HURRY;
    if (ride) {
      chosen = performance.now();
      document.querySelector(ASK)?.setAttribute("data-keypad-next", "");
    }
    if (stop) event.stopImmediatePropagation();
  }, true);
  // The highlight begins at the ride that Uber chose. Without any rides the phone says so, in Uber's words or its own.
  const FAULT = '[data-testid="product_selector.error.title"]', PATIENCE = 30000, EMPTY = "data-openflip-empty";
  let trip = null, since = 0, met = false;
  setInterval(() => {
    document.documentElement.toggleAttribute("data-openflip-ride", /^\/go\/(on-trip|dispatching)\/?$/.test(location.pathname));
    const now = location.pathname.startsWith("/go/product-selection") ? "" + new URLSearchParams(location.search).getAll("drop[0]") : null;
    if (now !== trip) [trip, since, met] = [now, performance.now(), false];
    const ride = now !== null && (document.querySelector(RIDE + "[aria-selected=true]") ?? document.querySelector(RIDE));
    if (ride && !met && !document.querySelector("[data-keypad]")) ride.setAttribute("data-keypad-next", "");
    if (ride) [since, met] = [performance.now(), true];
    const fault = document.querySelector(FAULT), root = document.documentElement;
    const empty = now === null || ride ? null : fault ? `${fault.textContent}\n${fault.nextElementSibling?.textContent ?? ""}` :
      performance.now() - since > PATIENCE ? "" : null;
    if (empty === root.getAttribute(EMPTY)) return;
    if (empty === null) root.removeAttribute(EMPTY);
    else root.setAttribute(EMPTY, empty);
  }, 500);
  // Uber's pages come with word of whether anybody is signed in. The phone's start screen wants to know.
  addEventListener("DOMContentLoaded", () => {
    for (const { textContent } of document.querySelectorAll('script[type="application/json"]')) {
      const said = /isLoggedIn(?:"|\\u0022):(true|false)/.exec(textContent);
      if (said) document.documentElement.dataset.openflipAccount = said[1] === "true" ? "in" : "out";
    }
  });
})();
