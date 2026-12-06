#include "log/LogService.h"
#include "ui/AppController.h"
#include "WorkbenchFixtures.h"
#include "core/ProjectArchive.h"
#include "ui/ImageViewport.h"
#include "ui/OutputModel.h"
#include "ui/UiTypes.h"
#include "ImageFixtures.h"
#include <quickui/Color.h>
#include <quickui/Font.h>

#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QClipboard>
#include <QDesktopServices>
#include <QFile>
#include <QDir>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QTest>
#include <QTemporaryDir>
#include <iostream>
#include <stdexcept>


class DocumentationBrowser final : public QObject
{
    Q_OBJECT
public:
    QUrl received;
public slots:
    void open(const QUrl &url) { received = url; }
};

void startupProjectContract()
{
    const auto require = [](bool condition, const std::string &message)
    {
        if (!condition)
            throw std::runtime_error(message);
    };
    qmlRegisterType<visionrt::ImageViewport>("VisionRT.View", 1, 0, "ImageViewport");
    visionrt::registerUiTypes();
    for (const bool projectReadyBeforeWindow : {false, true})
    {
        visionrt::testing::WorkbenchInstallation installation;
        visionrt::AppController                  app(1, installation.directory());
        require(QTest::qWaitFor([&] { return !app.busy(); }, 20000), "startup catalog did not become ready");
        app.requestOpen(visionrt::testing::copyProjectFixture(VISIONRT_SOURCE_DIR, installation.directory(), u8"Python图像统计.vrtapp"));
        app.resolveUnsaved(visionrt::UnsavedDecision::Discard);
        if (projectReadyBeforeWindow)
            require(QTest::qWaitFor([&] { return !app.busy() && app.nodes().size() == 5; }, 20000),
                    "preloaded startup project did not become ready");

        QQmlApplicationEngine engine;
        engine.addImportPath(QStringLiteral(VISIONRT_BINARY_DIR "/qml"));
        engine.rootContext()->setContextProperty("app", &app);
        engine.rootContext()->setContextProperty("demoMenu", false);
        engine.rootContext()->setContextProperty("demoSelect", false);
        engine.load(QUrl::fromLocalFile(QStringLiteral(VISIONRT_SOURCE_DIR "/src/ui/qml/Main.qml")));
        require(!engine.rootObjects().isEmpty(), "startup Main.qml did not load");
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        require(window && QTest::qWaitForWindowExposed(window), "startup main window was not exposed");
        require(QTest::qWaitFor([&] { return !app.busy() && app.nodes().size() == 5; }, 20000),
                "startup main window did not receive the real project");

        int projectDialogs = 0;
        for (auto *dialog : window->findChildren<QObject *>())
        {
            if (!dialog->property("nameFilters").isValid())
                continue;
            const auto title = dialog->property("title").toString();
            if (title != QStringLiteral("打开工程") && title != QStringLiteral("打开示例")
                && title != QStringLiteral("保存工程"))
                continue;
            require(dialog->property("nameFilters").toStringList()
                        == QStringList{QStringLiteral("VisionRT 工程 (*.vrtapp)")},
                    "project dialogs must offer the .vrtapp project format");
            if (title == QStringLiteral("保存工程"))
                require(dialog->property("defaultSuffix").toString() == QStringLiteral("vrtapp"),
                        "saving without an extension must append only .vrtapp");
            ++projectDialogs;
        }
        require(projectDialogs == 3, "open, example and save project dialogs must all be available");

        // Verify recent projects submenu is configured directly as a child QuiMenu in fileMenu,
        // with subMenu correctly bound so the secondary expansion arrow and hover menu operate.
        auto *fileMenu = window->findChild<QObject *>(QStringLiteral("fileMenu"));
        auto *recentMenu = window->findChild<QObject *>(QStringLiteral("recentMenu"));
        require(fileMenu != nullptr, "fileMenu is missing from main window");
        require(recentMenu != nullptr, "recentMenu is missing from main window");
        require(recentMenu->property("title").toString() == QStringLiteral("最近打开工程"),
                "recentMenu title mismatch");
        require(recentMenu->property("enabled").toBool() == (app.recentProjects().size() > 0),
                "recentMenu enabled state mismatch with app.recentProjects");
        QQuickItem *recentItem = nullptr;
        const int menuCount = fileMenu->property("count").toInt();
        for (int i = 0; i < menuCount; ++i)
        {
            QQuickItem *it = nullptr;
            QMetaObject::invokeMethod(fileMenu, "itemAt", Qt::DirectConnection,
                                      Q_RETURN_ARG(QQuickItem *, it), Q_ARG(int, i));
            if (it && it->property("text").toString() == QStringLiteral("最近打开工程"))
            {
                recentItem = it;
                break;
            }
        }
        require(recentItem != nullptr, "fileMenu did not generate delegate item for recentMenu");
        require(recentItem->property("subMenu").value<QObject *>() == recentMenu,
                "recentItem subMenu does not point to recentMenu");
        const auto expectedHighlight = quickui::QuiColor::getInstance()->Highlight();
        const auto expectedBackground = quickui::QuiColor::getInstance()->Background();
        require(fileMenu->property("itemHoverColor").value<QColor>() == expectedHighlight
                    && recentMenu->property("itemHoverColor").value<QColor>() == expectedHighlight
                    && recentItem->property("hoverColor").value<QColor>() == expectedHighlight
                    && recentItem->property("normalColor").value<QColor>() == expectedBackground,
                "fileMenu/recentMenu did not apply Highlight hover color");
        if (!app.recentProjects().isEmpty())
        {
            QQuickItem *subItem = nullptr;
            QMetaObject::invokeMethod(recentMenu, "itemAt", Qt::DirectConnection,
                                      Q_RETURN_ARG(QQuickItem *, subItem), Q_ARG(int, 0));
            require(subItem != nullptr, "recentMenu did not generate item for recent project");
            require(subItem->property("hoverColor").value<QColor>() == expectedHighlight,
                    "recentMenu item did not inherit Highlight hover color");
            const QString itemText = subItem->property("text").toString();
            require(!itemText.isEmpty() && (itemText.contains('/') || itemText.contains('\\')),
                    "recent project item text is not a full path");
        }

        const auto findItem = [](auto &&self, QQuickItem *parent, const QString &name) -> QQuickItem *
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
        auto *docs = findItem(findItem, window->contentItem(), QStringLiteral("documentationButton"));
        auto *logs = findItem(findItem, window->contentItem(), QStringLiteral("logButton"));
        require(docs && logs && docs->mapToScene({}).x() < logs->mapToScene({}).x(), "manual must precede logs");
        auto *help = window->property("header").value<QObject *>()->property("helpMenuObject").value<QObject *>();
        require(help && help->property("count").toInt() == 1, "help menu must contain only About");
        QDir root(installation.directory());
        require(root.mkpath("doc"), "cannot make fixture manual");
        QFile manualFile(root.filePath("doc/index.html"));
        require(manualFile.open(QIODevice::WriteOnly), "cannot write fixture manual");
        manualFile.write("<html></html>");
        manualFile.close();
        DocumentationBrowser browser;
        QDesktopServices::setUrlHandler("file", &browser, "open");
        const auto point = docs->mapToScene(docs->boundingRect().center()).toPoint();
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, point);
        QDesktopServices::unsetUrlHandler("file");
        require(browser.received == QUrl::fromLocalFile(QFileInfo(manualFile).canonicalFilePath()), "manual click sent wrong URL");
        require(manualFile.remove(), "cannot remove fixture manual");
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, point);
        auto *error = window->findChild<QObject *>(QStringLiteral("documentationErrorDialog"));
        require(error && QTest::qWaitFor([&] { return error->property("visible").toBool(); })
                && error->property("message").toString() == QStringLiteral("说明文档不可用，请重新安装完整程序。"),
                "missing manual must explain recovery");
        QMetaObject::invokeMethod(error, "close");
        auto *canvas = findItem(findItem, window->contentItem(), QStringLiteral("flowCanvas"));
        require(canvas != nullptr, "startup flow canvas is missing");
        auto *surface = findItem(findItem, canvas, QStringLiteral("flowSurface"));
        require(surface != nullptr, "startup flow surface is missing");
        const auto allVisible = [&]
        {
            for (const auto &value : app.nodes())
            {
                const auto id = value.toMap().value("id").toString();
                auto *item = findItem(findItem, canvas, QStringLiteral("flowNode_") + id);
                if (!item || !item->isVisible())
                    return false;
                const auto bounds = item->mapRectToItem(surface, item->boundingRect());
                if (bounds.width() < 70 || bounds.height() <= 0
                    || !surface->boundingRect().adjusted(1, 1, -1, -1).contains(bounds))
                    return false;
            }
            return true;
        };
        const bool visible = QTest::qWaitFor(allVisible, 1500);
        const auto mode = projectReadyBeforeWindow ? "preloaded" : "pending";
        require(window->grabWindow().save(QStringLiteral(VISIONRT_BINARY_DIR "/evidence/startup_%1.png")
                                             .arg(QString::fromLatin1(mode))),
                "cannot save startup main-window evidence");
        if (!visible)
            throw std::runtime_error(std::string("Startup ") + mode + " project is clipped: viewport="
                                     + std::to_string(surface->width()) + "x" + std::to_string(surface->height())
                                     + "; zoom=" + std::to_string(canvas->property("zoom").toDouble())
                                     + "; pan=" + std::to_string(canvas->property("panX").toDouble()) + ","
                                     + std::to_string(canvas->property("panY").toDouble()));
        std::cout << "[Startup Contract Passed] " << mode << " project has five visible, readable nodes.\n";
        if (projectReadyBeforeWindow)
        {
            QTemporaryDir directory;
            require(directory.isValid(), "project diagnostic directory is unavailable");
            const auto badPath = directory.filePath(QStringLiteral("错误 工程.vrtapp"));
            visionrt::ProjectArchive::writeProgramJson(std::filesystem::path(badPath.toStdWString()), R"json({
  "format_version": 10,
  "project": {},
  "flows": {}
})json");
            const auto oldNodes   = app.nodes();
            const auto oldFlows   = app.flows();
            const auto oldTitle   = app.title();
            const auto beforeOpen = app.diagnostics().size();
            app.requestOpen(badPath);
            app.resolveUnsaved(visionrt::UnsavedDecision::Discard);
            require(QTest::qWaitFor([&] { return !app.busy() && app.diagnostics().size() > beforeOpen; }, 3000),
                    "project contract failure did not reach the application");
            const auto failure = QJsonDocument::fromJson(app.diagnosticsJson().toUtf8()).array().at(0).toObject();
            require(failure.value("code").toInt() == -2
                        && failure.value("message").toString().contains(QStringLiteral("flows 必须是数组"))
                        && failure.value("message").toString().contains(badPath)
                        && failure.value("detail").toString().isEmpty(),
                    "project contract reason was hidden behind an unrelated summary or exception detail");
            require(app.nodes() == oldNodes && app.flows() == oldFlows && app.title() == oldTitle,
                    "malformed project replaced the active project");
            // The precise rejection stays in the framework diagnostic and now reaches the log
            // window instead of a dedicated prompt dialog.
            require(window->findChild<QObject *>("applicationDiagnosticDialog") == nullptr,
                    "the removed project diagnostic dialog is still instantiated");
            require(window->findChild<QObject *>("logWindow") != nullptr,
                    "the project failure has no log surface");
            require(window->grabWindow().save(QStringLiteral(VISIONRT_BINARY_DIR "/evidence/project_load_failure.png")),
                    "cannot capture project failure diagnostic");
            const auto examplePath
                = visionrt::testing::copyProjectFixture(VISIONRT_SOURCE_DIR, installation.directory(), u8"Python图像统计.vrtapp");
            auto document
                = QJsonDocument::fromJson(
                      visionrt::ProjectArchive::readProgramJson(std::filesystem::path(examplePath.toStdWString())))
                      .object();
            auto projectFlows = document.value("flows").toArray();
            auto projectFlow  = projectFlows.at(0).toObject();
            auto projectNodes = projectFlow.value("nodes").toArray();
            auto configured   = projectNodes.at(0).toObject();
            require(configured.value("id").toString() == "1", "project warning node identity changed");
            // Ports are numeric: 图像数量 is input 5 of ReadImage (min 1).
            auto params = configured.value("params").toObject();
            auto inputs = params.value("inputs").toArray();
            for (qsizetype index = 0; index < inputs.size(); ++index)
            {
                auto binding = inputs[index].toObject();
                if (binding.value("port").toInt() != 5)
                    continue;
                binding.insert("value", 0);
                inputs[index] = binding;
            }
            params.insert("inputs", inputs);
            configured.insert("params", params);
            projectNodes[0] = configured;
            projectFlow.insert("nodes", projectNodes);
            projectFlows[0] = projectFlow;
            document.insert("flows", projectFlows);
            const auto warningPath = directory.filePath(QStringLiteral("越界 工程.vrtapp"));
            visionrt::ProjectArchive::writeProgramJson(std::filesystem::path(warningPath.toStdWString()),
                                                       QJsonDocument(document).toJson());
            app.requestOpen(warningPath);
            app.resolveUnsaved(visionrt::UnsavedDecision::Discard);
            const auto warningDiagnostic = [&]
            {
                for (const auto &entry : QJsonDocument::fromJson(app.diagnosticsJson().toUtf8()).array())
                    if (entry.toObject().value("storage_code") == "range_warning")
                        return entry.toObject();
                return QJsonObject{};
            };
            require(QTest::qWaitFor(
                        [&] { return !app.busy() && app.nodes().size() == 5 && !warningDiagnostic().isEmpty(); }, 5000),
                    "project warning load did not complete");
            const auto rangeWarning = warningDiagnostic();
            require(rangeWarning.value("flow_id") == "flow_1" && rangeWarning.value("node") == "1"
                        && rangeWarning.value("field") == QStringLiteral("端口 5")
                        && rangeWarning.value("message").toString().contains(QStringLiteral("已按声明收敛"))
                        && !rangeWarning.contains("code"),
                    "project warning lost its typed context or invented an execution status");
            app.selectNode("1");
            // The stored value is written back in its legal form: the row shows the clamped value
            // instead of a number the declaration rejects.
            bool clamped = false;
            for (const auto &parameter : app.parameters())
                if (parameter.toMap().value("id").toUInt() == 5u)
                    clamped = parameter.toMap().value("valueText") == "1";
            require(clamped, "loading a range warning did not write back the clamped value");
            const auto previous = app.diagnostics().size();
            app.addNode("test.unregistered", 0, 0);
            app.addNode("test.unregistered", 0, 0);
            require(app.diagnostics().size() == previous + 2, "same-text application events were deduplicated");
            require(app.diagnostic() == QStringLiteral("工具定义缺失：test.unregistered"),
                    "application diagnostics lost the known Chinese reason or stable tool ID");
            // The old prompt/JSON dialogs are gone; diagnostics stay in the in-memory buffer and
            // the single log window is the only surface that displays them.
            require(window->findChild<QObject *>("applicationDiagnosticDialog") == nullptr,
                    "the removed application diagnostic dialog is still instantiated");
            require(window->findChild<QObject *>("applicationDiagnosticJsonDialog") == nullptr,
                    "the removed application diagnostic JSON dialog is still instantiated");
            auto *logWindow = window->findChild<QObject *>("logWindow");
            require(logWindow != nullptr, "the log window is missing");
            require(!logWindow->property("visible").toBool(), "the log window must start hidden");
            require((logWindow->property("flags").toInt() & Qt::Dialog) == Qt::Dialog,
                    "the log window is not a dialog window");
            require(logWindow->property("modality").toInt() == Qt::NonModal,
                    "the log window must not be modal");
            require(logWindow->property("transientParent").value<QObject *>() == window,
                    "the log window is not transient for the main window");
            const auto findText = [](auto &&self, QQuickItem *parent, const QString &text) -> QQuickItem *
            {
                if (parent->isVisible() && parent->property("text").toString() == text)
                    return parent;
                for (auto *child : parent->childItems())
                    if (auto *found = self(self, child, text))
                        return found;
                return nullptr;
            };
            require(findText(findText, window->contentItem(), QStringLiteral("日志")) != nullptr,
                    "the footer has no log entry");
            visionrt::LogConfig logConfig;
            logConfig.uiCapacity        = 100;
            logConfig.uiBatchIntervalMs = 20;
            logConfig.uiBatchMaximum    = 50;
            auto &logService             = visionrt::LogService::instance();
            struct LogStop
            {
                ~LogStop() { visionrt::LogService::instance().shutdown(); }
            } logStop;
            require(logService.start(logConfig, directory.filePath(QStringLiteral("logs/window.log"))),
                    "cannot start the log service for the window contract");
            require(QMetaObject::invokeMethod(logWindow, "showAndRaise"), "cannot show the log window");
            require(QTest::qWaitFor([&] { return logWindow->property("visible").toBool(); }, 1000),
                    "the log window did not become visible");
            require(app.logModel() != nullptr, "the log window has no model");
            visionrt::LogService::write(visionrt::LogLevel::Info, visionrt::LogSource::Ui,
                                        QStringLiteral("日志窗口可见行"));
            require(QTest::qWaitFor([&] { return app.logModel()->rowCount() >= 1; }, 3000),
                    "the visible log window did not receive a bounded batch");
            QTest::qWait(100);
            auto *logQuick = qobject_cast<QQuickWindow *>(logWindow);
            require(logQuick != nullptr, "the log window is not a quick window");
            logQuick->requestActivate();
            require(QTest::qWaitForWindowActive(logQuick), "the log window did not become active");
            for (const auto *name : {"logCopyAll", "logClear"})
            {
                auto *button = logWindow->findChild<QQuickItem *>(name);
                require(button && button->isVisible() && button->isEnabled(), "a log action button is missing");

            }
            require(logQuick->grabWindow().save(QStringLiteral(VISIONRT_BINARY_DIR "/evidence/log_window.png")),
                    "cannot capture the log window");
            auto *logText = logWindow->findChild<QObject *>("logText");
            require(logText != nullptr, "continuous log text area is missing");
            auto *logItem = qobject_cast<QQuickItem *>(logText);
            QObject *flickable = logItem->parentItem();
            while (flickable && !flickable->property("contentY").isValid())
                flickable = flickable->parent();
            require(flickable != nullptr, "log scrolling surface is missing");
            for (int row = 0; row < 100; ++row)
                visionrt::LogService::write(visionrt::LogLevel::Info, visionrt::LogSource::System,
                                            QStringLiteral("跨行日志 %1 中文路径 C:/图像/样本.png").arg(row));
            require(QTest::qWaitFor([&] { return logText->property("text").toString().contains("跨行日志 99"); }, 3000),
                    "log text did not receive the appended batch");
            require(QTest::qWaitFor([&] { return flickable->property("contentHeight").toDouble()
                                               > flickable->property("height").toDouble(); }, 1000),
                    "log fixture is not scrollable");
            QTest::qWait(100);
            flickable->setProperty("contentY", 0.0);
            QTest::qWait(50);
            require(flickable->property("contentY").toDouble() < 1.0, "cannot browse earlier log records");
            require(QMetaObject::invokeMethod(logWindow, "close"), "cannot close the log window");
            require(QTest::qWaitFor([&] { return !logWindow->property("visible").toBool(); }, 1000),
                    "closing the log window did not hide it");
            require(QMetaObject::invokeMethod(logWindow, "showAndRaise"), "cannot reopen the log window");
            require(QTest::qWaitFor([&] {
                return flickable->property("contentY").toDouble()
                    >= flickable->property("contentHeight").toDouble() - flickable->property("height").toDouble() - 2;
            }, 1000), "reopening the log window did not show the latest record");
            const auto logBody = logText->property("text").toString();
            const auto firstBreak = logBody.indexOf('\n');
            const auto secondBreak = logBody.indexOf('\n', firstBreak + 1);
            const int selectionStart = static_cast<int>(firstBreak - 4);
            const int selectionEnd = static_cast<int>(secondBreak + 4);
            require(QMetaObject::invokeMethod(logText, "select", Q_ARG(int, selectionStart), Q_ARG(int, selectionEnd)),
                    "cannot select across log lines");
            const auto selection = logText->property("selectedText").toString();
            require(selection == logBody.mid(selectionStart, selectionEnd - selectionStart),
                    "log selection did not preserve cross-line character boundaries");
            const auto scrollBeforeCopy = flickable->property("contentY");
            auto *copyAllButton = logWindow->findChild<QQuickItem *>("logCopyAll");
            QTest::mouseClick(logQuick, Qt::LeftButton, Qt::NoModifier,
                              copyAllButton->mapToScene(QPointF(copyAllButton->width() / 2, copyAllButton->height() / 2)).toPoint());
            require(QGuiApplication::clipboard()->text() == logBody
                        && logText->property("selectedText").toString() == selection
                        && flickable->property("contentY") == scrollBeforeCopy,
                    "copy-all changed selection, scrolling, or log content");
            auto *clearButton = logWindow->findChild<QQuickItem *>("logClear");
            QTest::mouseClick(logQuick, Qt::LeftButton, Qt::NoModifier,
                              clearButton->mapToScene(QPointF(clearButton->width() / 2, clearButton->height() / 2)).toPoint());
            require(QTest::qWaitFor([&] { return logText->property("text").toString().isEmpty(); }, 1000),
                    "clearing log history did not clear the text area");
            require(!copyAllButton->isEnabled() && !clearButton->isEnabled(),
                    "empty log actions must be disabled");
            for (auto *button : {copyAllButton, clearButton})
            {
                auto *background = button->property("background").value<QQuickItem *>();
                auto *border = background->property("border").value<QObject *>();
                require(border->property("color").value<QColor>() == quickui::QuiColor::getInstance()->Border(),
                        "disabled log action button retained a highlight border");
            }
            require(logQuick->grabWindow().save(QStringLiteral(VISIONRT_BINARY_DIR "/evidence/log_window_disabled.png")),
                    "cannot capture disabled log action buttons");
            const auto oversized = visionrt::testing::oversizedBmp();
            const auto imagePath = directory.filePath(QStringLiteral("超尺寸图像.bmp"));
            QFile      oversizedFile(imagePath);
            require(oversizedFile.open(QIODevice::WriteOnly)
                        && oversizedFile.write(reinterpret_cast<const char *>(oversized.data()), oversized.size())
                               == static_cast<qint64>(oversized.size()),
                    "cannot write native decode failure fixture");
            oversizedFile.close();
            app.selectNode("1");
            require(app.setParameterPath(1, false, QUrl::fromLocalFile(imagePath)),
                    "cannot select native decode failure input");
            auto *outputModel = qobject_cast<visionrt::OutputModel *>(app.outputModel());
            require(outputModel != nullptr, "main-window output model is missing");
            app.runNode();
            require(QTest::qWaitFor(
                        [&]
                        {
                            const auto status = outputModel->capture(1);
                            return !app.busy() && status && status->diagnostic && status->diagnostic->status.code != 0;
                        },
                        3000),
                    "native decode failure did not reach the main window");
            const auto decodeJson
                = visionrt::OutputModel::diagnosticText(*outputModel->capture(1));
            const auto decode = QJsonDocument::fromJson(decodeJson.toUtf8()).object();
            // The image reader owns its business codes: 101004 is "decode failed" in the tool's own
            // error domain. The host forwards it unchanged instead of inventing a generic 1.
            const auto decoded = decode.value("message").toString();
            const auto flagsOk = decode.value("code").toInt() == 101004 && decode.value("node") == "1"
                                 && decode.value("tool_id") == "ReadImage"
                                 && decode.value("phase") == "execute";
            const auto textOk = QDir::fromNativeSeparators(decoded).contains(imagePath)
                                && decoded.contains(QStringLiteral("批次索引 0")) && !decoded.contains("OpenCV");
            const auto detailOk = decode.value("detail").toString().contains("validateInputImageSize");
            const auto flagText = QStringLiteral("code=%1 node=%2 tool=%3 phase=%4 text=%5 detail=%6")
                                      .arg(decode.value("code").toInt())
                                      .arg(decode.value("node").toString())
                                      .arg(decode.value("tool_id").toString())
                                      .arg(decode.value("phase").toString())
                                      .arg(textOk ? 1 : 0)
                                      .arg(detailOk ? 1 : 0);
            require(flagsOk && textOk && detailOk,
                    ("native exception lost its raw detail, identity or actual execution phase: "
                     + flagText + " " + decodeJson)
                        .toStdString()
                        .c_str());
            require(QTest::qWaitFor([&] {
                const auto text = logText->property("text").toString();
                return text.contains("[工具]") && text.count(QStringLiteral("图像解码失败")) == 1;
            }, 2000), "native business failure was not logged once with the tool source");
            for (const auto &entry : app.nodes())
                if (entry.toMap().value("id") == "1")
                {
                    const auto summary = entry.toMap().value("statusMessage").toString();
                    require(summary == outputModel->get(1).value("preview").toString()
                                && !summary.contains("OpenCV")
                                && entry.toMap().value("statusDetail") == decode.value("detail").toString(),
                            "node status differs from output data or leaks technical detail");
                }
            require(QTest::qWaitFor(
                        [&] {
                            return findText(findText, window->contentItem(),
                                            outputModel->get(1).value("preview").toString())
                                != nullptr;
                        },
                        1000),
                    "main-window result table did not display the native failure before interaction");
            // The data column copies its value. The raw native detail stays in the framework
            // diagnostic that logs and tests consume, and never leaks into the node summary.
            auto *statusCell
                = findText(findText, window->contentItem(), outputModel->get(1).value("preview").toString());
            require(statusCell != nullptr, "main-window status message data cell is missing");
            QTest::mouseClick(
                window, Qt::RightButton, Qt::NoModifier,
                statusCell->mapToScene(QPointF(statusCell->width() / 2, statusCell->height() / 2)).toPoint());
            auto       *decodeMenu = window->findChild<QObject *>(QStringLiteral("outputMenu"));
            const bool  copyReady  = QTest::qWaitFor(
                [&]
                {
                    auto *copy = decodeMenu ? decodeMenu->findChild<QObject *>(QStringLiteral("outputCopyAction"))
                                            : nullptr;
                    return copy && copy->property("enabled").toBool();
                },
                1000);
            require(copyReady, "the data column does not offer copy for a real failed value");
            require(findText(findText, window->contentItem(), QStringLiteral("查看诊断 JSON")) == nullptr,
                    "the removed diagnostic entry is still offered");
            require(decodeMenu->property("count").toInt() == 1, "the data column still offers more than copy");
            QMetaObject::invokeMethod(decodeMenu, "close", Qt::DirectConnection);
        }
    }
}

#include "workbench_startup.moc"
