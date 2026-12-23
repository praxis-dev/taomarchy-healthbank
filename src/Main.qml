import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: win
    width: 1100
    height: 760
    minimumWidth: 720
    minimumHeight: 480
    visible: true
    title: "Healthbank"
    color: theme.background

    Material.theme: theme.dark ? Material.Dark : Material.Light
    Material.accent: theme.accent
    Material.foreground: theme.foreground
    Material.background: theme.background
    Material.roundedScale: theme.radius

    property bool helpVisible: false
    // The list of days to go to, shown over the window.
    property bool daysVisible: false
    property int daysCursor: 0
    // The day is shown as it is stored, instead of as the list to work in.
    property bool structureShown: false
    // The row under the keyboard cursor: the id of an entry or a reading.
    property string cursorId: ""
    // The reading whose value is being typed over.
    property string editingId: ""
    property bool justDeleted: false
    // The line was dictated, at least in part.
    property bool usedMic: false

    readonly property var measures: backend.measures
    // The day as one list: each entry, then its readings.
    readonly property var rows: {
        const list = []
        const entries = backend.entries, readings = backend.readings
        for (let i = 0; i < entries.length; i++) {
            list.push({ row: "entry", id: entries[i].id, data: entries[i] })
            for (let j = 0; j < readings.length; j++)
                if (readings[j].entry === entries[i].id)
                    list.push({ row: "reading", id: readings[j].id, data: readings[j] })
        }
        return list
    }
    readonly property bool historyOpen: backend.measure !== ""
    readonly property bool passphraseShown: backend.passphrase !== ""
    // The field with the keys: "entry", "value" or "".
    readonly property string field: entryInput.activeFocus ? "entry" : editInput.activeFocus ? "value" : ""
    readonly property bool typing: field !== ""

    readonly property string metaText: {
        // Read so that the text follows a language switch.
        translator.language
        if (measures.length === 0)
            return qsTr("Nothing logged yet")
        return qsTr("%1 · %2").arg(qsTr("%n readings", "", backend.readings.length)).arg(qsTr("%n measures", "", measures.length))
    }

    readonly property string dayText: {
        translator.language
        const day = new Date(backend.dayNoon)
        if (backend.daysAgo === 0)
            return qsTr("Today")
        if (backend.daysAgo === 1)
            return qsTr("Yesterday")
        return day.toLocaleDateString(Qt.locale(), day.getFullYear() === new Date().getFullYear() ? "dddd, d MMMM" : "d MMMM yyyy")
    }

    function rowIndex(id) {
        for (let i = 0; i < rows.length; i++)
            if (rows[i].id === id)
                return i
        return -1
    }

    function cursorRow() {
        const index = rowIndex(cursorId)
        return index < 0 ? null : rows[index]
    }

    function timeLabel(milliseconds) {
        translator.language
        return milliseconds ? new Date(milliseconds).toLocaleTimeString(Qt.locale(), "HH:mm") : ""
    }

    function dateLabel(date) {
        translator.language
        return new Date(date).toLocaleDateString(Qt.locale(), "d MMM")
    }

    function stateText(entry) {
        translator.language
        if (entry.state === "reading")
            return qsTr("Reading…")
        if (entry.state === "unread")
            return qsTr("Not read")
        if (entry.state === "failed")
            return qsTr("Could not be read")
        return ""
    }

    function openDays() {
        leaveEditIfAny()
        helpVisible = false
        let at = 0
        for (let i = 0; i < backend.days.length; i++)
            if (backend.days[i].open)
                at = i
        daysCursor = at
        daysVisible = true
        keys.forceActiveFocus()
        daysList.positionViewAtIndex(at, ListView.Center)
    }

    function pickDay(index) {
        const day = backend.days[index]
        daysVisible = false
        if (!day)
            return
        cursorId = ""
        backend.goToDay(day.noon)
    }

    function toggleStructure() {
        leaveEditIfAny()
        cursorId = ""
        structureShown = !structureShown
        keys.forceActiveFocus()
    }

    function entriesText(count) {
        translator.language
        return qsTr("%n entries", "", count)
    }

    function move(by) {
        if (daysVisible) {
            if (backend.days.length === 0)
                return
            daysCursor = Math.max(0, Math.min(backend.days.length - 1, daysCursor + by))
            daysList.positionViewAtIndex(daysCursor, ListView.Contain)
            return
        }
        if (rows.length === 0 || structureShown)
            return
        const index = rowIndex(cursorId)
        const next = index < 0 ? (by > 0 ? 0 : rows.length - 1) : Math.max(0, Math.min(rows.length - 1, index + by))
        cursorId = rows[next].id
        dayList.positionViewAtIndex(next, ListView.Contain)
        keys.forceActiveFocus()
    }

    function moveMeasure(by) {
        if (measures.length === 0)
            return
        let index = -1
        for (let i = 0; i < measures.length; i++)
            if (measures[i].key === backend.measure)
                index = i
        const next = index < 0 ? (by > 0 ? 0 : measures.length - 1) : Math.max(0, Math.min(measures.length - 1, index + by))
        backend.measure = measures[next].key
    }

    function send() {
        const text = entryInput.text.trim()
        if (text === "")
            return
        if (backend.submit(text, usedMic)) {
            entryInput.text = ""
            usedMic = false
            justDeleted = false
            dayList.positionViewAtEnd()
        }
    }

    function edit() {
        const row = cursorRow()
        if (!row || row.row !== "reading" || daysVisible)
            return
        editingId = row.id
        editInput.text = backend.typed(row.id)
        editInput.forceActiveFocus()
        editInput.selectAll()
    }

    function submitEdit() {
        if (editingId !== "" && backend.correct(editingId, editInput.text))
            leaveEdit()
    }

    function leaveEdit() {
        editingId = ""
        editInput.text = ""
        keys.forceActiveFocus()
    }

    // Enter on a held reading says it is right; on any other it edits.
    function act() {
        if (daysVisible)
            return pickDay(daysCursor)
        const row = cursorRow()
        if (!row)
            return entryInput.forceActiveFocus()
        if (row.row === "reading" && row.data.held)
            backend.confirm(row.id)
        else if (row.row === "reading")
            edit()
        else if (row.data.state !== "read" && row.data.state !== "reading")
            backend.readAgain(row.id)
    }

    function remove(id) {
        const index = rowIndex(id)
        if (index < 0 || daysVisible)
            return
        const row = rows[index]
        const next = rows[index + 1] || rows[index - 1] || null
        if (row.row === "entry")
            backend.removeEntry(id)
        else
            backend.removeReading(id)
        cursorId = next && rowIndex(next.id) >= 0 ? next.id : ""
        justDeleted = true
        keys.forceActiveFocus()
    }

    function readAgain() {
        const row = cursorRow()
        if (!row)
            return
        backend.readAgain(row.row === "entry" ? row.id : row.data.entry)
    }

    function restore() {
        if (!backend.canRestore)
            return
        backend.restore()
        justDeleted = false
    }

    function shiftDay(by) {
        if (daysVisible)
            return
        cursorId = ""
        leaveEditIfAny()
        backend.shiftDay(by)
    }

    function leaveEditIfAny() {
        if (editingId !== "")
            leaveEdit()
    }

    function goBack() {
        if (helpVisible)
            helpVisible = false
        else if (daysVisible)
            daysVisible = false
        else if (historyOpen)
            backend.measure = ""
        else
            cursorId = ""
    }

    Connections {
        target: backend
        function onChanged() {
            if (win.cursorId !== "" && win.rowIndex(win.cursorId) < 0)
                win.cursorId = ""
            if (win.editingId !== "" && win.rowIndex(win.editingId) < 0)
                win.leaveEdit()
        }
    }
    // The window opens ready to be typed into.
    Component.onCompleted: {
        dayList.positionViewAtEnd()
        if (!passphraseShown)
            entryInput.forceActiveFocus()
    }

    Shortcut { sequence: "Ctrl+1"; context: Qt.ApplicationShortcut; onActivated: backend.measuresShown = !backend.measuresShown }
    Shortcut { sequences: [StandardKey.ZoomIn, "Ctrl+=", "Ctrl+Shift+=", "Ctrl+Shift++"]; context: Qt.ApplicationShortcut; onActivated: backend.zoom += 0.1 }
    Shortcut { sequences: [StandardKey.ZoomOut]; context: Qt.ApplicationShortcut; onActivated: backend.zoom -= 0.1 }
    Shortcut { sequence: "Ctrl+0"; context: Qt.ApplicationShortcut; onActivated: backend.zoom = 1 }
    Shortcut { sequence: "Tab"; context: Qt.ApplicationShortcut; enabled: !win.helpVisible && !win.passphraseShown; onActivated: { win.leaveEditIfAny(); entryInput.forceActiveFocus() } }
    Shortcut { sequence: "?"; context: Qt.ApplicationShortcut; enabled: !win.typing; onActivated: win.helpVisible = !win.helpVisible }
    Shortcut { sequence: "Escape"; context: Qt.ApplicationShortcut; enabled: !win.typing && !win.passphraseShown; onActivated: win.goBack() }
    Shortcut { sequence: "Q"; context: Qt.ApplicationShortcut; enabled: !win.typing; onActivated: Qt.quit() }
    Shortcut { sequences: ["N", "I"]; context: Qt.ApplicationShortcut; enabled: !win.typing && !win.passphraseShown; onActivated: entryInput.forceActiveFocus() }
    Shortcut { sequences: ["Return", "Enter"]; context: Qt.ApplicationShortcut; enabled: !win.typing; onActivated: win.passphraseShown ? backend.putAwayPassphrase() : win.act() }
    Shortcut { sequence: "E"; context: Qt.ApplicationShortcut; enabled: !win.typing; onActivated: win.edit() }
    Shortcut { sequences: ["D", "Delete"]; context: Qt.ApplicationShortcut; enabled: !win.typing; onActivated: win.remove(win.cursorId) }
    Shortcut { sequence: "R"; context: Qt.ApplicationShortcut; enabled: !win.typing; onActivated: win.readAgain() }
    Shortcut { sequence: "T"; context: Qt.ApplicationShortcut; enabled: !win.typing; onActivated: { win.cursorId = ""; win.daysVisible = false; backend.goToday() } }
    Shortcut { sequence: "G"; context: Qt.ApplicationShortcut; enabled: !win.typing && !win.passphraseShown; onActivated: win.daysVisible ? win.daysVisible = false : win.openDays() }
    Shortcut { sequence: "S"; context: Qt.ApplicationShortcut; enabled: !win.typing && !win.passphraseShown && !win.daysVisible; onActivated: win.toggleStructure() }
    Shortcut { sequences: [StandardKey.Undo]; context: Qt.ApplicationShortcut; enabled: !win.typing; onActivated: win.restore() }
    Shortcut { sequences: ["Down", "J"]; context: Qt.ApplicationShortcut; enabled: !win.typing; onActivated: win.move(1) }
    Shortcut { sequences: ["Up", "K"]; context: Qt.ApplicationShortcut; enabled: !win.typing; onActivated: win.move(-1) }
    Shortcut { sequences: ["Shift+Down", "Shift+J"]; context: Qt.ApplicationShortcut; enabled: !win.typing; onActivated: win.moveMeasure(1) }
    Shortcut { sequences: ["Shift+Up", "Shift+K"]; context: Qt.ApplicationShortcut; enabled: !win.typing; onActivated: win.moveMeasure(-1) }
    Shortcut { sequences: ["Right", "L"]; context: Qt.ApplicationShortcut; enabled: !win.typing; onActivated: win.shiftDay(1) }
    Shortcut { sequences: ["Left", "H"]; context: Qt.ApplicationShortcut; enabled: !win.typing; onActivated: win.shiftDay(-1) }

    component Hairline: Rectangle {
        Layout.fillWidth: true
        height: 1
        color: theme.line
    }

    // The line between two panes, with a small arrow on it that closes and
    // opens the list on its near side.
    component Handle: Item {
        id: handle
        property bool open: true
        signal toggled()

        Layout.fillHeight: true
        implicitWidth: 16

        Rectangle {
            anchors.horizontalCenter: parent.horizontalCenter
            width: 1
            height: parent.height
            color: theme.line
        }
        Rectangle {
            anchors.horizontalCenter: parent.horizontalCenter
            y: 7
            width: 16
            height: 22
            radius: Math.min(4, theme.radius)
            color: handleHover.hovered ? theme.surface : theme.background
            border.width: 1
            border.color: handleHover.hovered ? theme.dim : theme.line

            Label {
                anchors.centerIn: parent
                // Points the way the list will go; mirrored with the window.
                text: handle.open !== (Qt.application.layoutDirection === Qt.RightToLeft) ? "‹" : "›"
                font.pixelSize: 13
                color: handleHover.hovered ? theme.foreground : theme.dim
            }
        }
        HoverHandler { id: handleHover; cursorShape: Qt.PointingHandCursor }
        TapHandler { onTapped: handle.toggled() }
    }

    // The small cross at the end of a row.
    component Cross: Rectangle {
        id: cross
        property bool shown: false
        signal clicked()

        width: 24
        height: 24
        radius: Math.min(4, theme.radius)
        color: crossHover.hovered ? theme.line : "transparent"
        opacity: shown ? 1 : 0

        Label {
            anchors.centerIn: parent
            text: "×"
            font.pixelSize: 16
            color: crossHover.hovered ? theme.urgent : theme.dim
        }
        HoverHandler { id: crossHover; cursorShape: Qt.PointingHandCursor }
        TapHandler { onTapped: cross.clicked() }
    }

    // A word in a box that does something when clicked.
    component Chip: Rectangle {
        id: button
        property string text
        property bool strong: false
        property bool on: false
        signal clicked()

        implicitWidth: buttonLabel.implicitWidth + 24
        height: 36
        radius: theme.radius
        color: on || buttonHover.hovered ? theme.surface : "transparent"
        border.width: 1
        border.color: strong ? theme.foreground : on ? theme.dim : theme.line

        Label {
            id: buttonLabel
            anchors.centerIn: parent
            text: button.text
            font.pixelSize: 14
            font.bold: button.strong
            color: button.strong || button.on ? theme.foreground : theme.dim
        }
        HoverHandler { id: buttonHover; cursorShape: Qt.PointingHandCursor }
        TapHandler { onTapped: button.clicked() }
    }

    // A line through points that lie between 0 and 1.
    component Line: Canvas {
        id: line
        property var points: []
        property color stroke: theme.dim
        property real thickness: 1.5
        property bool dots: false

        onPointsChanged: requestPaint()
        onStrokeChanged: requestPaint()
        onWidthChanged: requestPaint()
        onHeightChanged: requestPaint()
        onPaint: {
            const context = getContext("2d")
            context.reset()
            if (points.length === 0)
                return
            const pad = thickness + (dots ? 2 : 0)
            const at = function(i) {
                const x = points.length === 1 ? width / 2 : pad + (width - 2 * pad) * i / (points.length - 1)
                return [x, pad + (height - 2 * pad) * (1 - points[i])]
            }
            context.strokeStyle = stroke
            context.fillStyle = stroke
            context.lineWidth = thickness
            context.lineJoin = "round"
            context.beginPath()
            for (let i = 0; i < points.length; i++) {
                const point = at(i)
                if (i === 0)
                    context.moveTo(point[0], point[1])
                else
                    context.lineTo(point[0], point[1])
            }
            context.stroke()
            if (dots || points.length === 1) {
                for (let i = 0; i < points.length; i++) {
                    const point = at(i)
                    context.beginPath()
                    context.arc(point[0], point[1], thickness + 1, 0, 2 * Math.PI)
                    context.fill()
                }
            }
        }
    }

    // Right-to-left languages mirror the window; the Translator sets the
    // application's layout direction.
    Item {
        id: keys
        // Laid out at the window's size divided by the scale, then drawn at
        // the scale: everything grows together and still fills the window.
        width: parent.width / backend.zoom
        height: parent.height / backend.zoom
        scale: backend.zoom
        transformOrigin: Item.TopLeft
        focus: true
        LayoutMirroring.enabled: Qt.application.layoutDirection === Qt.RightToLeft
        LayoutMirroring.childrenInherit: true

        // A picture dropped anywhere on the window is an entry.
        DropArea {
            anchors.fill: parent
            onDropped: (drop) => {
                if (drop.hasUrls && drop.urls.length > 0) {
                    backend.addImageFile(drop.urls[0])
                    drop.accept()
                }
            }
        }

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: 24
            anchors.bottomMargin: 14
            spacing: 14

            // Header: the mark, the name, and the count in capitals.
            RowLayout {
                Layout.fillWidth: true
                spacing: 14

                Mark {
                    size: 34
                    color: theme.foreground
                    opacity: win.measures.length > 0 ? 1 : 0.5
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2
                    Label { text: "Healthbank"; font.pixelSize: 16; font.bold: true }
                    Label {
                        Layout.fillWidth: true
                        text: win.metaText
                        font.pixelSize: 13
                        font.capitalization: Font.AllUppercase
                        font.letterSpacing: 1.5
                        color: theme.dim
                        elide: Text.ElideRight
                    }
                }

                // Who reads the entries: the one place data leaves from.
                Label {
                    text: backend.busy > 0 ? qsTr("Reading…")
                        : backend.readerName !== "" ? qsTr("Read by %1").arg(backend.readerName)
                        : qsTr("Read on this machine only")
                    textFormat: Text.PlainText
                    font.pixelSize: 13
                    font.capitalization: Font.AllUppercase
                    font.letterSpacing: 1.5
                    color: backend.busy > 0 ? theme.foreground : theme.dim
                }
            }

            Hairline {}

            Label {
                visible: backend.problem !== ""
                Layout.fillWidth: true
                text: backend.problem
                textFormat: Text.PlainText
                wrapMode: Text.WordWrap
                font.pixelSize: 13
                color: theme.urgent
            }

            RowLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 8

                // The measures in use, most used first.
                ColumnLayout {
                    visible: backend.measuresShown
                    Layout.preferredWidth: 270
                    Layout.minimumWidth: 270
                    Layout.maximumWidth: 270
                    Layout.fillHeight: true
                    spacing: 10

                    Label {
                        visible: win.measures.length === 0
                        Layout.fillWidth: true
                        text: qsTr("The measures you log appear here, each with its last value.")
                        wrapMode: Text.WordWrap
                        font.pixelSize: 14
                        color: theme.dim
                    }

                    ListView {
                        id: measureList
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        boundsBehavior: Flickable.StopAtBounds
                        // Rows follow the count, so a change to one measure
                        // does not rebuild the list.
                        model: win.measures.length
                        spacing: 2
                        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                        delegate: Rectangle {
                            id: measureRow
                            required property int index
                            readonly property var entry: win.measures[index] || ({})
                            readonly property bool isSelected: entry.key === backend.measure
                            width: measureList.width
                            height: 54
                            radius: theme.radius
                            color: isSelected || measureHover.hovered ? theme.surface : "transparent"
                            border.width: isSelected ? 1 : 0
                            border.color: theme.dim

                            HoverHandler { id: measureHover; cursorShape: Qt.PointingHandCursor }
                            TapHandler {
                                onTapped: { backend.measure = measureRow.isSelected ? "" : measureRow.entry.key; keys.forceActiveFocus() }
                            }

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 12
                                anchors.rightMargin: 12
                                spacing: 10

                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 3
                                    Label {
                                        Layout.fillWidth: true
                                        text: measureRow.entry.name || ""
                                        textFormat: Text.PlainText
                                        font.pixelSize: 14
                                        font.bold: true
                                        elide: Text.ElideRight
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        text: measureRow.entry.due ? qsTr("%1 · not yet today").arg(measureRow.entry.last || "")
                                                                   : (measureRow.entry.last || "")
                                        textFormat: Text.PlainText
                                        font.pixelSize: 13
                                        color: theme.dim
                                        elide: Text.ElideRight
                                    }
                                }
                                Line {
                                    visible: (measureRow.entry.points || []).length > 1
                                    Layout.preferredWidth: 64
                                    Layout.preferredHeight: 22
                                    points: measureRow.entry.points || []
                                    stroke: measureRow.isSelected ? theme.foreground : theme.dim
                                }
                            }
                        }
                    }
                }

                Handle { open: backend.measuresShown; onToggled: backend.measuresShown = !backend.measuresShown }

                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.leftMargin: 8
                    Layout.fillHeight: true
                    spacing: 10

                    // The history of one measure, over the day while open.
                    ColumnLayout {
                        visible: win.historyOpen
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        spacing: 10

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8
                            Label {
                                Layout.fillWidth: true
                                text: backend.history.name || ""
                                textFormat: Text.PlainText
                                font.pixelSize: 20
                                font.bold: true
                                elide: Text.ElideRight
                            }
                            Chip { text: qsTr("Back to the day"); onClicked: backend.measure = "" }
                        }

                        Label {
                            Layout.fillWidth: true
                            visible: !backend.history.isText
                            text: {
                                translator.language
                                const parts = []
                                if (backend.history.last)
                                    parts.push(qsTr("Last %1").arg(backend.history.last))
                                if (backend.history.average7)
                                    parts.push(qsTr("7 days %1").arg(backend.history.average7))
                                if (backend.history.average30)
                                    parts.push(qsTr("30 days %1").arg(backend.history.average30))
                                if (backend.history.low && backend.history.low !== backend.history.high)
                                    parts.push(qsTr("%1 to %2").arg(backend.history.low).arg(backend.history.high))
                                return parts.join(" · ")
                            }
                            textFormat: Text.PlainText
                            font.pixelSize: 13
                            font.capitalization: Font.AllUppercase
                            font.letterSpacing: 1.5
                            color: theme.dim
                            elide: Text.ElideRight
                        }

                        Line {
                            visible: !backend.history.isText && (backend.history.points || []).length > 1
                            Layout.fillWidth: true
                            Layout.preferredHeight: 150
                            points: (backend.history.points || []).map(function(point) { return point.value })
                            stroke: theme.foreground
                            thickness: 2
                            dots: true
                        }

                        Hairline {}

                        ListView {
                            id: historyList
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            clip: true
                            boundsBehavior: Flickable.StopAtBounds
                            // Newest first.
                            model: (backend.history.points || []).length
                            spacing: 2
                            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                            delegate: Item {
                                id: historyRow
                                required property int index
                                readonly property var point: backend.history.points[backend.history.points.length - 1 - index] || ({})
                                width: historyList.width
                                height: 32

                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: 12
                                    anchors.rightMargin: 12
                                    spacing: 12
                                    Label {
                                        Layout.preferredWidth: 90
                                        text: historyRow.point.date ? win.dateLabel(historyRow.point.date) : ""
                                        font.pixelSize: 14
                                        color: theme.dim
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        text: historyRow.point.label || ""
                                        textFormat: Text.PlainText
                                        font.pixelSize: 14
                                        font.bold: true
                                        elide: Text.ElideRight
                                    }
                                }
                            }
                        }
                    }

                    // The day: which one, and a way to the days around it.
                    RowLayout {
                        visible: !win.historyOpen
                        Layout.fillWidth: true
                        spacing: 8

                        Label {
                            Layout.fillWidth: true
                            text: win.dayText
                            font.pixelSize: 20
                            font.bold: true
                            elide: Text.ElideRight
                        }
                        Chip { text: qsTr("Structure"); on: win.structureShown; onClicked: win.toggleStructure() }
                        Chip { text: qsTr("Days"); on: win.daysVisible; onClicked: win.openDays() }
                        Chip { text: "‹"; onClicked: win.shiftDay(-1) }
                        Chip { text: "›"; opacity: backend.today ? 0.4 : 1; onClicked: win.shiftDay(1) }
                        Chip { visible: !backend.today; text: qsTr("Today"); onClicked: { win.cursorId = ""; backend.goToday() } }
                    }

                    Hairline { visible: !win.historyOpen }

                    Label {
                        visible: !win.historyOpen && win.rows.length === 0 && !win.structureShown
                        Layout.fillWidth: true
                        text: backend.today ? qsTr("Nothing logged today. Write below what you measured, in your own words: weight 82.4, bp 118/76, slept 7 h. Or paste a screenshot.")
                                            : qsTr("Nothing was logged on this day.")
                        wrapMode: Text.WordWrap
                        font.pixelSize: 14
                        color: theme.dim
                    }

                    // The day as it is stored: its totals, then every
                    // entry with the readings made from it. Only to look at.
                    ListView {
                        id: structureList
                        visible: !win.historyOpen && win.structureShown
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        boundsBehavior: Flickable.StopAtBounds
                        model: backend.structure.length
                        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                        delegate: Item {
                            id: structureRow
                            required property int index
                            readonly property var info: backend.structure[index] || ({})
                            readonly property int depth: info.indent || 0
                            width: structureList.width
                            // An entry stands a little apart from the one before.
                            height: info.head && depth === 1 ? 40 : 28

                            // One line down for every level the row is under.
                            Repeater {
                                model: structureRow.depth
                                Rectangle {
                                    required property int index
                                    x: 18 + index * 22
                                    width: 1
                                    height: structureRow.height
                                    color: theme.line
                                }
                            }
                            Rectangle {
                                visible: structureRow.depth > 0
                                x: 18 + (structureRow.depth - 1) * 22
                                y: structureRow.height - 14
                                width: 12
                                height: 1
                                color: theme.line
                            }

                            RowLayout {
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.bottom: parent.bottom
                                anchors.leftMargin: 12 + structureRow.depth * 22 + (structureRow.depth > 0 ? 12 : 0)
                                anchors.rightMargin: 12
                                height: 28
                                spacing: 12

                                Label {
                                    Layout.preferredWidth: Math.max(60, 190 - structureRow.depth * 22)
                                    text: structureRow.info.label || ""
                                    textFormat: Text.PlainText
                                    font.pixelSize: 13
                                    font.bold: structureRow.info.head === true
                                    color: structureRow.info.head ? theme.foreground : theme.dim
                                    elide: Text.ElideRight
                                }
                                Label {
                                    Layout.fillWidth: true
                                    text: structureRow.info.value || ""
                                    textFormat: Text.PlainText
                                    font.pixelSize: 14
                                    font.bold: !structureRow.info.head
                                    color: structureRow.info.head && structureRow.depth === 1 ? theme.dim : theme.foreground
                                    elide: Text.ElideRight
                                }
                                Label {
                                    Layout.maximumWidth: structureRow.width * 0.55
                                    text: structureRow.info.note || ""
                                    textFormat: Text.PlainText
                                    horizontalAlignment: Text.AlignRight
                                    font.pixelSize: 12
                                    color: theme.dim
                                    elide: Text.ElideRight
                                }
                            }
                        }
                    }

                    ListView {
                        id: dayList
                        visible: !win.historyOpen && !win.structureShown
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        boundsBehavior: Flickable.StopAtBounds
                        model: win.rows.length
                        spacing: 2
                        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                        delegate: Rectangle {
                            id: dayRow
                            required property int index
                            readonly property var entry: win.rows[index] || ({ row: "", data: {} })
                            readonly property var info: entry.data || ({})
                            readonly property bool isEntry: entry.row === "entry"
                            readonly property bool isSelected: entry.id === win.cursorId
                            readonly property bool isEdited: !isEntry && entry.id === win.editingId
                            width: dayList.width
                            height: 36
                            radius: theme.radius
                            color: isSelected || dayHover.hovered ? theme.surface : "transparent"
                            border.width: isSelected ? 1 : 0
                            border.color: theme.dim

                            HoverHandler { id: dayHover }
                            TapHandler {
                                onTapped: { win.cursorId = dayRow.entry.id; keys.forceActiveFocus() }
                                onDoubleTapped: { win.cursorId = dayRow.entry.id; win.act() }
                            }

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 12
                                anchors.rightMargin: 6
                                spacing: 12

                                // An entry: when, and what was given.
                                Label {
                                    visible: dayRow.isEntry
                                    Layout.preferredWidth: 48
                                    text: win.timeLabel(dayRow.info.time)
                                    font.pixelSize: 13
                                    color: theme.dim
                                }
                                Label {
                                    visible: dayRow.isEntry
                                    Layout.fillWidth: true
                                    text: dayRow.info.kind === "image" ? qsTr("Picture") : (dayRow.info.text || "")
                                    textFormat: Text.PlainText
                                    font.pixelSize: 14
                                    color: theme.dim
                                    elide: Text.ElideRight
                                }
                                Label {
                                    visible: dayRow.isEntry && dayRow.info.state !== "read"
                                    text: dayRow.isEntry ? win.stateText(dayRow.info) : ""
                                    font.pixelSize: 13
                                    color: dayRow.info.state === "reading" ? theme.dim : theme.urgent
                                }

                                // A reading: the measure, then its value.
                                Item { visible: !dayRow.isEntry; Layout.preferredWidth: 48 }
                                Label {
                                    visible: !dayRow.isEntry
                                    Layout.preferredWidth: 200
                                    text: dayRow.info.name || ""
                                    textFormat: Text.PlainText
                                    font.pixelSize: 14
                                    elide: Text.ElideRight
                                }
                                Label {
                                    visible: !dayRow.isEntry && !dayRow.isEdited
                                    Layout.fillWidth: true
                                    text: dayRow.info.value || ""
                                    textFormat: Text.PlainText
                                    font.pixelSize: 14
                                    font.bold: true
                                    elide: Text.ElideRight
                                }
                                Item { visible: dayRow.isEdited; Layout.fillWidth: true }
                                Label {
                                    visible: !dayRow.isEntry && dayRow.info.held === true && !dayRow.isEdited
                                    text: qsTr("Is this right? Enter confirms, E changes")
                                    font.pixelSize: 13
                                    color: theme.urgent
                                }
                                Cross {
                                    shown: dayRow.isSelected || dayHover.hovered
                                    onClicked: win.remove(dayRow.entry.id)
                                }
                            }
                        }
                    }

                    // The value of a reading, typed over. One field for the
                    // list, shown under it while a reading is edited.
                    Rectangle {
                        visible: win.editingId !== "" && !win.historyOpen
                        Layout.fillWidth: true
                        height: 36
                        radius: theme.radius
                        color: theme.surface
                        border.width: 1
                        border.color: theme.dim

                        TextInput {
                            id: editInput
                            anchors.fill: parent
                            anchors.leftMargin: 10
                            anchors.rightMargin: 10
                            verticalAlignment: TextInput.AlignVCenter
                            color: theme.foreground
                            font.pixelSize: 14
                            clip: true
                            selectByMouse: true
                            maximumLength: 200
                            selectionColor: theme.accent
                            selectedTextColor: theme.accentForeground
                            onAccepted: win.submitEdit()
                            Keys.onEscapePressed: win.leaveEdit()
                        }
                    }

                    // No reader yet: the one question about data leaving.
                    RowLayout {
                        visible: backend.readerOffer !== "" && !win.historyOpen
                        Layout.fillWidth: true
                        spacing: 8

                        Label {
                            Layout.fillWidth: true
                            text: qsTr("Plain lines such as “weight 82.4” are read on this machine. Free speech and screenshots need a model: %1 can read them, and will then see those entries.").arg(backend.readerOffer)
                            textFormat: Text.PlainText
                            wrapMode: Text.WordWrap
                            font.pixelSize: 13
                            color: theme.dim
                        }
                        Chip { text: qsTr("Use %1").arg(backend.readerOffer); strong: true; onClicked: backend.acceptReader() }
                        Chip { text: qsTr("Not now"); onClicked: backend.declineReader() }
                    }

                    // The line everything is entered on.
                    RowLayout {
                        visible: !win.historyOpen
                        Layout.fillWidth: true
                        spacing: 8

                        Rectangle {
                            Layout.fillWidth: true
                            height: 36
                            radius: theme.radius
                            color: entryInput.activeFocus ? theme.surface : "transparent"
                            border.width: 1
                            border.color: entryInput.activeFocus ? theme.dim : theme.line

                            TextInput {
                                id: entryInput
                                anchors.fill: parent
                                anchors.leftMargin: 10
                                anchors.rightMargin: 10
                                verticalAlignment: TextInput.AlignVCenter
                                color: theme.foreground
                                font.pixelSize: 14
                                clip: true
                                selectByMouse: true
                                maximumLength: 4000
                                selectionColor: theme.accent
                                selectedTextColor: theme.accentForeground
                                onAccepted: win.send()
                                Keys.onEscapePressed: keys.forceActiveFocus()
                                // A picture on the clipboard is an entry;
                                // text is pasted into the line as usual.
                                Keys.onPressed: (event) => {
                                    if (event.matches(StandardKey.Paste) && backend.pasteImage())
                                        event.accepted = true
                                }
                            }
                            Label {
                                anchors.fill: entryInput
                                verticalAlignment: Text.AlignVCenter
                                visible: entryInput.text === ""
                                text: backend.recording ? qsTr("Listening…")
                                    : backend.today ? qsTr("What did you measure? Type, dictate, or paste a screenshot")
                                                    : qsTr("Add to this day")
                                font.pixelSize: 14
                                color: theme.dim
                                elide: Text.ElideRight
                            }
                        }

                        Chip {
                            visible: backend.micAvailable
                            text: backend.recording ? qsTr("Stop") : qsTr("Speak")
                            on: backend.recording
                            onClicked: { entryInput.forceActiveFocus(); win.usedMic = true; backend.toggleMic() }
                        }
                        Chip { text: qsTr("Add"); strong: true; onClicked: win.send() }
                    }
                }
            }

            Hairline {}

            RowLayout {
                Layout.fillWidth: true

                Label {
                    Layout.fillWidth: true
                    text: win.justDeleted && backend.canRestore ? qsTr("Deleted. Ctrl + Z puts it back.")
                        : backend.due.length > 0 && backend.today ? qsTr("Not yet today: %1").arg(backend.due.join(", "))
                        : ""
                    textFormat: Text.PlainText
                    font.pixelSize: 13
                    color: theme.dim
                    elide: Text.ElideRight
                }
                Label {
                    text: qsTr("? for the keys")
                    font.pixelSize: 13
                    color: theme.dim
                }
            }
        }

        // The days that hold anything, to go to one.
        Rectangle {
            visible: win.daysVisible
            anchors.fill: parent
            color: Qt.rgba(theme.background.r, theme.background.g, theme.background.b, 0.92)

            TapHandler { onTapped: win.daysVisible = false }

            Rectangle {
                anchors.centerIn: parent
                width: Math.min(parent.width - 48, 520)
                height: Math.min(parent.height - 48, 84 + Math.max(1, backend.days.length) * 38)
                radius: theme.radius
                color: theme.background
                border.width: 1
                border.color: theme.dim

                // A click inside is not a click on the shade around it.
                TapHandler {}

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 20
                    spacing: 10

                    Label { text: qsTr("Days"); font.pixelSize: 15; font.bold: true }
                    Label {
                        visible: backend.days.length === 0
                        text: qsTr("Nothing logged yet")
                        font.pixelSize: 14
                        color: theme.dim
                    }
                    ListView {
                        id: daysList
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        boundsBehavior: Flickable.StopAtBounds
                        model: backend.days.length
                        spacing: 2
                        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                        delegate: Rectangle {
                            id: daysRow
                            required property int index
                            readonly property var info: backend.days[index] || ({})
                            readonly property bool isSelected: index === win.daysCursor
                            width: daysList.width
                            height: 36
                            radius: theme.radius
                            color: isSelected || daysHover.hovered ? theme.surface : "transparent"
                            border.width: isSelected ? 1 : 0
                            border.color: theme.dim

                            HoverHandler { id: daysHover; cursorShape: Qt.PointingHandCursor }
                            TapHandler { onTapped: win.pickDay(daysRow.index) }

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 12
                                anchors.rightMargin: 12
                                spacing: 12
                                Label {
                                    Layout.fillWidth: true
                                    text: daysRow.info.noon ? new Date(daysRow.info.noon).toLocaleDateString(Qt.locale(), "ddd, d MMMM yyyy") : ""
                                    font.pixelSize: 14
                                    font.bold: daysRow.info.open === true
                                    elide: Text.ElideRight
                                }
                                Label {
                                    text: qsTr("%1 · %2").arg(win.entriesText(daysRow.info.entries || 0)).arg(qsTr("%n readings", "", daysRow.info.readings || 0))
                                    font.pixelSize: 13
                                    color: theme.dim
                                }
                            }
                        }
                    }
                }
            }
        }

        // Every key, shown over the window.
        Rectangle {
            visible: win.helpVisible
            anchors.fill: parent
            color: Qt.rgba(theme.background.r, theme.background.g, theme.background.b, 0.92)

            TapHandler { onTapped: win.helpVisible = false }

            Rectangle {
                anchors.centerIn: parent
                width: Math.min(parent.width - 48, 560)
                height: helpColumn.implicitHeight + 40
                radius: theme.radius
                color: theme.background
                border.width: 1
                border.color: theme.dim

                Column {
                    id: helpColumn
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: 20
                    spacing: 8

                    Label { text: qsTr("Keys"); font.pixelSize: 15; font.bold: true }

                    Repeater {
                        model: [
                            ["Tab", qsTr("Go to the line and type")],
                            ["Enter", qsTr("Add what is on the line")],
                            ["Ctrl + V", qsTr("Paste a screenshot as an entry")],
                            ["Esc", qsTr("Leave the line; close the history")],
                            ["↑ ↓", qsTr("Move through the day")],
                            ["← →", qsTr("The day before, the day after")],
                            ["T", qsTr("Today")],
                            ["G", qsTr("Choose a day from the days with data")],
                            ["S", qsTr("Show the day as it is stored, or as the list")],
                            ["Enter", qsTr("Confirm a held reading, or change it")],
                            ["E", qsTr("Change the value of a reading")],
                            ["D", qsTr("Delete a reading, or an entry with its readings")],
                            ["R", qsTr("Read the entry again")],
                            ["Ctrl + Z", qsTr("Put the last deleted back")],
                            ["Shift + ↑ ↓", qsTr("Open the history of a measure")],
                            ["Ctrl + 1", qsTr("Hide or show the measures")],
                            ["Ctrl + + −", qsTr("Larger or smaller")],
                            ["Ctrl + 0", qsTr("Normal size")],
                            ["?", qsTr("Show or hide this list")],
                            ["Q", qsTr("Quit")]
                        ]
                        Row {
                            required property var modelData
                            spacing: 12
                            Label { width: 120; text: modelData[0]; font.pixelSize: 14; font.bold: true }
                            Label { text: modelData[1]; font.pixelSize: 14; color: theme.dim }
                        }
                    }
                }
            }
        }

        // The recovery passphrase of a new database, shown this once.
        Rectangle {
            visible: win.passphraseShown
            anchors.fill: parent
            color: Qt.rgba(theme.background.r, theme.background.g, theme.background.b, 0.96)

            // Clicks stay here until the passphrase is put away.
            TapHandler {}

            Rectangle {
                anchors.centerIn: parent
                width: Math.min(parent.width - 48, 600)
                height: passColumn.implicitHeight + 40
                radius: theme.radius
                color: theme.background
                border.width: 1
                border.color: theme.dim

                ColumnLayout {
                    id: passColumn
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: 20
                    spacing: 14

                    Label { text: qsTr("Write down the recovery passphrase"); font.pixelSize: 15; font.bold: true }
                    Label {
                        Layout.fillWidth: true
                        text: qsTr("Your health database was made and encrypted. Its key is in your keyring, so it opens by itself here. This passphrase opens it anywhere else, and after the keyring is lost. It is shown only now and is stored nowhere.")
                        wrapMode: Text.WordWrap
                        font.pixelSize: 14
                        color: theme.dim
                    }
                    TextEdit {
                        Layout.fillWidth: true
                        text: backend.passphrase
                        textFormat: TextEdit.PlainText
                        readOnly: true
                        selectByMouse: true
                        horizontalAlignment: TextEdit.AlignHCenter
                        color: theme.foreground
                        font.pixelSize: 20
                        font.bold: true
                        font.letterSpacing: 1.5
                        selectionColor: theme.accent
                        selectedTextColor: theme.accentForeground
                    }
                    Label {
                        Layout.fillWidth: true
                        text: qsTr("Without it, a lost keyring means lost data.")
                        wrapMode: Text.WordWrap
                        font.pixelSize: 14
                        color: theme.urgent
                    }
                    Chip {
                        Layout.alignment: Qt.AlignRight
                        text: qsTr("I wrote it down")
                        strong: true
                        onClicked: { backend.putAwayPassphrase(); entryInput.forceActiveFocus() }
                    }
                }
            }
        }
    }
}
