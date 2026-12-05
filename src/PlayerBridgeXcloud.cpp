// VeyAmux for Linux: the Qt side of Xbox Cloud: ungoogled-chromium (BrowserAddon.h) with Better xCloud and VeyAmux's
// bridge (xcloud/extension), headless, its tab as the source "xc:<token>" (Xcloud.h). The browser keeps its own profile
// (the Microsoft sign-in) under ~/.local/share/VeyAmux/xcloud/profile; VeyAmux keeps nothing of the account.
#include "PlayerBridge.h"
#include "BrowserAddon.h"
#include "Xcloud.h"
#include "Download.h"

#include <QDir>
#include <QSet>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QUrl>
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
        // the microphone (party and game chat): Better xCloud turns it on when a game starts; the browser grants it
        // without asking (xcCommonArgs)
        if (!signin)
            js += QByteArray("(() => { try { const p = JSON.parse(localStorage.getItem('BetterXcloud') || '{}'); p['audio.mic.onPlaying'] = ") +
                  (xcMic() ? "true" : "false") + "; localStorage.setItem('BetterXcloud', JSON.stringify(p)); } catch (e) {} })();\n";
    }
    cfg.write(js);
    return true;
}

// the browser's environment: VeyAmux's own Vulkan / frame-generation settings stay out of it
static QProcessEnvironment browserEnv() {
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("DISABLE_LSFGVK", "1");
    env.remove("AFMF_ENABLE"); env.insert("DISABLE_AFMF", "1");
    env.insert("DISABLE_MANGOHUD", "1");
    env.insert("DISABLE_VKBASALT", "1");
    for (const char* k : {"LSFGVK_PROFILE", "LSFGVK_CONFIG", "LSFG_PROCESS", "VK_ADD_LAYER_PATH", "VK_INSTANCE_LAYERS", "VK_LOADER_LAYERS_ENABLE", "ENABLE_VKBASALT"})
        env.remove(k);
    return env;
}

QStringList PlayerBridge::xcCommonArgs() const {
    // (VEYAMUX_XCLOUD_ARGS: more arguments for the browser, e.g. --no-sandbox in a test container running as root)
    return QProcess::splitCommand(qEnvironmentVariable("VEYAMUX_XCLOUD_ARGS")) + QStringList{"--user-data-dir=" + xcDir() + "/profile", "--no-first-run", "--no-default-browser-check",
            "--enable-logging=stderr", "--log-level=0",   // (read above: errors and the bridge's own lines)
            // (xbox.com is a public site connecting to VeyAmux on 127.0.0.1: no Local Network Access prompt, nobody could answer it)
            "--disable-features=DisableLoadExtensionCommandLineSwitch,LocalNetworkAccessChecks,LocalNetworkAccessChecksWebSockets,"
            "LocalNetworkAccessChecksWebRTC,BlockInsecurePrivateNetworkRequests,PrivateNetworkAccessSendPreflights,PrivateNetworkAccessRespectPreflightResults", "--autoplay-policy=no-user-gesture-required",
            // WebRTC may use every network interface (ungoogled-chromium's own flag; xCloud's stream is WebRTC)
            "--webrtc-ip-handling-policy=default_public_and_private_interfaces",
            "--password-store=basic"} +
           (xcMic() ? QStringList{"--use-fake-ui-for-media-stream"} : QStringList{});   // (the microphone without a prompt nobody sees)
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
        xcBrowser_->setProcessEnvironment(browserEnv());
        xcBrowser_->setProcessChannelMode(QProcess::SeparateChannels);
        xcBrowser_->setStandardOutputFile(QProcess::nullDevice());
        xcBrowser_->setReadChannel(QProcess::StandardError);
        // the browser's own log: its errors, and the bridge's "veyamux:" lines (written there while it cannot reach
        // VeyAmux); the page's other console lines stay out (they may carry account data)
        connect(xcBrowser_, &QProcess::readyReadStandardError, this, [this] {
            while (xcBrowser_->canReadLine()) {
                const QString l = QString::fromUtf8(xcBrowser_->readLine()).trimmed();
                if (const int at = l.indexOf(QLatin1String("veyamux: ")); at >= 0 && l.contains(QLatin1String("CONSOLE")))
                    qInfo("xcloud: page: %s", qPrintable(l.mid(at + 9).section(QLatin1String("\", source:"), 0, 0).left(300)));
                else if ((l.contains(QLatin1String(":ERROR:")) || l.contains(QLatin1String(":FATAL:"))) && !l.contains(QLatin1String("dbus/")) &&
                         ++xcBrowserLines_ <= 150)   // (a desktop without some D-Bus services repeats those errors endlessly)
                    qInfo("xcloud: browser: %s", qPrintable(l.left(400)));
            }
        });
        connect(xcBrowser_, &QProcess::finished, this, [this](int code, QProcess::ExitStatus st) {
            qInfo("xcloud: the browser ended (code %d%s)", code, st == QProcess::CrashExit ? ", crashed" : "");
            if (xcState_ == "signIn") xcSet("ready");
            else if (!xcStopping_) veyamux::xcloud::browserExited("Xbox Cloud's browser closed");
        });
    }
    xcBrowserLines_ = 0;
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
            if (o.contains("event")) { qInfo("xcloud: page: %s", qPrintable(o.value("event").toString())); return; }
            // Xbox wants a sign-in: the visible window, once per button press (it comes back here when signed in)
            if (o.value("needSignIn").toBool()) {
                if (xcState_ == "signIn") return;
                if (xcAutoSignIn_) {
                    qWarning("xcloud: Xbox asks for a sign-in again after the sign-in window");
                    xcSet(xcState_, L("Xbox still asks for a sign-in: press Start Xbox Cloud and sign in in the window",
                                      "Xbox beder stadig om login: tryk Start Xbox Cloud, og log ind i vinduet"));
                    return;
                }
                xcAutoSignIn_ = true;
                qInfo("xcloud: not signed in; the sign-in window opens");
                xcSignIn();
                return;
            }
            if (o.value("signedIn").toBool()) {
                if (xcState_ != "signIn") return;
                qInfo("xcloud: signed in; the sign-in window closes and Xbox Cloud opens in VeyAmux");
                xcStopBrowser();
                xcPlay();
                return;
            }
            const QJsonObject st = o.value("state").toObject();
            const QString url = st.value("url").toString(), capture = st.value("capture").toString();
            qInfo("xcloud: page %s \"%s\", capture %s, focus %d %s, controller: %d messages, %d polls by the page, direct %d, sound %d blocks",
                  qPrintable(url), qPrintable(st.value("title").toString().left(120)), qPrintable(capture), st.value("focus").toBool(),
                  qPrintable(st.value("visible").toString()), st.value("padMessages").toInt(), st.value("padPolls").toInt(), st.value("direct").toBool(),
                  st.value("soundFrames").toInt());
            if (xcState_ == "signIn") return;   // (the sign-in window: only logged)
            // a game's launch page: "Continue playing" opens it again (its path only, the title before " | ")
            if (url.startsWith("www.xbox.com/") && url.contains("/play/launch/")) {
                const QString title = st.value("title").toString().section(QLatin1String(" | "), 0, 0).trimmed();
                const QString slug = url.section(QLatin1String("/play/launch/"), 1).section('/', 0, 1);
                if (!title.isEmpty() && !slug.isEmpty() && !title.startsWith(QLatin1String("Xbox Cloud Gaming")))
                {
                    const QString image = st.value("image").toString();   // (the game's picture, og:image)
                    const QString product = slug.section('/', -1);
                    QVariantMap item{{"service", "xbox"}, {"tab", 3}, {"url", "https://" + url}, {"title", title}, {"sub", "Xbox Cloud"}};
                    if (image.startsWith("https://")) item.insert("image", image);
                    rememberRemote("xbox:" + product, item);
                    if (!image.startsWith("https://")) xcCover(product);
                }
            }
            if (url.startsWith("login.") || url.contains("/auth/") || url.startsWith("account."))
                ;   // (a sign-in page: the bridge asks for the sign-in window itself, "needSignIn")
            else if (capture.startsWith("failed"))
                xcSet(xcState_, L("The browser could not capture the Xbox page (%1)", "Browseren kunne ikke optage Xbox-siden (%1)").arg(capture));
            else if (!xcMessage_.isEmpty() && capture == "running")
                xcSet(xcState_, {});
        });
    });
}

// The game's box art from Microsoft's public store catalog (displaycatalog, by the launch page's product ID): its
// poster, else box art, key art or hero art. Once per game: a card with a picture keeps it.
void PlayerBridge::xcCover(const QString& product) {
    static QSet<QString> asked;
    if (product.isEmpty() || asked.contains(product)) return;
    for (const QVariant& v : remoteRecent())
        if (v.toMap().value("key").toString() == "xbox:" + product && !v.toMap().value("image").toString().isEmpty()) return;
    asked.insert(product);
    const QString file = QStandardPaths::writableLocation(QStandardPaths::TempLocation) + "/veyamux-xbox-" + product + ".json";
    std::thread([this, quit = psQuit_, product, file] {
        QString e;
        QString image;
        if (veyamux::httpsDownload("https://displaycatalog.mp.microsoft.com/v7.0/products?bigIds=" + product + "&market=US&languages=en-US",
                                   file, 4 * 1024 * 1024, {}, e)) {
            QFile f(file);
            if (f.open(QIODevice::ReadOnly)) {
                const QJsonArray products = QJsonDocument::fromJson(f.readAll()).object().value("Products").toArray();
                const QJsonArray loc = products.isEmpty() ? QJsonArray() : products.at(0).toObject().value("LocalizedProperties").toArray();
                const QJsonArray images = loc.isEmpty() ? QJsonArray() : loc.at(0).toObject().value("Images").toArray();
                for (const char* want : {"Poster", "BoxArt", "BrandedKeyArt", "TitledHeroArt"}) {
                    for (const QJsonValue& im : images)
                        if (im.toObject().value("ImagePurpose").toString() == QLatin1String(want)) { image = im.toObject().value("Uri").toString(); break; }
                    if (!image.isEmpty()) break;
                }
            }
            QFile::remove(file);
        }
        if (image.startsWith("//")) image = "https:" + image;
        if (quit->load()) return;
        quit->post(this, [this, product, image, e] {
            if (!image.startsWith("https://")) { qInfo("xcloud: no box art for %s from the store catalog %s", qPrintable(product), qPrintable(e)); return; }
            qInfo("xcloud: box art for %s from the store catalog", qPrintable(product));
            updateRemote("xbox:" + product, {{"image", image + (image.contains('?') ? "&" : "?") + "w=480"}});
        });
    }).detach();
}

void PlayerBridge::xcStart() {
    xcAutoSignIn_ = false;
    xcPlayUrl_.clear();
    xcPlay();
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
        xcBrowser_->setProcessEnvironment(browserEnv());
        xcBrowser_->setProcessChannelMode(QProcess::SeparateChannels);
        xcBrowser_->setStandardOutputFile(QProcess::nullDevice());
        xcBrowser_->setReadChannel(QProcess::StandardError);
        // the browser's own log: its errors, and the bridge's "veyamux:" lines (written there while it cannot reach
        // VeyAmux); the page's other console lines stay out (they may carry account data)
        connect(xcBrowser_, &QProcess::readyReadStandardError, this, [this] {
            while (xcBrowser_->canReadLine()) {
                const QString l = QString::fromUtf8(xcBrowser_->readLine()).trimmed();
                if (const int at = l.indexOf(QLatin1String("veyamux: ")); at >= 0 && l.contains(QLatin1String("CONSOLE")))
                    qInfo("xcloud: page: %s", qPrintable(l.mid(at + 9).section(QLatin1String("\", source:"), 0, 0).left(300)));
                else if ((l.contains(QLatin1String(":ERROR:")) || l.contains(QLatin1String(":FATAL:"))) && !l.contains(QLatin1String("dbus/")) &&
                         ++xcBrowserLines_ <= 150)   // (a desktop without some D-Bus services repeats those errors endlessly)
                    qInfo("xcloud: browser: %s", qPrintable(l.left(400)));
            }
        });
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
        "--app=" + (xcPlayUrl_.startsWith("https://www.xbox.com/") ? xcPlayUrl_ : QString(kPlayUrl))};
    xcWatchPage();
    qInfo("xcloud: starting the browser (%s)", qPrintable(QFileInfo(chrome).absolutePath().section('/', -1)));
    xcBrowserLines_ = 0;
    xcBrowser_->start(chrome, args);
    if (!xcBrowser_->waitForStarted(5000)) { xcSet("ready", L("The browser could not start", "Browseren kunne ikke starte")); return; }
    // the page's bridge never reported: the extension did not run (or the page never loaded)
    QTimer::singleShot(25000, this, [this, b = QPointer<QProcess>(xcBrowser_)] {
        if (!b || b->state() != QProcess::Running || !veyamux::CaptureSource::isXcloud(curDevice_.toStdString())) return;
        if (veyamux::xcloud::everConnected()) return;
        qWarning("xcloud: the page's bridge never connected in 25 s (the extension did not run, or xbox.com did not load)");
        xcSet(xcState_, L("The Xbox page did not answer: check the internet connection and press Start Xbox Cloud again",
                          "Xbox-siden svarede ikke: tjek internetforbindelsen, og tryk Start Xbox Cloud igen"));
    });
    if (portal_) portal_->closeSession();
    xcSet("ready");
    if (!startCapture("xc:" + QString::fromStdString(token), veyamux::CaptureMode{}, QStringLiteral("@ps"))) {
        xcStopBrowser();
        xcSet("ready", status_);
    }
}
