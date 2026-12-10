import QtQuick
import quickui
import VisionRT.Ui 1.0

Canvas {
    id: root
    objectName: "roiShapeIcon"

    property int shape: RoiDrawShape.DrawNone
    property color strokeColor: QuiColor.FontPrimary
    property int iconSize: VisionRTSize.IconSize

    implicitWidth: iconSize
    implicitHeight: iconSize
    width: iconSize
    height: iconSize
    renderTarget: Canvas.Image
    antialiasing: true

    onShapeChanged: requestPaint()
    onStrokeColorChanged: requestPaint()
    onWidthChanged: requestPaint()
    onHeightChanged: requestPaint()
    onVisibleChanged: if (visible)
        requestPaint()

    onPaint: {
        const ctx = getContext("2d");
        ctx.clearRect(0, 0, width, height);
        if (width <= 0 || height <= 0 || shape === RoiDrawShape.DrawNone)
            return;

        const scale = Math.min(width, height) / 20.0;
        ctx.save();
        ctx.scale(scale, scale);
        ctx.strokeStyle = strokeColor;
        ctx.lineWidth = 1.35;
        ctx.lineCap = "butt";
        ctx.lineJoin = "miter";

        const drawHandle = function (cx, cy, size) {
            const half = size * 0.5;
            ctx.clearRect(cx - half, cy - half, size, size);
            ctx.strokeRect(cx - half, cy - half, size, size);
        };

        if (shape === RoiDrawShape.DrawPoint) {
            ctx.beginPath();
            ctx.moveTo(10.0, 2.5);
            ctx.lineTo(10.0, 6.2);
            ctx.moveTo(10.0, 13.8);
            ctx.lineTo(10.0, 17.5);
            ctx.moveTo(2.5, 10.0);
            ctx.lineTo(6.2, 10.0);
            ctx.moveTo(13.8, 10.0);
            ctx.lineTo(17.5, 10.0);
            ctx.stroke();
            drawHandle(10.0, 10.0, 3.6);
        } else if (shape === RoiDrawShape.DrawLine) {
            ctx.beginPath();
            ctx.moveTo(4.5, 10.0);
            ctx.lineTo(15.5, 10.0);
            ctx.stroke();
            drawHandle(4.5, 10.0, 3.6);
            drawHandle(15.5, 10.0, 3.6);
        } else if (shape === RoiDrawShape.DrawRectangle) {
            ctx.save();
            ctx.translate(10.0, 10.0);
            ctx.rotate(-12 * Math.PI / 180.0);
            ctx.strokeRect(-5.4, -4.1, 10.8, 8.2);
            drawHandle(-5.4, -4.1, 3.6);
            drawHandle(5.4, -4.1, 3.6);
            drawHandle(5.4, 4.1, 3.6);
            drawHandle(-5.4, 4.1, 3.6);
            ctx.restore();
        } else if (shape === RoiDrawShape.DrawCircle) {
            const radius = 6.6;
            const angle = -Math.PI / 4.0;
            const px = 10.0 + radius * Math.cos(angle);
            const py = 10.0 + radius * Math.sin(angle);
            ctx.beginPath();
            ctx.arc(10.0, 10.0, radius, 0, Math.PI * 2.0);
            ctx.stroke();
            ctx.beginPath();
            ctx.moveTo(10.0, 10.0);
            ctx.lineTo(px, py);
            ctx.stroke();
            drawHandle(10.0, 10.0, 3.6);
            drawHandle(px, py, 3.6);
        } else if (shape === RoiDrawShape.DrawPolygon) {
            const pts = [
                [10.0, 3.2],
                [16.5, 7.8],
                [14.1, 15.8],
                [5.9, 15.8],
                [3.5, 7.8]
            ];
            ctx.beginPath();
            ctx.moveTo(pts[0][0], pts[0][1]);
            for (let i = 1; i < pts.length; ++i)
                ctx.lineTo(pts[i][0], pts[i][1]);
            ctx.closePath();
            ctx.stroke();
            for (let i = 0; i < pts.length; ++i)
                drawHandle(pts[i][0], pts[i][1], 3.2);
        }

        ctx.restore();
    }
}
