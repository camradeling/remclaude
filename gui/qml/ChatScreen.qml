import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import "status.js" as StatusUtil

ApplicationWindow {
    id: root
    visible: true
    width: 720
    height: 900
    title: Qt.application.displayName

    // ── Palette (from confucius) ─────────────────────────────────────────────
    readonly property color bg:         "#1e1e2e"
    readonly property color surface:    "#2a2a3e"
    readonly property color userBubble: "#3a5a8a"
    readonly property color aiBubble:   "#2e4a3e"
    readonly property color textPrimary:"#e0e0e0"
    readonly property color textDim:    "#888899"
    readonly property color accent:     "#7b9ac4"
    readonly property color errBubble:  "#5a2e2e"

    readonly property bool voiceBusy: voice.recording || voice.transcribing
    readonly property bool canEditDraft: remote.currentSession !== "" && !remote.busy && !voiceBusy
    readonly property bool canSend: remote.connected && canEditDraft
    property string voiceProfile: ""
    property string voiceSession: ""

    function sendDraft() {
        if (!sendBtn.enabled)
            return
        Qt.inputMethod.commit()
        const prompt = inputField.text.trim()
        if (prompt.length === 0)
            return
        selectionMenu.close()
        remote.sendMessage(prompt)
        inputField.clear()
    }

    function openSelection(editor, point, editable) {
        if (selectionMenu.editor && selectionMenu.editor !== editor)
            selectionMenu.editor.deselect()
        editor.cursorPosition = editor.positionAt(point.x, point.y)
        editor.selectWord()
        selectionMenu.editor = editor
        selectionMenu.editableDraft = editable
        const location = editor.mapToItem(root.contentItem, point.x, point.y)
        selectionMenu.x = location.x - selectionMenu.width / 2
        selectionMenu.y = location.y - selectionMenu.implicitHeight - 12
        selectionMenu.open()
    }

    function startVoice(model, language) {
        if (!canEditDraft)
            return
        selectionMenu.close()
        Qt.inputMethod.commit()
        Qt.inputMethod.hide()
        inputField.focus = false
        voiceProfile = profiles.currentId
        voiceSession = remote.currentSession
        voice.start(model, language)
    }

    color: root.bg
    palette.window: root.surface
    palette.base: root.bg
    palette.text: root.textPrimary
    palette.windowText: root.textPrimary
    palette.button: "#3a4a64"
    palette.buttonText: root.textPrimary
    palette.placeholderText: root.textDim
    palette.highlight: root.accent

    // Avoid Connections targeting a C++ context property (noisy Qt 6.2 warning).
    Component.onCompleted: {
        remote.errorOccurred.connect(function(msg) { toast.show(msg) })
        voice.failed.connect(function(msg) { toast.show(msg) })
        voice.transcriptReady.connect(function(text) {
            if (voiceProfile !== profiles.currentId || voiceSession !== remote.currentSession)
                return
            inputField.text = inputField.text.trim() ? inputField.text + " " + text : text
        })
        remote.currentSessionChanged.connect(function() {
            selectionMenu.close()
            voice.cancel()
        })
        profiles.currentChanged.connect(function() {
            selectionMenu.close()
            voice.cancel()
        })
        if (profiles.count === 0)
            openSettings("editor", "")
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // ── Header ───────────────────────────────────────────────────────────
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: headerLayout.implicitHeight + 16
            color: root.surface
            enabled: !root.voiceBusy

            ColumnLayout {
                id: headerLayout
                anchors { fill: parent; margins: 8 }
                spacing: 6

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 44
                    radius: 10
                    color: root.bg
                    border.color: "#44445a"

                    Rectangle {
                        anchors { left: parent.left; verticalCenter: parent.verticalCenter; leftMargin: 10 }
                        width: 3
                        height: 22
                        radius: 1.5
                        color: root.accent
                    }

                    Label {
                        anchors { fill: parent; leftMargin: 22; rightMargin: 12 }
                        text: {
                            const name = remote.currentSession
                            const session = remote.sessions.find(row => row.name === name)
                            return (session && session.title) || name || Qt.application.displayName
                        }
                        font.pixelSize: 20
                        font.bold: true
                        color: root.textPrimary
                        verticalAlignment: Text.AlignVCenter
                        elide: Text.ElideRight
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    HeaderButton {
                        kind: "menu"
                        text: "Sessions"
                        onClicked: sessionsDrawer.open()
                    }

                    // Profile chip: tap = switcher, long-press = jump to the previous profile.
                    Rectangle {
                        id: chip
                        visible: profiles.count > 0
                        readonly property var st: StatusUtil.stateOf(remote.profileStates, profiles.currentId)
                        Layout.fillWidth: true
                        Layout.minimumWidth: 36
                        Layout.preferredHeight: 52
                        radius: 16
                        color: chipMouse.pressed ? "#3a3a55" : "#33334a"
                        border.color: "#44445a"

                        RowLayout {
                            id: chipRow
                            anchors { fill: parent; leftMargin: 10; rightMargin: 10 }
                            spacing: 6
                            Rectangle { width: 9; height: 9; radius: 4.5; color: StatusUtil.dotColor(chip.st) }
                            Label {
                                text: profiles.current.name || ""
                                color: root.textPrimary
                                font.pixelSize: 17
                                font.bold: true
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }
                        }
                        // Unread replies waiting in other profiles.
                        Rectangle {
                            visible: remote.otherUnread > 0
                            anchors { right: parent.right; top: parent.top; margins: -3 }
                            width: Math.max(16, otherBadge.implicitWidth + 8); height: 16; radius: 8
                            color: root.accent
                            Label { id: otherBadge; anchors.centerIn: parent; text: remote.otherUnread
                                    color: root.bg; font.pixelSize: 10; font.bold: true }
                        }
                        MouseArea {
                            id: chipMouse
                            anchors.fill: parent
                            onClicked: switcher.open()
                            onPressAndHold: profiles.switchToPrevious()
                        }
                    }

                    Item { visible: !chip.visible; Layout.fillWidth: true }

                    BusyIndicator {
                        visible: remote.busy && root.width >= 360
                        running: remote.busy
                        implicitWidth: 28; implicitHeight: 28
                    }

                    HeaderButton {
                        visible: remote.busy
                        kind: "stop"
                        text: "Cancel reply"
                        onClicked: remote.cancel()
                    }

                    HeaderButton {
                        kind: "more"
                        text: "Settings"
                        onClicked: settingsDrawer.open()
                    }
                }
            }
        }

        // ── Message list ─────────────────────────────────────────────────────
        ListView {
            id: messageList
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            enabled: !root.voiceBusy
            model: remote.messages
            spacing: 8
            leftMargin: 12
            rightMargin: 54
            topMargin: 12
            bottomMargin: 12

            onContentYChanged: {
                scrollIdle.restart()
                if (selectionMenu.visible)
                    selectionMenu.close()
            }

            Timer { id: scrollIdle; interval: 1600 }

            TapHandler {
                gesturePolicy: TapHandler.DragThreshold
                onTapped: selectionMenu.close()
            }

            Item {
                id: scrollRail
                parent: messageList
                z: 2
                anchors { top: parent.top; bottom: parent.bottom; right: parent.right; margins: 4 }
                width: 44
                visible: !root.voiceBusy && messageScrollBar.size < 0.999 &&
                         (messageList.moving || scrollIdle.running || messageScrollBar.pressed ||
                          scrollUp.down || scrollDown.down)

                ScrollArrow {
                    id: scrollUp
                    anchors { top: parent.top; horizontalCenter: parent.horizontalCenter }
                    enabled: !messageList.atYBeginning
                    Accessible.name: "Scroll up"
                    onClicked: { messageScrollBar.decrease(); scrollIdle.restart() }
                }

                Item {
                    id: scrollTrack
                    anchors { top: scrollUp.bottom; bottom: scrollDown.top; left: parent.left; right: parent.right }
                }

                ScrollArrow {
                    id: scrollDown
                    anchors { bottom: parent.bottom; horizontalCenter: parent.horizontalCenter }
                    downwards: true
                    enabled: !messageList.atYEnd
                    Accessible.name: "Scroll down"
                    onClicked: { messageScrollBar.increase(); scrollIdle.restart() }
                }
            }

            ScrollBar.vertical: ScrollBar {
                id: messageScrollBar
                parent: scrollTrack
                anchors.fill: parent
                padding: 10
                minimumSize: 0.07
                stepSize: size / 3
                background: Item {
                    Rectangle {
                        anchors { top: parent.top; bottom: parent.bottom; horizontalCenter: parent.horizontalCenter }
                        width: 6
                        radius: 3
                        color: root.surface
                    }
                }
                contentItem: Rectangle { radius: 7; color: root.accent }
            }

            onCountChanged: Qt.callLater(function() { messageList.positionViewAtEnd() })

            delegate: Item {
                width: messageList.width - messageList.leftMargin - messageList.rightMargin
                height: bubble.implicitHeight + 4

                readonly property bool isUser: modelData.role === "user"
                readonly property bool isError: modelData.role === "error"

                Rectangle {
                    id: bubble
                    width: Math.min(bubbleText.implicitWidth + 24, parent.width * 0.86)
                    implicitHeight: bubbleText.implicitHeight + 18
                    anchors.right: isUser ? parent.right : undefined
                    anchors.left:  isUser ? undefined     : parent.left
                    radius: 12
                    color: isUser ? root.userBubble : isError ? root.errBubble : root.aiBubble

                    TextEdit {
                        id: bubbleText
                        anchors {
                            left: parent.left; right: parent.right
                            top: parent.top; bottom: parent.bottom
                            margins: 9; leftMargin: 12; rightMargin: 12
                        }
                        text: isError ? "⚠ " + modelData.text : modelData.text
                        textFormat: (isUser || isError) ? TextEdit.PlainText : TextEdit.MarkdownText
                        readOnly: true
                        selectByMouse: Qt.platform.os !== "android" && Qt.platform.os !== "ios"
                        activeFocusOnPress: selectByMouse
                        persistentSelection: !selectByMouse
                        selectionColor: root.accent
                        color: root.textPrimary
                        wrapMode: TextEdit.Wrap
                        font.pixelSize: 14

                        TapHandler {
                            acceptedDevices: PointerDevice.TouchScreen | PointerDevice.Stylus
                            gesturePolicy: TapHandler.DragThreshold
                            onLongPressed: {
                                if (messageList.moving)
                                    return
                                root.openSelection(bubbleText, point.position, false)
                            }
                        }
                    }
                }
            }

            Label {
                anchors.centerIn: parent
                width: parent.width - 48
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                visible: remote.messages.length === 0
                text: profiles.count === 0
                      ? "Create a profile in Settings"
                      : !remote.connected
                      ? (remote.busy ? "Connecting…" : "Not connected — open Settings")
                      : remote.currentSession === ""
                        ? "Open Sessions to pick or create a session"
                        : "Send a prompt…"
                color: root.textDim
                font.pixelSize: 14
            }
        }

        // ── Cost line ────────────────────────────────────────────────────────
        Label {
            visible: root.voiceBusy || remote.lastCost > 0 || (remote.awaitingReplies && !remote.busy)
            Layout.fillWidth: true
            Layout.leftMargin: 12
            Layout.bottomMargin: 2
            text: voice.recording ? "Recording…"
                  : voice.cancelling ? "Discarding transcription…"
                  : voice.transcribing ? "Transcribing…"
                  : (remote.awaitingReplies && !remote.busy
                   ? "a reply is still owed by the server — it will appear when ready" +
                     (remote.lastCost > 0 ? "  ·  " : "")
                   : "") +
                  (remote.lastCost > 0 ? "last prompt: $" + remote.lastCost.toFixed(4) : "")
            color: root.textDim
            font.pixelSize: 11
            elide: Text.ElideRight
        }

        Rectangle { Layout.fillWidth: true; height: 1; color: root.surface }

        // ── Input row ────────────────────────────────────────────────────────
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: composerRow.implicitHeight + 16
            color: root.surface

            RowLayout {
                id: composerRow
                anchors { fill: parent; margins: 8 }
                spacing: 8

                ScrollView {
                    id: promptScroll
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.preferredHeight: inputField.editorHeight
                    Layout.alignment: Qt.AlignBottom
                    contentWidth: availableWidth
                    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                    ScrollBar.vertical.policy: ScrollBar.AsNeeded
                    Binding {
                        target: promptScroll.contentItem
                        property: "flickableDirection"
                        value: Flickable.VerticalFlick
                    }

                    PromptEditor {
                        id: inputField
                        placeholderText: (root.canEditDraft || root.voiceBusy) ? "Enter a prompt…"
                                       : remote.busy  ? "Waiting for a reply…"
                                       : "Connect and pick a session first"
                        enabled: root.canEditDraft
                        color: root.textPrimary
                        placeholderTextColor: root.textDim
                        font.pixelSize: 14
                        background: Rectangle {
                            radius: 8
                            color: root.bg
                            border.color: inputField.activeFocus ? root.accent : "#44445a"
                            border.width: 1
                        }

                        TapHandler {
                            acceptedDevices: PointerDevice.TouchScreen | PointerDevice.Stylus
                            gesturePolicy: TapHandler.DragThreshold
                            onTapped: selectionMenu.close()
                            onLongPressed: {
                                if (!promptScroll.contentItem.moving)
                                    root.openSelection(inputField, point.position, true)
                            }
                        }

                        // Let the compositor see bare modifier presses (layout switching).
                        Keys.onPressed: function(event) {
                            if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter)
                                    && (event.modifiers & Qt.ControlModifier)) {
                                root.sendDraft()
                                event.accepted = true
                                return
                            }
                            const modKeys = [
                                Qt.Key_Shift, Qt.Key_Alt, Qt.Key_Control, Qt.Key_Meta,
                                Qt.Key_AltGr, Qt.Key_Super_L, Qt.Key_Super_R,
                                Qt.Key_Mode_switch
                            ]
                            if (modKeys.indexOf(event.key) >= 0)
                                event.accepted = false
                        }
                    }
                }

                ActionButton {
                    Layout.alignment: Qt.AlignBottom
                    visible: voice.available && !voice.transcribing
                    text: voice.recording ? "Stop" : "Mic"
                    enabled: voice.recording || root.canEditDraft
                    onClicked: {
                        if (voice.recording) {
                            voice.stop()
                            return
                        }
                        const models = voice.models()
                        if (models.length > 0) {
                            selectionMenu.close()
                            modelPicker.model = models
                            modelDialog.open()
                        } else
                            toast.show("No Whisper models in " + voice.modelDirectory)
                    }
                }

                ActionButton {
                    Layout.alignment: Qt.AlignBottom
                    visible: root.voiceBusy
                    enabled: !voice.cancelling
                    text: "Cancel"
                    onClicked: voice.cancel()
                }

                ActionButton {
                    id: sendBtn
                    Layout.alignment: Qt.AlignBottom
                    visible: !root.voiceBusy
                    text: "Send"
                    enabled: root.canSend && (inputField.text + inputField.preeditText).trim() !== ""
                    onClicked: root.sendDraft()
                }
            }
        }
    }

    Dialog {
        id: modelDialog
        anchors.centerIn: parent
        width: Math.min(360, root.width - 32)
        padding: 16
        modal: true
        palette.base: root.bg
        palette.text: root.textPrimary
        palette.highlight: root.accent
        background: DialogSurface {}
        onAccepted: root.startVoice(modelPicker.currentText, languagePicker.currentValue)
        contentItem: ColumnLayout {
            spacing: 10
            Label { text: "Voice input"; color: root.textPrimary; font.bold: true; font.pixelSize: 20 }
            Label { text: "Language"; color: root.textPrimary }
            VoiceComboBox {
                id: languagePicker
                Layout.fillWidth: true
                textRole: "label"
                valueRole: "code"
                model: [
                    { label: "English", code: "en" },
                    { label: "Chinese", code: "zh" },
                    { label: "Russian", code: "ru" },
                    { label: "Auto-detect", code: "auto" }
                ]
            }
            Label { text: "Whisper model"; color: root.textPrimary; visible: modelPicker.count > 1 }
            VoiceComboBox {
                id: modelPicker
                Layout.fillWidth: true
                visible: count > 1
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                ActionButton { text: "Cancel"; onClicked: modelDialog.reject() }
                ActionButton { text: "OK"; onClicked: modelDialog.accept() }
            }
        }
    }

    component PromptEditor: TextArea {
        readonly property real editorHeight: Math.min(
            Math.max(52, root.height * 0.30), Math.max(52, contentHeight + topPadding + bottomPadding))
        wrapMode: TextEdit.Wrap
        textFormat: TextEdit.PlainText
        selectByMouse: true
        inputMethodHints: Qt.ImhNoEditMenu
        leftPadding: 12
        rightPadding: 14
        topPadding: 15
        bottomPadding: 15
    }

    component DialogSurface: Rectangle {
        radius: 14
        color: root.surface
        border.color: "#44445a"
    }

    Popup {
        id: selectionMenu
        parent: root.contentItem
        padding: 10
        margins: 8
        closePolicy: Popup.CloseOnEscape
        property var editor: null
        property bool editableDraft: false
        onClosed: {
            if (editor)
                editor.deselect()
            editor = null
        }
        background: DialogSurface {}
        contentItem: GridLayout {
            columns: 2
            rowSpacing: 8
            columnSpacing: 8
            ActionButton {
                implicitWidth: 96
                text: "Copy"
                enabled: !!selectionMenu.editor && selectionMenu.editor.selectedText.length > 0
                onClicked: {
                    if (selectionMenu.editor)
                        selectionMenu.editor.copy()
                    selectionMenu.close()
                }
            }
            ActionButton {
                implicitWidth: 96
                text: "Select all"
                onClicked: {
                    if (selectionMenu.editor)
                        selectionMenu.editor.selectAll()
                }
            }
            ActionButton {
                implicitWidth: 96
                visible: selectionMenu.editableDraft
                enabled: !!selectionMenu.editor && selectionMenu.editor.selectedText.length > 0
                text: "Cut"
                onClicked: {
                    selectionMenu.editor.cut()
                    selectionMenu.close()
                }
            }
            ActionButton {
                implicitWidth: 96
                visible: selectionMenu.editableDraft
                enabled: !!selectionMenu.editor && selectionMenu.editor.canPaste
                text: "Paste"
                onClicked: {
                    selectionMenu.editor.paste()
                    selectionMenu.close()
                }
            }
        }
    }

    SelectionHandle { first: true }
    SelectionHandle { first: false }

    component SelectionHandle: Item {
        id: handle
        required property bool first
        readonly property var editor: selectionMenu.editor
        readonly property bool hasSelection: selectionMenu.visible && !selectionMenu.editableDraft &&
                                             !!editor && editor.selectionStart < editor.selectionEnd
        readonly property point marker: {
            if (!hasSelection)
                return Qt.point(0, 0)
            const rect = editor.positionToRectangle(first ? editor.selectionStart : editor.selectionEnd)
            return editor.mapToItem(parent, rect.x, rect.y + rect.height)
        }
        parent: root.contentItem
        visible: hasSelection
        z: 3
        x: marker.x - width / 2
        y: marker.y - 8
        width: 36
        height: 38

        Rectangle {
            anchors { top: parent.top; topMargin: 6; horizontalCenter: parent.horizontalCenter }
            width: 3
            height: 10
            color: root.accent
        }
        Rectangle {
            anchors { top: parent.top; topMargin: 13; horizontalCenter: parent.horizontalCenter }
            width: 17
            height: 17
            radius: width / 2
            color: root.accent
            border.color: root.bg
        }
        MouseArea {
            anchors.fill: parent
            preventStealing: true
            onPositionChanged: function(mouse) {
                if (!pressed || !handle.hasSelection)
                    return
                const point = mapToItem(handle.editor, mouse.x, mouse.y - 16)
                const index = handle.editor.positionAt(point.x, point.y)
                if (handle.first)
                    handle.editor.select(Math.min(index, handle.editor.selectionEnd - 1), handle.editor.selectionEnd)
                else
                    handle.editor.select(handle.editor.selectionStart, Math.max(index, handle.editor.selectionStart + 1))
            }
        }
    }

    component ScrollArrow: ActionButton {
        id: arrow
        property bool downwards: false
        implicitWidth: 44
        implicitHeight: 44
        autoRepeat: true
        contentItem: Item {
            Item {
                anchors.centerIn: parent
                width: 16
                height: 10
                rotation: arrow.downwards ? 180 : 0
                Rectangle { x: 0; y: 4; width: 10; height: 2; rotation: -45; color: arrow.enabled ? root.textPrimary : root.textDim }
                Rectangle { x: 6; y: 4; width: 10; height: 2; rotation: 45; color: arrow.enabled ? root.textPrimary : root.textDim }
            }
        }
    }

    component HeaderButton: ActionButton {
        id: headerButton
        property string kind: "menu"
        implicitWidth: 52
        Accessible.name: text
        contentItem: Item {
            Icon { anchors.centerIn: parent; kind: headerButton.kind; color: root.textPrimary }
        }
    }

    // ── Sessions drawer (left) ───────────────────────────────────────────────
    Drawer {
        id: sessionsDrawer
        width: Math.min(400, root.width * 0.85)
        height: root.height
        edge: Qt.LeftEdge
        onOpened: if (remote.connected) remote.refreshSessions()

        SessionsScreen {
            anchors.fill: parent
            onDone: sessionsDrawer.close()
            onSwitchProfile: {
                sessionsDrawer.close()
                switcher.open()
            }
        }
    }

    // ── Settings drawer (right) ──────────────────────────────────────────────
    Drawer {
        id: settingsDrawer
        width: settingsStack.depth <= 1 ? Math.min(330, root.width * 0.82)
                                        : Math.min(440, root.width * 0.92)
        height: root.height
        edge: Qt.RightEdge

        onClosed: settingsStack.pop(null)

        StackView {
            id: settingsStack
            anchors.fill: parent
            initialItem: settingsPage
        }
    }

    Component {
        id: settingsPage
        SettingsScreen {
            onDone: settingsDrawer.close()
            onOpenProfiles: settingsStack.push(profilesPage)
            onEditProfile: function(profileId) { settingsStack.push(editorPage, { profileId: profileId }) }
        }
    }
    Component {
        id: profilesPage
        ProfilesScreen {
            onDone: settingsStack.depth > 1 ? settingsStack.pop() : settingsDrawer.close()
            onEdit: function(profileId) { settingsStack.push(editorPage, { profileId: profileId }) }
        }
    }
    Component {
        id: editorPage
        ProfileEditor {
            onDone: settingsStack.depth > 1 ? settingsStack.pop() : settingsDrawer.close()
        }
    }

    // page: "settings" | "profiles" | "editor"
    function openSettings(page, profileId) {
        settingsStack.pop(null)
        if (page === "profiles") settingsStack.push(profilesPage)
        else if (page === "editor") settingsStack.push(editorPage, { profileId: profileId })
        settingsDrawer.open()
    }

    // ── Profile switcher ─────────────────────────────────────────────────────
    Popup {
        id: switcher
        x: Math.max(8, root.width - width - 8)
        y: 56
        width: Math.min(340, root.width - 16)
        padding: 8
        modal: true
        background: Rectangle { radius: 10; color: root.surface; border.color: "#44445a" }

        ColumnLayout {
            width: parent.width
            spacing: 4

            Repeater {
                model: profiles.profiles
                delegate: Rectangle {
                    readonly property bool isCurrent: modelData.id === profiles.currentId
                    readonly property var st: StatusUtil.stateOf(remote.profileStates, modelData.id)
                    Layout.fillWidth: true
                    height: 48
                    radius: 8
                    color: isCurrent ? "#34345a" : (rowMouse.pressed ? "#33334a" : "transparent")

                    MouseArea {
                        id: rowMouse
                        anchors.fill: parent
                        onClicked: {
                            profiles.setCurrent(modelData.id)
                            switcher.close()
                        }
                    }
                    RowLayout {
                        anchors { fill: parent; leftMargin: 10; rightMargin: 10 }
                        spacing: 10
                        Rectangle { width: 10; height: 10; radius: 5; color: StatusUtil.dotColor(st) }
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 0
                            Label {
                                text: modelData.name
                                color: root.textPrimary
                                font.pixelSize: 17
                                font.bold: isCurrent
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }
                            Label {
                                text: StatusUtil.describe(st)
                                color: root.textDim
                                font.pixelSize: 11
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }
                        }
                        Rectangle {
                            visible: st.unread > 0
                            width: Math.max(20, unreadText.implicitWidth + 10); height: 20; radius: 10
                            color: root.accent
                            Label { id: unreadText; anchors.centerIn: parent; text: st.unread
                                    color: root.bg; font.pixelSize: 11; font.bold: true }
                        }
                    }
                }
            }

            Label {
                visible: profiles.previousId !== ""
                Layout.fillWidth: true
                Layout.margins: 6
                wrapMode: Text.WordWrap
                text: "Tip: long-press the profile name in the header to jump back to “" +
                      (profiles.profile(profiles.previousId).name || "") + "”."
                color: root.textDim
                font.pixelSize: 11
            }

            Rectangle { Layout.fillWidth: true; height: 1; color: "#44445a" }

            ActionButton {
                Layout.fillWidth: true
                onClicked: {
                    switcher.close()
                    root.openSettings("profiles", "")
                }
                text: "Manage profiles…"
            }
        }
    }

    // ── Toast ────────────────────────────────────────────────────────────────
    Rectangle {
        id: toast
        anchors { bottom: parent.bottom; horizontalCenter: parent.horizontalCenter; bottomMargin: 80 }
        width: toastLabel.width + 32
        height: toastLabel.implicitHeight + 16
        radius: 8
        color: "#b03030"
        visible: false
        z: 10

        Label {
            id: toastLabel
            anchors.centerIn: parent
            text: ""
            color: "white"
            font.pixelSize: 13
            wrapMode: Text.WordWrap
            width: Math.min(implicitWidth, root.width - 64)
        }

        MouseArea { anchors.fill: parent; onClicked: toast.visible = false }

        function show(msg) {
            toastLabel.text = msg
            visible = true
            hideTimer.restart()
        }

        Timer {
            id: hideTimer
            interval: 6000
            onTriggered: toast.visible = false
        }
    }
}
