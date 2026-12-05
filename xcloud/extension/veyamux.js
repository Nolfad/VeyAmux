// VeyAmux's bridge in xbox.com/play (ungoogled-chromium, headless; see src/Xcloud.h). It runs in the page after Better
// xCloud and:
// - captures its own tab (menus and game; accepted without a dialog by --auto-accept-this-tab-capture) and sends each
//   picture to VeyAmux as I420,
// - taps the game's sound (the WebRTC audio track the page plays) and sends it as 48 kHz int16,
// - shows the page one virtual gamepad that VeyAmux drives (the real ones stay VeyAmux's), and sends its rumble back.
// config.js (written by VeyAmux at every start) holds the port and the one-time token of the local WebSocket.
(() => {
    "use strict";
    const cfg = window.__veyamux;
    if (!cfg || window.top !== window) return;
    delete window.__veyamux;

    // ---- the connection (reconnects: the page may reload)
    let ws = null;
    // where the page is and how its capture goes, for VeyAmux's log and window (no ids, no query strings)
    let captureState = "starting";
    let padMessages = 0, padPolls = 0, direct = false, soundFrames = 0, soundRateTold = false;   // (for the log: does the page ask for the controller at all)
    // the game's picture on its launch page: the page's og:image, or its biggest box art from Microsoft's store
    const gameImage = () => {
        const og = (document.querySelector('meta[property="og:image"]') || {}).content || "";
        if (og && !/xbox-logo|default/i.test(og)) return og;
        let best = "", area = 0;
        for (const img of document.images) {
            if (!/store-images\.s-microsoft\.com/.test(img.src)) continue;
            const a = (img.naturalWidth || img.width) * (img.naturalHeight || img.height);
            if (a > area) { area = a; best = img.src; }
        }
        return best || og;
    };
    const sendState = () => {
        if (!ws || ws.readyState !== 1) return;
        ws.send(JSON.stringify({state: {url: location.host + location.pathname, title: document.title || "", capture: captureState,
            focus: document.hasFocus(), visible: document.visibilityState, padMessages: padMessages, padPolls: padPolls,
            direct, soundFrames, image: gameImage()}}));
    };
    let lastPlace = "";
    setInterval(() => { const p = location.host + location.pathname + "|" + document.title + "|" + (/\/play\/launch\//.test(location.pathname) ? gameImage() : ""); if (p !== lastPlace) { lastPlace = p; sendState(); } }, 2000);
    // The page's Content-Security-Policy (xbox.com's allows no local connection) is taken off by the extension's
    // rules.json; a page loaded before the browser applied the rules still has it: loaded once more
    document.addEventListener("securitypolicyviolation", (e) => {
        if (!String(e.blockedURI || "").startsWith("ws://127.0.0.1")) return;
        let n = 0;
        // (counted per start: the browser keeps sessionStorage between starts, and an old, used-up count stopped every
        // later start at the blocked page)
        const key = "veyamux.cspReload." + cfg.token;
        try {
            for (let i = sessionStorage.length - 1; i >= 0; --i) { const k = sessionStorage.key(i); if (k && k.startsWith("veyamux.cspReload") && k !== key) sessionStorage.removeItem(k); }
            n = Number(sessionStorage.getItem(key) || 0); sessionStorage.setItem(key, String(n + 1));
        } catch (x) {}
        report("the page's security policy blocked the bridge (reload " + (n + 1) + ")");
        if (n < 3) setTimeout(() => location.reload(), 500 * (n + 1));
    });
    const pendingEvents = [];
    const clean = (t) => String(t).replace(/https?:\/\/[^\s"')]+/g, (u) => u.split("?")[0]).replace(/[A-Za-z0-9+/_=-]{40,}/g, "(hidden)").slice(0, 300);
    let reports = 0;
    const report = (text) => {
        if (++reports > 200) return;   // (a page in a loop of errors)
        const m = JSON.stringify({event: clean(text)});
        if (ws && ws.readyState === 1) ws.send(m);
        else {
            if (pendingEvents.length < 50) pendingEvents.push(m);
            console.info("veyamux: " + clean(text));   // (VeyAmux reads these from the browser's own log while the bridge is not connected)
        }
    };
    console.info("veyamux: bridge on " + location.host + location.pathname + (cfg.signin ? " (sign-in window)" : ""));
    // the page's own errors (xCloud says there why a stream ends)
    for (const level of ["error", "warn"]) {
        const orig = console[level];
        console[level] = function (...a) {
            try { report("console." + level + ": " + a.map((x) => x instanceof Error ? x.name + ": " + x.message : typeof x === "object" ? JSON.stringify(x) : String(x)).join(" ")); } catch (e) {}
            return orig.apply(this, a);
        };
    }
    window.addEventListener("error", (e) => report("page error: " + (e.message || "")));
    window.addEventListener("unhandledrejection", (e) => report("unhandled: " + (e.reason && (e.reason.message || e.reason) || "")));
    let failedConnects = 0;
    const connect = () => {
        ws = new WebSocket("ws://127.0.0.1:" + cfg.port + "/" + cfg.token);
        ws.binaryType = "arraybuffer";
        ws.onopen = () => { sendState(); while (pendingEvents.length) ws.send(pendingEvents.shift()); };
        ws.onmessage = (e) => { if (!cfg.signin && typeof e.data === "string") onMessage(e.data); };   // (the sign-in window has no controller)
        let opened = false;
        ws.addEventListener("open", () => { opened = true; });
        ws.onclose = (e) => {
            if (!opened && ++failedConnects <= 3) console.info("veyamux: could not connect to VeyAmux (code " + e.code + ")");
            ws = null;
            setTimeout(connect, 1000);
        };
    };
    connect();
    const open = () => ws && ws.readyState === 1;

    // The visible sign-in window: no capture, no gamepad; it only tells VeyAmux when the account is signed in to
    // Xbox Cloud (the cloud token is in the page's storage; never sent), and VeyAmux then closes it and starts the game
    // view itself
    const signedIn = () => {
            if (!/\/play/.test(location.pathname)) return false;
            try {
                const u = JSON.parse(localStorage.getItem("xboxcom_xbl_user_info") || "null");
                if (u && u.tokens && u.tokens["http://gssv.xboxlive.com/"]) return true;
            } catch (e) {}
            try { for (let i = 0; i < localStorage.length; ++i) if (String(localStorage.key(i)).startsWith("Auth.User.")) return true; } catch (e) {}
            return false;
    };
    if (cfg.signin) {
        setInterval(() => { if (open() && signedIn()) ws.send(JSON.stringify({signedIn: true})); }, 1500);
        return;
    }
    // Playing: a Microsoft sign-in page, or xbox.com/play still without the account after 10 s, means the sign-in is
    // needed: VeyAmux then opens the sign-in window (and comes back here by itself)
    {
        const t0 = Date.now();
        let asked = false;
        const check = () => {
            if (asked || !open()) return;
            const login = /^(login\.|account\.)/.test(location.host) || /\/auth\//.test(location.pathname);
            if (login || (/\/play/.test(location.pathname) && Date.now() - t0 > 10000 && !signedIn())) {
                asked = true;
                ws.send(JSON.stringify({needSignIn: true}));
            }
        };
        setInterval(check, 1000);
    }
    const busy = () => !open() || ws.bufferedAmount > 16 * 1024 * 1024;   // VeyAmux is behind: drop, never queue

    // ---- the virtual gamepad (standard mapping), fed by VeyAmux
    const buttons = Array.from({length: 17}, () => ({pressed: false, touched: false, value: 0}));
    const pad = {
        id: "Xbox Wireless Controller (STANDARD GAMEPAD Vendor: 045e Product: 0b13)", index: 0, connected: true, mapping: "standard",
        timestamp: performance.now(), axes: [0, 0, 0, 0], buttons,
        vibrationActuator: {
            type: "dual-rumble", effects: ["dual-rumble", "trigger-rumble"],
            playEffect(type, p) {
                p = p || {};
                if (open()) ws.send(JSON.stringify({rumble: [p.strongMagnitude || 0, p.weakMagnitude || 0, p.duration || 0]}));
                if (p.duration) setTimeout(() => open() && ws.send(JSON.stringify({rumble: [0, 0, 0]})), p.duration);
                return Promise.resolve("complete");
            },
            reset() { if (open()) ws.send(JSON.stringify({rumble: [0, 0, 0]})); return Promise.resolve("complete"); },
        },
        hapticActuators: [],
    };
    const pads = [pad, null, null, null];
    try { Object.defineProperty(Navigator.prototype, "getGamepads", {value: function () { ++padPolls; return pads; }, configurable: true}); } catch (e) {}
    setInterval(() => { if (padMessages || padPolls) sendState(); }, 30000);
    // PlayStation bits from VeyAmux (RemotePlay.h's Button) -> standard mapping indices
    const MAP = [[0, 0], [1, 1], [2, 2], [3, 3], [8, 4], [9, 5], [13, 8], [12, 9], [10, 10], [11, 11], [6, 12], [7, 13], [4, 14], [5, 15], [15, 16]];
    let announced = false;
    // Xbox Cloud's stream menu button (top left in a game) is hidden while closed; the controller's Xbox / PS button
    // (a short press; held, it opens VeyAmux's menu) opens and closes it instead of reaching the game
    const GRIP = "#StreamHud button[class^=GripHandle-module__container]";
    const hideGrip = () => {
        const st = document.createElement("style");
        st.textContent = GRIP + "[aria-expanded=false]{opacity:0 !important}";
        (document.head || document.documentElement).appendChild(st);
    };
    if (document.readyState === "loading") document.addEventListener("DOMContentLoaded", hideGrip, {once: true}); else hideGrip();
    let homeHeld = false, homeToMenu = false;
    const onMessage = (text) => {
        let m;
        try { m = JSON.parse(text); } catch (e) { return; }
        if (!m.pad) return;
        ++padMessages;
        const [bits, lx, ly, rx, ry, lt, rt] = m.pad;
        for (const [bit, i] of MAP) { const on = (bits >>> bit) & 1; buttons[i].pressed = buttons[i].touched = !!on; buttons[i].value = on; }
        const home = !!((bits >>> 15) & 1);
        if (home && !homeHeld) {
            const grip = document.querySelector(GRIP);
            homeToMenu = !!grip;
            if (grip) { grip.click(); report("the Xbox / PS button: the stream menu"); }
        }
        homeHeld = home;
        if (homeToMenu) { buttons[16].pressed = buttons[16].touched = false; buttons[16].value = 0; }   // (not to the game)
        if (!home) homeToMenu = false;
        buttons[6].value = lt; buttons[6].pressed = buttons[6].touched = lt > 0.1;
        buttons[7].value = rt; buttons[7].pressed = buttons[7].touched = rt > 0.1;
        pad.axes[0] = lx; pad.axes[1] = ly; pad.axes[2] = rx; pad.axes[3] = ry;
        pad.timestamp = performance.now();
        if (!announced) announce();
        sendDirect();
    };
    const announce = () => {
        announced = true;
        const ev = new Event("gamepadconnected");
        ev.gamepad = pad;
        window.dispatchEvent(ev);
    };
    // (the page learns of the controller at once, not at its first button)
    window.addEventListener("load", () => setTimeout(() => { if (!announced) announce(); }, 1500), {once: true});

    // In a game: straight into xCloud's input channel (exposed by Better xCloud, as its own mouse-and-keyboard
    // controller does), xCloud's own polling of the controller off. Before a game (the menus) the page polls the
    // virtual gamepad above.
    const sendDirect = () => {
        const bx = window.BX_EXPOSED, ch = bx && bx.inputChannel;
        if (!ch || typeof ch.sendGamepadInput !== "function") { if (direct && bx) bx.disableGamepadPolling = false; direct = false; return; }
        const b = (i) => buttons[i].value;
        const state = {GamepadIndex: 0, A: b(0), B: b(1), X: b(2), Y: b(3), LeftShoulder: b(4), RightShoulder: b(5),
            LeftTrigger: b(6), RightTrigger: b(7), View: b(8), Menu: b(9), LeftThumb: b(10), RightThumb: b(11),
            DPadUp: b(12), DPadDown: b(13), DPadLeft: b(14), DPadRight: b(15), Nexus: b(16),
            LeftThumbXAxis: pad.axes[0], LeftThumbYAxis: -pad.axes[1], RightThumbXAxis: pad.axes[2], RightThumbYAxis: -pad.axes[3],
            PhysicalPhysicality: 0, VirtualPhysicality: 0, Dirty: true, Virtual: false};
        try {
            ch.sendGamepadInput(performance.now(), [state]);
            if (!direct) { direct = true; bx.disableGamepadPolling = true; sendState(); }
        } catch (e) {
            if (direct) { direct = false; bx.disableGamepadPolling = false; sendState(); }
        }
    };

    // ---- the picture: this tab, as VeyAmux will show it. The (headless, app-mode) window is sized so that the page
    // itself is exactly the size asked for (the window's frame differs between Chromium versions)
    const fit = () => {
        const W = cfg.width || 1920, H = cfg.height || 1080;
        if (window.innerWidth !== W || window.innerHeight !== H) try { window.resizeBy(W - window.innerWidth, H - window.innerHeight); } catch (e) {}
    };
    const fitLater = () => { if (window.innerWidth > 0) fit(); };
    window.addEventListener("load", fitLater, {once: true});
    window.addEventListener("resize", () => setTimeout(fitLater, 200));
    const header = (type, a, b, c, d) => { const h = new DataView(new ArrayBuffer(12)); h.setUint8(0, type); h.setUint8(1, a); h.setUint32(4, b, true); h.setUint32(8, c, true); return h.buffer; };
    const capture = async () => {
        let stream;
        try {
            stream = await navigator.mediaDevices.getDisplayMedia({
                video: {frameRate: 60, width: cfg.width || 1920, height: cfg.height || 1080},
                audio: false, preferCurrentTab: true, selfBrowserSurface: "include", surfaceSwitching: "exclude",
            });
        } catch (e) {
            const s = "failed: " + ((e && e.name) || "error") + " " + ((e && e.message) || "");
            if (s !== captureState) { captureState = s; sendState(); }
            setTimeout(capture, 2000);
            return;
        }
        captureState = "running";
        sendState();
        const track = stream.getVideoTracks()[0];
        const reader = new MediaStreamTrackProcessor({track}).readable.getReader();
        let buf = new Uint8Array(0);
        for (;;) {
            const {value: f, done} = await reader.read();
            if (done) break;
            if (busy()) { f.close(); continue; }
            try {
                const r = f.visibleRect, w = r.width & ~1, h = r.height & ~1, cw = w / 2, ch = h / 2;
                const size = 12 + w * h + 2 * cw * ch;
                if (buf.length !== size) buf = new Uint8Array(size);
                buf.set(new Uint8Array(header(1, 1, w, h)), 0);
                // always I420: the browser converts what it has
                await f.copyTo(buf.subarray(12), {rect: {x: r.x, y: r.y, width: w, height: h}, format: "I420",
                    layout: [{offset: 0, stride: w}, {offset: w * h, stride: cw}, {offset: w * h + cw * ch, stride: cw}]});
                ws.send(buf);
            } catch (e) {
                // copyTo with a format conversion not supported: the frame's own layout (I420 / NV12)
                try {
                    const r = f.visibleRect, w = r.width & ~1, h = r.height & ~1;
                    if (f.format === "I420" || f.format === "NV12") {
                        const cw = w / 2, ch = h / 2, out = new Uint8Array(12 + w * h + 2 * cw * ch);
                        out.set(new Uint8Array(header(1, f.format === "NV12" ? 2 : 1, w, h)), 0);
                        const layout = f.format === "NV12" ? [{offset: 0, stride: w}, {offset: w * h, stride: w}]
                                                           : [{offset: 0, stride: w}, {offset: w * h, stride: cw}, {offset: w * h + cw * ch, stride: cw}];
                        await f.copyTo(out.subarray(12), {rect: {x: r.x, y: r.y, width: w, height: h}, layout});
                        ws.send(out);
                    }
                } catch (e2) {}
            }
            f.close();
        }
        captureState = "ended";
        sendState();
        setTimeout(capture, 1000);
    };

    // ---- the game's sound: the WebRTC audio track the page plays (the browser itself is muted)
    const tapped = new WeakSet();
    const tapAudio = async (track) => {
        if (tapped.has(track)) return;
        tapped.add(track);
        const reader = new MediaStreamTrackProcessor({track}).readable.getReader();
        for (;;) {
            const {value: a, done} = await reader.read();
            if (done) break;
            try {
                if (a.sampleRate !== 48000 && !soundRateTold) { soundRateTold = true; report("sound at " + a.sampleRate + " Hz: not sent (48000 expected)"); }
                if (open() && a.sampleRate === 48000) {
                    const n = a.numberOfFrames, ch = Math.min(2, a.numberOfChannels);
                    const planes = [];
                    for (let c = 0; c < ch; ++c) { const p = new Float32Array(n); a.copyTo(p, {planeIndex: c, format: "f32-planar"}); planes.push(p); }
                    const out = new Int16Array(6 + n * ch);   // 12-byte header, then interleaved samples
                    new Uint8Array(out.buffer).set(new Uint8Array(header(2, ch, 48000, n)), 0);
                    for (let i = 0; i < n; ++i)
                        for (let c = 0; c < ch; ++c) out[6 + i * ch + c] = Math.max(-32768, Math.min(32767, Math.round(planes[c][i] * 32767)));
                    ws.send(out.buffer);
                    ++soundFrames;
                    if (soundFrames === 1 || soundFrames === 500) {
                        let peak = 0;
                        for (const p of planes) for (const v of p) peak = Math.max(peak, Math.abs(v));
                        report("sound: " + a.sampleRate + " Hz, " + a.numberOfChannels + " channels, " + a.format + ", block " + soundFrames + " peak " + peak.toFixed(3));
                    }
                }
            } catch (e) {}
            a.close();
        }
    };
    // Each connection is watched from its first setRemoteDescription (the page's own RTCPeerConnection stays the
    // browser's: no wrapper the page could notice): its sound is tapped, and its states go to VeyAmux's log
    const NativePC = window.RTCPeerConnection;
    if (NativePC) {
        const add = NativePC.prototype.addEventListener;
        const srd = NativePC.prototype.setRemoteDescription;
        const watched = new WeakSet();
        let pcs = 0;
        const watch = (pc) => {
            if (watched.has(pc)) return;
            watched.add(pc);
            const n = ++pcs;
            add.call(pc, "track", (e) => {
                report("connection " + n + ": " + (e.track ? e.track.kind : "?") + " track");
                if (e.track && e.track.kind === "audio") tapAudio(e.track);
            });
            add.call(pc, "connectionstatechange", () => report("connection " + n + ": " + pc.connectionState));
            add.call(pc, "iceconnectionstatechange", () => report("connection " + n + ": ICE " + pc.iceConnectionState));
            // the tracks that came before the watch
            try { for (const r of pc.getReceivers()) if (r.track && r.track.kind === "audio") tapAudio(r.track); } catch (e) {}
        };
        NativePC.prototype.setRemoteDescription = function (...args) { try { watch(this); } catch (e) {} return srd.apply(this, args); };
    }

    if (document.readyState === "loading") document.addEventListener("DOMContentLoaded", capture, {once: true});
    else capture();
})();
