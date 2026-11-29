#include "core/ToolDefinition.h"

#include "core/ToolPaths.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <set>

namespace visionrt {

std::filesystem::path ToolDefinition::pythonPackage() const
{
    return resolveToolPath(source.roots.python, entry.package);
}

std::filesystem::path ToolDefinition::pythonScript() const
{
    return resolveToolPath(pythonPackage(), entry.file);
}

namespace {

PortId floorId(PortStage stage) noexcept
{
    return stage == PortStage::Outputs ? 2 : 1;
}

void validateNumericPortValue(const PortValue &val, Type type, const std::string &fieldName, PortId portId)
{
    const auto where = "，参数：" + portLabel(portId);
    if (type == Type::Int)
    {
        if (!std::holds_alternative<std::int32_t>(val))
        {
            throw ContractError(fieldName + " type mismatch (expected Int)" + where);
        }
    }
    else if (type == Type::Double)
    {
        if (!std::holds_alternative<double>(val))
        {
            throw ContractError(fieldName + " type mismatch (expected Double)" + where);
        }
        if (!std::isfinite(std::get<double>(val)))
        {
            throw ContractError(fieldName + " must be a finite numeric value" + where);
        }
    }
    else
    {
        throw ContractError(fieldName + " requires an Int or Double port" + where);
    }
}

bool lessNumber(const PortValue &left, const PortValue &right, Type type)
{
    if (type == Type::Int)
        return std::get<std::int32_t>(left) < std::get<std::int32_t>(right);
    return std::get<double>(left) < std::get<double>(right);
}

const PortDefinition *findPort(const std::vector<PortDefinition> &ports, PortId id)
{
    const auto it = std::find_if(ports.begin(), ports.end(), [&](const auto &p) { return p.id == id; });
    return it == ports.end() ? nullptr : &*it;
}

const std::vector<PortDefinition> &stagePorts(const ToolDefinition &def, PortStage stage)
{
    switch (stage)
    {
    case PortStage::Train:
        return def.trainParams;
    case PortStage::Init:
        return def.initParams;
    case PortStage::Inputs:
        return def.inputs;
    case PortStage::Outputs:
        return def.outputs;
    }
    return def.inputs;
}

const PortDefinition *findPort(const ToolDefinition &def, const PortRef &reference)
{
    return findPort(stagePorts(def, reference.stage), reference.id);
}

void requireContiguousBusinessIds(const std::vector<PortDefinition> &ports, PortStage stage, PortId startId,
                                  bool isDatasetField = false)
{
    std::set<PortId> ids;
    for (const auto &port : ports)
        if (isDatasetField || !isReservedPort(stage, port.id))
            ids.insert(port.id);
    PortId expected = startId;
    for (const PortId id : ids)
    {
        if (id != expected)
            throw ContractError(std::string(isDatasetField ? "训练字段" : stageName(stage)) + " 端口编号必须从 "
                                + std::to_string(startId) + " 连续递增，缺少或错位：" + std::to_string(expected));
        ++expected;
    }
}

// A declaration never repeats what the type already says, so an output carries display hints and
// relations only: values, constraints and editors belong to the editing side.
void validatePorts(const std::vector<PortDefinition> &ports, PortStage stage, bool isDatasetField = false)
{
    const bool       output = stage == PortStage::Outputs;
    std::set<PortId> ids;
    int              easyTouchCount = 0;

    for (const auto &port : ports)
    {
        if (!ids.insert(port.id).second)
        {
            throw ContractError("Duplicate " + std::string(stageName(stage)) + " port id: " + std::to_string(port.id));
        }
        if (port.nameZh.empty())
        {
            throw ContractError("Port name_zh must not be empty: " + port.nameZh);
        }

        if (port.typeFrom)
        {
            if (!output)
                throw ContractError("type_from requires a business output: " + port.nameZh);
            if (!isMissing(port.defaultValue) || port.editor != EditorKind::Default || port.minimum || port.maximum
                || port.step || port.decimals || !port.options.empty() || port.optionsProvider != OptionsProvider::None
                || port.image || port.alignment || port.sameGeometryAs || port.colorOrder != ColorOrder::Automatic
                || port.imageVisible || port.easyTouch || port.maxRecords != 0 || !port.fields.empty())
                throw ContractError("type_from cannot have concrete value or display attributes: " + port.nameZh);
            continue;
        }
        validateTypeSpec(port.type);
        if (stage == PortStage::Train && port.type.type == Type::Image)
            throw ContractError("训练阶段不支持图像类型参数：" + port.nameZh);
        if (isDatasetField && port.type.type == Type::TrainingSet)
            throw ContractError("训练数据集字段不能嵌套 training_set：" + port.nameZh);

        if (output)
        {
            if (port.editor != EditorKind::Default || port.minimum || port.maximum || port.step || port.decimals
                || !port.options.empty() || port.optionsProvider != OptionsProvider::None || port.alignment
                || port.easyTouch || port.maxRecords != 0 || !port.fields.empty())
                throw ContractError("输出端口不能包含输入编辑配置：" + port.nameZh);
        }
        if (port.maxRecords != 0 || !port.fields.empty())
        {
            if (stage != PortStage::Train || isDatasetField || port.type != TypeSpec{Type::TrainingSet})
                throw ContractError("max_records 与 fields 仅支持训练阶段的 training_set 参数：" + port.nameZh);
        }
        if (port.type == TypeSpec{Type::TrainingSet})
        {
            if (port.maxRecords < 0)
                throw ContractError("训练记录上限不能为负数：" + port.nameZh);
            validatePorts(port.fields, PortStage::Train, true);
            requireContiguousBusinessIds(port.fields, PortStage::Train, 1, true);
        }
        if (port.easyTouch)
        {
            if (!isShapeType(port.type.type) || !(stage == PortStage::Inputs || isDatasetField))
                throw ContractError("easy_touch 仅支持输入阶段或训练数据集字段的形状端口：" + port.nameZh);
            if (++easyTouchCount > 1)
                throw ContractError("同一输入列表或训练数据集最多声明一个 easy_touch 端口：" + port.nameZh);
        }

        const bool pathEditor = port.editor == EditorKind::Path;
        if (port.editor == EditorKind::Rect && port.type.type != Type::Rectangle)
            throw ContractError("矩形编辑器要求 ROI 类型端口：" + port.nameZh);
        if (pathEditor && port.type != TypeSpec{Type::String})
            throw ContractError("路径编辑器要求 String 类型端口：" + port.nameZh);

        const bool numeric = (port.type.type == Type::Int || port.type.type == Type::Double);
        const bool shape   = isShapeType(port.type.type);
        if (!shape && (port.minRegions != 0 || port.maxRegions != 0))
            throw ContractError("形状数量约束只适用于形状类型端口：" + port.nameZh);
        if (shape)
        {
            if (port.minRegions < 0 || port.maxRegions < 0)
                throw ContractError("形状数量约束不能为负数：" + port.nameZh);
            if (port.maxRegions > 0 && port.minRegions > port.maxRegions)
                throw ContractError("最小值不能大于最大值：" + port.nameZh);
        }
        if (!numeric)
        {
            if (port.minimum.has_value() || port.maximum.has_value() || port.step.has_value()
                || port.decimals.has_value())
            {
                throw ContractError("Numeric constraints (min, max, step, decimals) require an Int or Double port: "
                                    + port.nameZh);
            }
            if (!isMissing(port.defaultValue))
            {
                validateValue(port.type, port.defaultValue);
            }
        }
        else
        {
            if (port.minimum.has_value())
            {
                validateNumericPortValue(*port.minimum, port.type.type, "min", port.id);
            }
            if (port.maximum.has_value())
            {
                validateNumericPortValue(*port.maximum, port.type.type, "max", port.id);
            }
            if (port.minimum.has_value() && port.maximum.has_value())
            {
                if (lessNumber(*port.maximum, *port.minimum, port.type.type))
                {
                    throw ContractError("最小值不能大于最大值：" + port.nameZh);
                }
            }
            if (port.step.has_value())
            {
                validateNumericPortValue(*port.step, port.type.type, "step", port.id);
                const PortValue zero = port.type.type == Type::Int ? PortValue{std::int32_t{0}} : PortValue{0.0};
                if (!lessNumber(zero, *port.step, port.type.type))
                {
                    throw ContractError("步长必须大于零：" + port.nameZh);
                }
            }
            if (port.decimals.has_value() && *port.decimals < 0)
            {
                throw ContractError("小数位数不能为负数：" + port.nameZh);
            }
            if (!isMissing(port.defaultValue))
            {
                validateNumericPortValue(port.defaultValue, port.type.type, "default", port.id);
                if (port.minimum.has_value() && lessNumber(port.defaultValue, *port.minimum, port.type.type))
                {
                    throw ContractError("默认值小于允许的最小值：" + port.nameZh
                                        + "（类型空值不满足约束时必须显式声明 default）");
                }
                if (port.maximum.has_value() && lessNumber(*port.maximum, port.defaultValue, port.type.type))
                {
                    throw ContractError("默认值大于允许的最大值：" + port.nameZh);
                }
            }
        }

        for (const auto &option : port.options)
        {
            const auto &opt = option.value;
            if (numeric)
            {
                validateNumericPortValue(opt, port.type.type, "option", port.id);
                if (port.minimum.has_value() && lessNumber(opt, *port.minimum, port.type.type))
                {
                    throw ContractError("Option is less than min on port: " + port.nameZh);
                }
                if (port.maximum.has_value() && lessNumber(*port.maximum, opt, port.type.type))
                {
                    throw ContractError("Option exceeds max on port: " + port.nameZh);
                }
            }
            else
            {
                validateValue(port.type, opt);
            }
        }
        if (!port.options.empty() && !isMissing(port.defaultValue))
        {
            const bool found = std::any_of(port.options.begin(), port.options.end(),
                                           [&](const auto &opt) { return equalValues(opt.value, port.defaultValue); });
            if (!found)
            {
                throw ContractError("默认值不在可选范围内：" + port.nameZh);
            }
        }

        if (port.image && !isGeometryType(port.type.type))
            throw ContractError("relations.image 需要几何参数：" + port.nameZh);

        if (port.alignment && !isGeometryType(port.type.type))
            throw ContractError("relations.alignment 需要几何参数：" + port.nameZh);

        if (port.colorOrder != ColorOrder::Automatic && port.type.type != Type::Image)
            throw ContractError("display.color_order requires an Image output: " + port.nameZh);

        if (port.imageVisible && port.type.type != Type::Image)
            throw ContractError("display.visible requires an Image port: " + port.nameZh);

        if (port.sameGeometryAs && port.type.type != Type::Image)
            throw ContractError("relations.same_geometry_as requires an Image output: " + port.nameZh);
    }
}

} // namespace

void validateIdentifier(const std::string &value, bool isPort)
{
    const auto letter = [](char c)
    {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
    };
    if (value.empty() || (!letter(value.front()) && value.front() != '_')
        || !std::all_of(value.begin(), value.end(), [&](char c)
                        { return letter(c) || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-'; }))
    {
        throw ContractError("ID must be a stable English identifier: " + value);
    }
    if (isPort && value.starts_with("__"))
        throw ContractError("Port ID uses reserved __ prefix: " + value);
}

std::string categoryPath(const ToolDefinition &def)
{
    std::string path;
    for (const auto &name : def.categories) path += (path.empty() ? "" : "/") + name;
    return path;
}

const char *editorLabel(EditorKind editor)
{
    static constexpr const char *labels[] = {"默认", "数值", "文本", "布尔",     "开关",     "递归",   "路径",
                                             "数组", "区域", "矩形", "条件公式", "上层条件", "表达式", "合流类型"};
    return labels[static_cast<int>(editor)];
}

std::vector<EditorKind> editorChoices(const TypeSpec &type)
{
    if (isShapeType(type.type))
        return type.type == Type::Rectangle ? std::vector{EditorKind::Roi, EditorKind::Rect, EditorKind::Array}
                                           : std::vector{EditorKind::Roi, EditorKind::Array};
    switch (type.type)
    {
    case Type::Int:
    case Type::Double:
        return {EditorKind::Number};
    case Type::Bool:
        return {EditorKind::Bool, EditorKind::Switch};
    case Type::String:
        return {EditorKind::Text, EditorKind::Path};
    case Type::Array:
    case Type::Direction:
    case Type::CoordinateFrame2D:
    case Type::TrainingSet:
        return {EditorKind::Array, EditorKind::Recursive};
    case Type::Image:
        return {};
    }
    return {};
}

void stripHostPorts(ToolDefinition &def)
{
    for (auto *list : {&def.initParams, &def.inputs, &def.outputs, &def.trainParams})
    {
        const auto stage = list == &def.outputs     ? PortStage::Outputs
                         : list == &def.inputs      ? PortStage::Inputs
                         : list == &def.trainParams ? PortStage::Train
                                                    : PortStage::Init;
        std::erase_if(*list, [stage](const PortDefinition &port) { return isReservedPort(stage, port.id); });
    }
}

std::span<const ParameterTabDefinition> toolTabs() noexcept
{
    static constexpr std::array<ParameterTabDefinition, 6> tabs{{
        {ParameterTab::BasicInput, "基本输入"}, {ParameterTab::Initialization, "初始化"},
        {ParameterTab::Training, "训练"}, {ParameterTab::Preprocess, "预处理"},
        {ParameterTab::Detection, "检测"}, {ParameterTab::Postprocess, "结果处理"}}};
    return tabs;
}

PortValue portDefault(const PortDefinition &port)
{
    if (const auto *array = std::get_if<Array>(&port.defaultValue))
        return array->clone();
    return port.defaultValue;
}

PortId nextFreePortId(const ToolDefinition &def, PortStage stage)
{
    std::set<PortId> used;
    for (const auto &port : stagePorts(def, stage)) used.insert(port.id);
    for (std::uint64_t candidate = floorId(stage); candidate <= std::numeric_limits<PortId>::max(); ++candidate)
        if (!used.contains(static_cast<PortId>(candidate)))
            return static_cast<PortId>(candidate);
    throw ContractError("端口编号已耗尽：" + std::string(stageName(stage)));
}

namespace {

std::vector<PortDefinition> &mutableStagePorts(ToolDefinition &def, PortStage stage)
{
    switch (stage)
    {
    case PortStage::Train:
        return def.trainParams;
    case PortStage::Init:
        return def.initParams;
    case PortStage::Inputs:
        return def.inputs;
    case PortStage::Outputs:
        return def.outputs;
    }
    return def.inputs;
}

bool valueFitsType(const PortValue &value, const TypeSpec &type)
{
    if (isMissing(value))
        return true;
    try
    {
        validateValue(type, value);
        return true;
    }
    catch (const ContractError &)
    {
        return false;
    }
}

// Editor kinds are type affinities, not permissions: a value editor that cannot show the new type
// would silently misrepresent every field it renders. The generic list editor is declared for ROI
// as well as Array, which is how the installed tools already use it.
bool editorFitsType(EditorKind editor, const TypeSpec &type)
{
    if (editor == EditorKind::Default)
        return true;
    const auto choices = editorChoices(type);
    return std::find(choices.begin(), choices.end(), editor) != choices.end();
}

bool sameReference(const PortRef &reference, PortStage stage, PortId id)
{
    return reference.stage == stage && reference.id == id;
}

} // namespace

std::vector<std::string> retypePort(ToolDefinition &def, PortStage stage, PortId id, TypeSpec newType)
{
    validateTypeSpec(newType);
    if (stage == PortStage::Train && newType.type == Type::Image)
        throw ContractError("训练阶段不支持图像类型参数：" + portLabel(id));
    if (isReservedPort(stage, id))
        throw ContractError("宿主公共端口不能改类型：" + portLabel(id));

    auto      &ports = mutableStagePorts(def, stage);
    const auto found
        = std::find_if(ports.begin(), ports.end(), [id](const PortDefinition &port) { return port.id == id; });
    if (found == ports.end())
        throw ContractError("找不到要改型的参数：" + portLabel(id));

    PortDefinition &port = *found;
    const PortRef   reference{stage, id};
    if (port.typeFrom)
        throw ContractError("派生类型参数不能直接改类型：" + portLabel(id));

    // A host output derives its type from these parameters; changing one would leave that output
    // without a type, so the edit is refused before anything is touched.
    for (const auto &output : def.outputs)
    {
        if (!output.typeFrom)
            continue;
        if (sameReference(output.typeFrom->flowParameter, stage, id)
            || sameReference(output.typeFrom->nodeParameter, stage, id)
            || sameReference(output.typeFrom->portParameter, stage, id))
            throw ContractError("参数被输出 " + portLabel(output.id) + " 的类型来源引用，不能改类型");
    }

    if (port.type == newType)
        return {};

    const TypeSpec           oldType = port.type;
    std::vector<std::string> cleared;
    const auto               note = [&cleared](std::string text)
    {
        cleared.push_back(std::move(text));
    };

    port.type = newType;

    // A value the new type cannot hold falls back to the type's own empty value; a default that
    // survives is left exactly as authored.
    const bool explicitDefault
        = !isMissing(port.defaultValue) && !equalValues(port.defaultValue, defaultValue(oldType));
    if (!valueFitsType(port.defaultValue, newType))
    {
        port.defaultValue = defaultValue(newType);
        if (explicitDefault)
            note("默认值");
    }

    // Scalar constraints mean the same thing only inside one numeric kind: an int bound is not a
    // float bound, so crossing kinds clears them instead of reinterpreting the numbers.
    const bool keepsNumericConstraints
        = oldType.type == newType.type && (newType.type == Type::Int || newType.type == Type::Double);
    if (!keepsNumericConstraints)
    {
        if (port.minimum)
        {
            port.minimum.reset();
            note("最小值");
        }
        if (port.maximum)
        {
            port.maximum.reset();
            note("最大值");
        }
        if (port.step)
        {
            port.step.reset();
            note("步长");
        }
        if (port.decimals)
        {
            port.decimals.reset();
            note("小数位");
        }
        if (!port.options.empty())
        {
            port.options.clear();
            note("候选值");
        }
        if (port.optionsProvider != OptionsProvider::None)
        {
            port.optionsProvider = OptionsProvider::None;
            note("候选来源");
        }
    }

    if (!editorFitsType(port.editor, newType))
    {
        port.editor = EditorKind::Default;
        note("编辑器");
    }

    // Relations a port carries describe what its own value is.
    if (port.image && !isGeometryType(newType.type))
    {
        port.image.reset();
        note("图像关联");
    }
    if (port.alignment && !isGeometryType(newType.type))
    {
        port.alignment.reset();
        note("对齐关系");
    }
    if (port.sameGeometryAs && newType.type != Type::Image)
    {
        port.sameGeometryAs.reset();
        note("同几何关系");
    }
    if (port.colorOrder != ColorOrder::Automatic && newType.type != Type::Image)
    {
        port.colorOrder = ColorOrder::Automatic;
        note("颜色次序");
    }
    if (port.imageVisible && newType.type != Type::Image)
    {
        port.imageVisible = false;
        note("图像显示");
    }
    if (port.easyTouch && !isShapeType(newType.type))
    {
        port.easyTouch = false;
        note("EasyTouch");
    }
    if ((port.maxRecords != 0 || !port.fields.empty()) && newType != TypeSpec{Type::TrainingSet})
    {
        port.maxRecords = 0;
        port.fields.clear();
        note("训练数据集字段");
    }

    // References other ports make to this one stay valid only while it still satisfies them.
    for (auto *list : {&def.initParams, &def.inputs, &def.outputs, &def.trainParams})
    {
        for (auto &other : *list)
        {
            if (&other == &port)
                continue;
            const auto pointsHere = [&](const std::optional<PortRef> &ref)
            {
                return ref && sameReference(*ref, stage, id);
            };
            const auto owner = "端口 " + std::to_string(other.id) + " 的";
            if (pointsHere(other.image) && newType.type != Type::Image)
            {
                other.image.reset();
                note(owner + "图像关联");
            }
            if (pointsHere(other.sameGeometryAs) && newType.type != Type::Image)
            {
                other.sameGeometryAs.reset();
                note(owner + "同几何关系");
            }
            if (pointsHere(other.alignment) && newType != kAlignmentType)
            {
                other.alignment.reset();
                note(owner + "对齐关系");
            }
        }
    }

    // Smart selection may only propose into a writable, non-image input.

    // The declaration-driven scope names one picture and writes into typed targets. A picture that
    // stops being an Image takes the whole point-selection capability with it; an image target that
    // can no longer hold a value is dropped from the write list.

    return cleared;
}

std::vector<std::string> erasePort(ToolDefinition &def, PortStage stage, PortId id)
{
    if (isReservedPort(stage, id))
        throw ContractError("宿主公共端口不能删除：" + portLabel(id));

    auto      &ports = mutableStagePorts(def, stage);
    const auto found
        = std::find_if(ports.begin(), ports.end(), [id](const PortDefinition &port) { return port.id == id; });
    if (found == ports.end())
        throw ContractError("找不到要删除的参数：" + portLabel(id));

    // A host output takes its type from this parameter; deleting it would leave that output without a
    // type, so the deletion is refused before anything is touched.
    for (const auto &output : def.outputs)
    {
        if (!output.typeFrom)
            continue;
        if (sameReference(output.typeFrom->flowParameter, stage, id)
            || sameReference(output.typeFrom->nodeParameter, stage, id)
            || sameReference(output.typeFrom->portParameter, stage, id))
            throw ContractError("参数被输出 " + portLabel(output.id) + " 的类型来源引用，不能删除");
    }

    std::vector<std::string> cleared;
    const auto               note = [&cleared](std::string text)
    {
        cleared.push_back(std::move(text));
    };

    // References other ports make to this one would dangle; each is dropped and named, so the editor
    // reports the exact loss instead of failing validation with a dangling reference later.
    for (auto *list : {&def.initParams, &def.inputs, &def.outputs, &def.trainParams})
    {
        for (auto &other : *list)
        {
            if (&other == &*found)
                continue;
            const auto pointsHere = [&](const std::optional<PortRef> &ref)
            {
                return ref && sameReference(*ref, stage, id);
            };
            const auto owner = "端口 " + std::to_string(other.id) + " 的";
            if (pointsHere(other.image))
            {
                other.image.reset();
                note(owner + "图像关联");
            }
            if (pointsHere(other.sameGeometryAs))
            {
                other.sameGeometryAs.reset();
                note(owner + "同几何关系");
            }
            if (pointsHere(other.alignment))
            {
                other.alignment.reset();
                note(owner + "对齐关系");
            }
        }
    }

    ports.erase(found);
    return cleared;
}

void normalizeToolDefinition(ToolDefinition &def)
{
    for (auto &port : def.initParams) port.tab = ParameterTab::Initialization;

    const bool hasBusinessTrainParams = std::any_of(
        def.trainParams.begin(), def.trainParams.end(),
        [](const PortDefinition &port) { return !isReservedPort(PortStage::Train, port.id); });
    if (hasBusinessTrainParams)
    {
        std::vector<PortDefinition> trainParams;
        trainParams.reserve(def.trainParams.size() + 1);
        trainParams.push_back(hostPort(PortStage::Train, kModelPathPort));
        for (auto &port : def.trainParams)
        {
            if (isReservedPort(PortStage::Train, port.id))
                continue;
            port.tab = ParameterTab::Training;
            for (auto &field : port.fields)
            {
                field.tab = ParameterTab::Training;
                if (isMissing(field.defaultValue))
                    field.defaultValue = defaultValue(field.type);
            }
            trainParams.push_back(std::move(port));
        }
        def.trainParams = std::move(trainParams);
    }
    else
    {
        def.trainParams.clear();
    }

    // Every contract carries the two status outputs, whatever the node model: the tool writes them
    // like any other port and the host never adds or rewrites one. Materialising here keeps a
    // hand-built contract and a parsed declaration identical.
    std::vector<PortDefinition> outputs;
    outputs.reserve(def.outputs.size() + 2);
    for (const PortId id : {kStatusCodePort, kStatusMessagePort}) outputs.push_back(hostPort(PortStage::Outputs, id));
    for (auto &port : def.outputs)
        if (!isReservedPort(PortStage::Outputs, port.id))
            outputs.push_back(std::move(port));
    def.outputs = std::move(outputs);

    if (def.nodeModel == NodeModel::Fixed)
    {
        std::vector<PortDefinition> inputs;
        inputs.reserve(def.inputs.size() + 1);
        inputs.push_back(hostPort(PortStage::Inputs, kUpstreamStatusPort));
        for (auto &port : def.inputs)
        {
            if (!isReservedPort(PortStage::Inputs, port.id))
            {
                inputs.push_back(std::move(port));
                continue;
            }
            if (port.type != TypeSpec{Type::Int})
                throw ContractError("upstream_status 必须是 Int 输入：" + def.nameEn);
            if (port.typeFrom)
                throw ContractError("upstream_status 不能由 type_from 派生：" + def.nameEn);
            if (!port.options.empty() || port.optionsProvider != OptionsProvider::None)
                throw ContractError("upstream_status 不接受 options 约束：" + def.nameEn);
            if (port.minimum || port.maximum || port.step || port.decimals)
                throw ContractError("upstream_status 不接受数值范围约束：" + def.nameEn);
            if (!isMissing(port.defaultValue) && !equalValues(port.defaultValue, PortValue{std::int32_t{0}}))
                throw ContractError("upstream_status 的默认值必须为 0：" + def.nameEn);
        }
        def.inputs = std::move(inputs);
    }
    else
    {
        // A derived model keeps input 0 reserved but is never handed an upstream status.
        std::erase_if(def.inputs,
                      [](const PortDefinition &port) { return isReservedPort(PortStage::Inputs, port.id); });
    }

    // The one place a port without an explicit default receives the type's empty value. A status
    // port keeps Missing: the run's status, not a 0, says whether the tool succeeded.
    for (auto *list : {&def.initParams, &def.inputs, &def.outputs, &def.trainParams})
        for (auto &port : *list)
            if (!port.typeFrom
                && !isReservedPort(list == &def.outputs     ? PortStage::Outputs
                                   : list == &def.inputs    ? PortStage::Inputs
                                   : list == &def.trainParams ? PortStage::Train
                                                              : PortStage::Init,
                                   port.id)
                && isMissing(port.defaultValue))
                port.defaultValue = defaultValue(port.type);
}

void validateToolDefinition(const ToolDefinition &def)
{
    validateIdentifier(def.nameEn, false);
    if (def.nameZh.empty())
    {
        throw ContractError("Tool name_zh must not be empty: " + def.nameEn);
    }
    if (def.version.empty())
    {
        throw ContractError("Tool version must not be empty: " + def.nameEn);
    }

    const int kindInt = static_cast<int>(def.kind);
    if (kindInt < 0 || kindInt > 3)
    {
        throw ContractError("Unknown tool kind on: " + def.nameEn);
    }

    if (def.kind == ToolKind::PythonFunction || def.kind == ToolKind::PythonClass)
    {
        if (def.entry.package.empty() || def.entry.file.empty() || def.entry.symbol.empty())
        {
            throw ContractError(
                "Python tool requires implementation.package, implementation.file and implementation.symbol: "
                + def.nameEn);
        }
        for (const auto &path : {def.entry.package, def.entry.file})
            if (path.is_absolute() || path.has_root_name() || path.has_root_directory()
                || *path.lexically_normal().begin() == "..")
                throw ContractError("Python entry paths must remain inside their selected root: " + def.nameEn);
        if (def.entry.file.extension() != ".py")
            throw ContractError("Python implementation.file must name a .py source: " + def.nameEn);
    }
    else if (!def.entry.package.empty() || !def.entry.file.empty() || !def.entry.symbol.empty())
        throw ContractError("Non-Python tool cannot declare a Python entry: " + def.nameEn);
    for (const auto &resource : def.resources)
        if (resource.empty() || resource.is_absolute() || resource.has_root_name() || resource.has_root_directory())
            throw ContractError("resources must contain relative paths: " + def.nameEn);
    if (def.kind == ToolKind::Host && def.hostBinding.empty())
        throw ContractError("宿主工具必须声明 implementation.binding：" + def.nameEn);
    if (def.kind != ToolKind::Host && !def.hostBinding.empty())
        throw ContractError("非宿主工具不能声明 implementation.binding：" + def.nameEn);

    validatePorts(def.initParams, PortStage::Init);
    validatePorts(def.trainParams, PortStage::Train);
    validatePorts(def.inputs, PortStage::Inputs);
    validatePorts(def.outputs, PortStage::Outputs);

    requireContiguousBusinessIds(def.inputs, PortStage::Inputs, 1);
    requireContiguousBusinessIds(def.outputs, PortStage::Outputs, 2);
    requireContiguousBusinessIds(def.trainParams, PortStage::Train, 1);
    if (def.nodeModel == NodeModel::Fixed)
        requireContiguousBusinessIds(def.initParams, PortStage::Init, 1);

    if (!def.trainParams.empty())
    {
        const auto *modelPort = findPort(def.trainParams, kModelPathPort);
        if (!modelPort || modelPort->type != TypeSpec{Type::String})
            throw ContractError("带训练参数的工具必须包含宿主模型路径端口 train_params.0：" + def.nameEn);
        const bool hasBusiness = std::any_of(
            def.trainParams.begin(), def.trainParams.end(),
            [](const PortDefinition &port) { return !isReservedPort(PortStage::Train, port.id); });
        if (!hasBusiness)
            throw ContractError("train_params 不能仅包含宿主模型路径端口：" + def.nameEn);
    }

    const auto requireImage = [&](const PortRef &reference, const char *context)
    {
        const auto *target = findPort(def, reference);
        if (!target || target->type.type != Type::Image)
            throw ContractError(std::string(context) + " must reference an Image port: " + formatPortRef(reference));
    };

    for (const auto *list : {&def.initParams, &def.inputs, &def.outputs, &def.trainParams})
        for (const auto &port : *list)
        {
            if (port.image)
            {
                if (list == &def.outputs && port.image->stage == PortStage::Outputs && port.image->id == port.id)
                    throw ContractError("relations.image must not reference itself: " + port.nameZh);
                requireImage(*port.image, "relations.image");
            }
            if (port.sameGeometryAs)
                requireImage(*port.sameGeometryAs, "relations.same_geometry_as");
        }

    for (const auto &port : def.outputs)
    {
        if (port.typeFrom)
        {
            if (def.kind != ToolKind::Host)
                throw ContractError("type_from 仅适用于宿主工具：" + def.nameEn);
            for (const auto &reference : {port.typeFrom->flowParameter, port.typeFrom->nodeParameter})
            {
                if (reference.stage != PortStage::Init)
                    throw ContractError("type_from must reference initialization parameters: "
                                        + formatPortRef(reference));
                const auto *target = findPort(def.initParams, reference.id);
                if (!target || target->typeFrom || target->type != TypeSpec{Type::String})
                    throw ContractError("type_from must reference a String initialization parameter: "
                                        + formatPortRef(reference));
            }
            if (port.typeFrom->portParameter.stage != PortStage::Init)
                throw ContractError("type_from must reference initialization parameters: "
                                    + formatPortRef(port.typeFrom->portParameter));
            const auto *sourcePort = findPort(def.initParams, port.typeFrom->portParameter.id);
            if (!sourcePort || sourcePort->typeFrom || sourcePort->type != TypeSpec{Type::Int})
                throw ContractError("type_from 的端口参数必须是 Int 初始化参数："
                                    + formatPortRef(port.typeFrom->portParameter));
        }
    }

    for (const auto &[stage, ports] : {std::pair{PortStage::Init, &def.initParams}, {PortStage::Train, &def.trainParams},
                                      {PortStage::Inputs, &def.inputs}, {PortStage::Outputs, &def.outputs}})
      for (const auto &port : *ports)
    {
        if (!port.alignment)
            continue;
        const auto *target = findPort(def, *port.alignment);
        if (!target || *port.alignment == PortRef{stage, port.id} || target->typeFrom
            || target->type != kAlignmentType)
            throw ContractError("relations.alignment 必须引用另一个二维浮点数数组输入：" + port.nameZh);
    }

    const auto requireParameter = [&](PortId id, const char *label)
    {
        const auto *parameter = findPort(def.initParams, id);
        if (!parameter || parameter->type != TypeSpec{Type::Array, DType::String, 2})
            throw ContractError(std::string("节点模型需要二维字符串数组初始化参数：") + label + "（" + portLabel(id)
                                + "）");
    };
    switch (def.nodeModel)
    {
    case NodeModel::Fixed:
        break;
    case NodeModel::Expression:
    case NodeModel::Condition:
        if (def.kind != ToolKind::PythonClass)
            throw ContractError("表达式与条件节点必须使用 Python 类：" + def.nameEn);
        requireParameter(kVariablesInitPort, "variables");
        requireParameter(kProgramInitPort, "program");
        if (def.nodeModel == NodeModel::Condition)
        {
            const auto *mode = findPort(def.initParams, kConditionModePort);
            const bool  validMode
                = mode && mode->type == TypeSpec{Type::Int} && mode->options.size() == 2
               && std::any_of(
                      mode->options.begin(), mode->options.end(), [](const auto &value)
                      { return equalValues(value.value, PortValue{std::int32_t{static_cast<int>(BindingMode::Literal)}}); })
               && std::any_of(
                      mode->options.begin(), mode->options.end(), [](const auto &value)
                      { return equalValues(value.value, PortValue{std::int32_t{static_cast<int>(BindingMode::Upstream)}}); })
               && equalValues(mode->defaultValue, PortValue{std::int32_t{static_cast<int>(BindingMode::Literal)}});
            if (!validMode)
                throw ContractError("条件节点必须声明整数条件来源，选项 Literal/Upstream，默认 Literal：" + def.nameEn);
            const std::array<PortId, 4> branches{2, 3, 4, 5};
            if (def.outputs.size() != 6
                || !std::all_of(branches.begin(), branches.end(), [&](PortId id) { return findPort(def.outputs, id); }))
                throw ContractError("条件节点必须声明两个布尔输出与两路状态输出：" + def.nameEn);
        }
        break;
    case NodeModel::Select:
        if (def.kind != ToolKind::Host)
            throw ContractError("合流节点必须是宿主工具：" + def.nameEn);
        if (!def.inputs.empty() || def.outputs.size() != 2)
            throw ContractError("合流节点端口由节点类型派生，声明中不能固定声明：" + def.nameEn);
        break;
    }

    if (def.visibility == ToolVisibility::Internal)
    {
        if (def.nodeModel != NodeModel::Fixed)
            throw ContractError("辅助工具必须是固定节点且不能声明交互或能力映射：" + def.nameEn);
        if (def.kind == ToolKind::Host)
            throw ContractError("辅助工具不能是宿主工具：" + def.nameEn);
    }
}

} // namespace visionrt
