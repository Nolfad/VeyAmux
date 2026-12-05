// VeyAmux for Linux: streaming services (Netflix, Prime Video, Disney+, HBO Max) in VeyAmux's browser.
//
// The service's page runs in ungoogled-chromium (the Xbox Cloud add-on's browser) with its own profile, without a
// window; its tab's picture and sound come to VeyAmux through the same tab bridge as Xbox Cloud (xcloud/web), so the
// film gets VeyAmux's upscaling and processing. Input goes the other way as trusted browser input over Chromium's
// DevTools pipe (--remote-debugging-pipe, fd 3 / 4): the mouse and touch on the picture, the keyboard, and the
// controller as keys.
//
// Protected video needs Widevine. VeyAmux never ships it: it uses the user's own copy from Chrome, Firefox, Brave
// or Chromium on this computer, copied into the browser's folder where Chromium looks for it.
//
// What the services allow: shown only. Nothing of it is recorded, kept for a replay, streamed, sent to OBS or saved
// as a screenshot (PlayerBridge::setProtectedSource).
#include "BrowserAddon.h"
#include "CaptureSource.h"
#include "PlayerBridge.h"
#include "Xcloud.h"

#include <QDir>
#include <QScreen>
#include <QQuickWindow>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSettings>
#include <QSocketNotifier>
#include <QTimer>
#include <QVersionNumber>

#include <fcntl.h>
#include <unistd.h>

namespace {

QString L(const char* en, const char* da) { return QSettings().value("ui/lang").toString() == "da" ? QString::fromUtf8(da) : QString::fromUtf8(en); }

struct Service { const char* id; const char* name; const char* url; };
const Service kServices[] = {
    {"netflix", "Netflix", "https://www.netflix.com/browse"},
    {"prime", "Prime Video", "https://www.primevideo.com/"},
    {"disney", "Disney+", "https://www.disneyplus.com/"},
    {"max", "HBO Max", "https://play.hbomax.com/"},
};
const Service* serviceById(const QString& id) {
    for (const Service& s : kServices) if (id == QLatin1String(s.id)) return &s;
    return nullptr;
}

QString webDir() { return QDir::homePath() + "/.local/share/VeyAmux/web"; }

// ---- Widevine: the user's own copy
struct Cdm { QString dir; QString version; };   // dir holds manifest.json and libwidevinecdm.so (somewhere below)

QString cdmLibrary(const QString& dir) {
    for (const QString& rel : {QStringLiteral("_platform_specific/linux_x64/libwidevinecdm.so"), QStringLiteral("libwidevinecdm.so")})
        if (QFileInfo::exists(dir + "/" + rel)) return dir + "/" + rel;
    return {};
}
QString cdmVersion(const QString& dir) {
    QFile f(dir + "/manifest.json");
    if (!f.open(QIODevice::ReadOnly)) return {};
    return QJsonDocument::fromJson(f.readAll()).object().value("version").toString();
}

Cdm findCdm() {
    const QString h = QDir::homePath();
    QStringList dirs = {"/opt/google/chrome/WidevineCdm", "/opt/google/chrome-beta/WidevineCdm", "/opt/google/chrome-unstable/WidevineCdm",
                        "/usr/lib/chromium/WidevineCdm", "/usr/lib64/chromium-browser/WidevineCdm", "/usr/lib/chromium-browser/WidevineCdm",
                        "/opt/brave.com/brave/WidevineCdm",
                        "/var/lib/flatpak/app/com.google.Chrome/current/active/files/extra/WidevineCdm",
                        h + "/.local/share/flatpak/app/com.google.Chrome/current/active/files/extra/WidevineCdm"};
    // the component updater's copies (Chrome, Chromium, Brave) and Firefox's plug-in folder: one folder per version
    const QStringList parents = {h + "/.config/google-chrome/WidevineCdm", h + "/.config/chromium/WidevineCdm",
                                 h + "/.config/BraveSoftware/Brave-Browser/WidevineCdm",
                                 h + "/.var/app/com.google.Chrome/config/google-chrome/WidevineCdm",
                                 h + "/.var/app/com.brave.Browser/config/BraveSoftware/Brave-Browser/WidevineCdm",
                                 h + "/.var/app/org.chromium.Chromium/config/chromium/WidevineCdm"};
    for (const QString& p : parents)
        for (const QString& v : QDir(p).entryList(QDir::Dirs | QDir::NoDotAndDotDot)) dirs << p + "/" + v;
    for (const QString& ff : {h + "/.mozilla/firefox", h + "/.config/mozilla/firefox", h + "/.var/app/org.mozilla.firefox/.mozilla/firefox",
                              h + "/.var/app/org.mozilla.firefox/config/mozilla/firefox", h + "/snap/firefox/common/.mozilla/firefox"})
        for (const QString& prof : QDir(ff).entryList(QDir::Dirs | QDir::NoDotAndDotDot))
            for (const QString& v : QDir(ff + "/" + prof + "/gmp-widevinecdm").entryList(QDir::Dirs | QDir::NoDotAndDotDot))
                dirs << ff + "/" + prof + "/gmp-widevinecdm/" + v;
    Cdm best;
    for (const QString& d : dirs) {
        if (cdmLibrary(d).isEmpty()) continue;
        const QString v = cdmVersion(d);
        if (v.isEmpty()) continue;
        if (best.dir.isEmpty() || QVersionNumber::fromString(v) > QVersionNumber::fromString(best.version)) best = {d, v};
    }
    return best;
}

// where ungoogled-chromium looks for a bundled CDM: WidevineCdm next to its executable
QString installedCdmDir() {
    const QString chrome = browseraddon::chromePath();
    return chrome.isEmpty() ? QString() : QFileInfo(chrome).absolutePath() + "/WidevineCdm";
}

bool copyCdm(const Cdm& from, QString& error) {
    const QString to = installedCdmDir();
    if (to.isEmpty()) { error = "VeyAmux's browser is not installed"; return false; }
    QDir(to).removeRecursively();
    QDir().mkpath(to + "/_platform_specific/linux_x64");
    if (!QFile::copy(from.dir + "/manifest.json", to + "/manifest.json") ||
        !QFile::copy(cdmLibrary(from.dir), to + "/_platform_specific/linux_x64/libwidevinecdm.so")) {
        error = "Widevine could not be copied";
        return false;
    }
    QFile::setPermissions(to + "/_platform_specific/linux_x64/libwidevinecdm.so", QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner | QFile::ReadGroup | QFile::ReadOther);
    return true;
}

// the browser's environment: VeyAmux's own Vulkan / frame-generation settings stay out of it (as Xbox Cloud's)
QProcessEnvironment webEnv() {
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("DISABLE_LSFGVK", "1");
    env.remove("AFMF_ENABLE"); env.insert("DISABLE_AFMF", "1");
    env.insert("DISABLE_MANGOHUD", "1");
    env.insert("DISABLE_VKBASALT", "1");
    for (const char* k : {"LSFGVK_PROFILE", "LSFGVK_CONFIG", "LSFG_PROCESS", "VK_ADD_LAYER_PATH", "VK_INSTANCE_LAYERS", "VK_LOADER_LAYERS_ENABLE", "ENABLE_VKBASALT"})
        env.remove(k);
    return env;
}

}  // namespace

// ------------------------------------------------------------------ state

QVariantList PlayerBridge::webServices() const {
    QVariantList out;
    for (const Service& s : kServices) out << QVariantMap{{"id", s.id}, {"name", s.name}};
    return out;
}

bool PlayerBridge::webActive() const { return engine_.isOpen() && curDevice_.startsWith(QLatin1String("web:")); }

void PlayerBridge::webSet(const QString& state, const QString& message) {
    webState_ = state;
    webMessage_ = message;
    if (!message.isEmpty()) qInfo("Streaming: %s", qPrintable(message));
    emit webChanged();
}

// the tab opened: is the browser there, is Widevine ready (copied in from the user's own browser when found)
void PlayerBridge::webOpen() {
    if (browseraddon::chromePath().isEmpty()) { webSet("needBrowser"); return; }
    const QString lib = installedCdmDir() + "/_platform_specific/linux_x64/libwidevinecdm.so";
    if (QFileInfo::exists(lib)) { webSet(webState_ == "signIn" || webState_ == "starting" ? webState_ : "ready", webMessage_); return; }
    const Cdm c = findCdm();
    if (c.dir.isEmpty()) { webSet("noWidevine"); return; }
    QString e;
    if (!copyCdm(c, e)) { webSet("noWidevine", e); return; }
    qInfo("Streaming: Widevine %s from %s", qPrintable(c.version), qPrintable(c.dir.section('/', 0, -1).replace(QDir::homePath(), "~")));
    webSet("ready");
}

// ------------------------------------------------------------------ the browser

void PlayerBridge::webStopBrowser() {
    if (cdpNote_) { cdpNote_->setEnabled(false); cdpNote_->deleteLater(); cdpNote_ = nullptr; }
    if (cdpWrite_ >= 0) { ::close(cdpWrite_); cdpWrite_ = -1; }
    if (cdpRead_ >= 0) { ::close(cdpRead_); cdpRead_ = -1; }
    cdpSession_.clear();
    cdpCalls_.clear();
    cdpBuf_.clear();
    if (!webBrowser_) return;
    webStopping_ = true;
    webBrowser_->terminate();
    if (!webBrowser_->waitForFinished(3000)) webBrowser_->kill();
    webStopping_ = false;
    webBrowser_->deleteLater();
    webBrowser_ = nullptr;
}

// starts the browser: visible (sign in, or anything the page wants first) or without a window, its tab streamed to
// VeyAmux
bool PlayerBridge::webStartBrowser(const QString& url, bool visible, int port, const QString& token) {
    webStopBrowser();
    const QString chrome = browseraddon::chromePath();
    if (chrome.isEmpty()) return false;
    // the extension: config.js (port and token; headless Chromium's client hints shown as plain Chromium) and the bridge
    const QString ext = webDir() + "/extension";
    QDir(ext).removeRecursively();
    QDir().mkpath(ext);
    if (!QFile::copy(":/xcloud/web/manifest.json", ext + "/manifest.json") || !QFile::copy(":/xcloud/web/tabcast.js", ext + "/tabcast.js")) return false;
    QFile cfg(ext + "/config.js");
    if (!cfg.open(QIODevice::WriteOnly)) return false;
    QByteArray js;
    if (port > 0) {
        js += "window.__veyamux = {port: " + QByteArray::number(port) + ", token: \"" + token.toLatin1() + "\", width: 1920, height: 1080};\n";
        js += "(() => { try { const d = navigator.userAgentData; if (!d || !d.brands.some(b => /Headless/.test(b.brand))) return;\n"
              "  const brands = d.brands.map(b => ({brand: b.brand.replace('HeadlessChrome', 'Chromium'), version: b.version}));\n"
              "  const fake = {brands, mobile: false, platform: d.platform, getHighEntropyValues: (h) => d.getHighEntropyValues(h).then(v => Object.assign(v, {brands})),\n"
              "                toJSON: () => ({brands, mobile: false, platform: d.platform})};\n"
              "  Object.defineProperty(Navigator.prototype, 'userAgentData', {get: () => fake, configurable: true}); } catch (e) {} })();\n";
    }
    cfg.write(js);
    cfg.close();

    QStringList args = QProcess::splitCommand(qEnvironmentVariable("VEYAMUX_XCLOUD_ARGS")) + QStringList{
        "--user-data-dir=" + webDir() + "/profile", "--no-first-run", "--no-default-browser-check", "--password-store=basic",
        "--enable-logging=stderr", "--log-level=0", "--load-extension=" + ext,
        "--disable-features=DisableLoadExtensionCommandLineSwitch,LocalNetworkAccessChecks,LocalNetworkAccessChecksWebSockets,"
        "BlockInsecurePrivateNetworkRequests,PrivateNetworkAccessSendPreflights,PrivateNetworkAccessRespectPreflightResults",
        "--autoplay-policy=no-user-gesture-required", "--window-size=1920,1080"};
    if (visible) args << "--app=" + url;
    else
        args << "--headless=new" << "--auto-accept-this-tab-capture" << "--screen-info={0,0 2560x1440}" << "--disable-background-timer-throttling"
             << "--disable-renderer-backgrounding" << "--disable-backgrounding-occluded-windows" << "--remote-debugging-pipe"
             << "--user-agent=Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/154.0.0.0 Safari/537.36"
             << "--app=" + url;

    webBrowser_ = new QProcess(this);
    webBrowser_->setProcessEnvironment(webEnv());
    webBrowser_->setProcessChannelMode(QProcess::SeparateChannels);
    webBrowser_->setStandardOutputFile(QProcess::nullDevice());
    webBrowser_->setReadChannel(QProcess::StandardError);
    // the DevTools pipe: Chromium reads commands from fd 3 and answers on fd 4
    int toChrome[2] = {-1, -1}, fromChrome[2] = {-1, -1};
    if (!visible) {
        if (::pipe2(toChrome, O_CLOEXEC) != 0 || ::pipe2(fromChrome, O_CLOEXEC) != 0) return false;
        const int r = toChrome[0], w = fromChrome[1];
        webBrowser_->setChildProcessModifier([r, w] { ::dup2(r, 3); ::dup2(w, 4); });
    }
    connect(webBrowser_, &QProcess::readyReadStandardError, this, [this, b = webBrowser_] {
        while (b->canReadLine()) {
            const QString l = QString::fromUtf8(b->readLine()).trimmed();
            if (const int at = l.indexOf(QLatin1String("veyamux: ")); at >= 0 && l.contains(QLatin1String("CONSOLE")))
                qInfo("Streaming: page: %s", qPrintable(l.mid(at + 9).section(QLatin1String("\", source:"), 0, 0).left(300)));
            else if ((l.contains(QLatin1String(":ERROR:")) || l.contains(QLatin1String(":FATAL:"))) && !l.contains(QLatin1String("dbus/")) &&
                     ++webBrowserLines_ <= 150)
                qInfo("Streaming: browser: %s", qPrintable(l.left(400)));
        }
    });
    connect(webBrowser_, &QProcess::finished, this, [this, b = webBrowser_, visible](int code, QProcess::ExitStatus st) {
        qInfo("Streaming: the browser ended (code %d%s)", code, st == QProcess::CrashExit ? ", crashed" : "");
        if (b != webBrowser_ || webStopping_) return;
        if (visible) { webSet("ready"); return; }
        veyamux::xcloud::browserExited("The streaming service's browser closed");
    });
    webBrowserLines_ = 0;
    webBrowser_->start(chrome, args);
    if (!visible) {
        ::close(toChrome[0]);
        ::close(fromChrome[1]);
        cdpWrite_ = toChrome[1];
        cdpRead_ = fromChrome[0];
        ::fcntl(cdpRead_, F_SETFL, ::fcntl(cdpRead_, F_GETFL) | O_NONBLOCK);
        cdpNote_ = new QSocketNotifier(cdpRead_, QSocketNotifier::Read, this);
        connect(cdpNote_, &QSocketNotifier::activated, this, [this] { cdpReadAll(); });
    }
    if (!webBrowser_->waitForStarted(5000)) return false;
    return true;
}

// ---- the DevTools pipe: JSON messages ended by a NUL
void PlayerBridge::cdpSend(const QString& method, const QJsonObject& params, std::function<void(const QJsonObject&)> done, bool session) {
    if (cdpWrite_ < 0) return;
    const int id = ++cdpSeq_;
    QJsonObject m{{"id", id}, {"method", method}, {"params", params}};
    if (session) {
        if (cdpSession_.isEmpty()) return;
        m.insert("sessionId", cdpSession_);
    }
    if (done) cdpCalls_.insert(id, std::move(done));
    QByteArray b = QJsonDocument(m).toJson(QJsonDocument::Compact);
    b.append('\0');
    const char* p = b.constData();
    qsizetype left = b.size();
    while (left > 0) {
        const ssize_t n = ::write(cdpWrite_, p, size_t(left));
        if (n <= 0) { if (errno == EINTR) continue; return; }
        p += n; left -= n;
    }
}

void PlayerBridge::cdpReadAll() {
    char buf[65536];
    for (;;) {
        const ssize_t n = ::read(cdpRead_, buf, sizeof buf);
        if (n <= 0) break;
        cdpBuf_.append(buf, n);
    }
    qsizetype at;
    while ((at = cdpBuf_.indexOf('\0')) >= 0) {
        const QJsonObject m = QJsonDocument::fromJson(cdpBuf_.left(at)).object();
        cdpBuf_.remove(0, at + 1);
        if (m.contains("id")) {
            const auto it = cdpCalls_.find(m.value("id").toInt());
            if (it != cdpCalls_.end()) { auto f = std::move(it.value()); cdpCalls_.erase(it); f(m); }
        } else if (m.value("method").toString() == "Target.detachedFromTarget") {
            cdpSession_.clear();
        }
    }
    if (cdpSession_.isEmpty() && !cdpAttaching_) QTimer::singleShot(500, this, [this] { cdpAttach(); });
}

// the page's tab, for the input
void PlayerBridge::cdpAttach() {
    if (cdpWrite_ < 0 || cdpAttaching_ || !cdpSession_.isEmpty()) return;
    cdpAttaching_ = true;
    cdpSend("Target.getTargets", {}, [this](const QJsonObject& r) {
        QString target;
        for (const QJsonValue& v : r.value("result").toObject().value("targetInfos").toArray())
            if (v.toObject().value("type").toString() == "page") { target = v.toObject().value("targetId").toString(); break; }
        if (target.isEmpty()) { cdpAttaching_ = false; return; }
        cdpSend("Target.attachToTarget", {{"targetId", target}, {"flatten", true}}, [this](const QJsonObject& a) {
            cdpAttaching_ = false;
            cdpSession_ = a.value("result").toObject().value("sessionId").toString();
            if (!cdpSession_.isEmpty()) qInfo("Streaming: input to the page is ready");
        }, false);
    }, false);
}

// ------------------------------------------------------------------ sign in, play

void PlayerBridge::webSignIn(const QString& id) {
    const Service* s = serviceById(id);
    if (!s) return;
    if (webActive()) closeMedia();
    if (!webStartBrowser(QString::fromUtf8(s->url), true, 0, {})) { webSet("ready", L("The browser could not start", "Browseren kunne ikke starte")); return; }
    webSet("signIn", L("Sign in in the window, then close it", "Log ind i vinduet, og luk det bagefter"));
}

void PlayerBridge::webPlay(const QString& id) {
    const Service* s = serviceById(id);
    if (!s) return;
    if (QFileInfo::exists(installedCdmDir() + "/_platform_specific/linux_x64/libwidevinecdm.so") == false) { webOpen(); if (webState_ != "ready") return; }
    if (engine_.isOpen()) closeMedia();
    int port = 0;
    std::string token, err;
    if (!veyamux::xcloud::listen(port, token, err)) { webSet("ready", translateMessage(QString::fromStdString(err))); return; }
    veyamux::xcloud::setStateCallback([this, quit = psQuit_](const std::string& json) {
        if (quit->load()) return;
        quit->post(this, [json] {
            const QJsonObject o = QJsonDocument::fromJson(QByteArray::fromStdString(json)).object();
            if (o.contains("event")) qInfo("Streaming: page: %s", qPrintable(o.value("event").toString()));
            else if (o.contains("state")) qInfo("Streaming: page %s, capture %s%s", qPrintable(o.value("state").toString()), qPrintable(o.value("capture").toString()),
                                                 qPrintable(o.value("video").toString().isEmpty() ? QString() : ", video " + o.value("video").toString()));
        });
    });
    qInfo("Streaming: starting %s", s->name);
    if (!webStartBrowser(QString::fromUtf8(s->url), false, port, QString::fromStdString(token))) {
        veyamux::xcloud::stopListening();
        webSet("ready", L("The browser could not start", "Browseren kunne ikke starte"));
        return;
    }
    webService_ = id;
    QTimer::singleShot(1500, this, [this] { cdpAttach(); });
    if (portal_) portal_->closeSession();
    setProtectedSource(true);
    if (!startCapture("web:" + QString::fromStdString(token), veyamux::CaptureMode{}, QStringLiteral("@ps"))) {
        webStopBrowser();
        veyamux::xcloud::stopListening();
        setProtectedSource(false);
        webSet("ready", status_);
        return;
    }
    webSet("ready");
}

// (the closing handler: the browser ends with the stream)
void PlayerBridge::webClosed() {
    webStopBrowser();
    webService_.clear();
    setProtectedSource(false);
}

// ------------------------------------------------------------------ input

// the mouse / touch on the picture: x / y 0..1 of the page (1920 x 1080)
void PlayerBridge::webMouse(const QString& type, double x, double y) {
    if (!webActive() || cdpSession_.isEmpty()) return;
    webMouseX_ = std::clamp(x, 0.0, 1.0) * 1920.0;
    webMouseY_ = std::clamp(y, 0.0, 1.0) * 1080.0;
    QJsonObject p{{"type", type == "down" ? "mousePressed" : type == "up" ? "mouseReleased" : "mouseMoved"},
                  {"x", webMouseX_}, {"y", webMouseY_}, {"button", type == "move" ? (webMouseDown_ ? "left" : "none") : "left"},
                  {"buttons", (type == "down" || (type == "move" && webMouseDown_)) ? 1 : 0}, {"clickCount", type == "move" ? 0 : 1}};
    if (type == "down") webMouseDown_ = true;
    if (type == "up") webMouseDown_ = false;
    cdpSend("Input.dispatchMouseEvent", p);
}

void PlayerBridge::webWheel(double dy) {
    if (!webActive() || cdpSession_.isEmpty()) return;
    cdpSend("Input.dispatchMouseEvent", {{"type", "mouseWheel"}, {"x", webMouseX_}, {"y", webMouseY_}, {"deltaX", 0}, {"deltaY", dy}});
}

namespace {
// Qt key -> DOM key, code and Windows key code
struct KeyInfo { const char* key; const char* code; int vk; };
bool keyInfo(int k, KeyInfo& out) {
    switch (k) {
    case Qt::Key_Left: out = {"ArrowLeft", "ArrowLeft", 37}; return true;
    case Qt::Key_Right: out = {"ArrowRight", "ArrowRight", 39}; return true;
    case Qt::Key_Up: out = {"ArrowUp", "ArrowUp", 38}; return true;
    case Qt::Key_Down: out = {"ArrowDown", "ArrowDown", 40}; return true;
    case Qt::Key_Return: case Qt::Key_Enter: out = {"Enter", "Enter", 13}; return true;
    case Qt::Key_Escape: out = {"Escape", "Escape", 27}; return true;
    case Qt::Key_Backspace: out = {"Backspace", "Backspace", 8}; return true;
    case Qt::Key_Tab: out = {"Tab", "Tab", 9}; return true;
    case Qt::Key_Space: out = {" ", "Space", 32}; return true;
    case Qt::Key_PageUp: out = {"PageUp", "PageUp", 33}; return true;
    case Qt::Key_PageDown: out = {"PageDown", "PageDown", 34}; return true;
    case Qt::Key_Delete: out = {"Delete", "Delete", 46}; return true;
    }
    return false;
}
}  // namespace

// a key from VeyAmux's window (or the controller): to the page as the browser's own input
void PlayerBridge::webKey(int key, const QString& text, bool down) {
    if (!webActive() || cdpSession_.isEmpty()) return;
    KeyInfo ki{};
    if (keyInfo(key, ki)) {
        QJsonObject p{{"type", down ? "rawKeyDown" : "keyUp"}, {"key", ki.key}, {"code", ki.code}, {"windowsVirtualKeyCode", ki.vk}};
        if (down && key == Qt::Key_Space) { p.insert("type", "keyDown"); p.insert("text", " "); }
        if (down && (key == Qt::Key_Return || key == Qt::Key_Enter)) { p.insert("type", "keyDown"); p.insert("text", "\r"); }
        cdpSend("Input.dispatchKeyEvent", p);
        return;
    }
    if (text.isEmpty() || !text.at(0).isPrint()) return;
    const QChar c = text.at(0);
    const int vk = c.isLetter() ? c.toUpper().unicode() : c.isDigit() ? c.unicode() : 0;
    const QString code = c.isLetter() ? "Key" + QString(c.toUpper()) : c.isDigit() ? "Digit" + QString(c) : QString();
    QJsonObject p{{"type", down ? "keyDown" : "keyUp"}, {"key", QString(c)}, {"code", code}, {"windowsVirtualKeyCode", vk}};
    if (down) p.insert("text", QString(c));
    cdpSend("Input.dispatchKeyEvent", p);
}

// the controller as keys (the services' own TV-like keyboard steering): D-pad = arrows, A = Enter, B = Escape,
// X = Space (play / pause), LB / RB = back / forward 10 s (the arrows in the player), Y = F (full screen in the player)
void PlayerBridge::webPad(quint32 buttons) {
    if (!webActive()) return;
    constexpr quint32 kCross = 1u << 0, kCircle = 1u << 1, kSquare = 1u << 2, kTriangle = 1u << 3, kLeft = 1u << 4,
                      kRight = 1u << 5, kUp = 1u << 6, kDown = 1u << 7, kL1 = 1u << 8, kR1 = 1u << 9;
    const quint32 changed = buttons ^ webPadLast_;
    webPadLast_ = buttons;
    const struct { quint32 bit; int key; const char* text; } map[] = {
        {kUp, Qt::Key_Up, ""}, {kDown, Qt::Key_Down, ""}, {kLeft, Qt::Key_Left, ""}, {kRight, Qt::Key_Right, ""},
        {kCross, Qt::Key_Return, ""}, {kCircle, Qt::Key_Escape, ""}, {kSquare, Qt::Key_Space, ""},
        {kL1, Qt::Key_Left, ""}, {kR1, Qt::Key_Right, ""}, {kTriangle, Qt::Key_F, "f"}};
    for (const auto& m : map)
        if (changed & m.bit) webKey(m.key, QString::fromLatin1(m.text), (buttons & m.bit) != 0);
}
