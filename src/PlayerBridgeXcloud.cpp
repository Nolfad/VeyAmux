// VeyAmux for Linux: the Qt side of Xbox Cloud: ungoogled-chromium (BrowserAddon.h) with Better xCloud and VeyAmux's
// bridge (xcloud/extension), headless, its tab as the source "xc:<token>" (Xcloud.h). The browser keeps its own profile
// (the Microsoft sign-in) under ~/.local/share/VeyAmux/xcloud/profile; VeyAmux keeps nothing of the account.
#include "PlayerBridge.h"
#include "BrowserAddon.h"
#include "Xcloud.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QTimer>
#include <QProcess>
#include <QScreen>
#include <QSettings>

#include <thread>

namespace {
QString xcDir() { return QDir::homePath() + "/.local/share/VeyAmux/xcloud"; }
constexpr const char* kPlayUrl = "https://www.xbox.com/play";
}

void PlayerBridge::xcSet(const QString& state, const QString& message) {
    xcState_ = state;
    xcMessage_ = message;
    emit xcChanged();
}

void PlayerBridge::xcOpen() {
    if (xcState_ == "installing" || xcState_ == "signIn") return;
    xcSet(browseraddon::chromePath().isEmpty() ? "missing" : "ready", xcMessage_);
}

void PlayerBridge::xcInstall() {
    if (xcState_ == "installing") return;
    xcProgress_ = 0;
    xcSet("installing");
    std::thread([this, quit = psQuit_] {
        const auto r = browseraddon::install([this, quit](int p) {
            if (!quit->load()) quit->post(this, [this, p] { xcProgress_ = p; emit xcChanged(); });
        });
        if (quit->load()) return;
        quit->post(this, [this, r] { xcSet(r.ok ? "ready" : "missing", r.ok ? QString() : translateMessage(r.message)); });
    }).detach();
}

// The extension, written out fresh for every start: Better xCloud, the bridge, and config.js with this start's port and
// token (port 0: the bridge stays off, for the visible sign-in window)
bool PlayerBridge::xcWriteExtension(int port, const QString& token, QString& dir, bool signin) {
    dir = xcDir() + "/extension";
    QDir(dir).removeRecursively();
    QDir().mkpath(dir);
    for (const auto& [from, to] : {std::pair<QString, QString>{":/xcloud/extension/manifest.json", "manifest.json"},
                                   {":/xcloud/extension/veyamux.js", "veyamux.js"},
                                   {":/xcloud/extension/rules.json", "rules.json"},
                                   {":/third_party/better-xcloud/better-xcloud.user.js", "better-xcloud.user.js"}})
        if (!QFile::copy(from, dir + "/" + to)) return false;
    QFile cfg(dir + "/config.js");
    if (!cfg.open(QIODevice::WriteOnly)) return false;
    QByteArray js = "window.BX_FLAGS = {CheckForUpdate: false};\n";
    if (port > 0) {
        js += "window.__veyamux = {port: " + QByteArray::number(port) + ", token: \"" + token.toLatin1() + "\", width: 1920, height: 1080" +
              (signin ? QByteArray(", signin: true") : QByteArray()) + "};\n";
        // headless Chromium names itself HeadlessChrome in the client hints: the page sees a plain Chromium
        js += "(() => { try { const d = navigator.userAgentData; if (!d || !d.brands.some(b => /Headless/.test(b.brand))) return;\n"
              "  const brands = d.brands.map(b => ({brand: b.brand.replace('HeadlessChrome', 'Chromium'), version: b.version}));\n"
              "  const fake = {brands, mobile: false, platform: d.platform, getHighEntropyValues: (h) => d.getHighEntropyValues(h).then(v => Object.assign(v, {brands})),\n"
              "                toJSON: () => ({brands, mobile: false, platform: d.platform})};\n"
              "  Object.defineProperty(Navigator.prototype, 'userAgentData', {get: () => fake, configurable: true}); } catch (e) {} })();\n";
    }
    cfg.write(js);
    return true;
}

// the browser's environment: VeyAmux's own Vulkan / frame-generation settings stay out of it
static QProcessEnvironment browserEnv() {
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("DISABLE_LSFGVK", "1");
    env.insert("DISABLE_MANGOHUD", "1");
    env.insert("DISABLE_VKBASALT", "1");
    for (const char* k : {"LSFGVK_PROFILE", "LSFGVK_CONFIG", "LSFG_PROCESS", "VK_ADD_LAYER_PATH", "VK_INSTANCE_LAYERS", "VK_LOADER_LAYERS_ENABLE", "ENABLE_VKBASALT"})
        env.remove(k);
    return env;
}

QStringList PlayerBridge::xcCommonArgs() const {
    // (VEYAMUX_XCLOUD_ARGS: more arguments for the browser, e.g. --no-sandbox in a test container running as root)
    return QProcess::splitCommand(qEnvironmentVariable("VEYAMUX_XCLOUD_ARGS")) + QStringList{"--user-data-dir=" + xcDir() + "/profile", "--no-first-run", "--no-default-browser-check",
            // (xbox.com is a public site connecting to VeyAmux on 127.0.0.1: no Local Network Access prompt, nobody could answer it)
            "--disable-features=DisableLoadExtensionCommandLineSwitch,LocalNetworkAccessChecks,LocalNetworkAccessChecksWebSockets,"
            "LocalNetworkAccessChecksWebRTC,BlockInsecurePrivateNetworkRequests,PrivateNetworkAccessSendPreflights,PrivateNetworkAccessRespectPreflightResults", "--autoplay-policy=no-user-gesture-required",
            "--password-store=basic"};
}

void PlayerBridge::xcStopBrowser() {
    if (!xcBrowser_) return;
    xcStopping_ = true;
    xcBrowser_->terminate();
    if (!xcBrowser_->waitForFinished(3000)) xcBrowser_->kill();
    xcStopping_ = false;
}

void PlayerBridge::xcSignIn() {
    const QString chrome = browseraddon::chromePath();
    if (chrome.isEmpty()) { xcSet("missing"); return; }
    if (engine_.isOpen() && veyamux::CaptureSource::isXcloud(curDevice_.toStdString())) closeMedia();
    xcStopBrowser();
    int port = 0;
    std::string token, err;
    if (!veyamux::xcloud::listen(port, token, err)) port = 0;   // (then the window just stays until it is closed)
    QString ext;
    if (!xcWriteExtension(port, QString::fromStdString(token), ext, true)) { xcSet("ready", L("Could not prepare the browser", "Kunne ikke gøre browseren klar")); return; }
    xcWatchPage();
    if (!xcBrowser_) {
        xcBrowser_ = new QProcess(this);
        xcBrowser_->setProcessChannelMode(QProcess::ForwardedErrorChannel);
        xcBrowser_->setProcessEnvironment(browserEnv());
        connect(xcBrowser_, &QProcess::finished, this, [this](int code, QProcess::ExitStatus st) {
            qInfo("xcloud: the browser ended (code %d%s)", code, st == QProcess::CrashExit ? ", crashed" : "");
            if (xcState_ == "signIn") xcSet("ready");
            else if (!xcStopping_) veyamux::xcloud::browserExited("Xbox Cloud's browser closed");
        });
    }
    xcBrowser_->start(chrome, xcCommonArgs() + QStringList{"--load-extension=" + ext, "--app=" + QString(kPlayUrl)});
    xcSet("signIn");
}

// what the page reports: where it is and how its capture goes (logged; a sign-in page is told in the window), and the
// sign-in window's "signed in" (closed, and the game view started in VeyAmux)
void PlayerBridge::xcWatchPage() {
    veyamux::xcloud::setStateCallback([this, quit = psQuit_](const std::string& json) {
        if (quit->load()) return;
        quit->post(this, [this, json] {
            const QJsonObject o = QJsonDocument::fromJson(QByteArray::fromStdString(json)).object();
            if (o.value("signedIn").toBool()) {
                if (xcState_ != "signIn") return;
                qInfo("xcloud: signed in; the sign-in window closes and Xbox Cloud opens in VeyAmux");
                xcStopBrowser();
                xcPlay();
                return;
            }
            const QJsonObject st = o.value("state").toObject();
            const QString url = st.value("url").toString(), capture = st.value("capture").toString();
            qInfo("xcloud: page %s \"%s\", capture %s, focus %d %s, controller: %d messages, %d polls by the page, direct %d",
                  qPrintable(url), qPrintable(st.value("title").toString().left(120)), qPrintable(capture), st.value("focus").toBool(),
                  qPrintable(st.value("visible").toString()), st.value("padMessages").toInt(), st.value("padPolls").toInt(), st.value("direct").toBool());
            if (xcState_ == "signIn") return;   // (the sign-in window: only logged)
            if (url.startsWith("login.") || url.contains("/auth/") || url.startsWith("account."))
                xcSet(xcState_, L("Xbox asks for a sign-in: press \"Sign in\" first, then Play again",
                                  "Xbox beder om login: tryk først på \"Log ind\", og tryk så Spil igen"));
            else if (capture.startsWith("failed"))
                xcSet(xcState_, L("The browser could not capture the Xbox page (%1)", "Browseren kunne ikke optage Xbox-siden (%1)").arg(capture));
            else if (!xcMessage_.isEmpty() && capture == "running")
                xcSet(xcState_, {});
        });
    });
}

void PlayerBridge::xcPlay() {
    const QString chrome = browseraddon::chromePath();
    if (chrome.isEmpty()) { xcSet("missing"); return; }
    if (engine_.isOpen()) closeMedia();   // (its closing would otherwise stop the browser started below)
    xcStopBrowser();
    int port = 0;
    std::string token, err;
    if (!veyamux::xcloud::listen(port, token, err)) { xcSet("ready", translateMessage(QString::fromStdString(err))); return; }
    QString ext;
    if (!xcWriteExtension(port, QString::fromStdString(token), ext)) { xcSet("ready", L("Could not prepare the browser", "Kunne ikke gøre browseren klar")); return; }
    if (!xcBrowser_) {
        xcBrowser_ = new QProcess(this);
        xcBrowser_->setProcessChannelMode(QProcess::ForwardedErrorChannel);
        xcBrowser_->setProcessEnvironment(browserEnv());
        connect(xcBrowser_, &QProcess::finished, this, [this](int code, QProcess::ExitStatus st) {
            qInfo("xcloud: the browser ended (code %d%s)", code, st == QProcess::CrashExit ? ", crashed" : "");
            if (xcState_ == "signIn") xcSet("ready");
            else if (!xcStopping_) veyamux::xcloud::browserExited("Xbox Cloud's browser closed");
        });
    }
    // headless (nothing on screen), sound muted (the bridge sends the game's sound to VeyAmux), a 1920x1080 page, and
    // the tab capture accepted without a dialog; never throttled although nothing shows it
    const QStringList args = xcCommonArgs() + QStringList{
        "--headless=new", "--mute-audio", "--auto-accept-this-tab-capture", "--window-size=1920,1080", "--screen-info={0,0 2560x1440}",
        "--load-extension=" + ext, "--disable-background-timer-throttling", "--disable-renderer-backgrounding",
        "--disable-backgrounding-occluded-windows",
        "--user-agent=Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/154.0.0.0 Safari/537.36",
        "--app=" + QString(kPlayUrl)};
    xcWatchPage();
    qInfo("xcloud: starting the browser (%s)", qPrintable(QFileInfo(chrome).absolutePath().section('/', -1)));
    xcBrowser_->start(chrome, args);
    if (!xcBrowser_->waitForStarted(5000)) { xcSet("ready", L("The browser could not start", "Browseren kunne ikke starte")); return; }
    // the page's bridge never reported: the extension did not run (or the page never loaded)
    QTimer::singleShot(25000, this, [this, b = QPointer<QProcess>(xcBrowser_)] {
        if (!b || b->state() != QProcess::Running || !veyamux::CaptureSource::isXcloud(curDevice_.toStdString())) return;
        if (veyamux::xcloud::everConnected()) return;
        qWarning("xcloud: the page's bridge never connected in 25 s (the extension did not run, or xbox.com did not load)");
        xcSet(xcState_, L("The Xbox page did not answer: check the internet connection, or press \"Sign in\" and check that xbox.com/play opens",
                          "Xbox-siden svarede ikke: tjek internetforbindelsen, eller tryk \"Log ind\" og se om xbox.com/play åbner"));
    });
    if (portal_) portal_->closeSession();
    xcSet("ready");
    if (!startCapture("xc:" + QString::fromStdString(token), veyamux::CaptureMode{}, QStringLiteral("@ps"))) {
        xcStopBrowser();
        xcSet("ready", status_);
    }
}
