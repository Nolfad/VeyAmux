#!/usr/bin/env python3
# A pretend Sunshine host for testing VeyAmux's Moonlight client (src/Moonlight.cpp) without a PC: serverinfo, the
# whole pairing (the host's side of the same cryptography), the app list, launch and cancel. The stream itself is not
# served, so a launched stream ends with "could not connect" - everything before it is checked.
#   moonlight_mock.py <pin> [http port] [https port]
import http.server, ssl, socketserver, sys, threading, os, tempfile, datetime, urllib.parse, secrets, hashlib
from cryptography import x509
from cryptography.x509.oid import NameOID
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import rsa, padding
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes

PIN = sys.argv[1]
HTTP, HTTPS = (int(sys.argv[2]) if len(sys.argv) > 2 else 47989), (int(sys.argv[3]) if len(sys.argv) > 3 else 47984)

key = rsa.generate_private_key(public_exponent=65537, key_size=2048)
name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, "Sunshine Gamestream Host")])
now = datetime.datetime.now(datetime.timezone.utc)
cert = (x509.CertificateBuilder().subject_name(name).issuer_name(name).public_key(key.public_key())
        .serial_number(1).not_valid_before(now).not_valid_after(now + datetime.timedelta(days=3650)).sign(key, hashes.SHA256()))
cert_pem = cert.public_bytes(serialization.Encoding.PEM)
tmp = tempfile.mkdtemp()
open(os.path.join(tmp, "c.pem"), "wb").write(cert_pem)
open(os.path.join(tmp, "k.pem"), "wb").write(key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8, serialization.NoEncryption()))

state = {"paired": None, "current": 0}

def aes(data, k, enc):
    c = Cipher(algorithms.AES(k), modes.ECB())
    o = c.encryptor() if enc else c.decryptor()
    return o.update(data) + o.finalize()

def xml(body, code=200):
    return f'<?xml version="1.0" encoding="utf-8"?><root status_code="{code}">{body}</root>'.encode()

class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def send(self, b):
        self.send_response(200); self.send_header("Content-Type", "application/xml"); self.send_header("Content-Length", str(len(b)))
        self.end_headers(); self.wfile.write(b)
    def client_ok(self):
        if not self.https: return False
        der = self.connection.getpeercert(binary_form=True)
        return der is not None and state["paired"] is not None and der == state["paired"]
    def do_GET(self):
        u = urllib.parse.urlparse(self.path); a = {k: v[0] for k, v in urllib.parse.parse_qs(u.query).items()}
        if "uniqueid" not in a: return self.send(xml("", 400))
        p = u.path
        if p == "/serverinfo":
            paired = "1" if self.client_ok() else "0"
            return self.send(xml(f"<hostname>MockPC</hostname><appversion>7.1.431.-1</appversion><GfeVersion>3.23.0.74</GfeVersion>"
                                 f"<uniqueid>MOCK0123456789AB</uniqueid><HttpsPort>{HTTPS}</HttpsPort><ExternalPort>{HTTP}</ExternalPort>"
                                 f"<ServerCodecModeSupport>259</ServerCodecModeSupport><PairStatus>{paired}</PairStatus>"
                                 f"<currentgame>{state['current']}</currentgame><state>SUNSHINE_SERVER_FREE</state>"))
        if p == "/pair":
            if a.get("phrase") == "getservercert":
                state["key"] = hashlib.sha256(bytes.fromhex(a["salt"]) + PIN.encode()).digest()[:16]
                state["client"] = x509.load_pem_x509_certificate(bytes.fromhex(a["clientcert"]))
                return self.send(xml(f"<paired>1</paired><plaincert>{cert_pem.hex()}</plaincert>"))
            if "clientchallenge" in a:
                ch = aes(bytes.fromhex(a["clientchallenge"]), state["key"], False)
                state["secret"], state["schallenge"] = secrets.token_bytes(16), secrets.token_bytes(16)
                resp = hashlib.sha256(ch + cert.signature + state["secret"]).digest() + state["schallenge"]
                return self.send(xml(f"<paired>1</paired><challengeresponse>{aes(resp, state['key'], True).hex()}</challengeresponse>"))
            if "serverchallengeresp" in a:
                state["chash"] = aes(bytes.fromhex(a["serverchallengeresp"]), state["key"], False)[:32]
                sig = key.sign(state["secret"], padding.PKCS1v15(), hashes.SHA256())
                return self.send(xml(f"<paired>1</paired><pairingsecret>{(state['secret'] + sig).hex()}</pairingsecret>"))
            if "clientpairingsecret" in a:
                d = bytes.fromhex(a["clientpairingsecret"]); cs, sig = d[:16], d[16:]
                ok = True
                try: state["client"].public_key().verify(sig, cs, padding.PKCS1v15(), hashes.SHA256())
                except Exception: ok = False
                ok = ok and hashlib.sha256(state["schallenge"] + state["client"].signature + cs).digest() == state["chash"]
                if ok:
                    state["paired"] = state["client"].public_bytes(serialization.Encoding.DER)
                    # the self-signed client certificate is its own CA: trusted for the HTTPS requests from now on
                    state["ctx"].load_verify_locations(cadata=state["client"].public_bytes(serialization.Encoding.PEM).decode())
                print("mock: pairing", "ok" if ok else "FAILED", flush=True)
                return self.send(xml(f"<paired>{1 if ok else 0}</paired>"))
            if a.get("phrase") == "pairchallenge":
                return self.send(xml(f"<paired>{1 if self.client_ok() else 0}</paired>"))
            return self.send(xml("<paired>0</paired>"))
        if p == "/unpair":
            return self.send(xml(""))
        if not self.client_ok():
            return self.send(xml("", 401))
        if p == "/applist":
            return self.send(xml("<App><IsHdrSupported>1</IsHdrSupported><AppTitle>Desktop</AppTitle><ID>1</ID></App>"
                                 "<App><IsHdrSupported>0</IsHdrSupported><AppTitle>Steam Big Picture</AppTitle><ID>2</ID></App>"))
        if p in ("/launch", "/resume"):
            print("mock:", p[1:], "app", a.get("appid"), "mode", a.get("mode"), "rikey", len(a.get("rikey", "")) // 2, "bytes", flush=True)
            state["current"] = int(a.get("appid", "0"))
            return self.send(xml("<gamesession>1</gamesession><sessionUrl0>rtsp://127.0.0.1:48010</sessionUrl0>"))
        if p == "/cancel":
            state["current"] = 0
            return self.send(xml("<cancel>1</cancel>"))
        self.send(xml("", 404))

class S(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True

def serve(port, https):
    srv = S(("127.0.0.1", port), type("Hh" if https else "Hp", (H,), {"https": https}))
    if https:
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.load_cert_chain(os.path.join(tmp, "c.pem"), os.path.join(tmp, "k.pem"))
        ctx.verify_mode = ssl.CERT_OPTIONAL   # a client certificate is checked once it is paired (below)
        state["ctx"] = ctx
        srv.socket = ctx.wrap_socket(srv.socket, server_side=True)
    srv.serve_forever()

threading.Thread(target=serve, args=(HTTP, False), daemon=True).start()
print(f"mock: Sunshine on {HTTP}/{HTTPS}, PIN {PIN}", flush=True)
serve(HTTPS, True)
