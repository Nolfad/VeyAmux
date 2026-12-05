#!/bin/bash
# The Xbox Cloud bridge (xcloud/extension/veyamux.js) in headless Chromium against VeyAmux's WebSocket (src/Xcloud.cpp):
# a local page stands in for xbox.com/play (a moving picture, WebRTC sound); veyamux-xcloud-test counts the pictures and
# the sound and drives the virtual gamepad, which the page reports back.   run_xcloud_test.sh <build dir> [chrome]
set -eo pipefail
B=$(cd "${1:-build}" && pwd)
CHROME=${2:-$(command -v chromium || command -v chromium-browser || command -v google-chrome || true)}
[ -x "$CHROME" ] || { echo "no Chromium: skipped"; exit 0; }
R=$(cd "$(dirname "$0")/.." && pwd)
W=$(mktemp -d)
trap 'kill $HS $CH 2>/dev/null; rm -rf "$W"' EXIT
mkdir -p "$W/site/play" "$W/ext"
cat > "$W/site/play/index.html" <<'HTML'
<html><body style="margin:0"><canvas id=c width=1920 height=1080></canvas><script>
let sent=0;window.BX_EXPOSED={inputChannel:{sendGamepadInput(t,list){const g=list[0];if(sent++%20==0)fetch('/direct?a='+g.A+'&ly='+g.LeftThumbYAxis+'&lt='+g.LeftTrigger).catch(()=>{})}}};
const c=document.getElementById('c').getContext('2d');let n=0;
setInterval(()=>{c.fillStyle='hsl('+(n++%360)+',70%,50%)';c.fillRect(0,0,1920,1080);const g=navigator.getGamepads()[0];
 if(n%30==0&&g)fetch('/pad?a='+g.buttons[0].pressed+'&lx='+g.axes[0]+'&lt='+g.buttons[6].value).catch(()=>{})},16);
(async()=>{const ac=new AudioContext();const o=ac.createOscillator();const d=ac.createMediaStreamDestination();o.connect(d);o.start();
const a=new RTCPeerConnection(),b=new RTCPeerConnection();a.onicecandidate=e=>e.candidate&&b.addIceCandidate(e.candidate);b.onicecandidate=e=>e.candidate&&a.addIceCandidate(e.candidate);
b.addEventListener('track',e=>{const el=new Audio();el.srcObject=new MediaStream([e.track]);el.play().catch(()=>{})});
d.stream.getTracks().forEach(t=>a.addTrack(t,d.stream));await a.setLocalDescription();await b.setRemoteDescription(a.localDescription);await b.setLocalDescription();await a.setRemoteDescription(b.localDescription)})();
</script></body></html>
HTML
cp "$R/xcloud/extension/veyamux.js" "$W/ext/"
[ "${XC_NO_RULES:-}" = 1 ] || sed 's,|https://www.xbox.com/,|http://127.0.0.1:8765/,' "$R/xcloud/extension/rules.json" > "$W/ext/rules.json"
python3 -c "import json,sys,os; m=json.load(open(sys.argv[1])); m['content_scripts']=m['content_scripts'][:1]; m['content_scripts'][0]['matches']=['http://127.0.0.1/*']; m['content_scripts'][0]['js']=['config.js','veyamux.js']; m['host_permissions']=['http://127.0.0.1/*']
if os.environ.get('XC_NO_RULES')=='1': m.pop('declarative_net_request',None)
json.dump(m,open(sys.argv[2],'w'))" \
  "$R/xcloud/extension/manifest.json" "$W/ext/manifest.json"
# the page is served with a strict Content-Security-Policy like xbox.com's (connect-src without 127.0.0.1): the
# extension's rules.json must take it off for the bridge to connect
cat > "$W/serve.py" <<'PY'
import http.server, functools, sys
class H(http.server.SimpleHTTPRequestHandler):
    def end_headers(self):
        self.send_header("Content-Security-Policy", "connect-src 'self'")
        super().end_headers()
http.server.ThreadingHTTPServer(("127.0.0.1", 8765), functools.partial(H, directory=sys.argv[1])).serve_forever()
PY
python3 "$W/serve.py" "$W/site" 2>"$W/http.log" & HS=$!
coproc T { "$B/veyamux-xcloud-test" 12 2>"$W/page.log"; }
read -r PORT TOKEN <&"${T[0]}"
echo "window.__veyamux={port:$PORT,token:\"$TOKEN\",width:1920,height:1080};" > "$W/ext/config.js"
SANDBOX=; [ "$(id -u)" = 0 ] && SANDBOX=--no-sandbox
"$CHROME" --headless=new $SANDBOX --user-data-dir="$W/profile" --mute-audio --auto-accept-this-tab-capture --window-size=1920,1080 \
  "--screen-info={0,0 2560x1440}" --load-extension="$W/ext" --disable-features=DisableLoadExtensionCommandLineSwitch,LocalNetworkAccessChecks,LocalNetworkAccessChecksWebSockets,LocalNetworkAccessChecksWebRTC \
  --autoplay-policy=no-user-gesture-required --disable-background-timer-throttling --disable-renderer-backgrounding \
  --app=http://127.0.0.1:8765/play/ 2>/dev/null & CH=$!
RES=$(cat <&"${T[0]}")
cat "$W/page.log" >&2
echo "$RES"
if ! echo "$RES" | grep -q "connected 1"; then
    # Google Chrome (and the CI's Chromium wrapper) ignore --load-extension; ungoogled-chromium does not
    echo "skipped: $("$CHROME" --version 2>/dev/null) did not load the extension"; exit 0
fi
grep -q "a=true&lx=0.5&lt=0.75" "$W/http.log" || { echo "FAIL: the page did not see the virtual gamepad"; exit 1; }
grep -q "direct?a=1&ly=0.25&lt=0.75" "$W/http.log" || { echo "FAIL: nothing went into xCloud's input channel"; exit 1; }
echo "$RES" | grep -q "1920x1080" || { echo "FAIL: wrong picture size"; exit 1; }
echo "$RES" | awk '{ if ($NF < 1000) exit 1 }' || { echo "FAIL: no sound"; exit 1; }
echo "all ok"
