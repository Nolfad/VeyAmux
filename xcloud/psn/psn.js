// VeyAmux: the PlayStation Network sign-in ends on remoteplay.dl.playstation.net/remoteplay/redirect?code=...; this
// hands that address to VeyAmux over its local WebSocket (port and token from config.js, written per sign-in), which
// asks PSN for the account ID with it and closes the window. The address is sent only to 127.0.0.1, never logged.
(() => {
    "use strict";
    const cfg = window.__veyamux;
    try { delete window.__veyamux; } catch (e) {}
    if (!cfg || !cfg.psn) return;
    // (VeyAmux reads these from the browser's log: where the sign-in is, never its codes)
    console.info("veyamux: on " + location.host + location.pathname);
    if (!/[?&]code=/.test(location.search)) return;
    // the page's Content-Security-Policy is taken off by rules.json; a page loaded before the browser applied the
    // rules still has it: loaded once more (counted per sign-in)
    document.addEventListener("securitypolicyviolation", (e) => {
        if (!String(e.blockedURI || "").startsWith("ws://127.0.0.1")) return;
        const key = "veyamux.psnReload." + cfg.token;
        let n = 0;
        try { n = Number(sessionStorage.getItem(key) || 0); sessionStorage.setItem(key, String(n + 1)); } catch (x) {}
        if (n < 3) setTimeout(() => location.reload(), 500 * (n + 1));
    });
    let tries = 0;
    const send = () => {
        const ws = new WebSocket("ws://127.0.0.1:" + cfg.port + "/" + cfg.token);
        ws.onopen = () => {
            ws.send(JSON.stringify({psnRedirect: location.href}));
        };
        ws.onerror = () => { if (++tries < 20) setTimeout(send, 1000); };
    };
    send();
})();
