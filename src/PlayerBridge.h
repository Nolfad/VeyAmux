// QML-facing wrapper around veyamux::MediaEngine.
#pragma once
#include <QRectF>
#include <map>
#include <array>
#include "AppUpdate.h"
#include "DisplayIdleInhibitor.h"
#include <algorithm>
#include <cmath>
#include <QElapsedTimer>
#include <QSettings>
#include <mutex>
#include <deque>
#include <functional>
#include <thread>
#include <atomic>
#include <QStandardPaths>
#include "LiveVulkan.h"
#include "LowLatency.h"
#include "LosslessScaling.h"
#include "MediaEngine.h"
#include "StartMusic.h"
#include "ObsStream.h"
#include "Recorder.h"
#include "AudioMeter.h"
#include "ScreenCast.h"
#include "ScreenCastPortal.h"
#include <QImage>
#include <QMutex>
#include <QObject>
#include <QTimer>
#include <QHash>
#include <QSet>
#include <QJsonObject>
#include <QUrl>
#include <QVariantList>
#include <QPointer>
#include <QProcess>
#include <QWindow>
#include <memory>

class QProcess;
class LowLatency;
class ScreenTiming;
class PlayerBridge : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool hasMedia READ hasMedia NOTIFY mediaChanged)
    Q_PROPERTY(bool musicOn READ musicOn WRITE setMusicOn NOTIFY musicChanged)   // the start music
    Q_PROPERTY(bool animatedBackground READ animatedBackground WRITE setAnimatedBackground NOTIFY musicChanged)
    // the start screen's parts turned off in System (no capture card, no interest in films, ...): "capture", "remote",
    // "games", "media", "demo"
    Q_PROPERTY(QStringList startHidden READ startHidden NOTIFY startHiddenChanged)
    // VeyAmux Debug (PlayerBridgeDebug.cpp): the Debug tab, the full report and the benchmark
    Q_PROPERTY(bool debugBuild READ debugBuild CONSTANT)
    Q_PROPERTY(QString buildInfo READ buildInfo CONSTANT)
    Q_PROPERTY(bool benchRunning READ benchRunning NOTIFY benchChanged)
    Q_PROPERTY(QString benchText READ benchText NOTIFY benchChanged)
    Q_PROPERTY(double benchProgress READ benchProgress NOTIFY benchChanged)
    Q_PROPERTY(QString lastReport READ lastReport NOTIFY benchChanged)
    Q_PROPERTY(bool debugRestartNeeded READ debugRestartNeeded NOTIFY benchChanged)
    // VeyAmux Debug: the graphics card's hardware counters (VK_KHR_performance_query, RDNA 4 and other recent GPUs)
    Q_PROPERTY(bool gpuCountersAvailable READ gpuCountersAvailable NOTIFY benchChanged)
    Q_PROPERTY(bool gpuCounters READ gpuCounters WRITE setGpuCounters NOTIFY benchChanged)
    // "Find the best signal" in the capture dialog (PlayerBridgeSignalTest.cpp)
    Q_PROPERTY(bool signalTestRunning READ signalTestRunning NOTIFY signalTestChanged)
    Q_PROPERTY(QString signalTestText READ signalTestText NOTIFY signalTestChanged)
    Q_PROPERTY(double signalTestProgress READ signalTestProgress NOTIFY signalTestChanged)
    Q_PROPERTY(QVariantList signalTestResults READ signalTestResults NOTIFY signalTestChanged)
    // the demo scene (DemoSource.h): available in this build, running as the source, and how far its world is built
    Q_PROPERTY(bool demoAvailable READ demoAvailable CONSTANT)
    Q_PROPERTY(bool demoActive READ demoActive NOTIFY mediaChanged)
    Q_PROPERTY(bool retroActive READ retroActive NOTIFY mediaChanged)   // a game from the Games page runs
    Q_PROPERTY(bool retroTouch READ retroTouch NOTIFY mediaChanged)     // its console has a touchscreen (Nintendo DS)
    Q_PROPERTY(double pictureAspect READ pictureAspect NOTIFY mediaChanged)   // the source's picture, width / height
    Q_PROPERTY(int retroDiscs READ retroDiscs NOTIFY retroDiscChanged)  // discs of the game (0/1: one)
    // arcade: light guns (players 1 and 2 as guns in the games that have them, kept per system), whether the pointer
    // shows as a crosshair, and the running game's gun players (bit 0 player 1, bit 1 player 2)
    Q_PROPERTY(bool retroArcade READ retroArcade NOTIFY mediaChanged)
    Q_PROPERTY(bool retroLightgun READ retroLightgun WRITE setRetroLightgun NOTIFY retroOptionsChanged)
    Q_PROPERTY(bool retroCrosshair READ retroCrosshair WRITE setRetroCrosshair NOTIFY retroOptionsChanged)
    // the white border a Sinden light gun's camera aims by, around the screen in gun games: 0 off, 1-3 thin / medium /
    // thick (1 / 2 / 3 % of the screen's height; Sinden's own software uses 2 %)
    Q_PROPERTY(int retroGunBorder READ retroGunBorder WRITE setRetroGunBorder NOTIFY retroOptionsChanged)
    Q_PROPERTY(int retroGuns READ retroGuns NOTIFY retroGunsChanged)
    Q_PROPERTY(QString retroGunInfo READ retroGunInfo NOTIFY retroGunsChanged)   // the guns found, or how to get two
    // run-ahead (0-2 frames) and rewind for the running game's system
    Q_PROPERTY(int retroRunAhead READ retroRunAhead WRITE setRetroRunAhead NOTIFY retroOptionsChanged)
    Q_PROPERTY(bool retroRewind READ retroRewind WRITE setRetroRewind NOTIFY retroOptionsChanged)
    Q_PROPERTY(bool retroRewindOnL2 READ retroRewindOnL2 NOTIFY retroOptionsChanged)
    // the emulators this system can use (best first) and the one chosen for it (used from the next start)
    Q_PROPERTY(QStringList retroCores READ retroCores NOTIFY retroOptionsChanged)
    Q_PROPERTY(QString retroCore READ retroCore WRITE setRetroCore NOTIFY retroOptionsChanged)
    Q_PROPERTY(QString retroCoreRunning READ retroCoreRunning NOTIFY retroOptionsChanged)
    // the console's buttons and the controller button each one is on, kept per system:
    // [{button: "B", phys: 0}] (phys: Cross 0, Circle 1, Square 2, Triangle 3, L1 8, R1 9, Options 12, Share 13, L2 16, R2 17, -1 none)
    Q_PROPERTY(QVariantList retroMap READ retroMap NOTIFY retroOptionsChanged)
    // the page VeyAmux opens on: "" (the start screen), "games" or "media"
    Q_PROPERTY(QString startPage READ startPage WRITE setStartPage NOTIFY startPageChanged)
    Q_PROPERTY(int retroDisc READ retroDisc NOTIFY retroDiscChanged)    // the one in the tray (1 = the first)
    // subtitles (PlayerBridgeSubtitles.cpp): the tracks [{id, name, lang}], the one shown (-1 off), the line due now
    // (text, or a picture: its URL, its place on the video as fractions, the video's aspect)
    Q_PROPERTY(QVariantList subtitleTracks READ subtitleTracks NOTIFY subtitlesChanged)
    // sound tracks of a file [{id, name}] ("Dansk · AC-3 5.1"), and the one playing
    Q_PROPERTY(QVariantList audioTracks READ audioTracks NOTIFY mediaChanged)
    Q_PROPERTY(int audioTrack READ audioTrack WRITE setAudioTrack NOTIFY mediaChanged)
    Q_PROPERTY(int subtitleTrack READ subtitleTrack WRITE setSubtitleTrack NOTIFY subtitlesChanged)
    Q_PROPERTY(QString subtitleText READ subtitleText NOTIFY subtitleChanged)
    Q_PROPERTY(QString subtitleImage READ subtitleImage NOTIFY subtitleChanged)
    Q_PROPERTY(QRectF subtitleBox READ subtitleBox NOTIFY subtitleChanged)
    Q_PROPERTY(double subtitleAspect READ subtitleAspect NOTIFY subtitleChanged)
    Q_PROPERTY(double demoProgress READ demoProgress NOTIFY demoChanged)
    Q_PROPERTY(bool live READ live NOTIFY mediaChanged)
    Q_PROPERTY(bool playing READ playing NOTIFY playingChanged)
    Q_PROPERTY(double position READ position NOTIFY positionChanged)
    Q_PROPERTY(double duration READ duration NOTIFY mediaChanged)
    Q_PROPERTY(QString title READ title NOTIFY mediaChanged)
    Q_PROPERTY(QString mediaInfo READ mediaInfo NOTIFY mediaChanged)
    Q_PROPERTY(double volume READ volume WRITE setVolume NOTIFY audioChanged)
    // Audio offset in ms (positive = sound later); capture can only delay the sound
    Q_PROPERTY(int audioDelay READ audioDelay WRITE setAudioDelay NOTIFY audioChanged)
    // Output device (sink name, "" = system default) and loudness levelling
    Q_PROPERTY(QString audioOutput READ audioOutput WRITE setAudioOutput NOTIFY audioChanged)
    Q_PROPERTY(bool normalize READ normalize WRITE setNormalize NOTIFY audioChanged)
    Q_PROPERTY(bool surround READ surround WRITE setSurround NOTIFY audioChanged)        // 5.1 films as 5.1
    Q_PROPERTY(int subtitleSize READ subtitleSize WRITE setSubtitleSize NOTIFY subtitleStyleChanged)   // 0 small .. 3 largest
    Q_PROPERTY(bool muted READ muted WRITE setMuted NOTIFY audioChanged)
    // spectrum of the source's sound (before volume and mute): 24 bands 0..1, ~30 updates per second
    Q_PROPERTY(QVariantList audioBands READ audioBands NOTIFY audioMeterChanged)
    Q_PROPERTY(bool audioActive READ audioActive NOTIFY audioMeterChanged)
    // the menu (with the spectrum) is open: only then is the meter sent to the UI, 30 times a second
    Q_PROPERTY(bool meterWanted READ meterWanted WRITE setMeterWanted)
    Q_PROPERTY(QString gpuName READ gpuName NOTIFY statsChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(QString perf READ perf NOTIFY statsChanged)
    Q_PROPERTY(double videoAspect READ videoAspect NOTIFY frameReady)
    // enhancement
    Q_PROPERTY(bool enhance READ enhance WRITE setEnhance NOTIFY enhanceChanged)
    Q_PROPERTY(double scale READ scale WRITE setScale NOTIFY enhanceChanged)
    Q_PROPERTY(int upscaler READ upscaler WRITE setUpscaler NOTIFY enhanceChanged)
    Q_PROPERTY(bool nvidiaRuntimeInstalled READ nvidiaRuntimeInstalled NOTIFY nvidiaInstallChanged)
    Q_PROPERTY(bool nvidiaInstalling READ nvidiaInstalling NOTIFY nvidiaInstallChanged)
    Q_PROPERTY(QString nvidiaInstallStatus READ nvidiaInstallStatus NOTIFY nvidiaInstallChanged)
    Q_PROPERTY(bool nvidiaVfgActive READ nvidiaVfgActive NOTIFY statsChanged)
    Q_PROPERTY(int nvidiaQuality READ nvidiaQuality WRITE setNvidiaQuality NOTIFY enhanceChanged)
    Q_PROPERTY(bool nvidiaAutoRegulate READ nvidiaAutoRegulate WRITE setNvidiaAutoRegulate NOTIFY enhanceChanged)
    Q_PROPERTY(QString nvidiaRegulationStatus READ nvidiaRegulationStatus NOTIFY statsChanged)
    Q_PROPERTY(QString nvidiaVfgError READ nvidiaVfgError NOTIFY statsChanged)
    // AMD FSR 4 add-on: 0 the GPU cannot run it, 1 not installed, 2 downloading, 3 ready, 4 not offered yet
    Q_PROPERTY(int fsr4State READ fsr4State NOTIFY fsr4Changed)
    Q_PROPERTY(QString fsr4Text READ fsr4Text NOTIFY fsr4Changed)
    Q_PROPERTY(QString upscalerError READ upscalerError NOTIFY statsChanged)
    Q_PROPERTY(QString fsr4Path READ fsr4Path NOTIFY statsChanged)   // "FP8" / "INT8" while FSR 4 runs
    // Frame generation: 0 off, 2 Lossless Scaling fixed 2x (default), 3 Lossless Scaling fixed 3x
    Q_PROPERTY(int frameGenMode READ frameGenMode WRITE setFrameGenMode NOTIFY enhanceChanged)
    Q_PROPERTY(bool lsfgPerformance READ lsfgPerformance WRITE setLsfgPerformance NOTIFY lsfgChanged)
    Q_PROPERTY(int lsfgFlowPercent READ lsfgFlowPercent NOTIFY lsfgChanged)
    // OBS browser source (local MJPEG stream + saved HTML file)
    Q_PROPERTY(bool obsEnabled READ obsEnabled WRITE setObsEnabled NOTIFY obsChanged)
    Q_PROPERTY(int obsHeight READ obsHeight WRITE setObsHeight NOTIFY obsChanged)
    Q_PROPERTY(int obsViewers READ obsViewers NOTIFY obsChanged)
    Q_PROPERTY(QString obsUrl READ obsUrl NOTIFY obsChanged)
    Q_PROPERTY(QString obsFile READ obsFile NOTIFY obsChanged)
    Q_PROPERTY(QString obsError READ obsError NOTIFY obsChanged)
    // Lossless Scaling (lsfg-vk): state code for the UI, see lsfgState()
    Q_PROPERTY(QString lsfgState READ lsfgState NOTIFY lsfgChanged)
    Q_PROPERTY(QString lsfgFolder READ lsfgFolder NOTIFY lsfgChanged)
    Q_PROPERTY(QString lsfgLog READ lsfgLog NOTIFY lsfgChanged)
    Q_PROPERTY(bool lsfgActive READ lsfgActive NOTIFY lsfgChanged)
    Q_PROPERTY(bool restartNeeded READ restartNeeded NOTIFY lsfgChanged)
    Q_PROPERTY(int lsfgMultiplier READ lsfgMultiplier NOTIFY lsfgChanged)
    // afmf-linux (frame generation mode 8): "active", "restart" (chosen, VeyAmux must start again), "ready", "noLayer",
    // "noVulkanUi", "crashed"
    Q_PROPERTY(QString afmfState READ afmfState NOTIFY lsfgChanged)
    Q_PROPERTY(QString afmfLayer READ afmfLayer NOTIFY lsfgChanged)
    // lsfg-vk 2 install (when only lsfg-vk 1 is found): "" / "busy" / "done" / "error", and the text to show
    Q_PROPERTY(QString lsfgInstall READ lsfgInstall NOTIFY lsfgChanged)
    Q_PROPERTY(QString lsfgInstallText READ lsfgInstallText NOTIFY lsfgChanged)
    // frame generation paused automatically while the capture runs at ~120 Hz (the game is already fast)
    Q_PROPERTY(bool fgPaused READ fgPaused NOTIFY lsfgChanged)
    Q_PROPERTY(double displayHz READ displayHz NOTIFY lsfgChanged)
    Q_PROPERTY(bool fxaa READ fxaa WRITE setFxaa NOTIFY enhanceChanged)
    Q_PROPERTY(bool deflicker READ deflicker WRITE setDeflicker NOTIFY enhanceChanged)
    Q_PROPERTY(bool retroTv READ retroTv WRITE setRetroTv NOTIFY enhanceChanged)
    // UI theme: vice / code / inferno / retro (Theme.qml), saved as ui/theme
    Q_PROPERTY(QString theme READ theme WRITE setTheme NOTIFY themeChanged)
    // UI language: languageChoice is auto or a code (saved as ui/lang); language is the one in use
    Q_PROPERTY(QString language READ language NOTIFY languageChanged)
    Q_PROPERTY(QString languageChoice READ languageChoice WRITE setLanguageChoice NOTIFY languageChanged)
    Q_PROPERTY(int retroLines READ retroLines WRITE setRetroLines NOTIFY enhanceChanged)
    // pixel-perfect scaling (EnhanceSettings::pixelPerfect); pixelDisplay = the display enlarges with sharp pixels now
    Q_PROPERTY(bool pixelPerfect READ pixelPerfect WRITE setPixelPerfect NOTIFY enhanceChanged)
    Q_PROPERTY(int pixelGrid READ pixelGrid WRITE setPixelGrid NOTIFY enhanceChanged)
    Q_PROPERTY(QString pixelGridSize READ pixelGridSize NOTIFY enhanceChanged)
    // Denoise: 0 off, 1 spatial (NLM), 2 temporal, 3 both; strength 0 light, 1 medium, 2 strong
    Q_PROPERTY(int denoise READ denoise WRITE setDenoise NOTIFY enhanceChanged)
    // HDR capture (P010): brightest level of the source in nits (tone-mapped to SDR)
    Q_PROPERTY(int hdrPeak READ hdrPeak WRITE setHdrPeak NOTIFY enhanceChanged)
    // VRR mode: the game's own pictures at an even pace (frame generation off); vsync changes need a restart
    // HDR display output (experimental): requested in the settings (takes effect at the next start) / actually running
    Q_PROPERTY(bool hdrOutput READ hdrOutput WRITE setHdrOutput NOTIFY enhanceChanged)
    Q_PROPERTY(bool hdrOutputActive READ hdrOutputActive NOTIFY enhanceChanged)
    Q_PROPERTY(bool hdrOutputRestart READ hdrOutputRestart NOTIFY enhanceChanged)
    Q_PROPERTY(int displayPeak READ displayPeak WRITE setDisplayPeak NOTIFY enhanceChanged)
    Q_PROPERTY(int displayPeakEdid READ displayPeakEdid NOTIFY enhanceChanged)
    Q_PROPERTY(bool hdrOutputXwayland READ hdrOutputXwayland NOTIFY enhanceChanged)
    Q_PROPERTY(bool hdrOutputNoVulkan READ hdrOutputNoVulkan NOTIFY enhanceChanged)
    // 0 = HDR10 (PQ), 1 = scRGB: the swapchain format chosen in the settings / the one this run uses
    Q_PROPERTY(int hdrMode READ hdrMode WRITE setHdrMode NOTIFY enhanceChanged)
    Q_PROPERTY(int hdrModeActive READ hdrModeActive NOTIFY enhanceChanged)
    // start inside gamescope (HDR + VRR through gamescope's XWayland); takes effect at the next start
    Q_PROPERTY(bool gamescope READ gamescope WRITE setGamescope NOTIFY enhanceChanged)
    Q_PROPERTY(bool gamescopeAvailable READ gamescopeAvailable CONSTANT)
    Q_PROPERTY(bool inGamescope READ inGamescope CONSTANT)
    Q_PROPERTY(bool gamescopeRestart READ gamescopeRestart NOTIFY enhanceChanged)
    Q_PROPERTY(bool vrr READ vrr WRITE setVrr NOTIFY enhanceChanged)
    // frame pacing repair for frame generation (MediaEngine / FramePacingRepair.h)
    Q_PROPERTY(bool pacingRepair READ pacingRepair WRITE setPacingRepair NOTIFY enhanceChanged)
    // AMD Anti-Lag / NVIDIA Reflex for the window (LowLatency); method is empty when the GPU/driver has neither
    Q_PROPERTY(bool lowLatency READ lowLatency WRITE setLowLatencyOn NOTIFY enhanceChanged)
    Q_PROPERTY(QString lowLatencyMethod READ lowLatencyMethod NOTIFY enhanceChanged)   // set after the window exists (main.cpp)
    Q_PROPERTY(bool hudLock READ hudLock WRITE setHudLock NOTIFY enhanceChanged)
    // VeyAmux Debug: which in-between frames FSR frame generation makes (0 FSR 3.1.6, 1 afmf-linux's, 2 VeyAmux's own)
    Q_PROPERTY(int fgInterp READ fgInterp WRITE setFgInterp NOTIFY enhanceChanged)
    Q_PROPERTY(int fgMult READ fgMult WRITE setFgMult NOTIFY enhanceChanged)
    Q_PROPERTY(int fgNeural READ fgNeural WRITE setFgNeural NOTIFY enhanceChanged)
    // the desktop has VRR on for a screen while Lossless Scaling is chosen: lsfg-vk 2 cannot pace its frames then
    Q_PROPERTY(bool lsfgVrrWarning READ lsfgVrrWarning NOTIFY lsfgChanged)
    // frame generation asks for more pictures than the screen shows (30 fps x 3 on a 60 Hz screen): its text, or empty
    Q_PROPERTY(QString fgOverRefresh READ fgOverRefresh NOTIFY lsfgChanged)
    Q_PROPERTY(QString vrrScreens READ vrrScreens NOTIFY lsfgChanged)
    Q_PROPERTY(bool vrrRestartNeeded READ vrrRestartNeeded NOTIFY enhanceChanged)
    Q_PROPERTY(int denoiseStrength READ denoiseStrength WRITE setDenoiseStrength NOTIFY enhanceChanged)
    Q_PROPERTY(int fxaaQuality READ fxaaQuality WRITE setFxaaQuality NOTIFY enhanceChanged)
    // Named settings profiles (picture settings + audio delay); a profile can be bound to a capture signal and is then
    // applied automatically when that signal is opened. Keys 1-9 load profile 1-9.
    Q_PROPERTY(QStringList profiles READ profiles NOTIFY profilesChanged)
    Q_PROPERTY(QString notice READ notice NOTIFY noticeChanged)   // short confirmation (profile loaded, clip saved)
    Q_PROPERTY(QString activeProfile READ activeProfile NOTIFY profilesChanged)
    Q_PROPERTY(QString signalKey READ signalKey NOTIFY mediaChanged)
    // Instant replay / recording / screenshots
    Q_PROPERTY(bool replay READ replay WRITE setReplay NOTIFY recChanged)
    Q_PROPERTY(int replaySeconds READ replaySeconds WRITE setReplaySeconds NOTIFY recChanged)
    Q_PROPERTY(int recHeight READ recHeight WRITE setRecHeight NOTIFY recChanged)
    Q_PROPERTY(bool recording READ recording NOTIFY recChanged)
    Q_PROPERTY(QString recInfo READ recInfo NOTIFY recTick)
    // before/after comparison clips: layout 1 split, 2 side by side, 3 vertical (9:16), 4 reveal; length in seconds
    Q_PROPERTY(int compareLayout READ compareLayout WRITE setCompareLayout NOTIFY recChanged)
    Q_PROPERTY(int compareSeconds READ compareSeconds WRITE setCompareSeconds NOTIFY recChanged)
    Q_PROPERTY(bool comparing READ comparing NOTIFY recChanged)
    Q_PROPERTY(int markers READ markers NOTIFY recTick)
    // updates from inside the app (AppUpdate.h): "", checking, uptodate, available, downloading, ready, error
    Q_PROPERTY(QString updateState READ updateState NOTIFY updateChanged)
    Q_PROPERTY(QString updateVersion READ updateVersion NOTIFY updateChanged)
    Q_PROPERTY(QString updateText READ updateText NOTIFY updateChanged)
    Q_PROPERTY(QString updateNotes READ updateNotes NOTIFY updateChanged)
    Q_PROPERTY(bool inAppUpdatesEnabled READ inAppUpdatesEnabled CONSTANT)
    Q_PROPERTY(bool updateSelf READ updateSelf CONSTANT)   // runs as an AppImage that can be replaced
    Q_PROPERTY(bool autoUpdateCheck READ autoUpdateCheck WRITE setAutoUpdateCheck NOTIFY updateChanged)
    Q_PROPERTY(QString appVersion READ appVersion CONSTANT)   // clip markers in the recording that runs
    // Live stream (RTMP): 0 = Twitch, 1 = YouTube, 2 = own server URL; the key is kept in the settings file
    Q_PROPERTY(bool streaming READ streaming NOTIFY recChanged)
    // Frame-time overlay (F3): intervals between pictures on screen (ms, newest last) and a summary line
    Q_PROPERTY(bool overlay READ overlay WRITE setOverlay NOTIFY overlayChanged)
    Q_PROPERTY(QVariantList overlayGraph READ overlayGraph NOTIFY overlayTick)
    Q_PROPERTY(QString overlayStats READ overlayStats NOTIFY overlayTick)
    Q_PROPERTY(double overlayTarget READ overlayTarget NOTIFY overlayTick)
    Q_PROPERTY(int streamService READ streamService WRITE setStreamService NOTIFY recChanged)
    Q_PROPERTY(QString streamKey READ streamKey WRITE setStreamKey NOTIFY recChanged)
    Q_PROPERTY(QString streamServer READ streamServer WRITE setStreamServer NOTIFY recChanged)
    Q_PROPERTY(int streamKbps READ streamKbps WRITE setStreamKbps NOTIFY recChanged)
    Q_PROPERTY(double sharpen READ sharpen WRITE setSharpen NOTIFY enhanceChanged)
    Q_PROPERTY(double exposure READ exposure WRITE setExposure NOTIFY enhanceChanged)
    Q_PROPERTY(double contrast READ contrast WRITE setContrast NOTIFY enhanceChanged)
    Q_PROPERTY(double saturation READ saturation WRITE setSaturation NOTIFY enhanceChanged)
    Q_PROPERTY(bool smaa READ smaa WRITE setSmaa NOTIFY enhanceChanged)            // anti-aliasing: SMAA instead of FXAA
    Q_PROPERTY(double texture READ texture WRITE setTexture NOTIFY enhanceChanged)   // colour effects, -1..1
    Q_PROPERTY(double clarity READ clarity WRITE setClarity NOTIFY enhanceChanged)
    Q_PROPERTY(double dehaze READ dehaze WRITE setDehaze NOTIFY enhanceChanged)
    // PlayStation Remote Play (RemotePlay.h): consoles found on the network merged with the registered ones,
    // [{id, name, host, ps5, ready, registered, app, passcode}]
    Q_PROPERTY(QVariantList psConsoles READ psConsoles NOTIFY psChanged)
    Q_PROPERTY(bool psHasAccount READ psHasAccount NOTIFY psChanged)
    Q_PROPERTY(QString psBusy READ psBusy NOTIFY psChanged)          // what is running ("" = nothing)
    Q_PROPERTY(QString psMessage READ psMessage NOTIFY psChanged)    // the last error / result
    Q_PROPERTY(bool psMessageError READ psMessageError NOTIFY psChanged)
    Q_PROPERTY(int psHeight READ psHeight WRITE setPsHeight NOTIFY psChanged)   // 360 / 540 / 720 / 1080
    Q_PROPERTY(int psBitrate READ psBitrate WRITE setPsBitrate NOTIFY psChanged)   // kbit/s, 0 = the console's own
    Q_PROPERTY(int psHaptics READ psHaptics WRITE setPsHaptics NOTIFY psChanged)   // DualSense: 0 off, 1 rumble, 2 haptics
    Q_PROPERTY(int psVibration READ psVibration WRITE setPsVibration NOTIFY psChanged)   // 25..100 %
    Q_PROPERTY(bool psTouchpad READ psTouchpad WRITE setPsTouchpad NOTIFY psChanged)   // the picture as touchpad
    // streaming services (PlayerBridgeWeb.cpp): [{id, name}], "needBrowser" / "noWidevine" / "ready" / "signIn"
    Q_PROPERTY(QVariantList webServices READ webServices CONSTANT)
    Q_PROPERTY(QString webState READ webState NOTIFY webChanged)
    Q_PROPERTY(QString webMessage READ webMessage NOTIFY webChanged)
    Q_PROPERTY(bool webActive READ webActive NOTIFY mediaChanged)
    Q_PROPERTY(bool xcMic READ xcMic WRITE setXcMic NOTIFY psChanged)   // Xbox Cloud: the microphone in games
    Q_PROPERTY(bool gfnHdr READ gfnHdr WRITE setGfnHdr NOTIFY psChanged)   // GeForce NOW in HDR (when the game has it)
    Q_PROPERTY(bool psMotion READ psMotion WRITE setPsMotion NOTIFY psChanged)   // gyro / accelerometer to the console
    Q_PROPERTY(bool psHandheldPads READ psHandheldPads WRITE setPsHandheldPads NOTIFY psChanged)   // Deck / Legion Go pads
    Q_PROPERTY(int psOnEnd READ psOnEnd WRITE setPsOnEnd NOTIFY psChanged)   // closing: 0 ask, 1 rest mode, 2 leave on
    Q_PROPERTY(bool psInternet READ psInternet WRITE setPsInternet NOTIFY psChanged)   // over the internet when away
    Q_PROPERTY(bool psInternetReady READ psInternetReady NOTIFY psChanged)   // the sign-in can do it
    Q_PROPERTY(bool psMic READ psMic NOTIFY psChanged)
    Q_PROPERTY(int psFps READ psFps WRITE setPsFps NOTIFY psChanged)            // 30 / 60
    Q_PROPERTY(bool psHdr READ psHdr WRITE setPsHdr NOTIFY psChanged)           // PS5: HDR picture
    Q_PROPERTY(bool psActive READ psActive NOTIFY mediaChanged)
    Q_PROPERTY(bool psStreaming READ psStreaming NOTIFY mediaChanged)   // a PlayStation stream (not Moonlight etc.)
    // Moonlight (Moonlight.h): the PCs added, [{id, name, address, paired, online, currentGame, apps: [{id, name}]}];
    // the PIN shown while pairing; the picture asked for
    Q_PROPERTY(QVariantList mlHosts READ mlHosts NOTIFY psChanged)
    Q_PROPERTY(QString mlPin READ mlPin NOTIFY psChanged)
    Q_PROPERTY(QString mlPairingId READ mlPairingId NOTIFY psChanged)   // the PC the PIN is for
    Q_PROPERTY(int mlHeight READ mlHeight WRITE setMlHeight NOTIFY psChanged)   // 720 / 1080 / 1440 / 2160
    Q_PROPERTY(int mlFps READ mlFps WRITE setMlFps NOTIFY psChanged)            // 30 / 60 / 120
    Q_PROPERTY(bool mlHdr READ mlHdr WRITE setMlHdr NOTIFY psChanged)
    // GeForce NOW (Gfn.h, the add-on GfnAddon.h, OpenNOW's core): where it stands ("missing", "installing", "starting",
    // "error", "signedOut", "signIn", "ready", "launching", "queue"), the sign-in code, the account's games
    Q_PROPERTY(QString gfnState READ gfnState NOTIFY gfnChanged)
    Q_PROPERTY(QString gfnMessage READ gfnMessage NOTIFY gfnChanged)
    Q_PROPERTY(QString gfnCode READ gfnCode NOTIFY gfnChanged)
    Q_PROPERTY(QString gfnUrl READ gfnUrl NOTIFY gfnChanged)
    Q_PROPERTY(QString gfnUser READ gfnUser NOTIFY gfnChanged)
    Q_PROPERTY(QVariantList gfnGames READ gfnGames NOTIFY gfnChanged)
    Q_PROPERTY(QVariantList remoteRecent READ remoteRecent NOTIFY remoteRecentChanged)
    Q_PROPERTY(int gfnProgress READ gfnProgress NOTIFY gfnChanged)
    // Xbox Cloud (Xcloud.h, the browser BrowserAddon.h): "missing", "installing", "ready", "signIn" (the visible browser
    // is open), the download's progress, a message
    Q_PROPERTY(QString xcState READ xcState NOTIFY xcChanged)
    Q_PROPERTY(QString xcMessage READ xcMessage NOTIFY xcChanged)
    Q_PROPERTY(int xcProgress READ xcProgress NOTIFY xcChanged)
public:
    explicit PlayerBridge(const QString& shaderDir, QObject* parent = nullptr);
    ~PlayerBridge() override;

    bool hasMedia() const { return engine_.isOpen(); }
    bool demoAvailable() const;
    bool demoActive() const { return demoActive_ && engine_.isOpen(); }
    bool retroActive() const { return retroActive_ && engine_.isOpen(); }
    bool retroTouch() const { return retroActive() && retroSystem_ == QLatin1String("nds"); }
    double pictureAspect() const {
        const auto& i = engine_.info();
        return i.width > 0 && i.height > 0 ? double(i.width) / i.height : 16.0 / 9.0;
    }
    // the touchscreen of the game (x / y 0..1 of its picture)
    Q_INVOKABLE void retroPointer(bool down, double x, double y);
    bool retroArcade() const { return retroActive() && retroSystem_ == QLatin1String("arcade"); }
    bool retroLightgun() const;
    void setRetroLightgun(bool on);
    bool retroCrosshair() const;
    int retroGunBorder() const;
    void setRetroGunBorder(int size);
    void setRetroCrosshair(bool on);
    int retroGuns() const { return retroGuns_; }
    QString retroGunInfo() const;
    // the window's pointer as player 1's gun: x / y 0..1 across the picture, buttons Qt's (left trigger, right reload,
    // middle aux A); and where the picture lies on the screen (0..1 of it), for the guns read from their devices
    Q_INVOKABLE void retroGunMouse(double x, double y, int buttons);
    Q_INVOKABLE void setGunView(double x, double y, double w, double h);
    int retroDiscs() const { return retroDiscs_; }
    int retroRunAhead() const;
    void setRetroRunAhead(int frames);
    bool retroRewind() const;
    void setRetroRewind(bool on);
    bool retroRewindOnL2() const { return retroRewindKey_; }
    QStringList retroCores() const;
    QString retroCore() const;
    void setRetroCore(const QString& core);
    QString retroCoreRunning() const { return retroCoreRunning_; }
    QVariantList retroMap() const;
    Q_INVOKABLE void cycleRetroMap(int row);       // the next controller button for that console button
    Q_INVOKABLE void resetRetroMap();
    QString startPage() const { return QSettings().value("ui/startPage").toString(); }
    void setStartPage(const QString& p) { QSettings().setValue("ui/startPage", p); emit startPageChanged(); }
    int retroDisc() const { return retroDisc_; }
    QVariantList subtitleTracks() const;
    QVariantList audioTracks() const;
    int audioTrack() const { return engine_.isOpen() && !engine_.isLive() ? engine_.audioTrack() : -1; }
    int subtitleTrack() const;
    QString subtitleText() const { return subText_; }
    QString subtitleImage() const { return subImageUrl_; }
    QRectF subtitleBox() const { return subBox_; }
    double subtitleAspect() const { return subAspect_; }
    static class QQuickImageProvider* subtitleImageProvider();   // "image://subs/..."
    // a subtitle file's contents for the open video (from a media server); announce: pick it if it fits the
    // remembered language and tell the UI
    void addSubtitleData(const QByteArray& data, const QString& title, const QString& lang, const QString& ext, bool announce = true);
    double demoProgress() const { return demoProgress_; }
    bool live() const { return engine_.isLive(); }
    bool playing() const { return engine_.playing(); }
    double position() const { return engine_.isOpen() ? engine_.position() : 0.0; }
    double duration() const { return engine_.info().duration; }
    QString title() const {
        const QString t = QString::fromStdString(engine_.info().title);
        if (!streamTitle_.isEmpty()) return streamTitle_;
        if (retroActive_) return QString::fromStdString(engine_.info().title).section(": ", 1);   // "Capture: <game>"
        return engine_.info().videoCodec == "PipeWire" ? L("Screen share: window / screen", "Skærmdeling: vindue / skærm") : t;
    }
    QString mediaInfo() const;
    QString outputFpsText(double srcFps) const;
    double frameGenBaseFps() const;
    double volume() const { return volume_; }
    bool muted() const { return muted_; }
    QString gpuName() const { return gpuName_; }
    QString status() const { return status_; }
    QString perf() const { return perf_; }
    double videoAspect() const { return aspect_; }
    bool enhance() const { return s_.enabled; }
    double scale() const { return s_.scale; }
    int upscaler() const { return int(s_.upscaler); }
    bool nvidiaRuntimeInstalled() const;
    bool nvidiaInstalling() const { return nvidiaInstaller_ != nullptr; }
    QString nvidiaInstallStatus() const { return translateMessage(nvidiaInstallStatus_); }
    int nvidiaQuality() const { return s_.nvidiaQuality; }
    bool nvidiaAutoRegulate() const { return s_.nvidiaAutoRegulate; }
    void setNvidiaQuality(int level) { s_.nvidiaQuality = qBound(0, level, 2); QSettings().setValue("enh/nvidiaQuality", s_.nvidiaQuality); applyEnhance(); }
    void setNvidiaAutoRegulate(bool value) { s_.nvidiaAutoRegulate = value; QSettings().setValue("enh/nvidiaAutoRegulate", value); applyEnhance(); }
    QString nvidiaRegulationStatus() const;
    QString nvidiaQualityName(int level) const;
    Q_INVOKABLE void installNvidiaRuntime();
    bool nvidiaVfgActive() const { return s_.frameGen == veyamux::FrameGenMode::NvidiaVfg && liveVulkanActive() && liveVk_->nvidiaVfgActive(); }
    QString nvidiaVfgError() const {
        if (!engine_.isOpen() || s_.frameGen != veyamux::FrameGenMode::NvidiaVfg) return {};
        if (!liveVulkanActive()) return L("NVIDIA VFG requires live capture with the Vulkan renderer.");
        return translateMessage(liveVk_->nvidiaVfgError());
    }
    QString upscalerError() const { return upError_; }
    QString fsr4Path() const { return liveVk_ && s_.upscaler == veyamux::Upscaler::AmdFsr4 ? liveVk_->fsr4Path() : QString(); }
    bool fxaa() const { return s_.fxaa; }
    bool deflicker() const { return s_.deflicker; }
    bool retroTv() const { return s_.retroTv; }
    QString theme() const { return theme_; }
    QString language() const { return lang_; }
    QString languageChoice() const { return langChoice_; }
    void setLanguageChoice(const QString& c);
    static QString systemLanguage();
    void setTheme(const QString& t);
    int retroLines() const { return s_.retroLines; }
    bool pixelPerfect() const { return s_.pixelPerfect; }
    int pixelGrid() const { return s_.pixelGrid; }
    bool pixelDisplay() const { return s_.pixelActive(); }
    QString pixelGridSize() const { return s_.gridW > 0 ? QStringLiteral("%1×%2").arg(s_.gridW).arg(s_.gridH) : QString(); }
    int denoise() const { return int(s_.denoise); }
    int hdrPeak() const { return int(std::lround(s_.hdrPeak)); }
    void setHdrPeak(int v) { s_.hdrPeak = float(std::clamp(v, 203, 10000)); QSettings().setValue("enh/hdrPeak", hdrPeak()); applyEnhance(); }
    bool vrr() const { return s_.vrr; }
    bool pacingRepair() const { return s_.pacingRepair; }
    bool hudLock() const { return s_.hudLock; }
    void setHudLock(bool v) { s_.hudLock = v; QSettings().setValue("enh/hudLock", v); applyEnhance(); }
    int fgInterp() const { return s_.fgInterp; }
    void setFgInterp(int v) { s_.fgInterp = std::clamp(v, 0, 2); QSettings().setValue("enh/fgInterp", s_.fgInterp); applyEnhance(); }
    int fgMult() const { return s_.fgMult; }
    int fgNeural() const { return s_.fgNeural; }
    void setFgNeural(int v) { s_.fgNeural = std::clamp(v, 0, 2); QSettings().setValue("enh/fgNeural", s_.fgNeural); applyEnhance(); }
    void setFgMult(int v) { s_.fgMult = std::clamp(v, 2, 4); QSettings().setValue("enh/fgMult", s_.fgMult); applyEnhance(); }
    void setPacingRepair(bool v) { s_.pacingRepair = v; QSettings().setValue("enh/pacingRepair", v); applyEnhance(); }
    bool lsfgVrrWarning() const { return desktopVrr_ && s_.lsfgFg(); }
    QString vrrScreens() const { return vrrScreens_; }
    Q_INVOKABLE void checkDesktopVrr();
    bool desktopVrr_ = false, vrrNoticed_ = false;
    QString vrrScreens_;
    QElapsedTimer pacingClock_;
    double pacingShown_ = -1;
    void setVrr(bool v) { s_.vrr = v; QSettings().setValue("enh/vrr", v); applyEnhance(); }
    // vsync is chosen at start: VRR mode with frame generation off wants it on
    bool vrrRestartNeeded() const { return (s_.vrr && s_.frameGen == veyamux::FrameGenMode::Off) != vrrAtStart_; }
    void setVrrAtStart(bool v) { vrrAtStart_ = v; }
    bool hdrOutput() const { return hdrOutWanted_; }
    void setHdrOutput(bool v) { hdrOutWanted_ = v; QSettings().setValue("enh/hdrOut", v); s_.hdrOut = v && hdrOutActive_; applyEnhance(); }
    bool hdrOutputActive() const { return s_.hdrOut; }
    bool hdrOutputRestart() const { return hdrOutWanted_ != hdrOutAtStart_ || (hdrOutWanted_ && hdrMode_ != hdrModeAtStart_); }
    int hdrMode() const { return hdrMode_; }
    void setHdrMode(int m) { hdrMode_ = m == 1 ? 1 : 0; QSettings().setValue("enh/hdrMode", hdrMode_); emit enhanceChanged(); }
    int hdrModeActive() const { return hdrModeAtStart_; }
    bool gamescope() const { return QSettings().value("ui/gamescope", false).toBool(); }
    void setGamescope(bool v) { QSettings().setValue("ui/gamescope", v); emit enhanceChanged(); }
    bool gamescopeRestart() const { return gamescope() != gamescopeAtStart_; }
    bool gamescopeAtStart_ = QSettings().value("ui/gamescope", false).toBool();
    bool gamescopeAvailable() const { return qEnvironmentVariable("VEYAMUX_GAMESCOPE") == "1" && !QStandardPaths::findExecutable("gamescope").isEmpty(); }
    bool inGamescope() const { return qEnvironmentVariableIsSet("GAMESCOPE_WAYLAND_DISPLAY") || qEnvironmentVariableIsSet("VEYAMUX_IN_GAMESCOPE"); }
    void setHdrModeAtStart(int m) { hdrModeAtStart_ = m; emit enhanceChanged(); }
    // 0 = automatic (the display's own maximum from its EDID, 1000 nits if it does not say)
    int displayPeak() const { return peakAuto_ ? 0 : int(std::lround(s_.displayPeak)); }
    void setDisplayPeak(int v);
    int displayPeakEdid() const { return edidPeak_; }   // 0 = unknown
    // EDID HDR static metadata: the display's maximum luminance in nits for a DRM connector ("DP-1"), 0 if not given
    static int edidPeakNits(const QString& connector);
    static int edidPeakFromBytes(const QByteArray& edid);
    // main(): what this run asked Qt for, and whether the window really got an HDR (scRGB) swapchain
    void setHdrOutputState(bool requested, bool active) {
        hdrOutAtStart_ = requested; hdrOutActive_ = requested && active; s_.hdrOut = hdrOutWanted_ && hdrOutActive_; applyEnhance();
    }
    // HDR output mode: the finished picture is PQ-coded; this turns a copy of it back into normal SDR (OBS, files)
    QImage sdrCopy(QImage img) const;
    bool hdrOutputXwayland() const { return hdrOutXwayland_; }
    bool hdrOutputNoVulkan() const { return hdrOutNoVulkan_; }
    void setHdrOutputNoVulkan(bool v) { hdrOutNoVulkan_ = v; emit enhanceChanged(); }
    void setHdrOutputXwayland(bool v) { hdrOutXwayland_ = v; emit enhanceChanged(); }
    void setDenoise(int v) { s_.denoise = veyamux::Denoise(std::clamp(v, 0, 3)); applyEnhance(); }
    int denoiseStrength() const { return s_.denoiseStrength; }
    void setDenoiseStrength(int v) { s_.denoiseStrength = std::clamp(v, 0, 2); applyEnhance(); }
    int frameGenMode() const { return int(s_.frameGen); }
    bool lsfgPerformance() const { return lsfgPerformance_; }
    void setLsfgPerformance(bool v);
    int lsfgFlowPercent() const { return int(std::lround(lsfgFlowScale() * 100)); }
    double lsfgFlowScale() const;
    // "active", "ready" (restart to enable), "noInstall", "noDll" (only Lossless.dll: needs the lsfg-vk Steam branch),
    // "noLayer" (lsfg-vk not installed), "oldLayer" (lsfg-vk 1.x), "noVulkanUi", "crashed"
    QString lsfgState() const;
    QString lsfgFolder() const { return lsfg_.installDir; }
    // What lsfg-vk itself reports in this run (from its log file), translated framing; empty when not applicable.
    QString lsfgLog() const { return lsfgLog_; }
    QString lsfgInstall() const { return lsfgInstall_; }
    QString lsfgInstallText() const { return lsfgInstallText_; }
    bool lsfgActive() const { return lsfgActive_; }
    bool restartNeeded() const;
    int lsfgMultiplier() const { return lsfgMultiplier_; }
    bool fgPaused() const { return fgPaused_; }
    QString fgOverRefresh() const { return fgOverRefresh_; }
    double displayHz() const;
    // Set by main() before the window exists: whether Vulkan UI is used and whether lsfg-vk was enabled for this run.
    void setRunContext(bool vulkanUi, bool lsfgActive, bool lsfgCrashed);
    // shipped: the afmf-linux layer folder that comes with VeyAmux (empty when it was not built in)
    void setAfmfContext(bool active, bool crashed, const QString& shipped) {
        afmfActive_ = active; afmfCrashed_ = crashed; afmfShipped_ = shipped; refreshAfmf();
    }
    QString afmfState() const;
    QString afmfLayer() const { return afmfLayer_; }
    Q_INVOKABLE void retryAfmf();
    // the installed afmf-linux is used first, else the one shipped with VeyAmux
    Q_INVOKABLE void refreshAfmf() { afmfLayer_ = lsfg::afmfLayer(); if (afmfLayer_.isEmpty()) afmfLayer_ = afmfShipped_; emit lsfgChanged(); }
    void setWindow(QWindow* w) {
        window_ = w;
        refreshEdidPeak();
        if (w) {
            connect(w, &QWindow::screenChanged, this, [this] { refreshEdidPeak(); applyEnhance(); });
            connect(w, &QWindow::visibilityChanged, this, &PlayerBridge::updateDisplayIdle);
            connect(w, &QObject::destroyed, this, [this] { displayIdle_.setActive(false); });
        }
        updateDisplayIdle();
    }
    QString translateMessage(const QString& msg) const;
    int fxaaQuality() const { return s_.fxaaQuality; }
    QStringList profiles() const;
    QString notice() const { return notice_; }
    void showNotice(const QString& s);
    QString activeProfile() const { return activeProfile_; }
    QString signalKey() const;   // "1920x1080@60 NV12"-style key of the open capture signal, "" for files
    Q_INVOKABLE void saveProfile(const QString& name, bool bindToSignal);
    Q_INVOKABLE bool loadProfile(const QString& name);
    Q_INVOKABLE void loadProfileIndex(int i) { const auto p = profiles(); if (i >= 0 && i < p.size()) loadProfile(p[i]); }
    Q_INVOKABLE void deleteProfile(const QString& name);
    Q_INVOKABLE QString profileSignal(const QString& name) const;
    double sharpen() const { return s_.sharpen; }
    double exposure() const { return s_.exposure; }
    double contrast() const { return s_.contrast; }
    double saturation() const { return s_.saturation; }
    bool smaa() const { return s_.smaa; }
    double texture() const { return s_.texture; }
    double clarity() const { return s_.clarity; }
    double dehaze() const { return s_.dehaze; }

    void setVolume(double v);
    int audioDelay() const { return audioDelay_; }
    void setAudioDelay(int ms) { audioDelay_ = std::clamp(ms, -300, 300); engine_.setAudioDelay(audioDelay_); QSettings().setValue("audio/delayMs", audioDelay_); emit audioChanged(); }
    void setMuted(bool m);
    void setEnhance(bool v);
    void setScale(double v);
    void setUpscaler(int v);
    void setFxaa(bool v);
    void setDeflicker(bool v);
    void setRetroTv(bool v) { s_.retroTv = v; applyEnhance(); }
    void setRetroLines(int v) { s_.retroLines = (v == 0 || v == 240 || v == 480) ? v : 240; applyEnhance(); }
    void setPixelPerfect(bool v) { s_.pixelPerfect = v; applyEnhance(); }
    void setPixelGrid(int v) { s_.pixelGrid = std::clamp(v, 0, 1); applyEnhance(); }
    void setFrameGenMode(int v);
    int inAppMultNow() const;
    void setFxaaQuality(int v);
    void setSharpen(double v);
    void setExposure(double v);
    void setContrast(double v);
    void setSaturation(double v);
    void setSmaa(bool v) { s_.smaa = v; applyEnhance(); }
    void setTexture(double v) { s_.texture = float(qBound(-1.0, v, 1.0)); applyEnhance(); }
    void setClarity(double v) { s_.clarity = float(qBound(-1.0, v, 1.0)); applyEnhance(); }
    void setDehaze(double v) { s_.dehaze = float(qBound(-1.0, v, 1.0)); applyEnhance(); }

    QImage currentImage();
    void setGpuDevice(const QString& n) { gpuDevice_ = n; }
    void setLowLatency(LowLatency* l) {
        lowLatency_ = l;
        if (l) l->setEnabled(QSettings().value("disp/lowLatency", false).toBool());
        emit enhanceChanged();   // QML has already read lowLatencyMethod (empty) when this arrives
    }
    bool lowLatency() const { return lowLatency_ && lowLatency_->enabled(); }
    void setLowLatencyOn(bool v) {
        QSettings().setValue("disp/lowLatency", v);
        if (lowLatency_) lowLatency_->setEnabled(v);
        emit enhanceChanged();
    }
    QString lowLatencyMethod() const { return lowLatency_ ? lowLatency_->method() : QString(); }
    void setScreenTiming(ScreenTiming* t) { screenTiming_ = t; }
    void setLiveVulkan(LiveVulkan* l) {
        liveVk_ = l;
        if (l) { fsr4Dir_ = fsr4InstalledDir(); l->setFsr4Dir(fsr4Dir_); }
        engine_.setFsr4Dir(fsr4Dir_.toStdString());
        // QML has already read the properties that depend on the live path (hardware counters, FSR 4)
        emit benchChanged();
        emit fsr4Changed();
        if (l) {
            connect(l, &LiveVulkan::outputChanged, this, &PlayerBridge::frameReady);   // VideoItem re-syncs
            l->setSettings(s_);
            updateObsSource();
            updateRecordSource();
        }
    }
    bool obsEnabled() const { return obsEnabled_; }
    void setObsEnabled(bool v);
    int obsHeight() const { return obs_.maxHeight(); }
    void setObsHeight(int h);
    int obsViewers() const { return obs_.viewers(); }
    QString obsUrl() const;
    QString obsFile() const { return obsFile_; }
    QString obsError() const { return obsError_; }
    Q_INVOKABLE void saveObsFile();
    Q_INVOKABLE void copyObsUrl();
    LiveVulkan* liveVulkan() const { return liveVk_; }
    // Save settings and release the capture card/audio right away (called on quit, before the exit watchdog starts).
    void shutdown() {
        displayIdle_.setActive(false);
        saveSettings(); QSettings().sync();
        if (liveVk_) { liveVk_->setStream(-1, nullptr); liveVk_->setRecord(-1, nullptr); }
        if (rec_ && rec_->recording()) rec_->stopRecording();
        obs_.stop();
        engine_.close();
        QSettings().remove("lsfg/launching");   // a normal quit is not a crash, however early
    }
    bool liveVulkanActive() const { return liveVk_ && liveVk_->active(); }

    bool replay() const { return replay_; }
    void setReplay(bool v);
    int replaySeconds() const { return replaySeconds_; }
    void setReplaySeconds(int s);
    int recHeight() const { return recHeight_; }
    void setRecHeight(int h);
    bool recording() const { return rec_ && rec_->recording(); }
    QString recInfo() const;
    int compareLayout() const { return compareLayout_; }
    void setCompareLayout(int v) { compareLayout_ = std::clamp(v, 1, 4); QSettings().setValue("rec/compareLayout", compareLayout_); emit recChanged(); }
    int compareSeconds() const { return compareSeconds_; }
    void setCompareSeconds(int v) { compareSeconds_ = std::clamp(v, 5, 120); QSettings().setValue("rec/compareSeconds", compareSeconds_); emit recChanged(); }
    bool comparing() const { return comparing_; }
    Q_INVOKABLE void toggleCompare();   // records a comparison clip (stops by itself after compareSeconds)
    Q_INVOKABLE void addMarker();
    Q_INVOKABLE QVariantList setupCheck();          // [{id, kind, title, detail, fix}] (PlayerBridgeSetup.cpp)
    Q_INVOKABLE void applySetupFix(const QString& id);
    Q_INVOKABLE QString perfReport();
    Q_INVOKABLE void copyPerfReport();
    // --- VeyAmux Debug ---
    bool debugBuild() const;
    QString buildInfo() const;
    Q_INVOKABLE QString saveReport(const QString& note);   // the full report as a Markdown file; returns its path
    Q_INVOKABLE void openReportFolder();
    Q_INVOKABLE void reportOnGitHub(const QString& note);  // a new GitHub issue with the summary (the file is attached by hand)
    Q_INVOKABLE void copyReportPath();
    Q_INVOKABLE void startBenchmark();
    Q_INVOKABLE void stopBenchmark();
    bool benchRunning() const { return bench_.running; }
    QString benchText() const { return bench_.text; }
    double benchProgress() const { return bench_.steps.empty() ? 0.0 : double(bench_.step) / double(bench_.steps.size()); }
    QString lastReport() const { return lastReport_; }
    // --- Find the best signal: plays each sensible mode of the card for a few seconds on this PC and measures what
    // arrives (frame rate, evenness, broken pictures), the delay, CPU and GPU, MJPEG on the graphics card and on the
    // CPU. The card's own list cannot say which mode this machine (AMD, Intel or NVIDIA, USB controller, CPU) handles best.
    Q_INVOKABLE bool startSignalTest(const QString& path, const QString& audioSource);
    Q_INVOKABLE void stopSignalTest();
    Q_INVOKABLE bool useSignalResult(int row);            // starts that mode (and its MJPEG decoding)
    Q_INVOKABLE bool toggleFavoriteSignal(int row);
    bool signalTestRunning() const { return sig_.running; }
    QString signalTestText() const { return sig_.text; }
    double signalTestProgress() const { return sig_.cands.empty() ? 0.0 : double(sig_.i) / double(sig_.cands.size()); }
    QVariantList signalTestResults() const;
    void sampleSignalTest();   // test hook: made-up results, to show the dialog without a card
    bool gpuCountersAvailable() const { return liveVk_ && liveVk_->countersAvailable(); }
    bool gpuCounters() const { return gpuCounters_; }
    void setGpuCounters(bool on);
    Q_INVOKABLE QString gpuCounterText() const;   // averages since switched on (or the last benchmark step)
    int fsr4State() const;
    QString fsr4Text() const { return fsr4Text_; }
    Q_INVOKABLE void installFsr4();
    static QString fsr4InstalledDir();
    Q_INVOKABLE QVariantList debugSwitches() const;        // [{env, title, detail, on}]
    Q_INVOKABLE void setDebugSwitch(const QString& env, bool on);
    bool debugRestartNeeded() const { return debugRestart_; }       // F6: notes this moment of the recording in "<recording>-markers.txt"
    int markers() const { return int(markers_.size()); }
    QString updateState() const { return updState_; }
    QString updateVersion() const { return updRelease_.version; }
    QString updateText() const { return updText_; }
    QString updateNotes() const { return updRelease_.notes; }
    bool inAppUpdatesEnabled() const { return update::inAppUpdatesEnabled; }
    bool updateSelf() const;
    bool autoUpdateCheck() const { return QSettings().value("update/auto", true).toBool(); }
    void setAutoUpdateCheck(bool v) { QSettings().setValue("update/auto", v); emit updateChanged(); }
    QString appVersion() const;
    Q_INVOKABLE void checkForUpdate(bool manual = true);
    Q_INVOKABLE void installUpdate();
    Q_INVOKABLE void openReleasePage();
    Q_INVOKABLE void saveReplay();
    Q_INVOKABLE void toggleRecording();
    Q_INVOKABLE void screenshot();
    Q_INVOKABLE void openRecordingsFolder();
    bool streaming() const { return rec_ && rec_->streaming(); }
    bool overlay() const { return overlay_; }
    void setOverlay(bool v) { overlay_ = v; QSettings().setValue("ui/overlay", v); emit overlayChanged(); }
    QVariantList overlayGraph() const { return overlayGraph_; }
    QString overlayStats() const { return overlayStats_; }
    double overlayTarget() const { return overlayTarget_; }
    int streamService() const { return QSettings().value("stream/service", 0).toInt(); }
    void setStreamService(int v) { QSettings().setValue("stream/service", std::clamp(v, 0, 2)); emit recChanged(); }
    QString streamKey() const { return QSettings().value("stream/key").toString(); }
    void setStreamKey(const QString& v) { QSettings().setValue("stream/key", v.trimmed()); emit recChanged(); }
    QString streamServer() const { return QSettings().value("stream/server").toString(); }
    void setStreamServer(const QString& v) { QSettings().setValue("stream/server", v.trimmed()); emit recChanged(); }
    int streamKbps() const { return QSettings().value("stream/kbps", 6000).toInt(); }
    void setStreamKbps(int v) { QSettings().setValue("stream/kbps", std::clamp(v, 1000, 50000)); emit recChanged(); }
    Q_INVOKABLE void toggleStream();
    // Adds VeyAmux to Steam as a non-Steam game (fullscreen, last capture card), for Big Picture / Game Mode
    Q_INVOKABLE void addToSteam();
    // the desktop's application menu (KDE, GNOME; the Steam Deck's desktop mode): an entry that starts this AppImage
    Q_PROPERTY(bool inAppMenu READ inAppMenu NOTIFY appMenuChanged)
    bool inAppMenu() const;
    Q_INVOKABLE void addToAppMenu();
    Q_INVOKABLE void removeFromAppMenu();
    Q_SIGNAL void appMenuChanged();
    void noticeGamescopeFailed() {
        showNotice(L("gamescope did not start last time, so VeyAmux starts normally (gamescope start switched off)",
                     "gamescope startede ikke sidst, så VeyAmux starter normalt (start i gamescope er slået fra)"));
        emit enhanceChanged();
    }
    // Start VeyAmux when the capture card is plugged in (autostart watcher)
    Q_PROPERTY(bool autostart READ autostart WRITE setAutostart NOTIFY recChanged)
    // a click / tap on the picture: 0 pause (a mouse click; a tap shows the controls), 1 only show the controls,
    // 2 nothing. touchEnabled false: the touchscreen is ignored everywhere (issue #3: stray touches on a handheld)
    Q_PROPERTY(int clickAction READ clickAction WRITE setClickAction NOTIFY inputPrefsChanged)
    Q_PROPERTY(bool touchEnabled READ touchEnabled WRITE setTouchEnabled NOTIFY inputPrefsChanged)
    int clickAction() const { return QSettings().value("ui/clickAction", 0).toInt(); }
    void setClickAction(int a) { QSettings().setValue("ui/clickAction", a); emit inputPrefsChanged(); }
    bool touchEnabled() const { return touchEnabled_; }
    void setTouchEnabled(bool on) { touchEnabled_ = on; QSettings().setValue("ui/touch", on); emit inputPrefsChanged(); }
    bool autostart() const;
    void setAutostart(bool on);

public slots:
    QVariantList captureDevices();
    // [{label, favorite, recommended}]: the user's favourite signals first (last used on top), then the built-in order
    QVariantList captureModes(const QString& path);
    // marks or unmarks a mode of the last list as a favourite; false when there are already maxFavoriteModes()
    bool toggleFavoriteMode(int modeIndex);
    int maxFavoriteModes() const;
    // A word on the chosen mode of the last captureModes() list: a compressed (MJPEG) mode where the card also has an
    // uncompressed one, and at which cost (after PushFPS 4.1). Empty when there is nothing to say.
    QString modeAdvice(int modeIndex) const;
    int betterModeIndex(int modeIndex) const;   // the uncompressed mode the advice points to, or -1
    QString captureHelp() const;   // why no capture card is listed (device files without access, another program), or empty
    QVariantList audioSources();
    Q_INVOKABLE QVariantList audioSinks();   // [{name, desc}] from pactl
    QString audioOutput() const { return QSettings().value("audio/sink").toString(); }
    void setAudioOutput(const QString& s) {
        QSettings().setValue("audio/sink", s); engine_.setAudioSink(s.toStdString());
        if (music_) music_->setSink(s.toStdString());
        emit audioChanged();
    }
    // the start music: on / off, kept (System and the start screen)
    bool musicOn() const { return QSettings().value("ui/music", true).toBool(); }
    void setMusicOn(bool v) { QSettings().setValue("ui/music", v); updateMusic(); emit musicChanged(); }
    // the start screen's moving background (one per theme), kept; also under System
    bool animatedBackground() const { return QSettings().value("ui/animBg", true).toBool(); }
    void setAnimatedBackground(bool v) { QSettings().setValue("ui/animBg", v); emit musicChanged(); }
    QStringList startHidden() const { return QSettings().value("ui/hidden").toStringList(); }
    Q_INVOKABLE void setStartShown(const QString& part, bool shown) {
        QStringList h = startHidden();
        h.removeAll(part);
        if (!shown) h << part;
        QSettings().setValue("ui/hidden", h);
        emit startHiddenChanged();
    }
    void updateMusic() { if (music_) music_->setPlaying(musicReady_ && musicOn() && !engine_.isOpen()); }
    bool normalize() const { return QSettings().value("audio/normalize", false).toBool(); }
    void setNormalize(bool v) { QSettings().setValue("audio/normalize", v); engine_.setNormalize(v); emit audioChanged(); }
    bool surround() const { return QSettings().value("audio/surround", false).toBool(); }
    void setSurround(bool v) { QSettings().setValue("audio/surround", v); engine_.setSurround(v); emit audioChanged(); }
    int subtitleSize() const { return std::clamp(QSettings().value("subs/size", 1).toInt(), 0, 3); }
    void setSubtitleSize(int v) { QSettings().setValue("subs/size", std::clamp(v, 0, 3)); emit subtitleStyleChanged(); }
    QString guessAudioSource(const QString& cardName);
    QString lastCaptureDevice() const;
    QString lastCaptureName() const { return QSettings().value("cap/name").toString(); }   // the card's name, for "continue"
    QString lastCaptureAudio() const;
    bool openCapture(const QString& path, int modeIndex, const QString& audioSource);
    bool openCaptureAuto(const QString& path);
    // A window or screen as the source: opens the compositor's share dialog; the capture starts when one is picked.
    // useLast: let the compositor reuse the previous choice without asking (start-up / --capture last).
    void openScreenCast(const QString& audioSource, bool useLast = false);
    bool screenCastAvailable() const { return veyamux::ScreenCastStream::available(); }
    bool openUrl(const QUrl& url);
    bool openPath(const QString& path);
    // a stream from a media server (MediaLibrary.h): the headers carry the token, the URL does not
    bool openStream(const QString& url, const QString& headers, const QString& title);
    void openDialog();
    void closeMedia();                             // back to the start screen (or the page it came from)
    void stopSource();                             // the user closes it (menu, Home): a Remote Play service ends too
    // Steam's on-screen keyboard (Steam Deck, handhelds in Steam's Game Mode / Big Picture), placed by the text field at
    // x, y, w, h (window pixels); false when VeyAmux does not run under Steam
    bool openSteamKeyboard(int x, int y, int w, int h);
    // a game in an emulator core (GameLibrary.h, Libretro.h)
    void openGame(const QString& core, const QString& rom, const QString& title, const QString& systemId, const QString& biosDir,
                  bool resume = false);
    void retroRewindHold(bool held);              // the keyboard's rewind key (held)
    void retroSaveState();
    void retroLoadState();
    void retroReset();
    void retroPause(bool paused);                  // while the menu is open
    void retroNextDisc();
    void setSubtitleTrack(int id);
    void setAudioTrack(int id);
    void cycleSubtitles();
    void retroKey(const QString& key, bool down);  // the keyboard as a controller: "up" "down" "left" "right" "a" "b" "x" "y" "l" "r" "start" "select"
    void togglePlay();
    void play();
    void pause();
    void seek(double seconds);
    void seekRelative(double delta);
    void resetEnhance();
    void restartApp();
    void retryLsfg();
    void refreshLsfg();
    void chooseLsfgFolder();
    void installLsfg();   // downloads lsfg-vk 2 from builds.lsfg-vk.dev into ~/.local (LsfgInstall.h)
    // demo scene: start it at 30 or 60 fps; keyboard / mouse / controller input while the menu is closed
    void openDemo(int fps, int height = 1080);   // height 720 or 1080
    void demoKey(const QString& key, bool down);   // "w" "a" "s" "d" "q" "e" "shift"
    void demoLook(double dx, double dy);
    void demoPose(int pose);                       // -1: the next viewpoint
    void demoRelease();
    void demoPad(double lx, double ly, double rx, double ry, double lt, double rt, bool fast);
    // gamescope: the pointer moved by VeyAmux itself (ignored by the window), and hiding it all but invisibly
    bool syntheticMove() const;
    void setPointerHidden(bool hidden);

    // ---- PlayStation Remote Play
    QVariantList psConsoles() const;
    bool psHasAccount() const;
    QString psBusy() const { return psBusy_; }
    QString psMessage() const { return psMessage_; }
    bool psMessageError() const { return psMessageError_; }
    int psHeight() const;
    void setPsHeight(int h);
    int psFps() const;
    void setPsFps(int f);
    bool psHdr() const;
    void setPsHdr(bool v);
    bool psActive() const;
    bool psStreaming() const;
    int psBitrate() const;
    void setPsBitrate(int k);
    int psHaptics() const;
    void setPsHaptics(int m);
    int psVibration() const;
    void setPsVibration(int v);
    bool psTouchpad() const;
    bool psMotion() const;
    QVariantList webServices() const;
    QString webState() const { return webState_; }
    QString webMessage() const { return webMessage_; }
    bool webActive() const;
    Q_INVOKABLE void webOpen();
    Q_INVOKABLE void webSignIn(const QString& id);
    Q_INVOKABLE void webPlay(const QString& id);
    Q_INVOKABLE void webMouse(const QString& type, double x, double y);   // "down" / "up" / "move", 0..1 of the page
    Q_INVOKABLE void webWheel(double dy);
    Q_INVOKABLE void webKey(int key, const QString& text, bool down);
    bool xcMic() const { return QSettings().value("xcloud/mic", false).toBool(); }
    void setXcMic(bool v) { QSettings().setValue("xcloud/mic", v); emit psChanged(); }
    bool gfnHdr() const { return QSettings().value("gfn/hdr", false).toBool(); }
    void setGfnHdr(bool v) { QSettings().setValue("gfn/hdr", v); emit psChanged(); }
    void setPsMotion(bool v);
    bool psHandheldPads() const;
    void setPsHandheldPads(bool v);
    void setPsTouchpad(bool v);
    int psOnEnd() const;
    void setPsOnEnd(int v);
    bool psInternet() const;
    void setPsInternet(bool v);
    bool psInternetReady() const;
    bool psMic() const;
    Q_INVOKABLE void psToggleMic();
    Q_INVOKABLE void psTouch(int finger, bool down, double x, double y);   // x / y 0..1 of the picture
    Q_INVOKABLE void psTouchClick();   // the touchpad pressed (a tap)
    Q_INVOKABLE void psRestMode();     // the streamed console into rest mode, then the stream closes
    Q_INVOKABLE void psStartSearch();       // while the Remote Play window is open
    Q_INVOKABLE void psStopSearch();
    Q_INVOKABLE void psOpenLogin();         // the PlayStation Network login page in the browser
    Q_INVOKABLE void psSetLogin(const QString& addressOrAccountId);   // the address the browser ended on, or the ID
    Q_INVOKABLE void psRegister(const QString& id, const QString& pin);
    Q_INVOKABLE void psSetPasscode(const QString& id, const QString& passcode);
    Q_INVOKABLE void psForget(const QString& id);
    Q_INVOKABLE void psConnect(const QString& id);
    // a console by its IP address (when the search does not find it): asked directly; it can be registered even if it
    // does not answer the search. ps5: the console type, used only until it answers.
    Q_INVOKABLE bool psAddHost(const QString& address, bool ps5);
    Q_INVOKABLE void psRemoveHost(const QString& address);   // wakes the console if needed, then starts Remote Play
    // Moonlight: a PC running Sunshine
    QVariantList mlHosts() const;
    QString mlPin() const { return mlPin_; }
    QString mlPairingId() const { return mlPairingId_; }
    int mlHeight() const;
    void setMlHeight(int h);
    int mlFps() const;
    void setMlFps(int f);
    bool mlHdr() const;
    void setMlHdr(bool v);
    Q_INVOKABLE void mlRefresh();                                  // the PCs' state and apps (when the window opens)
    Q_INVOKABLE void mlAddHost(const QString& address);
    Q_INVOKABLE void mlRemoveHost(const QString& id);
    Q_INVOKABLE void mlPair(const QString& id);                    // shows mlPin until it is typed into Sunshine
    Q_INVOKABLE void mlPlay(const QString& id, int appId, const QString& appName);
    Q_INVOKABLE void mlQuitApp(const QString& id);
    Q_INVOKABLE void mlWake(const QString& id);   // Wake-on-LAN
    void mlResume(const QString& id);                              // the last app again (a restart from the menu)
    // GeForce NOW
    QString gfnState() const { return gfnState_; }
    QString gfnMessage() const { return gfnMessage_; }
    QString gfnCode() const { return gfnCode_; }
    QString gfnUrl() const { return gfnUrl_; }
    QString gfnUser() const { return gfnUser_; }
    QVariantList gfnGames() const { return gfnGames_; }
    int gfnProgress() const { return gfnProgress_; }
    Q_INVOKABLE void gfnOpen();             // the tab is shown: the add-on, the core, the account
    Q_INVOKABLE void gfnInstall();          // downloads the add-on
    Q_INVOKABLE void gfnSignIn();           // a code to confirm on nvidia.com (phone or PC)
    Q_INVOKABLE void gfnCancelSignIn();
    Q_INVOKABLE void gfnSignOut();
    Q_INVOKABLE void gfnRefresh();          // the library again
    Q_INVOKABLE void gfnPlay(int index);    // a game of gfnGames
    Q_INVOKABLE void gfnCancel();           // leaves the queue / ends the session
    Q_INVOKABLE void gfnResumeOther();      // "conflict": takes up the session already running on the account
    Q_INVOKABLE void gfnEndOther();         // "conflict": ends it, then starts the game asked for
    // Xbox Cloud
    QString xcState() const { return xcState_; }
    QString xcMessage() const { return xcMessage_; }
    int xcProgress() const { return xcProgress_; }
    Q_INVOKABLE void xcOpen();              // the tab is shown
    Q_INVOKABLE void xcInstall();           // downloads ungoogled-chromium
    Q_INVOKABLE void xcSignIn();            // the browser, visible, on xbox.com/play (the Microsoft sign-in, once)
    Q_INVOKABLE void xcPlay();              // the browser, headless, its tab as the source
    Q_INVOKABLE void xcStart();             // the one button: plays, and opens the sign-in window when Xbox asks for it
    // Recently played on every Remote Play service, for the start screen's "Continue playing": [{kind "remote",
    // key, service ("ps", "moonlight", "gfn", "xbox"), tab (the Remote Play window's), title, sub, image, at (ms)}]
    QVariantList remoteRecent() const;
    Q_INVOKABLE void resumeRemote(const QString& key);
    Q_INVOKABLE void forgetRemote(const QString& key);
    // the controller, PlayStation layout (Gamepad -> RemotePlay); idle while the menu is open
    void psPad(quint32 buttons, double lx, double ly, double rx, double ry, double l2, double r2);
    void psPlayer(int player, quint32 buttons, double lx, double ly, double rx, double ry, double l2, double r2);

signals:
    void nvidiaInstallChanged();
    void webChanged();
    void musicChanged();
    void startHiddenChanged();
    void closing();                     // the video is about to be closed or replaced (its position is still there)
    void subtitlesChanged();
    void inputPrefsChanged();
    void retroDiscChanged();
    void retroGunsChanged();
    void retroOptionsChanged();
    void subtitleStyleChanged();
    void startPageChanged();
    void playersReset();                // a game starts: the controllers' next presses decide the players
    void subtitleChanged();
    void updateChanged();
    void psChanged();
    void gfnChanged();
    void remoteRecentChanged();
    void remoteStreamFailed(int tab);   // a Remote Play stream failed and closed: its tab shows why
    void xcChanged();
    void psRumble(int low, int high);
    void demoChanged();
    void languageChanged();
    void themeChanged();
    void audioMeterChanged();
    void noticeChanged();
    void profilesChanged();
    void mediaChanged();
    void playingChanged();
    void positionChanged();
    void audioChanged();
    void statsChanged();
    void statusChanged();
    void enhanceChanged();
    void frameReady();
    void ended();
    void lsfgChanged();
    void obsChanged();
    void recChanged();
    void overlayChanged();
    void overlayTick();
    void benchChanged();
    void fsr4Changed();
    void signalTestChanged();
    void recTick();

private:
    QString delayText(double ms, bool live, QSize size);
    double delaySum_ = 0, delayShown_ = -1;
    int delayN_ = 0;
    QElapsedTimer delayClock_;
    QString timingText(float gpu, const std::array<float, veyamux::GpuTimer::kStages>& st, double cpuMs, double pipeMs) const;
    void applyEnhance();
    void setStatus(const QString& s);
    void loadSettings();
    void saveSettings();

    veyamux::MediaEngine engine_;
    veyamux::EnhanceSettings s_;
    QTimer tick_;
    QMutex imgMutex_;
    QImage image_;
    bool framePending_ = false;
    double aspect_ = 16.0 / 9.0;
    double volume_ = 1.0;
    bool muted_ = false;
    QString gpuName_, status_, perf_;
    bool lastPlaying_ = false;
    bool demoActive_ = false;
    bool retroActive_ = false;
    quint32 retroKeys_ = 0;
    bool touchEnabled_ = QSettings().value("ui/touch", true).toBool();
    int retroDiscs_ = 0, retroDisc_ = 0;
    int retroGuns_ = 0, retroGunPlayers_ = 0;
    bool lightgunsOn_ = false;
    std::mutex gunViewM_;
    double gunView_[4] = {0, 0, 1, 1};   // the picture on the screen: x, y, w, h (0..1)
    QString retroSystem_;
    bool retroRewindKey_ = false;
    std::vector<std::pair<int, int>> retroMap_;   // libretro button -> controller button, for this system (empty: the usual)
    void loadRetroMap();
    bool retroRewinding_ = false;
    QString retroCoreRunning_;         // the emulator of the game running (its file name without _libretro.so)      // L2 held for rewind (with hysteresis)
    double demoProgress_ = 0;
    int demoPose_ = 0;
    std::vector<veyamux::CaptureMode> lastModes_;
    veyamux::AudioMeter meter_;
    QString theme_;
    // measured game resolution for pixel-perfect "Measured": taken over once it has been the same for ~1.5 s
    int gridCandW_ = 0, gridCandH_ = 0, gridStable_ = 0;
    void updatePixelGrid();
    QVariantList bands_;
    bool audioActive_ = false;
    QVariantList audioBands() const { return bands_; }
    bool meterWanted() const { return meterWanted_; }
    void setMeterWanted(bool v) { meterWanted_ = v; }
    bool meterWanted_ = true;
    bool audioActive() const { return audioActive_; }
    veyamux::ScreenCastPortal* portal_ = nullptr;
    QString scAudio_;
    bool startCapture(const QString& path, const veyamux::CaptureMode& mode, const QString& audioSource);
    void restoreCaptureAfterBench(const QString& device, const veyamux::CaptureMode& mode, const QString& audio, int attempt);
    // Remote Play: one background task at a time (network, registration, wake-up)
    QString psBusy_, psMessage_;
    bool psMessageError_ = false;
    std::thread psWorker_;
    // Background threads (Remote Play, updates, the lsfg-vk download) hand their results to the UI through this. Once
    // VeyAmux is closing nothing more is posted, and posting and closing never overlap (the lock), so a result can
    // never reach a PlayerBridge that is being destroyed.
    struct UiGate {
        std::atomic<bool> closing{false};
        std::mutex m;
        bool load() const { return closing.load(); }
        void close() { std::lock_guard l(m); closing = true; }
        template <class F> void post(QObject* to, F&& f) {
            std::lock_guard l(m);
            if (!closing) QMetaObject::invokeMethod(to, std::forward<F>(f), Qt::QueuedConnection);
        }
    };
    bool gamescope_ = false, pointerHidden_ = false;
    // the benchmark: one step = settings for a few seconds, measured (PlayerBridgeDebug.cpp)
    struct BenchStep {
        QString section, name;
        std::function<void(veyamux::EnhanceSettings&)> set;
        bool lowRes = false;        // runs on the card's 1080p mode (upscaling a 4K card's picture would make 8K)
        bool moreFrames = false;    // frame generation: the frame rate is meant to rise
        int lowLatency = -1;        // AMD Anti-Lag / NVIDIA Reflex: -1 as set, 0 off, 1 on
    };
    struct BenchRow {
        QString section, name, source, threads, flag;
        double fps = 0, frameMs = 0, jitter = 0, p99 = 0, delay = 0, gpu = 0, cpu = 0, rssMb = 0;
        double screen = -1;         // capture -> on screen (ScreenTiming), -1 when not measured
        std::array<double, veyamux::GpuTimer::kStages> stages{};
        int samples = 0, gpuFrames = 0;
        QString counters;           // hardware counters (when switched on): "name=value unit; .."
        double fgFlow = -1, fgMotion = -1, fgInterp = -1;   // frame generation's parts, GPU ms (-1: not measured)
    };
    struct Bench {
        bool running = false;
        std::vector<BenchStep> steps;
        size_t step = 0;
        veyamux::EnhanceSettings saved;
        QString text, source;
        QStringList notes;              // what was left out and why
        std::vector<BenchRow> rows;
        BenchRow cur;
        double t0 = 0;                  // ms (steady clock) when the current phase began
        long long cpuTicks0 = 0;
        std::map<int, std::pair<QString, long long>> threads0;   // tid -> (name, ticks) when measuring began
        QTimer* timer = nullptr;
        int phase = 0;                  // 0 prepare (every step briefly, so shaders are built), 1 settle, 2 measure, 3 source restart
        size_t prep = 0;                // the step being prepared
        bool retried = false;           // this step was measured again because it looked wrong
        bool onLowRes = false;          // the card runs its 1080p mode now
        int switchTries = 0;
        double refFps = 0, refJitter = 0;
        veyamux::CaptureMode savedMode, lowMode;
        QString device, audio;
        QString csv;
    } bench_;
    QString lastReport_;
    LowLatency* lowLatency_ = nullptr;
    ScreenTiming* screenTiming_ = nullptr;   // VeyAmux Debug: capture -> on screen (VEYAMUX_SCREEN_TIMING=1)
    bool gpuCounters_ = false;
    bool fsr4Busy_ = false;
    QString fsr4Text_;
    QString fsr4Dir_;   // the installed add-on (empty: none)
    struct SigCand { veyamux::CaptureMode mode; int decode = 0; };   // decode: 0 not MJPEG, 1 graphics card, 2 CPU
    struct SigRow {
        veyamux::CaptureMode mode;
        int decode = 0;
        QString decodePath, flag;      // flag: why it was not measured / did not keep up
        double nominal = 0, fps = 0, content = 0, jitter = 0, delay = 0, cpu = 0, gpu = 0, decodeMs = 0, copyMs = 0, corruptPct = 0, score = 0;
        int drops = 0;
        bool measured = false, keepsUp = false;
        QStringList tags;              // Recommended, Least delay, Smoothest, Sharpest
    };
    struct SigTest {
        bool running = false;
        std::vector<SigCand> cands;
        size_t i = 0;
        int phase = 0;                 // 0 start the mode, 1 settle, 2 measure
        double t0 = 0;
        int tries = 0;
        QString path, audio, text;
        bool hadCapture = false;
        veyamux::CaptureMode savedMode;
        QString savedDevice, savedAudio;
        std::vector<SigRow> rows;
        QTimer* timer = nullptr;
        long long cpu0 = 0;
        uint64_t del0 = 0, cor0 = 0;
        double delaySum = 0;
        int delayN = 0;
        double content = 0;            // the game's own frame rate during the test (0 = not measured)
        int decodeOverride = -1;       // while testing: the MJPEG decoding startCapture uses instead of the setting
    } sig_;
    void signalTick();
    void finishSignalTest(bool restore);
    static QString captureModeKey(const veyamux::CaptureMode& m);
    bool debugRestart_ = false;
    void benchTick();
    void benchApplyStep();
    void finishBenchmark();
    void stopBenchmark(bool save);
    QString benchTable() const;
    QString paceSummary();
    QElapsedTimer nudgeUntil_;
    std::shared_ptr<UiGate> psQuit_ = std::make_shared<UiGate>();   // VeyAmux is closing
    QTimer* psTimer_ = nullptr;     // refreshes the console list while searching
    // Moonlight: the hosts (as last seen), their apps, the PIN of a pairing under way
    struct MlHostState;
    std::vector<std::shared_ptr<MlHostState>> mlHosts_;
    bool mlLoaded_ = false;
    QString mlPin_, mlPairingId_;
    void mlLoad();
    void mlSave(const MlHostState& h);
    void mlEnsureIdentity();
    // GeForce NOW: OpenNOW's core as a child process (newline-delimited JSON on stdin/stdout)
    QString gfnState_ = "missing", gfnMessage_, gfnCode_, gfnUrl_, gfnUser_, gfnAttempt_;
    QVariantList gfnGames_;
    QList<QJsonObject> gfnGameData_;   // the library as the core sent it (the variants)
    int gfnProgress_ = 0;
    QProcess* gfnCore_ = nullptr;
    QByteArray gfnBuf_;
    int gfnSeq_ = 0;
    QHash<QString, std::function<void(bool ok, const QJsonObject& result, const QString& message)>> gfnPending_;
    QString gfnCaps_;                   // the streamer's capabilities (JSON) for session.create
    QJsonObject gfnSession_;            // the session being started / streamed
    QString padLoggedFor_;              // the stream whose first controller input was logged
    // Select as the PS button in PlayStation streams (psPad): a tap = a PS tap, held = PS held; never with Start
    struct SelectPs {
        bool down = false, combo = false, held = false;
        qint64 tapUntil = 0;                // a tap: PS pressed until then (ms since epoch)
        QTimer* holdTimer = nullptr;
        quint32 buttons = 0;                // the last state, sent again when the PS button changes on its own
        double lx = 0, ly = 0, rx = 0, ry = 0, l2 = 0, r2 = 0;
    } selPs_;
    void psSendPad();
    QString gfnPrepared_;               // the session whose stream was prepared (once)
    QJsonObject gfnScope_;
    QString gfnTitle_;
    QTimer* gfnPollTimer_ = nullptr;
    QTimer* gfnSignInTimer_ = nullptr;
    void gfnSet(const QString& state, const QString& message = {});
    void gfnStartCore();
    void gfnRequest(const QString& method, const QJsonObject& params, std::function<void(bool, const QJsonObject&, const QString&)> done, int timeoutMs = 30000);
    void gfnRead();
    void gfnAfterHello();
    void gfnLoadLibrary();
    void gfnLibraryPage(const QJsonObject& from);
    void gfnPoll();
    void gfnPrepare();
    void gfnEndSession();
    // a session already running on the account (another device, or one left behind): taken up or ended first
    QJsonObject gfnPendingCreate_;      // session.create's parameters for the game asked for
    QJsonObject gfnOther_;              // the running session found
    bool gfnOtherIsActive_ = false;     // it is the core's own active session (taken up by polling, ended by stop)
    QString gfnLastCode_;               // the core's error code of the last failed request
    QHash<QString, QString> gfnMethods_; // request id -> method (for the log)
    int gfnPollFailures_ = 0;
    void gfnCreate(bool afterFailure);
    void gfnFindRunning(const QString& failure);
    void gfnFindRemote(const QString& failure);
    void gfnClaim(const QJsonObject& s);
    // the free tier's ads while in the queue: played in VeyAmux's own player, reported to the core
    QString gfnAdId_;                   // the ad playing now (empty: none)
    QSet<QString> gfnAdsDone_;          // ads of this session already finished or cancelled
    bool gfnAdClosing_ = false;         // VeyAmux closes the ad itself (finished): no cancel
    bool gfnAdPaused_ = false;
    bool gfnAdStarted_ = false;         // "start" reported (pause / resume only after it)
    void gfnPlayAd(const QJsonObject& ad);
    void gfnReportAd(const QString& action, const QString& cancelReason = {});
    // Xbox Cloud: the browser
    QString xcState_ = "missing", xcMessage_;
    int xcProgress_ = 0;
    QProcess* xcBrowser_ = nullptr;
    QProcess* psLoginBrowser_ = nullptr;
    bool userClosing_ = false;
    int psInUseRetries_ = 0;
    bool psResting_ = false;
    bool psNotSeen_ = false;                  // the last start: the console was not seen on this network
    QMetaObject::Connection psLoginWait_;     // the sign-in waits for VeyAmux's browser to be fetched           // rest mode asked for: the stream's end is expected
    int psNoPictureRetries_ = 0;        // a stream without a picture started again            // "already in use" tries again (reset when a stream gives a picture or a new start)          // stopSource: the user closed the source   // the PSN sign-in in VeyAmux's browser
    bool xcStopping_ = false;
    bool xcAutoSignIn_ = false;
    QString xcPlayUrl_;                 // a game's launch page to open instead of xbox.com/play ("Continue playing")
    QString gfnResumeApp_;              // a game to start once the library is loaded ("Continue playing")
    void rememberRemote(const QString& key, const QVariantMap& item);
    void updateRemote(const QString& key, const QVariantMap& fields);   // (its place in the list stays)
    void xcCover(const QString& product);   // an Xbox game's box art from Microsoft's store catalog
    void psClosedConsole(const QString& id);   // the game that ran, into "Continue playing"; the window's state cleared
    void psCloseLoginBrowser();
    bool psPsnBrowser(const QString& url);   // the Remote Play sign-in in VeyAmux's browser (the PSN extension)
    int xcBrowserLines_ = 0;            // the browser's error lines logged this start         // the sign-in window was opened by itself once since the button
    void xcSet(const QString& state, const QString& message = {});
    bool xcWriteExtension(int port, const QString& token, QString& dir, bool signin = false);
    void xcWatchPage();
    QStringList xcCommonArgs() const;
    void xcStopBrowser();
    QVariantList psSeen_;           // last discovery result
    void psRun(const QString& busy, std::function<void(QString& message, bool& error)> work, std::function<void()> done = {});
    void psSay(const QString& message, bool error);
    bool psStart(const QString& id, QString& error, void* internet = nullptr);
    void psReconnect(const QString& id);
    void psConnectAgain(const QString& id);   // psConnect without resetting the retry counts   // a retry: over the internet again when the stream went that way
    bool psOverInternet_ = false;
    QString clientDuid();
    LiveVulkan* liveVk_ = nullptr;
    void updateDisplayIdle();
    DisplayIdleInhibitor displayIdle_;
    QPointer<QWindow> window_;
    QString openFile_;
    QString streamTitle_;           // a media server's name for the video that is open
    bool openMedia(const QString& path, const QString& headers);
    void pollRetroMessage();
    void subtitlesOpened(const QString& path);
    void pickSubtitles();
    void updateSubtitle();
    QString subText_, subImageUrl_;
    QRectF subBox_;
    double subAspect_ = 16.0 / 9.0;
    quint64 subCueId_ = ~0ull;
    int subFileNo_ = 0;
    QString lastPath_, lastHeaders_;          // the open file / stream, for opening it again with another sound track
    bool reopening_ = false;
    struct SubData { QByteArray data; QString title, lang, ext; };
    QList<SubData> subData_;                  // subtitles added from a server (added again after a reopen)              // the video file that is open (to reopen it after a restart)
    bool lsfgOffPending_ = false;   // a restart without lsfg-vk is on its way
    bool lsfgHighNoticed_ = false;  // the 120 Hz hint for Lossless Scaling was shown
    int overRefreshTicks_ = 0;      // 100 ms ticks the output was above the screen's refresh rate (or back below it)
    QString fgOverRefresh_;
    int compareLayout_ = 1, compareSeconds_ = 15;
    update::Release updRelease_;
    QString updState_, updText_;
    bool comparing_ = false;
    QTimer* compareTimer_ = nullptr;
    QString recPath_;                 // the recording being written
    QList<double> markers_;           // its markers (seconds)
    void stopCompare();
    QImage compareLabel(const QString& text, bool accent) const;
    veyamux::CaptureMode curMode_;   // the capture card mode in use (fourcc 0: none / not a card)
    QString curDevice_, curAudio_;
    QString lastCaptureError_;   // why the last capture did not start (benchmark, report)
    QString gpuDevice_;              // the Vulkan device's name (performance report)
    bool overRefreshNoticed_ = false;
    void checkOverRefresh();
    // restarts VeyAmux with the same source (and fullscreen) - used to take lsfg-vk off the window
    void restartWithSource();
    lsfg::Detection lsfg_;
    bool vulkanUi_ = false, lsfgActive_ = false, lsfgCrashed_ = false;
    bool afmfActive_ = false, afmfCrashed_ = false, afmfOffPending_ = false;
    QString afmfLayer_, afmfShipped_;
    QString lsfgInstall_, lsfgInstallText_;
    bool lsfgAutoTried_ = false;
    bool steamBusy_ = false;
    void finishAddToSteam(bool restartSteam);
    QString lang_ = "en";            // the language in use (en, da, de, es, fr, sv, nb, ru)
    QString langChoice_ = "auto";    // what the user picked (ui/lang): auto = follow the system
    int lsfgMultiplier_ = 2;
    bool fgPaused_ = false;
    int fgHighTicks_ = 0, fgLowTicks_ = 0;
    void checkHighRate();   // 100 ms tick: pause/resume frame generation for ~120 Hz signals
    bool lsfgPerformance_ = false;
    double lastFlow_ = -1;
    QPointer<QProcess> nvidiaInstaller_;
    QString nvidiaInstallStatus_;
    QString upError_;
    bool vrrAtStart_ = false;
    int hdrMode_ = QSettings().value("enh/hdrMode", 0).toInt() == 1 ? 1 : 0, hdrModeAtStart_ = 0;
    bool peakAuto_ = QSettings().value("enh/displayPeakAuto", true).toBool();
    int edidPeak_ = 0;
    void refreshEdidPeak();
    bool hdrOutWanted_ = false, hdrOutAtStart_ = false, hdrOutActive_ = false, hdrOutXwayland_ = false, hdrOutNoVulkan_ = false;
    int audioDelay_ = 0;
    QString activeProfile_;
    QString notice_;
    int noticeSeq_ = 0;
    void applySignalProfile();
    // displayed frame rate (with frame generation), measured over ~1 s windows
    double outFps_ = 0;
    QString lastMediaInfo_;
    ObsStream obs_;
    bool obsEnabled_ = false;
    quint16 obsPort_ = 47920;
    QString obsFile_, obsError_;
    int obsStreamH_ = -2;             // what the live path was last told (-1 = off)
    void updateObsSource();
    std::unique_ptr<veyamux::Recorder> rec_;
    std::unique_ptr<veyamux::StartMusic> music_;
    // streaming services (PlayerBridgeWeb.cpp)
    QString webState_ = "ready", webMessage_, webService_;
    QProcess* webBrowser_ = nullptr;
    bool webStopping_ = false;
    int webBrowserLines_ = 0;
    int cdpWrite_ = -1, cdpRead_ = -1, cdpSeq_ = 0;
    class QSocketNotifier* cdpNote_ = nullptr;
    QByteArray cdpBuf_;
    QString cdpSession_;
    bool cdpAttaching_ = false;
    QHash<int, std::function<void(const QJsonObject&)>> cdpCalls_;
    double webMouseX_ = 960, webMouseY_ = 540;
    bool webMouseDown_ = false;
    quint32 webPadLast_ = 0;
    void webSet(const QString& state, const QString& message = {});
    bool webStartBrowser(const QString& url, bool visible, int port, const QString& token);
    void webStopBrowser();
    void webClosed();
    void webPad(quint32 buttons);
    void cdpSend(const QString& method, const QJsonObject& params, std::function<void(const QJsonObject&)> done = {}, bool session = true);
    void cdpReadAll();
    void cdpAttach();
    std::atomic<bool> protected_{false};   // a streaming service plays: nothing recorded or shared (refuseProtected)
    bool refuseProtected();
    void setProtectedSource(bool on);
    bool musicReady_ = false;
    bool replay_ = false;
    int replaySeconds_ = 30, recHeight_ = 1080;
    int recStreamH_ = -2;
    void updateRecordSource();
    bool overlay_ = QSettings().value("ui/overlay", false).toBool();
    QVariantList overlayGraph_;
    QString overlayStats_;
    double overlayTarget_ = 0;
    std::mutex fileShownM_;
    std::deque<double> fileShown_;
    void updateOverlay();
    QString recFolder(bool pictures) const;
    void onRecMessage(const QString& m, bool error);
    uint64_t fpsCount_ = 0;
    qint64 fpsT0_ = 0;
    QElapsedTimer fpsClock_;
    QString lsfgLog_;
    QElapsedTimer runClock_;
    void updateLsfgLog();
    void updateOutputFps(uint64_t shownTotal);
    void updateLsfgMultiplier();
    // a text in the UI language: Danish inline, English as the key into i18n/messages.json for the others
    QString L(const char* en, const char* da = nullptr) const;
};
