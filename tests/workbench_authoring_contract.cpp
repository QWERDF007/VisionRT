// Contract for ticket 02: the workbench binds a tool's authoring.easy_touch capability by what the
// declaration says. A probe tool and its helper use business numbers no production tool uses for
// the same roles, so a success proves the host resolves ports from the declaration instead of
// looking up a tool name or the first ROI input.
#include "TestPythonConfiguration.h"
#include "WorkbenchFixtures.h"
#include "log/LogService.h"
#include "ui/AppController.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QSignalSpy>
#include <QTest>
#include <QUrl>
#include <cmath>
#include <iostream>
#include <stdexcept>

using namespace visionrt;

namespace {

void require(bool condition, const std::string &message)
{
    if (!condition)
        throw std::runtime_error(message);
}

// ReadImage: 图像路径 1, 图像数量 5.
// ProbeMeasure: 图像 1, 测量区域 2 (easy_touch), 半搜索宽度 3, 边缘极性 4, 标签 init 1.
constexpr PortId kPathInput    = 1;
constexpr PortId kCountInput   = 5;
constexpr PortId kImageInput   = 1;
constexpr PortId kRoiInput     = 2;
constexpr PortId kWidthInput   = 3;
constexpr PortId kPolarInput   = 4;
constexpr PortId kTagParam     = 1;
constexpr PortId kImagesOutput = 2;
constexpr PortId kRoiOutput    = 3;

const char *kMeasureDeclaration = R"json({
  "schema_version": 5,
  "name_en": "ProbeMeasure",
  "name_zh": "探针测量",
  "version": "1.0.0",
  "implementation": {
    "kind": "cpp"
  },
  "init_params": [
    {
      "id": 1,
      "name_zh": "标签",
      "type": "string",
      "default": "初始"
    }
  ],
  "inputs": [
    {
      "id": 1,
      "name_zh": "图像",
      "type": "image",
      "visible": true
    },
    {
      "id": 2,
      "name_zh": "测量区域",
      "type": "circle",
      "default": [],
      "image": "inputs.1"
    },
    {
      "id": 3,
      "name_zh": "半搜索宽度",
      "type": "double",
      "default": 8.0,
      "min": 0.5,
      "max": 4096.0,
      "decimals": 2
    },
    {
      "id": 4,
      "name_zh": "边缘极性",
      "type": "string",
      "default": "any",
      "options": [
        "any",
        "dark_to_light",
        "light_to_dark"
      ]
    },
    {
      "id": 5,
      "name_zh": "参考变换",
      "default": [[1, 0, 0, 0, 1, 0]],
      "type": "double[][]"
    }
  ],
  "outputs": [
    {
      "id": 2,
      "name_zh": "计数",
      "type": "int"
    },
    {
      "id": 3,
      "name_zh": "测量区域",
      "type": "circle",
      "image": "inputs.1"
    }
  ]
})json";

QVariantMap rowOf(const QVariantList &rows, PortId id, bool init)
{
    for (const auto &value : rows)
        if (value.toMap().value("id").toUInt() == id && value.toMap().value("init").toBool() == init)
            return value.toMap();
    return {};
}

double numericValue(const QString &text)
{
    bool         ok    = false;
    const double value = text.toDouble(&ok);
    if (!ok)
        throw std::runtime_error("probe parameter is not numeric: " + text.toStdString());
    return value;
}

void writeText(const QString &path, const QByteArray &content)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        throw std::runtime_error("probe fixture is not writable: " + path.toStdString());
    if (file.write(content) != content.size())
        throw std::runtime_error("probe fixture was not fully written: " + path.toStdString());
}

QJsonObject readObject(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        throw std::runtime_error("probe fixture is unreadable: " + path.toStdString());
    return QJsonDocument::fromJson(file.readAll()).object();
}

void writeObject(const QString &path, const QJsonObject &object)
{
    writeText(path, QJsonDocument(object).toJson(QJsonDocument::Indented));
}

// Adds the probe pair to the copied installation exactly as a tool package would ship them: a module
// entry, two declarations, and the library on the package's own bin path.
void installProbe(const QString &root, const QString &probeDll)
{
    const QString package = root + "/tools-package";
    QDir().mkpath(package + "/bin");
    const QString library = package + "/bin/test_authoring_probe.dll";
    QFile::remove(library);
    if (!QFile::copy(probeDll, library))
        throw std::runtime_error("probe library could not be copied into the installation");
    writeText(package + "/tools/builtin/探针/探针测量.json", kMeasureDeclaration);

    const QString index   = package + "/module_index.json";
    auto          object  = readObject(index);
    auto          modules = object.value("modules").toArray();
    modules.append(QJsonObject{
        {     "id",         "test_authoring_probe"},
        {"library", "bin/test_authoring_probe.dll"}
    });
    auto tools = object.value("tools").toArray();
    tools.append(QJsonObject{
        {   "tool_id",                           "ProbeMeasure"},
        {    "module",                   "test_authoring_probe"},
        {"definition", "tools/builtin/探针/探针测量.json"}
    });
    for (const QString id : {"ProbePlain", "ProbeParamOnly", "ProbeHoverOnly"})
    {
        const auto path = "tools/builtin/探针/" + id + ".json";
        auto declaration = QJsonDocument::fromJson(kMeasureDeclaration).object();
        declaration["name_en"] = id;
        writeObject(package + "/" + path, declaration);
        tools.append(QJsonObject{{"tool_id", id}, {"module", "test_authoring_probe"}, {"definition", path}});
    }
    object["modules"] = modules;
    object["tools"]   = tools;
    writeObject(index, object);
}

QImage dots(const QList<QPointF> &centers, const QList<double> &radii)
{
    QImage image(320, 240, QImage::Format_Grayscale8);
    image.fill(20);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(220, 220, 220));
    for (int index = 0; index < centers.size(); ++index)
        painter.drawEllipse(centers[index], radii[index], radii[index]);
    return image;
}
} // namespace

int main(int argc, char **argv)
try
{
    testsupport::useBuildInterpreter();
    QGuiApplication                application(argc, argv);
    testing::WorkbenchInstallation installation;
    const auto                     root   = installation.directory();
    const auto                     images = root + "/authoring-images";
    require(QDir().mkpath(images), "authoring image directory could not be created");
    require(dots(
                {
                    {160.0, 120.0},
                    { 60.0,  60.0}
    },
                {40.0, 30.0})
                .save(images + "/0.png"),
            "authoring image could not be written");
    installProbe(root, QString::fromUtf8(VISIONRT_TEST_AUTHORING_PROBE));

    require(LogService::instance().start({}, root + "/logs/authoring.log"), "authoring log did not start");
    AppController app(2, root);
    app.setEasyTouchEnabled(true);
    const auto    settle = [&]
    {
        require(QTest::qWaitFor([&] { return !app.busy(); }, 20000), "authoring operation did not settle");
    };
    const auto stable = [&]
    {
        settle();
        QTest::qWait(200);
        settle();
    };
    require(QTest::qWaitFor([&] { return !app.busy(); }, 10000), "authoring catalog did not become ready");
    app.rescanTools();
    settle();

    app.addNode("ReadImage", 0, 0);
    settle();
    const auto reader = app.selectedNode();
    require(!reader.isEmpty(), "authoring reader node is missing");
    require(app.setParameter(kCountInput, false, "2"), "authoring image count was rejected");
    require(app.setParameterPath(kPathInput, false, QUrl::fromLocalFile(images)), "authoring image path was rejected");
    settle();

    app.addNode("ProbeMeasure", 0, 4);
    settle();
    const auto probe = app.selectedNode();
    require(!probe.isEmpty(), "probe node is missing: " + app.diagnostic().toStdString());
    require(app.bindInput(app.portContext(kImageInput), reader, kImagesOutput), "probe image input could not be bound");
    settle();
    if (!app.save(root + "/authoring.vrtapp"))
        throw std::runtime_error("probe project could not be saved: " + app.diagnostic().toStdString());
    stable();
    app.runOnce();
    settle();
    app.setImageOutput(QStringLiteral("inputs:%1").arg(kImageInput));
    require(app.selectedImageOutput() == QStringLiteral("inputs:%1").arg(kImageInput),
            "the probe image could not be selected");
    stable();

    require(QTest::qWaitFor([&] { return app.assistActive(); }, 5000),
            "declared point selection did not become available: " + app.assistDisabledReason().toStdString());

    // Hover previews only; nothing is written and the project stays clean.
    const auto before = app.parameters();
    require(app.assistHover(160.0, 120.0), "probe hover was rejected: " + app.assistDisabledReason().toStdString());
    require(QTest::qWaitFor([&] { return !app.assistPreview().isEmpty(); }, 5000), "probe hover produced no candidate");
    require(!app.dirty(), "a hover preview must not dirty the project");
    const auto preview = app.assistPreview().front().toList();
    require(preview.size() == 4 && static_cast<int>(preview.at(0).toDouble()) == 3
                && std::abs(preview.at(1).toDouble() - 160.0) <= 1.5,
            "probe candidate is not the helper's circle");

    // One click writes every declared target in one transaction, including an initialization value.
    QSignalSpy projectChanges(&app, &AppController::projectChanged);
    require(app.assistClick(160.0, 120.0, false),
            "probe click was rejected: " + app.assistDisabledReason().toStdString());
    require(QTest::qWaitFor([&] { return app.dirty(); }, 10000), "probe click did not commit a value");
    stable();
    require(projectChanges.count() == 1, "a declared proposal must raise exactly one project transaction");
    const auto rows = app.parameters();
    require(rowOf(rows, kRoiInput, false).value("roiCount").toInt() == 1, "the declared ROI target was not written");
    require(std::abs(numericValue(rowOf(rows, kWidthInput, false).value("literal").toString()) - 12.5) < 1e-9,
            "the declared float target was not written");
    require(rowOf(rows, kPolarInput, false).value("valueText").toString() == "dark_to_light",
            "the declared string target was not written");
    require(rowOf(rows, kTagParam, true).value("valueText").toString() == "已选",
            "the declared initialization target was not written");
    require(rowOf(rows, 5, false).value("literal").toString() == rowOf(before, 5, false).value("literal").toString(),
            "an undeclared target changed during the proposal");

    app.addNode("ProbePlain", 0, 6);
    settle();
    require(!app.assistActive(), "a tool without a companion must leave point selection disabled");

    for (const QString id : {"ProbeHoverOnly", "ProbeParamOnly"})
    {
        app.addNode(id, 1, 6);
        settle();
        require(app.bindInput(app.portContext(kImageInput), reader, kImagesOutput), "parameter probe image binding failed");
        stable();
        require(app.assistHover(100, 100) && QTest::qWaitFor([&] { return app.assistHoverText() == "参数提示"; }), "HUD must work without ROI");
        const auto before = app.parameters();
        if (id == "ProbeHoverOnly")
            require(!app.assistClick(100, 100, false) && app.parameters() == before, "hover-only probe accepted a click");
        else
            require(app.assistClick(100, 100, false) && QTest::qWaitFor([&] { return numericValue(rowOf(app.parameters(), 3, false).value("literal").toString()) == 16.0; }), "parameter-only click failed");
    }

    // A target already fed from upstream is refused at the click. The preview stays available
    // because a hover writes nothing: looking is safe, committing is not, and the user still sees
    // the candidate that explains why the click did nothing.
    app.addNode("ProbeMeasure", 0, 8);
    settle();
    const auto downstream = app.selectedNode();
    require(!downstream.isEmpty(), "downstream probe node is missing");
    require(app.bindInput(app.portContext(kImageInput), reader, kImagesOutput),
            "downstream image input could not be bound");
    settle();
    require(app.bindInput(app.portContext(kRoiInput), probe, kRoiOutput), "upstream ROI binding was rejected");
    settle();
    app.runOnce();
    settle();
    app.setImageOutput(QStringLiteral("inputs:%1").arg(kImageInput));
    stable();
    require(!app.assistClick(160.0, 120.0, false), "a click into a target fed from upstream must be refused");

    std::cout << "WORKBENCH_AUTHORING_PASS preview=1 click=roi+float+string+init transaction=1 "
                 "missing_port=reported upstream_target=refused\n";
    return 0;
}
catch (const std::exception &error)
{
    std::cerr << "[Authoring error] " << error.what() << '\n';
    return 1;
}
