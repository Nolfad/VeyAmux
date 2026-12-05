// VeyAmux for Linux: Moonlight as a source - games and the desktop streamed from a PC running Sunshine (or NVIDIA
// GeForce Experience), built on moonlight-common-c (third_party/moonlight-common-c, GPL-3.0).
//
// Capture path "ml:<host id>": the picture (H.264, H.265 or AV1, HDR as 10-bit PQ) is decoded here and handed to VeyAmux
// like Remote Play's, so every feature works on it. Its sound plays through audio(), the controller goes to the PC while
// the VeyAmux menu is closed, and rumble and DualSense adaptive triggers come back.
//
// Before a stream: a host is added by its address (serverInfo), paired once with a 4-digit PIN the user types into
// Sunshine's web page (pair), its apps are listed (apps) and one is started (launch). These are Moonlight's HTTP(S)
// requests (GameStream), written after moonlight-qt's NvHTTP / NvPairingManager. No Qt here: the Qt side keeps the
// identity and the paired hosts in QSettings.
#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "NetStream.h"

namespace veyamux::moonlight {

// This client's identity: a self-signed certificate (sent with every HTTPS request, the host trusts it after pairing)
// and a 16-hex-digit id. Made once and kept.
struct Identity {
    std::string certPem, keyPem, uniqueId;
    bool valid() const { return !certPem.empty() && !keyPem.empty() && !uniqueId.empty(); }
};
Identity makeIdentity();
void setIdentity(const Identity& id);

struct Host {
    std::string id;            // the host's own uniqueid (stable)
    std::string name;          // its hostname
    std::string address;       // IP or name, as the user typed it
    int httpPort = 47989, httpsPort = 47984;
    std::string appVersion, gfeVersion;
    int codecSupport = 0;      // SCM_* flags
    bool paired = false;
    std::string serverCert;    // PEM, from pairing: only this certificate is accepted over HTTPS
    int currentGame = 0;       // the app running on it (0: none)
    int maxLumaPixelsHevc = 0;
    std::string mac;           // its network card's address (Wake-on-LAN), "" when Sunshine does not say
};
struct App {
    int id = 0;
    std::string name;
    bool hdr = false;
};

// GET /serverinfo (HTTPS when paired, which also says whether the pairing still holds). Fills everything but serverCert.
bool serverInfo(const std::string& address, Host& host, std::string& error);
// Wake-on-LAN: the magic packet for host.mac, broadcast and to its address, on Moonlight's ports
bool wakeOnLan(const Host& host, std::string& error);
// A 4-digit PIN for pair().
std::string randomPin();
// Pairs with the host: waits (up to 2 minutes) for the PIN to be typed in Sunshine's web page (PIN tab). On success
// host.paired and host.serverCert are set.
bool pair(Host& host, const std::string& pin, std::string& error);
bool apps(const Host& host, std::vector<App>& out, std::string& error);
// Ends the app running on the host.
bool quitApp(const Host& host, std::string& error);
// The app's box art (PNG, as the host has it)
bool appAsset(const Host& host, int appId, std::string& png, std::string& error);

struct StreamConfig {
    Host host;
    int appId = 0;
    std::string appName;
    int width = 1920, height = 1080, fps = 60;
    int bitrateKbps = 20000;
    bool hdr = false;
};
// Starts (or resumes) the app on the host for the next "ml:<host id>" stream. Another app running is an error.
bool launch(const StreamConfig& cfg, std::string& error);

class Stream : public NetStream {
public:
    Stream();
    ~Stream() override;
    bool open(const std::string& path, std::string& error) override;   // "ml:<host id>", after launch()
    void close() override;
    Result readLatest(RawFrame& out, int timeoutMs, std::string& error) override;
    int width() const override;
    int height() const override;
    double fps() const override;
    std::string name() const override;
    struct Impl;
private:
    std::unique_ptr<Impl> p_;
};

// ---- while a stream runs (any thread): the controller, PlayStation layout as in remoteplay::setController
void setController(uint32_t buttons, double lx, double ly, double rx, double ry, double l2, double r2);
void setRumbleCallback(std::function<void(int low, int high)> cb);
bool active();
struct Stats {
    bool active = false;
    double rttMs = 0;
    double decodeMs = 0;
    bool hwDecode = false;
    bool hdr = false;
    std::string codec;
};
Stats stats();
// 48 kHz interleaved stereo
void audio(int16_t* out, int frames);

} // namespace veyamux::moonlight
