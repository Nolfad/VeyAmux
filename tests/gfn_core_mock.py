#!/usr/bin/env python3
# A pretend OpenNOW core (protocol 6, newline-delimited JSON on stdin/stdout) for testing VeyAmux's GeForce NOW flow
# without NVIDIA: a signed-in account, one game, inspect, a free-tier session that asks for one ad, the ad reports
# (logged to stderr), the queue, then a ready seat and streamer.prepare. Used with VEYAMUX_OPENNOW_DIR pointing at a
# folder with this file as "opennow-core" and VEYAMUX_TEST_GFN_NO_STREAMER=1.   env GFN_MOCK_AD_URL: the ad's video
import json, os, sys, time
AD = os.environ.get("GFN_MOCK_AD_URL", "https://127.0.0.1:8443/ad.mp4")
# GFN_MOCK_RUNNING: "same" / "other" - a session already running on the account (the game asked for / another one)
RUNNING = os.environ.get("GFN_MOCK_RUNNING", "")
# GFN_MOCK_RESEAT=1: after two polls the seat gets a new id (a session.changed event); the old id is "not owned"
RESEAT = os.environ.get("GFN_MOCK_RESEAT") == "1"
state = {"sid": "mock-session", "polls": 0, "adDone": not os.environ.get("GFN_MOCK_AD", "1") == "1", "running": RUNNING, "claimed": False}
def session():
    s = {"sessionId": state["sid"], "streamingBaseUrl": "https://example.invalid/", "status": 1, "queuePosition": 3}
    if not state["adDone"]:
        s["adState"] = {"isAdsRequired": True, "sessionAdsRequired": True, "isQueuePaused": True,
                        "sessionAds": [{"adId": "ad-1", "adMediaFiles": [{"mediaFileUrl": AD}], "title": "Test ad"}]}
    elif state["polls"] >= 2:
        s["status"] = 2
        s["queuePosition"] = 0
    return s
def reply(i, result):
    sys.stdout.write(json.dumps({"type": "response", "id": i, "ok": True, "result": result}) + "\n"); sys.stdout.flush()
for line in sys.stdin:
    m = json.loads(line)
    if m.get("type") == "ack":
        state["acked"] = True
        print("mock-core: ack", m.get("id"), file=sys.stderr, flush=True)
        continue
    i, meth, p = m["id"], m["method"], m.get("params", {})
    if meth == "core.hello": reply(i, {"protocolVersion": 6})
    elif meth == "auth.session.get": reply(i, {"session": {"user": {"displayName": "Mock User"}}})
    elif meth == "catalog.library.list":
        reply(i, {"games": [{"id": "app-1", "title": "Mock Game", "selectedVariantIndex": 0, "variants": [{"id": "var-1", "store": "Steam", "inLibrary": True}]}]})
    elif meth == "catalog.launch.inspect": reply(i, {"decision": {"status": "ready"}, "scope": {"generation": 1}})
    elif meth == "session.active.get":
        # GFN_MOCK_RUNNING=active: the core's own active session is another game
        reply(i, {"session": {"sessionId": "core-active", "streamingBaseUrl": "https://example.invalid/", "status": 3, "appId": "999"}}
              if state["running"] == "active" else {"session": None})
    elif meth == "session.remote.list":
        r = state["running"] if state["running"] in ("same", "other") else ""
        reply(i, {"sessions": [{"sessionId": "old-session", "streamingBaseUrl": "https://example.invalid/", "status": 3,
                                "appId": "var-1" if r == "same" else "999"}] if r else []})
    elif meth == "session.claim":
        print("mock-core: claim", p.get("sessionId"), file=sys.stderr, flush=True)
        state["adDone"] = True; state["claimed"] = True
        reply(i, {"session": dict(session(), status=6, sessionId=p.get("sessionId"))})
    elif meth == "session.create":
        print("mock-core: create", file=sys.stderr, flush=True)
        if state["running"] in ("same", "other"):
            sys.stdout.write(json.dumps({"type": "response", "id": i, "ok": False, "error": {"code": "session_conflict",
                "message": "Session creation failed (429 Too Many Requests): REQUEST_LIMIT_EXCEEDED_STATUS"}}) + "\n"); sys.stdout.flush()
        else:
            reply(i, {"session": session()})
    elif meth == "session.poll" and not state.get("acked") and not state.get("claimed"):
        # like the real core: a fresh session that was never acknowledged is deleted
        sys.stdout.write(json.dumps({"type": "response", "id": i, "ok": False, "error": {"code": "session_owner_mismatch",
            "message": "This session is not owned by the current account and provider. Refresh active sessions."}}) + "\n"); sys.stdout.flush()
    elif meth == "session.poll":
        if RESEAT and p.get("sessionId") != state["sid"]:
            sys.stdout.write(json.dumps({"type": "response", "id": i, "ok": False, "error": {"code": "session_owner_mismatch",
                "message": "This session is not owned by the current account and provider. Refresh active sessions."}}) + "\n"); sys.stdout.flush()
            continue
        if state["adDone"]: state["polls"] += 1
        if RESEAT and state["polls"] == 1 and state["sid"] == "mock-session":
            state["sid"] = "reseated-session"; state["polls"] = 0
            print("mock-core: reseat -> reseated-session", file=sys.stderr, flush=True)
            sys.stdout.write(json.dumps({"type": "event", "name": "session.changed", "payload": {"session": session()}}) + "\n"); sys.stdout.flush()
        reply(i, {"session": session()})
    elif meth == "session.ad.report":
        print("mock-core: ad", p.get("action"), p.get("adId"), "watched", p.get("watchedTimeInMs"), file=sys.stderr, flush=True)
        if p.get("action") == "finish": state["adDone"] = True
        reply(i, {"session": session()})
    elif meth == "streamer.prepare":
        print("mock-core: streamer.prepare", file=sys.stderr, flush=True)
        reply(i, {"context": {"settings": {"width": 1280, "height": 720, "fps": 60}}, "session": session()})
    elif meth == "session.stop":
        print("mock-core: session.stop", p.get("sessionId"), file=sys.stderr, flush=True)
        if p.get("sessionId") in ("old-session", "core-active"): state["running"] = ""
        reply(i, {})
    else: reply(i, {})
