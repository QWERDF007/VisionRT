#include "ui/Color.h"

namespace visionrt {

VisionRTColor *VisionRTColor::getInstance()
{
    static VisionRTColor instance;
    return &instance;
}

VisionRTColor *VisionRTColor::create(QQmlEngine *, QJSEngine *)
{
    auto *instance = getInstance();
    QJSEngine::setObjectOwnership(instance, QJSEngine::CppOwnership);
    return instance;
}

VisionRTColor::VisionRTColor(QObject *parent)
    : QObject(parent)
{
    ROIInput(QColor("#006EFF"));
    ROIOutput(QColor("#AA00FF"));
    ROIGuide(QColor("#6FB7F9"));
    ROICrosshair(QColor("#222222"));
    ROILabelText(QColor("#FFFFFF"));
    ROIPreview(QColor("#00B4FF"));
    EasyTouchGood(QColor("#45B045"));
    EasyTouchWarning(QColor("#F59E0B"));
    EasyTouchError(QColor("#ED1C24"));
    CoordinateAxisX(QColor("#FF0000"));
    CoordinateAxisY(QColor("#45B045"));
    CoordinateOrigin(QColor("#AA00FF"));
    ROISelectionFillOpacity(0.18);
    NodeGrey(QColor(0xcf, 0xcf, 0xcf));
    NodeRed(QColor(0xed, 0x1c, 0x24));
    NodeGreen(QColor(0x1a, 0x7f, 0x37));
    NodeMissing(QColor(0x96, 0x96, 0x96));
    NodeFocusedFill(QColor("#E6F4FC"));
    NodeGhostValidFill(QColor("#D6F0FD"));
    NodeGhostWarningFill(QColor("#FFF0DC"));
    NodeLine(QColor("#5A626A"));
    NodeInputLine(QColor("#009688"));
    NodeOutputLine(QColor("#0078D4"));
    WireDragValid(QColor("#00A2E8"));
    WireDragWarning(QColor("#F57C00"));
}

} // namespace visionrt
