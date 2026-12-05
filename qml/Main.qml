import QtQuick
import QtQuick.Window
import VeyAmux 1.0
import "Strings.js" as S

Window {
    id: win
    visible: false          // shown from C++ once the graphics device is configured
    width: 1280
    height: 720
    minimumWidth: 720
    minimumHeight: 420
    color: Theme.bg
    title: player.hasMedia ? player.title + " — VeyAmux" : "VeyAmux"

    // the theme (Theme.qml) follows the saved choice
    Binding { target: Theme; property: "name"; value: player.theme }

    readonly property bool fs: visibility === Window.FullScreen
    // small screens (Steam Deck and other handhelds, under ~10" wide) and small windows: the menu fills the whole window
    readonly property real screenMm: Screen.pixelDensity > 0 ? Screen.width * Screen.devicePixelRatio / Screen.pixelDensity : 1000
    readonly property bool compactMenu: handheld || Qt.application.arguments.indexOf("--compact-menu") >= 0 || screenMm < 260 || width < 1000
    property bool panelOpen: startPanel
    // the demo stops swimming and a game stands still while the menu is open
    onPanelOpenChanged: { if (panelOpen) player.demoRelease(); player.retroPause(panelOpen) }
    Binding { target: player; property: "meterWanted"; value: win.panelOpen }   // the spectrum is only updated while it shows
    property bool controlsShown: true
    property bool scrubbing: false
    property real scrubValue: 0

    // texts: Strings.js; player.language is the chosen language (follows the system unless one is picked)
    function t(k) { var s = S.strings[player.language] || S.strings.en; if (s[k] !== undefined) return s[k]; return S.strings.en[k] !== undefined ? S.strings.en[k] : k }
    function fmt(sec) {
        sec = Math.max(0, Math.floor(sec))
        var h = Math.floor(sec / 3600), m = Math.floor((sec % 3600) / 60), s = sec % 60
        return (h > 0 ? h + ":" + (m < 10 ? "0" : "") : "") + m + ":" + (s < 10 ? "0" : "") + s
    }
    function wake() { controlsShown = true; hideTimer.restart() }
    // Quit VeyAmux (start screen, menu, bottom bar): what plays is closed the usual way first (a film's place goes back
    // to Jellyfin / Plex, a stream is ended on its service, a game is kept for Continue), then VeyAmux quits
    function quitApp() {
        panelOpen = false
        const playing = player.hasMedia || player.retroActive || media.playingFromLibrary
        if (media.playingFromLibrary) media.stopPlayback(); else if (playing) player.stopSource()
        quitTimer.interval = playing ? 1200 : 0
        quitTimer.start()
    }
    Timer { id: quitTimer; onTriggered: Qt.quit() }
    // gamescope: VeyAmux hides the pointer itself there, all but invisibly (see PlayerBridge::setPointerHidden)
    // the Media / Games page a video or game was started from (it comes back when that is closed)
    property string returnTo: ""
    // the pointer goes with the controls while something plays, in a window too (moving the mouse brings both back)
    readonly property bool pointerHidden: !controlsShown && player.hasMedia
    onPointerHiddenChanged: player.setPointerHidden(pointerHidden)
    readonly property var scales: [1.0, 1.5, 2.0, 3.0]

    Timer { id: hideTimer; interval: 2600; onTriggered: if (player.playing && !panelOpen && !scrubbing && !keepControls && !trackPopup.visible) controlsShown = false }

    // ------------------------------------------------------------- video surface
    // HDR output: the whole window is drawn into an FP16 layer and converted to scRGB light for the HDR swapchain
    Item {
    id: hdrRoot
    anchors.fill: parent
    layer.enabled: player.hdrOutputActive
    layer.format: ShaderEffectSource.RGBA16F
    layer.effect: ShaderEffect {
        property real white: 203.0
        property real mode: player.hdrModeActive
        fragmentShader: "qrc:/shaders/hdr_window.frag.qsb"
    }

    VideoItem {
        id: video; anchors.fill: parent; bridge: player
        // HDR output: the picture is PQ-coded; this layer turns it into extended sRGB for the window layer below
        layer.enabled: player.hdrOutputActive
        layer.effect: ShaderEffect { fragmentShader: "qrc:/shaders/pq_video.frag.qsb" }
    }


    // ------------------------------------------------------------- start screen (nothing playing)
    // The sources as three large cards, "continue" for the last capture card, the demo, and the look below.
    // Scaled with the window height so it reads the same on a TV from the couch.
    Item {
        id: startCol
        visible: !player.hasMedia
        anchors.fill: parent
        readonly property real k: Math.max(0.85, Math.min(1.7, win.height / 900))
        readonly property string lastDev: player.lastCaptureDevice()
        readonly property string lastName: player.lastCaptureName()
        // the theme's moving background (shaders/qt/themebg.frag), drawn at half resolution and ~30 times a second, and
        // only while it is seen: stopped as soon as anything plays, the window is not in front, or it is turned off
        // (System -> Moving background)
        Item {
            id: themeBg
            anchors.fill: parent
            // (not with Qt's software renderer: it has no shaders, and the plain background stays)
            readonly property bool on: player.animatedBackground && GraphicsInfo.api !== GraphicsInfo.Software
            readonly property bool running: on && startCol.visible && win.visible && win.visibility !== Window.Minimized &&
                                            Qt.application.state === Qt.ApplicationActive && !lib.visible
            readonly property bool vice: Theme.name === "vice"
            visible: on
            property real time: 0
            // Vice: a picture, drawn at full size (four texture reads a pixel); loaded only while it is shown
            Loader {
                anchors.fill: parent
                active: themeBg.on && themeBg.vice
                sourceComponent: ShaderEffect {
                    property real time: themeBg.time
                    property real aspect: width / Math.max(1, height)
                    property var bg: viceBg
                    property var off: viceOff
                    property var signs: viceSigns
                    property var palms0: vicePalms0
                    property var palms1: vicePalms1
                    property var palms2: vicePalms2
                    Image { id: viceBg; source: "qrc:/assets/vice/vice-bg.jpg"; visible: false; smooth: true; cache: false }
                    Image { id: viceOff; source: "qrc:/assets/vice/vice-off.jpg"; visible: false; smooth: true; cache: false }
                    Image { id: viceSigns; source: "qrc:/assets/vice/vice-signs.png"; visible: false; smooth: false; cache: false }
                    Image { id: vicePalms0; source: "qrc:/assets/vice/vice-palms0.png"; visible: false; smooth: true; cache: false }
                    Image { id: vicePalms1; source: "qrc:/assets/vice/vice-palms1.png"; visible: false; smooth: true; cache: false }
                    Image { id: vicePalms2; source: "qrc:/assets/vice/vice-palms2.png"; visible: false; smooth: true; cache: false }
                    fragmentShader: "qrc:/shaders/vicebg.frag.qsb"
                }
            }
            // the others: drawn by a shader at half resolution
            Item {
              anchors.fill: parent
              visible: !themeBg.vice
              layer.enabled: themeBg.on && !themeBg.vice
              layer.smooth: true
              layer.textureSize: Qt.size(Math.max(2, Math.round(width / 2)), Math.max(2, Math.round(height / 2)))
              ShaderEffect {
                anchors.fill: parent
                visible: !themeBg.vice
                property real time: themeBg.time
                property real theme: ({ vice: 0, code: 1, inferno: 2, retro: 3 })[Theme.name] || 0
                property real aspect: width / Math.max(1, height)
                property real cells: Math.max(40, Math.round(width / 28))
                fragmentShader: "qrc:/shaders/themebg.frag.qsb"
              }
            }
            Timer {
                interval: 33; repeat: true; running: themeBg.running
                property double last: 0
                onRunningChanged: last = Date.now()
                onTriggered: { const n = Date.now(); themeBg.time += Math.min(0.1, (n - last) / 1000); last = n }
            }
        }
        // a soft wash of the theme's colours from below
        Rectangle {
            visible: !themeBg.on || Theme.name !== "retro"
            anchors.fill: parent; opacity: 0.16
            gradient: Gradient {
                GradientStop { position: 0.0; color: "transparent" }
                GradientStop { position: 0.55; color: "transparent" }
                GradientStop { position: 1.0; color: Theme.accent }
            }
        }
        // top: name and version, an update when there is one, the menu
        Row {
            x: 28 * startCol.k; y: 22 * startCol.k; spacing: 12 * startCol.k
            Image { source: Theme.logo; sourceSize: Qt.size(64, 64); width: 40 * startCol.k; height: width; smooth: true; anchors.verticalCenter: parent.verticalCenter }
            Text { font.family: Theme.headFont; font.capitalization: Theme.headCaps ? Font.AllUppercase : Font.MixedCase; text: "VeyAmux"; color: themeBg.on ? Theme.onBackHeading : Theme.heading
                font.pixelSize: 26 * Theme.headScale * startCol.k; font.weight: Font.DemiBold; anchors.verticalCenter: parent.verticalCenter }
            Text { font.family: Theme.font; text: player.appVersion; color: themeBg.on ? Theme.onBackDim : Theme.dim; font.pixelSize: 14 * startCol.k; anchors.verticalCenter: parent.verticalCenter }
            Rectangle {   // VeyAmux Debug
                visible: player.debugBuild
                anchors.verticalCenter: parent.verticalCenter
                width: dbgStart.implicitWidth + 16 * startCol.k; height: 22 * startCol.k; radius: 11 * startCol.k * Theme.round; color: Theme.warn
                Text { id: dbgStart; font.family: Theme.font; anchors.centerIn: parent; font.pixelSize: 13 * startCol.k; font.weight: Font.Bold; color: "#1a1020"; text: "DEBUG" }
            }
        }
        Row {
            anchors { right: parent.right; top: parent.top; rightMargin: 24 * startCol.k; topMargin: 22 * startCol.k }
            spacing: 10 * startCol.k
            Rectangle {
                visible: player.updateState === "available" || player.updateState === "downloading" || player.updateState === "ready"
                height: 40 * startCol.k; width: updRow.implicitWidth + 28 * startCol.k; radius: height / 2 * Theme.round
                gradient: updMa.containsMouse ? Theme.sunsetHover : Theme.sunset
                Row { id: updRow; anchors.centerIn: parent; spacing: 8
                    Image { source: "icons/download.svg"; width: 18 * startCol.k; height: width; sourceSize: Qt.size(36, 36); anchors.verticalCenter: parent.verticalCenter }
                    Text { font.family: Theme.font; anchors.verticalCenter: parent.verticalCenter; color: Theme.accentInk; font.pixelSize: 14 * startCol.k; font.weight: Font.DemiBold
                        text: player.updateState === "ready" ? t("updRestart") : player.updateState === "downloading" ? player.updateText
                              : t("updBanner").replace("%1", player.updateVersion) + "  ·  " + t("updBannerBtn") } }
                MouseArea { id: updMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor
                    onClicked: player.updateState === "ready" ? player.restartApp() : player.updateState === "available" ? player.installUpdate() : null }
            }
            IconButton { size: 44 * startCol.k; source: "icons/system.svg"; onClicked: { win.panelOpen = true } }
            IconButton { size: 44 * startCol.k; source: "icons/power.svg"; onClicked: win.quitApp() }   // Quit VeyAmux
        }

        Column {
            anchors.centerIn: parent
            anchors.verticalCenterOffset: -20 * startCol.k
            spacing: 22 * startCol.k
            Text { font.family: Theme.headFont; font.capitalization: Theme.headCaps ? Font.AllUppercase : Font.MixedCase; anchors.horizontalCenter: parent.horizontalCenter
                text: t("startHeadline"); color: themeBg.on ? Theme.onBackHeading : Theme.heading; font.pixelSize: 40 * Theme.headScale * startCol.k; font.weight: Font.DemiBold }
            // continue with the last capture card
            Rectangle {
                visible: startCol.lastDev !== "" && startCol.lastDev !== "screencast" && player.startHidden.indexOf("capture") < 0
                anchors.horizontalCenter: parent.horizontalCenter
                width: resumeRow.implicitWidth + 48 * startCol.k; height: 52 * startCol.k; radius: height / 2 * Theme.round
                gradient: resMa.containsMouse ? Theme.sunsetHover : Theme.sunset
                border.width: Theme.edge; border.color: "#000000"
                Row { id: resumeRow; anchors.centerIn: parent; spacing: 10 * startCol.k
                    Image { source: "icons/play.svg"; width: 20 * startCol.k; height: width; sourceSize: Qt.size(40, 40); anchors.verticalCenter: parent.verticalCenter }
                    Text { font.family: Theme.headCaps ? Theme.headFont : Theme.font; anchors.verticalCenter: parent.verticalCenter; color: Theme.accentInk
                        font.pixelSize: (Theme.headCaps ? 12 : 17) * startCol.k; font.weight: Font.DemiBold; font.capitalization: Theme.headCaps ? Font.AllUppercase : Font.MixedCase
                        text: t("startResume").replace("%1", startCol.lastName !== "" ? startCol.lastName : t("startCapture")) } }
                MouseArea { id: resMa; objectName: "padFirst"; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor; onClicked: player.openCaptureAuto(startCol.lastDev) }
            }
            // the three sources
            Row {
                anchors.horizontalCenter: parent.horizontalCenter
                spacing: 18 * startCol.k
                Repeater {
                    model: [
                        { icon: "icons/capture.svg", title: "startCapture", sub: "startCaptureSub", act: 0, key: "capture" },
                        { icon: "icons/gamepad.svg", title: "startRemote", sub: "startRemoteSub", act: 1, key: "remote" },
                        { icon: "icons/joystick.svg", title: "startGames", sub: "startGamesSub", act: 3, key: "games" },
                        { icon: "icons/tv.svg", title: "startMedia", sub: "startMediaSub", act: 2, key: "media" }
                    ].filter(m => player.startHidden.indexOf(m.key) < 0)   // (parts turned off in System)
                    delegate: Rectangle {
                        required property var modelData
                        required property int index
                        width: 250 * startCol.k; height: 190 * startCol.k; radius: 18 * Theme.round
                        color: srcMa.containsMouse ? Theme.surfaceHover : Theme.surface
                        border.width: Math.max(1, Theme.edge); border.color: srcMa.containsMouse ? Theme.accentLine : Theme.border
                        Behavior on color { ColorAnimation { duration: 120 } }
                        Rectangle { visible: Theme.edge > 0; x: 2; y: parent.height - 7; width: parent.width - 4; height: 5; color: "#59000000" }
                        Column {
                            anchors { top: parent.top; topMargin: 22 * startCol.k; horizontalCenter: parent.horizontalCenter }
                            spacing: 10 * startCol.k; width: parent.width - 32 * startCol.k
                            Rectangle { width: 64 * startCol.k; height: width; radius: width / 2 * Theme.round; anchors.horizontalCenter: parent.horizontalCenter
                                gradient: Theme.sunset
                                Image { source: modelData.icon; anchors.centerIn: parent; width: 30 * startCol.k; height: width; sourceSize: Qt.size(64, 64) } }
                            Text { font.family: Theme.headCaps ? Theme.headFont : Theme.font; text: t(modelData.title); color: Theme.heading; width: parent.width; horizontalAlignment: Text.AlignHCenter
                                font.pixelSize: (Theme.headCaps ? 12 : 19) * startCol.k; font.weight: Font.DemiBold; font.capitalization: Theme.headCaps ? Font.AllUppercase : Font.MixedCase; elide: Text.ElideRight }
                            Text { font.family: Theme.font; text: t(modelData.sub); color: Theme.muted; width: parent.width; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.Wrap
                                font.pixelSize: 14 * startCol.k; maximumLineCount: 2 }
                        }
                        MouseArea { id: srcMa; objectName: index === 0 ? "padFirst" : ""; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor
                            onClicked: modelData.act === 0 ? capDlg.openDialog() : modelData.act === 1 ? psDlg.openDialog() : lib.openPage(modelData.act === 2 ? "media" : "games") }
                    }
                }
            }
            // continue playing: the last retro games (with "Continue" from where they were quit) and the last Remote Play
            // streams of every service (the console, the PC's app, the GeForce NOW game, the Xbox Cloud game), newest first
            Column {
                id: recentCol
                readonly property var items: {
                    const h = player.startHidden
                    const all = (h.indexOf("games") < 0 ? games.recentGames : []).concat(h.indexOf("remote") < 0 ? player.remoteRecent : [])
                    all.sort((a, b) => (b.at || 0) - (a.at || 0))
                    return all
                }
                visible: items.length > 0
                anchors.horizontalCenter: parent.horizontalCenter
                spacing: 8 * startCol.k
                Text { font.family: Theme.font; anchors.horizontalCenter: parent.horizontalCenter; text: t("startRecent"); color: themeBg.on ? Theme.onBackLabel : Theme.label
                    font.pixelSize: 15 * startCol.k; font.weight: Font.DemiBold }
                Row {
                    anchors.horizontalCenter: parent.horizontalCenter
                    spacing: 12 * startCol.k
                    Repeater {
                        model: recentCol.items.slice(0, Math.max(1, Math.min(6, Math.floor((win.width - 80) / (150 * startCol.k)))))
                        delegate: Rectangle {
                            required property var modelData
                            width: 138 * startCol.k; height: 92 * startCol.k; radius: 12 * Theme.round
                            color: rgMa.containsMouse ? Theme.surfaceHover : Theme.surface; clip: true
                            border.width: Math.max(1, Theme.edge); border.color: rgMa.containsMouse ? Theme.accentLine : Theme.border
                            Image { id: rgImg; anchors { fill: parent; margins: 6 * startCol.k; bottomMargin: 26 * startCol.k }
                                source: modelData.image || ""; fillMode: Image.PreserveAspectFit; asynchronous: true
                                sourceSize: Qt.size(240, 160) }
                            readonly property bool remote: modelData.kind === "remote"
                            Image { visible: rgImg.status !== Image.Ready; anchors.centerIn: rgImg; width: 26 * startCol.k; height: width
                                source: !parent.remote ? "icons/joystick.svg" : modelData.service === "moonlight" ? "icons/display.svg"
                                        : modelData.service === "ps" ? "icons/gamepad.svg" : "icons/tv.svg"
                                sourceSize: Qt.size(52, 52); opacity: 0.5 }
                            // the service as a small icon in the corner (a stream, not a retro game), clear of the cover
                            Rectangle { visible: parent.remote; x: 4 * startCol.k; y: 4 * startCol.k; width: 22 * startCol.k; height: width
                                radius: width / 2 * Theme.round; color: "#d9101014"
                                Image { anchors.centerIn: parent; width: 14 * startCol.k; height: width; sourceSize: Qt.size(32, 32)
                                    source: "icons/svc-" + (modelData.service || "ps") + ".svg" } }
                            Text { anchors { left: parent.left; right: parent.right; bottom: parent.bottom; margins: 6 * startCol.k }
                                font.family: Theme.font; font.pixelSize: 13 * startCol.k; color: Theme.heading; elide: Text.ElideRight
                                horizontalAlignment: Text.AlignHCenter; text: (modelData.canResume ? "▶ " : "") + modelData.title }
                            MouseArea { id: rgMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor
                                onClicked: {
                                    if (parent.remote) { psDlg.openDialog(modelData.tab, true); player.resumeRemote(modelData.key); return }
                                    win.returnTo = "games"; games.play(modelData.key, modelData.canResume) } }
                        }
                    }
                }
            }
            // the demo: try every feature without a capture card
            Column {
                visible: player.demoAvailable && player.startHidden.indexOf("demo") < 0
                anchors.horizontalCenter: parent.horizontalCenter
                spacing: 10 * startCol.k
                Item { width: 1; height: 4 * startCol.k }
                Row {
                    anchors.horizontalCenter: parent.horizontalCenter; spacing: 8
                    Image { source: "icons/waves.svg"; width: 20 * startCol.k; height: width; sourceSize: Qt.size(40, 40); anchors.verticalCenter: parent.verticalCenter; opacity: 0.8 }
                    Text { font.family: Theme.font; text: t("demoTitle"); color: themeBg.on ? Theme.onBackLabel : Theme.label; font.pixelSize: 15 * startCol.k; font.weight: Font.DemiBold; anchors.verticalCenter: parent.verticalCenter }
                }
                Text { font.family: Theme.font; anchors.horizontalCenter: parent.horizontalCenter; width: Math.min(620 * startCol.k, win.width - 60); horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap; text: t("demoHint"); color: themeBg.on ? Theme.onBackDim : Theme.muted; font.pixelSize: 14 * startCol.k }
                Row {
                    anchors.horizontalCenter: parent.horizontalCenter
                    spacing: 10 * startCol.k
                    Repeater {
                        model: [[720, 30], [720, 60], [1080, 30], [1080, 60]]
                        delegate: Rectangle {
                            required property var modelData
                            width: Math.max(130 * startCol.k, dmText.implicitWidth + 28 * startCol.k); height: 38 * startCol.k; radius: height / 2 * Theme.round
                            color: dmMa.containsMouse ? Theme.surfaceHover : Theme.surfaceDeep; border.color: Theme.accentLine
                            border.width: Math.max(1, Theme.edge)
                            Text { id: dmText; font.family: Theme.headCaps ? Theme.headFont : Theme.font; anchors.centerIn: parent; text: modelData[0] + "p · " + modelData[1] + " fps"; color: Theme.text
                                font.pixelSize: (Theme.headCaps ? 10 : 14) * startCol.k; font.weight: Font.DemiBold; font.capitalization: Theme.headCaps ? Font.AllUppercase : Font.MixedCase }
                            MouseArea { id: dmMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor; onClicked: player.openDemo(modelData[1], modelData[0]) }
                        }
                    }
                }
            }
        }

        // bottom: theme and language, and the keys
        Column {
            anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom; bottomMargin: 20 * startCol.k }
            spacing: 10 * startCol.k
            Grid {
                anchors.horizontalCenter: parent.horizontalCenter
                columns: themeChoices.implicitWidth + languageChoices.implicitWidth + columnSpacing <= startCol.width - 24 ? 2 : 1
                horizontalItemAlignment: Grid.AlignHCenter
                columnSpacing: 26 * startCol.k
                rowSpacing: 6 * startCol.k
                Row {
                    id: themeChoices
                    spacing: 8 * startCol.k
                    Repeater {
                        model: Theme.names
                        delegate: Rectangle {
                            required property string modelData
                            readonly property var pal: Theme.palettes[modelData]
                            readonly property bool sel: Theme.name === modelData
                            width: 112 * startCol.k; height: 36 * startCol.k; radius: 10 * Theme.round
                            color: pal.surface
                            border.width: sel ? 2 : 1
                            border.color: sel ? pal.accent : (thMa.containsMouse ? pal.accentLine : Theme.border)
                            Row { anchors.centerIn: parent; spacing: 6
                                Image { source: "icons/logo-" + modelData + ".svg"; sourceSize: Qt.size(40, 40); width: 20 * startCol.k; height: width; anchors.verticalCenter: parent.verticalCenter }
                                Text { font.family: Theme.font; text: pal.title; color: pal.text; font.pixelSize: 14 * startCol.k; font.weight: sel ? Font.DemiBold : Font.Medium; anchors.verticalCenter: parent.verticalCenter } }
                            MouseArea { id: thMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor; onClicked: player.theme = modelData }
                        }
                    }
                }
                Row {
                    id: languageChoices
                    spacing: 8 * startCol.k
                    Repeater {
                        model: ["auto"].concat(S.languages)
                        delegate: Rectangle {
                            required property string modelData
                            readonly property bool sel: player.languageChoice === modelData
                            width: lgText.implicitWidth + 18 * startCol.k; height: 36 * startCol.k; radius: height / 2 * Theme.round
                            color: sel ? Theme.accent : (lgMa.containsMouse ? Theme.surfaceHover : Theme.surface)
                            gradient: sel ? Theme.sunset : null
                            border.width: Theme.edge; border.color: "#000000"
                            Text { id: lgText; font.family: Theme.font; anchors.centerIn: parent; font.pixelSize: 14 * startCol.k
                                text: modelData === "auto" ? t("langAuto") : modelData.toUpperCase()
                                color: parent.sel ? Theme.accentInk : Theme.text; font.weight: parent.sel ? Font.DemiBold : Font.Normal }
                            MouseArea { id: lgMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor; onClicked: player.languageChoice = modelData }
                        }
                    }
                    // the start music on / off (kept; also under System)
                    Rectangle {
                        width: 36 * startCol.k; height: width; radius: height / 2 * Theme.round
                        color: muMa.containsMouse ? Theme.surfaceHover : Theme.surface
                        border.width: Theme.edge; border.color: "#000000"
                        Image { anchors.centerIn: parent; source: player.musicOn ? "icons/music.svg" : "icons/music-off.svg"
                            sourceSize: Qt.size(40, 40); width: 18 * startCol.k; height: width; opacity: player.musicOn ? 0.9 : 0.6 }
                        MouseArea { id: muMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor; onClicked: player.musicOn = !player.musicOn }
                    }
                }
            }
            Text { font.family: Theme.font; anchors.horizontalCenter: parent.horizontalCenter; text: t("hint"); color: themeBg.on ? Theme.onBackDim : Theme.dim; font.pixelSize: 13 * startCol.k }
        }
    }

    // Click / hover / double-click on the video; in the demo scene, dragging looks around
    MouseArea {
        id: videoMouse
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: gunMode ? Qt.LeftButton | Qt.RightButton | Qt.MiddleButton | Qt.BackButton | Qt.ForwardButton : Qt.LeftButton
        enabled: player.hasMedia
        property real lx: 0
        property real ly: 0
        cursorShape: gunMode ? (player.retroCrosshair ? Qt.CrossCursor : Qt.BlankCursor)
                   : player.demoActive && pressed ? Qt.ClosedHandCursor : win.controlsShown ? Qt.ArrowCursor : Qt.BlankCursor
        // an arcade gun game: the pointer (a light gun is an absolute mouse) is player 1's gun: left trigger, right
        // reload, middle the gun's extra button. It does not bring up the controls (the gun moves all the time).
        readonly property bool gunMode: (player.retroGuns & 1) !== 0 && !win.panelOpen
        function gunAt(m) { player.retroGunMouse((m.x - (width - pw) / 2) / pw, (m.y - (height - ph) / 2) / ph, m.buttons) }
        // where the picture lies on the screen, for guns read from their own devices (they point at the screen)
        Timer {
            interval: 1000; repeat: true; triggeredOnStart: true; running: player.retroGuns !== 0
            onTriggered: {
                const ma = videoMouse, p = ma.mapToGlobal((ma.width - ma.pw) / 2, (ma.height - ma.ph) / 2)
                player.setGunView((p.x - Screen.virtualX) / Screen.width, (p.y - Screen.virtualY) / Screen.height,
                                  ma.pw / Screen.width, ma.ph / Screen.height)
            }
        }
        // a PlayStation stream: the picture is the controller's touchpad (Remote Play -> Controller); a short tap with
        // little movement also presses it
        readonly property bool padTouch: player.psStreaming && player.psTouchpad && !win.panelOpen
        // a Nintendo DS game: the touchscreen / mouse on its picture (fitted by its aspect) is the DS's touchscreen
        readonly property bool dsTouch: player.retroTouch && !win.panelOpen
        readonly property real pw: Math.min(width, height * player.pictureAspect)
        readonly property real ph: pw / player.pictureAspect
        function dsAt(m, down) {
            const x = (m.x - (width - pw) / 2) / pw, y = (m.y - (height - ph) / 2) / ph
            player.retroPointer(down && x >= 0 && x <= 1 && y >= 0 && y <= 1, Math.max(0, Math.min(1, x)), Math.max(0, Math.min(1, y)))
        }
        // a streaming service: the mouse / touch on its page (fitted like the picture)
        readonly property bool webInput: player.webActive && !win.panelOpen
        function webAt(m, type) {
            player.webMouse(type, Math.max(0, Math.min(1, (m.x - (width - pw) / 2) / pw)), Math.max(0, Math.min(1, (m.y - (height - ph) / 2) / ph)))
        }
        onWheel: (w) => { if (webInput) { player.webWheel(-w.angleDelta.y); w.accepted = true } else w.accepted = false }
        property double pressAt: 0
        onPressed: (m) => {
            if (gunMode) { gunAt(m); return }
            if (webInput) webAt(m, "down")
            lx = m.x; ly = m.y
            if (padTouch) { pressAt = Date.now(); player.psTouch(0, true, m.x / width, m.y / height) }
            if (dsTouch) dsAt(m, true)
        }
        onReleased: (m) => {
            if (gunMode) { gunAt(m); return }
            if (webInput) webAt(m, "up")
            if (dsTouch) dsAt(m, false)
            if (!padTouch) return
            player.psTouch(0, false, m.x / width, m.y / height)
            // (a tap also shows the controls a moment, so the menu button stays in reach on a touchscreen)
            if (Date.now() - pressAt < 250 && Math.abs(m.x - lx) < 12 && Math.abs(m.y - ly) < 12) { player.psTouchClick(); wake() }
        }
        onPositionChanged: (m) => {
            if (player.syntheticMove()) return   // gamescope keep-alive, not the user
            if (gunMode) { gunAt(m); return }
            wake()
            if (pressed && padTouch) player.psTouch(0, true, m.x / width, m.y / height)
            if (pressed && dsTouch) dsAt(m, true)
            if (webInput) webAt(m, "move")
            if (pressed && player.demoActive) { player.demoLook(m.x - lx, m.y - ly); lx = m.x; ly = m.y }
        }
        // a tap on a touchscreen (Steam Deck) only shows the controls with the menu button; a mouse click pauses
        // (System -> Click and touch: pause, only the controls, or nothing)
        onClicked: (m) => {
            if (gunMode) return
            if (padTouch || dsTouch || webInput || player.clickAction === 2) return
            if (player.clickAction === 0 && !player.demoActive && !player.retroActive && m.source === Qt.MouseEventNotSynthesized) player.togglePlay()
            wake()
        }
        onDoubleClicked: (m) => {
            if (gunMode) return
            if (padTouch || dsTouch || webInput || player.clickAction === 2) return
            if (player.clickAction === 0 && !player.demoActive && !player.retroActive && m.source === Qt.MouseEventNotSynthesized) player.togglePlay()
            win.visibility = fs ? Window.Windowed : Window.FullScreen
        }
    }

    // a Sinden light gun aims by a white border around the screen (its camera finds the screen's edges): drawn over the
    // edges in gun games (System -> the light gun settings of the arcade menu). The gun's own software maps the inside
    // of the border to the whole screen, so VeyAmux should be full screen.
    Item {
        anchors.fill: parent; z: 50
        visible: player.retroGuns !== 0 && player.retroGunBorder > 0
        readonly property real t: Math.max(4, Math.round(height * player.retroGunBorder / 100))
        Rectangle { x: 0; y: 0; width: parent.width; height: parent.t; color: "white" }
        Rectangle { x: 0; y: parent.height - parent.t; width: parent.width; height: parent.t; color: "white" }
        Rectangle { x: 0; y: 0; width: parent.t; height: parent.height; color: "white" }
        Rectangle { x: parent.width - parent.t; y: 0; width: parent.t; height: parent.height; color: "white" }
    }

    // demo scene: how to swim (while the controls are shown)
    Rectangle {
        visible: player.demoActive && player.demoProgress >= 1 && win.controlsShown && !win.panelOpen
        // above the bottom bar, whatever its height (Retro's solid panel, the larger one on handhelds)
        anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom; bottomMargin: bottomBar.height + 12 }
        z: 60
        width: Math.min(parent.width - 40, demoKeysText.implicitWidth + 32); height: demoKeysText.implicitHeight + 16
        radius: 10 * Theme.round; color: Theme.overlay
        Text { id: demoKeysText; anchors.centerIn: parent; width: parent.width - 32; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.Wrap
            font.family: Theme.font; font.pixelSize: 14; color: Theme.text; text: t("demoKeys") }
    }

    DropArea {
        anchors.fill: parent
        onDropped: (drop) => { if (drop.hasUrls) player.openUrl(drop.urls[0]) }
    }

    // ------------------------------------------------------------- status toast
    Rectangle {
        visible: player.status !== ""
        anchors { top: parent.top; horizontalCenter: parent.horizontalCenter; topMargin: 18 }
        width: Math.min(parent.width - 40, toastText.implicitWidth + 32); height: 36; radius: 18 * Theme.round; color: player.hdrOutputActive ? Qt.rgba(Theme.toast.r, Theme.toast.g, Theme.toast.b, 1) : Theme.toast
        border.color: Theme.accentLine
        Text { font.family: Theme.font; id: toastText; anchors.centerIn: parent; text: player.status; color: Theme.warn; font.pixelSize: 14; elide: Text.ElideRight; width: parent.width - 28; horizontalAlignment: Text.AlignHCenter }
    }

    // short confirmations (profile loaded, clip or screenshot saved)
    Rectangle {
        visible: player.notice !== "" && player.status === ""
        anchors { top: parent.top; horizontalCenter: parent.horizontalCenter; topMargin: 18 }
        width: Math.min(parent.width - 40, noticeText.implicitWidth + 32); height: 36; radius: 18 * Theme.round; color: player.hdrOutputActive ? Qt.rgba(Theme.toast.r, Theme.toast.g, Theme.toast.b, 1) : Theme.toast
        border.color: Theme.okLine
        Text { font.family: Theme.font; id: noticeText; anchors.centerIn: parent; text: player.notice; color: Theme.ok; font.pixelSize: 14; elide: Text.ElideRight; width: parent.width - 28; horizontalAlignment: Text.AlignHCenter }
    }

    // VeyAmux Debug: the benchmark runs with the menu closed; its progress and a stop button
    Rectangle {
        visible: player.benchRunning
        anchors { bottom: parent.bottom; horizontalCenter: parent.horizontalCenter; bottomMargin: 90 }
        width: Math.min(parent.width - 40, benchRow.implicitWidth + 32); height: 44; radius: 22 * Theme.round; color: Theme.toast
        border.color: Theme.warn
        Row {
            id: benchRow; anchors.centerIn: parent; spacing: 14
            Text { font.family: Theme.font; anchors.verticalCenter: parent.verticalCenter; text: player.benchText; color: Theme.text; font.pixelSize: 14 }
            Text { font.family: Theme.font; anchors.verticalCenter: parent.verticalCenter; text: t("dbgBenchStop"); color: Theme.warn; font.pixelSize: 14; font.weight: Font.Bold
                MouseArea { anchors { fill: parent; margins: -8 } cursorShape: Qt.PointingHandCursor; onClicked: player.stopBenchmark() } }
        }
    }

    // frame-time overlay (F3)
    Rectangle {
        id: ftOverlay
        visible: player.overlay
        z: 6
        anchors { left: parent.left; bottom: parent.bottom; leftMargin: 16; bottomMargin: 90 }
        width: 440; height: ftCol.implicitHeight + 16; radius: 10 * Theme.round
        color: player.hdrOutputActive ? Theme.bg : Theme.overlay; border.color: Theme.border
        Column {
            id: ftCol
            x: 8; y: 8; width: parent.width - 16; spacing: 6
            Text { width: parent.width; wrapMode: Text.Wrap; text: player.overlayStats; color: Theme.text; font.pixelSize: 13; font.family: "monospace" }
            Canvas {
                id: ftCanvas
                width: parent.width; height: 70
                onPaint: {
                    const ctx = getContext("2d");
                    ctx.reset();
                    const g = player.overlayGraph, n = g.length;
                    const target = player.overlayTarget;
                    const top = Math.max(target * 2.5, 20);
                    ctx.fillStyle = "rgba(255,255,255,0.05)";
                    ctx.fillRect(0, 0, width, height);
                    if (target > 0) {   // average frame time
                        const y = height - target / top * height;
                        ctx.strokeStyle = "rgba(63,224,208,0.6)"; ctx.lineWidth = 1;
                        ctx.beginPath(); ctx.moveTo(0, y); ctx.lineTo(width, y); ctx.stroke();
                    }
                    if (n < 2) return;
                    ctx.strokeStyle = Theme.accent; ctx.lineWidth = 1.5;
                    ctx.beginPath();
                    for (let i = 0; i < n; ++i) {
                        const x = i * width / (n - 1);
                        const y = height - Math.min(g[i], top) / top * height;
                        if (i === 0) ctx.moveTo(x, y); else ctx.lineTo(x, y);
                    }
                    ctx.stroke();
                }
                Connections { target: player; function onOverlayTick() { ftCanvas.requestPaint() } }
            }
            Text { font.family: Theme.font; text: t("overlayHint"); color: Theme.dim; font.pixelSize: 12 }
        }
    }

    // recording indicator (stays small and out of the way; the picture itself is recorded without it)
    Row {
        visible: player.recording || player.streaming
        anchors { top: parent.top; right: parent.right; topMargin: 14; rightMargin: 16 }
        spacing: 6; z: 5
        Rectangle { width: 10; height: 10; radius: 5 * Theme.round; color: "#ff4040"; anchors.verticalCenter: parent.verticalCenter
            SequentialAnimation on opacity { running: player.recording || player.streaming; loops: Animation.Infinite
                NumberAnimation { to: 0.3; duration: 700 } NumberAnimation { to: 1; duration: 700 } } }
        Text { font.family: Theme.font; text: player.streaming ? (player.recording ? t("liveRecordingBadge") : t("live")) : t("recordingBadge"); color: "#ffdddd"; font.pixelSize: 11; font.weight: Font.Bold; font.letterSpacing: 1 }
    }

    // ------------------------------------------------------------- title (top)
    Rectangle {
        id: topBar
        visible: player.hasMedia
        anchors { top: parent.top; left: parent.left; right: parent.right }
        height: 70
        opacity: controlsShown ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: 200 } }
        gradient: Gradient { GradientStop { position: 0; color: "#b0000000" } GradientStop { position: 1; color: "#00000000" } }
        Text { font.family: Theme.font; x: 22; y: 18; width: parent.width - 44; text: player.title; color: Theme.heading; font.pixelSize: 16; font.weight: Font.Medium; elide: Text.ElideRight }
        Text { font.family: Theme.font; x: 22; y: 40; text: player.mediaInfo; color: Theme.label; font.pixelSize: 13 }
    }

    // ------------------------------------------------------------- paused: a clear sign in the middle (issue #3)
    Rectangle {
        visible: player.hasMedia && !player.playing && !player.retroActive && !player.demoActive && !win.panelOpen
        anchors.centerIn: parent
        width: 120; height: 120; radius: 60
        color: "#99000000"; border.color: "#55ffffff"; border.width: 2
        Image { anchors.centerIn: parent; source: "icons/pause.svg"; width: 56; height: 56; sourceSize: Qt.size(112, 112) }
        MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: { player.togglePlay(); wake() } }
    }

    // ------------------------------------------------------------- subtitles
    // text lines at the bottom (above the controls while they show), or a picture subtitle (Blu-ray / DVD) at its own
    // place on the video, which fits the window by its aspect
    Item {
        id: subs
        visible: player.hasMedia && !player.live
        anchors.fill: parent
        readonly property real vw: Math.min(width, height * player.subtitleAspect)
        readonly property real vh: vw / player.subtitleAspect
        readonly property real vx: (width - vw) / 2
        readonly property real vy: (height - vh) / 2
        Image {
            visible: player.subtitleImage !== ""
            source: player.subtitleImage
            cache: false
            smooth: true
            x: subs.vx + player.subtitleBox.x * subs.vw; y: subs.vy + player.subtitleBox.y * subs.vh
            width: player.subtitleBox.width * subs.vw; height: player.subtitleBox.height * subs.vh
        }
        Text {
            visible: player.subtitleText !== ""
            anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom
                      bottomMargin: Math.max(parent.height * 0.06, controlsShown ? bottomBar.height + 8 : 0) }
            Behavior on anchors.bottomMargin { NumberAnimation { duration: 200 } }
            width: parent.width * 0.86
            horizontalAlignment: Text.AlignHCenter; wrapMode: Text.WordWrap
            text: player.subtitleText
            color: "white"; style: Text.Outline; styleColor: "#e0000000"
            font.pixelSize: Math.max(14, parent.height * 0.045 * [0.75, 1, 1.3, 1.6][player.subtitleSize]); font.weight: Font.DemiBold
            textFormat: Text.PlainText
        }
    }

    // ------------------------------------------------------------- a film or episode from Jellyfin / Plex: skip the
    // intro or the credits, and the next episode (by itself 10 s after the end or into the credits). A on the
    // controller takes the button shown.
    Item {
        id: mediaPrompt
        z: 60
        visible: player.hasMedia && media.playingFromLibrary && (showSkip || showNext)
        readonly property bool showSkip: !showNext && seg !== null
        anchors { right: parent.right; bottom: parent.bottom; rightMargin: 28; bottomMargin: (controlsShown ? bottomBar.height : 0) + 24 }
        width: showNext ? nextCard.width : skipBtn.width; height: showNext ? nextCard.height : skipBtn.height
        Behavior on anchors.bottomMargin { NumberAnimation { duration: 200 } }
        // the segment the video is in ({kind, start, end}), or null
        readonly property var seg: {
            const p = player.position, s = media.segments
            for (let i = 0; i < s.length; ++i) if (p >= s[i].start && p < s[i].end - 1) return s[i]
            return null
        }
        property bool ended: false
        property bool dismissed: false        // "not now" for this video
        property int countdown: 10
        readonly property bool showNext: media.nextTitle !== "" && !dismissed
                                         && (ended || (seg !== null && seg.kind === "credits") || (player.duration > 0 && player.duration - player.position < 25 && !media.segments.some(s => s.kind === "credits")))
        onShowNextChanged: { countdown = 10; if (showNext) nextTimer.restart(); else nextTimer.stop() }
        Connections { target: media; function onPlaybackChanged() { mediaPrompt.ended = false; mediaPrompt.dismissed = false } }
        Timer { id: nextTimer; interval: 1000; repeat: true
            onTriggered: { if (--mediaPrompt.countdown <= 0) { stop(); media.playNext() } } }
        function activate() { if (showNext) media.playNext(); else if (showSkip) player.seek(seg.end) }
        Connections { target: gamepad; function onFreeButton(name) { if (name === "a" && mediaPrompt.visible && !win.panelOpen && !lib.visible) mediaPrompt.activate() } }

        Rectangle {
            id: skipBtn
            visible: mediaPrompt.showSkip
            anchors.right: parent.right; anchors.bottom: parent.bottom
            width: skipText.implicitWidth + 48; height: 48; radius: 12 * Theme.round
            gradient: Theme.sunset
            Text { id: skipText; anchors.centerIn: parent; font.family: Theme.font; font.pixelSize: 17; font.weight: Font.DemiBold; color: "white"
                text: mediaPrompt.seg && mediaPrompt.seg.kind === "credits" ? t("skipCredits") : t("skipIntro") }
            MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: mediaPrompt.activate() }
        }
        Rectangle {
            id: nextCard
            visible: mediaPrompt.showNext
            anchors.right: parent.right; anchors.bottom: parent.bottom
            width: 380; height: nextCol.implicitHeight + 32; radius: 14 * Theme.round
            color: Theme.toast; border.color: Theme.accentLine; border.width: Math.max(1, Theme.edge)
            Column {
                id: nextCol
                anchors { left: parent.left; right: parent.right; top: parent.top; margins: 16 }
                spacing: 10
                Text { font.family: Theme.font; font.pixelSize: 14; color: Theme.label; text: t("nextEpisodeIn").replace("%1", mediaPrompt.countdown) }
                Text { width: parent.width; elide: Text.ElideRight; font.family: Theme.font; font.pixelSize: 17; font.weight: Font.DemiBold
                    color: Theme.heading; text: media.nextTitle }
                Row {
                    spacing: 8
                    Rectangle { width: playNow.implicitWidth + 32; height: 38; radius: 10 * Theme.round; gradient: Theme.sunset
                        Text { id: playNow; anchors.centerIn: parent; font.family: Theme.font; font.pixelSize: 14; font.weight: Font.DemiBold; color: "white"; text: t("nextEpisodeNow") }
                        MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: media.playNext() } }
                    Rectangle { width: notNow.implicitWidth + 32; height: 38; radius: 10 * Theme.round; color: Theme.surface; border.color: Theme.border
                        Text { id: notNow; anchors.centerIn: parent; font.family: Theme.font; font.pixelSize: 14; color: Theme.text; text: t("nextEpisodeCancel") }
                        MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor
                            onClicked: { mediaPrompt.dismissed = true; nextTimer.stop(); if (mediaPrompt.ended) media.stopPlayback() } } }
                }
            }
        }
    }

    // ------------------------------------------------------------- sound track / subtitle list (bottom bar buttons)
    Rectangle {
        id: trackPopup
        property string kind: "audio"
        property Item anchorItem: null
        function toggle(k, it) {
            if (visible && kind === k) { visible = false; return }
            kind = k; anchorItem = it; visible = true; wake()
        }
        readonly property var rows: kind === "audio" ? player.audioTracks
                                    : [{ id: -1, name: t("subsOff") }].concat(player.subtitleTracks)
        readonly property int current: kind === "audio" ? player.audioTrack : player.subtitleTrack
        visible: false
        z: 20
        width: Math.min(420, Math.max(220, popCol.implicitWidth + 16))
        height: popCol.implicitHeight + 16
        radius: 12 * Theme.round; color: Theme.surfaceDeep; border.color: Theme.border
        x: anchorItem ? Math.max(8, Math.min(parent.width - width - 8, anchorItem.mapToItem(parent, 0, 0).x)) : 0
        y: anchorItem ? anchorItem.mapToItem(parent, 0, 0).y - height - 10 : 0
        Connections { target: player; function onMediaChanged() { if (!player.hasMedia) trackPopup.visible = false } }
        Column {
            id: popCol
            x: 8; y: 8
            Text { font.family: Theme.font; text: t(trackPopup.kind === "audio" ? "soundTrack" : "subtitles"); color: Theme.label
                font.pixelSize: 13; leftPadding: 10; bottomPadding: 4 }
            Repeater {
                model: trackPopup.rows
                delegate: Rectangle {
                    required property var modelData
                    readonly property bool sel: modelData.id === trackPopup.current
                    width: Math.max(popCol.width, rowText.implicitWidth + 40); height: 36; radius: 8 * Theme.round
                    color: sel ? Theme.accentSoft : (rm.containsMouse ? Theme.surfaceHover : "transparent")
                    Text { visible: sel; font.family: Theme.font; anchors { left: parent.left; leftMargin: 10; verticalCenter: parent.verticalCenter }
                        text: "✓"; color: Theme.heading; font.pixelSize: 14 }
                    Text { id: rowText; font.family: Theme.font; anchors { left: parent.left; leftMargin: 30; verticalCenter: parent.verticalCenter }
                        text: modelData.name; color: sel ? Theme.heading : Theme.text; font.pixelSize: 14
                        font.weight: sel ? Font.DemiBold : Font.Normal }
                    MouseArea { id: rm; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor
                        onClicked: { if (trackPopup.kind === "audio") player.audioTrack = modelData.id; else player.subtitleTrack = modelData.id
                                     trackPopup.visible = false; wake() } }
                }
            }
        }
    }

    // ------------------------------------------------------------- bottom controls
    Rectangle {
        id: bottomBar
        visible: player.hasMedia
        anchors { bottom: parent.bottom; left: parent.left; right: parent.right }
        // larger on handhelds and small screens, so the buttons are easy to hit with a finger
        readonly property real k: win.compactMenu ? 1.45 : 1.0
        readonly property bool retro: Theme.barSolid
        height: 110 * k
        opacity: controlsShown ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: 200 } }
        // in the theme: a fade into its own dark (Vice violet, Code black, Inferno ember), or Retro's grey console panel
        gradient: Gradient {
            GradientStop { position: 0; color: Theme.barTop }
            GradientStop { position: 0.45; color: Theme.barMid }
            GradientStop { position: 1; color: Theme.barBottom }
        }
        Rectangle { visible: bottomBar.retro; anchors { left: parent.left; right: parent.right; top: parent.top } height: 2 * bottomBar.k; color: "#000000" }
        Rectangle { visible: bottomBar.retro; anchors { left: parent.left; right: parent.right; top: parent.top; topMargin: 2 * bottomBar.k } height: 1; color: "#4a4a4a" }

        // seek bar
        Item {
            id: seek
            visible: player.duration > 0
            anchors { left: parent.left; right: parent.right; bottom: controlsRow.top; leftMargin: 22; rightMargin: 22; bottomMargin: 4 }
            height: 22 * bottomBar.k
            readonly property string timeFont: bottomBar.retro ? Theme.headFont : Theme.font
            readonly property real timeSize: (bottomBar.retro ? 9 : 12) * bottomBar.k
            Text { font.family: seek.timeFont; id: tCur; anchors.verticalCenter: parent.verticalCenter; text: fmt(scrubbing ? scrubValue : player.position); color: Theme.text; font.pixelSize: seek.timeSize; width: 52 * bottomBar.k }
            VSlider {
                id: seekSlider
                k: bottomBar.k
                anchors { left: tCur.right; right: tDur.left; verticalCenter: parent.verticalCenter; leftMargin: 6; rightMargin: 6 }
                from: 0; to: Math.max(player.duration, 0.001)
                value: scrubbing ? scrubValue : player.position
                onDraggingChanged: { if (dragging) { win.scrubbing = true } else { win.scrubbing = false; player.seek(win.scrubValue) } }
                onMoved: (v) => { win.scrubValue = v; wake() }
            }
            Text { font.family: seek.timeFont; id: tDur; anchors { right: parent.right; verticalCenter: parent.verticalCenter } text: fmt(player.duration); color: Theme.label; font.pixelSize: seek.timeSize; width: 52 * bottomBar.k; horizontalAlignment: Text.AlignRight }
            // the picture at the time being dragged to (Jellyfin / Plex seek bar pictures)
            Rectangle {
                id: thumbBox
                property var th: (win.scrubbing && media.hasThumbs && thumbTick.v >= 0) ? media.thumbAt(win.scrubValue) : ({})
                visible: win.scrubbing && th.url !== undefined
                readonly property real pw: 240
                readonly property real ph: th.w > 0 ? pw * th.h / th.w : pw * 9 / 16
                width: pw + 6; height: ph + 6; radius: 8 * Theme.round; color: "#000000"; border.color: Theme.accentLine; border.width: 2
                x: Math.max(0, Math.min(parent.width - width, seekSlider.x + seekSlider.width * (win.scrubValue / Math.max(player.duration, 0.001)) - width / 2))
                y: -height - 10
                Image {
                    anchors.centerIn: parent; width: thumbBox.pw; height: thumbBox.ph
                    source: thumbBox.th.url || ""; cache: true; asynchronous: true; fillMode: Image.PreserveAspectFit
                    sourceClipRect: thumbBox.th.w > 0 ? Qt.rect(thumbBox.th.x, thumbBox.th.y, thumbBox.th.w, thumbBox.th.h) : Qt.rect(0, 0, 0, 0)
                }
                Text { anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom; bottomMargin: 6 }
                    font.family: Theme.font; font.pixelSize: 14; font.weight: Font.DemiBold; color: "white"; style: Text.Outline; styleColor: "black"
                    text: fmt(win.scrubValue) }
            }
            QtObject { id: thumbTick; property int v: 0 }
            Connections { target: media; function onThumbsChanged() { thumbTick.v++ } }
        }

        Rectangle {
            visible: player.live && !player.retroActive
            anchors { left: parent.left; bottom: controlsRow.top; leftMargin: 22; bottomMargin: 10 }
            width: 58 * bottomBar.k; height: 22 * bottomBar.k; radius: 11 * bottomBar.k * Theme.round; color: Theme.live
            Text { font.family: Theme.font; anchors.centerIn: parent; text: t("live"); color: Theme.heading; font.pixelSize: 11 * bottomBar.k; font.weight: Font.Bold; font.letterSpacing: 1 }
        }
        Row {
            id: controlsRow
            anchors { left: parent.left; bottom: parent.bottom; leftMargin: 14; bottomMargin: 10 * bottomBar.k }
            spacing: 2 * bottomBar.k
            // back to the start screen, or to the Media / Games page the video or game came from
            IconButton { size: 40 * bottomBar.k; source: "icons/home.svg"; onClicked: { if (media.playingFromLibrary) media.stopPlayback(); else player.stopSource() } }
            IconButton { size: 40 * bottomBar.k; source: "icons/power.svg"; onClicked: win.quitApp() }   // Quit VeyAmux
            // sound track and subtitles: a list to pick from, above the button (S still steps through the subtitles)
            IconButton { id: audioBtn; visible: player.audioTracks.length > 1; size: 40 * bottomBar.k; source: "icons/audiotrack.svg"
                onClicked: trackPopup.toggle("audio", audioBtn) }
            IconButton { id: subsBtn; visible: player.subtitleTracks.length > 0; size: 40 * bottomBar.k; source: "icons/subtitles.svg"; opacity: player.subtitleTrack >= 0 ? 1 : 0.55
                onClicked: trackPopup.toggle("subs", subsBtn) }
            IconButton { size: 40 * bottomBar.k; source: "icons/capture.svg"; active: player.live; onClicked: capDlg.openDialog() }
            // a game: save and load its state (one slot), start it over
            IconButton { visible: player.retroActive; size: 40 * bottomBar.k; source: "icons/save.svg"; onClicked: { player.retroSaveState(); wake() } }
            IconButton { visible: player.retroActive; size: 40 * bottomBar.k; source: "icons/restore.svg"; onClicked: { player.retroLoadState(); wake() } }
            IconButton { visible: player.retroActive; size: 40 * bottomBar.k; source: "icons/reset.svg"; onClicked: { player.retroReset(); wake() } }
            IconButton { visible: !player.live; size: 40 * bottomBar.k; source: "icons/back10.svg"; onClicked: { player.seekRelative(-10); wake() } }
            IconButton { visible: !player.retroActive; size: 46 * bottomBar.k; source: player.playing ? "icons/pause.svg" : "icons/play.svg"; onClicked: { player.togglePlay(); wake() } }
            IconButton { visible: !player.live; size: 40 * bottomBar.k; source: "icons/fwd10.svg"; onClicked: { player.seekRelative(10); wake() } }
            IconButton { size: 40 * bottomBar.k; source: player.muted || player.volume < 0.01 ? "icons/mute.svg" : "icons/volume.svg"; onClicked: player.muted = !player.muted }
            VSlider {
                width: 90 * bottomBar.k; k: bottomBar.k; anchors.verticalCenter: parent.verticalCenter
                from: 0; to: 1.0; value: player.muted ? 0 : player.volume
                onMoved: (v) => { player.muted = false; player.volume = v }
            }
            Item { width: 14 * bottomBar.k; height: 1 }
            IconButton { size: 40 * bottomBar.k; source: "icons/sparkles.svg"; active: win.panelOpen; onClicked: { win.panelOpen = !win.panelOpen; wake() } }
            IconButton { size: 40 * bottomBar.k; source: win.fs ? "icons/exitfs.svg" : "icons/fullscreen.svg"; onClicked: win.visibility = win.fs ? Window.Windowed : Window.FullScreen }
        }
    }

    // ------------------------------------------------------------- controller (Gamepad.h)
    // Select + Start (or Guide held) opens / closes the menu; while it is open the controllers are kept from the game.
    // The D-pad / left stick moves between the menu's controls (the nearest one in that direction), A presses,
    // left/right change a slider, LB/RB jump between the columns, B closes the menu.
    // The controller also steers the start screen and the capture dialog (no game is running there).
    Binding { target: gamepad; property: "grabbed"; value: win.panelOpen || capDlg.visible || psDlg.visible || lib.visible || !player.hasMedia }
    Connections {
        target: gamepad
        function onMenuCombo() {
            if (capDlg.visible || psDlg.visible) return
            if (lib.visible && !win.panelOpen) return
            win.panelOpen = !win.panelOpen
            padNav.active = true; padNav.current = null
            if (win.panelOpen) padOpenTimer.restart(); else Qt.callLater(padNav.reset)
        }
        function onButton(name) {
            if (hdrRoot.kbField) { if (name === "x") hdrRoot.closeKeyboard(); return }   // (Steam's keyboard has the controller)
            if (name === "x") { hdrRoot.openKeyboard(); return }
            if (name === "y") return
            if (padNav.scope()) padNav.press(name)
        }
    }
    // a newly shown dialog starts on its first control
    Connections { target: capDlg; function onVisibleChanged() { if (padNav.active) { padNav.current = null; Qt.callLater(padNav.reset) } } }
    Connections { target: psDlg; function onVisibleChanged() { if (!psDlg.visible) keyRoot.forceActiveFocus(); if (padNav.active) { padNav.current = null; Qt.callLater(padNav.reset) } } }
    Connections { target: lib; function onVisibleChanged() { if (!lib.visible) keyRoot.forceActiveFocus(); if (padNav.active) { padNav.current = null; Qt.callLater(padNav.reset) } } }
    Connections { target: lib; function onNavScopeChanged() { if (padNav.active) { padNav.current = null; Qt.callLater(padNav.reset) } } }
    Connections { target: lib; function onItemsChanged() { if (padNav.active && lib.visible) Qt.callLater(function () { if (padNav.targets().indexOf(padNav.current) < 0) padNav.reset() }) } }
    // the panel fades in (160 ms) and is invisible until then, so the first control is picked once it shows
    Timer { id: padOpenTimer; interval: 200; onTriggered: if (win.panelOpen && !padNav.current) padNav.reset() }
    QtObject {
        id: padNav
        property bool active: false        // shows the highlight; mouse use hides it again
        property Item current: null
        // every control in the menu: clickable areas (buttons, segments, switches, list rows) and sliders
        function collect(item, out) {
            if (!item || !item.visible || item.opacity <= 0.01) return
            if (item.from !== undefined && item.to !== undefined && item.neutral !== undefined && item.moved !== undefined) {
                out.push(item); return                       // a slider (VSlider): its own mouse area is not a target
            }
            if (item.acceptedButtons !== undefined && item.enabled && item.objectName !== "padSkip" && item.width > 4 && item.height > 4
                    && !(item.width >= win.width * 0.9 && item.height >= win.height * 0.5)) out.push(item)
            for (var i = 0; i < item.children.length; ++i) collect(item.children[i], out)
        }
        // what the controller steers: the capture dialog, else the menu, else the start screen
        function scope() { return psDlg.visible ? psDlg : capDlg.visible ? capDlg : win.panelOpen ? panel : lib.visible ? lib.navScope : !player.hasMedia ? startCol : null }
        function targets() { var o = []; collect(scope(), o); return o }
        function centre(t) { var p = t.mapToItem(win.contentItem, t.width / 2, t.height / 2); return p }
        function isSlider(t) { return t && t.neutral !== undefined && t.moved !== undefined }
        function rect(t) { var p = t.mapToItem(win.contentItem, 0, 0); return { x: p.x, y: p.y, r: p.x + t.width, b: p.y + t.height } }
        // where the controller lands first: the place it was last in this menu / screen, else a control marked
        // objectName "padFirst" (the start screen's first card, the menu's first setting), else the top left one
        property var remembered: ({})
        function scopeKey() { var sc = scope(); return sc === panel ? "panel:" + panel.tab : sc === startCol ? "start" : "" }
        function reset() {
            var ts = targets(); if (ts.length === 0) { current = null; return }
            var k = scopeKey(), m = k !== "" ? remembered[k] : null
            if (m && ts.indexOf(m) >= 0) { current = m; return }
            for (var j = 0; j < ts.length; ++j) if (ts[j].objectName === "padFirst") { current = ts[j]; return }
            var inContent = scope() === panel ? ts.filter(function (t) { return panel.inContent(t) }) : ts
            if (inContent.length > 0) ts = inContent
            var best = ts[0], bp = centre(best)
            for (var i = 1; i < ts.length; ++i) { var p = centre(ts[i]); if (p.x + p.y * 3 < bp.x + bp.y * 3) { best = ts[i]; bp = p } }
            current = best
        }
        onCurrentChanged: { var k = scopeKey(); if (k !== "" && current) remembered[k] = current }
        // the next control in a direction: first those straight in line with this one (overlapping it across the
        // direction), the nearest edge to edge; else the nearest at an angle. Left / right at the end of a row go on to
        // the next / previous control in reading order (wrapped rows of buttons).
        function move(dx, dy) {
            var ts = targets(); if (!current || ts.indexOf(current) < 0) { reset(); return }
            var a = rect(current), c = centre(current), inLine = null, lineScore = 1e9, best = null, bestScore = 1e9
            for (var i = 0; i < ts.length; ++i) {
                if (ts[i] === current) continue
                var b = rect(ts[i]), p = centre(ts[i]), vx = p.x - c.x, vy = p.y - c.y
                var along = vx * dx + vy * dy, across = Math.abs(vx * dy - vy * dx)
                if (along <= 2) continue                     // not in that direction
                var gap = dx > 0 ? b.x - a.r : dx < 0 ? a.x - b.r : dy > 0 ? b.y - a.b : a.y - b.b
                var overlap = dx !== 0 ? Math.min(a.b, b.b) - Math.max(a.y, b.y) : Math.min(a.r, b.r) - Math.max(a.x, b.x)
                if (gap > -4 && overlap > 4) { var ls = gap + across * 0.05; if (ls < lineScore) { lineScore = ls; inLine = ts[i] } }
                var score = along + across * 2.5
                if (score < bestScore) { bestScore = score; best = ts[i] }
            }
            if (inLine) { current = inLine; return }
            if (dx !== 0) {   // the end of a row: reading order
                var order = ts.slice().sort(function (u, v) { var pu = centre(u), pv = centre(v); return Math.abs(pu.y - pv.y) > 12 ? pu.y - pv.y : pu.x - pv.x })
                var at = order.indexOf(current) + dx
                if (at >= 0 && at < order.length) { current = order[at]; return }
            }
            if (best) current = best
        }
        // LB / RB: the menu's tabs
        function column(step) {
            if (lib.visible && !win.panelOpen) { lib.switchSource(step); current = null; Qt.callLater(reset); return }
            if (scope() !== panel) return
            panel.switchTab(step)
            current = null
            Qt.callLater(reset)
        }
        function press(name) {
            // the first press only shows where the controller is (it does not move away from it at once)
            const wasShown = active && current && targets().indexOf(current) >= 0
            active = true
            if (!wasShown) { reset(); if (name !== "a" && name !== "b" && name !== "lb" && name !== "rb") { Qt.callLater(function () { padRing.place() }); return } }
            if (name === "up") move(0, -1)
            else if (name === "down") move(0, 1)
            else if (name === "left") { if (isSlider(current)) current.moved(Math.max(current.from, current.value - (current.to - current.from) / 40)); else move(-1, 0) }
            else if (name === "right") { if (isSlider(current)) current.moved(Math.min(current.to, current.value + (current.to - current.from) / 40)); else move(1, 0) }
            else if (name === "lb") column(-1)
            else if (name === "rb") column(1)
            else if (name === "b") { if (psDlg.visible) psDlg.close(); else if (capDlg.visible) { capDlg.visible = false; capDlg.closed() } else if (win.panelOpen) win.panelOpen = false; else if (lib.visible) lib.back() }
            else if (name === "a" && current && !isSlider(current)) current.clicked(null)
            Qt.callLater(function () { padRing.place() })
        }
    }
    // the highlight around the selected control
    Rectangle {
        id: padRing
        z: 1000
        visible: padNav.active && !hidden && padNav.scope() !== null && padNav.current !== null && padNav.targets().indexOf(padNav.current) >= 0
        property bool hidden: false   // its card is scrolled out of the Media / Games grid
        color: "transparent"; border.width: 3; border.color: Theme.accent; radius: 8 * Theme.round
        function place() {
            var t = padNav.current; if (!t) return
            if (lib.visible && lib.inGrid(t)) {
                var g = t.mapToItem(lib.flick, 0, 0)
                hidden = g.y < -4 || g.y + t.height > lib.flick.height + 4
            } else {
                hidden = false
            }
            var p = t.mapToItem(win.contentItem, 0, 0), q = t.mapToItem(win.contentItem, t.width, t.height)
            x = p.x - 4; y = p.y - 4; width = q.x - p.x + 8; height = q.y - p.y + 8
        }
        Connections { target: lib.flick; function onContentYChanged() { padRing.place() } }
        Connections { target: padNav; function onCurrentChanged() {
            // the menu scrolls: bring the selected control into view
            if (padNav.current && panelOpen) {
                const f = panel.flick
                const p = padNav.current.mapToItem(f.contentItem, 0, 0)
                const h = padNav.current.height * panel.fit
                if (p.y < f.contentY + 20) f.contentY = Math.max(0, p.y - 40)
                else if (p.y + h > f.contentY + f.height - 20)
                    f.contentY = Math.max(0, Math.min(f.contentHeight - f.height, p.y + h - f.height + 40))
            }
            if (padNav.current && lib.visible && !panelOpen) lib.ensureVisible(padNav.current)
            padRing.place()
        } }
    }

    // ------------------------------------------------------------- menu (Menu.qml: six tabs)
    Menu {
        id: panel
        tr: win.t
        open: win.panelOpen
        compact: win.compactMenu
        onCloseRequested: win.panelOpen = false
        onQuitRequested: win.quitApp()
        onAwake: { wake(); padNav.active = false }
    }

    // the Media and Games pages (Library.qml); when what was started there is closed, the page comes back
    Library { id: lib; anchors.fill: parent; z: 90; tr: win.t; onStarted: win.returnTo = lib.mode; onClosed: win.returnTo = "" }
    Connections {
        target: player
        function onMediaChanged() { if (!player.hasMedia && win.returnTo !== "" && !lib.visible) { const m = win.returnTo; lib.openPage(m); win.returnTo = m } }
        // a film or episode from the Media page that plays to the end: back to the page
        function onEnded() {
            if (!media.playingFromLibrary) return
            if (media.nextTitle !== "" && !mediaPrompt.dismissed) { mediaPrompt.ended = true; return }   // the next episode in 10 s
            if (win.returnTo === "media") media.stopPlayback()
        }
    }
    CaptureDialog { id: capDlg; anchors.fill: parent; z: 100; tr: win.t; onRemotePlay: psDlg.openDialog() }
    RemotePlayDialog { id: psDlg; anchors.fill: parent; z: 101; tr: win.t; big: win.compactMenu }
    Connections { target: player; function onRemoteStreamFailed(tab) { psDlg.openDialog(tab, true) } }

    // Text with a controller: X puts the text field nearest the selected control in focus and opens Steam's on-screen
    // keyboard (Steam Deck and other handhelds; steam://open/keyboard), always at the bottom of the screen. What is typed
    // shows in its own line at the top, so it can be read wherever the field itself is. Steam has the controller while its
    // keyboard is open: VeyAmux ignores the buttons until the field is left, Return / Enter, or X again.
    property Item kbField: null
    function textInputs(item, out) {
        if (!item || !item.visible) return
        if (item.cursorPosition !== undefined && item.echoMode !== undefined && !item.readOnly && item.enabled) out.push(item)
        for (var i = 0; i < item.children.length; ++i) textInputs(item.children[i], out)
    }
    function openKeyboard() {
        const scope = padNav.scope(); if (!scope) return
        const all = []; textInputs(scope, all)
        if (all.length === 0) return
        let pick = all[0]
        if (padNav.current) {
            const c = padNav.centre(padNav.current); let best = 1e9
            for (const t of all) { const p = padNav.centre(t), d = Math.abs(p.x - c.x) + Math.abs(p.y - c.y) * 2; if (d < best) { best = d; pick = t } }
        }
        let hint = ""
        for (let p = pick.parent; p && hint === ""; p = p.parent) if (p.placeholder !== undefined && typeof p.placeholder === "string") hint = p.placeholder
        kbEcho.hint = hint
        pick.forceActiveFocus(); pick.cursorPosition = pick.text.length
        kbField = pick
        // Steam puts its keyboard where it leaves the given field free: the line at the top (kbEcho) is that field, so the
        // keyboard always opens at the bottom of the screen, never over the top
        player.openSteamKeyboard(0, 0, Math.round(hdrRoot.width), Math.round(kbEcho.y + kbEcho.height + 12))
    }
    function closeKeyboard() { kbField = null }
    Timer { id: oskTest; interval: 800; onTriggered: { hdrRoot.openKeyboard(); if (hdrRoot.kbField) hdrRoot.kbField.insert(0, "Hej VeyAmux") } }
    Connections { target: hdrRoot.kbField; ignoreUnknownSignals: true
        function onActiveFocusChanged() { if (hdrRoot.kbField && !hdrRoot.kbField.activeFocus) hdrRoot.closeKeyboard() }
        function onAccepted() { hdrRoot.closeKeyboard() } }
    Rectangle {
        id: kbEcho
        property string hint: ""
        visible: hdrRoot.kbField !== null
        z: 3000
        anchors { top: parent.top; topMargin: 18; horizontalCenter: parent.horizontalCenter }
        width: Math.min(parent.width - 40, 1100); height: 56; radius: 12 * Theme.round
        color: Theme.surfaceDeep; border.color: Theme.accentLine; border.width: Math.max(1, Theme.edge)
        Text { id: kbHint; visible: kbEcho.hint !== ""; anchors { left: parent.left; leftMargin: 16; verticalCenter: parent.verticalCenter }
            text: kbEcho.hint + ":"; color: Theme.muted; font.family: Theme.font; font.pixelSize: 15 }
        Text {
            anchors { left: kbHint.visible ? kbHint.right : parent.left; leftMargin: 14; right: parent.right; rightMargin: 16; verticalCenter: parent.verticalCenter }
            elide: Text.ElideLeft; color: Theme.text; font.family: Theme.font; font.pixelSize: 21
            text: {
                const f = hdrRoot.kbField; if (!f) return ""
                const s = f.echoMode === TextInput.Password ? "•".repeat(f.text.length) : f.text
                return s.slice(0, f.cursorPosition) + "▏" + s.slice(f.cursorPosition)
            }
        }
    }

    // ------------------------------------------------------------- keyboard
    Item {
        id: keyRoot
        anchors.fill: parent
        focus: true
        // demo scene: W A S D Q E Shift swim, 1-6 viewpoints (while the menu is closed)
        function demoKeyName(k) {
            switch (k) {
            case Qt.Key_W: return "w"; case Qt.Key_A: return "a"; case Qt.Key_S: return "s"; case Qt.Key_D: return "d"
            case Qt.Key_Q: return "q"; case Qt.Key_E: return "e"; case Qt.Key_Shift: return "shift"
            }
            return ""
        }
        // a streaming service: the keyboard goes to its page (VeyAmux keeps F1-F12, Home and the menu key P only with Ctrl)
        function webKeyFor(e) { return player.webActive && !win.panelOpen && !capDlg.visible && !psDlg.visible &&
                                       !(e.key >= Qt.Key_F1 && e.key <= Qt.Key_F12) && e.key !== Qt.Key_Home && !(e.modifiers & (Qt.ControlModifier | Qt.AltModifier)) }
        Keys.onReleased: (e) => {
            if (webKeyFor(e)) { player.webKey(e.key, e.text, false); e.accepted = true; return }
            if (player.retroActive && !e.isAutoRepeat && e.key === Qt.Key_Backspace) { player.retroRewindHold(false); e.accepted = true; return }
            if (player.retroActive && !e.isAutoRepeat) { const rk = retroKeyName(e.key); if (rk !== "") { player.retroKey(rk, false); e.accepted = true; return } }
            const k = demoKeyName(e.key); if (k !== "" && !e.isAutoRepeat && player.demoActive) { player.demoKey(k, false); e.accepted = true }
        }
        // a game: the keyboard as a controller (arrows, Z/X = B/A, A/S = Y/X, Q/W = L/R, Enter = Start, Shift = Select)
        function retroKeyName(k) {
            switch (k) {
            case Qt.Key_Up: return "up"; case Qt.Key_Down: return "down"; case Qt.Key_Left: return "left"; case Qt.Key_Right: return "right"
            case Qt.Key_Z: return "b"; case Qt.Key_X: return "a"; case Qt.Key_A: return "y"; case Qt.Key_S: return "x"
            case Qt.Key_Q: return "l"; case Qt.Key_W: return "r"; case Qt.Key_Return: case Qt.Key_Enter: return "start"
            case Qt.Key_Shift: return "select"
            }
            if (player.retroArcade) switch (k) {   // an arcade's own keys (MAME's; light guns send them): 1 / 2 start, 5 / 6 coin
            case Qt.Key_1: return "start"; case Qt.Key_5: return "select"; case Qt.Key_2: return "start2"; case Qt.Key_6: return "select2"
            }
            return ""
        }
        Keys.onPressed: (e) => {
            if (psDlg.visible) { if (e.key === Qt.Key_Escape) { psDlg.close(); e.accepted = true } return }
            if (lib.visible && !win.panelOpen && !capDlg.visible) {
                // the arrows and Enter steer the page like a controller
                const nav = { [Qt.Key_Up]: "up", [Qt.Key_Down]: "down", [Qt.Key_Left]: "left", [Qt.Key_Right]: "right",
                              [Qt.Key_Return]: "a", [Qt.Key_Enter]: "a", [Qt.Key_PageUp]: "lb", [Qt.Key_PageDown]: "rb" }
                if (e.key === Qt.Key_Escape || e.key === Qt.Key_Backspace) { lib.back(); e.accepted = true }
                else if (nav[e.key] !== undefined) { padNav.press(nav[e.key]); e.accepted = true }
                return
            }
            if (webKeyFor(e)) { player.webKey(e.key, e.text, true); e.accepted = true; return }
            if (player.webActive && e.key === Qt.Key_P && (e.modifiers & Qt.ControlModifier)) { win.panelOpen = !win.panelOpen; e.accepted = true; return }
            if (player.retroActive && !win.panelOpen && e.key === Qt.Key_Backspace) { if (!e.isAutoRepeat) player.retroRewindHold(true); e.accepted = true; return }
            if (player.retroActive && !win.panelOpen && !capDlg.visible && !(e.modifiers & (Qt.ControlModifier | Qt.AltModifier))) {
                const rk = retroKeyName(e.key)
                if (rk !== "") { if (!e.isAutoRepeat) player.retroKey(rk, true); e.accepted = true; return }
            }
            if (player.demoActive && !win.panelOpen && !capDlg.visible && !(e.modifiers & (Qt.ControlModifier | Qt.AltModifier))) {
                const k = demoKeyName(e.key)
                if (k !== "") { if (!e.isAutoRepeat) player.demoKey(k, true); e.accepted = true; return }
                if (e.key >= Qt.Key_1 && e.key <= Qt.Key_6) { player.demoPose(e.key - Qt.Key_1); e.accepted = true; return }
            }
            if (e.key >= Qt.Key_1 && e.key <= Qt.Key_9 && !(e.modifiers & (Qt.ControlModifier | Qt.AltModifier))) {
                player.loadProfileIndex(e.key - Qt.Key_1); e.accepted = true; return
            }
            wake()
            if (capDlg.visible) { if (e.key === Qt.Key_Escape) { capDlg.visible = false; e.accepted = true } return }
            switch (e.key) {
            case Qt.Key_Space: player.togglePlay(); break
            case Qt.Key_Left: player.seekRelative(e.modifiers & Qt.ShiftModifier ? -30 : -5); break
            case Qt.Key_Right: player.seekRelative(e.modifiers & Qt.ShiftModifier ? 30 : 5); break
            case Qt.Key_Up: player.volume = Math.min(1.5, player.volume + 0.05); break
            case Qt.Key_Down: player.volume = Math.max(0, player.volume - 0.05); break
            case Qt.Key_M: player.muted = !player.muted; break
            case Qt.Key_F: case Qt.Key_F11: win.visibility = win.fs ? Window.Windowed : Window.FullScreen; break
            case Qt.Key_Escape: if (win.fs) win.visibility = Window.Windowed; break
            case Qt.Key_E: player.enhance = !player.enhance; break
            case Qt.Key_P: win.panelOpen = !win.panelOpen; break
            case Qt.Key_O: player.openDialog(); break
            case Qt.Key_C: capDlg.openDialog(); break
            case Qt.Key_F3: player.overlay = !player.overlay; break
            case Qt.Key_F9: player.saveReplay(); break
            case Qt.Key_F10: player.toggleRecording(); break
            case Qt.Key_F6: player.addMarker(); break
            case Qt.Key_F12: case Qt.Key_Print: player.screenshot(); break
            case Qt.Key_S: player.cycleSubtitles(); break
            case Qt.Key_F2: player.retroSaveState(); break
            case Qt.Key_F4: player.retroLoadState(); break
            case Qt.Key_Home: if (media.playingFromLibrary) media.stopPlayback(); else player.stopSource(); break
            default: return
            }
            e.accepted = true
        }
    }
    }   // hdrRoot
    Timer { id: testMenuTimer; interval: testMenu; onTriggered: { win.panelOpen = true; if (testTab >= 0) { panel.tab = testTab; panel.testScroll(testScroll) } else panel.mapOpen = true } }
    // (VEYAMUX_TEST_MOONLIGHT=<address>: the Remote Play window on its PC tab, that PC added; "gfn": the GeForce NOW tab; "gfnplay": its first game started; "xc" / "xcplay" / "xcsignin": the Xbox Cloud tab / and Play / and Sign in)
    Timer { id: testGfnPlay; interval: 300; repeat: true
        onTriggered: {
            if (player.gfnState === "conflict") { stop(); if (testGfnEnd) player.gfnEndOther(); else player.gfnResumeOther() }
            else if (player.gfnState === "ready" && player.gfnGames.length > 0 && !testGfnStarted) { testGfnStarted = true; player.gfnPlay(0) }
        } }
    property bool testGfnStarted: false
    readonly property bool testGfnEnd: testMoonlight === "gfnend"
    Timer { id: testMlTimer; interval: 800
        onTriggered: {
            if (testMoonlight === "gfn" || testMoonlight === "gfnplay" || testMoonlight === "gfnend") { psDlg.openDialog(2); if (testMoonlight !== "gfn") testGfnPlay.start() }
            else if (testMoonlight === "xc" || testMoonlight === "xcplay" || testMoonlight === "xcsignin") { psDlg.openDialog(3); if (testMoonlight === "xcplay") player.xcPlay(); if (testMoonlight === "xcsignin") player.xcSignIn() }
            else if (testMoonlight === "pslogin") player.psOpenLogin()
            else if (testMoonlight === "osk") { psDlg.openDialog(0); oskTest.start() }
            else if (testMoonlight.startsWith("web:")) player.webPlay(testMoonlight.slice(4))
            else if (testMoonlight === "webtab") { lib.openPage("media"); lib.pickWeb("netflix") }
            else if (testMoonlight.startsWith("ps:")) { psDlg.openDialog(0); psDlg.scrollTo(Number(testMoonlight.slice(3))) }
            else { psDlg.openDialog(1); player.mlAddHost(testMoonlight) }
        } }
    Component.onCompleted: {
        hideTimer.start()
        if (startDialog) capDlg.openDialog()
        if (player.signalTestResults.length > 0) { capDlg.openDialog(); capDlg.testView = true }   // VEYAMUX_TEST_SIGNALTEST
        if (testPage === "audio") Qt.callLater(function () { trackPopup.toggle("audio", audioBtn) })   // VEYAMUX_TEST_PAGE=audio
        else if (testPage !== "") lib.openPage(testPage)                                          // VEYAMUX_TEST_PAGE
        else if (startPageNow !== "") lib.openPage(startPageNow)                                  // System -> Start in
        if (testMenu > 0) testMenuTimer.start()
        if (testMoonlight !== "") testMlTimer.start()
    }
}
