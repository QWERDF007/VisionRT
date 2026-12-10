#include "core/ProjectEditor.h"
#include "ui/UiState.h"
#include "ui/AppController.h"
#include "ui/NodeListModel.h"
#include "WorkbenchFixtures.h"
#include "ui/UiTypes.h"
#include <quickui/Color.h>

#include <QAbstractItemModelTester>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QImage>
#include <QJSValue>
#include <QLineF>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <limits>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace {
// test.plugin.counter declares 步长 as input 1 and 计数 as output 2.
constexpr visionrt::PortId kCounterStepInput   = 1;
constexpr visionrt::PortId kCounterCountOutput = 2;
} // namespace


void flowCanvasContract()
{
    const auto require = [](bool condition, const char *message)
    {
        if (!condition)
            throw std::runtime_error(message);
    };
    visionrt::testing::WorkbenchInstallation installation;
    visionrt::AppController                  app(1, installation.directory());
    require(QTest::qWaitFor([&] { return !app.busy(); }, 5000), "canvas catalog did not become ready");
    QQmlEngine engine;
    quickui::QuiColor::getInstance()->setThemeMode(quickui::QuiColor::Light);
    engine.addImportPath(QStringLiteral(VISIONRT_BINARY_DIR "/qml"));
    engine.rootContext()->setContextProperty("app", &app);
    QQmlComponent component(&engine, QUrl::fromLocalFile(QStringLiteral(VISIONRT_SOURCE_DIR "/src/ui/qml/FlowCanvas.qml")));
    std::unique_ptr<QObject> owner(component.create());
    if (!owner)
        throw std::runtime_error(component.errorString().toStdString());
    auto *canvas = qobject_cast<QQuickItem *>(owner.get());
    require(canvas != nullptr, "canvas root is not an item");
    QQuickWindow window;
    window.resize(960, 640);
    canvas->setParentItem(window.contentItem());
    canvas->setSize(QSizeF(960, 640));
    window.show();
    require(QTest::qWaitForWindowExposed(&window), "canvas window was not exposed");
    auto findItem = [](auto &&self, QQuickItem *parent, const QString &name) -> QQuickItem *
    {
        for (auto *child : parent->childItems())
        {
            if (child->objectName() == name)
                return child;
            if (auto *found = self(self, child, name))
                return found;
        }
        return nullptr;
    };
    auto *surface = findItem(findItem, canvas, QStringLiteral("flowSurface"));
    require(surface != nullptr, "canvas surface is missing");
    app.requestOpen(visionrt::testing::copyProjectFixture(VISIONRT_SOURCE_DIR, installation.directory(), u8"Python图像统计.vrtapp"));
    app.resolveUnsaved(visionrt::UnsavedDecision::Discard);
    if (!QTest::qWaitFor([&] { return !app.busy() && app.nodes().size() == 5; }, 5000))
        throw std::runtime_error("canvas did not open the real example project: " + app.diagnostic().toStdString()
                                 + "; nodes=" + std::to_string(app.nodes().size()));
    bool readable = true;
    const auto allVisible = [&]
    {
        for (const auto &value : app.nodes())
        {
            const auto id = value.toMap().value("id").toString();
            auto *item = findItem(findItem, canvas, QStringLiteral("flowNode_") + id);
            if (!item || !item->isVisible())
                return false;
            const auto bounds = item->mapRectToItem(surface, item->boundingRect());
            if (bounds.width() <= 0 || bounds.height() <= 0 || (readable && bounds.width() < 70)
                || !surface->boundingRect().adjusted(1, 1, -1, -1).contains(bounds))
                return false;
        }
        return true;
    };
    require(QTest::qWaitFor(allVisible, 1000), "opening the real example leaves nodes outside the visible canvas or unreadable");

    // The canvas consumes the node model, so the model protocol is verified here instead of in a
    // separate harness. Qt's tester checks the row/role notification protocol.
    auto *nodeModel = qobject_cast<QAbstractListModel *>(app.nodeListModel());
    require(nodeModel != nullptr, "node list model is missing");
    QAbstractItemModelTester modelTester(nodeModel, QAbstractItemModelTester::FailureReportingMode::QtTest);
    require(nodeModel->rowCount() == static_cast<int>(app.nodes().size()),
            "node model row count disagrees with the nodes view");
    require(nodeModel->data(nodeModel->index(0), visionrt::NodeListModel::NodeIdRole).toString()
                == app.nodes().first().toMap().value("id").toString(),
            "node model does not expose the node id as its first role");
    QSignalSpy rowChanged(nodeModel, &QAbstractItemModel::dataChanged);
    QVariantList ids;
    for (const auto &value : app.nodes())
        ids.push_back(value.toMap().value("id"));
    require(app.moveNodes({QStringLiteral("2")}, -2, 0), "cannot place routing obstacle between bound nodes");
    require(!rowChanged.isEmpty(), "moving a node did not report a model change");
    const auto movedRoles = rowChanged.last().at(2).value<QList<int>>();
    require(movedRoles.contains(visionrt::NodeListModel::PosXRole) || movedRoles.contains(visionrt::NodeListModel::PosYRole),
            "moving a node did not report the position roles");
    QTest::qWait(50);
    const auto rowHeight = canvas->property("cellHeight").toDouble();
    QQuickItem *bypass = nullptr;
    QList<QQuickItem *> pending{surface};
    while (!pending.isEmpty())
    {
        auto *candidate = pending.takeLast();
        if (candidate->property("sourceX").isValid() && candidate->property("targetX").isValid()
            && candidate->property("sourceX").toDouble() == 80
            && candidate->property("sourceY").toDouble() == 64
            && candidate->property("targetX").toDouble() == 80
            && candidate->property("targetY").toDouble() == 2 * rowHeight)
            bypass = candidate;
        pending.append(candidate->childItems());
    }
    require(bypass != nullptr, "reader-to-crop wire is missing from the real canvas");
    const auto readRoute = [](QQuickItem *wire)
    {
        const auto value = wire->property("route");
        return value.metaType() == QMetaType::fromType<QJSValue>()
                   ? value.value<QJSValue>().toVariant().toList() : value.toList();
    };
    const auto route = readRoute(bypass);
    require(route.size() >= 4, "canvas wire has no obstacle-avoiding path");
    // Wires leaving the same source port share their first pixels, so the longest segment is not
    // necessarily the wire's own: the topmost wire receives the click. Take the stretch with the
    // most clearance from every other wire instead.
    const auto clearance = [&](const QPointF &point)
    {
        double nearest = std::numeric_limits<double>::max();
        QList<QQuickItem *> items{canvas};
        while (!items.isEmpty())
        {
            auto *item = items.takeLast();
            if (item != bypass && item->objectName().startsWith(QStringLiteral("flowWire_")))
            {
                const auto points = readRoute(item);
                for (qsizetype index = 1; index < points.size(); ++index)
                {
                    const QPointF start  = points[index - 1].toPointF();
                    const QPointF finish = points[index].toPointF();
                    const QPointF span   = finish - start;
                    const double  length = span.x() * span.x() + span.y() * span.y();
                    const double  t      = length <= 0 ? 0.0
                                                       : std::clamp(((point.x() - start.x()) * span.x()
                                                                     + (point.y() - start.y()) * span.y())
                                                                        / length,
                                                                    0.0, 1.0);
                    nearest = std::min(nearest, QLineF(point, start + span * t).length());
                }
            }
            items.append(item->childItems());
        }
        return nearest;
    };
    QPointF selectionPoint;
    double  bestClearance = -1;
    const auto obstacleBottom = rowHeight + 64;
    for (qsizetype index = 1; index < route.size(); ++index)
    {
        const auto start  = route[index - 1].toPointF();
        const auto finish = route[index].toPointF();
        require(start.x() == finish.x() || start.y() == finish.y(), "canvas route contains a diagonal segment");
        if (start.x() == finish.x() && start.x() > 0 && start.x() < 160)
            require(std::max(start.y(), finish.y()) <= rowHeight || std::min(start.y(), finish.y()) >= obstacleBottom,
                    "reader-to-crop wire crosses the intervening projection node");
        if (start.y() == finish.y() && start.y() > rowHeight && start.y() < obstacleBottom)
            require(std::max(start.x(), finish.x()) <= 0 || std::min(start.x(), finish.x()) >= 160,
                    "reader-to-crop wire crosses the intervening projection node");
        const auto middle   = (start + finish) / 2;
        const auto distance = clearance(middle);
        if (distance > bestClearance)
        {
            bestClearance  = distance;
            selectionPoint = middle;
        }
    }
    require(bestClearance > 10, "no part of the reader-to-crop wire is clear of every other wire");
    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, bypass->mapToScene(selectionPoint).toPoint());
    require(QTest::qWaitFor([&] { return canvas->property("selectedWire").toString() == QStringLiteral("1:3"); }, 500),
            "clicking a routed wire does not select its actual source/target relationship");
    auto *details = findItem(findItem, canvas, QStringLiteral("wireRelations"));
    require(details && details->isVisible(), "selected wire does not show its port relationships");
    require(window.grabWindow().save(QStringLiteral(VISIONRT_BINARY_DIR "/evidence/workbench_wire_routing.png")),
            "cannot save selected obstacle-avoiding wire evidence");
    app.selectNode(QStringLiteral("1"));
    require(!details->isVisible() && canvas->property("selectedWire").toString().isEmpty(),
            "selecting a node leaves stale wire relationship details visible");
    app.selectNode(QStringLiteral("3"));
    auto *obstacle = findItem(findItem, canvas, QStringLiteral("flowNode_2"));
    require(obstacle != nullptr, "routing obstacle delegate disappeared");
    const auto columnWidth = canvas->property("cellWidth").toDouble();
    const auto center = obstacle->mapToScene(obstacle->boundingRect().center()).toPoint();
    const auto finish = center + QPoint(qRound(columnWidth * canvas->property("zoom").toDouble()), 0);
    QTest::mousePress(&window, Qt::LeftButton, Qt::NoModifier, center);
    QSignalSpy routingChanges(canvas, SIGNAL(routedWiresChanged()));
    require(routingChanges.isValid(), "canvas routing publication signal is missing");
    for (int offset = 1; offset <= 4; ++offset)
    {
        const auto dragPoint
            = surface->mapFromScene(center + QPointF(columnWidth * canvas->property("zoom").toDouble() * offset, 0));
        require(QMetaObject::invokeMethod(canvas, "updateGesture", Q_ARG(QVariant, dragPoint)),
                "canvas drag update is missing");
    }
    std::cout << "[Routing burst] publications before release: " << routingChanges.size() << std::endl;
    require(routingChanges.isEmpty(), "ghost drag preview unexpectedly recomputed routes before release");
    QTest::mouseMove(&window, finish, 30);
    QTest::qWait(30);
    QTest::mouseRelease(&window, Qt::LeftButton, Qt::NoModifier, finish);
    require(QTest::qWaitFor([&] { return routingChanges.size() == 1; }, 1000),
            "releasing obstacle drag did not publish exactly one reroute");
    auto *movingWire = findItem(findItem, canvas, QStringLiteral("flowWire_1_3"));
    require(movingWire != nullptr && readRoute(movingWire) != route,
            "moving an intervening node does not reroute the existing reader-to-crop wire");
    const auto afterDrag = app.nodes()[1].toMap();
    require(afterDrag.value("id").toString() == QStringLiteral("2") && afterDrag.value("x").toInt() == 1
                && afterDrag.value("y").toInt() == 1,
            "routing obstacle drag did not commit its actual grid position");
    auto *zoomedWire = findItem(findItem, canvas, QStringLiteral("flowWire_1_3"));
    require(zoomedWire != nullptr, "dragging an obstacle disconnected an unrelated input");
    const auto unscaledRoute = readRoute(zoomedWire);
    const auto originalZoom = canvas->property("zoom").toDouble();
    canvas->setProperty("zoom", originalZoom * 1.1);
    QTest::qWait(30);
    zoomedWire = findItem(findItem, canvas, QStringLiteral("flowWire_1_3"));
    require(zoomedWire != nullptr && readRoute(zoomedWire) == unscaledRoute,
            "canvas zoom changes the world-coordinate wire path");
    canvas->setProperty("zoom", originalZoom);
    // Dragging node 2 shows ghost preview while original node stays at origin;
    // invalid hierarchy turns preview orange and prompts confirmation dialog on release.
    auto *node2 = findItem(findItem, canvas, QStringLiteral("flowNode_2"));
    require(node2 != nullptr, "node 2 missing before drag preview check");
    const auto node2BeforePos = app.nodePosition(QStringLiteral("2"));
    const auto node2Start = node2->mapToScene(node2->boundingRect().center()).toPoint();
    QTest::mousePress(&window, Qt::LeftButton, Qt::NoModifier, node2Start);
    const auto readPreview = [&]
    {
        const auto v = canvas->property("dragPreview");
        return v.metaType() == QMetaType::fromType<QJSValue>() ? v.value<QJSValue>().toVariant().toMap() : v.toMap();
    };
    const auto validRight = surface->mapFromScene(node2Start + QPointF(columnWidth * originalZoom, 0));
    require(QMetaObject::invokeMethod(canvas, "updateGesture", Q_ARG(QVariant, validRight)),
            "valid drag preview update failed");
    {
        const auto preview = readPreview();
        require(preview.value("active").toBool() && preview.value("valid").toBool() && !preview.value("warning").toBool(),
                "valid adjacent drag did not activate blue ghost preview");
        require(qFuzzyCompare(node2->x(), node2BeforePos.x() * columnWidth),
                "original node moved during ghost preview");
    }
    // Dragging onto row of upstream node 1 (y = -1) shows orange warning preview
    const auto invalidUpper = surface->mapFromScene(node2Start + QPointF(0, -rowHeight * originalZoom));
    require(QMetaObject::invokeMethod(canvas, "updateGesture", Q_ARG(QVariant, invalidUpper)),
            "hierarchy warning drag update failed");
    {
        const auto preview = readPreview();
        require(preview.value("active").toBool() && preview.value("warning").toBool()
                    && preview.value("brokenCount").toInt() > 0,
                "hierarchy-violating drag did not activate orange warning preview");
    }
    QTest::mouseMove(&window, (node2Start + QPointF(0, -rowHeight * originalZoom)).toPoint(), 20);
    QTest::mouseRelease(&window, Qt::LeftButton, Qt::NoModifier,
                        (node2Start + QPointF(0, -rowHeight * originalZoom)).toPoint());
    auto *confirmDialog = canvas->findChild<QObject *>(QStringLiteral("flowMoveConfirmDialog"));
    require(confirmDialog && QTest::qWaitFor([&] { return confirmDialog->property("visible").toBool(); }, 1000),
            "releasing orange warning drag did not open move confirmation dialog");
    auto *cancelBtn = confirmDialog->findChild<QQuickItem *>(QStringLiteral("negative_btn"));
    require(cancelBtn != nullptr, "move confirmation dialog negative button missing");
    QTest::mouseClick(cancelBtn->window() ? cancelBtn->window() : &window, Qt::LeftButton, Qt::NoModifier,
                      cancelBtn->mapToScene(cancelBtn->boundingRect().center()).toPoint());
    require(QTest::qWaitFor([&] { return !confirmDialog->property("visible").toBool(); }, 1000),
            "move confirmation dialog did not close on negative click");
    require(app.nodePosition(QStringLiteral("2")) == node2BeforePos,
            "canceling move confirmation still moved the node");

    // Dragging an independent node into the 40px vertical gap above node 2 triggers InsertRow shift cleanly
    require(app.moveNodes({QStringLiteral("2")}, -1, 0), "cannot undo routing obstacle drag");
    const auto sampleToolId = app.nodes().first().toMap().value(QStringLiteral("toolId")).toString();
    const auto freeId = app.addNode(sampleToolId, 1, 2);
    require(!freeId.isEmpty(), "cannot add temporary node for gap InsertRow test");
    require(QTest::qWaitFor([&] {
        return !app.busy() && app.workspaceEnabled()
            && findItem(findItem, canvas, QStringLiteral("flowNode_") + freeId) != nullptr;
    }, 5000), "temporary node delegate did not become ready");
    auto *freeItem = findItem(findItem, canvas, QStringLiteral("flowNode_") + freeId);
    auto *node2ForGap = findItem(findItem, canvas, QStringLiteral("flowNode_2"));
    require(freeItem && node2ForGap, "gap test nodes missing");
    const auto node2BeforeGap = app.nodePosition(QStringLiteral("2"));
    const auto gapScene = node2ForGap->mapToScene(QPointF(80, -20)).toPoint();
    const auto freeScene = freeItem->mapToScene(freeItem->boundingRect().center()).toPoint();
    QTest::mousePress(&window, Qt::LeftButton, Qt::NoModifier, freeScene);
    require(QMetaObject::invokeMethod(canvas, "updateGesture", Q_ARG(QVariant, surface->mapFromScene(gapScene))),
            "gap insert drag preview update failed");
    const auto gapPreview = readPreview();
    require(gapPreview.value("active").toBool()
                && gapPreview.value("mode").toInt() == static_cast<int>(visionrt::GridPlacementMode::InsertRow),
            "dragging into vertical gap did not activate InsertRow preview");
    QTest::mouseMove(&window, gapScene, 20);
    QTest::mouseRelease(&window, Qt::LeftButton, Qt::NoModifier, gapScene);
    require(app.nodePosition(freeId).y() == node2BeforeGap.y()
                && app.nodePosition(QStringLiteral("2")).y() == node2BeforeGap.y() + 1,
            "InsertRow gap drop did not shift downstream node");
    app.deleteNodes({freeId});
    require(QTest::qWaitFor([&] { return !app.busy() && app.nodes().size() == 5; }, 5000),
            "cannot clean up temporary gap test node");
    require(app.moveNodes({QStringLiteral("2")}, 0, -1), "cannot restore node 2 row after gap test");
    require(app.moveNodes({QStringLiteral("2")}, 2, 0), "cannot restore routing obstacle");

    // Shift+Click selects rectangular grid range, Arrow keys navigate nodes, F2 opens rename dialog
    auto *node1 = findItem(findItem, canvas, QStringLiteral("flowNode_1"));
    auto *node3 = findItem(findItem, canvas, QStringLiteral("flowNode_3"));
    require(node1 && node3, "nodes 1 and 3 missing for keyboard/selection test");
    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, node1->mapToScene(node1->boundingRect().center()).toPoint());
    QTest::mouseClick(&window, Qt::LeftButton, Qt::ShiftModifier, node3->mapToScene(node3->boundingRect().center()).toPoint());
    require(canvas->property("selection").toStringList().size() >= 2,
            "Shift+Click did not select rectangular node range");
    surface->forceActiveFocus();
    QTest::keyClick(&window, Qt::Key_Down);
    require(canvas->property("selection").toStringList().size() == 1,
            "Arrow Down did not jump to single neighbor node");
    QTest::keyClick(&window, Qt::Key_F2);
    auto *nameDialog = canvas->findChild<QObject *>(QStringLiteral("flowNameDialog"));
    require(nameDialog && QTest::qWaitFor([&] { return nameDialog->property("visible").toBool(); }, 1000),
            "F2 did not open node rename dialog");
    QTest::keyClick(&window, Qt::Key_Escape);
    require(QTest::qWaitFor([&] { return !nameDialog->property("visible").toBool(); }, 1000),
            "Escape did not close node rename dialog");

    // Re-test warning move confirm -> accept disconnects broken upstream wire and moves node
    require(QTest::qWaitFor([&] { return !app.busy() && app.workspaceEnabled(); }, 2000),
            "workspace did not become ready before disconnect confirm check");
    auto *node3Item = findItem(findItem, canvas, QStringLiteral("flowNode_3"));
    require(node3Item != nullptr, "node 3 missing before disconnect confirm check");
    const auto wiresBeforeDisconnect = app.wires().size();
    const auto node3Pos = app.nodePosition(QStringLiteral("3"));
    const auto node3Center = node3Item->mapToScene(node3Item->boundingRect().center()).toPoint();
    const auto node3Above = node3Center + QPoint(qRound(columnWidth * originalZoom), qRound(-node3Pos.y() * rowHeight * originalZoom));
    QTest::mousePress(&window, Qt::LeftButton, Qt::NoModifier, node3Center);
    require(QMetaObject::invokeMethod(canvas, "updateGesture", Q_ARG(QVariant, surface->mapFromScene(node3Above))),
            "node 3 warning drag update failed");
    QTest::mouseMove(&window, node3Above, 20);
    QTest::mouseRelease(&window, Qt::LeftButton, Qt::NoModifier, node3Above);
    require(QTest::qWaitFor([&] { return confirmDialog->property("visible").toBool(); }, 1000),
            "dragging node 3 above upstream did not open confirmation dialog");
    auto *acceptBtn = confirmDialog->findChild<QQuickItem *>(QStringLiteral("positive_btn"));
    require(acceptBtn != nullptr, "move confirmation dialog positive button missing");
    QTest::mouseClick(acceptBtn->window() ? acceptBtn->window() : &window, Qt::LeftButton, Qt::NoModifier,
                      acceptBtn->mapToScene(acceptBtn->boundingRect().center()).toPoint());
    require(QTest::qWaitFor([&] { return !confirmDialog->property("visible").toBool(); }, 1000),
            "move confirmation dialog did not close on positive click");
    require(app.nodePosition(QStringLiteral("3")) != node3Pos && app.wires().size() < wiresBeforeDisconnect,
            "accepting move confirmation did not move node and disconnect broken wire");
    require(app.diagnostic().isEmpty(), "confirmed disconnect move emitted an unexpected diagnostic");
    readable = false;
    require(app.moveNodes({ids.front()}, -1000, -1000), "cannot spread canvas fixture");
    require(QMetaObject::invokeMethod(canvas, "fit"), "canvas fit action is missing");
    require(QTest::qWaitFor(allVisible, 1000), "fit clips nodes in a widely spaced flow");
    require(app.moveNodes({ids.front()}, 1000, 1000), "cannot restore canvas fixture spacing");
    for (const auto offset : {QPoint(1000, 1000), QPoint(-2000, -2000)})
    {
        require(app.moveNodes(ids, offset.x(), offset.y()), "cannot translate canvas fixture");
        require(QMetaObject::invokeMethod(canvas, "fit"), "canvas fit action is missing");
        require(QTest::qWaitFor(allVisible, 1000), "fit depends on the sign or offset of node coordinates");
    }
    require(window.grabWindow().save(QStringLiteral(VISIONRT_BINARY_DIR "/evidence/workbench_project_fit.png")),
            "cannot save fitted canvas evidence");
    const auto currentRoutes = [&]
    {
        const auto value = canvas->property("routedWires");
        return value.metaType() == QMetaType::fromType<QJSValue>() ? value.value<QJSValue>().toVariant().toList()
                                                                   : value.toList();
    };
    const auto originalFlow = app.currentFlow();
    app.addFlow(QStringLiteral("路由切换"));
    require(QTest::qWaitFor([&] { return !app.busy(); }, 5000), "alternate flow did not become ready");
    const auto alternateFlow = app.currentFlow();
    require(alternateFlow != originalFlow, "alternate routing flow was not created");
    app.selectFlow(originalFlow);
    require(QTest::qWaitFor([&] { return currentRoutes().size() == app.wires().size() && !currentRoutes().isEmpty(); },
                            1000),
            "original flow did not restore its routes");
    obstacle = findItem(findItem, canvas, QStringLiteral("flowNode_2"));
    require(obstacle != nullptr, "flow-switch drag fixture is missing");
    const auto switchingStart = obstacle->mapToScene(obstacle->boundingRect().center()).toPoint();
    QTest::mousePress(&window, Qt::LeftButton, Qt::NoModifier, switchingStart);
    require(QMetaObject::invokeMethod(
                canvas, "updateGesture",
                Q_ARG(QVariant,
                      surface->mapFromScene(switchingStart
                                            + QPointF(columnWidth * canvas->property("zoom").toDouble(), 0)))),
            "flow switch drag update is missing");
    require(canvas->property("dragPreview").toMap().value("active").toBool(),
            "flow switch did not interrupt a pending node drag");
    app.selectFlow(alternateFlow);
    QTest::mouseRelease(&window, Qt::LeftButton, Qt::NoModifier, switchingStart);
    require(QTest::qWaitFor([&] { return currentRoutes().isEmpty(); }, 1000),
            "queued geometry from the old flow was published into the empty flow");
    app.selectFlow(originalFlow);
    require(QTest::qWaitFor([&] { return !currentRoutes().isEmpty(); }, 1000), "returning flow lost its routes");
    obstacle = findItem(findItem, canvas, QStringLiteral("flowNode_2"));
    require(obstacle != nullptr, "delete-during-drag fixture is missing");
    const auto deletionStart = obstacle->mapToScene(obstacle->boundingRect().center()).toPoint();
    QTest::mousePress(&window, Qt::LeftButton, Qt::NoModifier, deletionStart);
    require(QMetaObject::invokeMethod(
                canvas, "updateGesture",
                Q_ARG(QVariant,
                      surface->mapFromScene(deletionStart
                                            + QPointF(columnWidth * canvas->property("zoom").toDouble(), 0)))),
            "delete drag update is missing");
    require(canvas->property("dragPreview").toMap().value("active").toBool(),
            "deletion did not interrupt a pending node drag");
    app.deleteNodes({QStringLiteral("2")});
    QTest::mouseRelease(&window, Qt::LeftButton, Qt::NoModifier, deletionStart);
    require(QTest::qWaitFor(
                [&]
                {
                    if (app.busy() || app.nodes().size() != 4 || currentRoutes().size() != app.wires().size())
                        return false;
                    for (const auto &entry : currentRoutes())
                        if (entry.toMap().value("source").toString() == "2"
                            || entry.toMap().value("target").toString() == "2")
                            return false;
                    return true;
                },
                5000),
            "queued geometry restored a deleted node's routes");
    QTest::qWait(50);
    require(currentRoutes().size() == app.wires().size(), "obsolete route publication overwrote the current graph");
    std::cout << "[Canvas Contract Passed] Fit, coalesced drag, final endpoints, flow switch and pending deletion "
                 "verified.\n";
}
