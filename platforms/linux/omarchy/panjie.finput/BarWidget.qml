import QtQuick
import Quickshell.Io
import qs.Ui
import qs.Commons
import qs.Commons as Commons

BarWidget {
  id: root
  moduleName: "panjie.finput"
  implicitWidth: button.implicitWidth
  implicitHeight: button.implicitHeight

  property bool popupOpen: false
  property bool openingMenu: false
  property string pending: ""
  property string settled: ""
  property bool failed: false
  // The popup itself may temporarily appear as a keyboard-us input context.
  readonly property string liveMethod: InputMethodState.state.current || ""
  property string beforeOpen: ""
  property int switchSeq: 0
  property int activeSeq: 0
  property int verifySeq: 0
  property int probeSeq: 0
  property int attempts: 0

  readonly property string current: popupOpen ? beforeOpen : (pending || settled || liveMethod)

  onLiveMethodChanged: {
    // Clear the post-switch hold as soon as InputMethodState catches up.
    if (settled !== "" && liveMethod === settled) {
      settled = ""
      settledHold.stop()
    }
  }

  readonly property var modes: [
    { key: "finput", symbol: "中", title: "中文", code: "ZH" },
    { key: "finput-ja", symbol: "あ", title: "日本語", code: "JA" },
    { key: "finput-en", symbol: "EN", title: "English", code: "EN" }
  ]

  function mark(key) {
    for (const item of modes) if (item.key === key) return item.symbol
    if (key === "pinyin") return "拼"
    if (key === "mozc") return "も"
    if (key === "keyboard-us") return "US"
    if (key && key.startsWith("keyboard-")) return key.slice(9).toUpperCase()
    return "F"
  }

  function cancelSwitch() {
    switchSeq++
    deferSwitch.stop()
    checkTimer.stop()
    stallTimer.stop()
    pending = ""
    attempts = 0
    if (activate.running) activate.running = false
    if (verify.running) verify.running = false
  }

  function showMenu(snapshot) {
    openingMenu = false
    probeTimeout.stop()
    beforeOpen = snapshot || pending || settled || liveMethod
    popupOpen = true
  }

  function requestOpenMenu() {
    failed = false
    if (openingMenu) return
    cancelSwitch()
    openingMenu = true
    probeSeq = ++switchSeq
    if (probe.running) probe.running = false
    probeTimeout.restart()
    probe.running = true
  }

  function close() {
    openingMenu = false
    probeTimeout.stop()
    if (probe.running) probe.running = false
    popupOpen = false
  }

  function choose(key) {
    if (!modes.some(item => item.key === key)) return
    cancelSwitch()
    failed = false
    settled = ""
    settledHold.stop()
    openingMenu = false
    probeTimeout.stop()
    if (probe.running) probe.running = false
    popupOpen = false
    pending = key
    attempts = 0
    deferSwitch.interval = Math.max(80, Style.duration(120) + 40)
    deferSwitch.restart()
  }

  function openSettings() {
    cancelSwitch()
    failed = false
    close()
    if (root.bar) {
      root.bar.run("if [ -x \"$HOME/.local/bin/finput-settings\" ]; then exec \"$HOME/.local/bin/finput-settings\"; else exec finput-settings; fi")
    }
  }

  function runAttempt() {
    if (!pending || popupOpen) return
    attempts++
    activeSeq = switchSeq
    if (activate.running) activate.running = false
    activate.command = ["fcitx5-remote", "-s", pending]
    stallTimer.restart()
    activate.running = true
  }

  Component.onDestruction: {
    cancelSwitch()
    probeTimeout.stop()
    settledHold.stop()
    if (probe.running) probe.running = false
  }

  Translations { id: strings; directory: Qt.resolvedUrl("i18n") }

  // Read live Fcitx5 IM before PopupCard's HyprlandFocusGrab steals focus.
  Timer {
    id: probeTimeout
    interval: 60
    onTriggered: {
      if (!root.openingMenu) return
      root.probeSeq = ++root.switchSeq
      if (probe.running) probe.running = false
      root.showMenu(root.settled || root.liveMethod)
    }
  }
  Process {
    id: probe
    command: ["fcitx5-remote", "-n"]
    stdout: StdioCollector {
      waitForEnd: true
      onStreamFinished: {
        if (!root.openingMenu || root.probeSeq !== root.switchSeq) return
        const measured = String(text || "").trim()
        root.showMenu(measured || root.settled || root.liveMethod)
      }
    }
  }

  // Wait for the popup's focus grab to end before changing the focused client.
  Timer {
    id: deferSwitch
    interval: 160
    onTriggered: root.runAttempt()
  }
  Process {
    id: activate
    onExited: {
      if (root.activeSeq !== root.switchSeq || !root.pending) return
      checkTimer.restart()
    }
  }
  Timer {
    id: checkTimer
    interval: 80
    onTriggered: {
      if (!root.pending || root.popupOpen) return
      root.verifySeq = root.switchSeq
      if (verify.running) verify.running = false
      stallTimer.restart()
      verify.running = true
    }
  }
  Process {
    id: verify
    command: ["fcitx5-remote", "-n"]
    stdout: StdioCollector {
      waitForEnd: true
      onStreamFinished: {
        if (root.verifySeq !== root.switchSeq || !root.pending) return
        stallTimer.stop()
        const actual = String(text || "").trim()
        if (actual === root.pending) {
          root.settled = root.pending
          root.pending = ""
          root.failed = false
          settledHold.restart()
          return
        }
        if (root.attempts < 3) {
          deferSwitch.interval = 100
          deferSwitch.restart()
          return
        }
        root.pending = ""
        root.failed = true
        root.showMenu(actual || root.liveMethod)
      }
    }
  }
  Timer {
    id: settledHold
    interval: 650
    onTriggered: root.settled = ""
  }
  Timer {
    id: stallTimer
    interval: 1500
    onTriggered: {
      if (!root.pending) return
      root.cancelSwitch()
      root.failed = true
      root.showMenu(root.liveMethod)
    }
  }

  WidgetButton {
    id: button
    anchors.fill: parent
    bar: root.bar
    text: root.mark(root.current) + (root.vertical ? "" : " ")
    horizontalMargin: 6
    tooltipText: strings.t("tooltip")
    onPressed: mouseButton => {
      if (mouseButton === Qt.RightButton) {
        root.cancelSwitch()
        root.settled = ""
        settledHold.stop()
        root.failed = false
        root.close()
        InputMethodState.cycle()
      } else if (root.popupOpen || root.openingMenu) {
        root.close()
      } else {
        root.requestOpenMenu()
      }
    }
  }

  PopupCard {
    id: popup
    anchorItem: root
    bar: root.bar
    owner: root
    open: root.popupOpen
    contentWidth: popup.fittedContentWidth(Style.space(214))
    contentHeight: popup.fittedContentHeight(column.implicitHeight)
    Column {
      id: column
      width: parent.width
      spacing: Style.space(4)
      Text {
        leftPadding: Style.space(8)
        bottomPadding: Style.space(5)
        text: "Finput"
        textFormat: Text.PlainText
        color: Commons.Color.popups.text
        font.family: Style.font.family
        font.pixelSize: Style.font.subtitle
        font.bold: true
      }
      Repeater {
        model: root.modes
        delegate: Rectangle {
          id: row
          required property var modelData
          readonly property bool selected: root.current === modelData.key
          width: column.width
          height: Style.space(38)
          radius: Style.cornerRadius
          color: Qt.alpha(Commons.Color.accent, mouse.containsMouse ? 0.22 : selected ? 0.13 : 0)
          Text {
            anchors.left: parent.left
            anchors.leftMargin: Style.space(8)
            width: Style.space(28)
            horizontalAlignment: Text.AlignHCenter
            anchors.verticalCenter: parent.verticalCenter
            textFormat: Text.PlainText
            text: row.modelData.symbol
            font.family: Style.font.family
            font.pixelSize: Style.font.subtitle
            font.bold: true
            color: Commons.Color.accent
          }
          Text {
            anchors.left: parent.left
            anchors.leftMargin: Style.space(48)
            anchors.verticalCenter: parent.verticalCenter
            textFormat: Text.PlainText
            text: row.modelData.title
            font.family: Style.font.family
            font.pixelSize: Style.font.body
            color: Commons.Color.popups.text
          }
          Text {
            anchors.right: parent.right
            anchors.rightMargin: Style.space(10)
            anchors.verticalCenter: parent.verticalCenter
            textFormat: Text.PlainText
            text: row.selected ? "" : row.modelData.code
            font.family: Style.font.family
            font.pixelSize: row.selected ? Style.font.body : Style.font.caption
            color: row.selected ? Commons.Color.accent : Commons.Color.popups.text
            opacity: row.selected ? 1 : 0.58
          }
          MouseArea {
            id: mouse
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: root.choose(row.modelData.key)
          }
        }
      }
      Rectangle {
        width: parent.width
        height: 1
        color: Qt.alpha(Commons.Color.popups.text, 0.14)
      }
      Rectangle {
        width: column.width
        height: Style.space(34)
        radius: Style.cornerRadius
        color: Qt.alpha(Commons.Color.accent, settingsMouse.containsMouse ? 0.18 : 0)
        Text {
          anchors.left: parent.left
          anchors.leftMargin: Style.space(8)
          width: Style.space(28)
          horizontalAlignment: Text.AlignHCenter
          anchors.verticalCenter: parent.verticalCenter
          textFormat: Text.PlainText
          text: ""
          font.family: Style.font.family
          font.pixelSize: Style.font.body
          color: Commons.Color.popups.text
          opacity: 0.78
        }
        Text {
          anchors.left: parent.left
          anchors.leftMargin: Style.space(48)
          anchors.verticalCenter: parent.verticalCenter
          textFormat: Text.PlainText
          text: strings.t("settings")
          font.family: Style.font.family
          font.pixelSize: Style.font.body
          color: Commons.Color.popups.text
        }
        MouseArea {
          id: settingsMouse
          anchors.fill: parent
          hoverEnabled: true
          cursorShape: Qt.PointingHandCursor
          onClicked: root.openSettings()
        }
      }
      Text {
        width: parent.width
        visible: root.failed
        wrapMode: Text.Wrap
        textFormat: Text.PlainText
        text: strings.t("failed")
        color: Commons.Color.urgent
        font.pixelSize: Style.font.bodySmall
        font.family: Style.font.family
      }
    }
  }
}
