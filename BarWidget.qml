import QtQuick
import Quickshell
import Quickshell.Io
import qs.Commons
import qs.Commons as Commons
import qs.Ui

// Alienware chassis lighting for the bar.
//
// The helper (`alien-lights-ctl`) owns the explicit state machine and the
// persisted cache; this widget only renders the state it reports and sends
// one validated command per click. It never builds a shell string.
BarWidget {
  id: root
  moduleName: "ilyaas.alien-lights"

  readonly property string helper: Quickshell.env("HOME") + "/.local/bin/alien-lights-ctl"

  // Mirrors the helper's persisted state.
  property string mode: "unknown"
  property int brightness: -1
  property int zones: 0
  property bool present: true
  property bool busy: false
  property bool popupOpen: false
  property string lastError: ""

  readonly property bool lightsOff: mode === "off"
  readonly property string glyph: lightsOff ? "\u{F0E4F}" : "\u{F06E8}"

  readonly property string tooltipText: {
    if (!present)
      return strings.t("tooltip.missing")
    if (mode === "unknown")
      return strings.t("tooltip.unknown")
    if (mode === "off")
      return strings.t("tooltip.off")
    return strings.t("tooltip.level").arg(Commons.I18n.formatNumber(brightness))
  }

  readonly property string statusText: {
    if (!present)
      return strings.t("status.missing")
    if (mode === "unknown")
      return strings.t("status.unknown")
    if (mode === "off")
      return strings.t("status.off")
    return strings.t("status.level").arg(Commons.I18n.formatNumber(brightness))
  }

  Commons.Translations { id: strings; directory: Qt.resolvedUrl("i18n") }

  function close() { popupOpen = false }

  function refresh() {
    if (busy || statusProc.running)
      return
    statusProc.running = true
  }

  function run(command, value) {
    if (busy)
      return
    busy = true
    lastError = ""
    if (value === undefined)
      cmdProc.command = [helper, command]
    else
      cmdProc.command = [helper, command, String(value)]
    cmdProc.running = true
  }

  // Output is a single JSON object from our own helper. Validate every
  // field before it reaches a binding or a Text element.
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
    if (!data || typeof data !== "object") {
      lastError = strings.t("error.parse")
      return
    }
    if (data.ok !== true) {
      lastError = (typeof data.error === "string" && data.error.length > 0)
        ? data.error.slice(0, 180)
        : strings.t("error.command")
      return
    }

    lastError = ""
    if (typeof data.mode === "string")
      mode = data.mode
    if (typeof data.brightness === "number" && isFinite(data.brightness))
      brightness = Math.round(data.brightness)
    if (typeof data.present === "boolean")
      present = data.present
    if (typeof data.zones === "number" && isFinite(data.zones))
      zones = Math.round(data.zones)
  }

  implicitWidth: button.implicitWidth
  implicitHeight: button.implicitHeight

  Component.onCompleted: refresh()

  Process {
    id: statusProc
    command: [root.helper, "status", "--json"]
    stdout: StdioCollector {
      waitForEnd: true
      onStreamFinished: root.applyOutput(text)
    }
    onExited: function(exitCode) {
      if (exitCode !== 0 && root.lastError === "")
        root.lastError = strings.t("error.command")
    }
  }

  Process {
    id: cmdProc
    stdout: StdioCollector {
      waitForEnd: true
      onStreamFinished: root.applyOutput(text)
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
    text: root.glyph
    opacity: root.busy ? 0.55 : 1
    tooltipText: root.tooltipText
    onPressed: function(mouseButton) {
      if (mouseButton === Qt.RightButton)
        root.popupOpen = !root.popupOpen
      else if (mouseButton === Qt.LeftButton)
        root.run("toggle")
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
        text: root.statusText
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
            text: modelData === 0 ? strings.t("panel.off") : (modelData === 100 ? strings.t("panel.full") : strings.t("panel.level").arg(Commons.I18n.formatNumber(modelData)))
            horizontalPadding: Style.space(6)
            bordered: true
            selected: root.mode !== "unknown" && root.brightness === modelData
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
