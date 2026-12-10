import QtQuick
import QtQuick.Layouts
import quickui

QuiMenuItem {
    id: control
    property string shortcutText: ""
    disabledColor: QuiColor.FontDark

    contentItem: Item {
        implicitWidth: contentRow.implicitWidth + contentRow.anchors.leftMargin + contentRow.anchors.rightMargin
        implicitHeight: contentRow.implicitHeight
        RowLayout {
            id: contentRow
            readonly property real arrowPadding: control.subMenu && control.arrow ? control.arrow.width + control.spacing : 0
            readonly property real indicatorPadding: control.checkable && control.indicator ? control.indicator.width + control.spacing : 0
            anchors.verticalCenter: parent.verticalCenter
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.leftMargin: (!control.mirrored ? indicatorPadding : arrowPadding) + 5
            anchors.rightMargin: (control.mirrored ? indicatorPadding : arrowPadding) + 5
            spacing: control.iconSpacing

            QuiLoader {
                sourceComponent: control.iconDelegate
                Layout.alignment: Qt.AlignVCenter
                visible: status === Loader.Ready && control.iconSource > 0
            }
            QuiText {
                text: control.text
                font: control.font
                color: control.enabled ? control.textColor : control.disabledColor
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignVCenter
            }
            Item {
                visible: control.shortcutText.length > 0
                Layout.preferredWidth: control.shortcutText.length > 0 ? 16 : 0
            }
            QuiText {
                visible: control.shortcutText.length > 0
                text: control.shortcutText
                font: QuiFont.Caption
                color: control.enabled ? QuiColor.FontCaption : control.disabledColor
                Layout.alignment: Qt.AlignVCenter
            }
        }
    }
}
