// VeyAmux for Linux: a streaming service's page (Netflix, Prime Video, Disney+, HBO Max) in VeyAmux's browser.
// The tab's own picture and sound go to VeyAmux over the local WebSocket (the same frames as Xbox Cloud's bridge:
// type 1 picture I420 / NV12, type 2 sound s16 interleaved 48 kHz), so VeyAmux can upscale and process them. Input
// comes from VeyAmux as trusted browser input (the DevTools pipe), not through here.
// config.js (written by VeyAmux at every start) holds the port and the one-time token.
(() => {
    "use strict";
    const cfg = window.__veyamux;
    if (!cfg || !cfg.port || window.top !== window) return;
    let ws = null, captureState = "starting", lastVideo = "";
    const open = () => ws && ws.readyState === WebSocket.OPEN;
    const report = (msg) => { try { console.info("veyamux: " + msg); if (open()) ws.send(JSON.stringify({event: msg})); } catch (e) {} };
    const sendState = () => { if (open()) ws.send(JSON.stringify({state: location.host + location.pathname, capture: captureState, video: lastVideo})); };
    const connect = () => {
        ws = new WebSocket("ws://127.0.0.1:" + cfg.port + "/" + cfg.token);
        ws.binaryType = "arraybuffer";
        ws.onopen = () => sendState();
        ws.onclose = () => setTimeout(connect, 1000);
        ws.onerror = () => {};
    };
    connect();

    // the decoded film itself: its size says what the service really sends (Widevine on Linux: often 720p)
    setInterval(() => {
        const v = [...document.querySelectorAll("video")].sort((a, b) => b.videoWidth * b.videoHeight - a.videoWidth * a.videoHeight)[0];
        const s = v && v.videoWidth ? v.videoWidth + "x" + v.videoHeight + (v.paused ? " paused" : " playing") + (v.mediaKeys ? " (protected)" : "") : "";
        if (s !== lastVideo) { lastVideo = s; report(s ? "video " + s : "no video"); sendState(); }
    }, 2000);
    // protected playback needs the CDM: say when the page could not get one
    const rmksa = navigator.requestMediaKeySystemAccess && navigator.requestMediaKeySystemAccess.bind(navigator);
    if (rmksa) navigator.requestMediaKeySystemAccess = (ks, conf) => rmksa(ks, conf).then(
        (a) => { report("DRM: " + ks + " available"); return a; },
        (e) => { report("DRM: " + ks + " refused (" + ((e && e.name) || "error") + ")"); throw e; });

    // the page fills exactly the size VeyAmux shows
    const fit = () => {
        const W = cfg.width || 1920, H = cfg.height || 1080;
        if (window.innerWidth !== W || window.innerHeight !== H) try { window.resizeBy(W - window.innerWidth, H - window.innerHeight); } catch (e) {}
    };
    window.addEventListener("load", () => { if (window.innerWidth > 0) fit(); }, {once: true});

    const header = (type, a, b, c, d) => { const h = new DataView(new ArrayBuffer(12)); h.setUint8(0, type); h.setUint8(1, a); h.setUint32(4, b, true); h.setUint32(8, c, true); return h.buffer; };
    const busy = () => !open() || ws.bufferedAmount > 8 * 1024 * 1024;
    const sendAudio = async (track) => {
        const reader = new MediaStreamTrackProcessor({track}).readable.getReader();
        let told = false;
        for (;;) {
            const {value: a, done} = await reader.read();
            if (done) break;
            try {
                if (a.sampleRate !== 48000 && !told) { told = true; report("sound at " + a.sampleRate + " Hz: not sent (48000 expected)"); }
                if (open() && a.sampleRate === 48000) {
                    const n = a.numberOfFrames, ch = Math.min(2, a.numberOfChannels);
                    const planes = [];
                    for (let c = 0; c < ch; ++c) { const p = new Float32Array(n); a.copyTo(p, {planeIndex: c, format: "f32-planar"}); planes.push(p); }
                    const out = new Int16Array(6 + n * ch);
                    new Uint8Array(out.buffer).set(new Uint8Array(header(2, ch, 48000, n)), 0);
                    for (let i = 0; i < n; ++i)
                        for (let c = 0; c < ch; ++c) out[6 + i * ch + c] = Math.max(-32768, Math.min(32767, Math.round(planes[c][i] * 32767)));
                    ws.send(out.buffer);
                }
            } catch (e) {}
            a.close();
        }
    };
    const capture = async () => {
        let stream;
        try {
            stream = await navigator.mediaDevices.getDisplayMedia({
                video: {frameRate: 60, width: cfg.width || 1920, height: cfg.height || 1080},
                audio: {suppressLocalAudioPlayback: true}, preferCurrentTab: true, selfBrowserSurface: "include",
                surfaceSwitching: "exclude", systemAudio: "exclude",
            });
        } catch (e) {
            const s = "failed: " + ((e && e.name) || "error") + " " + ((e && e.message) || "");
            if (s !== captureState) { captureState = s; report("capture " + s); sendState(); }
            setTimeout(capture, 2000);
            return;
        }
        captureState = "running";
        report("capture running (" + stream.getAudioTracks().length + " sound track)");
        sendState();
        for (const t of stream.getAudioTracks()) sendAudio(t);
        const reader = new MediaStreamTrackProcessor({track: stream.getVideoTracks()[0]}).readable.getReader();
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
                await f.copyTo(buf.subarray(12), {rect: {x: r.x, y: r.y, width: w, height: h}, format: "I420",
                    layout: [{offset: 0, stride: w}, {offset: w * h, stride: cw}, {offset: w * h + cw * ch, stride: cw}]});
                ws.send(buf);
            } catch (e) {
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
    if (document.readyState === "loading") document.addEventListener("DOMContentLoaded", capture, {once: true});
    else capture();
})();
