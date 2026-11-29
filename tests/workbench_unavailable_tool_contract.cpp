#include "TestPythonConfiguration.h"
#include "WorkbenchFixtures.h"
#include "ui/AppController.h"
#include "ui/OutputModel.h"
#include "ui/UiTypes.h"
#include "ui/ToolTreeModel.h"

#include <QAbstractItemModel>
#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QTest>
#include <algorithm>
#include <cassert>
#include <filesystem>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <quickui/Color.h>


using namespace visionrt;

namespace {
void require(bool condition, const char *message)
{
    if (!condition)
        throw std::runtime_error(message);
}

QVariantMap findDefinition(const QVariantList &definitions, const QString &id)
{
    for (const auto &item : definitions)
    {
        const auto map = item.toMap();
        if (map.value("id").toString() == id)
            return map;
    }
    return {};
}

QModelIndex findToolIndex(QAbstractItemModel *model, const QString &id, const QModelIndex &parent = {})
{
    for (int row = 0; row < model->rowCount(parent); ++row)
    {
        const auto index = model->index(row, 0, parent);
        if (model->data(index, ToolTreeModel::ToolIdRole).toString() == id)
            return index;
        if (const auto nested = findToolIndex(model, id, index); nested.isValid())
            return nested;
    }
    return {};
}

QQuickItem *findItem(QQuickItem *parent, const QString &name)
{
    for (auto *child : parent->childItems())
    {
        if (child->objectName() == name)
            return child;
        if (auto *found = findItem(child, name))
            return found;
    }
    return nullptr;
}

void collectDelegates(QQuickItem *parent, QList<QQuickItem *> &result)
{
    for (auto *child : parent->childItems())
    {
        if (QString(child->metaObject()->className()).contains("ToolTreeDelegate"))
            result.push_back(child);
        collectDelegates(child, result);
    }
}

QQuickItem *delegateWithTool(QQuickItem *tree, const QString &toolId)
{
    QList<QQuickItem *> delegates;
    collectDelegates(tree, delegates);
    for (auto *delegate : delegates)
        if (delegate->property("toolId").toString() == toolId)
            return delegate;
    return nullptr;
}

QList<QQuickItem *> categories(QQuickItem *tree)
{
    QList<QQuickItem *> result;
    QList<QQuickItem *> delegates;
    collectDelegates(tree, delegates);
    for (auto *delegate : delegates)
        if (delegate->property("hasChildren").toBool() && delegate->property("depth").toInt() == 0)
            result.push_back(delegate);
    return result;
}

void clickItem(QQuickWindow &window, QQuickItem *item)
{
    require(item && item->isVisible(), "tool tree click target is not visible");
    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier,
                      item->mapToScene(item->boundingRect().center()).toPoint());
}
}

int main(int argc, char **argv)
try
{
    // R50: the host runs Python only on an interpreter someone selected.
    testsupport::useBuildInterpreter();
    QGuiApplication application(argc, argv);
    registerUiTypes();
    testing::WorkbenchInstallation installation;
    const auto package = std::filesystem::path(installation.directory().toStdWString()) / "tools-package";
    const auto script  = package / "python/custom/examples/hello_function/tool.py";
    assert(std::filesystem::is_regular_file(script));

    AppController controller(1, installation.directory());
    require(QTest::qWaitFor([&] { return !controller.busy() && !controller.toolDefinitions().isEmpty(); }, 5000),
            "tool catalog did not become ready");
    controller.addNode(QStringLiteral("HelloFunction"), 0, 0);
    require(QTest::qWaitFor([&] { return !controller.busy() && controller.nodes().size() == 1; }, 5000),
            "available Python tool was not added before removal");
    const auto nodeId = controller.nodes().first().toMap().value("id").toString();
    controller.copyNodes(QVariantList{nodeId});
    require(controller.canPaste(), "copied node was not retained");

    assert(std::filesystem::remove(script));
    controller.refreshPython();
    require(QTest::qWaitFor(
                [&]
                {
                    const auto current = findDefinition(controller.toolDefinitions(), QStringLiteral("HelloFunction"));
                    return !controller.busy() && !current.isEmpty() && current.value("available").toBool() == false;
                },
                5000),
            "missing-script Python declaration was not retained as unavailable");
    const auto roi = findDefinition(controller.toolDefinitions(), QStringLiteral("HelloFunction"));
    require(roi.value("available").toBool() == false, "missing-script Python tool was reported available");
    const auto index = findToolIndex(controller.toolModel(), QStringLiteral("HelloFunction"));
    require(index.isValid(), "missing-script Python declaration disappeared from the tool tree");
    require(controller.toolModel()->data(index, ToolTreeModel::AvailableRole).toBool() == false,
            "tool tree did not mark the missing-script Python tool unavailable");
    require((controller.toolModel()->flags(index) & Qt::ItemIsDragEnabled) != 0,
            "tool was not draggable in the tool model");
    require(controller.toolModel()->data(index, ToolTreeModel::StatusRole).toString().contains(
                QStringLiteral("Python 脚本缺失")),
            "tool tree did not retain the unavailable diagnostic");
    const auto diagnostics = controller.diagnostics();
    require(std::any_of(diagnostics.begin(), diagnostics.end(),
                        [](const QString &message) { return message.contains(QStringLiteral("Python 脚本缺失")); }),
            "missing-script diagnosis was not retained");
    require(controller.nodes().size() == 1, "refresh removed the existing node");

    controller.selectNode(nodeId);
    auto *outputModel = qobject_cast<OutputModel *>(controller.outputModel());
    require(outputModel && isMissing(outputModel->capture(kStatusCodePort)->value)
                && isMissing(outputModel->capture(kStatusMessagePort)->value),
            "unexecuted missing tool must keep output status blank before running");
    controller.runNode();
    require(QTest::qWaitFor([&] { return !controller.busy(); }, 5000),
            "running missing tool did not finish");
    require(outputModel->capture(kStatusCodePort)
                && std::get<std::int32_t>(outputModel->capture(kStatusCodePort)->value) != 0
                && outputModel->get(1).value("preview").toString().contains(QStringLiteral("Python 脚本缺失")),
            "running missing tool did not populate status code and message in OutputModel");

    controller.pasteNodes(0, 0);
    require(QTest::qWaitFor([&] { return !controller.busy() && controller.nodes().size() == 2; }, 5000),
            "clipboard node was not pasted into the flow");

    controller.addNode(QStringLiteral("HelloFunction"), 0, 0);
    require(QTest::qWaitFor([&] { return !controller.busy() && controller.nodes().size() == 3; }, 5000),
            ("unavailable tool was not added to the flow: " + controller.diagnostic().toStdString()).c_str());

    controller.addNode(QStringLiteral("ReadImage"), 0, 0);
    require(QTest::qWaitFor([&] { return !controller.busy() && controller.nodes().size() == 4; }, 5000),
            ("available tool was not added: " + controller.diagnostic().toStdString()).c_str());

    controller.filterTools(QStringLiteral("函数示例"));
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
    QQmlEngine engine;
    quickui::QuiColor::getInstance()->setThemeMode(quickui::QuiColor::Light);
    engine.addImportPath(QStringLiteral(VISIONRT_BINARY_DIR "/qml"));
    engine.rootContext()->setContextProperty("app", &controller);
    QQmlComponent component(&engine,
                            QUrl::fromLocalFile(QStringLiteral(VISIONRT_SOURCE_DIR "/src/ui/qml/ToolLibrary.qml")));
    std::unique_ptr<QObject> owner(component.create());
    if (!owner)
        throw std::runtime_error(component.errorString().toStdString());
    auto *library = qobject_cast<QQuickItem *>(owner.get());
    require(library, "tool library root is not an item");
    library->setProperty("expanded", true);
    QQuickWindow window;
    window.resize(360, 640);
    library->setParentItem(window.contentItem());
    library->setSize(QSizeF(360, 640));
    window.show();
    require(QTest::qWaitForWindowExposed(&window), "tool library window was not exposed");
    window.requestActivate();
    require(QTest::qWaitForWindowActive(&window), "tool library window was not activated");
    auto *tree = findItem(library, "toolTree");
    require(tree, "tool tree is missing");
    require(QTest::qWaitFor([&] { return !categories(tree).isEmpty(); }, 3000),
            "filtered tool tree category did not lay out");
    QMetaObject::invokeMethod(tree, "allExpand");
    for (int pass = 0; pass < 3; ++pass)
    {
        QList<QQuickItem *> delegates;
        collectDelegates(tree, delegates);
        for (auto *delegate : delegates)
            if (delegate->property("hasChildren").toBool() && !delegate->property("expanded").toBool())
                clickItem(window, delegate);
        QCoreApplication::processEvents();
        QTest::qWait(50);
    }
    require(QTest::qWaitFor([&] { return delegateWithTool(tree, QStringLiteral("HelloFunction")) != nullptr; }, 3000),
            "unavailable tool delegate was not laid out");
    auto *delegate = delegateWithTool(tree, QStringLiteral("HelloFunction"));
    require(library->property("selectedTool").toString().isEmpty(), "tool was selected before click");
    clickItem(window, delegate);
    QCoreApplication::processEvents();
    require(library->property("selectedTool").toString() == QStringLiteral("HelloFunction"),
            "tool was not chosen by click");

    const auto savedPath = std::filesystem::path(installation.directory().toStdWString()) / "unavailable.vrtapp";
    require(controller.save(QString::fromStdWString(savedPath.wstring())), "project with unavailable tool was not saved");
    controller.requestOpen(QString::fromStdWString(savedPath.wstring()));
    require(QTest::qWaitFor([&] { return !controller.busy() && controller.nodes().size() == 4; }, 5000),
            "project with unavailable tool was not reopened");
    const auto reopenedRoi = findDefinition(controller.toolDefinitions(), QStringLiteral("HelloFunction"));
    require(!reopenedRoi.isEmpty() && reopenedRoi.value("available").toBool() == false,
            "reopened unavailable tool lost its diagnostic state");
    std::cout << "Unavailable Python declarations stay diagnostic-only; available tools remain addable\n";
    return 0;
}
catch (const std::exception &error)
{
    std::cerr << error.what() << '\n';
    return 1;
}
