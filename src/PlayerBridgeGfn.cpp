// VeyAmux for Linux: the Qt side of GeForce NOW. OpenNOW's core (the add-on's opennow-core, MIT) runs as a child
// process and does the NVIDIA account, the library and the sessions over its newline-delimited JSON protocol (protocol
// 6, OpenNOW docs/core-protocol.md); the add-on's streamer (Gfn.h) plays the session as the source "gfn:<session id>".
// The core keeps its own data (the sign-in in the system's credential store or its own file) under
// ~/.local/share/VeyAmux/geforcenow; VeyAmux keeps no NVIDIA token.
//
// The way to a stream, as OpenNOW's own shell does it: catalog.launch.inspect (is the exact game version playable for
// this account?), session.create (with the streamer's capabilities), session.poll until the seat is ready (the queue),
// streamer.prepare (the start context), then the streamer's "start".
#include "PlayerBridge.h"
#include "Gfn.h"
#include "GfnAddon.h"
#include "Diagnostics.h"

#include <QDateTime>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QProcessEnvironment>
#include <QScreen>
#include <QSettings>
#include <QVariantMap>

#include <mutex>
#include <thread>

namespace {
constexpr int kProtocol = 6;
QString dataDir() { return QDir::homePath() + "/.local/share/VeyAmux/geforcenow"; }
}

void PlayerBridge::gfnSet(const QString& state, const QString& message) {
    gfnState_ = state;
    gfnMessage_ = message;
    emit gfnChanged();
}

void PlayerBridge::gfnOpen() {
    if (gfnCore_ && gfnCore_->state() != QProcess::NotRunning) {
        if (gfnState_ == "ready") gfnLoadLibrary();
        return;
    }
    if (gfnState_ == "installing") return;
    if (gfnaddon::installedDir().isEmpty()) {
        gfnSet("missing", gfnaddon::available() ? QString() : L("The GeForce NOW add-on is not published yet", "GeForce NOW-tilføjelsen er ikke udgivet endnu"));
        return;
    }
    gfnStartCore();
}

void PlayerBridge::gfnInstall() {
    if (gfnState_ == "installing") return;
    gfnProgress_ = 0;
    gfnSet("installing");
    std::thread([this, quit = psQuit_] {
        const auto r = gfnaddon::install([this, quit](int p) {
            if (!quit->load()) quit->post(this, [this, p] { gfnProgress_ = p; emit gfnChanged(); });
        });
        if (quit->load()) return;
        quit->post(this, [this, r] {
            if (!r.ok) { gfnSet("missing", translateMessage(r.message)); return; }
            gfnStartCore();
        });
    }).detach();
}

void PlayerBridge::gfnStartCore() {
    const QString dir = gfnaddon::installedDir();
    if (dir.isEmpty()) { gfnSet("missing"); return; }
    gfnSet("starting", L("Starting GeForce NOW...", "Starter GeForce NOW..."));
    if (!gfnCore_) {
        gfnCore_ = new QProcess(this);
        connect(gfnCore_, &QProcess::readyReadStandardOutput, this, &PlayerBridge::gfnRead);
        connect(gfnCore_, &QProcess::readyReadStandardError, this, [this] {
            for (const QByteArray& line : gfnCore_->readAllStandardError().split('\n'))
                if (!line.trimmed().isEmpty()) qInfo("geforcenow: %s", line.constData());   // (the core's own diagnostics are redacted)
        });
        connect(gfnCore_, &QProcess::finished, this, [this](int code, QProcess::ExitStatus) {
            for (auto it = gfnPending_.begin(); it != gfnPending_.end(); ++it) it.value()(false, {}, "The GeForce NOW core stopped");
            gfnPending_.clear();
            if (gfnState_ != "missing") gfnSet("error", L("GeForce NOW stopped (code %1)", "GeForce NOW stoppede (kode %1)").arg(code));
        });
    }
    QDir().mkpath(dataDir());
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.remove("AFMF_ENABLE"); env.insert("DISABLE_AFMF", "1");
    env.insert("OPENNOW_DATA_DIR", dataDir());
    gfnCore_->setProcessEnvironment(env);
    gfnCore_->setWorkingDirectory(dir);
    gfnBuf_.clear();
    gfnCore_->start(dir + "/opennow-core", {});
    if (!gfnCore_->waitForStarted(5000)) { gfnSet("error", L("GeForce NOW could not start", "GeForce NOW kunne ikke starte")); return; }
    gfnRequest("core.hello", {{"protocolVersion", kProtocol}, {"shell", "qt"}, {"shellVersion", "0.5.4"}},
               [this](bool ok, const QJsonObject&, const QString& msg) {
                   if (!ok) { gfnSet("error", msg); return; }
                   gfnAfterHello();
               }, 5000);
}

void PlayerBridge::gfnRequest(const QString& method, const QJsonObject& params, std::function<void(bool, const QJsonObject&, const QString&)> done,
                              int timeoutMs) {
    if (!gfnCore_ || gfnCore_->state() != QProcess::Running) { if (done) done(false, {}, "GeForce NOW is not running"); return; }
    const QString id = QString::number(++gfnSeq_);
    gfnPending_.insert(id, std::move(done));
    gfnMethods_.insert(id, method);
    // (the steps of a launch, for debug reports: which session, which game - no tokens are in these)
    if (method.startsWith("session.") || method == "catalog.launch.inspect" || method == "streamer.prepare")
        qInfo("geforcenow: -> %s %s", qPrintable(method),
              qPrintable(QString::fromUtf8(QJsonDocument(QJsonObject{{"sessionId", params.value("sessionId")}, {"appId", params.value("appId")},
                                                                     {"variantId", params.value("variantId")}}).toJson(QJsonDocument::Compact))));
    const QJsonObject req{{"type", "request"}, {"id", id}, {"method", method}, {"params", params}};
    gfnCore_->write(QJsonDocument(req).toJson(QJsonDocument::Compact) + "\n");
    QTimer::singleShot(timeoutMs, this, [this, id] {
        auto cb = gfnPending_.take(id);
        if (cb) cb(false, {}, L("GeForce NOW did not answer in time", "GeForce NOW svarede ikke i tide"));
    });
}

void PlayerBridge::gfnRead() {
    gfnBuf_ += gfnCore_->readAllStandardOutput();
    for (int nl; (nl = gfnBuf_.indexOf('\n')) >= 0;) {
        const QByteArray line = gfnBuf_.left(nl);
        gfnBuf_.remove(0, nl + 1);
        const QJsonObject m = QJsonDocument::fromJson(line).object();
        if (m.value("type") == "response") {
            auto cb = gfnPending_.take(m.value("id").toString());
            if (!cb) continue;
            gfnLastCode_ = m.value("ok").toBool() ? QString() : m.value("error").toObject().value("code").toString();
            const QString method = gfnMethods_.take(m.value("id").toString());
            // a created session must be acknowledged at once, or the core deletes the seat again after 10 s
            // (core protocol: "acknowledge an accepted successful session.create response with {type: ack, id}")
            if (method == "session.create" && m.value("ok").toBool())
                gfnCore_->write(QJsonDocument(QJsonObject{{"type", "ack"}, {"id", m.value("id")}}).toJson(QJsonDocument::Compact) + "\n");
            if (!m.value("ok").toBool())
                qInfo("geforcenow: %s failed: %s: %s", qPrintable(method), qPrintable(gfnLastCode_),
                      qPrintable(m.value("error").toObject().value("message").toString()));
            else if (method == "session.active.get" || method == "session.remote.list" || method.startsWith("session.c") || method == "session.poll") {
                const QJsonObject r = m.value("result").toObject();
                const QJsonArray list = r.value("sessions").toArray();
                const QJsonObject s = r.value("session").toObject();
                qInfo("geforcenow: <- %s: %s", qPrintable(method),
                      list.isEmpty() && s.isEmpty() ? "none"
                      : qPrintable(QString("session %1 app %2 status %3%4").arg((s.isEmpty() ? list.first().toObject() : s).value("sessionId").toVariant().toString(),
                                                                         (s.isEmpty() ? list.first().toObject() : s).value("appId").toVariant().toString())
                                       .arg((s.isEmpty() ? list.first().toObject() : s).value("status").toInt())
                                       .arg(list.size() > 1 ? QString(" (+%1 more)").arg(list.size() - 1) : QString())));
            }
            if (m.value("ok").toBool()) cb(true, m.value("result").toObject(), {});
            else cb(false, {}, m.value("error").toObject().value("message").toString());
        } else if (m.value("type") == "event") {
            const QString name = m.value("name").toString();
            if (name == "auth.session.changed") {
                const QJsonObject s = m.value("payload").toObject().value("session").toObject();
                if (s.isEmpty() && gfnState_ != "signIn") { gfnUser_.clear(); gfnGames_.clear(); gfnSet("signedOut"); }
            } else if (name == "session.changed" && !gfnSession_.isEmpty()) {
                // the core's view of the session moved on (a new seat or id while queued, a resume, its end):
                // followed, as OpenNOW's shell does - the old id would be "not owned" at the next poll
                const QJsonObject pl = m.value("payload").toObject();
                if (pl.contains("adReportIdentity")) continue;   // (an ad report's own answer updates the session)
                const QJsonObject s = pl.value("session").toObject();
                if (pl.value("termination").isObject() || (pl.contains("session") && s.isEmpty())) {
                    qInfo("geforcenow: <- session.changed: ended");
                    if (gfnPollTimer_) gfnPollTimer_->stop();
                    gfnSession_ = {};
                    if (gfnState_ == "queue" || gfnState_ == "launching" || gfnState_ == "ad")
                        gfnSet("ready", L("The session ended", "Sessionen sluttede"));
                } else if (!s.isEmpty()) {
                    if (s.value("sessionId") != gfnSession_.value("sessionId"))
                        qInfo("geforcenow: <- session.changed: now session %s status %d", qPrintable(s.value("sessionId").toVariant().toString()),
                              s.value("status").toInt());
                    gfnSession_ = s;
                }
            }
        }
    }
}

void PlayerBridge::gfnAfterHello() {
    // the streamer first (it decides which codecs the session asks for); it is loaded once per VeyAmux
    const QString lib = gfnaddon::installedDir() + "/libopennow_streamer_ffi.so";
    auto caps = std::make_shared<std::string>();
    auto err = std::make_shared<std::string>();
    gfnSet("starting", L("Checking the graphics card...", "Tjekker grafikkortet..."));
    std::thread([this, quit = psQuit_, lib, caps, err] {
        // (VEYAMUX_TEST_GFN_NO_STREAMER: tests/gfn_core_mock.py without a graphics card - the sign-in, library, queue
        // and ads, never a stream)
        const bool skip = qEnvironmentVariableIsSet("VEYAMUX_TEST_GFN_NO_STREAMER");
        if (!veyamux::diag::debugDir().isEmpty())
            veyamux::gfn::setLogFile(QFile::encodeName(veyamux::diag::debugDir() + "/geforcenow-streamer.log").toStdString());
        // the streamer's answers and events in VeyAmux's log: their kind and reason only (no addresses or ids), the
        // first few of each kind
        veyamux::gfn::setEventCallback([](const std::string& json) {
            static std::mutex m;
            static QHash<QString, int> seen;
            const QJsonObject o = QJsonDocument::fromJson(QByteArray::fromStdString(json)).object();
            QString kind = o.value("type").toString();
            for (const char* k : {"event", "kind", "state", "status"})
                if (o.value(k).isString()) kind += "/" + o.value(k).toString();
            {
                std::lock_guard l(m);
                if (++seen[kind] > 12) return;
            }
            QStringList why;
            for (const char* k : {"code", "reason", "message", "error", "backend", "codec", "level"}) {
                const QJsonValue v = o.value(k).isUndefined() ? o.value("payload").toObject().value(k) : o.value(k);
                if (v.isString() || v.isDouble()) why << QString("%1=%2").arg(k, v.toVariant().toString().left(300));
                else if (v.isObject() && v.toObject().value("message").isString())
                    why << QString("%1=%2").arg(k, v.toObject().value("message").toString().left(300));
            }
            qInfo("geforcenow streamer: %s %s", qPrintable(kind), qPrintable(why.join(' ')));
        });
        const bool ok = skip || veyamux::gfn::load(lib.toStdString(), *caps, *err);
        if (skip) *caps = "{}";
        if (quit->load()) return;
        quit->post(this, [this, ok, caps, err] {
            if (!ok) { gfnSet("error", translateMessage(QString::fromStdString(*err))); return; }
            gfnCaps_ = QString::fromStdString(*caps);
            gfnRequest("auth.session.get", {}, [this](bool ok, const QJsonObject& r, const QString& msg) {
                if (!ok) { gfnSet("error", msg); return; }
                const QJsonObject s = r.value("session").toObject();
                if (s.isEmpty()) { gfnSet("signedOut"); return; }
                gfnUser_ = s.value("user").toObject().value("displayName").toString();
                qInfo("geforcenow: signed in with provider %s", qPrintable(s.value("provider").toObject().value("displayName").toString()
                      + " / " + s.value("provider").toObject().value("code").toString()));
                gfnLoadLibrary();
            }, 25000);
        });
    }).detach();
}

// ---- sign-in: a code for nvidia.com, confirmed on any device
void PlayerBridge::gfnSignIn() {
    gfnRequest("auth.device.start", {}, [this](bool ok, const QJsonObject& r, const QString& msg) {
        if (!ok) { gfnSet("signedOut", msg); return; }
        gfnAttempt_ = r.value("attemptId").toString();
        gfnCode_ = r.value("userCode").toString();
        gfnUrl_ = r.value("verificationUriComplete").toString();
        if (gfnUrl_.isEmpty()) gfnUrl_ = r.value("verificationUri").toString();
        gfnSet("signIn");
        if (!gfnSignInTimer_) {
            gfnSignInTimer_ = new QTimer(this);
            gfnSignInTimer_->setSingleShot(true);
            connect(gfnSignInTimer_, &QTimer::timeout, this, [this] {
                if (gfnState_ != "signIn") return;
                gfnRequest("auth.device.poll", {{"attemptId", gfnAttempt_}}, [this](bool ok, const QJsonObject& r, const QString& msg) {
                    if (gfnState_ != "signIn") return;
                    if (!ok) { gfnSet("signedOut", msg); return; }
                    const QString st = r.value("status").toString();
                    if (st == "authorized") {
                        gfnRequest("auth.device.complete", {{"attemptId", gfnAttempt_}, {"staySignedIn", true}},
                                   [this](bool ok, const QJsonObject& r, const QString& msg) {
                                       if (!ok) { gfnSet("signedOut", msg); return; }
                                       gfnCode_.clear();
                                       gfnUser_ = r.value("session").toObject().value("user").toObject().value("displayName").toString();
                                       gfnLoadLibrary();
                                   });
                    } else if (st == "pending") {
                        gfnSignInTimer_->start(std::max(1000, r.value("retryAfterMs").toInt(5000)));
                    } else {
                        gfnSet("signedOut", r.value("error").toString().isEmpty() ? L("The sign-in expired", "Login udløb") : r.value("error").toString());
                    }
                }, 30000);
            });
        }
        gfnSignInTimer_->start(std::max(1000, r.value("intervalSeconds").toInt(5) * 1000));
    });
}

void PlayerBridge::gfnCancelSignIn() {
    if (!gfnAttempt_.isEmpty()) gfnRequest("auth.device.cancel", {{"attemptId", gfnAttempt_}}, {});
    gfnAttempt_.clear();
    gfnCode_.clear();
    gfnSet("signedOut");
}

void PlayerBridge::gfnSignOut() {
    gfnRequest("auth.logout", {}, [this](bool, const QJsonObject&, const QString&) {
        gfnUser_.clear();
        gfnGames_.clear();
        gfnGameData_.clear();
        gfnSet("signedOut");
    });
}

void PlayerBridge::gfnRefresh() { gfnLoadLibrary(); }

// ---- the account's library (the games it owns and has added), first page
void PlayerBridge::gfnLoadLibrary() {
    gfnSet("ready", L("Loading your library...", "Henter dit bibliotek..."));
    gfnGames_.clear();
    gfnGameData_.clear();
    gfnLibraryPage({});
}

// one page of the library (100 games); the next one follows its cursor, up to 30 pages
void PlayerBridge::gfnLibraryPage(const QJsonObject& from) {
    QJsonObject params{{"limit", 100}};
    for (const char* k : {"cursor", "catalogRevision", "catalogContext", "traversalId"})
        if (from.contains(k)) params.insert(k, from.value(k));
    if (!from.contains("traversalId")) params.insert("traversalId", "veyamux-" + QString::number(QDateTime::currentMSecsSinceEpoch()));
    gfnRequest("catalog.library.list", params, [this, params](bool ok, const QJsonObject& r, const QString& msg) {
        if (!ok && gfnGames_.isEmpty()) { gfnSet("ready", msg); return; }
        if (ok) {
            for (const QJsonValue& g : r.value("games").toArray()) {
                const QJsonObject o = g.toObject();
                const QJsonArray variants = o.value("variants").toArray();
                const int sel = std::clamp(o.value("selectedVariantIndex").toInt(), 0, std::max(0, int(variants.size()) - 1));
                const QJsonObject v = variants.isEmpty() ? QJsonObject() : variants.at(sel).toObject();
                gfnGameData_ << o;
                gfnGames_ << QVariantMap{{"title", o.value("title").toString()}, {"store", v.value("store").toString()},
                                         {"image", o.value("boxArtUrl").toString().isEmpty() ? o.value("imageUrl").toString() : o.value("boxArtUrl").toString()}};
            }
            if (r.value("hasNextPage").toBool() && !r.value("nextCursor").toString().isEmpty() && gfnGames_.size() < 3000) {
                QJsonObject next{{"cursor", r.value("nextCursor")}, {"traversalId", params.value("traversalId")}};
                if (r.contains("catalogRevision")) next.insert("catalogRevision", r.value("catalogRevision"));
                if (r.contains("catalogContext")) next.insert("catalogContext", r.value("catalogContext"));
                emit gfnChanged();
                gfnLibraryPage(next);
                return;
            }
        }
        qInfo("geforcenow: library: %d games%s", int(gfnGames_.size()), ok ? "" : " (a later page failed)");
        // "Continue playing" asked for a game: started now that the library is here
        if (!gfnResumeApp_.isEmpty()) {
            const QString want = gfnResumeApp_;
            gfnResumeApp_.clear();
            for (int i = 0; i < gfnGameData_.size(); ++i)
                if (gfnGameData_.at(i).value("id").toString() == want) {
                    gfnSet("ready");
                    QTimer::singleShot(0, this, [this, i] { gfnPlay(i); });
                    return;
                }
        }
        gfnSet("ready", gfnGames_.isEmpty() ? L("Your GeForce NOW library is empty: add games on play.geforcenow.com",
                                                "Dit GeForce NOW-bibliotek er tomt: tilføj spil på play.geforcenow.com") : QString());
    }, 60000);
}

// ---- a game: inspect, create, the queue, prepare, stream
void PlayerBridge::gfnPlay(int index) {
    if (index < 0 || index >= gfnGameData_.size() || gfnState_ == "launching" || gfnState_ == "queue") return;
    const QJsonObject game = gfnGameData_.at(index);
    const QJsonArray variants = game.value("variants").toArray();
    const int sel = std::clamp(game.value("selectedVariantIndex").toInt(), 0, std::max(0, int(variants.size()) - 1));
    const QJsonObject variant = variants.isEmpty() ? QJsonObject() : variants.at(sel).toObject();
    const QString appId = game.value("id").toString(), variantId = variant.value("id").toString();
    if (appId.isEmpty() || variantId.isEmpty()) { gfnSet("ready", L("This game cannot be started from here", "Dette spil kan ikke startes herfra")); return; }
    gfnTitle_ = game.value("title").toString();
    gfnSet("launching", L("Looking for %1 on GeForce NOW...", "Leder efter %1 på GeForce NOW...").arg(gfnTitle_));
    gfnRequest("catalog.launch.inspect", {{"appId", appId}, {"variantId", variantId}},
               [this, appId, variantId, variant](bool ok, const QJsonObject& r, const QString& msg) {
        if (!ok) { gfnSet("ready", msg); return; }
        const QJsonObject decision = r.value("decision").toObject();
        if (decision.value("status").toString() != "ready") {
            gfnSet("ready", decision.value("message").toString().isEmpty() ? L("This game cannot be played now", "Dette spil kan ikke spilles nu")
                                                                            : decision.value("message").toString());
            return;
        }
        gfnScope_ = r.value("scope").toObject();
        {
            QString image;
            for (const QJsonObject& g : std::as_const(gfnGameData_))
                if (g.value("id").toString() == appId) image = g.value("boxArtUrl").toString().isEmpty() ? g.value("imageUrl").toString() : g.value("boxArtUrl").toString();
            rememberRemote("gfn:" + appId, {{"service", "gfn"}, {"tab", 2}, {"appId", appId}, {"title", gfnTitle_}, {"sub", "GeForce NOW"}, {"image", image}});
        }
        QScreen* scr = window_ ? window_->screen() : nullptr;
        QJsonObject p{{"appId", variantId}, {"catalogAppId", appId}, {"variantId", variantId}, {"scope", gfnScope_},
                      {"title", gfnTitle_}, {"store", variant.value("store").toString()},
                      {"accountLinked", variant.value("inLibrary").toBool()},
                      {"supportsInGameSettingsPersistence", variant.value("supportsInGameSettingsPersistence").toBool()},
                      {"appLaunchMode", "gamepadFriendly"},
                      {"runtimeCapabilities", QJsonDocument::fromJson(gfnCaps_.toUtf8()).object()},
                      {"maxEntitledFps", 60},
                      {"screenDpi", scr ? scr->physicalDotsPerInch() : 96.0},
                      {"devicePixelRatio", scr ? scr->devicePixelRatio() : 1.0}};
        if (gfnHdr()) {
            // (the core asks for HDR only with HDR declared, H.265 and 10-bit; the game decides in the end)
            QJsonObject caps = p.value("runtimeCapabilities").toObject();
            caps.insert("nativeHdrSupported", true);
            p.insert("runtimeCapabilities", caps);
        }
        gfnPendingCreate_ = p;
        const bool hdr = gfnHdr();
        gfnRequest("settings.set", {{"key", "enableHdr"}, {"value", hdr}}, [](bool, const QJsonObject&, const QString&) {});
        if (hdr) {
            gfnRequest("settings.set", {{"key", "codec"}, {"value", "h265"}}, [](bool, const QJsonObject&, const QString&) {});
            gfnRequest("settings.set", {{"key", "colorQuality"}, {"value", "10bit_420"}}, [](bool, const QJsonObject&, const QString&) {});
        }
        gfnFindRunning({});   // a session already running on the account comes first (NVIDIA allows one)
    });
}

// Is a session already running on the account? The same game: taken up. Another: the user chooses. None: created.
// After a failed session.create (failure set) it is looked for once; when none is found, the failure is shown.
void PlayerBridge::gfnFindRunning(const QString& failure) {
    gfnSet("launching", L("Checking for a game already running...", "Tjekker for et spil, der allerede kører..."));
    // first the core's own active session (one it started earlier, also in an earlier run): only it can take that up
    // or end it - claiming a discovered session while it holds another is refused ("not owned")
    gfnRequest("session.active.get", {}, [this, failure](bool ok, const QJsonObject& r, const QString&) {
        const QJsonObject a = ok ? r.value("session").toObject() : QJsonObject();
        const int st = a.value("status").toInt();
        if (!a.isEmpty() && !a.value("sessionId").toVariant().toString().isEmpty() && st < 7) {
            const QString app = a.value("appId").toVariant().toString();
            if (app == gfnPendingCreate_.value("appId").toString() || app == gfnPendingCreate_.value("catalogAppId").toString()) {
                gfnSession_ = a;
                gfnAdsDone_.clear();
                gfnPoll();   // polled until ready, then streamed
                return;
            }
            gfnOther_ = a;
            gfnOtherIsActive_ = true;
            QString title;
            for (const QJsonObject& g : gfnGameData_) {
                if (g.value("id").toString() == app) title = g.value("title").toString();
                for (const QJsonValue& v : g.value("variants").toArray())
                    if (v.toObject().value("id").toString() == app) title = g.value("title").toString();
            }
            gfnSet("conflict", title.isEmpty() ? L("Another game is still running on your GeForce NOW account.",
                                                   "Et andet spil kører stadig på din GeForce NOW-konto.")
                                               : L("%1 is still running on your GeForce NOW account.", "%1 kører stadig på din GeForce NOW-konto.").arg(title));
            return;
        }
        gfnFindRemote(failure);
    }, 15000);
}

void PlayerBridge::gfnFindRemote(const QString& failure) {
    gfnRequest("session.remote.list", gfnPendingCreate_, [this, failure](bool ok, const QJsonObject& r, const QString&) {
        const QJsonArray list = ok ? r.value("sessions").toArray() : QJsonArray();
        if (list.isEmpty()) {
            if (!failure.isEmpty()) { gfnSet("ready", failure); return; }
            gfnCreate(false);
            return;
        }
        const QJsonObject s = list.first().toObject();
        const QString app = s.value("appId").toVariant().toString();
        if (app == gfnPendingCreate_.value("appId").toString() || app == gfnPendingCreate_.value("catalogAppId").toString()) {
            gfnClaim(s);
            return;
        }
        gfnOther_ = s;
        gfnOtherIsActive_ = false;
        // its title, when it is in the library
        QString title;
        for (const QJsonObject& g : gfnGameData_) {
            if (g.value("id").toString() == app) title = g.value("title").toString();
            for (const QJsonValue& v : g.value("variants").toArray())
                if (v.toObject().value("id").toString() == app) title = g.value("title").toString();
        }
        gfnSet("conflict", title.isEmpty() ? L("Another game is still running on your GeForce NOW account.",
                                               "Et andet spil kører stadig på din GeForce NOW-konto.")
                                           : L("%1 is still running on your GeForce NOW account.", "%1 kører stadig på din GeForce NOW-konto.").arg(title));
    }, 30000);
}

void PlayerBridge::gfnCreate(bool afterFailure) {
    gfnSet("launching", L("Asking for a cloud PC...", "Beder om en cloud-pc..."));
    gfnRequest("session.create", gfnPendingCreate_, [this, afterFailure](bool ok, const QJsonObject& r, const QString& msg) {
        if (!ok) {
            // a session left behind or running elsewhere is the usual reason (session_conflict, or 429 from NVIDIA):
            // looked for once, never a second create on its own
            if (!afterFailure) { gfnFindRunning(msg.isEmpty() ? L("The session could not start", "Sessionen kunne ikke starte") : msg); return; }
            gfnSet("ready", msg);
            return;
        }
        gfnSession_ = r.value("session").toObject();
        gfnAdsDone_.clear();
        gfnPollFailures_ = 0;
        if (gfnSession_.isEmpty()) { gfnSet("ready", L("GeForce NOW sent no session", "GeForce NOW sendte ingen session")); return; }
        gfnPoll();
    }, 60000);
}

// takes up a running session: the seat is resumed and polled until ready, then streamed as usual
void PlayerBridge::gfnClaim(const QJsonObject& s) {
    gfnSet("launching", L("Taking up your running game...", "Genoptager dit kørende spil..."));
    gfnRequest("session.claim", {{"sessionId", s.value("sessionId")}, {"streamingBaseUrl", s.value("streamingBaseUrl")},
                                 {"appId", s.value("appId").toVariant().toString().isEmpty() ? QString("0") : s.value("appId").toVariant().toString()},
                                 {"recoveryMode", true}},
               [this, s](bool ok, const QJsonObject& r, const QString& msg) {
        if (!ok && gfnLastCode_ == "session_owner_mismatch") {
            // the core holds another session: it can only be ended here
            gfnOther_ = s;
            gfnOtherIsActive_ = false;
            gfnSet("conflict", L("Another game is still running on your GeForce NOW account and cannot be taken up here.",
                                 "Et andet spil kører stadig på din GeForce NOW-konto og kan ikke genoptages her."));
            return;
        }
        if (!ok) { gfnSet("ready", msg.isEmpty() ? L("The running game could not be taken up", "Det kørende spil kunne ikke genoptages") : msg); return; }
        gfnSession_ = r.value("session").toObject();
        gfnAdsDone_.clear();
        gfnPollFailures_ = 0;
        if (gfnSession_.isEmpty()) { gfnSet("ready", L("GeForce NOW sent no session", "GeForce NOW sendte ingen session")); return; }
        gfnPoll();
    }, 35000);
}

void PlayerBridge::gfnResumeOther() {
    if (gfnOther_.isEmpty()) return;
    const QJsonObject s = gfnOther_;
    gfnOther_ = {};
    if (gfnOtherIsActive_) { gfnSession_ = s; gfnAdsDone_.clear(); gfnPoll(); return; }   // the core's own: polled, then streamed
    gfnClaim(s);
}

void PlayerBridge::gfnEndOther() {
    if (gfnOther_.isEmpty()) return;
    const QJsonObject s = gfnOther_;
    gfnOther_ = {};
    gfnSet("launching", L("Ending the running game...", "Afslutter det kørende spil..."));
    gfnRequest("session.stop", {{"sessionId", s.value("sessionId")}, {"streamingBaseUrl", s.value("streamingBaseUrl")}},
               [this](bool ok, const QJsonObject&, const QString& msg) {
        if (!ok) {
            // the core holds another session as its own: end that one too, then start
            if (gfnLastCode_ == "session_owner_mismatch") {
                gfnRequest("session.stop", {}, [this](bool, const QJsonObject&, const QString&) {
                    QTimer::singleShot(3000, this, [this] { gfnCreate(true); });
                }, 35000);
                return;
            }
            gfnSet("ready", msg);
            return;
        }
        // NVIDIA needs a moment to free the seat
        QTimer::singleShot(3000, this, [this] { gfnCreate(true); });
    }, 35000);
}

void PlayerBridge::gfnPoll() {
    if (gfnSession_.isEmpty()) return;
    const int status = gfnSession_.value("status").toInt();
    const QJsonObject ads = gfnSession_.value("adState").toObject();
    // the free tier: an ad to watch while in the queue (the queue waits for it), shown in VeyAmux's player
    const QJsonArray adList = ads.value("sessionAds").isArray() ? ads.value("sessionAds").toArray() : ads.value("ads").toArray();
    if (gfnAdId_.isEmpty() && status < 2) {
        for (const QJsonValue& v : adList) {
            const QJsonObject ad = v.toObject();
            const QString id = ad.value("adId").toString();
            if (!id.isEmpty() && !gfnAdsDone_.contains(id)) { gfnPlayAd(ad); break; }
        }
    }
    if (status >= 2 && status <= 3) { gfnPrepare(); return; }
    if (status >= 7) { gfnSession_ = {}; gfnSet("ready", L("The cloud PC could not be started", "Cloud-pc'en kunne ikke startes")); return; }
    const int pos = gfnSession_.value("queuePosition").toInt();
    if (!gfnAdId_.isEmpty()) gfnSet("ad", pos > 0 ? L("Ad while you wait: place %1 in the queue", "Reklame mens du venter: plads %1 i køen").arg(pos) : QString());
    else gfnSet("queue", pos > 0 ? L("In the queue: place %1", "I køen: plads %1").arg(pos) : L("Preparing the cloud PC...", "Gør cloud-pc'en klar..."));
    if (!gfnPollTimer_) {
        gfnPollTimer_ = new QTimer(this);
        gfnPollTimer_->setSingleShot(true);
        connect(gfnPollTimer_, &QTimer::timeout, this, [this] {
            if (gfnSession_.isEmpty()) return;
            gfnRequest("session.poll", {{"sessionId", gfnSession_.value("sessionId")}, {"streamingBaseUrl", gfnSession_.value("streamingBaseUrl")}},
                       [this](bool ok, const QJsonObject& r, const QString& msg) {
                if (gfnSession_.isEmpty()) return;
                if (!ok) {
                    // the core's active session changed under the queue: taken from the core, polling goes on
                    if (gfnLastCode_ == "session_owner_mismatch" && ++gfnPollFailures_ <= 8) {
                        gfnRequest("session.active.get", {}, [this](bool ok, const QJsonObject& r, const QString&) {
                            const QJsonObject a = ok ? r.value("session").toObject() : QJsonObject();
                            if (gfnSession_.isEmpty()) return;
                            if (!a.isEmpty()) gfnSession_ = a;
                            gfnPollTimer_->start(2000);
                        }, 15000);
                        return;
                    }
                    // a dropped answer: tried again a few times before giving up, as OpenNOW does
                    if (gfnLastCode_ != "session_owner_mismatch" && gfnLastCode_ != "session_owner_authentication_required" && ++gfnPollFailures_ <= 8) {
                        gfnPollTimer_->start(2000);
                        return;
                    }
                    gfnSession_ = {};
                    gfnSet("ready", msg);
                    return;
                }
                gfnPollFailures_ = 0;
                const QJsonObject s = r.value("session").toObject();
                if (s.isEmpty()) { gfnSession_ = {}; gfnSet("ready", L("The session ended", "Sessionen sluttede")); return; }
                gfnSession_ = s;
                gfnPoll();
            }, 35000);
        });
    }
    gfnPollTimer_->start(2000);
}

void PlayerBridge::gfnPrepare() {
    // once per session: the end of an ad and a poll's answer can both find it ready
    const QString sid = gfnSession_.value("sessionId").toString();
    if (!sid.isEmpty() && sid == gfnPrepared_) return;
    gfnPrepared_ = sid;
    if (gfnPollTimer_) gfnPollTimer_->stop();
    qInfo("geforcenow: the cloud PC is ready; preparing the stream");
    gfnSet("launching", L("Connecting to the cloud PC...", "Forbinder til cloud-pc'en..."));
    QJsonObject prepCaps = QJsonDocument::fromJson(gfnCaps_.toUtf8()).object();
    if (gfnHdr()) prepCaps.insert("nativeHdrSupported", true);
    gfnRequest("streamer.prepare", {{"session", gfnSession_}, {"runtimeCapabilities", prepCaps}},
               [this](bool ok, const QJsonObject& r, const QString& msg) {
        if (gfnSession_.isEmpty()) return;
        if (!ok || !r.value("context").isObject()) { gfnPrepared_.clear(); gfnEndSession(); gfnSet("ready", msg.isEmpty() ? L("The stream could not be prepared", "Streamen kunne ikke gøres klar") : msg); return; }
        if (r.value("session").isObject()) gfnSession_ = r.value("session").toObject();
        const QJsonObject ctx = r.value("context").toObject();
        const QJsonObject st = ctx.value("settings").toObject();
        const QString id = gfnSession_.value("sessionId").toString();
        veyamux::gfn::setStartContext(id.toStdString(), QJsonDocument(ctx).toJson(QJsonDocument::Compact).toStdString(),
                                      st.value("width").toInt(1920), st.value("height").toInt(1080), st.value("fps").toInt(60),
                                      gfnTitle_.toStdString());
        if (portal_) portal_->closeSession();
        if (engine_.isOpen()) {   // (its closing would otherwise end the session started here)
            const QJsonObject keep = gfnSession_;
            gfnSession_ = {};
            closeMedia();
            gfnSession_ = keep;
        }
        gfnSet("ready");
        if (!startCapture("gfn:" + id, veyamux::CaptureMode{}, QString())) { gfnEndSession(); gfnSet("ready", status_); }
    }, 15000);
}

// ---- ads (the free tier), as OpenNOW's QueueAdPlayback does it: start when it plays, pause / resume, finish at its
// end, cancel when closed before
void PlayerBridge::gfnPlayAd(const QJsonObject& ad) {
    QString url;
    for (const QJsonValue& f : ad.value("adMediaFiles").toArray())
        if (const QString u = f.toObject().value("mediaFileUrl").toString(); !u.isEmpty()) { url = u; break; }
    if (url.isEmpty()) url = ad.value("adUrl").toString();
    if (url.isEmpty()) url = ad.value("mediaUrl").toString();
    const QString id = ad.value("adId").toString();
    if (!url.startsWith("https://")) { gfnAdsDone_.insert(id); gfnAdId_ = id; gfnReportAd("cancel", "error"); gfnAdId_.clear(); return; }
    gfnAdId_ = id;
    gfnAdPaused_ = false;
    gfnAdStarted_ = false;
    gfnSet("ad");
    gfnAdClosing_ = true;   // (opening closes what played before: that is not the ad being closed)
    const bool opened = openStream(url, {}, L("GeForce NOW: ad while you wait", "GeForce NOW: reklame mens du venter"));
    gfnAdClosing_ = false;
    if (!opened) {
        gfnReportAd("cancel", "error");
        gfnAdsDone_.insert(id);
        gfnAdId_.clear();
        return;
    }
    gfnReportAd("start");
    gfnAdStarted_ = true;
}

void PlayerBridge::gfnReportAd(const QString& action, const QString& cancelReason) {
    if (gfnSession_.isEmpty() || gfnAdId_.isEmpty()) return;
    QJsonObject p{{"sessionId", gfnSession_.value("sessionId")}, {"adId", gfnAdId_}, {"action", action},
                  {"watchedTimeInMs", action == "start" ? qint64(0) : qint64(position() * 1000)}, {"pausedTimeInMs", 0},
                  {"clientTimestamp", QDateTime::currentSecsSinceEpoch()}};
    if (!cancelReason.isEmpty()) p.insert("cancelReason", cancelReason);
    gfnRequest("session.ad.report", p, [this](bool ok, const QJsonObject& r, const QString&) {
        if (ok && r.value("session").isObject() && !gfnSession_.isEmpty()) gfnSession_ = r.value("session").toObject();
    }, 30000);
}

void PlayerBridge::gfnCancel() {
    gfnOther_ = {};
    if (gfnPollTimer_) gfnPollTimer_->stop();
    gfnEndSession();
    gfnSet("ready");
}

// the seat is given back (a stream closed, a queue left); the core tells NVIDIA
void PlayerBridge::gfnEndSession() {
    if (gfnSession_.isEmpty()) return;
    const QJsonObject s = gfnSession_;
    if (!gfnAdId_.isEmpty()) { gfnReportAd("cancel", "user"); gfnAdId_.clear(); }
    gfnAdsDone_.clear();
    gfnPrepared_.clear();
    gfnSession_ = {};
    gfnRequest("session.stop", {{"sessionId", s.value("sessionId")}, {"streamingBaseUrl", s.value("streamingBaseUrl")}}, {}, 35000);
}
