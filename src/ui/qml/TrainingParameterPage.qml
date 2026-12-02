import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import quickui
import VisionRT.Ui 1.0

ParameterPage {
    parameterTab: ParameterTab.Training
    readonly property string editableNode: app.workspaceEnabled ? app.selectedNode : ""
    onEditableNodeChanged: if (editableNode.length) app.openTrainingParameters()
}
