#include "core/DefinitionJson.h"
#include <QTemporaryDir>
#include <algorithm>
#include <cassert>
#include <iostream>

using namespace visionrt;

int main()
try
{
    QTemporaryDir directory;
    assert(directory.isValid());
    const auto file = std::filesystem::path(directory.path().toStdWString()) / L"声明.json";
    ToolDefinition generic;
    generic.nameEn = "test.generic_training";
    generic.nameZh = "通用训练参数";
    generic.trainParams = {{1, "方向", {Type::Direction}},
                           {2, "第一组区域", {Type::Rectangle}}, {3, "第二组区域", {Type::Circle}},
                           {4, "训练集", {Type::TrainingSet}}};
    generic.initParams = {{1, "初始化图像", {Type::Image}}, {2, "初始化方向", {Type::Direction}}};
    generic.initParams.front().colorOrder = ColorOrder::RGB;
    writeToolDefinitionFile(file, generic);
    const auto genericRestored = parseToolDefinitionFile(file);
    // Host-injected train_params.0 (kModelPathPort) is prepended when trainParams is non-empty.
    assert(genericRestored.trainParams.size() == generic.trainParams.size() + 1);
    assert(genericRestored.trainParams.front().id == kModelPathPort);
    assert(genericRestored.initParams.front().tab == ParameterTab::Initialization);
    assert(genericRestored.initParams.front().colorOrder == ColorOrder::RGB);
    assert(genericRestored.trainParams.front().tab == ParameterTab::Training);

    // Train stage must reject Image parameters in both train_params and dataset fields.
    {
        ToolDefinition invalidTrain = generic;
        invalidTrain.trainParams.push_back({5, "非法训练图像", {Type::Image}});
        bool rejected = false;
        try { validateToolDefinition(invalidTrain); }
        catch (const ContractError &) { rejected = true; }
        assert(rejected);
    }
    {
        ToolDefinition invalidField;
        invalidField.nameEn = "test.invalid_train_field";
        invalidField.nameZh = "非法训练字段";
        PortDefinition ds{1, "样本", {Type::TrainingSet}};
        ds.fields = {{1, "图像字段", {Type::Image}}};
        invalidField.trainParams = {ds};
        bool rejected = false;
        try { validateToolDefinition(invalidField); }
        catch (const ContractError &) { rejected = true; }
        assert(rejected);
    }
    assert(nextFreePortId(ToolDefinition{}, PortStage::Train) == 1);
    assert(toolTabs().front().id == ParameterTab::BasicInput);
    assert(toolTabs()[1].id == ParameterTab::Initialization
           && toolTabs()[2].id == ParameterTab::Training);
    ToolDefinition authored;
    authored.nameEn = "test.persisted";
    authored.nameZh = "声明读写";
    authored.version = "1.0.0";
    authored.kind = ToolKind::Cpp;
    PortDefinition threshold{1, "阈值", {Type::Int}};
    threshold.defaultValue = std::int32_t{123456789};
    threshold.editor = EditorKind::Number;
    threshold.tab = ParameterTab::Detection;
    authored.inputs.push_back(threshold);
    PortDefinition image{2, "输入图像", {Type::Image}};
    image.imageVisible = true;
    authored.inputs.push_back(image);
    PortDefinition output{2, "输出图像", {Type::Image}};
    output.sameGeometryAs = PortRef{PortStage::Inputs, 2};
    output.colorOrder = ColorOrder::BGR;
    output.imageVisible = true;
    authored.outputs.push_back(output);
    PortDefinition regions{1, "参考边", {Type::Rectangle}};
    regions.minRegions = 1;
    regions.maxRegions = 4;
    regions.easyTouch = true;
    PortDefinition dataset{1, "样本", {Type::TrainingSet}};
    dataset.maxRecords = 1;
    dataset.fields = {regions};
    PortDefinition polarity{2, "极性", {Type::String}};
    polarity.defaultValue = std::string("any");
    polarity.options = {PortOption{std::string("any"), "任意"}, PortOption{std::string("dark_to_light"), "暗到亮"}};
    authored.trainParams = {dataset, polarity};
    writeToolDefinitionFile(file, authored);

    auto restored = parseToolDefinitionFile(file);
    const auto count = std::ranges::find(restored.inputs, PortId{1}, &PortDefinition::id);
    assert(count != restored.inputs.end() && std::get<std::int32_t>(count->defaultValue) == 123456789);
    assert(count->editor == EditorKind::Number && count->tab == ParameterTab::Detection);
    assert(std::ranges::find(restored.inputs, PortId{2}, &PortDefinition::id)->imageVisible);
    const auto result = std::ranges::find(restored.outputs, PortId{2}, &PortDefinition::id);
    assert(result != restored.outputs.end() && result->sameGeometryAs == output.sameGeometryAs && result->colorOrder == ColorOrder::BGR);
    assert(restored.trainParams.size() == 3);
    assert(restored.trainParams[0].id == kModelPathPort);
    assert(restored.trainParams[1].type.type == Type::TrainingSet);
    assert(restored.trainParams[1].maxRecords == 1);
    assert(restored.trainParams[1].fields.size() == 1);
    assert(restored.trainParams[1].fields[0].minRegions == 1);
    assert(restored.trainParams[1].fields[0].maxRegions == 4);
    assert(restored.trainParams[1].fields[0].easyTouch);
    assert(restored.trainParams.back().options.back().label == "暗到亮");

    restored.nameZh = "编辑后的声明";
    writeToolDefinitionFile(file, restored);
    const auto edited = parseToolDefinitionFile(file);
    assert(std::get<std::int32_t>(std::ranges::find(edited.inputs, PortId{1}, &PortDefinition::id)->defaultValue) == 123456789);
    std::cout << "declaration save/reopen preserves v5 flattened metadata and exact int32\n";
    return 0;
}
catch (const std::exception &error)
{
    std::cerr << error.what() << '\n';
    return 1;
}
