#include "TestPythonConfiguration.h"
#include "WorkbenchFixtures.h"
#include "log/LogService.h"
#include "ui/AppController.h"
#include "ui/ImageViewport.h"
#include "ui/UiTypes.h"
#include "ui/ToolEditorController.h"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QProcess>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QTest>
#include <QTimer>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool condition, const std::string &message)
{
    if (!condition)
        throw std::runtime_error(message);
}
}

int main(int argc, char **argv)
try
{
    if (argc == 3 && std::string(argv[1]) == "--close-child")
    {
        testsupport::useBuildInterpreter();
        QGuiApplication application(argc, argv);
        QQuickStyle::setStyle("Basic");
        visionrt::registerUiTypes();
        qmlRegisterType<visionrt::ImageViewport>("VisionRT.View", 1, 0, "ImageViewport");
        visionrt::testing::WorkbenchInstallation installation;
        require(visionrt::LogService::instance().start(visionrt::LogConfig{}, installation.directory() + "/logs/exit.log"),
                "exit fixture could not start logging");
        const auto stopLogs = qScopeGuard([] { visionrt::LogService::instance().shutdown(); });
        visionrt::AppController controller(1, installation.directory());
        require(QTest::qWaitFor([&] { return !controller.busy(); }, 10000), "exit fixture did not settle");
        QQmlApplicationEngine engine;
        engine.addImportPath(QStringLiteral(VISIONRT_BINARY_DIR "/qml"));
        engine.rootContext()->setContextProperty("app", &controller);
        engine.rootContext()->setContextProperty("demoMenu", false);
        engine.rootContext()->setContextProperty("demoSelect", false);
        engine.load(QUrl::fromLocalFile(QStringLiteral(VISIONRT_SOURCE_DIR "/src/ui/qml/Main.qml")));
        require(!engine.rootObjects().isEmpty(), "exit fixture could not load Main.qml");
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        require(window && QTest::qWaitForWindowExposed(window), "exit fixture main window was not exposed");
        require(!controller.dirty(), "exit fixture must start without unsaved changes");
        QObject::connect(&controller, &visionrt::AppController::closeReady, [] {
            std::cout << "CLOSE_READY" << std::endl;
        });
        QObject::connect(&application, &QGuiApplication::lastWindowClosed, [] {
            std::cout << "LAST_WINDOW_CLOSED" << std::endl;
        });
        QObject::connect(&application, &QCoreApplication::aboutToQuit, [] {
            std::cout << "APPLICATION_QUITTING" << std::endl;
        });
        const std::string scenario = argv[2];
        const bool showLog = scenario == "log-visible" || scenario == "menu-log-visible";
        const auto dialogButton = [](QObject *dialog, const char *name) -> QObject * {
            if (!dialog)
                return nullptr;
            if (auto *direct = dialog->findChild<QObject *>(name))
                return direct;
            if (auto *content = dialog->property("contentItem").value<QObject *>())
                return content->findChild<QObject *>(name);
            return nullptr;
        };
        QTimer::singleShot(0, window, [&] {
            if (showLog)
            {
                auto *log = window->findChild<QObject *>("logWindow");
                require(log && QMetaObject::invokeMethod(log, "showAndRaise"), "exit fixture could not open the log window");
            }
            if (scenario == "settings-visible" || scenario == "editor-visible" || scenario == "editor-dirty")
            {
                auto *auxiliary = window->findChild<QObject *>(scenario == "settings-visible" ? "settingsWindow" : "customToolWindow");
                require(auxiliary && QMetaObject::invokeMethod(auxiliary, "openDialog"), "cannot open modal auxiliary window");
                if (scenario == "editor-dirty") require(controller.toolEditor()->addTool("退出契约"), "cannot create dirty editor");
            }
            std::cout << "REQUEST_WINDOW_CLOSE log=" << showLog << std::endl;
            if (scenario == "menu-log-visible")
            {
                controller.requestClose();
            }
            else
            {
                window->close();
                auto *confirmDialog = window->findChild<QObject *>("confirmExitDialog");
                require(confirmDialog && QTest::qWaitFor([&] { return confirmDialog->property("opened").toBool(); }, 2000),
                        "clean close did not open confirmExitDialog");
                require(!window->property("closingApproved").toBool() && !controller.isClosing(),
                        "clean close bypassed confirmExitDialog");
                if (scenario == "log-hidden" || scenario == "log-visible")
                {
                    auto *cancelBtn = qobject_cast<QQuickItem *>(dialogButton(confirmDialog, "negative_btn"));
                    require(cancelBtn != nullptr && QTest::qWaitFor([&] { return cancelBtn->isVisible(); }, 1000),
                            "confirmExitDialog negative_btn is missing");
                    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                                      cancelBtn->mapToScene(cancelBtn->boundingRect().center()).toPoint());
                    require(QTest::qWaitFor([&] { return !confirmDialog->property("opened").toBool(); }, 2000),
                            "canceling exit confirmation did not dismiss dialog");
                    require(window->isVisible() && !window->property("closingApproved").toBool()
                                && !controller.isClosing(),
                            "canceling exit confirmation still closed main window");
                    window->close();
                    require(QTest::qWaitFor([&] { return confirmDialog->property("opened").toBool(); }, 2000),
                            "second close did not reopen confirmExitDialog");
                }
                auto *confirmBtn = qobject_cast<QQuickItem *>(dialogButton(confirmDialog, "positive_btn"));
                require(confirmBtn != nullptr && QTest::qWaitFor([&] { return confirmBtn->isVisible(); }, 1000),
                        "confirmExitDialog positive_btn is missing");
                if (scenario == "log-hidden" || scenario == "log-visible")
                    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                                      confirmBtn->mapToScene(confirmBtn->boundingRect().center()).toPoint());
                else
                    require(QMetaObject::invokeMethod(confirmBtn, "clicked"),
                            "failed to invoke positive_btn clicked");
            }
            QTimer::singleShot(500, &application, [&] {
                std::cout << "AFTER_CLOSE main_visible=" << window->isVisible()
                          << " approved=" << window->property("closingApproved").toBool()
                          << " closing=" << controller.isClosing() << std::endl;
            });
        });
        return application.exec();
    }

    QCoreApplication application(argc, argv);
    for (const auto *scenario : {"log-hidden", "log-visible", "menu-log-visible", "settings-visible", "editor-visible", "editor-dirty"})
    {
        QProcess child;
        child.setProcessChannelMode(QProcess::MergedChannels);
        child.start(QCoreApplication::applicationFilePath(), {"--close-child", scenario});
        require(child.waitForStarted(5000), "could not start the exit child process");
        const bool finished = child.waitForFinished(10000);
        const auto output = child.readAll();
        if (!finished)
        {
            child.kill();
            child.waitForFinished();
        }
        require(finished, std::string("closing the main window left its process running (") + scenario + "):\n"
                              + output.toStdString());
        require(child.exitStatus() == QProcess::NormalExit && child.exitCode() == 0,
                std::string("exit child failed (") + scenario + "):\n" + output.toStdString());
        std::cout << "EXIT_PASS " << scenario << '\n' << output.toStdString();
    }
    return 0;
}
catch (const std::exception &error)
{
    std::cerr << error.what() << '\n';
    return 1;
}
