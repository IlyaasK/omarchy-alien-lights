import QtQuick
import Quickshell
import Quickshell.Io
import qs.Commons
import qs.Commons as Commons
import qs.Ui

// Alienware chassis lighting for the bar. The helper owns USB, validation and
// the persisted state; this widget renders one status and sends one command.
BarWidget {
  id: root
  moduleName: "ilyaas.alien-lights"

  readonly property string helper: Quickshell.env("HOME") + "/.local/bin/alien-lights-ctl"

  // Last state reported by the helper: -1 unknown, 0 off, 1..100 brightness.
  property int brightness: -1
  property bool present: true
  property bool busy: false
  property bool popupOpen: false
  property string lastError: ""
  property bool runningWrite: false
  property bool errorFromWrite: false

  readonly property string stateText: {
    if (!present)
      return strings.t("state.missing")
    if (brightness < 0)
      return strings.t("state.unknown")
    if (brightness === 0)
      return strings.t("state.off")
    return strings.t("state.level").arg(Commons.I18n.formatNumber(brightness))
  }

  readonly property string tooltipText: lastError !== "" ? strings.t("tooltip.error") : stateText

  Commons.Translations { id: strings; directory: Qt.resolvedUrl("i18n") }

  function close() {
    popupOpen = false
    errorFromWrite = false
  }

  function refresh() {
    if (busy || helperProc.running)
      return
    runningWrite = false
    helperProc.processStarted = false
    helperProc.command = [helper, "--json", "status"]
    helperProc.running = true
  }

  function run(command, value) {
    if (busy || helperProc.running)
      return
    busy = true
    runningWrite = true
    errorFromWrite = false
    lastError = ""
    helperProc.processStarted = false
    helperProc.command = value === undefined
      ? [helper, "--json", command]
      : [helper, "--json", command, String(value)]
    helperProc.running = true
  }

  // Validate the helper's JSON object before any field reaches a binding.
  function applyOutput(raw) {
    const text = String(raw || "").trim()
    if (text === "") {
      lastError = strings.t("error.empty")
      return
    }
    let data
    try {
      data = JSON.parse(text)
    } catch (error) {
      lastError = strings.t("error.parse")
      return
    }
    if (!data || typeof data !== "object" || Array.isArray(data) ||
        typeof data.ok !== "boolean" || typeof data.present !== "boolean" ||
        typeof data.brightness !== "number" || !isFinite(data.brightness) ||
        data.brightness < -1 || data.brightness > 100 ||
        data.brightness !== Math.round(data.brightness)) {
      lastError = strings.t("error.parse")
      return
    }

    present = data.present
    brightness = data.brightness
    if (data.ok) {
      if (runningWrite || !errorFromWrite) {
        lastError = ""
        errorFromWrite = false
      }
    } else {
      errorFromWrite = runningWrite
      lastError = (typeof data.error === "string" && data.error.length > 0)
        ? data.error.slice(0, 180)
        : strings.t("error.command")
    }
  }

  implicitWidth: button.implicitWidth
  implicitHeight: button.implicitHeight

  Component.onCompleted: refresh()

  Process {
    id: helperProc
    property bool processStarted: false
    stdout: StdioCollector {
      waitForEnd: true
      onStreamFinished: root.applyOutput(text)
    }
    onStarted: processStarted = true
    onRunningChanged: {
      if (!running && !processStarted) {
        root.busy = false
        root.lastError = strings.t("error.empty")
      }
    }
    onExited: function(exitCode) {
      root.busy = false
      if (exitCode !== 0 && root.lastError === "")
        root.lastError = strings.t("error.command")
    }
  }

  WidgetButton {
    id: button
    anchors.fill: parent
    bar: root.bar
    text: root.brightness === 0 ? "\u{F0E4F}" : "\u{F06E8}"
    dimmed: root.busy || !root.present
    active: root.lastError !== ""
    tooltipText: root.tooltipText
    onPressed: function(mouseButton) {
      if (mouseButton === Qt.RightButton) {
        root.popupOpen = !root.popupOpen
        if (root.popupOpen)
          root.refresh()
        else
          root.errorFromWrite = false
      } else if (mouseButton === Qt.LeftButton) {
        root.run("toggle")
      }
    }
  }

  PopupCard {
    id: popup
    anchorItem: root
    bar: root.bar
    owner: root
    open: root.popupOpen
    contentWidth: popup.fittedContentWidth(Style.space(300))
    contentHeight: popup.fittedContentHeight(content.implicitHeight)

    Column {
      id: content
      width: parent.width
      spacing: Style.space(8)

      Text {
        textFormat: Text.PlainText
        text: strings.t("panel.title")
        color: Commons.Color.popups.text
        font.family: Style.font.family
        font.pixelSize: Style.font.subtitle
        font.bold: true
      }

      Text {
        textFormat: Text.PlainText
        text: root.stateText
        color: Commons.Color.popups.text
        font.family: Style.font.family
        font.pixelSize: Style.font.body
      }

      Row {
        spacing: Style.space(4)

        Repeater {
          model: [0, 10, 25, 50, 100]

          Button {
            required property int modelData
            text: modelData === 0 ? strings.t("panel.off") : modelData + "%"
            horizontalPadding: Style.space(6)
            bordered: true
            enabled: !root.busy
            selected: root.present && root.brightness === modelData
            onClicked: root.run("dim", modelData)
          }
        }
      }

      Text {
        textFormat: Text.PlainText
        visible: root.lastError !== ""
        width: content.width
        wrapMode: Text.WordWrap
        text: root.lastError
        color: Commons.Color.urgent
        font.family: Style.font.family
        font.pixelSize: Style.font.bodySmall
      }

      Text {
        textFormat: Text.PlainText
        width: content.width
        wrapMode: Text.WordWrap
        text: strings.t("panel.hint")
        color: Commons.Color.popups.text
        opacity: 0.7
        font.family: Style.font.family
        font.pixelSize: Style.font.bodySmall
      }
    }
  }
}
