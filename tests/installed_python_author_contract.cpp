#include "core/DefinitionJson.h"
#include "core/ProjectEditor.h"
#include "ToolResultAssertions.h"
#include "core/ProjectStorage.h"
#include "core/ToolPackage.h"
#include "core/ToolRegistry.h"
#include "plugins/PluginLoader.h"
#include "python_bridge/PythonRuntime.h"
#include "TestPythonEnvironment.h"
#include "runtime/RuntimeEngine.h"

#include <QCoreApplication>
#include <QTemporaryDir>
#include <opencv2/imgcodecs.hpp>
#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>

using namespace visionrt;

namespace {
using namespace std::chrono_literals;

void writeFile(const std::filesystem::path &path, std::string_view bytes)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream stream(path, std::ios::binary);
    stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    assert(stream.good());
}

RuntimeUpdate finish(RuntimeEngine &engine)
{
    const auto deadline = std::chrono::steady_clock::now() + 15s;
    while (std::chrono::steady_clock::now() < deadline)
    {
        auto update = engine.pollLatest();
        if (update.completion)
        {
            assert(engine.acknowledgeCompletion(*update.completion));
            return update;
        }
        std::this_thread::sleep_for(2ms);
    }
    throw std::runtime_error("installed Python author completion deadline exceeded");
}

ResultSlot::Snapshot snapshot(const RuntimeUpdate &update, NodeId id)
{
    for (const auto &item : update.nodes)
        if (item.node == id)
            return item.snapshot;
    throw std::runtime_error("installed Python author node update absent");
}
}

int main(int argc, char **argv)
try
{
    QCoreApplication application(argc, argv);
    assert(argc == 2);
    const auto sourceRoot = std::filesystem::absolute(std::filesystem::path(argv[1]));
    QTemporaryDir temporary;
    assert(temporary.isValid());
    const auto packageRoot = std::filesystem::path(temporary.path().toStdWString()) / "package";
    std::filesystem::copy(sourceRoot, packageRoot, std::filesystem::copy_options::recursive);

    ToolDefinition roiDef;
    roiDef.nameEn = "test.author.roi_geometry";
    roiDef.nameZh = "作者 ROI";
    roiDef.kind   = ToolKind::PythonFunction;
    roiDef.entry  = {"author/roi_geometry", "tool.py", "execute"};
    roiDef.inputs = {PortDefinition{.id = 1, .nameZh = "图像", .type = {Type::Image}}};
    roiDef.outputs = {PortDefinition{.id = 2, .nameZh = "区域", .type = {Type::Rectangle}}};
    writeFile(packageRoot / "tools/custom/author_roi.json", emitNormalizedToolJson(roiDef));
    writeFile(packageRoot / "python/custom/author/roi_geometry/tool.py", R"(
def execute(inputs):
    return {'outputs': {2: [[[0.0, 0.0, 5.0, 4.0, 0.0]]], 0: 0, 1: ''}, 'detail': ''}
)");

    ToolDefinition addDef;
    addDef.nameEn = "test.author.add_one";
    addDef.nameZh = "作者加一";
    addDef.kind   = ToolKind::PythonFunction;
    addDef.entry  = {"author/add_one", "tool.py", "execute"};
    addDef.inputs = {
        PortDefinition{.id = 1, .nameZh = "图像", .type = {Type::Image}},
        PortDefinition{.id = 2, .nameZh = "模式", .type = {Type::String}, .defaultValue = std::string("inplace")}
    };
    addDef.outputs = {PortDefinition{.id = 2, .nameZh = "图像", .type = {Type::Image}}};
    writeFile(packageRoot / "tools/custom/author_add.json", emitNormalizedToolJson(addDef));
    writeFile(packageRoot / "python/custom/author/add_one/tool.py", R"(
def execute(inputs):
    images = inputs[1]
    if inputs[2] == 'inplace':
        for image in images:
            image += 1
    return {'outputs': {2: images, 0: 0, 1: ''}, 'detail': ''}
)");

    const auto package     = readToolsPackage(packageRoot);
    ToolRegistry registry;
    registry.setNativeProvider(std::make_shared<PluginLoader>());
    registry.registerPackage(package);
    registry.loadNativeImplementations();

    PythonRuntime python(testsupport::pythonEnvironment());
    for (const auto &loaded : python.refresh(registry.definitions()))
    {
        assert(testview::status(loaded).code == 0);
        registry.setPythonImplementation(loaded.toolId, python.factory(*registry.find(loaded.toolId)), loaded.status);
    }
    const auto *read = registry.find("ReadImage");
    const auto *roi  = registry.find(roiDef.nameEn);
    const auto *add  = registry.find(addDef.nameEn);
    assert(read && roi && add);

    const auto imagePath = std::filesystem::path(temporary.path().toStdWString()) / "author.png";
    {
        const cv::Mat           image(4, 5, CV_8UC1, cv::Scalar(10));
        std::vector<uchar> bytes;
        assert(cv::imencode(".png", image, bytes));
        std::ofstream output(imagePath, std::ios::binary);
        output.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        assert(output.good());
    }

    ProjectEditor editor;
    const auto    flow = editor.project().flows.front().id;
    const auto    reader = editor.addNode(flow, *read, {0, 0});
    editor.setLiteral(flow, reader, 1, std::string(imagePath.string()));
    editor.setLiteral(flow, reader, 6, true);
    const auto roiNode = editor.addNode(flow, *roi, {0, 10});
    editor.bindFreeInput(flow, {reader, 2}, {roiNode, 1});
    const auto addNode = editor.addNode(flow, *add, {0, 20});
    editor.bindFreeInput(flow, {reader, 2}, {addNode, 1});
    editor.setLiteral(flow, addNode, 2, std::string("inplace"));

    auto project  = editor.project();
    project.path  = std::filesystem::path(temporary.path().toStdWString()) / "author.vrtapp";
    ProjectStorage storage(registry);
    storage.save(project);
    const auto reopened = storage.load(project.path);
    assert(reopened.diagnostics.empty());

    RuntimeEngine engine(2);
    for (const auto &candidate : {project, reopened.project})
    {
        assert(engine.start(candidate, registry, RunMode::Once).code == 0);
        const auto update = finish(engine);

        const auto readResult = snapshot(update, reader);
        const auto roiResult  = snapshot(update, roiNode);
        const auto addResult  = snapshot(update, addNode);
        assert(readResult && roiResult && addResult);
        assert(readResult->status.code == 0 && roiResult->status.code == 0 && addResult->status.code == 0);

        const auto &rois = std::get<visionrt::Rectangle>(roiResult->outputs.at(2)).get();
        assert(rois.size() == 1 && rois.front().size() == 1);
        assert((rois.front().front() == std::vector<double>{2, 0, 0, 5, 4, 0}));
        const auto &added = std::get<DataRef<Image>>(addResult->outputs.at(2)).get();
        assert(added.size() == 1 && added.front().at<std::uint8_t>(0, 0) == 11);
        const auto &readImages = std::get<DataRef<Image>>(readResult->outputs.at(2)).get();
        assert(readImages.size() == 1 && readImages.front().at<std::uint8_t>(0, 0) == 11);
    }

    std::cout << "Installed Python ROI and image-edit author tools executed through RuntimeEngine\n";
    return 0;
}
catch (const std::exception &error)
{
    std::cerr << error.what() << '\n';
    return 1;
}
