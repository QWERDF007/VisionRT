import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import quickui
import VisionRT.Ui 1.0

FocusScope {
    id: root
    property var selection: []
    property string selectionAnchor: ""
    property real zoom: 1
    property real panX: 0
    property real panY: 0
    onZoomChanged: root.hideHover()
    onPanXChanged: root.hideHover()
    onPanYChanged: root.hideHover()
    property var flowViews: ({})
    property bool fitRequested: true
    property string viewedFlow: ""
    property point pressPoint: Qt.point(0, 0)
    property point lastPoint: Qt.point(0, 0)
    property string dragAnchorNode: ""
    property point dragPressLocal: Qt.point(VisionRTSize.NodeWidth / 2, VisionRTSize.NodeHeight / 2)
    property bool narrowSelectionOnRelease: false
    enum Gesture {
        None,
        Pan,
        Nodes,
        Select
    }
    enum NameTarget {
        Node,
        Flow
    }
    property int gesture: FlowCanvas.Gesture.None
    property bool moved: false
    property string contextNode: ""
    property string contextFlow: ""
    property bool contextOnNode: false
    property point contextPoint: Qt.point(0, 0)
    property int nameOperation: FlowCanvas.NameTarget.Node
    property string nameDraft: ""
    property string hoverNodeId: ""
    property point hoverPosition: Qt.point(0, 0)
    property string selectedWire: ""
    readonly property var selectedConnection: {
        for (const wire of routedWires)
            if (wire.source + ":" + wire.target === selectedWire)
                return wire;
        return null;
    }
    property var dragPreview: null
    property var pendingMove: null
    property bool hoverCardVisible: false
    // Every model row notification bumps this, so a hover card never keeps a copy taken before the
    // current execution snapshot arrived.
    property int recordRevision: 0
    readonly property var hoverNode: {
        root.recordRevision;
        return hoverNodeId === "" ? null : app.nodeRecord(hoverNodeId);
    }
    readonly property int cellWidth: VisionRTSize.NodeWidth + 40
    readonly property int cellHeight: VisionRTSize.NodeHeight + 40
    property var routedWires: []
    readonly property var routeGeometry: {
        if (app.wires.length === 0)
            return [];
        const geometry = [];
        for (let index = 0; index < nodeRepeater.count; ++index) {
            const item = nodeRepeater.itemAt(index);
            if (!item)
                return [];
            geometry.push({
                id: item.nodeId,
                rectangle: Qt.rect(item.x, item.y, item.width, item.height)
            });
        }
        return geometry;
    }

    onRouteGeometryChanged: Qt.callLater(root.updateRoutes)
    function updateRoutes() {
        routedWires = app.routeWires(routeGeometry);
    }

    function selected(id) {
        return selection.indexOf(id) !== -1;
    }
    function isNodeDragging(id) {
        return root.dragPreview !== null && root.dragPreview.active === true && root.dragPreview.isExistingMove === true && root.selected(id);
    }
    function clearDragPreview() {
        root.dragPreview = null;
        root.pendingMove = null;
        root.dragAnchorNode = "";
    }
    function edgeInList(list, key) {
        return Array.isArray(list) && list.indexOf(key) !== -1;
    }
    function wireZ(modelData) {
        const key = modelData.source + ":" + modelData.target;
        if (root.dragPreview && root.dragPreview.active) {
            if (root.edgeInList(root.dragPreview.brokenEdges, key))
                return 12;
            if (root.edgeInList(root.dragPreview.affectedEdges, key))
                return 10;
            return 0;
        }
        if (root.selectedWire === key || root.selected(modelData.target) || root.selected(modelData.source))
            return 8;
        return 0;
    }
    function wireColor(modelData) {
        const key = modelData.source + ":" + modelData.target;
        if (root.dragPreview && root.dragPreview.active) {
            if (root.edgeInList(root.dragPreview.brokenEdges, key))
                return VisionRTColor.WireDragWarning;
            if (root.edgeInList(root.dragPreview.affectedEdges, key))
                return VisionRTColor.WireDragValid;
        }
        if (modelData.error)
            return QuiColor.Error;
        if (root.selectedWire === key)
            return VisionRTColor.NodeOutputLine;
        if (root.selected(modelData.target))
            return VisionRTColor.NodeInputLine;
        if (root.selected(modelData.source))
            return VisionRTColor.NodeOutputLine;
        return VisionRTColor.NodeLine;
    }
    function wireOpacity(modelData) {
        const key = modelData.source + ":" + modelData.target;
        if (root.dragPreview && root.dragPreview.active) {
            if (root.edgeInList(root.dragPreview.brokenEdges, key) || root.edgeInList(root.dragPreview.affectedEdges, key))
                return 1;
            return 0.45;
        }
        if (root.selection.length && !root.selected(modelData.target) && !root.selected(modelData.source))
            return 0.45;
        return 1;
    }
    function enterNode(id, position) {
        if (root.gesture !== FlowCanvas.Gesture.None)
            return;
        root.hoverPosition = position;
        if (root.hoverNodeId === id && (root.hoverCardVisible || hoverTimer.running))
            return;
        root.hoverNodeId = id;
        root.hoverCardVisible = false;
        hoverTimer.restart();
    }
    function leaveNode(id) {
        if (root.hoverNodeId === id)
            root.hideHover();
    }
    function hideHover() {
        hoverTimer.stop();
        root.hoverNodeId = "";
        root.hoverCardVisible = false;
    }
    function hoverCardX() {
        let right = root.hoverPosition.x + 16;
        let left = root.hoverPosition.x - hoverCard.width - 16;
        let maxX = Math.max(4, surface.width - hoverCard.width - 4);
        return Math.max(4, Math.min(maxX, right <= maxX ? right : left));
    }
    function hoverCardY() {
        let below = root.hoverPosition.y + 16;
        let above = root.hoverPosition.y - hoverCard.height - 16;
        let maxY = Math.max(4, surface.height - hoverCard.height - 4);
        return Math.max(4, Math.min(maxY, below <= maxY ? below : above));
    }
    function focusSearch() {
        flowToolbar.focusSearch();
    }
    function centerNode(id) {
        const p = app.nodePosition(id);
        if (p.x === 0 && p.y === 0 && !app.nodeRecord(id).id)
            return;
        selection = [id];
        selectionAnchor = id;
        panX = surface.width / 2 - (p.x * cellWidth + VisionRTSize.NodeWidth / 2) * zoom;
        panY = surface.height / 2 - (p.y * cellHeight + VisionRTSize.NodeHeight / 2) * zoom;
        surface.forceActiveFocus();
    }
    function ensureNodeVisible(id) {
        if (!id || surface.width <= 0 || surface.height <= 0)
            return;
        const p = app.nodePosition(id);
        if (p.x === 0 && p.y === 0 && !app.nodeRecord(id).id)
            return;
        const margin = 16;
        const left = p.x * cellWidth * zoom + panX;
        const top = p.y * cellHeight * zoom + panY;
        const right = left + VisionRTSize.NodeWidth * zoom;
        const bottom = top + VisionRTSize.NodeHeight * zoom;
        if (left < margin)
            panX += margin - left;
        else if (right > surface.width - margin)
            panX -= right - (surface.width - margin);
        if (top < margin)
            panY += margin - top;
        else if (bottom > surface.height - margin)
            panY -= bottom - (surface.height - margin);
    }
    function fit() {
        if (surface.width <= 0 || surface.height <= 0)
            return;
        fitRequested = false;
        const positions = app.nodePositions();
        if (!positions.length) {
            zoom = 1;
            panX = surface.width / 2;
            panY = surface.height / 2;
            return;
        }
        let minX = Infinity, minY = Infinity, maxX = -Infinity, maxY = -Infinity;
        for (let n of positions) {
            minX = Math.min(minX, n.x * cellWidth);
            minY = Math.min(minY, n.y * cellHeight);
            maxX = Math.max(maxX, n.x * cellWidth + VisionRTSize.NodeWidth);
            maxY = Math.max(maxY, n.y * cellHeight + VisionRTSize.NodeHeight);
        }
        zoom = Math.min(1.5, Math.max(1, surface.width - 64) / Math.max(1, maxX - minX), Math.max(1, surface.height - 64) / Math.max(1, maxY - minY));
        panX = surface.width / 2 - (minX + maxX) * zoom / 2;
        panY = surface.height / 2 - (minY + maxY) * zoom / 2;
    }
    function zoomAt(factor, px, py) {
        let next = Math.max(0.15, Math.min(3, zoom * factor));
        panX = px - (px - panX) * next / zoom;
        panY = py - (py - panY) * next / zoom;
        zoom = next;
    }
    function resolveDropPlacement(worldX, worldY, movingIds) {
        const movingSet = {};
        for (const id of movingIds)
            movingSet[id] = true;
        const occupied = {};
        const occupiedRows = {};
        const occupiedCols = {};
        for (const n of app.nodePositions()) {
            if (movingSet[n.id])
                continue;
            occupied[n.x + "," + n.y] = true;
            occupiedRows[n.y] = true;
            occupiedCols[n.x] = true;
        }
        const W = VisionRTSize.NodeWidth;
        const H = VisionRTSize.NodeHeight;
        const col = Math.floor(worldX / cellWidth);
        const row = Math.floor(worldY / cellHeight);
        const u = worldX - col * cellWidth;
        const v = worldY - row * cellHeight;
        const hasCell = function (cx, cy) { return !!occupied[cx + "," + cy]; };

        if (v >= H) {
            if (hasCell(col, row + 1) || (hasCell(col, row) && !!occupiedRows[row + 1]))
                return { col: col, row: row + 1, mode: GridPlacementMode.InsertRow, insertIndex: row + 1 };
            const snapRow = v >= H + (cellHeight - H) / 2 ? row + 1 : row;
            return { col: col, row: snapRow, mode: GridPlacementMode.Translate, insertIndex: snapRow };
        }
        if (u >= W) {
            if (hasCell(col + 1, row) || (hasCell(col, row) && !!occupiedCols[col + 1]))
                return { col: col + 1, row: row, mode: GridPlacementMode.InsertColumn, insertIndex: col + 1 };
            const snapCol = u >= W + (cellWidth - W) / 2 ? col + 1 : col;
            return { col: snapCol, row: row, mode: GridPlacementMode.Translate, insertIndex: snapCol };
        }
        if (hasCell(col, row)) {
            const dv = Math.min(v / H, (H - v) / H);
            const du = Math.min(u / W, (W - u) / W);
            if (dv <= du) {
                const insertRow = v < H / 2 ? row : row + 1;
                return { col: col, row: insertRow, mode: GridPlacementMode.InsertRow, insertIndex: insertRow };
            }
            const insertCol = u < W / 2 ? col : col + 1;
            return { col: insertCol, row: row, mode: GridPlacementMode.InsertColumn, insertIndex: insertCol };
        }
        return { col: col, row: row, mode: GridPlacementMode.Translate, insertIndex: col };
    }
    function updateMovePreview(p) {
        if (!dragAnchorNode)
            return;
        const worldP = Qt.point((p.x - panX) / zoom, (p.y - panY) / zoom);
        const cardCenterX = worldP.x - dragPressLocal.x + VisionRTSize.NodeWidth / 2;
        const cardCenterY = worldP.y - dragPressLocal.y + VisionRTSize.NodeHeight / 2;
        const anchorPos = app.nodePosition(dragAnchorNode);
        const placement = resolveDropPlacement(cardCenterX, cardCenterY, selection);
        const dx = placement.col - anchorPos.x;
        const dy = placement.row - anchorPos.y;
        const mode = (dx === 0 && dy === 0) ? GridPlacementMode.Translate : placement.mode;

        if (dragPreview && dragPreview.isExistingMove && dragPreview.dx === dx && dragPreview.dy === dy && dragPreview.mode === mode)
            return;

        if (dx === 0 && dy === 0) {
            dragPreview = {
                active: false,
                valid: true,
                changed: false,
                warning: false,
                isExistingMove: true,
                mode: mode,
                dx: 0,
                dy: 0,
                insertIndex: 0,
                brokenCount: 0,
                affectedEdges: [],
                brokenEdges: [],
                ghostNodes: []
            };
            return;
        }

        const info = app.inspectMoveNodes(selection, dx, dy, mode);
        if (!info.valid || !info.changed) {
            dragPreview = {
                active: false,
                valid: false,
                changed: false,
                warning: false,
                isExistingMove: true,
                mode: mode,
                dx: dx,
                dy: dy,
                insertIndex: 0,
                brokenCount: 0,
                affectedEdges: [],
                brokenEdges: [],
                ghostNodes: []
            };
            return;
        }

        const ghosts = [];
        let minX = Infinity, minY = Infinity;
        for (const id of selection) {
            const target = info.targets[id];
            if (!target)
                continue;
            const rec = app.nodeRecord(id);
            minX = Math.min(minX, target.x);
            minY = Math.min(minY, target.y);
            ghosts.push({
                x: target.x,
                y: target.y,
                toolName: rec ? rec.toolName : "",
                title: rec ? rec.title : id
            });
        }
        const insertIdx = mode === GridPlacementMode.InsertRow ? minY : (mode === GridPlacementMode.InsertColumn ? minX : placement.col);
        dragPreview = {
            active: true,
            valid: true,
            changed: true,
            warning: info.brokenCount > 0,
            isExistingMove: true,
            mode: mode,
            dx: dx,
            dy: dy,
            insertIndex: insertIdx,
            brokenCount: info.brokenCount,
            affectedEdges: info.affectedEdges || [],
            brokenEdges: info.brokenEdges || [],
            ghostNodes: ghosts
        };
    }
    function updateLibraryDropPreview(x, y, source) {
        if (!app.workspaceEnabled || !source || !source.toolId) {
            dragPreview = null;
            return;
        }
        const worldX = (x - root.panX) / root.zoom;
        const worldY = (y - root.panY) / root.zoom;
        const placement = resolveDropPlacement(worldX, worldY, []);
        const toolTitle = source.displayName || source.toolId;
        dragPreview = {
            active: true,
            valid: true,
            warning: false,
            isExistingMove: false,
            mode: placement.mode,
            dx: placement.col,
            dy: placement.row,
            insertIndex: placement.insertIndex,
            brokenCount: 0,
            affectedEdges: [],
            brokenEdges: [],
            ghostNodes: [{
                x: placement.col,
                y: placement.row,
                toolName: toolTitle,
                title: toolTitle
            }]
        };
    }
    function navigateByKey(dx, dy) {
        const positions = app.nodePositions();
        if (!positions.length)
            return;
        const sorted = positions.slice().sort(function (a, b) {
            return a.y !== b.y ? a.y - b.y : a.x - b.x;
        });
        let cur = null;
        const curId = app.selectedNode || (selection.length ? selection[0] : "");
        if (curId) {
            for (const n of sorted) {
                if (n.id === curId) {
                    cur = n;
                    break;
                }
            }
        }
        let target = null;
        if (!cur) {
            target = sorted[0];
        } else if (dy !== 0) {
            let bestRowDist = Infinity;
            let bestColDist = Infinity;
            for (const n of sorted) {
                if ((dy < 0 && n.y < cur.y) || (dy > 0 && n.y > cur.y)) {
                    const rowDist = Math.abs(n.y - cur.y);
                    const colDist = Math.abs(n.x - cur.x);
                    if (rowDist < bestRowDist || (rowDist === bestRowDist && colDist < bestColDist)) {
                        bestRowDist = rowDist;
                        bestColDist = colDist;
                        target = n;
                    }
                }
            }
        } else if (dx !== 0) {
            let bestColDist = Infinity;
            for (const n of sorted) {
                if (n.y === cur.y && ((dx < 0 && n.x < cur.x) || (dx > 0 && n.x > cur.x))) {
                    const colDist = Math.abs(n.x - cur.x);
                    if (colDist < bestColDist) {
                        bestColDist = colDist;
                        target = n;
                    }
                }
            }
            if (!target) {
                if (dx > 0) {
                    for (const n of sorted) {
                        if (n.y > cur.y) {
                            target = n;
                            break;
                        }
                    }
                } else {
                    for (let i = sorted.length - 1; i >= 0; --i) {
                        if (sorted[i].y < cur.y) {
                            target = sorted[i];
                            break;
                        }
                    }
                }
            }
        }
        if (!target)
            return;
        selection = [target.id];
        selectionAnchor = target.id;
        app.selectNode(target.id);
        ensureNodeVisible(target.id);
    }
    function beginNode(mouse, item) {
        if (app.closing)
            return;
        root.hideHover();
        root.selectedWire = "";
        surface.forceActiveFocus();
        let p = item.mapToItem(surface, mouse.x, mouse.y);
        pressPoint = p;
        lastPoint = p;
        moved = false;
        narrowSelectionOnRelease = false;
        if (mouse.button === Qt.MiddleButton || mouse.button === Qt.RightButton) {
            gesture = FlowCanvas.Gesture.Pan;
            contextNode = item.nodeId;
            return;
        }
        if (mouse.modifiers & Qt.ShiftModifier) {
            const anchor = selectionAnchor || app.selectedNode || item.nodeId;
            const p1 = app.nodePosition(anchor);
            const p2 = app.nodePosition(item.nodeId);
            const minX = Math.min(p1.x, p2.x);
            const maxX = Math.max(p1.x, p2.x);
            const minY = Math.min(p1.y, p2.y);
            const maxY = Math.max(p1.y, p2.y);
            const hits = [];
            for (const n of app.nodePositions()) {
                if (n.x >= minX && n.x <= maxX && n.y >= minY && n.y <= maxY)
                    hits.push(n);
            }
            hits.sort(function (a, b) {
                return a.y !== b.y ? a.y - b.y : a.x - b.x;
            });
            selection = hits.map(function (n) { return n.id; });
            if (!selectionAnchor)
                selectionAnchor = item.nodeId;
            app.selectNode(item.nodeId);
            gesture = FlowCanvas.Gesture.None;
            return;
        }
        if (mouse.modifiers & Qt.ControlModifier) {
            let ids = selection.slice(), at = ids.indexOf(item.nodeId);
            if (at >= 0)
                ids.splice(at, 1);
            else
                ids.push(item.nodeId);
            selection = ids;
            if (at < 0) {
                selectionAnchor = item.nodeId;
                app.selectNode(item.nodeId);
            } else if (ids.length > 0) {
                if (app.selectedNode === item.nodeId || !selected(app.selectedNode)) {
                    selectionAnchor = ids[0];
                    app.selectNode(ids[0]);
                }
            } else {
                selectionAnchor = "";
                app.selectNode("");
            }
            gesture = FlowCanvas.Gesture.None;
            return;
        }
        if (selected(item.nodeId) && selection.length > 1) {
            narrowSelectionOnRelease = true;
            selectionAnchor = item.nodeId;
            app.selectNode(item.nodeId);
        } else {
            selection = [item.nodeId];
            selectionAnchor = item.nodeId;
            app.selectNode(item.nodeId);
        }
        if (app.workspaceEnabled && selected(item.nodeId)) {
            dragAnchorNode = item.nodeId;
            dragPressLocal = Qt.point(Math.max(0, Math.min(VisionRTSize.NodeWidth, mouse.x)), Math.max(0, Math.min(VisionRTSize.NodeHeight, mouse.y)));
            gesture = FlowCanvas.Gesture.Nodes;
        } else {
            gesture = FlowCanvas.Gesture.None;
        }
    }
    function moveNode(mouse, item) {
        updateGesture(item.mapToItem(surface, mouse.x, mouse.y));
    }
    function updateGesture(p) {
        if (Math.abs(p.x - pressPoint.x) + Math.abs(p.y - pressPoint.y) > Qt.styleHints.startDragDistance)
            moved = true;
        if (gesture === FlowCanvas.Gesture.Pan && moved) {
            panX += p.x - lastPoint.x;
            panY += p.y - lastPoint.y;
        }
        if (gesture === FlowCanvas.Gesture.Nodes && moved)
            updateMovePreview(p);
        lastPoint = p;
    }
    function endNode(mouse, item) {
        if (narrowSelectionOnRelease && !moved && mouse.button === Qt.LeftButton) {
            selection = [item.nodeId];
            selectionAnchor = item.nodeId;
            app.selectNode(item.nodeId);
        }
        narrowSelectionOnRelease = false;
        if (!app.workspaceEnabled) {
            gesture = FlowCanvas.Gesture.None;
            clearDragPreview();
            return;
        }
        if (gesture === FlowCanvas.Gesture.Nodes && moved && dragPreview && dragPreview.active && dragPreview.valid && dragPreview.changed) {
            if (dragPreview.brokenCount > 0) {
                pendingMove = {
                    ids: selection.slice(),
                    dx: dragPreview.dx,
                    dy: dragPreview.dy,
                    mode: dragPreview.mode,
                    brokenCount: dragPreview.brokenCount
                };
                gesture = FlowCanvas.Gesture.None;
                confirmMoveDialog.open();
                return;
            }
            app.moveNodes(selection, dragPreview.dx, dragPreview.dy, dragPreview.mode, false);
        }
        if (mouse.button === Qt.RightButton && !moved) {
            if (!selected(item.nodeId)) {
                selection = [item.nodeId];
                selectionAnchor = item.nodeId;
            }
            app.selectNode(item.nodeId);
            contextNode = item.nodeId;
            contextOnNode = true;
            canvasMenu.popup();
        }
        gesture = FlowCanvas.Gesture.None;
        clearDragPreview();
    }
    function openName(operation, value) {
        nameOperation = operation;
        nameDraft = value || "";
        nameDialog.open();
    }
    function gridPointAt(x, y) {
        return {
            x: Math.floor((x - panX) / zoom / cellWidth),
            y: Math.floor((y - panY) / zoom / cellHeight)
        };
    }
    function rememberView() {
        if (!viewedFlow)
            return;
        let views = flowViews;
        views[viewedFlow] = {
            zoom: zoom,
            centerX: (surface.width / 2 - panX) / zoom,
            centerY: (surface.height / 2 - panY) / zoom,
            selection: selection,
            selectionAnchor: selectionAnchor
        };
        flowViews = views;
    }
    Component.onCompleted: {
        viewedFlow = app.currentFlow;
        fitTimer.restart();
    }
    Timer {
        id: fitTimer
        interval: 1
        onTriggered: root.fit()
    }
    Connections {
        target: app
        function onSelectionChanged() {
            root.hideHover();
            if (app.selectedNode || root.viewedFlow !== app.currentFlow)
                root.selectedWire = "";
            if (root.viewedFlow === app.currentFlow) {
                if (app.selectedNode && !root.selected(app.selectedNode)) {
                    root.selection = [app.selectedNode];
                    root.selectionAnchor = app.selectedNode;
                }
                return;
            }
            root.clearDragPreview();
            if (confirmMoveDialog.visible)
                confirmMoveDialog.close();
            root.rememberView();
            root.viewedFlow = app.currentFlow;
            let view = root.flowViews[app.currentFlow];
            root.zoom = view ? view.zoom : 1;
            root.panX = surface.width / 2 - (view ? view.centerX * root.zoom : 0);
            root.panY = surface.height / 2 - (view ? view.centerY * root.zoom : 0);
            root.selection = view ? view.selection : [];
            root.selectionAnchor = view ? (view.selectionAnchor || "") : "";
        }
        function onWiresChanged() {
            Qt.callLater(root.updateRoutes);
        }
        function onWorkspaceEnabledChanged() {
            if (!app.workspaceEnabled) {
                root.clearDragPreview();
                if (confirmMoveDialog.visible)
                    confirmMoveDialog.close();
            }
        }
        function onNodeLocated(id) {
            root.centerNode(id);
        }
        function onProjectReplaced() {
            root.hideHover();
            root.clearDragPreview();
            if (confirmMoveDialog.visible)
                confirmMoveDialog.close();
            root.selectedWire = "";
            root.flowViews = ({});
            root.selection = [];
            root.selectionAnchor = "";
            root.viewedFlow = app.currentFlow;
            root.fitRequested = true;
            fitTimer.restart();
        }
        function onNodesChanged() {
            root.clearDragPreview();
            if (!root.selectedConnection)
                root.selectedWire = "";
            root.selection = root.selection.filter(function (id) {
                return !!app.nodeRecord(id).id;
            });
            if (root.selectionAnchor !== "" && !app.nodeRecord(root.selectionAnchor).id)
                root.selectionAnchor = root.selection.length ? root.selection[0] : "";
            if (root.hoverNodeId !== "" && !app.nodeRecord(root.hoverNodeId).id)
                root.hideHover();
        }
        function onCatalogChanged() {
            root.hideHover();
        }
    }
    Connections {
        target: app.nodeListModel
        function onDataChanged() {
            root.recordRevision++;
        }
        function onRowsInserted() {
            root.recordRevision++;
        }
        function onRowsRemoved() {
            root.recordRevision++;
        }
        function onRowsMoved() {
            root.recordRevision++;
        }
        function onModelReset() {
            root.recordRevision++;
        }
    }
    Connections {
        target: root.Window.window
        function onActiveChanged() {
            if (root.Window.window && !root.Window.window.active)
                root.hideHover();
        }
    }
    Timer {
        id: hoverTimer
        interval: 500
        repeat: false
        onTriggered: {
            if (root.hoverNodeId !== "" && root.hoverNode !== null && root.gesture === FlowCanvas.Gesture.None)
                root.hoverCardVisible = true;
        }
    }
    Rectangle {
        anchors.fill: parent
        color: QuiColor.Primary
    }
    ColumnLayout {
        anchors.fill: parent
        spacing: 0
        FlowToolbar {
            id: flowToolbar
            Layout.fillWidth: true
            z: 20
            flows: app.flows
            searchResults: app.searchResults
            workspaceEnabled: app.workspaceEnabled
            onSearchRequested: function (text) {
                app.searchNodes(text);
            }
            onLocateRequested: function (result) {
                app.locateNode(result.flow, result.node);
                surface.forceActiveFocus();
            }
            onFitRequested: root.fit()
            onFlowSelectionRequested: function (id, selected) {
                app.setFlowSelected(id, selected);
            }
            onCanvasFocusRequested: surface.forceActiveFocus()
        }
        FlowTabs {
            Layout.fillWidth: true
            flows: app.flows
            currentFlow: app.currentFlow
            workspaceEnabled: app.workspaceEnabled
            onAddRequested: {
                app.addFlow("");
                surface.forceActiveFocus();
            }
            onSelectRequested: function (id) {
                app.selectFlow(id);
            }
            onContextRequested: function (id) {
                root.contextFlow = id;
                flowMenu.popup();
            }
            onDeleteRequested: function (id) {
                root.contextFlow = id;
                deleteFlowDialog.open();
            }
        }
        FocusScope {
            id: surface
            objectName: "flowSurface"
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            property real previousWidth: 0
            property real previousHeight: 0
            onWidthChanged: {
                root.panX += (width - previousWidth) / 2;
                previousWidth = width;
                if (root.fitRequested)
                    fitTimer.restart();
            }
            onHeightChanged: {
                root.panY += (height - previousHeight) / 2;
                previousHeight = height;
                if (root.fitRequested)
                    fitTimer.restart();
            }
            Keys.onPressed: function (event) {
                if (!surface.activeFocus || app.closing)
                    return;
                if (event.key === Qt.Key_Up) {
                    root.navigateByKey(0, -1);
                    event.accepted = true;
                    return;
                }
                if (event.key === Qt.Key_Down) {
                    root.navigateByKey(0, 1);
                    event.accepted = true;
                    return;
                }
                if (event.key === Qt.Key_Left) {
                    root.navigateByKey(-1, 0);
                    event.accepted = true;
                    return;
                }
                if (event.key === Qt.Key_Right) {
                    root.navigateByKey(1, 0);
                    event.accepted = true;
                    return;
                }
                if (event.key === Qt.Key_Escape) {
                    root.selection = [];
                    root.selectionAnchor = "";
                    root.selectedWire = "";
                    root.gesture = FlowCanvas.Gesture.None;
                    root.clearDragPreview();
                    event.accepted = true;
                    return;
                }
                if (!app.workspaceEnabled)
                    return;
                if (event.key === Qt.Key_F2 && root.selection.length === 1) {
                    root.contextNode = root.selection[0];
                    root.openName(FlowCanvas.NameTarget.Node, app.nodeRecord(root.contextNode).alias || "");
                    event.accepted = true;
                } else if (event.matches(StandardKey.Copy) && root.selection.length > 0) {
                    app.copyNodes(root.selection);
                    event.accepted = true;
                } else if (event.matches(StandardKey.Paste)) {
                    const pasted = app.pasteNodes(Math.floor((width / 2 - root.panX) / root.zoom / root.cellWidth), Math.floor((height / 2 - root.panY) / root.zoom / root.cellHeight));
                    if (pasted && pasted.length > 0) {
                        root.selection = pasted;
                        root.selectionAnchor = pasted[0];
                    }
                    event.accepted = true;
                } else if ((event.key === Qt.Key_Delete || event.key === Qt.Key_Backspace) && root.selection.length > 0) {
                    app.deleteNodes(root.selection);
                    root.selection = [];
                    root.selectionAnchor = "";
                    event.accepted = true;
                }
            }
            Rectangle {
                anchors.fill: parent
                color: QuiColor.Primary
            }
            MouseArea {
                id: backgroundMouse
                anchors.fill: parent
                acceptedButtons: Qt.LeftButton | Qt.RightButton | Qt.MiddleButton
                preventStealing: true
                enabled: !app.closing
                onPressed: function (mouse) {
                    surface.forceActiveFocus();
                    root.hideHover();
                    root.selectedWire = "";
                    root.pressPoint = Qt.point(mouse.x, mouse.y);
                    root.lastPoint = root.pressPoint;
                    root.moved = false;
                    root.gesture = mouse.button === Qt.LeftButton ? FlowCanvas.Gesture.Select : FlowCanvas.Gesture.Pan;
                    if (mouse.button === Qt.LeftButton && !(mouse.modifiers & (Qt.ControlModifier | Qt.ShiftModifier))) {
                        root.selection = [];
                        root.selectionAnchor = "";
                        app.selectNode("");
                    }
                }
                onPositionChanged: function (mouse) {
                    if (pressed)
                        root.updateGesture(Qt.point(mouse.x, mouse.y));
                }
                onReleased: function (mouse) {
                    if (root.gesture === FlowCanvas.Gesture.Select && root.moved) {
                        let left = (Math.min(root.pressPoint.x, mouse.x) - root.panX) / root.zoom;
                        let top = (Math.min(root.pressPoint.y, mouse.y) - root.panY) / root.zoom;
                        let right = (Math.max(root.pressPoint.x, mouse.x) - root.panX) / root.zoom;
                        let bottom = (Math.max(root.pressPoint.y, mouse.y) - root.panY) / root.zoom;
                        let hits = [];
                        for (let n of app.nodePositions())
                            if (n.x * root.cellWidth + VisionRTSize.NodeWidth >= left && n.x * root.cellWidth <= right && n.y * root.cellHeight + VisionRTSize.NodeHeight >= top && n.y * root.cellHeight <= bottom)
                                hits.push(n);
                        hits.sort(function (a, b) {
                            return a.y !== b.y ? a.y - b.y : a.x - b.x;
                        });
                        const append = !!(mouse.modifiers & (Qt.ControlModifier | Qt.ShiftModifier));
                        let ids = append ? root.selection.slice() : [];
                        for (let n of hits)
                            if (ids.indexOf(n.id) < 0)
                                ids.push(n.id);
                        root.selection = ids;
                        if (hits.length > 0) {
                            const primaryId = append && app.selectedNode && ids.indexOf(app.selectedNode) >= 0 ? app.selectedNode : hits[0].id;
                            root.selectionAnchor = primaryId;
                            app.selectNode(primaryId);
                        }
                    } else if (app.workspaceEnabled && mouse.button === Qt.RightButton && !root.moved) {
                        root.contextPoint = Qt.point(mouse.x, mouse.y);
                        root.contextOnNode = false;
                        root.contextNode = "";
                        canvasMenu.popup();
                    }
                    root.gesture = FlowCanvas.Gesture.None;
                }
                onDoubleClicked: function (mouse) {
                    if (mouse.button === Qt.LeftButton)
                        root.fit();
                }
            }
            WheelHandler {
                target: null
                enabled: !app.closing
                onWheel: function (event) {
                    root.zoomAt(Math.pow(1.0015, event.angleDelta.y), event.x, event.y);
                    event.accepted = true;
                }
            }
            Item {
                id: world
                x: root.panX
                y: root.panY
                scale: root.zoom
                transformOrigin: Item.TopLeft
                Repeater {
                    model: root.routedWires
                    WireItem {
                        required property var modelData
                        objectName: "flowWire_" + modelData.source + "_" + modelData.target
                        z: root.wireZ(modelData)
                        route: modelData.points
                        viewScale: root.zoom
                        dashed: modelData.controlOnly === true
                        lineColor: root.wireColor(modelData)
                        opacity: root.wireOpacity(modelData)
                        onActivated: {
                            root.hideHover();
                            surface.forceActiveFocus();
                            root.selection = [];
                            root.selectionAnchor = "";
                            app.selectNode("");
                            root.selectedWire = modelData.source + ":" + modelData.target;
                        }
                    }
                }
                Repeater {
                    id: nodeRepeater
                    // Roles are the single source for the delegate: no per-frame map is rebuilt.
                    model: app.nodeListModel
                    NodeDelegate {
                        id: nodeDelegate
                        required property real nodeX
                        required property real nodeY
                        selected: root.selected(nodeId)
                        focused: app.selectedNode === nodeId
                        dragging: root.isNodeDragging(nodeId)
                        viewScale: root.zoom
                        x: nodeX * root.cellWidth
                        y: nodeY * root.cellHeight
                        onPointerPressed: function (mouse, item) {
                            root.beginNode(mouse, item);
                        }
                        onPointerMoved: function (mouse, item) {
                            root.moveNode(mouse, item);
                        }
                        onPointerReleased: function (mouse, item) {
                            root.endNode(mouse, item);
                        }
                        onExecuteRequested: {
                            app.selectNode(nodeId);
                            app.runNode();
                        }
                        onHoverEntered: function (position) {
                            root.enterNode(nodeId, nodeDelegate.mapToItem(surface, position));
                        }
                        onHoverExited: root.leaveNode(nodeId)
                    }
                }
                FlowDragOverlay {
                    id: dragOverlay
                    objectName: "flowDragOverlay"
                    z: 15
                    preview: root.dragPreview
                    viewScale: root.zoom
                    cellWidth: root.cellWidth
                    cellHeight: root.cellHeight
                }
            }
            Rectangle {
                id: wireRelations
                objectName: "wireRelations"
                visible: root.selectedConnection !== null
                anchors.left: parent.left
                anchors.bottom: parent.bottom
                anchors.margins: 5
                width: Math.min(420, parent.width - 16)
                height: relationsColumn.implicitHeight + 16
                color: QuiColor.Primary
                border.color: QuiColor.Border
                radius: 4
                ColumnLayout {
                    id: relationsColumn
                    anchors.fill: parent
                    anchors.margins: 5
                    spacing: 5
                    QuiText {
                        Layout.fillWidth: true
                        font: QuiFont.Caption
                        elide: Text.ElideRight
                        text: {
                            const wire = root.selectedConnection;
                            if (!wire)
                                return "";
                            const source = app.nodeRecord(wire.source);
                            const target = app.nodeRecord(wire.target);
                            return (source ? source.title : wire.source) + " → " + (target ? target.title : wire.target);
                        }
                    }
                    Repeater {
                        model: root.selectedConnection ? root.selectedConnection.ports : []
                        QuiText {
                            required property var modelData
                            Layout.fillWidth: true
                            font: QuiFont.Caption
                            elide: Text.ElideRight
                            text: modelData.output + " → " + modelData.input
                        }
                    }
                }
            }
            Rectangle {
                id: hoverCard
                objectName: "nodeHoverCard"
                visible: root.hoverCardVisible && root.hoverNode !== null
                z: 30
                width: VisionRTSize.NodeTooltipWidth
                height: hoverColumn.implicitHeight + 16
                x: root.hoverCardX()
                y: root.hoverCardY()
                radius: 4
                color: QuiColor.ToolTip
                border.color: QuiColor.Border
                border.width: 1
                enabled: false
                ColumnLayout {
                    id: hoverColumn
                    anchors.fill: parent
                    anchors.margins: 5
                    spacing: 5
                    QuiText {
                        Layout.fillWidth: true
                        text: root.hoverNode ? root.hoverNode.title : ""
                        wrapMode: Text.Wrap
                        font: QuiFont.Body
                        color: QuiColor.FontPrimary
                    }
                    Repeater {
                        model: root.hoverNode ? root.hoverNode.timingPhases : []
                        RowLayout {
                            required property var modelData
                            Layout.fillWidth: true
                            QuiText {
                                text: modelData.label
                                font: QuiFont.Body
                                color: QuiColor.FontPrimary
                            }
                            Item {
                                Layout.fillWidth: true
                            }
                            QuiText {
                                text: modelData.value
                                font: QuiFont.Body
                                color: QuiColor.FontPrimary
                            }
                        }
                    }
                }
            }
            Rectangle {
                visible: root.gesture === FlowCanvas.Gesture.Select && root.moved
                x: Math.min(root.pressPoint.x, root.lastPoint.x)
                y: Math.min(root.pressPoint.y, root.lastPoint.y)
                width: Math.abs(root.lastPoint.x - root.pressPoint.x)
                height: Math.abs(root.lastPoint.y - root.pressPoint.y)
                color: QuiColor.ItemCheck
                border.color: QuiColor.Highlight
            }
            DropArea {
                anchors.fill: parent
                keys: ["visionrt/tool"]
                onEntered: function (drag) {
                    drag.accepted = app.workspaceEnabled;
                    if (drag.accepted)
                        root.updateLibraryDropPreview(drag.x, drag.y, drag.source);
                }
                onPositionChanged: function (drag) {
                    if (app.workspaceEnabled)
                        root.updateLibraryDropPreview(drag.x, drag.y, drag.source);
                }
                onExited: root.clearDragPreview()
                onDropped: function (drop) {
                    if (!app.workspaceEnabled || !drop.source || !drop.source.toolId) {
                        root.clearDragPreview();
                        return;
                    }
                    root.updateLibraryDropPreview(drop.x, drop.y, drop.source);
                    const targetCol = root.dragPreview ? root.dragPreview.dx : Math.floor((drop.x - root.panX) / root.zoom / root.cellWidth);
                    const targetRow = root.dragPreview ? root.dragPreview.dy : Math.floor((drop.y - root.panY) / root.zoom / root.cellHeight);
                    const mode = root.dragPreview ? root.dragPreview.mode : GridPlacementMode.Translate;
                    root.clearDragPreview();
                    const newId = app.addNode(drop.source.toolId, targetCol, targetRow, mode);
                    if (newId.length > 0) {
                        root.selection = [newId];
                        root.selectionAnchor = newId;
                    }
                    drop.acceptProposedAction();
                    surface.forceActiveFocus();
                }
            }
        }
    }

    FlowContextMenu {
        id: canvasMenu
        workspaceEnabled: app.workspaceEnabled
        canPaste: app.canPaste
        contextOnNode: root.contextOnNode
        selectionCount: root.selection.length
        onCopyRequested: app.copyNodes(root.selection)
        onPasteRequested: {
            let targetX = 0;
            let targetY = 0;
            if (root.contextOnNode && app.nodeRecord(root.contextNode).id) {
                const p = app.nodePosition(root.contextNode);
                targetX = p.x;
                targetY = p.y + 1;
            } else {
                const p = root.gridPointAt(root.contextPoint.x, root.contextPoint.y);
                targetX = p.x;
                targetY = p.y;
            }
            const pasted = app.pasteNodes(targetX, targetY);
            if (pasted && pasted.length > 0) {
                root.selection = pasted;
                root.selectionAnchor = pasted[0];
            }
        }
        onDeleteRequested: {
            app.deleteNodes(root.selection);
            root.selection = [];
            root.selectionAnchor = "";
        }
        onRenameRequested: root.openName(FlowCanvas.NameTarget.Node, app.nodeRecord(root.contextNode).alias || "")
        onRunNodeRequested: {
            if (root.contextNode) {
                app.selectNode(root.contextNode);
                app.runNode();
            }
        }
    }
    WorkbenchMenu {
        id: flowMenu
        objectName: "flowContextMenu"
        QuiMenuItem {
            text: "重命名流程…"
            enabled: app.workspaceEnabled
            onTriggered: {
                for (let f of app.flows)
                    if (f.id === root.contextFlow)
                        root.openName(FlowCanvas.NameTarget.Flow, f.name);
            }
        }
        QuiMenuItem {
            text: "复制流程"
            enabled: app.workspaceEnabled
            onTriggered: app.copyFlow(root.contextFlow)
        }
        QuiMenuItem {
            text: "删除流程…"
            enabled: app.workspaceEnabled && app.flows.length > 1
            onTriggered: deleteFlowDialog.open()
        }
    }
    WorkbenchDialog {
        id: confirmMoveDialog
        objectName: "flowMoveConfirmDialog"
        title: "移动节点"
        positiveText: "是"
        negativeText: "否"
        message: root.pendingMove
            ? ("将所选节点移动到新位置时，" + root.pendingMove.brokenCount + " 条现有连接将被断开。是否确定继续并断开连接？")
            : ""
        onPositiveClicked: {
            if (root.pendingMove) {
                const move = root.pendingMove;
                root.clearDragPreview();
                app.moveNodes(move.ids, move.dx, move.dy, move.mode, true);
            }
        }
        onNegativeClicked: root.clearDragPreview()
        onClosed: root.clearDragPreview()
    }
    WorkbenchDialog {
        id: deleteFlowDialog
        objectName: "flowDeleteDialog"
        title: "删除流程"
        message: "删除该流程及全部节点？此操作无法撤销。"
        onPositiveClicked: app.deleteFlow(root.contextFlow)
    }
    WorkbenchDialog {
        id: nameDialog
        objectName: "flowNameDialog"
        title: root.nameOperation === FlowCanvas.NameTarget.Node ? "节点备注" : "流程名称"
        positiveButtonEnabled: app.workspaceEnabled && root.nameDraft.trim().length > 0
        contentDelegate: Component {
            WorkbenchTextField {
                text: root.nameDraft
                implicitHeight: 44
                onTextEdited: root.nameDraft = text
                Component.onCompleted: {
                    forceActiveFocus();
                    selectAll();
                }
            }
        }
        onPositiveClicked: {
            if (root.nameOperation === FlowCanvas.NameTarget.Node)
                app.renameNode(root.contextNode, root.nameDraft);
            else
                app.renameFlow(root.contextFlow, root.nameDraft);
        }
    }
}
