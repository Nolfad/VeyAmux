// VeyAmux for Linux: Moonlight (Sunshine) as a source (see Moonlight.h).
#include "Moonlight.h"
#include "CaptureSource.h"
#include "DualSense.h"
#include "RemotePlay.h"   // the Button bits

extern "C" {
#include <Limelight.h>
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>
#include <libavutil/pixdesc.h>
}
#include <curl/curl.h>
#include <openssl/bio.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rand.h>
#include <openssl/x509.h>
#include <opus/opus_multistream.h>

#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>

namespace veyamux::moonlight {

namespace {

std::mutex g_idM;
Identity g_id;

std::string hex(const unsigned char* d, size_t n) {
    static const char* k = "0123456789abcdef";
    std::string s;
    s.reserve(n * 2);
    for (size_t i = 0; i < n; ++i) { s += k[d[i] >> 4]; s += k[d[i] & 15]; }
    return s;
}
std::string hex(const std::string& b) { return hex(reinterpret_cast<const unsigned char*>(b.data()), b.size()); }
std::string unhex(const std::string& h) {
    auto v = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
    std::string out;
    for (size_t i = 0; i + 1 < h.size(); i += 2) {
        const int a = v(h[i]), b = v(h[i + 1]);
        if (a < 0 || b < 0) return {};
        out += char(a * 16 + b);
    }
    return out;
}
std::string randomBytes(int n) {
    std::string s(size_t(n), '\0');
    RAND_bytes(reinterpret_cast<unsigned char*>(s.data()), n);
    return s;
}
std::string sha256(const std::string& d) {
    unsigned char md[EVP_MAX_MD_SIZE];
    unsigned int n = 0;
    EVP_Digest(d.data(), d.size(), md, &n, EVP_sha256(), nullptr);
    return std::string(reinterpret_cast<char*>(md), n);
}
std::string sha1(const std::string& d) {
    unsigned char md[EVP_MAX_MD_SIZE];
    unsigned int n = 0;
    EVP_Digest(d.data(), d.size(), md, &n, EVP_sha1(), nullptr);
    return std::string(reinterpret_cast<char*>(md), n);
}
std::string aes(const std::string& in, const std::string& key, bool enc) {
    EVP_CIPHER_CTX* c = EVP_CIPHER_CTX_new();
    EVP_CipherInit(c, EVP_aes_128_ecb(), reinterpret_cast<const unsigned char*>(key.data()), nullptr, enc ? 1 : 0);
    EVP_CIPHER_CTX_set_padding(c, 0);
    std::string out(in.size(), '\0');
    int n = 0;
    EVP_CipherUpdate(c, reinterpret_cast<unsigned char*>(out.data()), &n, reinterpret_cast<const unsigned char*>(in.data()), int(in.size()));
    EVP_CIPHER_CTX_free(c);
    return out;
}
X509* readCert(const std::string& pem) {
    BIO* b = BIO_new_mem_buf(pem.data(), int(pem.size()));
    X509* x = PEM_read_bio_X509(b, nullptr, nullptr, nullptr);
    BIO_free(b);
    return x;
}
std::string certSignature(X509* x) {
    const ASN1_BIT_STRING* sig = nullptr;
    X509_get0_signature(&sig, nullptr, x);
    return sig ? std::string(reinterpret_cast<const char*>(ASN1_STRING_get0_data(sig)), size_t(ASN1_STRING_length(sig))) : std::string();
}
std::string pemSignature(const std::string& pem) {
    X509* x = readCert(pem);
    if (!x) return {};
    std::string s = certSignature(x);
    X509_free(x);
    return s;
}
bool verify(const std::string& data, const std::string& sig, const std::string& certPem) {
    X509* x = readCert(certPem);
    if (!x) return false;
    EVP_PKEY* k = X509_get_pubkey(x);
    EVP_MD_CTX* c = EVP_MD_CTX_new();
    bool ok = k && EVP_DigestVerifyInit(c, nullptr, EVP_sha256(), nullptr, k) == 1 && EVP_DigestVerifyUpdate(c, data.data(), data.size()) == 1 &&
              EVP_DigestVerifyFinal(c, reinterpret_cast<const unsigned char*>(sig.data()), sig.size()) == 1;
    EVP_MD_CTX_free(c);
    if (k) EVP_PKEY_free(k);
    X509_free(x);
    return ok;
}
std::string sign(const std::string& data, const std::string& keyPem) {
    BIO* b = BIO_new_mem_buf(keyPem.data(), int(keyPem.size()));
    EVP_PKEY* k = PEM_read_bio_PrivateKey(b, nullptr, nullptr, nullptr);
    BIO_free(b);
    if (!k) return {};
    EVP_MD_CTX* c = EVP_MD_CTX_new();
    size_t n = 0;
    std::string out;
    if (EVP_DigestSignInit(c, nullptr, EVP_sha256(), nullptr, k) == 1 && EVP_DigestSignUpdate(c, data.data(), data.size()) == 1 &&
        EVP_DigestSignFinal(c, nullptr, &n) == 1) {
        out.resize(n);
        if (EVP_DigestSignFinal(c, reinterpret_cast<unsigned char*>(out.data()), &n) == 1) out.resize(n); else out.clear();
    }
    EVP_MD_CTX_free(c);
    EVP_PKEY_free(k);
    return out;
}
// curl's pin of the host's public key: "sha256//<base64 of the DER public key's SHA-256>"
std::string publicKeyPin(const std::string& certPem) {
    X509* x = readCert(certPem);
    if (!x) return {};
    EVP_PKEY* k = X509_get_pubkey(x);
    unsigned char* der = nullptr;
    const int n = k ? i2d_PUBKEY(k, &der) : -1;
    std::string pin;
    if (n > 0) {
        const std::string h = sha256(std::string(reinterpret_cast<char*>(der), size_t(n)));
        unsigned char b64[64]{};
        EVP_EncodeBlock(b64, reinterpret_cast<const unsigned char*>(h.data()), int(h.size()));
        pin = std::string("sha256//") + reinterpret_cast<char*>(b64);
        OPENSSL_free(der);
    }
    if (k) EVP_PKEY_free(k);
    X509_free(x);
    return pin;
}

// ---- the XML answers (flat: one level of tags is all that is read)
std::string tag(const std::string& xml, const std::string& name, size_t from = 0, size_t* end = nullptr) {
    const std::string open = "<" + name + ">", close = "</" + name + ">";
    const size_t a = xml.find(open, from);
    if (a == std::string::npos) return {};
    const size_t b = xml.find(close, a);
    if (b == std::string::npos) return {};
    if (end) *end = b + close.size();
    std::string v = xml.substr(a + open.size(), b - a - open.size());
    // the few entities a name can hold
    for (const auto& [e, c] : {std::pair<const char*, const char*>{"&amp;", "&"}, {"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}, {"&apos;", "'"}})
        for (size_t p; (p = v.find(e)) != std::string::npos;) v.replace(p, std::strlen(e), c);
    return v;
}
bool statusOk(const std::string& xml, std::string& error) {
    const size_t p = xml.find("status_code=\"");
    if (p == std::string::npos) { error = "The PC sent no answer Moonlight understands"; return false; }
    const int code = std::atoi(xml.c_str() + p + 13);
    if (code == 200) return true;
    std::string msg;
    if (const size_t m = xml.find("status_message=\""); m != std::string::npos) msg = xml.substr(m + 16, xml.find('"', m + 16) - m - 16);
    error = code == 401 ? "The PC no longer knows this device: pair it again" : "The PC answered: " + (msg.empty() ? std::to_string(code) : msg);
    return false;
}

size_t onData(char* p, size_t s, size_t n, void* u) { static_cast<std::string*>(u)->append(p, s * n); return s * n; }

// One GameStream request. https: with this client's certificate, and only the paired host's key accepted.
bool request(const Host& h, bool https, const std::string& command, const std::string& args, long timeoutMs,
             std::string& out, std::string& error) {
    Identity id;
    { std::lock_guard l(g_idM); id = g_id; }
    char uuid[33];
    std::snprintf(uuid, sizeof uuid, "%s", hex(randomBytes(16)).c_str());
    const std::string host = h.address.find(':') != std::string::npos && h.address.front() != '[' ? "[" + h.address + "]" : h.address;
    const std::string url = std::string(https ? "https://" : "http://") + host + ":" + std::to_string(https ? h.httpsPort : h.httpPort) +
                            "/" + command + "?uniqueid=" + id.uniqueId + "&uuid=" + uuid + (args.empty() ? "" : "&" + args);
    CURL* c = curl_easy_init();
    if (!c) { error = "No network library"; return false; }
    out.clear();
    curl_easy_setopt(c, CURLOPT_URL, url.c_str());
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, onData);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &out);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT_MS, 5000L);
    if (timeoutMs > 0) curl_easy_setopt(c, CURLOPT_TIMEOUT_MS, timeoutMs);
    curl_easy_setopt(c, CURLOPT_FORBID_REUSE, 1L);   // GameStream hosts dislike kept connections
    std::string pin;
    if (https) {
        curl_blob cert{id.certPem.data(), id.certPem.size(), CURL_BLOB_COPY};
        curl_blob key{id.keyPem.data(), id.keyPem.size(), CURL_BLOB_COPY};
        curl_easy_setopt(c, CURLOPT_SSLCERT_BLOB, &cert);
        curl_easy_setopt(c, CURLOPT_SSLCERTTYPE, "PEM");
        curl_easy_setopt(c, CURLOPT_SSLKEY_BLOB, &key);
        curl_easy_setopt(c, CURLOPT_SSLKEYTYPE, "PEM");
        // the host's certificate is self-signed: no CA check, but its key must be the one pairing gave
        curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 0L);
        if (!h.serverCert.empty()) {
            pin = publicKeyPin(h.serverCert);
            if (!pin.empty()) curl_easy_setopt(c, CURLOPT_PINNEDPUBLICKEY, pin.c_str());
        }
    }
    const CURLcode r = curl_easy_perform(c);
    long code = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_cleanup(c);
    if (r != CURLE_OK) {
        error = r == CURLE_SSL_PINNEDPUBKEYNOTMATCH ? "The PC's certificate changed: pair it again"
              : r == CURLE_OPERATION_TIMEDOUT || r == CURLE_COULDNT_CONNECT ? "The PC does not answer (is Sunshine running?)"
              : std::string("Could not reach the PC: ") + curl_easy_strerror(r);
        return false;
    }
    if (code == 401 && https) { error = "The PC no longer knows this device: pair it again"; return false; }
    return true;
}

void parseInfo(const std::string& xml, Host& h) {
    h.name = tag(xml, "hostname");
    h.id = tag(xml, "uniqueid");
    h.appVersion = tag(xml, "appversion");
    h.gfeVersion = tag(xml, "GfeVersion");
    if (const std::string p = tag(xml, "HttpsPort"); !p.empty()) h.httpsPort = std::atoi(p.c_str());
    if (const std::string p = tag(xml, "ExternalPort"); !p.empty() && std::atoi(p.c_str()) > 0) h.httpPort = std::atoi(p.c_str());
    h.codecSupport = std::atoi(tag(xml, "ServerCodecModeSupport").c_str());
    h.currentGame = std::atoi(tag(xml, "currentgame").c_str());
    h.maxLumaPixelsHevc = std::atoi(tag(xml, "MaxLumaPixelsHEVC").c_str());
    if (const std::string m = tag(xml, "mac"); m.size() == 17 && m != "00:00:00:00:00:00") h.mac = m;
}

} // namespace

Identity makeIdentity() {
    Identity id;
    EVP_PKEY* k = EVP_RSA_gen(2048);
    X509* x = X509_new();
    if (!k || !x) { if (k) EVP_PKEY_free(k); if (x) X509_free(x); return id; }
    X509_set_version(x, 2);
    ASN1_INTEGER_set(X509_get_serialNumber(x), 1);
    X509_gmtime_adj(X509_getm_notBefore(x), 0);
    X509_gmtime_adj(X509_getm_notAfter(x), 60L * 60 * 24 * 365 * 20);
    X509_set_pubkey(x, k);
    X509_NAME* n = X509_get_subject_name(x);
    X509_NAME_add_entry_by_txt(n, "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char*>("NVIDIA GameStream Client"), -1, -1, 0);
    X509_set_issuer_name(x, n);
    if (X509_sign(x, k, EVP_sha256()) > 0) {
        BIO* b = BIO_new(BIO_s_mem());
        PEM_write_bio_X509(b, x);
        char* p = nullptr;
        long len = BIO_get_mem_data(b, &p);
        id.certPem.assign(p, size_t(len));
        BIO_free(b);
        b = BIO_new(BIO_s_mem());
        PEM_write_bio_PrivateKey(b, k, nullptr, nullptr, 0, nullptr, nullptr);
        len = BIO_get_mem_data(b, &p);
        id.keyPem.assign(p, size_t(len));
        BIO_free(b);
        id.uniqueId = hex(randomBytes(8));
    }
    X509_free(x);
    EVP_PKEY_free(k);
    return id;
}

void setIdentity(const Identity& id) { std::lock_guard l(g_idM); g_id = id; }

bool wakeOnLan(const Host& host, std::string& error) {
    unsigned m[6];
    if (host.mac.size() != 17 || std::sscanf(host.mac.c_str(), "%x:%x:%x:%x:%x:%x", &m[0], &m[1], &m[2], &m[3], &m[4], &m[5]) != 6) {
        error = "The PC's network address is not known: connect to it once while it is on";
        return false;
    }
    uint8_t pkt[102];
    std::memset(pkt, 0xff, 6);
    for (int i = 0; i < 16; ++i) for (int j = 0; j < 6; ++j) pkt[6 + i * 6 + j] = uint8_t(m[j]);
    const int fd = ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) { error = "Wake-on-LAN: no network"; return false; }
    const int yes = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &yes, sizeof yes);
    std::vector<in_addr> targets;
    in_addr bc{};
    bc.s_addr = INADDR_BROADCAST;
    targets.push_back(bc);
    // its own address too (another subnet, or a router that forwards it)
    addrinfo hints{}, *res = nullptr;
    hints.ai_family = AF_INET;
    if (::getaddrinfo(host.address.c_str(), nullptr, &hints, &res) == 0 && res) {
        targets.push_back(reinterpret_cast<sockaddr_in*>(res->ai_addr)->sin_addr);
        ::freeaddrinfo(res);
    }
    int sent = 0;
    for (const in_addr& a : targets)
        for (int port : {9, 7, 47998, 47999, 48000, 48002, 48010}) {
            sockaddr_in to{};
            to.sin_family = AF_INET;
            to.sin_port = htons(uint16_t(port));
            to.sin_addr = a;
            if (::sendto(fd, pkt, sizeof pkt, 0, reinterpret_cast<sockaddr*>(&to), sizeof to) == ssize_t(sizeof pkt)) ++sent;
        }
    ::close(fd);
    std::fprintf(stderr, "Moonlight: Wake-on-LAN sent (%d packets)\n", sent);
    if (!sent) { error = "Wake-on-LAN: the packet could not be sent"; return false; }
    return true;
}

bool serverInfo(const std::string& address, Host& host, std::string& error) {
    Host h = host;
    h.address = address;
    std::string xml;
    bool viaHttps = false;
    if (h.paired && !h.serverCert.empty()) {
        // over HTTPS first: it answers PairStatus 1 only while this device is still paired
        std::string e;
        viaHttps = request(h, true, "serverinfo", {}, 5000, xml, e) && xml.find("status_code=\"200\"") != std::string::npos;
    }
    if (!viaHttps && !request(h, false, "serverinfo", {}, 5000, xml, error)) return false;
    if (!statusOk(xml, error)) return false;
    parseInfo(xml, h);
    h.paired = viaHttps && tag(xml, "PairStatus") == "1";
    if (h.id.empty()) { error = "That is not a Sunshine / GameStream PC"; return false; }
    host = h;
    return true;
}

std::string randomPin() {
    if (const char* t = std::getenv("VEYAMUX_TEST_ML_PIN")) return t;   // (the mock host of tests/moonlight_mock.py)
    const std::string b = randomBytes(4);
    char p[5];
    for (int i = 0; i < 4; ++i) p[i] = char('0' + (uint8_t(b[size_t(i)]) % 10));
    p[4] = 0;
    return p;
}

bool pair(Host& host, const std::string& pin, std::string& error) {
    Identity id;
    { std::lock_guard l(g_idM); id = g_id; }
    if (!id.valid()) { error = "No identity for Moonlight"; return false; }
    Host h = host;
    h.serverCert.clear();
    const bool newHash = std::atoi(h.appVersion.c_str()) >= 7;
    auto hash = [newHash](const std::string& d) { return newHash ? sha256(d) : sha1(d); };
    const size_t hashLen = newHash ? 32 : 20;
    auto unpair = [&h] { std::string x, e; request(h, false, "unpair", {}, 5000, x, e); };
    std::string xml;
    const std::string salt = randomBytes(16);
    std::string aesKey = hash(salt + pin);
    aesKey.resize(16);
    // 1: our certificate for theirs; this waits until the PIN is typed on the host
    if (!request(h, false, "pair", "devicename=VeyAmux&updateState=1&phrase=getservercert&salt=" + hex(salt) + "&clientcert=" + hex(id.certPem),
                 120000, xml, error) || !statusOk(xml, error))
        return false;
    if (tag(xml, "paired") != "1") { error = "The PC refused the pairing"; return false; }
    const std::string serverCert = unhex(tag(xml, "plaincert"));
    if (serverCert.empty()) { unpair(); error = "The PC is already pairing with another device: try again"; return false; }
    // 2: our challenge
    const std::string challenge = randomBytes(16);
    if (!request(h, false, "pair", "devicename=VeyAmux&updateState=1&clientchallenge=" + hex(aes(challenge, aesKey, true)), 5000, xml, error) ||
        !statusOk(xml, error) || tag(xml, "paired") != "1") {
        unpair();
        if (error.empty()) error = "Pairing failed (step 2)";
        return false;
    }
    const std::string resp = aes(unhex(tag(xml, "challengeresponse")), aesKey, false);
    if (resp.size() < hashLen + 16) { unpair(); error = "Pairing failed (step 2)"; return false; }
    const std::string serverResponse = resp.substr(0, hashLen);
    const std::string serverChallenge = resp.substr(hashLen, 16);
    // 3: the answer to theirs
    X509* mine = readCert(id.certPem);
    const std::string mySig = mine ? certSignature(mine) : std::string();
    if (mine) X509_free(mine);
    const std::string clientSecret = randomBytes(16);
    std::string answer = hash(serverChallenge + mySig + clientSecret);
    answer.resize(32);
    if (!request(h, false, "pair", "devicename=VeyAmux&updateState=1&serverchallengeresp=" + hex(aes(answer, aesKey, true)), 5000, xml, error) ||
        !statusOk(xml, error) || tag(xml, "paired") != "1") {
        unpair();
        if (error.empty()) error = "Pairing failed (step 3)";
        return false;
    }
    const std::string secret = unhex(tag(xml, "pairingsecret"));
    if (secret.size() <= 16) { unpair(); error = "Pairing failed (step 3)"; return false; }
    const std::string serverSecret = secret.substr(0, 16), serverSig = secret.substr(16);
    if (!verify(serverSecret, serverSig, serverCert)) { unpair(); error = "The PC's answer is not signed by its certificate"; return false; }
    if (hash(challenge + pemSignature(serverCert) + serverSecret) != serverResponse) { unpair(); error = "Wrong PIN"; return false; }
    // 4: our secret, signed
    if (!request(h, false, "pair", "devicename=VeyAmux&updateState=1&clientpairingsecret=" + hex(clientSecret + sign(clientSecret, id.keyPem)),
                 5000, xml, error) || !statusOk(xml, error) || tag(xml, "paired") != "1") {
        unpair();
        if (error.empty()) error = "Pairing failed (step 4)";
        return false;
    }
    // 5: the same over HTTPS with our certificate
    h.serverCert = serverCert;
    if (!request(h, true, "pair", "devicename=VeyAmux&updateState=1&phrase=pairchallenge", 5000, xml, error) || !statusOk(xml, error) ||
        tag(xml, "paired") != "1") {
        unpair();
        if (error.empty()) error = "Pairing failed (step 5)";
        return false;
    }
    h.paired = true;
    host = h;
    return true;
}

bool apps(const Host& host, std::vector<App>& out, std::string& error) {
    std::string xml;
    if (!request(host, true, "applist", {}, 10000, xml, error) || !statusOk(xml, error)) return false;
    out.clear();
    size_t at = 0, end = 0;
    for (;;) {
        const std::string app = tag(xml, "App", at, &end);
        if (app.empty()) break;
        at = end;
        App a;
        a.id = std::atoi(tag(app, "ID").c_str());
        a.name = tag(app, "AppTitle");
        a.hdr = tag(app, "IsHdrSupported") == "1";
        if (a.id) out.push_back(a);
    }
    return true;
}

bool appAsset(const Host& host, int appId, std::string& png, std::string& error) {
    if (!request(host, true, "appasset", "appid=" + std::to_string(appId) + "&AssetType=2&AssetIdx=0", 10000, png, error)) return false;
    if (png.size() < 8 || png.compare(0, 4, "\x89PNG") != 0) { error = "No box art"; png.clear(); return false; }
    return true;
}

bool quitApp(const Host& host, std::string& error) {
    std::string xml;
    if (!request(host, true, "cancel", {}, 30000, xml, error) || !statusOk(xml, error)) return false;
    if (tag(xml, "cancel") == "0") { error = "The app was started by another device: quit it there"; return false; }
    return true;
}

// ------------------------------------------------------------------ the stream

namespace {

struct Pending {
    StreamConfig cfg;
    std::string rtspUrl;
    char rikey[16]{}, riiv[16]{};
    int formats = 0;
    bool ready = false;
};
std::mutex g_pendM;
Pending g_pending;

std::mutex g_cbM;
std::function<void(int, int)> g_rumble;

} // namespace

bool launch(const StreamConfig& cfg, std::string& error) {
    Host h = cfg.host;
    std::string e;
    // the host's state now (the app running there)
    std::string xml;
    if (request(h, true, "serverinfo", {}, 5000, xml, e) && xml.find("status_code=\"200\"") != std::string::npos) parseInfo(xml, h);
    if (h.currentGame && h.currentGame != cfg.appId) { error = "Another app is running on the PC: quit it first"; return false; }
    Pending p;
    p.cfg = cfg;
    p.cfg.host = h;
    RAND_bytes(reinterpret_cast<unsigned char*>(p.rikey), sizeof p.rikey);
    RAND_bytes(reinterpret_cast<unsigned char*>(p.riiv), 4);
    uint32_t keyId = 0;
    std::memcpy(&keyId, p.riiv, 4);
    keyId = __builtin_bswap32(keyId);
    // what this machine decodes, and what the host encodes
    int formats = VIDEO_FORMAT_H264;
    if (h.codecSupport & SCM_HEVC) formats |= VIDEO_FORMAT_H265;
    if (h.codecSupport & SCM_AV1_MAIN8) formats |= VIDEO_FORMAT_AV1_MAIN8;
    if (cfg.hdr) {
        if (h.codecSupport & SCM_HEVC_MAIN10) formats |= VIDEO_FORMAT_H265_MAIN10;
        if (h.codecSupport & SCM_AV1_MAIN10) formats |= VIDEO_FORMAT_AV1_MAIN10;
    }
    p.formats = formats;
    const bool hdr = formats & VIDEO_FORMAT_MASK_10BIT;
    const std::string args = "appid=" + std::to_string(cfg.appId) + "&mode=" + std::to_string(cfg.width) + "x" + std::to_string(cfg.height) +
                             "x" + std::to_string(cfg.fps) + "&additionalStates=1&sops=0&rikey=" + hex(reinterpret_cast<unsigned char*>(p.rikey), 16) +
                             "&rikeyid=" + std::to_string(int32_t(keyId)) +
                             (hdr ? "&hdrMode=1&clientHdrCapVersion=0&clientHdrCapSupportedFlagsInUint32=0&clientHdrCapMetaDataId=NV_STATIC_METADATA_TYPE_1"
                                    "&clientHdrCapDisplayData=0x0x0x0x0x0x0x0x0x0x0"
                                  : "") +
                             "&localAudioPlayMode=0&surroundAudioInfo=" + std::to_string(SURROUNDAUDIOINFO_FROM_AUDIO_CONFIGURATION(AUDIO_CONFIGURATION_STEREO)) +
                             "&remoteControllersBitmap=1&gcmap=1&gcpersist=0" + LiGetLaunchUrlQueryParameters();
    if (!request(h, true, h.currentGame == cfg.appId ? "resume" : "launch", args, 120000, xml, error) || !statusOk(xml, error)) return false;
    p.rtspUrl = tag(xml, "sessionUrl0");
    p.ready = true;
    std::lock_guard l(g_pendM);
    g_pending = p;
    return true;
}

struct Stream::Impl {
    Pending cfg;
    std::thread starter;
    std::atomic<bool> started{false}, connected{false};
    bool stopped = false;

    // decoding
    const AVCodec* codec = nullptr;
    AVCodecContext* dec = nullptr;
    AVBufferRef* hwDevice = nullptr;
    AVPacket* pkt = nullptr;
    AVFrame* frame = nullptr;
    AVFrame* swFrame = nullptr;
    std::atomic<bool> hwActive{false};
    bool hwFailed = false;
    std::vector<uint8_t> au;   // one access unit, put together from its pieces
    std::atomic<double> decodeMs{0};
    int videoFormat = 0;

    std::mutex m;
    std::condition_variable cv;
    RawFrame latest, spare;
    bool fresh = false, quit = false;
    std::string quitReason;

    std::mutex audioM;
    std::deque<int16_t> audio;
    OpusMSDecoder* opus = nullptr;
    int channels = 2, samplesPerFrame = 240;

    std::mutex ctrlM;
    bool dualSense = false;

    ~Impl() { stop(); }
    void stop() {
        connected = false;
        if (starter.joinable()) {
            if (!started) LiInterruptConnection();   // still connecting: give up now
            starter.join();
        }
        if (started) { LiStopConnection(); started = false; }
        if (dualSense) { dualsense::clearTriggers(); dualSense = false; }
        closeDecoder();
        if (hwDevice) av_buffer_unref(&hwDevice);
        if (opus) { opus_multistream_decoder_destroy(opus); opus = nullptr; }
    }
    void closeDecoder() {
        if (dec) avcodec_free_context(&dec);
        if (pkt) av_packet_free(&pkt);
        if (frame) av_frame_free(&frame);
        if (swFrame) av_frame_free(&swFrame);
    }
    void fail(const std::string& why) {
        std::lock_guard l(m);
        if (!quit) { quit = true; quitReason = why; }
        cv.notify_all();
    }

    static AVPixelFormat pickVaapi(AVCodecContext*, const AVPixelFormat* fmts) {
        for (const AVPixelFormat* p = fmts; *p != AV_PIX_FMT_NONE; ++p) if (*p == AV_PIX_FMT_VAAPI) return *p;
        for (const AVPixelFormat* p = fmts; *p != AV_PIX_FMT_NONE; ++p) {
            const AVPixFmtDescriptor* d = av_pix_fmt_desc_get(*p);
            if (d && !(d->flags & AV_PIX_FMT_FLAG_HWACCEL)) return *p;
        }
        return AV_PIX_FMT_NONE;
    }
    bool openDecoder(bool tryHw) {
        if (dec) avcodec_free_context(&dec);
        dec = avcodec_alloc_context3(codec);
        dec->flags |= AV_CODEC_FLAG_LOW_DELAY;
        dec->thread_type = FF_THREAD_SLICE;
        dec->thread_count = 0;
        hwActive = false;
        if (tryHw && !std::getenv("VEYAMUX_PS_SWDECODE")) {
            if (!hwDevice) {
                const char* dev = std::getenv("VEYAMUX_VAAPI_DEVICE");
                if (av_hwdevice_ctx_create(&hwDevice, AV_HWDEVICE_TYPE_VAAPI, dev, nullptr, 0) < 0) hwDevice = nullptr;
            }
            if (hwDevice) {
                dec->hw_device_ctx = av_buffer_ref(hwDevice);
                dec->get_format = pickVaapi;
                dec->extra_hw_frames = 2;
            }
        }
        if (avcodec_open2(dec, codec, nullptr) < 0) {
            if (tryHw && hwDevice) return openDecoder(false);
            return false;
        }
        return true;
    }

    int decode(PDECODE_UNIT du) {
        const auto t0 = std::chrono::steady_clock::now();
        au.resize(size_t(du->fullLength) + AV_INPUT_BUFFER_PADDING_SIZE);
        size_t at = 0;
        for (PLENTRY e = du->bufferList; e; e = e->next) { std::memcpy(au.data() + at, e->data, size_t(e->length)); at += size_t(e->length); }
        std::memset(au.data() + at, 0, AV_INPUT_BUFFER_PADDING_SIZE);
        pkt->data = au.data();
        pkt->size = int(at);
        if (du->frameType == FRAME_TYPE_IDR) pkt->flags |= AV_PKT_FLAG_KEY; else pkt->flags &= ~AV_PKT_FLAG_KEY;
        if (avcodec_send_packet(dec, pkt) < 0) return DR_NEED_IDR;
        while (avcodec_receive_frame(dec, frame) == 0) {
            const AVFrame* use = frame;
            if (frame->format == AV_PIX_FMT_VAAPI) {
                av_frame_unref(swFrame);
                if (av_hwframe_transfer_data(swFrame, frame, 0) < 0) {
                    av_frame_unref(frame);
                    if (!hwFailed) { hwFailed = true; openDecoder(false); }
                    return DR_NEED_IDR;
                }
                hwActive = true;
                use = swFrame;
            }
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            const double o = decodeMs.load();
            decodeMs = o <= 0 ? ms : o + 0.1 * (ms - o);
            deliver(use);
            av_frame_unref(frame);
        }
        return DR_OK;
    }

    // -> NV12 / P010, as RemotePlay.cpp does it
    void deliver(const AVFrame* f0) {
        const int w = f0->width, h = f0->height;
        const bool semi = f0->format == AV_PIX_FMT_NV12 || f0->format == AV_PIX_FMT_P010LE;
        const bool ten = f0->format == AV_PIX_FMT_YUV420P10LE || f0->format == AV_PIX_FMT_P010LE;
        if (!semi && !ten && f0->format != AV_PIX_FMT_YUV420P && f0->format != AV_PIX_FMT_YUVJ420P) return;
        RawFrame f;
        { std::lock_guard l(m); f.data.swap(spare.data); }
        f.fmt = ten ? RawFrame::P010 : RawFrame::NV12;
        f.w = w; f.h = h;
        const int bpp = ten ? 2 : 1;
        f.stride = w * bpp;
        f.data.resize(size_t(f.stride) * size_t(h) * 3 / 2);
        uint8_t* y = f.data.data();
        uint8_t* uv = y + size_t(f.stride) * size_t(h);
        if (semi) {
            const size_t row = size_t(w) * size_t(bpp);
            for (int r = 0; r < h; ++r) std::memcpy(y + size_t(r) * size_t(f.stride), f0->data[0] + size_t(r) * size_t(f0->linesize[0]), row);
            for (int r = 0; r < h / 2; ++r) std::memcpy(uv + size_t(r) * size_t(f.stride), f0->data[1] + size_t(r) * size_t(f0->linesize[1]), row);
        } else if (!ten) {
            for (int r = 0; r < h; ++r) std::memcpy(y + size_t(r) * size_t(w), f0->data[0] + size_t(r) * size_t(f0->linesize[0]), size_t(w));
            for (int r = 0; r < h / 2; ++r) {
                const uint8_t* u = f0->data[1] + size_t(r) * size_t(f0->linesize[1]);
                const uint8_t* v = f0->data[2] + size_t(r) * size_t(f0->linesize[2]);
                uint8_t* d = uv + size_t(r) * size_t(w);
                for (int x = 0; x < w / 2; ++x) { d[2 * x] = u[x]; d[2 * x + 1] = v[x]; }
            }
        } else {
            for (int r = 0; r < h; ++r) {
                const uint16_t* s = reinterpret_cast<const uint16_t*>(f0->data[0] + size_t(r) * size_t(f0->linesize[0]));
                uint16_t* d = reinterpret_cast<uint16_t*>(y + size_t(r) * size_t(f.stride));
                for (int x = 0; x < w; ++x) d[x] = uint16_t(s[x] << 6);
            }
            for (int r = 0; r < h / 2; ++r) {
                const uint16_t* u = reinterpret_cast<const uint16_t*>(f0->data[1] + size_t(r) * size_t(f0->linesize[1]));
                const uint16_t* v = reinterpret_cast<const uint16_t*>(f0->data[2] + size_t(r) * size_t(f0->linesize[2]));
                uint16_t* d = reinterpret_cast<uint16_t*>(uv + size_t(r) * size_t(f.stride));
                for (int x = 0; x < w / 2; ++x) { d[2 * x] = uint16_t(u[x] << 6); d[2 * x + 1] = uint16_t(v[x] << 6); }
            }
        }
        f.captured = std::chrono::steady_clock::now();
        std::lock_guard l(m);
        std::swap(latest, f);
        if (f.data.capacity() > spare.data.capacity()) spare.data.swap(f.data);
        fresh = true;
        cv.notify_all();
    }
};

namespace {

std::mutex g_activeM;
Stream::Impl* g_active = nullptr;
Stream::Impl* g_cb = nullptr;   // the stream moonlight-common-c's callbacks belong to (one connection at a time)

const char* stageName(int stage) { return LiGetStageName(stage); }

int drSetup(int videoFormat, int, int, int, void*, int) {
    Stream::Impl* s = g_cb;
    if (!s) return -1;
    s->videoFormat = videoFormat;
    const AVCodecID id = (videoFormat & VIDEO_FORMAT_MASK_H265) ? AV_CODEC_ID_HEVC : (videoFormat & VIDEO_FORMAT_MASK_AV1) ? AV_CODEC_ID_AV1 : AV_CODEC_ID_H264;
    s->codec = avcodec_find_decoder(id);
    if (!s->codec) return -1;
    s->pkt = av_packet_alloc();
    s->frame = av_frame_alloc();
    s->swFrame = av_frame_alloc();
    return s->openDecoder(true) ? 0 : -1;
}
int drSubmit(PDECODE_UNIT du) { Stream::Impl* s = g_cb; return s && s->dec ? s->decode(du) : DR_OK; }

int arInit(int, const POPUS_MULTISTREAM_CONFIGURATION c, void*, int) {
    Stream::Impl* s = g_cb;
    if (!s) return -1;
    int err = 0;
    s->opus = opus_multistream_decoder_create(c->sampleRate, c->channelCount, c->streams, c->coupledStreams, c->mapping, &err);
    s->channels = c->channelCount;
    s->samplesPerFrame = c->samplesPerFrame;
    return s->opus ? 0 : -1;
}
void arCleanup() {
    Stream::Impl* s = g_cb;
    if (s && s->opus) { opus_multistream_decoder_destroy(s->opus); s->opus = nullptr; }
}
void arSample(char* data, int len) {
    Stream::Impl* s = g_cb;
    if (!s || !s->opus) return;
    std::vector<int16_t> pcm(size_t(s->samplesPerFrame) * size_t(s->channels));
    const int n = opus_multistream_decode(s->opus, reinterpret_cast<const unsigned char*>(data), len, pcm.data(), s->samplesPerFrame, 0);
    if (n <= 0) return;
    std::lock_guard l(s->audioM);
    for (int i = 0; i < n; ++i) {
        s->audio.push_back(pcm[size_t(i) * size_t(s->channels)]);
        s->audio.push_back(pcm[size_t(i) * size_t(s->channels) + (s->channels > 1 ? 1 : 0)]);
    }
    while (s->audio.size() > 48000 / 5 * 2) s->audio.pop_front();   // never more than 200 ms behind
}

void clStageFailed(int stage, int code) {
    if (Stream::Impl* s = g_cb) s->fail(std::string("Moonlight could not connect (") + stageName(stage) + ", error " + std::to_string(code) + ")");
}
void clStarted() {
    Stream::Impl* s = g_cb;
    if (!s) return;
    s->connected = true;
    // the controller: a PlayStation one when a DualSense is here (the host then emulates one, with adaptive triggers)
    const int buttons = A_FLAG | B_FLAG | X_FLAG | Y_FLAG | UP_FLAG | DOWN_FLAG | LEFT_FLAG | RIGHT_FLAG | LB_FLAG | RB_FLAG |
                        PLAY_FLAG | BACK_FLAG | LS_CLK_FLAG | RS_CLK_FLAG | SPECIAL_FLAG | (s->dualSense ? TOUCHPAD_FLAG : 0);
    LiSendControllerArrivalEvent(0, 1, s->dualSense ? LI_CTYPE_PS : LI_CTYPE_XBOX, uint32_t(buttons), LI_CCAP_ANALOG_TRIGGERS | LI_CCAP_RUMBLE);
}
void clTerminated(int code) {
    Stream::Impl* s = g_cb;
    if (!s) return;
    s->fail(code == ML_ERROR_GRACEFUL_TERMINATION ? "The PC ended the stream"
            : code == ML_ERROR_NO_VIDEO_TRAFFIC ? "No picture from the PC (a firewall may block UDP 47998-48000)"
            : code == ML_ERROR_PROTECTED_CONTENT ? "The PC shows protected content that cannot be streamed"
                                                : "The connection to the PC was lost (error " + std::to_string(code) + ")");
}
void clLog(const char* fmt, ...) {
    va_list a;
    va_start(a, fmt);
    std::fputs("Moonlight: ", stderr);
    std::vfprintf(stderr, fmt, a);
    va_end(a);
}
void clRumble(unsigned short, unsigned short low, unsigned short high) {
    std::function<void(int, int)> cb;
    { std::lock_guard l(g_cbM); cb = g_rumble; }
    if (cb) cb(low >> 8, high >> 8);
}
void clAdaptiveTriggers(uint16_t, uint8_t, uint8_t typeLeft, uint8_t typeRight, uint8_t* left, uint8_t* right) {
    Stream::Impl* s = g_cb;
    if (s && s->dualSense) dualsense::setTriggers(typeLeft, left, typeRight, right);
}

} // namespace

Stream::Stream() = default;
Stream::~Stream() { close(); }

bool Stream::open(const std::string& path, std::string& error) {
    close();
    Pending pend;
    { std::lock_guard l(g_pendM); pend = g_pending; g_pending.ready = false; }
    const std::string id = path.rfind("ml:", 0) == 0 ? path.substr(3) : path;
    if (!pend.ready || pend.cfg.host.id != id) { error = "Start the app in the Moonlight window first"; return false; }
    {
        std::lock_guard l(g_activeM);
        if (g_cb) { error = "Another Moonlight stream is still running"; return false; }
    }
    auto p = std::make_unique<Impl>();
    p->cfg = pend;
    p->dualSense = std::getenv("VEYAMUX_DUALSENSE") == nullptr || std::string(std::getenv("VEYAMUX_DUALSENSE")) != "0" ? dualsense::connected() : false;
    {
        std::lock_guard l(g_activeM);
        g_cb = p.get();
        g_active = p.get();
    }
    // the connection (RTSP handshake and the streams) takes a moment: started on a thread, the picture follows
    Impl* s = p.get();
    s->starter = std::thread([s] {
        STREAM_CONFIGURATION sc;
        LiInitializeStreamConfiguration(&sc);
        sc.width = s->cfg.cfg.width;
        sc.height = s->cfg.cfg.height;
        sc.fps = s->cfg.cfg.fps;
        sc.bitrate = s->cfg.cfg.bitrateKbps;
        sc.packetSize = 1392;
        sc.streamingRemotely = STREAM_CFG_AUTO;
        sc.audioConfiguration = AUDIO_CONFIGURATION_STEREO;
        sc.supportedVideoFormats = s->cfg.formats;
        sc.clientRefreshRateX100 = s->cfg.cfg.fps * 100;
        sc.colorSpace = (s->cfg.formats & VIDEO_FORMAT_MASK_10BIT) ? COLORSPACE_REC_2020 : COLORSPACE_REC_709;
        sc.colorRange = COLOR_RANGE_LIMITED;
        sc.encryptionFlags = ENCFLG_ALL;
        std::memcpy(sc.remoteInputAesKey, s->cfg.rikey, 16);
        std::memcpy(sc.remoteInputAesIv, s->cfg.riiv, 16);
        SERVER_INFORMATION si;
        LiInitializeServerInformation(&si);
        si.address = s->cfg.cfg.host.address.c_str();
        si.serverInfoAppVersion = s->cfg.cfg.host.appVersion.c_str();
        si.serverInfoGfeVersion = s->cfg.cfg.host.gfeVersion.empty() ? nullptr : s->cfg.cfg.host.gfeVersion.c_str();
        si.rtspSessionUrl = s->cfg.rtspUrl.empty() ? nullptr : s->cfg.rtspUrl.c_str();
        si.serverCodecModeSupport = s->cfg.cfg.host.codecSupport;
        DECODER_RENDERER_CALLBACKS dr;
        LiInitializeVideoCallbacks(&dr);
        dr.setup = drSetup;
        dr.submitDecodeUnit = drSubmit;
        dr.capabilities = CAPABILITY_DIRECT_SUBMIT;
        AUDIO_RENDERER_CALLBACKS ar;
        LiInitializeAudioCallbacks(&ar);
        ar.init = arInit;
        ar.cleanup = arCleanup;
        ar.decodeAndPlaySample = arSample;
        ar.capabilities = CAPABILITY_DIRECT_SUBMIT;
        CONNECTION_LISTENER_CALLBACKS cl;
        LiInitializeConnectionCallbacks(&cl);
        cl.stageFailed = clStageFailed;
        cl.connectionStarted = clStarted;
        cl.connectionTerminated = clTerminated;
        cl.logMessage = clLog;
        cl.rumble = clRumble;
        cl.setAdaptiveTriggers = clAdaptiveTriggers;
        if (LiStartConnection(&si, &sc, &cl, &dr, &ar, nullptr, 0, nullptr, 0) == 0) s->started = true;
        else s->fail("Moonlight could not connect to the PC");
    });
    p_ = std::move(p);
    return true;
}

void Stream::close() {
    if (!p_) return;
    p_->stop();
    {
        std::lock_guard l(g_activeM);
        if (g_active == p_.get()) g_active = nullptr;
        if (g_cb == p_.get()) g_cb = nullptr;
    }
    p_.reset();
}

NetStream::Result Stream::readLatest(RawFrame& out, int timeoutMs, std::string& error) {
    if (!p_) { error = "Moonlight is closed"; return Result::Error; }
    std::unique_lock l(p_->m);
    p_->cv.wait_for(l, std::chrono::milliseconds(timeoutMs), [&] { return p_->fresh || p_->quit; });
    if (p_->fresh) {
        std::swap(out, p_->latest);
        p_->fresh = false;
        if (p_->latest.data.capacity() > p_->spare.data.capacity()) p_->spare.data.swap(p_->latest.data);
        return Result::Frame;
    }
    if (p_->quit) { error = p_->quitReason; return Result::Error; }
    return Result::Timeout;
}

int Stream::width() const { return p_ ? p_->cfg.cfg.width : 1920; }
int Stream::height() const { return p_ ? p_->cfg.cfg.height : 1080; }
double Stream::fps() const { return p_ ? p_->cfg.cfg.fps : 60.0; }
std::string Stream::name() const {
    if (!p_) return "Moonlight";
    const auto& c = p_->cfg.cfg;
    return (c.appName.empty() ? c.host.name : c.appName + " on " + c.host.name) + " (Moonlight)";
}

void setController(uint32_t buttons, double lx, double ly, double rx, double ry, double l2, double r2) {
    std::lock_guard l(g_activeM);
    Stream::Impl* s = g_active;
    if (!s || !s->connected) return;
    using namespace remoteplay;
    int f = 0;
    auto map = [&](uint32_t b, int flag) { if (buttons & b) f |= flag; };
    map(Cross, A_FLAG); map(Circle, B_FLAG); map(Square, X_FLAG); map(Triangle, Y_FLAG);
    map(DpadUp, UP_FLAG); map(DpadDown, DOWN_FLAG); map(DpadLeft, LEFT_FLAG); map(DpadRight, RIGHT_FLAG);
    map(L1, LB_FLAG); map(R1, RB_FLAG); map(L3, LS_CLK_FLAG); map(R3, RS_CLK_FLAG);
    map(Options, PLAY_FLAG); map(Share, BACK_FLAG); map(PS, SPECIAL_FLAG); map(Touchpad, TOUCHPAD_FLAG);
    auto axis = [](double v) { return short(std::lround(std::clamp(v, -1.0, 1.0) * 32767.0)); };
    auto trig = [](double v) { return (unsigned char)(std::lround(std::clamp(v, 0.0, 1.0) * 255.0)); };
    // Moonlight's sticks point up for positive Y
    LiSendMultiControllerEvent(0, 1, f, trig(l2), trig(r2), axis(lx), axis(-ly), axis(rx), axis(-ry));
}

void setRumbleCallback(std::function<void(int, int)> cb) { std::lock_guard l(g_cbM); g_rumble = std::move(cb); }

bool active() { std::lock_guard l(g_activeM); return g_active != nullptr; }

Stats stats() {
    std::lock_guard l(g_activeM);
    Stats st;
    Stream::Impl* s = g_active;
    if (!s || !s->connected) return st;
    st.active = true;
    uint32_t rtt = 0, var = 0;
    if (LiGetEstimatedRttInfo(&rtt, &var)) st.rttMs = rtt;
    st.decodeMs = s->decodeMs.load();
    st.hwDecode = s->hwActive.load();
    st.hdr = s->videoFormat & VIDEO_FORMAT_MASK_10BIT;
    st.codec = (s->videoFormat & VIDEO_FORMAT_MASK_H265) ? "H.265" : (s->videoFormat & VIDEO_FORMAT_MASK_AV1) ? "AV1" : "H.264";
    return st;
}

void audio(int16_t* out, int frames) {
    std::lock_guard l(g_activeM);
    Stream::Impl* s = g_active;
    const size_t n = size_t(frames) * 2;
    if (!s) { std::fill(out, out + n, 0); return; }
    std::lock_guard a(s->audioM);
    size_t i = 0;
    for (; i < n && !s->audio.empty(); ++i) { out[i] = s->audio.front(); s->audio.pop_front(); }
    std::fill(out + i, out + n, 0);
}

} // namespace veyamux::moonlight
