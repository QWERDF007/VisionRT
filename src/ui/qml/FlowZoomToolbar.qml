import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import quickui
import VisionRT.Ui 1.0

Rectangle {
    id: root
    objectName: "flowZoomToolbar"
    property real zoom: 1.0
    property real minZoom: 0.15
    property real maxZoom: 3.0

    signal zoomToRequested(real targetZoom)
    signal zoomStepRequested(real factor)
    signal fitRequested

    implicitWidth: toolbarRow.implicitWidth + 12
    implicitHeight: VisionRTSize.BarSize
    radius: 4
    color: QuiColor.Primary
    border.color: QuiColor.Border
    border.width: 1

    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.AllButtons
        preventStealing: true
    }

    WheelHandler {
        target: null
        onWheel: function (event) {
            event.accepted = true;
        }
    }

    RowLayout {
        id: toolbarRow
        anchors.fill: parent
        anchors.leftMargin: 6
        anchors.rightMargin: 6
        spacing: 4

        WorkbenchActionButton {
            objectName: "flowZoomOutButton"
            iconSource: QuiFontIcon.ZoomOut
            text: "缩小"
            enabled: root.enabled && root.zoom > root.minZoom + 0.001
            iconColor: hovered ? QuiColor.Highlight : QuiColor.FontPrimary
            Layout.alignment: Qt.AlignVCenter
            onClicked: root.zoomStepRequested(0.85)
        }

        QuiSlider {
            id: zoomSlider
            objectName: "flowZoomSlider"
            from: Math.round(root.minZoom * 100)
            to: Math.round(root.maxZoom * 100)
            stepSize: 1
            tooltipEnabled: false
            Layout.preferredWidth: 96
            Layout.alignment: Qt.AlignVCenter
            onMoved: root.zoomToRequested(value / 100.0)
            Binding {
                target: zoomSlider
                property: "value"
                value: Math.round(root.zoom * 100)
                when: !zoomSlider.pressed
            }
        }

        WorkbenchActionButton {
            objectName: "flowZoomInButton"
            iconSource: QuiFontIcon.ZoomIn
            text: "放大"
            enabled: root.enabled && root.zoom < root.maxZoom - 0.001
            iconColor: hovered ? QuiColor.Highlight : QuiColor.FontPrimary
            Layout.alignment: Qt.AlignVCenter
            onClicked: root.zoomStepRequested(1.15)
        }

        QuiText {
            objectName: "flowZoomPercentText"
            text: Math.round(root.zoom * 100) + "%"
            font: QuiFont.Caption
            color: QuiColor.FontPrimary
            Layout.preferredWidth: 36
            horizontalAlignment: Text.AlignRight
            Layout.alignment: Qt.AlignVCenter
        }

        Rectangle {
            Layout.preferredWidth: 1
            Layout.preferredHeight: 16
            Layout.alignment: Qt.AlignVCenter
            color: QuiColor.Border
        }

        WorkbenchActionButton {
            objectName: "flowZoomOneToOneButton"
            display: AbstractButton.TextOnly
            text: "1:1"
            font: QuiFont.Caption
            implicitWidth: VisionRTSize.IconButtonSize
            implicitHeight: VisionRTSize.IconButtonSize
            radius: 3
            textColor: hovered ? QuiColor.Highlight : QuiColor.FontPrimary
            Layout.alignment: Qt.AlignVCenter
            onClicked: root.zoomToRequested(1.0)
            QuiToolTip {
                visible: parent.hovered && !parent.pressed
                text: "1:1 原始比例"
                delay: 200
            }
        }

        WorkbenchActionButton {
            objectName: "flowFitButton"
            iconSource: QuiFontIcon.FitPage
            text: "适应全部节点"
            iconColor: hovered ? QuiColor.Highlight : QuiColor.FontPrimary
            Layout.alignment: Qt.AlignVCenter
            onClicked: root.fitRequested()
        }
    }
}
