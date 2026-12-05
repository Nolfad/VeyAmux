import QtQuick

// PlayStation Remote Play (PS5 / PS4 on the same network): link the PlayStation Network account once, register each
// console once with the PIN it shows, then play. The console's picture runs through all of VeyAmux's processing.
Item {
    id: dlg
    property var tr: function (k) { return k }
    property string selId: ""          // the console row that is open
    // handhelds and small windows: the window is enlarged to fill the screen (everything in it grows alike)
    property bool big: false
    readonly property real k: big ? Math.max(1, Math.min((width - 24) / 680, (height - 24) / 720)) : 1
    signal closed()
    visible: false

    // 0: PlayStation, 1: a PC through Moonlight (the last one used comes back)
    property int tab: 0
    // (quiet: "Continue playing" starts the service itself; the tab only shows how it goes)
    function scrollTo(frac) { flick.contentY = Math.max(0, (flick.contentHeight - flick.height) * frac) }   // (test hooks)
    function openDialog(which, quiet) {
        if (which !== undefined) tab = which
        player.psStartSearch(); loginOpen = !player.psHasAccount; visible = true
        if (quiet) return
        if (tab === 1) player.mlRefresh()
        if (tab === 2) player.gfnOpen()
        if (tab === 3) player.xcOpen()
    }
    // GeForce NOW's free tier: the window steps aside while an ad plays, and comes back on the queue after it
    property string gfnLast: ""
    Connections {
        target: player
        function onGfnChanged() {
            if (player.gfnState === "ad" && dlg.gfnLast !== "ad") dlg.visible = false
            else if (dlg.gfnLast === "ad" && (player.gfnState === "queue" || player.gfnState === "launching" || player.gfnState === "ready")) dlg.openDialog(2)
            dlg.gfnLast = player.gfnState
        }
    }
    onTabChanged: { if (visible && tab === 1) player.mlRefresh(); if (visible && tab === 2) player.gfnOpen(); if (visible && tab === 3) player.xcOpen() }
    property var mlHosts: player.mlHosts
    function close() { player.psStopSearch(); visible = false; closed() }
    property bool loginOpen: false
    // the consoles, updated in place (a new JS array would rebuild the rows and lose what is being typed)
    ListModel { id: consoleModel }
    function syncConsoles() {
        var list = player.psConsoles, keep = {}
        for (var i = 0; i < list.length; ++i) {
            var c = list[i], at = -1
            keep[c.id] = true
            for (var j = 0; j < consoleModel.count; ++j) if (consoleModel.get(j).id === c.id) { at = j; break }
            if (at < 0) consoleModel.append(c)
            else for (var k in c) if (consoleModel.get(at)[k] !== c[k]) consoleModel.setProperty(at, k, c[k])
        }
        for (var r = consoleModel.count - 1; r >= 0; --r) if (!keep[consoleModel.get(r).id]) consoleModel.remove(r)
    }
    Connections { target: player; function onPsChanged() { dlg.syncConsoles() } }
    onVisibleChanged: if (visible) syncConsoles()
    readonly property bool busy: player.psBusy !== ""

    Rectangle { anchors.fill: parent; color: "#cc000000"; MouseArea { anchors.fill: parent; onClicked: dlg.close() } }

    component Section: Text { font.family: Theme.font; color: Theme.label; font.pixelSize: 14; font.weight: Font.Medium }
    component Hint: Text { font.family: Theme.font; color: Theme.muted; font.pixelSize: 14; width: parent ? parent.width : 100; wrapMode: Text.Wrap; lineHeight: 1.15 }
    component Btn: Rectangle {
        id: b
        property string text
        property bool primary: false
        property bool danger: false
        signal clicked()
        width: Math.max(96, bt.implicitWidth + 28); height: 36; radius: 10 * Theme.round
        opacity: enabled ? 1 : 0.4
        color: primary ? (bm.containsMouse ? Theme.accentHover : Theme.accent) : (bm.containsMouse ? Theme.surfaceHover : Theme.surface)
        border.color: danger ? Theme.warn : "transparent"
        Text { id: bt; font.family: Theme.font; anchors.centerIn: parent; text: b.text; color: b.primary ? Theme.accentInk : (b.danger ? Theme.warn : Theme.text)
            font.pixelSize: 14; font.weight: b.primary ? Font.DemiBold : Font.Normal }
        MouseArea { id: bm; anchors.fill: parent; hoverEnabled: true; enabled: b.enabled; cursorShape: Qt.PointingHandCursor; onClicked: b.clicked() }
    }
    component Field: Rectangle {
        id: f
        property alias text: inp.text
        property string placeholder
        property bool secret: false
        property int maxLength: 2048
        signal accepted()
        height: 34; radius: 9 * Theme.round; color: Theme.surface; border.color: inp.activeFocus ? Theme.accentLine : Theme.border
        TextInput {
            id: inp; anchors { fill: parent; leftMargin: 10; rightMargin: 10 }
            verticalAlignment: TextInput.AlignVCenter; color: Theme.text; font.pixelSize: 15; clip: true; selectByMouse: true
            maximumLength: f.maxLength; echoMode: f.secret ? TextInput.Password : TextInput.Normal
            onAccepted: f.accepted()
            Text { font.family: Theme.font; anchors.verticalCenter: parent.verticalCenter; visible: !parent.text && !parent.activeFocus
                text: f.placeholder; color: Theme.dim; font.pixelSize: 15; width: parent.width; elide: Text.ElideRight }
        }
        MouseArea { anchors.fill: parent; cursorShape: Qt.IBeamCursor; onClicked: inp.forceActiveFocus() }
    }

    Rectangle {
        id: card
        anchors.centerIn: parent
        scale: dlg.k
        width: dlg.big ? Math.min(900, (parent.width - 24) / dlg.k) : Math.min(680, parent.width - 40)
        height: dlg.big ? (parent.height - 24) / dlg.k : Math.min(720, parent.height - 40)
        radius: 16 * Theme.round; color: Theme.surfaceDeep; border.color: Theme.border
        MouseArea { anchors.fill: parent }   // swallow clicks

        Flickable {
            id: flick
            anchors { left: parent.left; right: parent.right; top: parent.top; bottom: bottomRow.top; margins: 22; bottomMargin: 12 }
            contentHeight: col.height; clip: true
            Column {
                id: col
                width: parent.width
                spacing: 10
                Text { font.family: Theme.headFont; width: parent.width; elide: Text.ElideRight; font.capitalization: Theme.headCaps ? Font.AllUppercase : Font.MixedCase
                    text: dlg.tab === 0 ? tr("remotePlayTitle") : dlg.tab === 1 ? "Moonlight" : dlg.tab === 2 ? "GeForce NOW" : "Xbox Cloud"; color: Theme.heading; font.pixelSize: 20 * Theme.headScale; font.weight: Font.DemiBold }
                Segmented { width: parent.width; model: [tr("rpTabPs"), tr("rpTabPc"), "GeForce NOW", "Xbox Cloud"]; current: dlg.tab; onPicked: (i) => dlg.tab = i }

                // ================= Xbox Cloud (ungoogled-chromium with Better xCloud, headless; its tab is the source)
                Column {
                    visible: dlg.tab === 3
                    width: parent.width; spacing: 10
                    readonly property string st: player.xcState
                    Hint { text: tr("xcIntro") }
                    Hint { visible: player.xcMessage !== ""; text: player.xcMessage; color: Theme.warn }
                    Btn { visible: parent.st === "missing"; text: tr("xcInstall"); primary: true; onClicked: player.xcInstall() }
                    Hint { visible: parent.st === "installing"; text: tr("xcInstalling") + " " + player.xcProgress + " %" }
                    Row {
                        visible: parent.st === "ready"
                        spacing: 8
                        Btn { text: tr("xcPlay"); primary: true; onClicked: player.xcStart() }
                    }
                    Hint { visible: parent.st === "ready"; text: tr("xcSignInHint") }
                    Hint { visible: parent.st === "signIn"; text: tr("xcSigningIn"); color: Theme.accent }
                    Item {
                        visible: parent.st === "ready"
                        width: parent.width; height: 36
                        Text { font.family: Theme.font; anchors.verticalCenter: parent.verticalCenter; width: parent.width - 70; wrapMode: Text.Wrap
                            text: tr("xcMic"); color: Theme.text; font.pixelSize: 14 }
                        ToggleSwitch { anchors { right: parent.right; verticalCenter: parent.verticalCenter }
                            checked: player.xcMic; onToggled: (v) => player.xcMic = v }
                    }
                    Hint { text: tr("xcNote") }
                }

                // ================= GeForce NOW (OpenNOW's core and streamer, the add-on)
                Column {
                    visible: dlg.tab === 2
                    width: parent.width; spacing: 10
                    readonly property string st: player.gfnState
                    Hint { text: tr("gfnIntro") }
                    Hint { visible: player.gfnMessage !== ""; text: player.gfnMessage
                        color: parent.st === "error" || parent.st === "missing" ? Theme.warn : Theme.muted }
                    // the add-on
                    Btn { visible: parent.st === "missing"; text: tr("gfnInstall"); primary: true; onClicked: player.gfnInstall() }
                    Hint { visible: parent.st === "installing"; text: tr("gfnInstalling") + " " + player.gfnProgress + " %" }
                    Btn { visible: parent.st === "error"; text: tr("gfnRetry"); onClicked: player.gfnOpen() }
                    // sign-in
                    Btn { visible: parent.st === "signedOut"; text: tr("gfnSignIn"); primary: true; onClicked: player.gfnSignIn() }
                    Column {
                        visible: parent.st === "signIn"
                        width: parent.width; spacing: 6
                        Hint { text: tr("gfnCodeHint") }
                        Text { font.family: Theme.headFont; text: player.gfnCode; color: Theme.heading; font.pixelSize: 36; font.weight: Font.Bold; font.letterSpacing: 5 }
                        Row {
                            spacing: 8
                            Btn { text: tr("gfnOpenPage"); primary: true; enabled: player.gfnUrl !== ""; onClicked: Qt.openUrlExternally(player.gfnUrl) }
                            Btn { text: tr("cancel"); onClicked: player.gfnCancelSignIn() }
                        }
                    }
                    // a game already running on the account: take it up, or end it and start the one chosen
                    Row {
                        visible: parent.st === "conflict"
                        spacing: 8
                        Btn { text: tr("gfnResumeOther"); primary: true; onClicked: player.gfnResumeOther() }
                        Btn { text: tr("gfnEndOther"); danger: true; onClicked: player.gfnEndOther() }
                        Btn { text: tr("cancel"); onClicked: player.gfnCancel() }
                    }
                    // the queue / starting
                    Btn { visible: parent.st === "queue" || parent.st === "launching" || parent.st === "ad"; text: tr("cancel"); danger: true; onClicked: player.gfnCancel() }
                    // signed in: the library
                    Item {
                        visible: parent.st === "ready"
                        width: parent.width; height: 36
                        Text { font.family: Theme.font; anchors.verticalCenter: parent.verticalCenter; color: Theme.ok; font.pixelSize: 14
                            text: "✓ " + (player.gfnUser !== "" ? player.gfnUser : tr("gfnSignedIn")) }
                        Row {
                            anchors.right: parent.right; spacing: 8
                            Btn { text: tr("mlRefresh"); onClicked: player.gfnRefresh() }
                            Btn { text: tr("gfnSignOut"); danger: true; onClicked: player.gfnSignOut() }
                        }
                    }
                    // HDR: asked for from GeForce NOW (H.265, 10-bit) when the game has it
                    Item {
                        visible: parent.st === "ready"
                        width: parent.width; height: 36
                        Text { font.family: Theme.font; anchors.verticalCenter: parent.verticalCenter; width: parent.width - 70; wrapMode: Text.Wrap
                            text: tr("gfnHdr"); color: Theme.text; font.pixelSize: 14 }
                        ToggleSwitch { anchors { right: parent.right; verticalCenter: parent.verticalCenter }
                            checked: player.gfnHdr; onToggled: (v) => player.gfnHdr = v }
                    }
                    Flow {
                        visible: parent.st === "ready"
                        width: parent.width; spacing: 10
                        Repeater {
                            model: player.gfnGames
                            delegate: Rectangle {
                                id: gcard
                                required property var modelData
                                required property int index
                                width: 132; height: 206; radius: 10 * Theme.round
                                color: gma.containsMouse ? Theme.surfaceHover : Theme.surface
                                border.color: gma.containsMouse ? Theme.accent : "transparent"
                                Image { id: gimg; x: 6; y: 6; width: parent.width - 12; height: 164; fillMode: Image.PreserveAspectCrop
                                    source: gcard.modelData.image; asynchronous: true; clip: true }
                                Text { anchors { left: parent.left; right: parent.right; bottom: parent.bottom; margins: 8 }
                                    font.family: Theme.font; text: gcard.modelData.title; color: Theme.text; font.pixelSize: 13; elide: Text.ElideRight }
                                MouseArea { id: gma; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor
                                    onClicked: player.gfnPlay(gcard.index) }
                                // (the controller's A on a focused card)
                                signal clicked()
                                onClicked: player.gfnPlay(gcard.index)
                            }
                        }
                    }
                    Hint { text: tr("gfnNote") }
                }

                // ================= a PC through Moonlight (Sunshine)
                Column {
                    visible: dlg.tab === 1
                    width: parent.width; spacing: 10
                    Hint { text: tr("mlIntro") }
                    Item {
                        width: parent.width; height: 36
                        Section { anchors.verticalCenter: parent.verticalCenter; text: tr("mlPcs") }
                        Btn { anchors.right: parent.right; text: tr("mlRefresh"); enabled: !dlg.busy; onClicked: player.mlRefresh() }
                    }
                    Hint { visible: dlg.mlHosts.length === 0; text: tr("mlNone") }
                    Repeater {
                        model: dlg.mlHosts
                        delegate: Rectangle {
                            id: pc
                            required property var modelData
                            width: col.width; height: pcCol.height + 16; radius: 10 * Theme.round
                            color: Theme.surface
                            Column {
                                id: pcCol
                                x: 12; y: 8; width: parent.width - 24; spacing: 8
                                Item {
                                    width: parent.width; height: 30
                                    Column {
                                        anchors.verticalCenter: parent.verticalCenter
                                        width: parent.width - 230
                                        Text { font.family: Theme.font; width: parent.width; elide: Text.ElideRight; color: Theme.heading; font.pixelSize: 15; font.weight: Font.Medium
                                            text: pc.modelData.name }
                                        Text { font.family: Theme.font; width: parent.width; elide: Text.ElideRight; font.pixelSize: 12
                                            color: pc.modelData.online && pc.modelData.paired ? Theme.ok : Theme.muted
                                            text: (!pc.modelData.online ? tr("mlOffline") : pc.modelData.paired ? tr("mlPaired") : tr("mlNotPaired"))
                                                  + (pc.modelData.running ? "  ·  " + tr("mlRunning") + ": " + pc.modelData.running : "") + "  ·  " + pc.modelData.address }
                                    }
                                    Row {
                                        anchors { right: parent.right; verticalCenter: parent.verticalCenter }
                                        spacing: 8
                                        Btn { visible: !pc.modelData.online && !!pc.modelData.canWake; text: tr("mlWake"); primary: true; enabled: !dlg.busy
                                            onClicked: player.mlWake(pc.modelData.id) }
                                        Btn { visible: pc.modelData.currentGame > 0 && pc.modelData.paired; text: tr("mlQuit"); enabled: !dlg.busy
                                            onClicked: player.mlQuitApp(pc.modelData.id) }
                                        Btn { visible: !pc.modelData.paired; text: tr("mlPair"); primary: true; enabled: !dlg.busy && pc.modelData.online
                                            onClicked: player.mlPair(pc.modelData.id) }
                                        Btn { text: tr("mlRemove"); danger: true; onClicked: player.mlRemoveHost(pc.modelData.id) }
                                    }
                                }
                                // pairing: the PIN to type into Sunshine
                                Column {
                                    visible: player.mlPin !== "" && player.mlPairingId === pc.modelData.id
                                    width: parent.width; spacing: 4
                                    Hint { text: tr("mlPairHint") }
                                    Text { font.family: Theme.headFont; text: player.mlPin; color: Theme.accent; font.pixelSize: 34; font.weight: Font.Bold; font.letterSpacing: 6 }
                                }
                                // its apps (Desktop, Steam Big Picture and what was added in Sunshine)
                                Flow {
                                    visible: pc.modelData.paired && pc.modelData.online
                                    width: parent.width; spacing: 8
                                    Repeater {
                                        model: pc.modelData.apps
                                        delegate: Btn {
                                            required property var modelData
                                            text: (modelData.id === pc.modelData.currentGame ? "▶ " : "") + modelData.name
                                            primary: modelData.id === pc.modelData.currentGame || pc.modelData.currentGame === 0
                                            enabled: !dlg.busy && (pc.modelData.currentGame === 0 || modelData.id === pc.modelData.currentGame)
                                            onClicked: player.mlPlay(pc.modelData.id, modelData.id, modelData.name)
                                        }
                                    }
                                }
                            }
                        }
                    }
                    Section { text: tr("mlAddTitle") }
                    Hint { text: tr("mlAddHint") }
                    Row {
                        spacing: 8
                        Field { id: mlIp; width: Math.min(260, col.width - 140); placeholder: "192.168.1.20"; maxLength: 253
                            onAccepted: { player.mlAddHost(text); text = "" } }
                        Btn { text: tr("mlAdd"); enabled: mlIp.text.trim() !== "" && !dlg.busy
                            onClicked: { player.mlAddHost(mlIp.text); mlIp.text = "" } }
                    }
                    Section { text: tr("psPicture") }
                    Segmented { width: col.width; model: ["720p", "1080p", "1440p", "4K"]
                        current: player.mlHeight === 720 ? 0 : player.mlHeight === 1440 ? 2 : player.mlHeight === 2160 ? 3 : 1
                        onPicked: (i) => player.mlHeight = [720, 1080, 1440, 2160][i] }
                    Segmented { width: col.width; model: ["30 fps", "60 fps", "120 fps"]
                        current: player.mlFps === 30 ? 0 : player.mlFps === 120 ? 2 : 1
                        onPicked: (i) => player.mlFps = [30, 60, 120][i] }
                    Item {
                        width: col.width; height: 36
                        Text { font.family: Theme.font; anchors.verticalCenter: parent.verticalCenter; width: parent.width - 70; wrapMode: Text.Wrap
                            text: tr("mlHdr"); color: Theme.text; font.pixelSize: 14 }
                        ToggleSwitch { anchors { right: parent.right; verticalCenter: parent.verticalCenter }
                            checked: player.mlHdr; onToggled: (v) => player.mlHdr = v }
                    }
                    Hint { text: tr("mlControllerHint") }
                }

                // ================= PlayStation
                Column {
                visible: dlg.tab === 0
                width: parent.width; spacing: 10
                Hint { text: tr("psIntro") }

                // ---- account
                Section { text: tr("psAccount") }
                Row {
                    visible: player.psHasAccount && !dlg.loginOpen
                    spacing: 10
                    Text { font.family: Theme.font; anchors.verticalCenter: parent.verticalCenter; text: "✓ " + tr("psAccountLinked"); color: Theme.ok; font.pixelSize: 14 }
                    Btn { text: tr("psChange"); onClicked: dlg.loginOpen = true }
                }
                Column {
                    visible: !player.psHasAccount || dlg.loginOpen
                    width: parent.width; spacing: 8
                    Hint { text: tr("psLoginHint") }
                    Btn { text: tr("psLogin"); primary: true; onClicked: player.psOpenLogin() }
                    Field { id: loginIn; width: parent.width; placeholder: tr("psPasteAddress")
                        onAccepted: { player.psSetLogin(text); text = ""; dlg.loginOpen = false } }
                    Row {
                        spacing: 8
                        Btn { text: tr("psSave"); enabled: loginIn.text.length > 0 && !dlg.busy
                            onClicked: { player.psSetLogin(loginIn.text); loginIn.text = ""; dlg.loginOpen = false } }
                        Btn { visible: player.psHasAccount; text: tr("cancel"); onClicked: dlg.loginOpen = false }
                    }
                }
                // over the internet (PSN connects the two networks); a sign-in from before 2.4 has no token for it
                Item {
                    visible: player.psHasAccount && !dlg.loginOpen
                    width: col.width; height: 36
                    Text { font.family: Theme.font; anchors.verticalCenter: parent.verticalCenter; width: parent.width - 70; wrapMode: Text.Wrap
                        text: tr("psInternet"); color: player.psInternetReady ? Theme.text : Theme.muted; font.pixelSize: 14 }
                    ToggleSwitch { anchors { right: parent.right; verticalCenter: parent.verticalCenter }
                        enabled: player.psInternetReady; checked: player.psInternet && player.psInternetReady; onToggled: (v) => player.psInternet = v }
                }
                Hint { visible: player.psHasAccount && !dlg.loginOpen; text: player.psInternetReady ? tr("psInternetHint") : tr("psInternetNeedLogin") }
                Btn { visible: player.psHasAccount && !dlg.loginOpen && !player.psInternetReady; text: tr("psInternetLogin"); enabled: !dlg.busy
                    onClicked: player.psOpenLogin() }

                // ---- consoles
                Section { text: tr("psConsoles") }
                Hint { visible: consoleModel.count === 0; text: tr("psSearching") }
                Repeater {
                    model: consoleModel
                    delegate: Rectangle {
                        id: row
                        required property var model
                        readonly property var modelData: model
                        readonly property bool open: dlg.selId === modelData.id
                        width: col.width; height: rowCol.height + 16; radius: 10 * Theme.round
                        color: open ? Theme.accentSoft : Theme.surface; border.color: open ? Theme.accent : "transparent"
                        Column {
                            id: rowCol
                            x: 12; y: 8; width: parent.width - 24; spacing: 8
                            Item {
                                width: parent.width; height: 30
                                Column {
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: parent.width - (row.modelData.manual === true ? 230 : 120)
                                    Text { font.family: Theme.font; width: parent.width; elide: Text.ElideRight; color: Theme.heading; font.pixelSize: 15; font.weight: Font.Medium
                                        text: row.modelData.name + "  ·  " + (row.modelData.ps5 ? "PS5" : "PS4") }
                                    Text { font.family: Theme.font; width: parent.width; elide: Text.ElideRight; font.pixelSize: 12
                                        color: row.modelData.ready ? Theme.ok : Theme.muted
                                        text: (row.modelData.manual ? tr("psManualWaiting") : !row.modelData.found ? tr("psNotFound") : row.modelData.ready ? tr("psReady") : tr("psRest"))
                                              + (row.modelData.app ? "  ·  " + row.modelData.app : "") + "  ·  " + row.modelData.host }
                                }
                                Btn {
                                    anchors { right: parent.right; verticalCenter: parent.verticalCenter }
                                    visible: row.modelData.registered
                                    text: tr("psPlay"); primary: true; enabled: !dlg.busy
                                    onClicked: { player.psConnect(row.modelData.id) }
                                }
                                Btn {
                                    id: regBtn
                                    anchors { right: parent.right; verticalCenter: parent.verticalCenter }
                                    visible: !row.modelData.registered
                                    text: tr("psRegister"); enabled: player.psHasAccount && !dlg.busy
                                    onClicked: dlg.selId = row.open ? "" : row.modelData.id
                                }
                                Btn {   // an address typed in: take it away again
                                    anchors { right: regBtn.left; rightMargin: 8; verticalCenter: parent.verticalCenter }
                                    visible: row.modelData.manual === true
                                    text: tr("psRemoveHost"); danger: true
                                    onClicked: { dlg.selId = ""; player.psRemoveHost(row.modelData.host) }
                                }
                            }
                            // registration: the PIN from the console
                            Column {
                                visible: row.open && !row.modelData.registered
                                width: parent.width; spacing: 8
                                Hint { text: (row.modelData.ps5 ? tr("psPinHintPs5") : tr("psPinHintPs4")) + (row.modelData.manual ? " " + tr("psManualRegister") : "") }
                                Row {
                                    spacing: 8
                                    Field { id: pinIn; width: 160; placeholder: "12345678"; maxLength: 9
                                        onAccepted: player.psRegister(row.modelData.id, text) }
                                    Btn { text: tr("psRegister"); primary: true; enabled: pinIn.text.length >= 8 && !dlg.busy
                                        onClicked: player.psRegister(row.modelData.id, pinIn.text) }
                                }
                            }
                            // a registered console: login passcode, forget
                            Row {
                                visible: row.modelData.registered
                                spacing: 8
                                Field { width: 200; placeholder: tr("psPasscode"); secret: true; maxLength: 4
                                    text: row.modelData.passcode; onAccepted: player.psSetPasscode(row.modelData.id, text)
                                    onTextChanged: if (text.length === 4 || text.length === 0) player.psSetPasscode(row.modelData.id, text) }
                                Btn { text: tr("psForget"); danger: true; onClicked: player.psForget(row.modelData.id) }
                            }
                        }
                    }
                }

                // ---- a console by its IP address (the search does not reach it, or a firewall drops its answer)
                Section { text: tr("psManualTitle") }
                Hint { text: tr("psManualHint") }
                Row {
                    id: manualRow
                    spacing: 8
                    property bool ps5: true
                    Field { id: ipIn; width: Math.min(220, col.width - 300); placeholder: "192.168.1.50"; maxLength: 253
                        onAccepted: if (player.psAddHost(text, manualRow.ps5)) text = "" }
                    Segmented { width: 150; model: ["PS5", "PS4"]; current: manualRow.ps5 ? 0 : 1; onPicked: (i) => manualRow.ps5 = i === 0 }
                    Btn { text: tr("psAddHost"); enabled: ipIn.text.trim() !== ""
                        onClicked: if (player.psAddHost(ipIn.text, manualRow.ps5)) ipIn.text = "" }
                }

                // ---- picture
                Section { text: tr("psPicture") }
                Segmented { width: col.width; model: ["360p", "540p", "720p", "1080p"]; current: [360, 540, 720, 1080].indexOf(player.psHeight)
                    onPicked: (i) => player.psHeight = [360, 540, 720, 1080][i] }
                Segmented { width: col.width; model: ["30 fps", "60 fps"]; current: player.psFps === 30 ? 0 : 1
                    onPicked: (i) => player.psFps = i === 0 ? 30 : 60 }
                Text { font.family: Theme.font; text: tr("psBitrate"); color: Theme.text; font.pixelSize: 14 }
                Segmented {
                    readonly property var values: [0, 5000, 10000, 15000, 20000, 30000]
                    width: col.width; model: [tr("psBitrateAuto"), "5", "10", "15", "20", "30 Mbit/s"]
                    current: Math.max(0, values.indexOf(player.psBitrate)); onPicked: (i) => player.psBitrate = values[i] }
                Hint { text: tr("psPictureHint") }
                Item {
                    width: col.width; height: 36
                    Text { font.family: Theme.font; anchors.verticalCenter: parent.verticalCenter; width: parent.width - 70; wrapMode: Text.Wrap
                        text: tr("psHdr"); color: Theme.text; font.pixelSize: 14 }
                    ToggleSwitch { anchors { right: parent.right; verticalCenter: parent.verticalCenter }
                        checked: player.psHdr; onToggled: (v) => player.psHdr = v }
                }

                // ---- controller
                Section { text: tr("controller") }
                Text { font.family: Theme.font; text: tr("psHaptics"); color: Theme.text; font.pixelSize: 14 }
                Segmented { width: col.width; model: [tr("psHapticsOff"), tr("psHapticsRumble"), tr("psHapticsOn")]
                    current: player.psHaptics; onPicked: (i) => player.psHaptics = i }
                Text { font.family: Theme.font; text: tr("psVibration"); color: Theme.text; font.pixelSize: 14 }
                Segmented {
                    readonly property var values: [25, 50, 75, 100]
                    width: col.width; model: ["25 %", "50 %", "75 %", "100 %"]
                    current: Math.max(0, values.indexOf(player.psVibration)); onPicked: (i) => player.psVibration = values[i] }
                Item {
                    width: col.width; height: 36
                    Text { font.family: Theme.font; anchors.verticalCenter: parent.verticalCenter; width: parent.width - 70; wrapMode: Text.Wrap
                        text: tr("psTouchpad"); color: Theme.text; font.pixelSize: 14 }
                    ToggleSwitch { anchors { right: parent.right; verticalCenter: parent.verticalCenter }
                        checked: player.psTouchpad; onToggled: (v) => player.psTouchpad = v }
                }
                Item {
                    width: col.width; height: 36
                    Text { font.family: Theme.font; anchors.verticalCenter: parent.verticalCenter; width: parent.width - 70; wrapMode: Text.Wrap
                        text: tr("psHandheldPads"); color: Theme.text; font.pixelSize: 14 }
                    ToggleSwitch { anchors { right: parent.right; verticalCenter: parent.verticalCenter }
                        checked: player.psHandheldPads; onToggled: (v) => player.psHandheldPads = v }
                }
                Item {
                    width: col.width; height: 36
                    Text { font.family: Theme.font; anchors.verticalCenter: parent.verticalCenter; width: parent.width - 70; wrapMode: Text.Wrap
                        text: tr("psMotion"); color: Theme.text; font.pixelSize: 14 }
                    ToggleSwitch { anchors { right: parent.right; verticalCenter: parent.verticalCenter }
                        checked: player.psMotion; onToggled: (v) => player.psMotion = v }
                }
                Hint { text: tr("psControllerHint") }

                // ---- when the stream ends
                Section { text: tr("psOnEnd") }
                Segmented { width: col.width; model: [tr("psOnEndAsk"), tr("psOnEndRest"), tr("psOnEndNothing")]
                    current: player.psOnEnd; onPicked: (i) => player.psOnEnd = i }
                Hint { text: [tr("psOnEndAskHint"), tr("psOnEndRestHint"), tr("psOnEndNothingHint")][player.psOnEnd] }
                }
            }
        }

        // status + close
        Item {
            id: bottomRow
            anchors { left: parent.left; right: parent.right; bottom: parent.bottom; margins: 22 }
            height: Math.max(38, statusText.implicitHeight)
            Text {
                id: statusText
                anchors { left: parent.left; right: closeBtn.left; rightMargin: 12; verticalCenter: parent.verticalCenter }
                font.family: Theme.font; font.pixelSize: 14; wrapMode: Text.Wrap
                color: dlg.busy ? Theme.accent : player.psMessageError ? Theme.warn : Theme.ok
                text: dlg.busy ? player.psBusy : player.psMessage
            }
            Btn { id: closeBtn; anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter; text: tr("close"); onClicked: dlg.close() }
        }
    }

    // a stream that started closes the window
    Connections { target: player; function onMediaChanged() { if (dlg.visible && player.psActive) dlg.close() } }
}
