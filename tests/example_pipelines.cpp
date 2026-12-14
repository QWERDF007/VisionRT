#include "ExecutionEvidence.h"
#include "ProjectFixtures.h"
#include "RuntimeTestSupport.h"
#include "TestPythonEnvironment.h"
#include "ToolResultAssertions.h"
#include "core/ProjectEditor.h"
#include "core/ProjectStorage.h"
#include "core/ToolRegistry.h"
#include "plugins/PluginLoader.h"
#include "python_bridge/PythonRuntime.h"
#include "runtime/Receiver.h"
#include "runtime/RuntimeEngine.h"

#include <core/ToolPackage.h>
#include <opencv2/core.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QProcess>
#include <QTemporaryDir>
#include <cassert>
#include <chrono>
#include <fstream>
#include <future>
#include <iostream>
#include <thread>

using namespace visionrt;
using namespace std::chrono_literals;

namespace {

using namespace testsupport;

std::filesystem::path resolveToolsPackage(const std::filesystem::path &installRoot)
{
    if (installRoot.empty() || !std::filesystem::is_regular_file(installRoot / "module_index.json"))
        throw std::runtime_error("--install-root must name an installed tools package");
    readToolsPackage(installRoot);
    return std::filesystem::canonical(installRoot);
}

void testRealToolsCpuPythonPipeline(const std::filesystem::path &toolsPkg, const std::filesystem::path &repoRoot,
                                    PythonRuntime &python)
{
    QTemporaryDir tmpDir;
    assert((tmpDir.isValid()));
    const auto tempProjectFile = std::filesystem::path(
        testing::copyProjectFixture(repoRoot, tmpDir.path(), u8"Python图像统计.vrtapp").toStdWString());

    const auto   package = visionrt::readToolsPackage(toolsPkg);
    auto         loader  = std::make_shared<PluginLoader>();
    ToolRegistry registry;
    registry.setNativeProvider(loader);
    registry.registerPackage(package);
    registry.loadNativeImplementations();
    setupPython(registry, python);

    ProjectStorage storage(registry);
    auto           loaded = storage.load(tempProjectFile);
    for (const auto &d : loaded.diagnostics)
    {
        std::cerr << "LOAD DIAGNOSTIC: node=" << (d.node ? *d.node : 0) << " code=" << static_cast<int>(d.code)
                  << " field=" << d.field << " msg=" << d.message << std::endl;
    }
    assert((loaded.diagnostics.empty()));
    assert((loaded.project.flows.size() == 1));
    assert((loaded.project.flows[0].nodes.size() == 5));

    RuntimeEngine engine(4);
    assert((engine.start(loaded.project, registry, RunMode::Once).code == 0));
    auto update = finish(engine);

    printExecutionEvidence(repoRoot / "tests/fixtures/projects" / u8"Python图像统计.vrtapp", loaded.project, update);

    auto s1 = snapshot(update, 1);
    assert((s1 && s1->status.code == 0));
    const auto &images1 = std::get<DataRef<Image>>(s1->outputs.at(2));
    assert((images1.get().size() >= 2));

    auto s2 = snapshot(update, 2);
    assert((s2 && s2->status.code == 0));
    const auto &rois2 = std::get<visionrt::Rectangle>(s2->outputs.at(2));
    assert((rois2.get().size() == images1.get().size()));

    auto s3 = snapshot(update, 3);
    assert((s3 && s3->status.code == 0));
    const auto &croppedImages = std::get<DataRef<Image>>(s3->outputs.at(2));
    assert((croppedImages.get().size() == images1.get().size()));
    for (const auto &image : croppedImages.get()) assert((image.rows == 40 && image.cols == 20));
    assert((s3->outputs.contains(2) && s3->outputs.contains(3) && !s3->outputs.contains(4)));

    auto s4 = snapshot(update, 4);
    assert((s4 && s4->status.code == 0));
    const auto &preprocessed = std::get<DataRef<Image>>(s4->outputs.at(2));
    assert((preprocessed.get().size() == croppedImages.get().size()));

    // Node 5: Python HelloFunction consuming node 1's status message.
    auto s5 = snapshot(update, 5);
    assert((s5 && s5->status.code == 0));
    const auto &greeting = std::get<std::string>(s5->outputs.at(2));
    assert((greeting == "Hello, 运行成功!"));

    // Test Save As / Reopen consistency & re-execution output equality
    const auto saveTarget = std::filesystem::u8path(tmpDir.path().toUtf8().toStdString()) / "reopened.vrtapp";
    storage.save(loaded.project, saveTarget);
    auto reloaded = storage.load(saveTarget);
    assert((reloaded.diagnostics.empty()));
    assert((reloaded.project.flows[0].nodes.size() == 5));
    for (size_t i = 0; i < 5; ++i)
    {
        assert((reloaded.project.flows[0].nodes[i].toolId == loaded.project.flows[0].nodes[i].toolId));
    }
    assert((engine.start(reloaded.project, registry, RunMode::Once).code == 0));
    auto reloadedUpdate = finish(engine);
    auto reloadedS5     = snapshot(reloadedUpdate, 5);
    assert((reloadedS5 && reloadedS5->status.code == 0));
    assert((std::get<std::string>(reloadedS5->outputs.at(2)) == greeting));

    // Test corrupted input on a temp copy: must fail (exception or diagnostics) and not corrupt source file
    const auto corruptTarget = std::filesystem::u8path(tmpDir.path().toUtf8().toStdString()) / "corrupted.vrtapp";
    {
        std::ofstream corruptOut(corruptTarget, std::ios::binary | std::ios::trunc);
        corruptOut << "CORRUPTED_VRTAPP_ARCHIVE_PAYLOAD";
    }
    bool corruptFailed = false;
    try
    {
        auto corruptLoaded = storage.load(corruptTarget);
        corruptFailed      = !corruptLoaded.diagnostics.empty();
    }
    catch (const std::exception &e)
    {
        std::cout << "Corrupted project loading correctly rejected with exception: " << e.what() << std::endl;
        corruptFailed = true;
    }
    assert((corruptFailed));
}

void testShippedExamples(const std::filesystem::path &toolsPkg)
{
    // The shipped examples are the product: every project under the installed examples must load
    // without a diagnostic and produce real results from its own images. They are read exactly as
    // installed, because a resource path is relative to the product directory, not to the project.
    const auto root
        = std::filesystem::u8path(QCoreApplication::applicationDirPath().toUtf8().toStdString()) / "examples";
    assert((std::filesystem::is_directory(root)));

    const auto   package = visionrt::readToolsPackage(toolsPkg);
    auto         loader  = std::make_shared<PluginLoader>();
    ToolRegistry registry;
    registry.setNativeProvider(loader);
    registry.registerPackage(package);
    registry.loadNativeImplementations();

    ProjectStorage storage(registry);
    const auto     run = [&](const std::filesystem::path &project, std::size_t nodeCount)
    {
        auto loaded = storage.load(project);
        for (const auto &diagnostic : loaded.diagnostics)
            std::cerr << "LOAD DIAGNOSTIC " << project.filename().string()
                      << ": node=" << (diagnostic.node ? *diagnostic.node : 0) << " field=" << diagnostic.field
                      << " msg=" << diagnostic.message << std::endl;
        assert((loaded.diagnostics.empty()));
        assert((loaded.project.flows.size() == 1));
        assert((loaded.project.flows[0].nodes.size() == nodeCount));
        RuntimeEngine engine(4, root.parent_path());
        const auto    started = engine.start(loaded.project, registry, RunMode::Once);
        assert((started.code == 0));
        auto update = finish(engine);
        for (const auto &node : loaded.project.flows[0].nodes)
        {
            auto result = snapshot(update, node.id);
            if (!result || result->status.code != 0)
                std::cerr << "NODE FAILURE " << project.filename().string() << " node=" << node.id
                          << " tool=" << node.toolId << " code=" << (result ? result->status.code : -1)
                          << " message=" << (result ? result->status.message : std::string{"missing"})
                          << " detail=" << (result ? result->status.detail : std::string{}) << std::endl;
            assert((result && result->status.code == 0));
        }
        printExecutionEvidence(project, loaded.project, update);
        return update;
    };

    const auto branchPath = root / u8"综合示例" / u8"多分支视觉检测" / u8"多分支视觉检测.vrtapp";
    const auto branch = run(branchPath, 5);
    const auto &branchRois = std::get<visionrt::Rectangle>(snapshot(branch, 2)->outputs.at(2)).get();
    assert((branchRois.size() == 1 && branchRois[0].size() == 1));
    const auto &branchCrop = std::get<DataRef<Image>>(snapshot(branch, 3)->outputs.at(2)).get();
    assert((branchCrop.size() == 1 && branchCrop[0].rows == 300 && branchCrop[0].cols == 60));
    const auto &bounds = std::get<visionrt::Rectangle>(snapshot(branch, 3)->outputs.at(3));
    assert(bounds.get() == branchRois);
    assert(std::get<DataRef<Image>>(snapshot(branch, 4)->outputs.at(2)).get().at(0).size() == cv::Size(60, 300));
    QTemporaryDir directory;
    assert(directory.isValid());
    ProjectEditor edit(storage.load(branchPath).project);
    assert(edit.setLiteral("flow_1", 3, 5, std::int32_t{5}));
    auto adjustedProject = edit.project();
    const auto adjustedPath = std::filesystem::path(directory.path().toStdWString()) / "crop.vrtapp";
    storage.save(adjustedProject, adjustedPath);
    const auto adjusted = run(adjustedPath, 5);
    const auto adjustedBounds = std::get<visionrt::Rectangle>(snapshot(adjusted, 3)->outputs.at(3)).at(0, 0);
    assert(adjustedBounds.left() == bounds.at(0, 0).left() - 5 && adjustedBounds.width() == 65);
    for (const auto node : {3, 4})
        assert(std::get<DataRef<Image>>(snapshot(adjusted, node)->outputs.at(2)).get().at(0).size() == cv::Size(65, 300));
    const auto branchRadius
        = nestedOf<std::vector<std::vector<double>>>(std::get<Array>(snapshot(branch, 5)->outputs.at(8)));
    assert((branchRadius.size() == 1 && branchRadius[0].size() == 1));
    assert((std::abs(branchRadius[0][0] - 50.0) < 0.5));

    // Colour recognition: the installed directory contains all 11 cable frames (cable_01..11.png).
    // Verify the default first frame (cable_01.png), every frame in the set, and the reference
    // picture (cable_11.png) whose pose must stay near identity with exact wire order.
    const auto cableFirst = run(root / u8"综合示例" / u8"识别线缆颜色" / u8"识别线缆颜色.vrtapp", 3);
    const auto firstColors = nestedOf<std::vector<std::vector<std::string>>>(
        std::get<Array>(snapshot(cableFirst, 3)->outputs.at(3)));
    assert((firstColors.size() == 1 && firstColors[0].size() == 5));
    const std::vector<std::string> expectedFirst{"red", "purple", "blue", "yellow", "purple"};
    assert((firstColors[0] == expectedFirst));

    const std::vector<std::string> reference{"purple", "red", "blue", "yellow", "purple"};
    const std::vector<std::vector<std::string>> cableColors{
        expectedFirst,
        reference,
        expectedFirst,
        reference,
        reference,
        {    "red", "purple", "blue", "yellow", "unknown"},
        reference,
        {"unknown",    "red", "blue", "yellow",  "purple"},
        {"unknown", "purple", "blue", "yellow",     "red"},
        reference,
        reference
    };
    auto cableLoaded = storage.load(root / u8"综合示例" / u8"识别线缆颜色" / u8"识别线缆颜色.vrtapp");
    assert((cableLoaded.diagnostics.empty()));
    for (int i = 1; i <= 11; ++i)
    {
        auto frameProject = cableLoaded.project;
        frameProject.flows[0].nodes[0].inputs[1].literal
            = std::string("examples/images/识别线缆颜色/cable_") + (i < 10 ? "0" : "") + std::to_string(i) + ".png";
        RuntimeEngine frameEngine(4, root.parent_path());
        assert((frameEngine.start(frameProject, registry, RunMode::Once).code == 0));
        auto frameUpdate = finish(frameEngine);
        for (const auto &node : frameProject.flows[0].nodes)
        {
            auto result = snapshot(frameUpdate, node.id);
            if (!result || result->status.code != 0)
                std::cerr << "CABLE FRAME FAILURE cable_" << i << " node=" << node.id
                          << " msg=" << (result ? result->status.message : std::string{"missing"}) << std::endl;
            assert((result && result->status.code == 0));
        }
        const auto colorResult = snapshot(frameUpdate, 3);
        const auto colors
            = nestedOf<std::vector<std::vector<std::string>>>(std::get<Array>(colorResult->outputs.at(3)));
        assert((colors.size() == 1 && colors[0] == cableColors[i - 1]));
        if (i == 11)
        {
            const auto pose
                = nestedOf<NestedVector<double, 2>>(std::get<Array>(snapshot(frameUpdate, 2)->outputs.at(2)));
            assert((pose.size() == 1 && pose[0].size() == 6));
            assert((std::abs(pose[0][0] - 1.0) < 1e-3 && std::abs(pose[0][4] - 1.0) < 1e-3));
            assert((std::abs(pose[0][1]) < 1e-3 && std::abs(pose[0][3]) < 1e-3));
            assert((std::hypot(pose[0][2], pose[0][5]) <= 0.75));
            assert((std::abs(std::atan2(pose[0][3], pose[0][0]) * 180.0 / 3.14159265358979323846) <= 0.05));
            const auto foundEdges = std::get<Line>(snapshot(frameUpdate, 2)->outputs.at(3)).get();
            assert((foundEdges.size() == 1 && foundEdges[0].size() == 2));
            for (const auto &edge : foundEdges[0]) assert((RegionView(edge).kind() == RoiKind::Segment));

            const auto scores   = nestedOf<std::vector<std::vector<double>>>(std::get<Array>(colorResult->outputs.at(4)));
            const auto ratios   = nestedOf<std::vector<std::vector<double>>>(std::get<Array>(colorResult->outputs.at(5)));
            const auto centerXs = nestedOf<std::vector<std::vector<double>>>(std::get<Array>(colorResult->outputs.at(6)));
            const auto centerYs = nestedOf<std::vector<std::vector<double>>>(std::get<Array>(colorResult->outputs.at(7)));
            const std::vector<std::pair<double, double>> tips{
                {950.0,  652.0},
                {950.0,  819.0},
                {950.0, 1019.0},
                {950.0, 1185.0},
                {950.0, 1395.0}
            };
            for (std::size_t index = 0; index < tips.size(); ++index)
            {
                assert((scores[0][index] > 0.3 && ratios[0][index] > 0.8));
                assert((std::abs(centerXs[0][index] - tips[index].first) < 2.0));
                assert((std::abs(centerYs[0][index] - tips[index].second) < 2.0F));
            }
        }
    }

    std::cout << "[SHIPPED EXAMPLES] installed projects loaded and executed with the installed images\n";
}

void testLogicExpressionPipeline(const std::filesystem::path &toolsPkg, const std::filesystem::path &repoRoot,
                                PythonRuntime &python)
{
    // This fixture branches on the number of files delivered in the current batch.
    QTemporaryDir tmpDir;
    assert((tmpDir.isValid()));
    const auto projectFile = std::filesystem::path(
        testing::copyProjectFixture(repoRoot, tmpDir.path(), u8"逻辑表达式与条件分支.vrtapp").toStdWString());

    const auto   package = visionrt::readToolsPackage(toolsPkg);
    auto         loader  = std::make_shared<PluginLoader>();
    ToolRegistry registry;
    registry.setNativeProvider(loader);
    registry.registerPackage(package);
    registry.loadNativeImplementations();
    setupPython(registry, python);

    ProjectStorage storage(registry);
    auto           loaded = storage.load(projectFile);
    for (const auto &diagnostic : loaded.diagnostics)
        std::cerr << "LOAD DIAGNOSTIC node=" << (diagnostic.node ? *diagnostic.node : 0)
                  << " field=" << diagnostic.field << " msg=" << diagnostic.message << std::endl;
    assert((loaded.diagnostics.empty()));
    assert((loaded.project.flows[0].nodes.size() == 4));

    RuntimeEngine engine(4);
    assert((engine.start(loaded.project, registry, RunMode::Once).code == 0));
    const auto update = finish(engine);

    printExecutionEvidence(repoRoot / "tests/fixtures/projects" / u8"逻辑表达式与条件分支.vrtapp", loaded.project,
                           update);

    // Two paths make a multi-image batch, one image above the threshold.
    const auto expression = snapshot(update, 3);
    assert((expression && expression->status.code == 0));
    assert((std::get<bool>(expression->outputs.at(3))));
    assert((std::abs(std::get<double>(expression->outputs.at(4)) - 1.0) < 1e-6));

    // The branch reads that Bool upstream: the true side runs and the false side reports 1.
    const auto branch = snapshot(update, 4);
    assert((branch && branch->status.code == 0));
    assert((std::get<bool>(branch->outputs.at(2))));
    assert((!std::get<bool>(branch->outputs.at(3))));
    assert((std::get<std::int32_t>(branch->outputs.at(4)) == 0));
    assert((std::get<std::int32_t>(branch->outputs.at(5)) == 1));

    auto single = loaded.project;
    single.flows[0].nodes[0].inputs.at(5).literal = std::int32_t{1};
    RuntimeEngine singleEngine(4);
    assert((singleEngine.start(single, registry, RunMode::Once).code == 0));
    const auto singleUpdate = finish(singleEngine);
    const auto singleExpression = snapshot(singleUpdate, 3);
    const auto singleBranch = snapshot(singleUpdate, 4);
    assert((singleExpression && singleExpression->status.code == 0));
    assert((!std::get<bool>(singleExpression->outputs.at(3))));
    assert((std::get<double>(singleExpression->outputs.at(4)) == 0.0));
    assert((singleBranch && singleBranch->status.code == 0));
    assert((std::get<std::int32_t>(singleBranch->outputs.at(4)) == 1));
    assert((std::get<std::int32_t>(singleBranch->outputs.at(5)) == 0));

    // The authored file must also be what the editor itself would write: saving it again and
    // reloading has to stay free of schema diagnostics.
    const auto saved = projectFile.parent_path() / u8"重新保存.vrtapp";
    storage.save(loaded.project, saved);
    const auto reloaded = storage.load(saved);
    for (const auto &diagnostic : reloaded.diagnostics)
        std::cerr << "RELOAD DIAGNOSTIC field=" << diagnostic.field << " msg=" << diagnostic.message << std::endl;
    assert((reloaded.diagnostics.empty()));
    assert((reloaded.project.flows[0].nodes.size() == 4));

    std::cout << "[EXTENSION EXAMPLES] expression and branch example executed its Python prerequisites\n";
}

void testAdaptiveBinary(const std::filesystem::path &toolsPkg)
{
    const auto   package = visionrt::readToolsPackage(toolsPkg);
    auto         loader  = std::make_shared<PluginLoader>();
    ToolRegistry registry;
    registry.setNativeProvider(loader);
    registry.registerPackage(package);
    registry.loadNativeImplementations();

    const auto *def = registry.find("AdaptiveThreshold");
    assert((def != nullptr));
    assert((def->nameEn == "AdaptiveThreshold"));
    assert((def->kind == ToolKind::Cpp));
    assert((registry.availability("AdaptiveThreshold").state == ToolAvailability::Available));

    auto inst = registry.create("AdaptiveThreshold");
    assert((inst != nullptr));
    assert((inst->initialize({}).code == 0));

    // Fixed input: a grayscale 10x10 image with half 50 and half 200
    cv::Mat mat(10, 10, CV_8UC1);
    mat(cv::Rect(0, 0, 5, 10)).setTo(50);
    mat(cv::Rect(5, 0, 5, 10)).setTo(200);

    DataRef<Image> imgBatch(Image{(mat)});
    Values         inputs;
    inputs.emplace(1, std::move(imgBatch));
    inputs.emplace(2, std::int32_t{3});
    inputs.emplace(3, 5.0);

    auto res = inst->execute(inputs);
    assert((testview::status(res).code == 0));
    const auto *outImages = std::get_if<DataRef<Image>>(&res.outputs[2]);
    assert((outImages && !outImages->get().empty()));
    const auto &outImg = outImages->get()[0];
    assert((outImg.rows == 10 && outImg.cols == 10 && outImg.type() == CV_8UC1));

    assert((inst->release().code == 0));
}

void testRoiProjection(const std::filesystem::path &toolsPkg)
{
    const auto   package = visionrt::readToolsPackage(toolsPkg);
    auto         loader  = std::make_shared<PluginLoader>();
    ToolRegistry registry;
    registry.setNativeProvider(loader);
    registry.registerPackage(package);
    registry.loadNativeImplementations();

    const auto *def = registry.find("ProjectRoi");
    assert((def != nullptr));
    assert((registry.availability("ProjectRoi").state == ToolAvailability::Available));

    auto inst = registry.create("ProjectRoi");
    assert((inst != nullptr));
    assert((inst->initialize({}).code == 0));

    // Fixed input: 100x100 black image with a 20x20 bright square (255) from x=40..60, y=30..50
    cv::Mat mat(100, 100, CV_8UC3, cv::Scalar(0, 0, 0));
    mat(cv::Rect(40, 30, 20, 20)).setTo(cv::Scalar(255, 255, 255));
    DataRef<Image> imgBatch(Image{(mat)});

    Values inputs;
    inputs.emplace(1, std::move(imgBatch));
    inputs.emplace(2, std::string{"x"});
    inputs.emplace(3, std::string{"bright"});
    inputs.emplace(4, std::int32_t{128});
    inputs.emplace(5, std::int32_t{1});
    inputs.emplace(6, std::int32_t{5});
    inputs.emplace(7, std::int32_t{0});
    inputs.emplace(8, std::int32_t{0});

    auto res = inst->execute(inputs);
    if (testview::status(res).code != 0)
    {
        std::cerr << "ROI projection execute failed: " << testview::status(res).message << std::endl;
    }
    assert((testview::status(res).code == 0));
    const auto *outRois = std::get_if<visionrt::Rectangle>(&res.outputs[2]);
    assert((outRois && outRois->get().size() == 1 && !outRois->get()[0].empty()));
    const auto &r = outRois->get()[0][0];
    assert((roiKind(r) == RoiKind::Rectangle));
    assert((std::abs(r[1] - 40.0f) < 1.0f));
    assert((std::abs(r[3] - 20.0f) < 1.0f));

    assert((inst->release().code == 0));
}

void testMissingDependencyHandling(const std::filesystem::path &repoRoot, const std::filesystem::path &toolsPkg)
{
    QTemporaryDir temp;
    assert((temp.isValid()));
    const auto testPkg = std::filesystem::u8path(temp.path().toUtf8().toStdString()) / "package_missing_dep";
    std::filesystem::create_directories(testPkg / "bin");
    std::filesystem::create_directories(testPkg / "tools" / "builtin");
    std::filesystem::copy_file(toolsPkg / "module_index.json", testPkg / "module_index.json");
    std::filesystem::copy(toolsPkg / "tools", testPkg / "tools", std::filesystem::copy_options::recursive);
    for (const auto &entry : std::filesystem::directory_iterator(toolsPkg / "bin"))
    {
        std::filesystem::copy_file(entry.path(), testPkg / "bin" / entry.path().filename());
    }

    const auto appDir     = std::filesystem::u8path(QCoreApplication::applicationDirPath().toUtf8().toStdString());
    auto       pluginADll = appDir.parent_path() / "fixtures" / "test_plugin_a.dll";
    auto       depADll    = appDir.parent_path() / "fixtures" / "test_dep_a.dll";
    if (!std::filesystem::exists(pluginADll))
    {
        pluginADll = repoRoot / "build" / "fixtures" / "test_plugin_a.dll";
        depADll    = repoRoot / "build" / "fixtures" / "test_dep_a.dll";
    }
    if (!std::filesystem::exists(pluginADll))
    {
        std::cout << "[INFO] Skipping plugin missing dependency test (fixtures not found)\n";
        return;
    }

    // Copy test_plugin_a.dll to testPkg/bin, but DO NOT copy its required dependency test_dep_a.dll!
    const auto targetPluginA = testPkg / "bin" / "test_plugin_a.dll";
    std::filesystem::copy_file(pluginADll, targetPluginA);

    const auto package = visionrt::readToolsPackage(testPkg);
    auto       loader  = std::make_shared<PluginLoader>();
    loader->registerPackage(package);

    // 1. Verify valid real Tools package plugin loads successfully
    ToolStatus statusOk;
    const auto cropModPath = loader->resolveModulePath("CropImage");
    assert((!cropModPath.empty()));
    auto cropMod = loader->loadModule(cropModPath, statusOk);
    assert((cropMod != nullptr));
    assert((statusOk.code == 0));

    // 2. Loading test_plugin_a.dll must fail because test_dep_a.dll is missing!
    ToolStatus statusMissing;
    auto       failMod = loader->loadModule(targetPluginA, statusMissing);
    assert((failMod == nullptr));
    assert((statusMissing.code != 0));
    // Diagnostic must contain the module path and the system error
    assert((statusMissing.message.find("test_plugin_a.dll") != std::string::npos));
#ifdef _WIN32
    assert(statusMissing.message.find("126") != std::string::npos
           || statusMissing.message.find("Win32 error") != std::string::npos);
#endif

    // 3. Now copy the missing dependency test_dep_a.dll into testPkg/bin
    const auto targetDepA = testPkg / "bin" / "test_dep_a.dll";
    std::filesystem::copy_file(depADll, targetDepA);

    // 4. Create fresh loader simulating restart: now test_plugin_a.dll loads successfully!
    auto loaderRecovered = std::make_shared<PluginLoader>();
    loaderRecovered->registerPackage(package);
    ToolStatus statusRecovered;
    auto       recoveredMod = loaderRecovered->loadModule(targetPluginA, statusRecovered);
    assert((recoveredMod != nullptr));
    assert((statusRecovered.code == 0));
}

void testRealToolsConcurrencyAndLifecycle(const std::filesystem::path &toolsPkg, const std::filesystem::path &repoRoot,
                                          PythonRuntime &python)
{
    const auto   package = visionrt::readToolsPackage(toolsPkg);
    auto         loader  = std::make_shared<PluginLoader>();
    ToolRegistry registry;
    registry.setNativeProvider(loader);
    registry.registerPackage(package);
    registry.loadNativeImplementations();
    setupPython(registry, python);

    QTemporaryDir tmpDir;
    assert((tmpDir.isValid()));
    const auto projectFile = std::filesystem::path(
        testing::copyProjectFixture(repoRoot, tmpDir.path(), u8"Python图像统计.vrtapp").toStdWString());

    ProjectStorage storage(registry);
    auto           loaded = storage.load(projectFile);
    assert((loaded.diagnostics.empty()));

    // Prepare 2 projects with different inputs (Engine 1: 2 images; Engine 2: 1 image via count=1)
    ProjectDefinition project1           = loaded.project;
    ProjectDefinition project2           = loaded.project;
    project2.flows[0].nodes[0].inputs[5] = {BindingMode::Literal, std::int32_t{1}, {}};

    // Concurrent execution of 2 independent engines sharing registry & plugin loader
    RuntimeEngine engine1(2);
    RuntimeEngine engine2(2);

    auto f1 = std::async(std::launch::async,
                         [&]
                         {
                             assert((engine1.start(project1, registry, RunMode::Once).code == 0));
                             return finish(engine1);
                         });
    auto f2 = std::async(std::launch::async,
                         [&]
                         {
                             assert((engine2.start(project2, registry, RunMode::Once).code == 0));
                             return finish(engine2);
                         });

    auto u1 = f1.get();
    auto u2 = f2.get();

    auto s1_node5 = snapshot(u1, 5);
    auto s2_node5 = snapshot(u2, 5);
    assert((s1_node5 && s1_node5->status.code == 0));
    assert((s2_node5 && s2_node5->status.code == 0));

    // Verify output isolation: Engine 1 produced 2 images, Engine 2 produced 1 image
    auto s1_node1 = snapshot(u1, 1);
    auto s2_node1 = snapshot(u2, 1);
    assert((s1_node1 && s1_node1->status.code == 0));
    assert((s2_node1 && s2_node1->status.code == 0));
    assert((std::get<DataRef<Image>>(s1_node1->outputs.at(2)).get().size() == 2));
    assert((std::get<DataRef<Image>>(s2_node1->outputs.at(2)).get().size() == 1));
    assert((std::get<std::string>(s1_node5->outputs.at(2)) == "Hello, 运行成功!"));
    assert((std::get<std::string>(s2_node5->outputs.at(2)) == "Hello, 运行成功!"));

    // Cross-release snapshot check: engine resets, snapshot retains historical output & pixel memory
    assert((engine1.requestReset().code == 0));
    finish(engine1);
    assert((s1_node5->status.code == 0));
    const auto &retainedImg = std::get<DataRef<Image>>(s1_node1->outputs.at(2)).get()[0];
    assert((retainedImg.cols > 0 && retainedImg.rows > 0));
    const auto *pxPtr = retainedImg.data;
    assert((pxPtr != nullptr));
    volatile std::uint8_t pxVal = *pxPtr;
    assert((pxVal == *pxPtr));

    // Success-then-failure isolation: the 2nd run with an invalid path never exposes the previous
    // run's images. A failed read has no result to publish, so the business port is structurally
    // Missing rather than an empty batch that downstream tools could mistake for "zero images".
    project1.flows[0].nodes[0].inputs[1] = {BindingMode::Literal, std::string{"nonexistent_images_dir"}, {}};
    assert((engine1.start(project1, registry, RunMode::Once).code == 0));
    auto u1_fail       = finish(engine1);
    auto s1_fail_node1 = snapshot(u1_fail, 1);
    assert((s1_fail_node1 && s1_fail_node1->status.code != 0));
    assert((std::holds_alternative<Missing>(s1_fail_node1->outputs.at(2))));
    assert((std::get_if<DataRef<Image>>(&s1_fail_node1->outputs.at(2)) == nullptr));
}

void testDiagnosticPipeline(const std::filesystem::path &toolsPkg, const std::filesystem::path &repoRoot,
                            PythonRuntime &python)
{
    QTemporaryDir tmpDir;
    assert((tmpDir.isValid()));
    const auto tempProjectFile = std::filesystem::path(
        testing::copyProjectFixture(repoRoot, tmpDir.path(), u8"错误诊断.vrtapp").toStdWString());

    const auto   package = visionrt::readToolsPackage(toolsPkg);
    auto         loader  = std::make_shared<PluginLoader>();
    ToolRegistry registry;
    registry.setNativeProvider(loader);
    registry.registerPackage(package);
    registry.loadNativeImplementations();
    setupPython(registry, python);

    ProjectStorage storage(registry);
    auto           loaded = storage.load(tempProjectFile);
    // Node 4 is DefinitionMissing
    bool           foundMissingDef = false;
    for (const auto &d : loaded.diagnostics)
    {
        if (d.node == 4 && d.code == ProjectStorageCode::DefinitionMissing)
        {
            foundMissingDef = true;
            break;
        }
    }
    assert((foundMissingDef));

    RuntimeEngine engine(2);
    assert(std::any_of(loaded.diagnostics.begin(), loaded.diagnostics.end(), [](const auto &diagnostic)
                       { return diagnostic.node == 3 && diagnostic.code == ProjectStorageCode::DefinitionMissing; }));
    const auto startRes = engine.start(loaded.project, registry, RunMode::Once);
    if (startRes.code != 0)
    {
        std::cerr << "Diagnostic pipeline engine.start failed: code=" << startRes.code << " msg=" << startRes.message
                  << std::endl;
    }
    assert((startRes.code == 0));
    auto update = finish(engine);

    // Node 1: read succeeds
    printExecutionEvidence(repoRoot / "tests/fixtures/projects" / u8"错误诊断.vrtapp", loaded.project, update);
    auto s1 = snapshot(update, 1);
    assert((s1 && s1->status.code == 0));

    auto s2 = snapshot(update, 2);
    assert((s2));
    assert((!s2->status));
    // The failed read publishes no batch at all: the port is Missing, so nothing downstream can
    // mistake the failure for a valid empty result.
    assert((std::holds_alternative<Missing>(s2->outputs.at(2))));

    auto s3 = snapshot(update, 3);
    assert((s3));
    assert((s3->disposition == NodeDisposition::Failed && s3->phase == NodePhase::Create));
    assert((s3->status.code == hostCode(ErrorCode::ToolMissing)));

    // Running the flow containing Node 4 (definition missing) fills back ErrorCode::ToolMissing without executing it
    loaded.project.flows[0].runSelected = false;
    loaded.project.flows[1].runSelected = true;
    const auto missingStartStatus       = engine.start(loaded.project, registry, RunMode::Once);
    assert((missingStartStatus));
    const auto missingUpdate = finish(engine);
    const auto s4            = snapshot(missingUpdate, 4);
    assert((s4 && s4->disposition == NodeDisposition::Failed && s4->phase == NodePhase::Create));
    assert((s4->status.code == hostCode(ErrorCode::ToolMissing)));
    assert((s4->status.message.find("unavailable.custom.plugin") != std::string::npos));
    assert((std::get<std::int32_t>(s4->outputs.at(kStatusCodePort)) == hostCode(ErrorCode::ToolMissing)));
    assert((!s4->timing.prepareMeasured && !s4->timing.toolCallMeasured));
    std::cout << "EXPECTED_MISSING_DEFINITION " << s4->status.code << " " << s4->status.message << '\n';
}

void testRealPluginModulePipeline(PythonRuntime &python)
{
    const auto appDir    = std::filesystem::u8path(QCoreApplication::applicationDirPath().toUtf8().toStdString());
    auto       pluginDll = appDir / "test_plugin_module.dll";
    if (!std::filesystem::exists(pluginDll))
    {
        pluginDll = appDir / "bin" / "test_plugin_module.dll";
    }
    assert((std::filesystem::exists(pluginDll)));

    auto loader = std::make_shared<PluginLoader>();
    loader->registerModule("test.plugin.counter", pluginDll);
    loader->registerModule("test.plugin.function", pluginDll);
    loader->registerModule("test.plugin.fail_init", pluginDll);

    ToolRegistry registry;
    registry.setNativeProvider(loader);
    setupPython(registry, python);

    // Register plugin counter tool
    ToolDefinition counterDef;
    counterDef.nameEn  = "test.plugin.counter";
    counterDef.nameZh  = "Plugin Counter";
    counterDef.version = "1.0.0";
    counterDef.kind    = ToolKind::Cpp;

    PortDefinition initParam;
    initParam.id           = 1;
    initParam.nameEn       = "initial";
    initParam.nameZh       = "Initial";
    initParam.type         = {Type::Int};
    initParam.defaultValue = std::int32_t{10};
    counterDef.initParams.push_back(initParam);
    PortDefinition outCount;
    outCount.id     = 2;
    outCount.nameEn = "count";
    outCount.nameZh = "Count";
    outCount.type   = {Type::Int};
    counterDef.outputs.push_back(outCount);
    normalizeToolDefinition(counterDef);
    registry.addDefinition(counterDef);

    // Register plugin function tool
    ToolDefinition funcDef;
    funcDef.nameEn  = "test.plugin.function";
    funcDef.nameZh  = "Plugin Function";
    funcDef.version = "1.0.0";
    funcDef.kind    = ToolKind::Cpp;

    PortDefinition inX;
    inX.id           = 1;
    inX.nameEn       = "x";
    inX.nameZh       = "X";
    inX.type         = {Type::Int};
    inX.defaultValue = std::int32_t{25};
    funcDef.inputs.push_back(inX);
    PortDefinition outY;
    outY.id     = 2;
    outY.nameEn = "y";
    outY.nameZh = "Y";
    outY.type   = {Type::Int};
    funcDef.outputs.push_back(outY);
    normalizeToolDefinition(funcDef);
    registry.addDefinition(funcDef);
    registry.loadNativeImplementations();

    // Build test pipeline: Node 1 (function, x=25 -> y=50), Node 2 (counter, initial=10 -> count=11)
    ProjectDefinition project;
    FlowDefinition    flow;
    flow.id   = "flow_1";
    flow.name = "Real Plugin Flow";

    NodeDefinition n1;
    n1.id               = 1;
    n1.toolId           = "test.plugin.function";
    n1.toolNameSnapshot = "Plugin Function";
    n1.position         = {100, 100};
    InputBinding b1;
    b1.mode    = BindingMode::Literal;
    b1.literal = std::int32_t{25};
    n1.inputs.emplace(1, b1);
    n1.signatures.inputs[1]  = {Type::Int};
    n1.signatures.outputs[2] = {Type::Int};
    flow.nodes.push_back(n1);

    NodeDefinition n2;
    n2.id               = 2;
    n2.toolId           = "test.plugin.counter";
    n2.toolNameSnapshot = "Plugin Counter";
    n2.position         = {300, 100};
    n2.initParams.emplace(1, InputBinding{BindingMode::Literal, std::int32_t{10}, {}});
    n2.signatures.initParams[1] = {Type::Int};
    n2.signatures.outputs[2]    = {Type::Int};
    flow.nodes.push_back(n2);

    project.flows.clear();
    project.flows.push_back(flow);
    project.nextNodeId = 3;

    RuntimeEngine engine(2);
    const auto    startRes = engine.start(project, registry, RunMode::Once);
    assert((startRes.code == 0));
    const auto update = finish(engine);

    auto s1 = snapshot(update, 1);
    assert((s1 && s1->status.code == 0));
    assert((std::get<std::int32_t>(s1->outputs.at(2)) == 50));

    auto s2 = snapshot(update, 2);
    assert((s2 && s2->status.code == 0));
    assert((std::get<std::int32_t>(s2->outputs.at(2)) == 11));

    // Test Save / Reopen consistency
    QTemporaryDir tmpDir;
    assert((tmpDir.isValid()));
    const auto     savePath = std::filesystem::u8path(tmpDir.path().toUtf8().toStdString()) / "plugin_project.vrtapp";
    ProjectStorage storage(registry);
    auto           reconciled = storage.reconcile(project);
    assert((reconciled.diagnostics.empty()));
    project = std::move(reconciled.project);
    storage.save(project, savePath);
    const auto reloaded = storage.load(savePath);
    assert((reloaded.diagnostics.empty()));
    // A reopened project starts a new session: the same engine would keep the counter's instance,
    // which is the point of a stable instance configuration, not of this round-trip check.
    RuntimeEngine reopened(2);
    assert((reopened.start(reloaded.project, registry, RunMode::Once).code == 0));
    const auto reloadedUpdate = finish(reopened);
    auto       rs1            = snapshot(reloadedUpdate, 1);
    assert((rs1 && std::get<std::int32_t>(rs1->outputs.at(2)) == std::get<std::int32_t>(s1->outputs.at(2))));
    auto rs2 = snapshot(reloadedUpdate, 2);
    assert((rs2 && std::get<std::int32_t>(rs2->outputs.at(2)) == std::get<std::int32_t>(s2->outputs.at(2))));
}

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication      app(argc, argv);
    std::filesystem::path installRoot;
    std::filesystem::path repoRoot;
    bool                  installedExamplesOnly = false;

    for (int i = 1; i < argc; ++i)
    {
        std::string arg = argv[i];
        if (arg == "--installed-examples-only")
        {
            installedExamplesOnly = true;
        }
        else if (arg == "--tools-package" && i + 1 < argc)
        {
            installRoot = std::filesystem::path(argv[++i]);
        }
        else if (arg.rfind("--tools-package=", 0) == 0)
        {
            installRoot = std::filesystem::path(arg.substr(16));
        }
        else if (!arg.starts_with("--"))
        {
            repoRoot = std::filesystem::path(arg);
        }
    }

    if (repoRoot.empty())
    {
        repoRoot = std::filesystem::current_path();
    }

    PythonRuntime python(testsupport::pythonEnvironment());

    const auto toolsPkg = resolveToolsPackage(installRoot);
    if (toolsPkg.empty())
    {
        std::cerr << "FATAL: Real VisionTools package not found! "
                     "RT-S03 requires valid tools package."
                  << std::endl;
        return 1;
    }
    std::cout << "[REAL TOOLS PACKAGE] Verified Tools package at: " << toolsPkg.string() << std::endl;

    // Test in a temporary installation directory with Chinese characters and spaces
    QTemporaryDir unicodeTemp;
    assert((unicodeTemp.isValid()));
    const auto unicodePkg
        = std::filesystem::u8path(unicodeTemp.path().toUtf8().toStdString()) / "测试 工具 目录 with space";
    if (!installedExamplesOnly)
        std::filesystem::copy(toolsPkg, unicodePkg, std::filesystem::copy_options::recursive);
    const auto &exampleTools = installedExamplesOnly ? toolsPkg : unicodePkg;

    std::cout << "[TEST] Running real Tools package CPU + Python pipeline in unicode path (RT-S03)..." << std::endl;
    testRealToolsCpuPythonPipeline(exampleTools, repoRoot, python);
    std::cout << "[PASS] Real Tools package CPU + Python pipeline passed." << std::endl;

    std::cout << "[TEST] Running the shipped example projects..." << std::endl;
    testShippedExamples(exampleTools);
    std::cout << "[PASS] Shipped example projects passed." << std::endl;

    std::cout << "[TEST] Running the expression and branch example..." << std::endl;
    testLogicExpressionPipeline(exampleTools, repoRoot, python);
    std::cout << "[PASS] Expression and branch example passed." << std::endl;

    if (installedExamplesOnly)
    {
        testDiagnosticPipeline(exampleTools, repoRoot, python);
        std::cout << "[PASS] Installed CPU, Python and diagnostic examples passed." << std::endl;
        return 0;
    }

    std::cout << "[TEST] Running adaptive binarization fixed input test (RT-S03)..." << std::endl;
    testAdaptiveBinary(unicodePkg);
    std::cout << "[PASS] Adaptive binarization test passed." << std::endl;

    std::cout << "[TEST] Running ROI projection fixed input test (RT-S03)..." << std::endl;
    testRoiProjection(unicodePkg);
    std::cout << "[PASS] ROI projection test passed." << std::endl;

    std::cout << "[TEST] Running concurrent execution & lifecycle test (RT-S03)..." << std::endl;
    testRealToolsConcurrencyAndLifecycle(unicodePkg, repoRoot, python);
    std::cout << "[PASS] Concurrent execution & lifecycle test passed." << std::endl;

    std::cout << "[TEST] Running error diagnostic pipeline example (RT-S03)..." << std::endl;
    testDiagnosticPipeline(unicodePkg, repoRoot, python);
    std::cout << "[PASS] Error diagnostic pipeline passed." << std::endl;

    std::cout << "[TEST] Running missing transitive dependency handling test (RT-S03)..." << std::endl;
    testMissingDependencyHandling(repoRoot, toolsPkg);
    std::cout << "[PASS] Missing transitive dependency handling test passed." << std::endl;

    std::cout << "[TEST DLL] Running mock test_plugin_module pipeline..." << std::endl;
    testRealPluginModulePipeline(python);
    std::cout << "[PASS] Mock test_plugin_module pipeline passed." << std::endl;

    std::cout << "All example contract tests passed successfully!" << std::endl;
    return 0;
}
