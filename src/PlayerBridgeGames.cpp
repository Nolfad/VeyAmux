// VeyAmux for Linux: PlayerBridge - games from the Games page (Libretro.h, GameLibrary.h).
#include "PlayerBridge.h"
#include "GameLibrary.h"
#include "Libretro.h"
#include "Achievements.h"
#include "LightGun.h"
#include "RemotePlay.h"
#include "Moonlight.h"
#include "Gfn.h"
#include "Xcloud.h"
#include <QFileInfo>
#include <QHash>
#include <QScreen>

#include <QDir>
#include <algorithm>
#include <iterator>
#include <QStandardPaths>

namespace rp = veyamux::remoteplay;

void PlayerBridge::openGame(const QString& core, const QString& rom, const QString& title, const QString& systemId, const QString& biosDir,
                            bool resume) {
    const veyamux::GameSystem* sys = veyamux::gameSystem(systemId);
    const QString data = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/games/";
    veyamux::retro::Game g;
    g.core = core.toStdString();
    g.rom = rom.toStdString();
    g.title = title.toStdString();
    g.systemDir = biosDir.toStdString();
    g.saveDir = (data + "saves/" + systemId).toStdString();
    g.stateDir = (data + "states/" + systemId).toStdString();
    g.stickAsDpad = !sys || !sys->analog;
    retroSystem_ = systemId;
    retroCoreRunning_ = QFileInfo(core).fileName().remove("_libretro.so");
    loadRetroMap();
    retroRewindKey_ = g.stickAsDpad;   // L2 is free on systems without analog sticks
    retroRewinding_ = false;
    g.runAhead = retroRunAhead();
    g.rewind = retroRewind();
    g.resume = resume;
    g.lightgun = systemId == QLatin1String("arcade") && retroLightgun();
    if (g.lightgun && !lightgunsOn_) {   // two guns: each read from its own device (when it can be read)
        lightgunsOn_ = true;
        veyamux::lightgun::start([this](int player, double sx, double sy, uint32_t buttons) {
            double v[4];
            { std::lock_guard l(gunViewM_); std::copy(gunView_, gunView_ + 4, v); }
            const double x = (sx - v[0]) / v[2], y = (sy - v[1]) / v[3];
            const bool inside = x >= 0 && x <= 1 && y >= 0 && y <= 1;
            veyamux::retro::setGun(player, x * 2 - 1, y * 2 - 1, buttons | (inside ? 0u : veyamux::retro::kGunOff));
        });
    }
    {   // RetroAchievements, when signed in on the Games page
        QSettings q;
        g.raUser = q.value("games/ra/user").toString().toStdString();
        g.raToken = q.value("games/ra/token").toString().toStdString();
        g.raConsole = int(veyamux::retro::cheevos::consoleFor(systemId.toStdString()));
    }
    emit retroOptionsChanged();
    emit playersReset();
    veyamux::retro::setGame(g);
    veyamux::retro::setRumbleCallback([this](int low, int high) {
        QMetaObject::invokeMethod(this, [this, low, high] { emit psRumble(low, high); }, Qt::QueuedConnection);
    });
    if (portal_) portal_->closeSession();
    if (startCapture("retro:" + systemId, veyamux::CaptureMode{}, QStringLiteral("@retro")))
        qInfo("Games: %s (%s)", qPrintable(QFileInfo(rom).fileName()), qPrintable(QFileInfo(core).fileName()));
}

void PlayerBridge::retroPointer(bool down, double x, double y) {
    if (retroTouch()) veyamux::retro::setPointer(down, x * 2.0 - 1.0, y * 2.0 - 1.0);
}

// ---- light guns (arcade): kept per system (games/<system>/lightgun, .../crosshair), on and with a crosshair by default
bool PlayerBridge::retroLightgun() const { return QSettings().value("games/" + retroSystem_ + "/lightgun", true).toBool(); }
void PlayerBridge::setRetroLightgun(bool on) {
    QSettings().setValue("games/" + retroSystem_ + "/lightgun", on);
    emit retroOptionsChanged();
}
bool PlayerBridge::retroCrosshair() const { return QSettings().value("games/" + retroSystem_ + "/crosshair", true).toBool(); }
void PlayerBridge::setRetroCrosshair(bool on) {
    QSettings().setValue("games/" + retroSystem_ + "/crosshair", on);
    emit retroOptionsChanged();
}
int PlayerBridge::retroGunBorder() const { return std::clamp(QSettings().value("games/" + retroSystem_ + "/gunBorder", 0).toInt(), 0, 3); }
void PlayerBridge::setRetroGunBorder(int size) {
    QSettings().setValue("games/" + retroSystem_ + "/gunBorder", std::clamp(size, 0, 3));
    emit retroOptionsChanged();
}
QString PlayerBridge::retroGunInfo() const {
    if (!lightgunsOn_ || veyamux::lightgun::readable() == 0) return {};
    return QString::fromStdString(veyamux::lightgun::names());
}
void PlayerBridge::retroGunMouse(double x, double y, int buttons) {
    if (!(retroGuns_ & 1) || retroGunPlayers_ > 0) return;   // (guns read from their devices take over)
    uint32_t b = 0;
    if (buttons & Qt::LeftButton) b |= veyamux::retro::kGunTrigger;
    if (buttons & Qt::RightButton) b |= veyamux::retro::kGunReload;
    if (buttons & Qt::MiddleButton) b |= veyamux::retro::kGunAuxA;
    if (buttons & Qt::BackButton) b |= veyamux::retro::kGunAuxB;
    if (buttons & Qt::ForwardButton) b |= veyamux::retro::kGunAuxC;
    if (x < 0 || x > 1 || y < 0 || y > 1) b |= veyamux::retro::kGunOff;
    veyamux::retro::setGun(0, std::clamp(x, 0.0, 1.0) * 2 - 1, std::clamp(y, 0.0, 1.0) * 2 - 1, b);
}
void PlayerBridge::setGunView(double x, double y, double w, double h) {
    if (w <= 0 || h <= 0) return;
    std::lock_guard l(gunViewM_);
    gunView_[0] = x; gunView_[1] = y; gunView_[2] = w; gunView_[3] = h;
}

void PlayerBridge::retroSaveState() { if (retroActive()) veyamux::retro::saveState(0); }
void PlayerBridge::retroLoadState() { if (retroActive()) veyamux::retro::loadState(0); }
void PlayerBridge::retroReset() { if (retroActive()) veyamux::retro::reset(); }
void PlayerBridge::retroPause(bool paused) { veyamux::retro::setPaused(paused && retroActive()); }

void PlayerBridge::retroKey(const QString& key, bool down) {
    // libretro's joypad numbers: B 0, Y 1, Select 2, Start 3, Up 4, Down 5, Left 6, Right 7, A 8, X 9, L 10, R 11
    static const QHash<QString, int> ids = {{"b", 0}, {"y", 1}, {"select", 2}, {"start", 3}, {"up", 4}, {"down", 5}, {"left", 6},
                                            {"right", 7}, {"a", 8}, {"x", 9}, {"l", 10}, {"r", 11},
                                            {"select2", 16 + 2}, {"start2", 16 + 3}};   // (player 2: an arcade's 6 / 2)
    const int id = ids.value(key, -1);
    if (id < 0) return;
    if (down) retroKeys_ |= 1u << id;
    else retroKeys_ &= ~(1u << id);
    veyamux::retro::setKeys(retroKeys_);
}

// the controller: to the console (Remote Play) or to the game (libretro)
void PlayerBridge::psPad(quint32 buttons, double lx, double ly, double rx, double ry, double l2, double r2) {
    if (retroActive_) return;   // a game takes each controller as its own player (psPlayer)
    if (webActive()) { webPad(buttons); return; }   // a streaming service: the controller as keys
    // (the log: the first button of each stream, to tell a controller that never reaches it from one the page ignores)
    if (buttons && psActive() && padLoggedFor_ != curDevice_) {
        padLoggedFor_ = curDevice_;
        qInfo("Controller: input goes to %s", qPrintable(QString::fromStdString(engine_.info().videoCodec)));
    }
    // PlayStation: Select is not the console's Share / Create (VeyAmux records and streams itself) but its PS button,
    // the way a handheld without one needs it: tapped alone = a PS tap; held alone (0.4 s) = PS held for as long; with
    // Start (VeyAmux's menu, either pressed first) = nothing at all
    {
        constexpr quint32 kStart = 1u << 12, kSelect = 1u << 13;
        SelectPs& s = selPs_;
        if (!s.holdTimer) {
            s.holdTimer = new QTimer(this);
            s.holdTimer->setSingleShot(true);
            s.holdTimer->setInterval(400);
            connect(s.holdTimer, &QTimer::timeout, this, [this] {
                if (!selPs_.down || selPs_.combo) return;
                selPs_.held = true;
                psSendPad();
            });
        }
        const bool sel = buttons & kSelect, start = buttons & kStart;
        if (sel && !s.down) {
            s.down = true;
            s.held = false;
            s.combo = start;
            if (!s.combo) s.holdTimer->start();
        }
        if (s.down && start && !s.combo) { s.combo = true; s.held = false; s.holdTimer->stop(); }
        if (!sel && s.down) {
            s.down = false;
            s.holdTimer->stop();
            if (!s.combo && !s.held) {   // a tap: PS pressed briefly now
                s.tapUntil = QDateTime::currentMSecsSinceEpoch() + 120;
                QTimer::singleShot(140, this, [this] { psSendPad(); });
            }
            s.held = false;
        }
        s.buttons = buttons; s.lx = lx; s.ly = ly; s.rx = rx; s.ry = ry; s.l2 = l2; s.r2 = r2;
        psSendPad();
    }
    veyamux::moonlight::setController(buttons, lx, ly, rx, ry, l2, r2);   // (each does nothing while its stream is not running)
    veyamux::gfn::setController(buttons, lx, ly, rx, ry, l2, r2);
    veyamux::xcloud::setController(buttons, lx, ly, rx, ry, l2, r2);
}

void PlayerBridge::psSendPad() {
    const SelectPs& s = selPs_;
    quint32 b = s.buttons & ~(1u << 13);
    if (s.held || QDateTime::currentMSecsSinceEpoch() < s.tapUntil) b |= 1u << 15;   // (the PS button)
    rp::setController(b, s.lx, s.ly, s.rx, s.ry, s.l2, s.r2);
}

// players 1-4 of a game. On a system without L2 (NES, SNES, Mega Drive, Game Boy, ...) player 1's L2 rewinds while
// held, when rewind is on.
void PlayerBridge::psPlayer(int player, quint32 buttons, double lx, double ly, double rx, double ry, double l2, double r2) {
    if (!retroActive_) return;
    if (player == 0 && retroRewindKey_ && retroRewind()) {
        // pressed past 3/4, let go below 1/4: a trigger that rests near half way (or a noisy one) cannot flicker it -
        // stepping back while a button is held makes the game see that button pressed again
        if (!retroRewinding_ && l2 > 0.75) retroRewinding_ = true;
        else if (retroRewinding_ && l2 < 0.25) retroRewinding_ = false;
        veyamux::retro::setRewinding(retroRewinding_);
        l2 = 0;
    }
    uint32_t b;
    if (retroMap_.empty()) {
        b = veyamux::retro::fromPlayStation(buttons, l2, r2);
    } else {
        // the D-pad and the stick clicks as always, the other buttons where this system's layout puts them
        constexpr quint32 fixed = (1u << 4) | (1u << 5) | (1u << 6) | (1u << 7) | (1u << 10) | (1u << 11) | (1u << 14);
        b = veyamux::retro::fromPlayStation(buttons & fixed, 0, 0);
        for (const auto& [id, phys] : retroMap_) {
            const bool down = phys == 16 ? l2 > 0.5 : phys == 17 ? r2 > 0.5 : phys >= 0 && (buttons & (1u << phys));
            if (down) b |= 1u << id;
        }
    }
    veyamux::retro::setPad(player, b, lx, ly, rx, ry);
}

// run-ahead and rewind, kept per system (games/<system>/runAhead, .../rewind); the defaults: 1 frame and rewind on for
// cartridge systems, off for CD systems and the 3D ones (their states are large and the emulators heavier)
static bool cdSystem(const QString& s) {
    return s == "psx" || s == "saturn" || s == "segacd" || s == "pcecd" || s == "n64" || s == "nds" || s == "dc" || s == "psp";
}
int PlayerBridge::retroRunAhead() const {
    return QSettings().value("games/" + retroSystem_ + "/runAhead", cdSystem(retroSystem_) ? 0 : 1).toInt();
}
void PlayerBridge::setRetroRunAhead(int frames) {
    QSettings().setValue("games/" + retroSystem_ + "/runAhead", frames);
    veyamux::retro::setRunAhead(frames);
    emit retroOptionsChanged();
}
bool PlayerBridge::retroRewind() const {
    return QSettings().value("games/" + retroSystem_ + "/rewind", !cdSystem(retroSystem_)).toBool();
}
void PlayerBridge::setRetroRewind(bool on) {
    QSettings().setValue("games/" + retroSystem_ + "/rewind", on);
    veyamux::retro::setRewind(on);
    if (!on) { veyamux::retro::setRewinding(false); retroRewinding_ = false; }
    emit retroOptionsChanged();
}
// ---- the controller layout per system (games/<system>/map: "<libretro id>:<controller button>,...")
namespace {
struct MapRow { int id; const char* name; int phys; };
// libretro's buttons as a SNES pad names them, and where they are by default (fromPlayStation)
constexpr MapRow kMapRows[] = {{0, "B", 0}, {8, "A", 1}, {1, "Y", 2}, {9, "X", 3}, {10, "L", 8}, {11, "R", 9},
                               {12, "L2", 16}, {13, "R2", 17}, {2, "Select", 13}, {3, "Start", 12}};
constexpr int kPhysOrder[] = {0, 1, 2, 3, 8, 9, 16, 17, 13, 12, -1};
} // namespace

void PlayerBridge::loadRetroMap() {
    retroMap_.clear();
    const QString s = QSettings().value("games/" + retroSystem_ + "/map").toString();
    if (s.isEmpty()) return;
    for (const MapRow& r : kMapRows) {
        int phys = r.phys;
        for (const QString& part : s.split(','))
            if (part.section(':', 0, 0).toInt() == r.id && part.contains(':')) phys = part.section(':', 1).toInt();
        retroMap_.push_back({r.id, phys});
    }
}

QVariantList PlayerBridge::retroMap() const {
    QVariantList out;
    for (size_t i = 0; i < std::size(kMapRows); ++i) {
        const int phys = retroMap_.empty() ? kMapRows[i].phys : retroMap_[i].second;
        out << QVariantMap{{"button", kMapRows[i].name}, {"phys", phys}};
    }
    return out;
}

void PlayerBridge::cycleRetroMap(int row) {
    if (row < 0 || row >= int(std::size(kMapRows))) return;
    if (retroMap_.empty()) for (const MapRow& r : kMapRows) retroMap_.push_back({r.id, r.phys});
    int& phys = retroMap_[size_t(row)].second;
    const auto at = std::find(std::begin(kPhysOrder), std::end(kPhysOrder), phys);
    phys = (at == std::end(kPhysOrder) || at + 1 == std::end(kPhysOrder)) ? kPhysOrder[0] : *(at + 1);
    QStringList parts;
    for (const auto& [id, p] : retroMap_) parts << QString::number(id) + ":" + QString::number(p);
    QSettings().setValue("games/" + retroSystem_ + "/map", parts.join(','));
    emit retroOptionsChanged();
}

void PlayerBridge::resetRetroMap() {
    QSettings().remove("games/" + retroSystem_ + "/map");
    retroMap_.clear();
    emit retroOptionsChanged();
}

QStringList PlayerBridge::retroCores() const {
    const veyamux::GameSystem* s = veyamux::gameSystem(retroSystem_);
    return s ? QString::fromLatin1(s->cores).split(',') : QStringList();
}
// games/<system>/core: GameLibrary::coreFor tries it first
QString PlayerBridge::retroCore() const {
    const QString c = QSettings().value("games/" + retroSystem_ + "/core").toString();
    return retroCores().contains(c) ? c : retroCoreRunning_;
}
void PlayerBridge::setRetroCore(const QString& core) {
    if (!retroCores().contains(core)) return;
    QSettings().setValue("games/" + retroSystem_ + "/core", core);
    emit retroOptionsChanged();
}
void PlayerBridge::retroRewindHold(bool held) { if (retroActive() && retroRewind()) veyamux::retro::setRewinding(held); }

// done / failed messages of the emulator (state saved, ...), shown as a notice
void PlayerBridge::retroNextDisc() { if (retroActive()) veyamux::retro::nextDisc(); }

void PlayerBridge::pollRetroMessage() {
    const int n = retroActive_ ? veyamux::retro::discCount() : 0, i = retroActive_ ? veyamux::retro::discIndex() + 1 : 0;
    if (n != retroDiscs_ || i != retroDisc_) { retroDiscs_ = n; retroDisc_ = i; emit retroDiscChanged(); }
    // light guns: which players are guns in this game, and how many guns have a player
    const int guns = retroActive_ ? veyamux::retro::info().guns : 0;
    const int gp = lightgunsOn_ ? veyamux::lightgun::players() : 0;
    if (guns != retroGuns_ || gp != retroGunPlayers_) { retroGuns_ = guns; retroGunPlayers_ = gp; emit retroGunsChanged(); }
    if (!retroActive_ && lightgunsOn_) { veyamux::lightgun::stop(); lightgunsOn_ = false; emit retroGunsChanged(); }
    if (!retroActive_) return;
    const std::string m = veyamux::retro::takeMessage();
    if (!m.empty()) showNotice(translateMessage(QString::fromStdString(m)));
}
