#include "core/ToolPackage.h"
#include "ToolResultAssertions.h"
#include "core/NodeContracts.h"
#include "core/ToolRegistry.h"
#include "python_bridge/PythonRuntime.h"
#include "TestPythonEnvironment.h"
#include "core/ExecutionMetrics.h"

#include <QTemporaryDir>
#include <algorithm>
#include <cassert>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>

using namespace visionrt;

int main(int argc, char **argv)
{
    assert(argc == 2 || (argc == 3 && std::string_view(argv[1]) == "--package"));
    const auto argument = std::string(argv[argc - 1]);
    const auto root = std::filesystem::absolute(std::filesystem::path(std::u8string(argument.begin(), argument.end())));
    PythonRuntime runtime(testsupport::pythonEnvironment());
    try
    {
        auto worker = std::async(
            std::launch::async,
            [&]
            {
                const auto   package = readToolsPackage(root);
                QTemporaryDir external;
                assert(external.isValid());
                const auto externalDeclarations = std::filesystem::path(external.path().toStdWString()) / "declarations";
                std::filesystem::create_directories(externalDeclarations);
                {
                    std::ofstream declaration(externalDeclarations / "external.json");
                    declaration << R"({
  "name_en": "test.external.roots",
  "name_zh": "外部根工具",
  "version": "1",
  "implementation": {
    "kind": "python_function",
    "package": "external",
    "file": "tool.py",
    "symbol": "execute"
  },
  "schema_version": 5
})";
                }
                {
                    // A trainer is an ordinary Python tool whose input is a TrainingSet. The view is
                    // keyed by the declared ids and a slice it keeps must outlive the call.
                    std::ofstream declaration(externalDeclarations / "training.json");
                    declaration << R"({
  "name_en": "test.training.view",
  "name_zh": "训练集视图夹具",
  "version": "1",
  "implementation": {
    "kind": "python_function",
    "package": "trainingprobe",
    "file": "tool.py",
    "symbol": "execute"
  },
  "inputs": [
    {
      "id": 1,
      "name_zh": "训练集",
      "type": "training_set"
    }
  ],
  "outputs": [
    {
      "id": 2,
      "name_zh": "摘要",
      "type": "string"
    }
  ],
  "schema_version": 5
})";
                    const auto code = std::filesystem::path(external.path().toStdWString()) / "code";
                    std::filesystem::create_directories(code / "trainingprobe");
                    std::ofstream script(code / "trainingprobe" / "tool.py");
                    script << R"(
kept = None


STATUS_CODE, STATUS_MESSAGE = 0, 1


def execute(inputs):
    global kept
    training = inputs[1]
    if kept is None:
        image = training["images"][7]["pixels"]
        kept = image[1:, 1:]
        return {
            "outputs": {STATUS_CODE: 0, STATUS_MESSAGE: "运行成功", 2: "shape=%d,%d,%d" % image.shape},
            "detail": "",
        }
    return {
        "outputs": {STATUS_CODE: 0, STATUS_MESSAGE: "运行成功", 2: "kept=%d" % int(kept.sum())},
        "detail": "",
    }
)";
                }
                if (argc == 2)
                {
                    const auto code = std::filesystem::path(external.path().toStdWString()) / "code";
                    auto writeFixture = [&](const char *file, const char *pkg, const char *json, const char *py)
                    {
                        std::ofstream dj(externalDeclarations / file);
                        dj << json;
                        std::filesystem::create_directories(code / pkg);
                        std::ofstream sp(code / pkg / "tool.py");
                        sp << py;
                    };
                    writeFixture("exec_mean.json", "exec_mean", R"({
  "name_en": "test.exec.mean", "name_zh": "均值", "version": "1",
  "implementation": {"kind": "python_function", "package": "exec_mean", "file": "tool.py", "symbol": "execute"},
  "inputs": [{"id": 1, "name_zh": "图像", "type": "image"}],
  "outputs": [{"id": 2, "name_zh": "均值", "type": "double[]"}],
  "schema_version": 5
})", R"(
def execute(inputs):
    images = inputs[1]
    if not images:
        return {"outputs": {0: 0, 1: "", 2: []}, "detail": ""}
    if images[0] is None:
        return {"outputs": {0: 1001, 1: "missing"}, "detail": ""}
    return {"outputs": {0: 0, 1: "", 2: [float(im.mean()) for im in images]}, "detail": ""}
)");
                    writeFixture("exec_sizes.json", "exec_sizes", R"({
  "name_en": "test.exec.sizes", "name_zh": "尺寸", "version": "1",
  "implementation": {"kind": "python_function", "package": "exec_sizes", "file": "tool.py", "symbol": "execute"},
  "inputs": [{"id": 1, "name_zh": "图像", "type": "image"}],
  "outputs": [{"id": 2, "name_zh": "尺寸", "type": "int[][]"}],
  "schema_version": 5
})", R"(
def execute(inputs):
    return {"outputs": {0: 0, 1: "", 2: [[int(im.shape[0]), int(im.shape[1])] for im in inputs[1]]}, "detail": ""}
)");
                    writeFixture("exec_roi.json", "exec_roi", R"({
  "name_en": "test.exec.roi", "name_zh": "ROI", "version": "1",
  "implementation": {"kind": "python_function", "package": "exec_roi", "file": "tool.py", "symbol": "execute"},
  "inputs": [{"id": 1, "name_zh": "图像", "type": "image"}],
  "outputs": [{"id": 2, "name_zh": "区域", "type": "rectangle"}],
  "schema_version": 5
})", R"(
def execute(inputs):
    return {"outputs": {0: 0, 1: "", 2: [[[0.0, 0.0, float(im.shape[1]), float(im.shape[0]), 0.0]] for im in inputs[1]]}, "detail": ""}
)");
                    writeFixture("exec_add.json", "exec_add", R"({
  "name_en": "test.exec.add", "name_zh": "加一", "version": "1",
  "implementation": {"kind": "python_function", "package": "exec_add", "file": "tool.py", "symbol": "execute"},
  "inputs": [{"id": 1, "name_zh": "图像", "type": "image"}, {"id": 2, "name_zh": "模式", "type": "string", "default": "copy"}],
  "outputs": [{"id": 2, "name_zh": "图像", "type": "image"}],
  "schema_version": 5
})", R"(
def execute(inputs):
    mode = inputs[2]
    if mode not in ("copy", "inplace"):
        return {"outputs": {0: 1003, 1: "invalid mode"}, "detail": ""}
    if mode == "inplace":
        for im in inputs[1]:
            im += 1
        return {"outputs": {0: 0, 1: "", 2: inputs[1]}, "detail": ""}
    return {"outputs": {0: 0, 1: "", 2: [im.copy() + 1 for im in inputs[1]]}, "detail": ""}
)");
                    writeFixture("exec_counter.json", "exec_counter", R"({
  "name_en": "test.exec.counter", "name_zh": "计数", "version": "1",
  "implementation": {"kind": "python_class", "package": "exec_counter", "file": "tool.py", "symbol": "Counter"},
  "outputs": [{"id": 2, "name_zh": "计数", "type": "int"}],
  "schema_version": 5
})", R"(
class Counter:
    def initialize(self, params):
        self.count = 0
        return {"code": 0, "message": "", "detail": ""}
    def execute(self, inputs):
        self.count += 1
        return {"outputs": {0: 0, 1: "", 2: self.count}, "detail": ""}
    def release(self):
        return {"code": 0, "message": "", "detail": ""}
)");
                }
                const auto overridden = readToolsPackage(
                    root, ToolRoots{externalDeclarations,
                                    std::filesystem::path(external.path().toStdWString()) / "code"});
                assert(std::any_of(overridden.tools.begin(), overridden.tools.end(),
                                   [](const auto &tool) { return tool.definition.nameEn == "test.external.roots"; }));
                ToolRegistry registry;
                for (const auto &tool : package.tools)
                    if (tool.definition.kind == ToolKind::PythonFunction
                        || tool.definition.kind == ToolKind::PythonClass)
                        registry.addDefinition(tool.definition);
                for (const auto &tool : overridden.tools)
                    if (tool.definition.nameEn.starts_with("test.training.") || tool.definition.nameEn.starts_with("test.exec."))
                        registry.addDefinition(tool.definition);
                for (const auto &loaded : runtime.refresh(registry.definitions()))
                {
                    assert(loaded.status);
                    registry.setPythonImplementation(loaded.toolId, runtime.factory(*registry.find(loaded.toolId)),
                                                     loaded.status);
                }
                if (argc == 3)
                {
                    assert(package.index.modules.empty() && package.tools.size() == 1);
                    auto instance = registry.create("test.add");
                    assert(instance->initialize({}).code == 0);
                    const auto result = instance->execute({});
                    assert(testview::status(result).code == 0 && std::get<std::int32_t>(result.outputs.at(2)) == 42);
                    assert(instance->release().code == 0);
                    std::cout << "Pure Python ZIP result: 42\n";
                    return;
                }
                assert(registry.definitions().size() == 10);
                assert(registry.find("HelloFunction") && registry.find("HelloClass")
                       && registry.find("EvaluateExpression") && registry.find("ConditionalBranch"));
                {
                    auto helloFn = registry.create("HelloFunction");
                    assert(helloFn->initialize({}).code == 0);
                    const auto fnRes = helloFn->execute({{1, std::string("VisionRT")}});
                    assert(testview::status(fnRes).code == 0 && std::get<std::string>(fnRes.outputs.at(2)) == "Hello, VisionRT!");
                    assert(helloFn->release().code == 0);

                    auto helloCls = registry.create("HelloClass");
                    assert(helloCls->initialize({{1, std::string("Hi")}}).code == 0);
                    const auto clsRes = helloCls->execute({{1, std::string("VisionRT")}});
                    assert(testview::status(clsRes).code == 0 && std::get<std::string>(clsRes.outputs.at(2)) == "Hi, VisionRT!");
                    assert(helloCls->release().code == 0);
                }
                const auto images = DataRef<Image>(Image{cv::Mat(4, 6, CV_16UC1, cv::Scalar(8))(cv::Rect(1, 1, 3, 2)),
                                                         cv::Mat(4, 5, CV_8UC3, cv::Scalar(2, 2, 2))});
                {
                    auto mean = registry.create("test.exec.mean");
                    assert(mean->initialize({}).code == 0);
                    const auto result = mean->execute({
                        {1, images}
                    });
                    assert(testview::status(result).code == 0 && testview::businessCount(result) == 1);
                    assert((nestedOf<NestedVector<double, 1>>(std::get<Array>(result.outputs.at(2)))
                            == NestedVector<double, 1>{8.0, 2.0}));
                    // A wrong input type never reaches the Python function; the bridge reports it.
                    const auto wrongInput = testview::executionFailure(*mean, {{1, std::int32_t{7}}});
                    assert(!wrongInput.empty());
                    const auto empty = mean->execute({
                        {1, DataRef<Image>(Image{})}
                    });
                    assert(testview::status(empty).code == 0);
                    assert((nestedOf<NestedVector<double, 1>>(std::get<Array>(empty.outputs.at(2))).empty()));
                    assert(mean->release().code == 0);
                }
                {
                    auto       function = registry.create("test.exec.sizes");
                    const auto result   = function->execute({
                        {1, images}
                    });
                    assert(testview::status(result).code == 0);
                    assert((nestedOf<NestedVector<std::int32_t, 2>>(std::get<Array>(result.outputs.at(2)))
                            == NestedVector<std::int32_t, 2>{
                                {2, 3},
                                {4, 5}
                    }));
                }
                {
                    // A numeric host Array reaches Python as an ndarray. The packaged declaration
                    // cannot state variable ports, so the node contract materialises them and the
                    // production bridge converts the Array on the way in.
                    const auto *declaration = registry.find("EvaluateExpression");
                    assert(declaration && declaration->nodeModel == NodeModel::Expression);
                    NodeDefinition node;
                    node.id               = 1;
                    node.toolId           = declaration->nameEn;
                    node.toolNameSnapshot = declaration->nameZh;
                    node.expression       = ExpressionConfig{};
                    node.expression->variables.push_back(
                        {2, "数值", "values", {Type::Array, DType::Double, 1}, false});
                    node.expression->program.push_back(
                        {3, "平均", "average", "mean(values)", {Type::Double}, true});
                    node.expression->nextPortId = 4;
                    auto expression = registry.create(nodeContract(node, *declaration), {});
                    assert(expression->initialize(nodeParameters(node, *declaration)).code == 0);
                    const auto result = expression->execute({
                        {2, Array::fromNested(NestedVector<double, 1>{2.0, 4.0})}
                    });
                    assert(testview::status(result).code == 0);
                    assert(std::get<double>(result.outputs.at(3)) == 3.0);
                    assert(expression->release().code == 0);
                }
                {
                    const auto *declaration = registry.find("ConditionalBranch");
                    assert(declaration && declaration->nodeModel == NodeModel::Condition);
                    NodeDefinition node;
                    node.id               = 2;
                    node.toolId           = declaration->nameEn;
                    node.toolNameSnapshot = declaration->nameZh;
                    node.expression       = ExpressionConfig{};
                    node.expression->variables.push_back(
                        {2, "数值", "values", {Type::Array, DType::Double, 1}, false});
                    node.expression->program.push_back(
                        {3, "成立", "ok", "mean(values) > 2", {Type::Bool}, false});
                    node.expression->nextPortId = 4;
                    auto branch = registry.create(nodeContract(node, *declaration), {});
                    assert(branch->initialize(nodeParameters(node, *declaration)).code == 0);
                    const auto result = branch->execute({
                        {2, Array::fromNested(NestedVector<double, 1>{2.0, 4.0})}
                    });
                    assert(testview::status(result).code == 0);
                    assert(std::get<bool>(result.outputs.at(2)));
                    assert(!std::get<bool>(result.outputs.at(3)));
                    assert(branch->release().code == 0);
                }
                {
                    auto roi = registry.create("test.exec.roi");
                    assert(roi->initialize({}).code == 0);
                    const auto result = roi->execute({
                        {1, images}
                    });
                    assert(testview::status(result).code == 0 && testview::businessCount(result) == 1);
                    const auto &groups = std::get<visionrt::Rectangle>(result.outputs.at(2)).get();
                    assert(groups.size() == 2);
                    assert((groups[0].front() == std::vector<double>{2, 0, 0, 3, 2, 0}));
                    assert((groups[1].front() == std::vector<double>{2, 0, 0, 5, 4, 0}));
                    const auto empty = roi->execute({
                        {1, DataRef<Image>(Image{})}
                    });
                    assert(testview::status(empty).code == 0 && std::get<visionrt::Rectangle>(empty.outputs.at(2)).get().empty());
                    assert(roi->release().code == 0);
                }
                {
                    auto add = registry.create("test.exec.add");
                    assert(add->initialize({}).code == 0);
                    auto copyInput = DataRef<Image>(Image{cv::Mat(2, 3, CV_8UC1, cv::Scalar(10)),
                                                          cv::Mat(2, 3, CV_8UC3, cv::Scalar(20, 20, 20))});
                    const auto copied = add->execute({
                        {1, copyInput},
                        {2, std::string("copy")}
                    });
                    assert(testview::status(copied).code == 0);
                    assert(copyInput.get()[0].at<std::uint8_t>(0, 0) == 10);
                    const auto &copiedImages = std::get<DataRef<Image>>(copied.outputs.at(2)).get();
                    assert(copiedImages.size() == 2);
                    assert(copiedImages[0].at<std::uint8_t>(0, 0) == 11);
                    assert(copiedImages[1].at<cv::Vec3b>(0, 0) == cv::Vec3b(21, 21, 21));
                    assert(copiedImages[0].data != copyInput.get()[0].data);

                    auto inplaceInput = DataRef<Image>(Image{cv::Mat(2, 3, CV_8UC1, cv::Scalar(30))});
                    const auto inplace = add->execute({
                        {1, inplaceInput},
                        {2, std::string("inplace")}
                    });
                    assert(testview::status(inplace).code == 0);
                    assert(inplaceInput.get()[0].at<std::uint8_t>(0, 0) == 31);
                    const auto &inplaceImages = std::get<DataRef<Image>>(inplace.outputs.at(2)).get();
                    assert(inplaceImages[0].data == inplaceInput.get()[0].data);
                    assert(inplaceImages[0].at<std::uint8_t>(0, 0) == 31);

                    const auto invalid = add->execute({
                        {1, copyInput},
                        {2, std::string("other")}
                    });
                    assert(testview::status(invalid).code == 1003 && !invalid.outputs.contains(2));
                    assert(add->release().code == 0);
                }
                {
                    auto first  = registry.create("test.exec.counter");
                    auto second = registry.create("test.exec.counter");
                    assert(first->initialize({}).code == 0 && second->initialize({}).code == 0);
                    assert(std::get<std::int32_t>(first->execute({}).outputs.at(2)) == 1);
                    assert(std::get<std::int32_t>(first->execute({}).outputs.at(2)) == 2);
                    assert(std::get<std::int32_t>(second->execute({}).outputs.at(2)) == 1);
                    assert(first->release().code == 0 && second->release().code == 0);
                }
                {
                    // The trainer reads identity-keyed images and records, then keeps a slice. The
                    // parent set is released before the second call, so only the bridge's owner
                    // chain can keep those pixels readable.
                    const auto makeSet = [](std::uint8_t value)
                    {
                        TrainingSet set;
                        cv::Mat     frame(4, 5, CV_8UC3, cv::Scalar(value, value + 1, value + 2));
                        set.images.emplace(7, trainingFrame(7, frame, ColorOrder::BGR));
                        TrainingRecord record;
                        record.id      = 3;
                        record.imageId = 7;
                        record.fields.emplace(1, std::string("外圈"));
                        set.records.emplace(3, record);
                        return DataRef<TrainingSet>(std::move(set));
                    };
                    auto trainer = registry.create("test.training.view");
                    assert(trainer->initialize({}).code == 0);
                    auto       source = std::make_unique<DataRef<TrainingSet>>(makeSet(10));
                    const auto first  = trainer->execute({
                        {1, *source}
                    });
                    assert(testview::status(first).code == 0);
                    assert(std::get<std::string>(first.outputs.at(2)) == "shape=4,5,3");
                    source.reset();
                    const auto second = trainer->execute({
                        {1, makeSet(1)}
                    });
                    assert(testview::status(second).code == 0);
                    // 3 rows x 4 columns x (10 + 11 + 12) from the released set, not the new one.
                    assert(std::get<std::string>(second.outputs.at(2)) == "kept=396");
                    assert(trainer->release().code == 0);
                }
            });
        worker.get();
        std::cout << "Installed JSON package consumed through PythonRuntime\n";
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
