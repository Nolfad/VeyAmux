// VeyAmux for Linux: the Qt side of Moonlight (Moonlight.h): the PCs running Sunshine, pairing with a PIN, their apps
// and starting one. Kept in QSettings: the identity under moonlight/identity* (the private key is hidden in debug
// reports, its setting name holds "key") and each PC under moonlight/hosts/<id>.
#include "PlayerBridge.h"
#include "Moonlight.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QScreen>
#include <QSettings>
#include <QStandardPaths>
#include <QUrl>
#include <QVariantMap>

#include <algorithm>
#include <cmath>
#include <thread>

namespace ml = veyamux::moonlight;

struct PlayerBridge::MlHostState {
    ml::Host host;
    bool online = false;
    std::vector<ml::App> apps;
};

namespace {
QString q(const std::string& s) { return QString::fromStdString(s); }
std::string s(const QString& q) { return q.toStdString(); }
}

void PlayerBridge::mlEnsureIdentity() {
    QSettings st;
    ml::Identity id;
    id.certPem = s(st.value("moonlight/identityCert").toString());
    id.keyPem = s(st.value("moonlight/identityKey").toString());
    id.uniqueId = s(st.value("moonlight/uniqueId").toString());
    if (!id.valid()) {
        id = ml::makeIdentity();
        st.setValue("moonlight/identityCert", q(id.certPem));
        st.setValue("moonlight/identityKey", q(id.keyPem));
        st.setValue("moonlight/uniqueId", q(id.uniqueId));
    }
    ml::setIdentity(id);
}

void PlayerBridge::mlLoad() {
    if (mlLoaded_) return;
    mlLoaded_ = true;
    mlEnsureIdentity();
    QSettings st;
    st.beginGroup("moonlight/hosts");
    for (const QString& id : st.childGroups()) {
        st.beginGroup(id);
        auto h = std::make_shared<MlHostState>();
        h->host.id = s(id);
        h->host.name = s(st.value("name").toString());
        h->host.address = s(st.value("address").toString());
        h->host.httpPort = st.value("httpPort", 47989).toInt();
        h->host.httpsPort = st.value("httpsPort", 47984).toInt();
        h->host.appVersion = s(st.value("appVersion").toString());
        h->host.gfeVersion = s(st.value("gfeVersion").toString());
        h->host.codecSupport = st.value("codecs").toInt();
        h->host.serverCert = s(st.value("serverCert").toString());
        h->host.mac = s(st.value("mac").toString());
        h->host.paired = !h->host.serverCert.empty();
        st.endGroup();
        if (!h->host.address.empty()) mlHosts_.push_back(h);
    }
}

void PlayerBridge::mlSave(const MlHostState& h) {
    QSettings st;
    st.beginGroup("moonlight/hosts/" + q(h.host.id));
    st.setValue("name", q(h.host.name));
    st.setValue("address", q(h.host.address));
    st.setValue("httpPort", h.host.httpPort);
    st.setValue("httpsPort", h.host.httpsPort);
    st.setValue("appVersion", q(h.host.appVersion));
    st.setValue("gfeVersion", q(h.host.gfeVersion));
    st.setValue("codecs", h.host.codecSupport);
    st.setValue("serverCert", h.host.paired ? q(h.host.serverCert) : QString());
    if (!h.host.mac.empty()) st.setValue("mac", q(h.host.mac));   // (kept while the PC is off: that is when it is needed)
}

QVariantList PlayerBridge::mlHosts() const {
    const_cast<PlayerBridge*>(this)->mlLoad();
    QVariantList out;
    for (const auto& h : mlHosts_) {
        QVariantList apps;
        for (const auto& a : h->apps) apps << QVariantMap{{"id", a.id}, {"name", q(a.name)}};
        QString running;
        for (const auto& a : h->apps) if (a.id == h->host.currentGame) running = q(a.name);
        out << QVariantMap{{"id", q(h->host.id)}, {"name", q(h->host.name.empty() ? h->host.address : h->host.name)},
                           {"address", q(h->host.address)}, {"paired", h->host.paired}, {"online", h->online},
                           {"currentGame", h->host.currentGame}, {"running", running}, {"apps", apps},
                           {"canWake", !h->host.mac.empty()}};
    }
    return out;
}

int PlayerBridge::mlHeight() const { return QSettings().value("moonlight/height", 1080).toInt(); }
void PlayerBridge::setMlHeight(int h) { QSettings().setValue("moonlight/height", h); emit psChanged(); }
int PlayerBridge::mlFps() const { return QSettings().value("moonlight/fps", 60).toInt(); }
void PlayerBridge::setMlFps(int f) { QSettings().setValue("moonlight/fps", f); emit psChanged(); }
bool PlayerBridge::mlHdr() const { return QSettings().value("moonlight/hdr", false).toBool(); }
void PlayerBridge::setMlHdr(bool v) { QSettings().setValue("moonlight/hdr", v); emit psChanged(); }

// the state and the apps of every PC, asked on the worker thread
void PlayerBridge::mlRefresh() {
    mlLoad();
    std::vector<MlHostState> copy;
    for (const auto& h : mlHosts_) copy.push_back(*h);
    if (copy.empty()) return;
    auto result = std::make_shared<std::vector<MlHostState>>(copy);
    psRun(L("Looking for your PCs...", "Leder efter dine pc'er..."), [result](QString&, bool&) {
        for (auto& h : *result) {
            std::string e;
            ml::Host info = h.host;
            h.online = ml::serverInfo(h.host.address, info, e);
            if (!h.online) continue;
            const bool wasPaired = h.host.paired;
            info.serverCert = h.host.serverCert;
            if (info.mac.empty()) info.mac = h.host.mac;
            h.host = info;
            if (wasPaired && !h.host.paired) h.host.serverCert.clear();   // Sunshine forgot this device
            if (h.host.paired) ml::apps(h.host, h.apps, e);
        }
    }, [this, result] {
        for (const auto& r : *result)
            for (auto& h : mlHosts_)
                if (h->host.id == r.host.id) { *h = r; mlSave(*h); }
        emit psChanged();
    });
}

void PlayerBridge::mlAddHost(const QString& address) {
    mlLoad();
    const std::string a = s(address.trimmed());
    if (a.empty()) return;
    auto result = std::make_shared<MlHostState>();
    psRun(L("Asking the PC...", "Spørger pc'en..."), [result, a](QString& msg, bool& err) {
        std::string e;
        if (!ml::serverInfo(a, result->host, e)) { msg = q(e); err = true; return; }
        result->online = true;
    }, [this, result] {
        if (!result->online) return;
        for (const auto& h : mlHosts_) if (h->host.id == result->host.id) { h->host.address = result->host.address; mlSave(*h); emit psChanged(); return; }
        mlHosts_.push_back(result);
        mlSave(*result);
        emit psChanged();
        mlPair(q(result->host.id));   // a new PC: pairing is the next step anyway
    });
}

void PlayerBridge::mlRemoveHost(const QString& id) {
    mlHosts_.erase(std::remove_if(mlHosts_.begin(), mlHosts_.end(), [&](const auto& h) { return q(h->host.id) == id; }), mlHosts_.end());
    QSettings().remove("moonlight/hosts/" + id);
    emit psChanged();
}

void PlayerBridge::mlPair(const QString& id) {
    std::shared_ptr<MlHostState> h;
    for (const auto& x : mlHosts_) if (q(x->host.id) == id) h = x;
    if (!h) return;
    const std::string pin = ml::randomPin();
    mlPin_ = q(pin);
    mlPairingId_ = id;
    auto result = std::make_shared<MlHostState>(*h);
    psRun(L("Type the PIN %1 on the PC: Sunshine's web page → PIN", "Skriv PIN-koden %1 på pc'en: Sunshines webside → PIN").arg(mlPin_),
          [result, pin](QString& msg, bool& err) {
              std::string e;
              if (!ml::pair(result->host, pin, e)) { msg = q(e); err = true; return; }
              std::vector<ml::App> apps;
              if (ml::apps(result->host, apps, e)) result->apps = apps;
              result->online = true;
          },
          [this, result] {
              mlPin_.clear();
              mlPairingId_.clear();
              if (result->host.paired)
                  for (auto& x : mlHosts_) if (x->host.id == result->host.id) { *x = *result; mlSave(*x); }
              if (result->host.paired) psSay(L("Paired", "Parret"), false);
              emit psChanged();
          });
}

void PlayerBridge::mlPlay(const QString& id, int appId, const QString& appName) {
    std::shared_ptr<MlHostState> h;
    for (const auto& x : mlHosts_) if (q(x->host.id) == id) h = x;
    if (!h) return;
    ml::StreamConfig cfg;
    cfg.host = h->host;
    cfg.appId = appId;
    cfg.appName = s(appName);
    cfg.height = mlHeight();
    cfg.width = cfg.height == 720 ? 1280 : cfg.height == 1440 ? 2560 : cfg.height == 2160 ? 3840 : 1920;
    cfg.fps = mlFps();
    cfg.hdr = mlHdr();
    // Moonlight's default bitrate: 20 Mbit/s for 1080p60, scaled by the pixels per second (HDR a little more)
    const double scale = double(cfg.width) * cfg.height * cfg.fps / (1920.0 * 1080.0 * 60.0);
    cfg.bitrateKbps = int(std::clamp(20000.0 * std::pow(scale, 0.8) * (cfg.hdr ? 1.25 : 1.0), 5000.0, 150000.0));
    QSettings().setValue("moonlight/hosts/" + id + "/lastApp", appId);
    QSettings().setValue("moonlight/hosts/" + id + "/lastAppName", appName);
    psRun(L("Starting %1...", "Starter %1...").arg(appName), [cfg](QString& msg, bool& err) mutable {
        std::string e;
        // off (or asleep): woken first, when its network address is known, and given a minute to come up
        ml::Host info = cfg.host;
        if (!ml::serverInfo(cfg.host.address, info, e) && !cfg.host.mac.empty()) {
            if (!ml::wakeOnLan(cfg.host, e)) { msg = q(e); err = true; return; }
            bool up = false;
            for (int i = 0; i < 30 && !up; ++i) {
                std::this_thread::sleep_for(std::chrono::seconds(2));
                if (i % 5 == 4) ml::wakeOnLan(cfg.host, e);
                up = ml::serverInfo(cfg.host.address, info, e);
            }
            if (!up) { msg = q("The PC did not wake up: is Wake-on-LAN on in its BIOS and network card?"); err = true; return; }
            std::this_thread::sleep_for(std::chrono::seconds(3));   // (Sunshine just started)
        }
        if (!ml::launch(cfg, e)) { msg = q(e); err = true; }
    }, [this, id, appId, appName, hostName = q(h->host.name)] {
        if (psMessageError_) { psSay(translateMessage(psMessage_), true); return; }
        if (portal_) portal_->closeSession();
        if (!startCapture("ml:" + id, veyamux::CaptureMode{}, QStringLiteral("@ps"))) { psSay(status_, true); return; }
        const QString key = QString("ml:%1:%2").arg(id).arg(appId);
        rememberRemote(key, {{"service", "moonlight"}, {"tab", 1}, {"host", id}, {"appId", appId},
                             {"appName", appName}, {"title", appName}, {"sub", hostName}});
        // its box art from the PC, kept for the start screen
        std::shared_ptr<MlHostState> hs;
        for (const auto& x : mlHosts_) if (q(x->host.id) == id) hs = x;
        if (!hs) return;
        const QString file = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/covers/moonlight-" +
                             QString(id).remove(QRegularExpression("[^A-Za-z0-9-]")) + "-" + QString::number(appId) + ".png";
        std::thread([this, quit = psQuit_, host = hs->host, appId, file, key] {
            std::string png, e;
            if (!ml::appAsset(host, appId, png, e)) return;
            QDir().mkpath(QFileInfo(file).absolutePath());
            QFile f(file);
            if (!f.open(QIODevice::WriteOnly) || f.write(png.data(), qint64(png.size())) != qint64(png.size())) return;
            f.close();
            if (!quit->load()) quit->post(this, [this, key, file] { updateRemote(key, {{"image", QUrl::fromLocalFile(file).toString()}}); });
        }).detach();
    });
}

// Wake-on-LAN by hand (the button on an offline PC), then the PCs are asked again once it had time to start
void PlayerBridge::mlWake(const QString& id) {
    std::shared_ptr<MlHostState> h;
    for (const auto& x : mlHosts_) if (q(x->host.id) == id) h = x;
    if (!h) return;
    std::string e;
    if (!ml::wakeOnLan(h->host, e)) { psSay(translateMessage(q(e)), true); return; }
    psSay(L("Waking %1... (it shows as online when it is up)", "Vækker %1... (den vises som online, når den er oppe)").arg(q(h->host.name)), false);
    for (int s : {10, 20, 35, 60}) QTimer::singleShot(s * 1000, this, [this] { if (psBusy_.isEmpty()) mlRefresh(); });
}

void PlayerBridge::mlResume(const QString& id) {
    mlLoad();
    const int app = QSettings().value("moonlight/hosts/" + id + "/lastApp").toInt();
    if (app) mlPlay(id, app, QSettings().value("moonlight/hosts/" + id + "/lastAppName").toString());
}

void PlayerBridge::mlQuitApp(const QString& id) {
    std::shared_ptr<MlHostState> h;
    for (const auto& x : mlHosts_) if (q(x->host.id) == id) h = x;
    if (!h) return;
    const ml::Host host = h->host;
    psRun(L("Quitting the app on the PC...", "Lukker appen på pc'en..."), [host](QString& msg, bool& err) {
        std::string e;
        if (!ml::quitApp(host, e)) { msg = q(e); err = true; }
    }, [this] { mlRefresh(); });
}
