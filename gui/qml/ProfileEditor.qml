import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15

// Edits one profile (not necessarily the current one). An empty profileId
// means "new profile": nothing is created until Save, after which the editor
// keeps showing the saved profile so its data folder can be filled.
Item {
    id: screen
    signal done()

    property string profileId: ""
    readonly property bool isNew: profileId === ""
    readonly property bool isCurrent: profileId !== "" && profileId === profiles.currentId

    readonly property color bg:          "#1e1e2e"
    readonly property color surface:     "#2a2a3e"
    readonly property color textPrimary: "#e0e0e0"
    readonly property color textDim:     "#888899"
    readonly property color accent:      "#7b9ac4"
    readonly property color ok:          "#7abf7a"
    readonly property color bad:         "#c07070"

    Rectangle { anchors.fill: parent; color: bg }

    // Re-check key/token presence while visible (files are copied in from outside).
    property int fileTick: 0
    Timer { interval: 2000; repeat: true; running: screen.visible; onTriggered: screen.fileTick++ }

    function load() {
        const p = isNew ? {} : profiles.profile(profileId)
        nameField.text       = p.name       || ""
        hostField.text       = p.host       || ""
        sshPortField.text    = p.sshPort    || 22
        userField.text       = p.user       || ""
        keyField.text        = p.keyPath    || ""
        remoteHostField.text = p.remoteHost || "127.0.0.1"
        remotePortField.text = p.remotePort || 8765
        tokenField.text      = p.tokenPath  || ""
    }
    Component.onCompleted: load()
    onProfileIdChanged: load()

    function fields() {
        // Android keyboards hold the word being typed as uncommitted pre-edit
        // text that TextField.text does not include yet; commit it first.
        Qt.inputMethod.commit()
        const f = {
            name:       nameField.text,
            host:       hostField.text,
            sshPort:    parseInt(sshPortField.text) || 22,
            user:       userField.text,
            remoteHost: remoteHostField.text || "127.0.0.1",
            remotePort: parseInt(remotePortField.text) || 8765
        }
        // Empty paths keep the profile's own defaults (profiles/<id>/...).
        if (keyField.text.trim() !== "")   f.keyPath   = keyField.text
        if (tokenField.text.trim() !== "") f.tokenPath = tokenField.text
        return f
    }

    function save() {
        if (isNew) {
            const id = profiles.create(nameField.text)
            profiles.update(id, fields())
            profileId = id   // stay here: show the new profile's folder
        } else if (remote.profileBusy(profileId)) {
            confirmSave.open()
        } else {
            profiles.update(profileId, fields())
        }
    }

    component FieldLabel: Label {
        color: textDim
        font.pixelSize: 12
    }

    component Field: TextField {
        Layout.fillWidth: true
        color: textPrimary
        placeholderTextColor: textDim
        font.pixelSize: 13
        selectByMouse: true
        inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
        background: Rectangle {
            radius: 6
            color: surface
            border.color: parent.activeFocus ? accent : "#44445a"
            border.width: 1
        }
    }

    component ActionButton: Button {
        property color fill: accent
        Layout.fillWidth: true
        contentItem: Label {
            text: parent.text
            color: textPrimary
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            font.pixelSize: 14
        }
        background: Rectangle { radius: 8; color: parent.enabled ? parent.fill : "#3a3a4e" }
    }

    // Hidden helper for copying text to the clipboard from QML.
    TextEdit { id: clip; visible: false }
    function copy(t) { clip.text = t; clip.selectAll(); clip.copy() }

    Flickable {
        anchors.fill: parent
        contentWidth: width
        contentHeight: col.height + 48
        clip: true
        ScrollIndicator.vertical: ScrollIndicator {}

        ColumnLayout {
            id: col
            x: 24; y: 16
            width: screen.width - 48
            spacing: 10

            RowLayout {
                Layout.fillWidth: true
                ToolButton {
                    implicitWidth: 40
                    onClicked: screen.done()
                    contentItem: Label { text: "‹"; color: textPrimary; font.pixelSize: 26
                                         horizontalAlignment: Text.AlignHCenter }
                    background: Rectangle { color: "transparent" }
                }
                Label {
                    text: isNew ? "New profile" : "Edit profile"
                    font.pixelSize: 20
                    font.bold: true
                    color: textPrimary
                    Layout.fillWidth: true
                }
            }

            FieldLabel { text: "Name" }
            Field { id: nameField; placeholderText: "home, work-box :8766, …" }

            Rectangle { Layout.fillWidth: true; height: 1; color: surface }

            // ── SSH ──────────────────────────────────────────────────────────
            Label { text: "SSH server"; color: textPrimary; font.pixelSize: 14; font.bold: true }

            FieldLabel { text: "Host / IP" }
            RowLayout {
                Layout.fillWidth: true
                Field { id: hostField; placeholderText: "192.168.1.10" }
                Field {
                    id: sshPortField
                    Layout.fillWidth: false
                    Layout.preferredWidth: 80
                    placeholderText: "22"
                    inputMethodHints: Qt.ImhDigitsOnly
                }
            }

            FieldLabel { text: "Username" }
            Field { id: userField; placeholderText: "username" }

            FieldLabel { text: "Private key (OpenSSH format, no passphrase)" }
            Field { id: keyField; placeholderText: isNew ? "default: this profile's folder/id_ed25519" : "" }
            Label {
                visible: !isNew
                text: (fileTick, remote.fileExists(keyField.text)) ? "● key file found" : "● key file not found"
                color: (fileTick, remote.fileExists(keyField.text)) ? ok : bad
                font.pixelSize: 12
            }

            Rectangle { Layout.fillWidth: true; height: 1; color: surface }

            // ── remclaude ────────────────────────────────────────────────────
            Label { text: "remclaude server (through the tunnel)"; color: textPrimary; font.pixelSize: 14; font.bold: true }

            FieldLabel { text: "Address and port, as seen from the SSH host" }
            RowLayout {
                Layout.fillWidth: true
                Field { id: remoteHostField; placeholderText: "127.0.0.1" }
                Field {
                    id: remotePortField
                    Layout.fillWidth: false
                    Layout.preferredWidth: 80
                    placeholderText: "8765"
                    inputMethodHints: Qt.ImhDigitsOnly
                }
            }

            FieldLabel { text: "Token file (first line is the token)" }
            Field { id: tokenField; placeholderText: isNew ? "default: this profile's folder/token.txt" : "" }
            Label {
                visible: !isNew
                text: (fileTick, remote.fileExists(tokenField.text)) ? "● token file found" : "● token file not found"
                color: (fileTick, remote.fileExists(tokenField.text)) ? ok : bad
                font.pixelSize: 12
            }

            // ── This profile's folder ────────────────────────────────────────
            ColumnLayout {
                visible: !isNew
                Layout.fillWidth: true
                spacing: 4
                FieldLabel { text: "This profile's folder (put its key and token here):" }
                RowLayout {
                    Layout.fillWidth: true
                    Label {
                        Layout.fillWidth: true
                        wrapMode: Text.WrapAnywhere
                        text: isNew ? "" : profiles.profileDir(profileId)
                        color: textPrimary
                        font.pixelSize: 11
                    }
                    ToolButton {
                        onClicked: screen.copy(profiles.profileDir(profileId))
                        contentItem: Label { text: "Copy"; color: accent; font.pixelSize: 12 }
                        background: Rectangle { color: "transparent" }
                    }
                }
            }

            ActionButton {
                text: isNew ? "Create profile" : (isCurrent ? "Save and connect" : "Save")
                onClicked: screen.save()
            }

            ActionButton {
                visible: !isNew && !isCurrent
                text: "Switch to this profile"
                fill: "#4a4a5e"
                onClicked: {
                    profiles.setCurrent(profileId)
                    screen.done()
                }
            }

            ActionButton {
                visible: !isNew
                text: "Delete profile"
                fill: "#5a3a3a"
                onClicked: confirmDelete.open()
            }
        }
    }

    Dialog {
        id: confirmSave
        anchors.centerIn: parent
        width: Math.min(parent.width - 40, 340)
        modal: true
        standardButtons: Dialog.Yes | Dialog.Cancel
        contentItem: Label {
            wrapMode: Text.WordWrap
            textFormat: Text.StyledText
            text: "<b>Reconnect this profile?</b><br><br>A prompt is still running. Claude " +
                  "finishes it on the server and the reply is collected after reconnecting."
        }
        onAccepted: profiles.update(profileId, fields())
    }

    Dialog {
        id: confirmDelete
        anchors.centerIn: parent
        width: Math.min(parent.width - 40, 340)
        modal: true
        standardButtons: Dialog.Yes | Dialog.Cancel
        contentItem: Label {
            wrapMode: Text.WordWrap
            textFormat: Text.StyledText
            text: "<b>Delete profile “" + nameField.text + "”?</b><br><br>Its local chat history " +
                  "and its folder (including any key and token in it) are deleted from this " +
                  "device. Sessions on the server are not touched."
        }
        onAccepted: {
            profiles.remove(profileId)
            screen.done()
        }
    }
}
