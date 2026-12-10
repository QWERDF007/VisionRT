#include "core/ProjectEditor.h"
#include "core/NodeContracts.h"

#include <algorithm>
#include <limits>
#include <set>
#include <unordered_map>
#include <utility>

namespace visionrt {

const std::optional<SourcePort> &effectiveSource(const InputBinding &binding)
{
    static const std::optional<SourcePort> none;
    return binding.mode == BindingMode::Upstream ? binding.source : none;
}

namespace {
constexpr auto maximumCounter = std::numeric_limits<std::uint64_t>::max();

void requireIncrement(std::uint64_t value)
{
    if (value == maximumCounter)
        throw ContractError("工程配置修订计数已耗尽");
}

void requireEditable(const NodeDefinition &node)
{
    if (!node.unresolved.isEmpty())
        throw ContractError("工具定义缺失，参数只读：" + node.toolId);
}

const NodeDefinition &findNode(const FlowDefinition &flow, NodeId id)
{
    const auto found
        = std::find_if(flow.nodes.begin(), flow.nodes.end(), [id](const auto &node) { return node.id == id; });
    if (found == flow.nodes.end())
        throw ContractError("节点不属于当前流程：" + std::to_string(id));
    return *found;
}

NodeDefinition &findNode(FlowDefinition &flow, NodeId id)
{
    return const_cast<NodeDefinition &>(findNode(std::as_const(flow), id));
}

const TypeSpec &signature(const TypeMap &types, PortId port)
{
    const auto found = types.find(port);
    if (found == types.end())
        throw ContractError("端口缺少类型声明：" + portLabel(port));
    return found->second;
}

const InputBinding &stageBinding(const NodeDefinition &node, PortStage stage, PortId port)
{
    const auto &bindings = node.stageBindings(stage);
    const auto  found    = bindings.find(port);
    if (found == bindings.end())
        throw ContractError("端口不存在：" + portLabel(port));
    return found->second;
}

bool defaultsToUpstream(PortStage stage, const PortDefinition &port)
{
    return port.type.type == Type::Image
        || isMissing(port.defaultValue)
        || (stage == PortStage::Inputs && isReservedPort(PortStage::Inputs, port.id));
}

InputBinding defaultBinding(const PortDefinition &port, PortStage stage)
{
    return InputBinding{defaultsToUpstream(stage, port) ? BindingMode::Upstream : BindingMode::Literal,
                        copyProjectLiteral(port.defaultValue),
                        {}};
}

void validateLiteral(const TypeSpec &type, const PortValue &value)
{
    validateValue(type, value);
}


bool sameEffectiveValue(const InputBinding &left, const InputBinding &right)
{
    if (effectiveSource(left) || effectiveSource(right))
        return effectiveSource(left) == effectiveSource(right);
    if (left.mode == BindingMode::Literal && right.mode == BindingMode::Literal)
        return equalValues(left.literal, right.literal);
    return (left.mode == BindingMode::Upstream || isMissing(left.literal))
        && (right.mode == BindingMode::Upstream || isMissing(right.literal));
}

PortRelations deriveRelations(const FlowDefinition &flow, NodeId replacedNode = 0,
                              PortStage replacedStage = PortStage::Inputs, PortId replacedInput = 0,
                              const InputBinding *replacement = nullptr)
{
    std::unordered_map<NodeId, const NodeDefinition *> nodes;
    nodes.reserve(flow.nodes.size());
    for (const auto &node : flow.nodes)
    {
        if (!nodes.emplace(node.id, &node).second)
            throw ContractError("节点标识重复：" + std::to_string(node.id));
    }
    PortRelations result;
    for (const auto &target : flow.nodes)
    {
        for (const auto stage : kParameterStages)
        {
            for (const auto &[input, stored] : target.stageBindings(stage))
            {
                const auto &binding = replacement && target.id == replacedNode && stage == replacedStage
                                           && input == replacedInput
                                        ? *replacement
                                        : stored;
                if (!effectiveSource(binding))
                    continue;
                const auto &source = *binding.source;
                const auto  check  = visionrt::validateBinding(flow, source.node, source.port, target.id, input, {},
                                                               stage);
                if (!check)
                {
                    result.errors.push_back(check.message + "：节点 " + std::to_string(source.node) + "."
                                            + portLabel(source.port) + " -> 节点 " + std::to_string(target.id) + "."
                                            + portLabel(input));
                }
                else
                {
                    result.active.push_back({source, {target.id, input, stage}});
                }
            }
        }
    }
    return result;
}


bool symbolCharacter(unsigned char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c >= 0x80;
}

bool validSymbol(const std::string &symbol)
{
    if (symbol.empty() || (symbol.front() >= '0' && symbol.front() <= '9') || symbol.starts_with("__"))
        return false;
    if (symbol == "True" || symbol == "False" || symbol == "None")
        return false;
    return std::all_of(symbol.begin(), symbol.end(), [](char c) { return symbolCharacter(static_cast<unsigned char>(c)); });
}

// Identifiers referenced by an expression, ignoring string literals. Used only to
// reject forward references inside one transaction; the Python engine performs
// the authoritative compile.
std::vector<std::string> referencedSymbols(const std::string &expression)
{
    std::vector<std::string> result;
    std::string              current;
    bool                     inString = false;
    char                     quote    = 0;
    for (std::size_t index = 0; index <= expression.size(); ++index)
    {
        const char c = index == expression.size() ? ' ' : expression[index];
        if (inString)
        {
            if (c == '\\' && index + 1 < expression.size())
            {
                ++index;
                continue;
            }
            if (c == quote)
                inString = false;
            continue;
        }
        if (c == '\'' || c == '"')
        {
            inString = true;
            quote    = c;
            current.clear();
            continue;
        }
        if (symbolCharacter(static_cast<unsigned char>(c)))
            current.push_back(c);
        else
        {
            if (!current.empty() && !(current.front() >= '0' && current.front() <= '9'))
                result.push_back(current);
            current.clear();
        }
    }
    std::sort(result.begin(), result.end());
    result.erase(std::unique(result.begin(), result.end()), result.end());
    return result;
}

void validateExpressionConfig(const ExpressionConfig &config)
{
    std::set<PortId> ports;
    std::set<std::string> symbols, earlier;
    std::uint64_t         maximumSequence = 0;
    const auto            registerPort     = [&](PortId id)
    {
        // Input 0 stays reserved for the (uninjected) upstream status; a logical port number is >= 1.
        if (id == 0)
            throw ContractError("表达式端口编号非法：" + portLabel(id));
        if (!ports.insert(id).second)
            throw ContractError("表达式端口编号重复：" + portLabel(id));
        maximumSequence = std::max(maximumSequence, static_cast<std::uint64_t>(id));
    };
    for (const auto &variable : config.variables)
    {
        registerPort(variable.portId);
        validateTypeSpec(variable.type);
        if (!validSymbol(variable.symbol))
            throw ContractError("变量符号非法：" + variable.symbol);
        if (!symbols.insert(variable.symbol).second)
            throw ContractError("符号重复：" + variable.symbol);
        validateUtf8(variable.name);
        earlier.insert(variable.symbol);
    }
    std::set<std::string> declared;
    for (const auto &result : config.program)
        declared.insert(result.symbol);
    std::set<PortId> resultPorts;
    for (const auto &result : config.program)
    {
        registerPort(result.portId);
        validateTypeSpec(result.type);
        if (!validSymbol(result.symbol))
            throw ContractError("结果符号非法：" + result.symbol);
        if (!symbols.insert(result.symbol).second)
            throw ContractError("符号重复：" + result.symbol);
        if (result.expression.find_first_not_of(" \t") == std::string::npos)
            throw ContractError("表达式不能为空：" + result.name);
        validateUtf8(result.expression);
        for (const auto &reference : referencedSymbols(result.expression))
        {
            if (declared.contains(reference) && !earlier.contains(reference))
                throw ContractError("表达式引用了后续结果：" + reference);
        }
        earlier.insert(result.symbol);
        if (result.exposed && isReservedPort(PortStage::Outputs, result.portId))
            throw ContractError("表达式结果端口不能占用宿主状态端口：" + portLabel(result.portId));
        if (result.exposed && !resultPorts.insert(result.portId).second)
            throw ContractError("可见结果端口重复：" + portLabel(result.portId));
    }
    if (config.nextPortId <= maximumSequence)
        throw ContractError("表达式端口高水位必须大于已用编号");
}

TypeMap portTypes(const std::vector<PortDefinition> &ports)
{
    TypeMap result;
    for (const auto &port : ports)
        if (!port.typeFrom)
            result.emplace(port.id, port.type);
    return result;
}

// Rebuilds the declared signature and prunes or adds input bindings so that the
// stored configuration always matches the materialised contract.
void applyContract(NodeDefinition &node, const ToolDefinition &tool)
{
    const auto contract = nodeContract(node, tool);
    auto       inputs   = portTypes(contract.inputs);
    // Formula variables are inactive while a condition node reads an upstream Bool, but their
    // bindings stay stored so switching back does not lose the user's configuration. Only a
    // variable the user actually deleted leaves this set.
    std::set<PortId> retained;
    if (tool.nodeModel == NodeModel::Condition && conditionUsesUpstream(node) && node.expression)
        for (const auto &variable : node.expression->variables)
        {
            retained.insert(variable.portId);
            if (const auto previous = node.signatures.inputs.find(variable.portId);
                previous != node.signatures.inputs.end())
                inputs.insert_or_assign(variable.portId, previous->second);
        }
    for (auto it = node.inputs.begin(); it != node.inputs.end();)
    {
        if (!inputs.contains(it->first))
            it = node.inputs.erase(it);
        else
            ++it;
    }
    for (const auto &port : contract.inputs)
    {
        if (node.inputs.contains(port.id))
            continue;
        node.inputs.emplace(port.id, defaultBinding(port, PortStage::Inputs));
    }
    node.signatures.inputs = std::move(inputs);
    setOutputDeclarations(node, tool);
}

std::vector<DependencyEdge> deriveEdges(const PortRelations &relations)
{
    std::vector<DependencyEdge> edges;
    edges.reserve(relations.active.size());
    for (const auto &relation : relations.active)
        edges.emplace_back(relation.source.node, relation.target.node);
    std::sort(edges.begin(), edges.end());
    edges.erase(std::unique(edges.begin(), edges.end()), edges.end());
    return edges;
}

bool containsCycle(const std::vector<DependencyEdge> &edges)
{
    struct Links
    {
        std::size_t         incoming = 0;
        std::vector<NodeId> outgoing;
    };

    std::unordered_map<NodeId, Links> links;
    for (const auto &[source, target] : edges)
    {
        links[source].outgoing.push_back(target);
        ++links[target].incoming;
    }
    std::vector<NodeId> ready;
    ready.reserve(links.size());
    for (const auto &[id, item] : links)
        if (!item.incoming)
            ready.push_back(id);
    for (std::size_t index = 0; index < ready.size(); ++index)
        for (auto target : links.at(ready[index]).outgoing)
            if (--links.at(target).incoming == 0)
                ready.push_back(target);
    return ready.size() != links.size();
}

GridPoint translated(GridPoint point, std::int64_t dx, std::int64_t dy)
{
    const auto x = static_cast<std::int64_t>(point.x) + dx;
    const auto y = static_cast<std::int64_t>(point.y) + dy;
    if (x < std::numeric_limits<int>::min() || x > std::numeric_limits<int>::max()
        || y < std::numeric_limits<int>::min() || y > std::numeric_limits<int>::max())
        throw ContractError("网格坐标超出范围");
    return {static_cast<int>(x), static_cast<int>(y)};
}

using Cell = std::pair<int, int>;

// Manhattan rings, top to bottom and left before right: stable nearest placement.
std::pair<std::int64_t, std::int64_t> nearestTranslation(std::span<const GridPoint> points,
                                                         const FlowDefinition &destination, GridPoint preferred)
{
    std::set<Cell> occupied;
    for (const auto &node : destination.nodes) occupied.emplace(node.position.x, node.position.y);
    std::set<Cell> unique;
    std::int64_t   minX = std::numeric_limits<int>::min(), maxX = std::numeric_limits<int>::max();
    std::int64_t   minY = minX, maxY = maxX;
    for (auto point : points)
    {
        if (!unique.emplace(point.x, point.y).second)
            throw ContractError("复制的节点存在重叠，请先修复布局");
        minX = std::max(minX, static_cast<std::int64_t>(std::numeric_limits<int>::min()) - point.x);
        maxX = std::min(maxX, static_cast<std::int64_t>(std::numeric_limits<int>::max()) - point.x);
        minY = std::max(minY, static_cast<std::int64_t>(std::numeric_limits<int>::min()) - point.y);
        maxY = std::min(maxY, static_cast<std::int64_t>(std::numeric_limits<int>::max()) - point.y);
    }
    const auto centerX = std::clamp<std::int64_t>(preferred.x, minX, maxX);
    const auto centerY = std::clamp<std::int64_t>(preferred.y, minY, maxY);
    const auto limit   = std::max(centerX - minX, maxX - centerX) + std::max(centerY - minY, maxY - centerY);
    for (std::int64_t radius = 0; radius <= limit; ++radius)
    {
        const auto lowY  = std::max(-radius, minY - centerY);
        const auto highY = std::min(radius, maxY - centerY);
        for (auto dy = lowY; dy <= highY; ++dy)
        {
            const auto dx = radius - (dy < 0 ? -dy : dy);
            for (int side = 0; side < (dx == 0 ? 1 : 2); ++side)
            {
                const auto x = centerX + (side == 0 ? -dx : dx);
                const auto y = centerY + dy;
                if (x < minX || x > maxX)
                    continue;
                bool free = true;
                for (auto point : points)
                {
                    const auto moved = translated(point, x, y);
                    if (occupied.contains({moved.x, moved.y}))
                    {
                        free = false;
                        break;
                    }
                }
                if (free)
                    return {x, y};
            }
        }
    }
    throw ContractError("网格中没有可用的放置位置");
}

std::vector<const NodeDefinition *> selection(const FlowDefinition &source, std::span<const NodeId> ids)
{
    std::set<NodeId>                    wanted(ids.begin(), ids.end());
    std::vector<const NodeDefinition *> result;
    result.reserve(wanted.size());
    for (const auto &node : source.nodes)
        if (wanted.erase(node.id))
            result.push_back(&node);
    if (!wanted.empty())
        throw ContractError("选中的节点不属于当前流程");
    return result;
}

struct CopiedNodes
{
    std::vector<NodeDefinition> nodes;
    std::map<NodeId, NodeId>    mapping;
};

CopiedNodes duplicateNodes(std::span<const NodeDefinition *const> selected, NodeId next, std::int64_t dx,
                           std::int64_t dy)
{
    if (selected.size() > maximumCounter - next)
        throw ContractError("节点标识序号已耗尽");
    CopiedNodes result;
    result.nodes.reserve(selected.size());
    for (const auto *node : selected) result.mapping.emplace(node->id, next++);
    for (const auto *original : selected)
    {
        auto node              = copyNodeConfiguration(*original);
        node.id                = result.mapping.at(original->id);
        node.position          = translated(node.position, dx, dy);
        node.executionRevision = 0;
        for (const auto stage : kParameterStages)
        {
            for (auto &[port, binding] : node.stageBindings(stage))
            {
                if (!binding.source)
                    continue;
                const auto mapped = result.mapping.find(binding.source->node);
                if (mapped == result.mapping.end())
                    binding.source.reset();
                else
                    binding.source->node = mapped->second;
            }
        }

        result.nodes.push_back(std::move(node));
    }
    return result;
}

std::string flowName(const ProjectDefinition &project, std::string requested, const std::string &base,
                     std::string_view exclude = {})
{
    const auto exists = [&](std::string_view name)
    {
        return std::any_of(project.flows.begin(), project.flows.end(),
                           [&](const auto &flow) { return flow.id != exclude && flow.name == name; });
    };
    if (!requested.empty())
    {
        validateUtf8(requested);
        if (exists(requested))
            throw ContractError("流程名称不能重复");
        return requested;
    }
    auto name = base;
    for (std::uint64_t suffix = 2; exists(name); ++suffix)
    {
        requireIncrement(suffix);
        name = base + " (" + std::to_string(suffix) + ")";
    }
    return name;
}

std::pair<std::string, std::uint64_t> nextFlowIdentity(const ProjectDefinition &project)
{
    auto next = project.nextFlowId;
    for (;;)
    {
        requireIncrement(next);
        auto id = "flow_" + std::to_string(next);
        ++next;
        if (std::none_of(project.flows.begin(), project.flows.end(), [&](const auto &item) { return item.id == id; }))
            return {std::move(id), next};
    }
}

struct ReferencesToClear
{
    std::vector<InputBinding *>   bindings;
    std::vector<NodeDefinition *> executions;
    std::vector<FlowDefinition *> structures;

    void validate() const
    {
        for (const auto *node : executions) requireIncrement(node->executionRevision);
        for (const auto *flow : structures) requireIncrement(flow->structureRevision);
    }

    void apply() const
    {
        for (auto *binding : bindings) binding->source.reset();
        for (auto *node : executions) ++node->executionRevision;
        for (auto *flow : structures) ++flow->structureRevision;
    }
};

ReferencesToClear referencesTo(ProjectDefinition &project, const std::set<NodeId> &removed)
{
    ReferencesToClear result;
    for (auto &flow : project.flows)
    {
        bool structureChanged = false;
        for (auto &node : flow.nodes)
        {
            if (removed.contains(node.id))
                continue;
            bool executionChanged = false;
            for (const auto stage : kParameterStages)
            {
                for (auto &[port, binding] : node.stageBindings(stage))
                {
                    if (!binding.source || !removed.contains(binding.source->node))
                        continue;
                    result.bindings.push_back(&binding);
                    executionChanged |= binding.mode == BindingMode::Upstream;
                }
            }
            if (executionChanged)
            {
                result.executions.push_back(&node);
                structureChanged = true;
            }
        }
        if (structureChanged)
            result.structures.push_back(&flow);
    }
    return result;
}
} // namespace

BindingCheck validateBinding(const FlowDefinition &flow, NodeId sourceNodeId, PortId sourcePort,
                            NodeId targetNodeId, PortId targetInputPort,
                            const PositionLookup &positions, PortStage targetStage)
{
    if (sourceNodeId == targetNodeId)
        return {BindingError::Self, "不能连接自身节点"};
    if (targetStage == PortStage::Outputs)
        return {BindingError::MissingPort, "目标端口阶段不能是输出"};

    const NodeDefinition *sourceNode = nullptr;
    const NodeDefinition *targetNode = nullptr;
    for (const auto &node : flow.nodes)
    {
        if (node.id == sourceNodeId)
            sourceNode = &node;
        if (node.id == targetNodeId)
            targetNode = &node;
    }
    if (!sourceNode || !targetNode)
        return {BindingError::OtherFlow, "上游节点或目标节点不属于当前流程"};

    GridPoint sourcePos = sourceNode->position;
    GridPoint targetPos = targetNode->position;
    if (positions)
    {
        if (auto p = positions(sourceNodeId))
            sourcePos = *p;
        if (auto p = positions(targetNodeId))
            targetPos = *p;
    }

    if (sourcePos.y >= targetPos.y)
        return {BindingError::SameOrUpperRow, "只能连接上级节点的输出（违反上下层层级约束：上游 Y 必须严格小于下游 Y）"};

    const auto sourceOut = sourceNode->signatures.outputs.find(sourcePort);
    if (sourceOut == sourceNode->signatures.outputs.end())
        return {BindingError::MissingPort, "上游输出端口不存在：" + portLabel(sourcePort)};

    const auto &targetTypes = targetNode->signatures.stageTypes(targetStage);
    const auto  targetIn    = targetTypes.find(targetInputPort);
    if (targetIn == targetTypes.end())
        return {BindingError::MissingPort, "目标输入端口不存在：" + portLabel(targetInputPort)};

    if (!compatible(sourceOut->second, targetIn->second))
        return {BindingError::TypeMismatch, "上游输出与输入端口类型不兼容：" + std::to_string(sourceNodeId) + "."
                                                + portLabel(sourcePort) + " -> " + std::to_string(targetNodeId) + "."
                                                + portLabel(targetInputPort)};

    return {BindingError::None, {}};
}



std::vector<CandidateInput> candidateInputsWithState(const FlowDefinition &flow, const SourcePort &source)
{
    const NodeDefinition *sourceNode = nullptr;
    for (const auto &node : flow.nodes)
    {
        if (node.id == source.node)
        {
            sourceNode = &node;
            break;
        }
    }
    if (!sourceNode)
        return {};

    std::vector<CandidateInput> result;
    for (const auto &node : flow.nodes)
    {
        if (node.id == source.node || !node.unresolved.isEmpty())
            continue;
        for (const auto stage : kParameterStages)
        {
            for (const auto &[input, binding] : node.stageBindings(stage))
            {
                const auto check = validateBinding(flow, source.node, source.port, node.id, input, {}, stage);
                if (!check)
                    continue;

                const auto &eff       = effectiveSource(binding);
                const bool  connected = (eff && *eff == source);
                const bool  occupied  = (eff && *eff != source);

                result.push_back(CandidateInput{node.id, input, connected, occupied, stage});
            }
        }
    }
    return result;
}


std::vector<DependencyEdge> dependencyEdges(const FlowDefinition &flow)
{
    const auto relations = portRelations(flow);
    if (!relations.errors.empty())
        throw ContractError(relations.errors.front());
    return deriveEdges(relations);
}

PortRelations portRelations(const FlowDefinition &flow)
{
    return deriveRelations(flow);
}

bool hasDependencyCycle(const FlowDefinition &flow)
{
    return containsCycle(dependencyEdges(flow));
}

std::string NodeDefinition::title() const
{
    return (alias.empty() ? toolNameSnapshot : alias) + "-" + std::to_string(id);
}

ProjectEditor::ProjectEditor(ProjectDefinition project)
    : project_(std::move(project))
{
}

void ProjectEditor::requireIdle() const
{
    if (busy_)
        throw ContractError("运行或管理期间不能修改工程配置");
}

const FlowDefinition &ProjectEditor::flow(std::string_view id) const
{
    const auto found
        = std::find_if(project_.flows.begin(), project_.flows.end(), [id](const auto &item) { return item.id == id; });
    if (found == project_.flows.end())
        throw ContractError("流程不存在：" + std::string(id));
    return *found;
}

FlowDefinition &ProjectEditor::flow(std::string_view id)
{
    return const_cast<FlowDefinition &>(std::as_const(*this).flow(id));
}

void ProjectEditor::replaceProject(ProjectDefinition project)
{
    requireIdle();
    if (project.flows.empty())
        throw ContractError("工程必须至少包含一个流程");
    resolveOutputTypes(project);
    project_ = std::move(project);
}

void ProjectEditor::commit(ProjectDefinition project)
{
    resolveOutputTypes(project);
    project.dirty = true;
    project_ = std::move(project);
}

NodeId ProjectEditor::addNode(std::string_view flowId, const ToolDefinition &tool, GridPoint preferred,
                              GridPlacementMode mode)
{
    requireIdle();
    ProjectEditor edit(project_);
    auto &target = edit.flow(flowId);
    requireIncrement(edit.project_.nextNodeId);
    requireIncrement(target.structureRevision);
    if (tool.nameEn.empty())
        throw ContractError("工具标识不能为空");
    // A node contract always carries the host-owned ports, so a definition handed in by a caller
    // is normalised before it becomes a node. Otherwise a hand-built contract would give the node a
    // port set the runtime can never satisfy.
    ToolDefinition definition = tool;
    normalizeToolDefinition(definition);
    NodeDefinition node;
    node.id               = edit.project_.nextNodeId;
    node.toolId           = definition.nameEn;
    node.toolNameSnapshot = definition.nameZh;
    node.toolVersionSnapshot = definition.version;
    if (definition.nodeModel == NodeModel::Expression || definition.nodeModel == NodeModel::Condition)
        node.expression = ExpressionConfig{};
    if (definition.nodeModel == NodeModel::Select)
        node.selectType = TypeSpec{Type::Int};
    const auto contract = definition.derivesPorts() ? nodeContract(node, definition) : definition;
    if (!definition.derivesPorts())
        for (const auto &parameter : contract.initParams)
        {
            validateLiteral(parameter.type, parameter.defaultValue);
            if (!node.signatures.initParams.emplace(parameter.id, parameter.type).second)
                throw ContractError("初始化参数标识重复");
            node.initParams.emplace(parameter.id, defaultBinding(parameter, PortStage::Init));
        }
    else
        for (const auto &parameter : contract.initParams)
            node.signatures.initParams.insert_or_assign(parameter.id, parameter.type);
    for (const auto &parameter : contract.trainParams)
    {
        validateLiteral(parameter.type, parameter.defaultValue);
        if (!node.signatures.trainParams.emplace(parameter.id, parameter.type).second)
            throw ContractError("训练参数标识重复");
        node.trainParams.emplace(parameter.id, defaultBinding(parameter, PortStage::Train));
    }
    for (const auto &input : contract.inputs)
    {
        validateLiteral(input.type, input.defaultValue);
        // Initialisation ports and input ports are two number spaces: `initialize` receives the
        // first, `execute` the second, and the same number may legitimately exist in both.
        if (!node.signatures.inputs.emplace(input.id, input.type).second)
            throw ContractError("输入参数标识重复");
        node.inputs.emplace(input.id, defaultBinding(input, PortStage::Inputs));
    }
    for (const auto &output : contract.outputs)
    {
        if (output.typeFrom)
            continue;
        validateTypeSpec(output.type);
        if (!node.signatures.outputs.emplace(output.id, output.type).second)
            throw ContractError("输出端口标识重复");
    }
    if (mode == GridPlacementMode::Translate)
    {
        const GridPoint origin{};
        const auto [x, y] = nearestTranslation(std::span(&origin, 1), target, preferred);
        node.position     = translated(origin, x, y);
    }
    else if (mode == GridPlacementMode::InsertRow)
    {
        for (const auto &existing : target.nodes)
            if (existing.position.y >= preferred.y)
                (void)translated(existing.position, 0, 1);
        for (auto &existing : target.nodes)
            if (existing.position.y >= preferred.y)
                existing.position = translated(existing.position, 0, 1);
        node.position = preferred;
    }
    else if (mode == GridPlacementMode::InsertColumn)
    {
        for (const auto &existing : target.nodes)
            if (existing.position.x >= preferred.x)
                (void)translated(existing.position, 1, 0);
        for (auto &existing : target.nodes)
            if (existing.position.x >= preferred.x)
                existing.position = translated(existing.position, 1, 0);
        node.position = preferred;
    }
    else
    {
        throw ContractError("不支持的网格放置模式");
    }
    setOutputDeclarations(node, definition);
    target.nodes.push_back(std::move(node));
    ++target.structureRevision;
    const auto id = edit.project_.nextNodeId++;
    commit(std::move(edit.project_));
    return id;
}

bool ProjectEditor::bindFreeInput(std::string_view flowId, const SourcePort &source, const InputPort &target)
{
    requireIdle();
    const auto &currentFlow = flow(flowId);
    requireEditable(findNode(currentFlow, source.node));
    auto binding = stageBinding(findNode(currentFlow, target.node), target.stage, target.port);
    if (effectiveSource(binding))
        throw ContractError("输入端口已关联上游：" + std::to_string(target.node) + "." + portLabel(target.port));
    binding.mode   = BindingMode::Upstream;
    binding.source = source;
    return setBinding(flowId, target.node, target.port, std::move(binding), target.stage);
}

bool ProjectEditor::setBinding(std::string_view flowId, NodeId id, PortId input, InputBinding binding,
                               PortStage stage)
{
    requireIdle();
    ProjectEditor edit(project_);
    auto         &target = edit.flow(flowId);
    auto         &node   = findNode(target, id);
    requireEditable(node);
    const auto &current = stageBinding(node, stage, input);
    const auto &type    = signature(node.signatures.stageTypes(stage), input);
    if (binding.mode != BindingMode::Literal && binding.mode != BindingMode::Upstream)
        throw ContractError("输入绑定模式无效");
    if (type.type == Type::Image && binding.mode != BindingMode::Upstream)
        throw ContractError("图像参数仅支持上层输入");
    validateLiteral(type, binding.literal);
    if (binding.source && (binding.mode == BindingMode::Upstream || binding.source != current.source))
    {
        const auto check
            = visionrt::validateBinding(target, binding.source->node, binding.source->port, id, input, {}, stage);
        if (!check)
        {
            if (binding.mode == BindingMode::Upstream || check.reason != BindingError::SameOrUpperRow)
                throw ContractError(check.message);
        }
    }
    if (current.mode == binding.mode && current.source == binding.source
        && equalValues(current.literal, binding.literal))
        return false;
    const bool structureChanged = effectiveSource(current) != effectiveSource(binding);
    const bool executionChanged = !sameEffectiveValue(current, binding);
    if (structureChanged && effectiveSource(binding)
        && containsCycle(deriveEdges(deriveRelations(target, id, stage, input, &binding))))
        throw ContractError("绑定将形成依赖循环");
    if (structureChanged)
        requireIncrement(target.structureRevision);
    if (executionChanged)
        requireIncrement(node.executionRevision);
    binding.literal                               = copyProjectLiteral(binding.literal);
    node.stageBindings(stage).find(input)->second = std::move(binding);
    if (structureChanged)
        ++target.structureRevision;
    if (executionChanged)
        ++node.executionRevision;
    commit(std::move(edit.project_));
    return true;
}

bool ProjectEditor::setMode(std::string_view flowId, NodeId id, PortId input, BindingMode mode, PortStage stage)
{
    requireIdle();
    const auto &n = findNode(flow(flowId), id);
    auto binding  = stageBinding(n, stage, input);
    binding.mode  = mode;
    return setBinding(flowId, id, input, std::move(binding), stage);
}

bool ProjectEditor::setSource(std::string_view flowId, NodeId id, PortId input,
                              std::optional<SourcePort> source, PortStage stage)
{
    requireIdle();
    auto binding   = stageBinding(findNode(flow(flowId), id), stage, input);
    binding.source = std::move(source);
    return setBinding(flowId, id, input, std::move(binding), stage);
}

bool ProjectEditor::unbind(std::string_view flowId, NodeId id, PortId input, PortStage stage)
{
    return setSource(flowId, id, input, {}, stage);
}

bool ProjectEditor::setLiteral(std::string_view flowId, NodeId id, PortId input, PortValue value, PortStage stage)
{
    requireIdle();
    auto binding    = stageBinding(findNode(flow(flowId), id), stage, input);
    binding.literal = std::move(value);
    return setBinding(flowId, id, input, std::move(binding), stage);
}

bool ProjectEditor::setLiteralWrites(std::string_view flowId, NodeId id, std::span<const LiteralWrite> writes,
                                     std::function<void()> prepare)
{
    requireIdle();
    if (writes.empty() && !prepare)
        return false;
    ProjectEditor edit(project_);
    auto         &node = findNode(edit.flow(flowId), id);
    requireEditable(node);
    bool changed = false;
    for (const auto &write : writes)
    {
        if (write.stage == PortStage::Outputs)
            throw ContractError("字面量只能写入参数或输入：" + std::string(stageName(write.stage)));
        const auto &binding = stageBinding(node, write.stage, write.port);
        if (binding.mode == BindingMode::Upstream || effectiveSource(binding))
            throw ContractError("该参数由上游提供：" + portLabel(write.port));
        const auto &type = signature(node.signatures.stageTypes(write.stage), write.port);
        validateLiteral(type, write.value);
        if (equalValues(binding.literal, write.value))
            continue;
        auto &mutableBinding   = node.stageBindings(write.stage).find(write.port)->second;
        mutableBinding.literal = copyProjectLiteral(write.value);
        changed                = true;
    }
    if (!changed && !prepare)
        return false;
    requireIncrement(node.executionRevision);
    if (prepare)
    {
        requireIncrement(node.initializationRevision);
        prepare();
        ++node.initializationRevision;
    }
    ++node.executionRevision;
    commit(std::move(edit.project_));
    return true;
}

bool ProjectEditor::reloadNode(std::string_view flowId, NodeId id)
{
    requireIdle();
    ProjectEditor edit(project_);
    auto         &node = findNode(edit.flow(flowId), id);
    requireEditable(node);
    requireIncrement(node.executionRevision);
    requireIncrement(node.initializationRevision);
    ++node.executionRevision;
    ++node.initializationRevision;
    commit(std::move(edit.project_));
    return true;
}

bool ProjectEditor::setExpressionConfig(std::string_view flowId, NodeId id, ExpressionConfig config,
                                         const ToolDefinition &tool)
{
    requireIdle();
    ProjectEditor edit(project_);
    auto         &target = edit.flow(flowId);
    auto         &node   = findNode(target, id);
    requireEditable(node);
    if (node.toolId != tool.nameEn)
        throw ContractError("工具定义与节点不匹配");
    if (tool.nodeModel != NodeModel::Expression && tool.nodeModel != NodeModel::Condition)
        throw ContractError("该节点不使用表达式配置");
    validateExpressionConfig(config);
    // Identifiers already handed out stay retired: a later transaction may raise the sequence but
    // never lower it, so stale contexts can not be pointed at a freshly allocated port.
    if (node.expression && config.nextPortId < node.expression->nextPortId)
        throw ContractError("表达式端口高水位不得回退：当前 " + std::to_string(node.expression->nextPortId)
                            + "，提交 " + std::to_string(config.nextPortId));
    if (tool.nodeModel == NodeModel::Condition)
    {
        // The condition value owns input 1 on this model, so a formula variable must not be given
        // that number: it would be overwritten by the bool the node actually reads.
        for (const auto &variable : config.variables)
            if (variable.portId == kConditionInputPort)
                throw ContractError("条件节点的输入 " + portLabel(kConditionInputPort) + " 由条件值占用，变量编号必须更大");
        if (config.program.size() != 1)
            throw ContractError("条件节点必须恰好一条公式");
        const auto &condition = config.program.front();
        if (condition.type != TypeSpec{Type::Bool} || condition.exposed)
            throw ContractError("条件公式必须是 Bool 类型且不暴露端口");
    }
    if (node.expression && *node.expression == config)
        return false;

    auto candidate       = node;
    candidate.expression = config;
    const auto contract  = nodeContract(candidate, tool);
    TypeMap    nextInputs;
    for (const auto &port : contract.inputs)
        nextInputs.emplace(port.id, port.type);
    for (const auto &[portId, binding] : node.inputs)
    {
        const auto next = nextInputs.find(portId);
        const bool changed = next == nextInputs.end() || !compatible(next->second, signature(node.signatures.inputs, portId));
        if (changed && binding.mode == BindingMode::Upstream && binding.source)
            throw ContractError("输入端口仍由上游提供，请先解除绑定：" + portLabel(portId));
    }
    std::set<PortId> nextOutputs;
    for (const auto &port : contract.outputs)
        if (!isReservedPort(PortStage::Outputs, port.id))
            nextOutputs.insert(port.id);
    for (const auto &[portId, type] : node.signatures.outputs)
    {
        if (isReservedPort(PortStage::Outputs, portId))
            continue;
        const auto next = std::find_if(contract.outputs.begin(), contract.outputs.end(),
                                       [&](const auto &port) { return port.id == portId; });
        const bool kept = next != contract.outputs.end() && next->type == type;
        if (kept)
            continue;
        const auto used = std::count_if(target.nodes.begin(), target.nodes.end(), [&](const auto &consumer)
        {
            return std::any_of(kParameterStages.begin(), kParameterStages.end(), [&](PortStage stage)
            {
                const auto &bindings = consumer.stageBindings(stage);
                return std::any_of(bindings.begin(), bindings.end(), [&](const auto &entry)
                { return entry.second.mode == BindingMode::Upstream && entry.second.source
                      && entry.second.source->node == id && entry.second.source->port == portId; });
            });
        });
        if (used != 0)
            throw ContractError("输出端口仍被连接，不能删除或修改类型：" + portLabel(portId));
    }
    requireIncrement(node.executionRevision);
    requireIncrement(target.structureRevision);
    node.expression = std::move(config);
    applyContract(node, tool);
    ++node.executionRevision;
    ++target.structureRevision;
    commit(std::move(edit.project_));
    return true;
}



bool ProjectEditor::setConditionMode(std::string_view flowId, NodeId id, BindingMode mode,
                                    const ToolDefinition &tool)
{
    requireIdle();
    ProjectEditor edit(project_);
    auto         &target = edit.flow(flowId);
    auto         &node   = findNode(target, id);
    requireEditable(node);
    if (tool.nodeModel != NodeModel::Condition)
        throw ContractError("只有条件节点支持来源模式切换：" + node.toolId);
    if (conditionUsesUpstream(node) == (mode == BindingMode::Upstream))
        return false;

    std::set<PortId> nextOutputs;
    for (const auto &port : tool.outputs)
        if (!isReservedPort(PortStage::Outputs, port.id))
            nextOutputs.insert(port.id);
    for (const auto &[portId, type] : node.signatures.outputs)
    {
        if (isReservedPort(PortStage::Outputs, portId))
            continue;
        const auto next = std::find_if(tool.outputs.begin(), tool.outputs.end(),
                                       [&](const auto &port) { return port.id == portId; });
        const bool kept = next != tool.outputs.end() && next->type == type;
        if (kept)
            continue;
        const auto used = std::count_if(target.nodes.begin(), target.nodes.end(), [&](const auto &consumer)
        {
            return std::any_of(kParameterStages.begin(), kParameterStages.end(), [&](PortStage stage)
            {
                const auto &bindings = consumer.stageBindings(stage);
                return std::any_of(bindings.begin(), bindings.end(), [&](const auto &entry)
                { return entry.second.mode == BindingMode::Upstream && entry.second.source
                      && entry.second.source->node == id && entry.second.source->port == portId; });
            });
        });
        if (used != 0)
            throw ContractError("输出端口仍被连接，不能切换来源模式：" + portLabel(portId));
    }

    if (!node.inputs.contains(kConditionInputPort))
        node.inputs.emplace(kConditionInputPort, InputBinding{});
    auto &binding = node.inputs.at(kConditionInputPort);
    binding.mode  = mode;
    if (mode == BindingMode::Literal)
        binding.literal = Missing{};
    else if (!isMissing(binding.literal))
        throw ContractError("上层模式下条件输入不能保存字面量");

    applyContract(node, tool);
    const auto contract = nodeContract(node, tool);
    for (const auto &port : contract.inputs)
    {
        const auto found = node.inputs.find(port.id);
        if (found == node.inputs.end())
            throw ContractError("条件节点缺少输入绑定：" + portLabel(port.id));
        try
        {
            validateLiteral(port.type, found->second.literal);
        }
        catch (const ContractError &error)
        {
            throw ContractError("输入 " + portLabel(port.id) + " 的已存值在新模式下无效：" + error.what());
        }
        if (found->second.mode == BindingMode::Upstream && found->second.source)
        {
            const auto check
                = validateBinding(target, found->second.source->node, found->second.source->port, id, port.id);
            if (!check)
                throw ContractError("输入 " + portLabel(port.id) + " 的已存来源在新模式下无效：" + check.message);
        }
    }
    if (hasDependencyCycle(target))
        throw ContractError("来源模式切换形成依赖循环");
    requireIncrement(node.executionRevision);
    requireIncrement(target.structureRevision);
    ++node.executionRevision;
    ++target.structureRevision;
    commit(std::move(edit.project_));
    return true;
}

bool ProjectEditor::setSelectType(std::string_view flowId, NodeId id, TypeSpec type, const ToolDefinition &tool)
{
    requireIdle();
    ProjectEditor edit(project_);
    auto         &target = edit.flow(flowId);
    auto         &node   = findNode(target, id);
    requireEditable(node);
    if (node.toolId != tool.nameEn)
        throw ContractError("工具定义与节点不匹配");
    if (tool.nodeModel != NodeModel::Select)
        throw ContractError("该节点不是合流节点");
    validateTypeSpec(type);
    if (node.selectType && *node.selectType == type)
        return false;
    for (const auto port : {SelectPorts::IfTrue, SelectPorts::IfFalse, SelectPorts::Value})
    {
        const auto binding = node.inputs.find(port);
        if (binding != node.inputs.end() && binding->second.mode == BindingMode::Upstream && binding->second.source)
            throw ContractError("合流端口仍由上游提供，请先解除绑定：" + portLabel(port));
        const auto used = std::find_if(target.nodes.begin(), target.nodes.end(), [&](const auto &consumer)
        {
            return std::any_of(kParameterStages.begin(), kParameterStages.end(), [&](PortStage stage)
            {
                const auto &bindings = consumer.stageBindings(stage);
                return std::any_of(bindings.begin(), bindings.end(), [&](const auto &entry)
                { return entry.second.mode == BindingMode::Upstream && entry.second.source
                      && entry.second.source->node == id && entry.second.source->port == port; });
            });
        });
        if (used != target.nodes.end())
            throw ContractError("合流输出仍被连接，不能修改类型：value");
    }
    requireIncrement(node.executionRevision);
    requireIncrement(target.structureRevision);
    node.selectType = type;
    applyContract(node, tool);
    ++node.executionRevision;
    ++target.structureRevision;
    commit(std::move(edit.project_));
    return true;
}

std::size_t ProjectEditor::referenceCount(std::string_view flowId, const SourcePort &source) const
{
    const auto &target = flow(flowId);
    signature(findNode(target, source.node).signatures.outputs, source.port);
    const auto relations = portRelations(target);
    return static_cast<std::size_t>(std::count_if(relations.active.begin(), relations.active.end(),
        [&](const auto &relation) { return relation.source == source; }));
}

std::vector<SourcePort> ProjectEditor::compatibleSources(std::string_view flowId, NodeId id, PortId input,
                                                         PortStage stage) const
{
    const auto &target = flow(flowId);
    const auto &node   = findNode(target, id);
    requireEditable(node);
    signature(node.signatures.stageTypes(stage), input);
    auto candidate = stageBinding(node, stage, input);
    candidate.mode = BindingMode::Upstream;
    std::vector<SourcePort> result;
    for (const auto &source : target.nodes)
    {
        if (source.id == id || !source.unresolved.isEmpty())
            continue;
        for (const auto &[port, output] : source.signatures.outputs)
        {
            const auto check = validateBinding(target, source.id, port, id, input, {}, stage);
            if (!check)
                continue;
            candidate.source = SourcePort{source.id, port};
            if (!containsCycle(deriveEdges(deriveRelations(target, id, stage, input, &candidate))))
                result.push_back(*candidate.source);
        }
    }
    return result;
}

std::vector<InputPort> ProjectEditor::compatibleInputs(std::string_view flowId, const SourcePort &source) const
{
    const auto &target     = flow(flowId);
    const auto &sourceNode = findNode(target, source.node);
    requireEditable(sourceNode);
    signature(sourceNode.signatures.outputs, source.port);
    std::vector<InputPort> result;
    for (const auto &node : target.nodes)
    {
        if (node.id == source.node || !node.unresolved.isEmpty())
            continue;
        for (const auto stage : kParameterStages)
        {
            for (const auto &[input, binding] : node.stageBindings(stage))
            {
                if (effectiveSource(binding))
                    continue;
                const auto check = validateBinding(target, source.node, source.port, node.id, input, {}, stage);
                if (!check)
                    continue;
                auto candidate   = binding;
                candidate.mode   = BindingMode::Upstream;
                candidate.source = source;
                if (!containsCycle(deriveEdges(deriveRelations(target, node.id, stage, input, &candidate))))
                    result.push_back({node.id, input, stage});
            }
        }
    }
    return result;
}

bool ProjectEditor::renameProject(std::string name)
{
    requireIdle();
    validateUtf8(name);
    if (name.empty())
        throw ContractError("工程名称不能为空");
    if (project_.name == name)
        return false;
    project_.name  = std::move(name);
    project_.dirty = true;
    return true;
}

std::string ProjectEditor::addFlow(std::string name)
{
    requireIdle();
    auto [id, next] = nextFlowIdentity(project_);
    FlowDefinition candidate;
    candidate.id   = id;
    candidate.name = flowName(project_, std::move(name), "流程" + std::to_string(next - 1));
    project_.flows.push_back(std::move(candidate));
    project_.nextFlowId = next;
    project_.dirty      = true;
    return id;
}

bool ProjectEditor::renameFlow(std::string_view flowId, std::string name)
{
    requireIdle();
    ProjectEditor edit(project_);
    auto &target = edit.flow(flowId);
    if (name.empty())
        throw ContractError("流程名称不能为空");
    name = flowName(project_, std::move(name), {}, flowId);
    if (target.name == name)
        return false;
    target.name    = std::move(name);
    commit(std::move(edit.project_));
    return true;
}

bool ProjectEditor::setRunSelected(std::string_view flowId, bool selected)
{
    requireIdle();
    auto &target = flow(flowId);
    if (target.runSelected == selected)
        return false;
    target.runSelected = selected;
    project_.dirty     = true;
    return true;
}

std::string ProjectEditor::removeFlow(std::string_view flowId)
{
    requireIdle();
    ProjectEditor edit(project_);
    auto &candidate = edit.project_;
    auto &target = edit.flow(flowId);
    if (candidate.flows.size() == 1)
        throw ContractError("不能删除最后一个流程");
    const auto       index    = static_cast<std::size_t>(&target - candidate.flows.data());
    auto             adjacent = candidate.flows[index + 1 < candidate.flows.size() ? index + 1 : index - 1].id;
    std::set<NodeId> removed;
    for (const auto &node : target.nodes) removed.insert(node.id);
    const auto references = referencesTo(candidate, removed);
    references.validate();
    references.apply();
    candidate.flows.erase(candidate.flows.begin() + static_cast<std::ptrdiff_t>(index));
    commit(std::move(candidate));
    return adjacent;
}

std::string ProjectEditor::copyFlow(std::string_view flowId, std::string name)
{
    requireIdle();
    ProjectEditor edit(project_);
    const auto &source = flow(flowId);
    auto [id, next]    = nextFlowIdentity(project_);
    FlowDefinition candidate;
    candidate.id   = id;
    candidate.name = flowName(project_, std::move(name), source.name + " 副本");
    std::vector<const NodeDefinition *> selected;
    std::vector<GridPoint>              points;
    selected.reserve(source.nodes.size());
    points.reserve(source.nodes.size());
    for (const auto &node : source.nodes)
    {
        selected.push_back(&node);
        points.push_back(node.position);
    }
    // New flows must not introduce imported layout collisions.
    nearestTranslation(points, candidate, {});
    auto copied      = duplicateNodes(selected, project_.nextNodeId, 0, 0);
    candidate.nodes  = std::move(copied.nodes);
    const auto count = selected.size();
    edit.project_.flows.push_back(std::move(candidate));
    edit.project_.nextFlowId = next;
    edit.project_.nextNodeId += count;
    commit(std::move(edit.project_));
    return id;
}

bool ProjectEditor::removeNodes(std::string_view flowId, std::span<const NodeId> nodes)
{
    requireIdle();
    ProjectEditor edit(project_);
    auto      &target   = edit.flow(flowId);
    const auto selected = selection(target, nodes);
    if (selected.empty())
        return false;
    std::set<NodeId> removed;
    for (const auto *node : selected) removed.insert(node->id);
    auto references = referencesTo(edit.project_, removed);
    if (std::find(references.structures.begin(), references.structures.end(), &target) == references.structures.end())
        references.structures.push_back(&target);
    references.validate();
    references.apply();
    std::erase_if(target.nodes, [&](const auto &node) { return removed.contains(node.id); });
    commit(std::move(edit.project_));
    return true;
}

namespace {
void appendUniqueEdge(std::vector<DependencyEdge> &edges, const DependencyEdge &edge)
{
    if (std::find(edges.begin(), edges.end(), edge) == edges.end())
        edges.push_back(edge);
}

MoveInspection inspectMoveTargets(const FlowDefinition &target, std::span<const NodeId> nodes, GridPoint delta,
                                  GridPlacementMode mode)
{
    MoveInspection result;
    const auto selected = selection(target, nodes);
    if (selected.empty())
    {
        result.error = "选中的节点为空";
        return result;
    }

    std::set<NodeId> moving;
    for (const auto *node : selected)
        moving.insert(node->id);

    auto collectAffectedEdges = [&](const auto &candidatePos)
    {
        for (const auto &node : target.nodes)
        {
            for (const auto stage : kParameterStages)
            {
                for (const auto &[input, binding] : node.stageBindings(stage))
                {
                    if (binding.mode != BindingMode::Upstream || !binding.source)
                        continue;
                    const DependencyEdge edge{binding.source->node, node.id};
                    if (moving.contains(edge.first) || moving.contains(edge.second))
                        appendUniqueEdge(result.affectedEdges, edge);
                    if (!validateBinding(target, binding.source->node, binding.source->port, node.id, input,
                                         candidatePos, stage))
                    {
                        result.brokenRelations.push_back({*binding.source, {node.id, input, stage}});
                        appendUniqueEdge(result.brokenEdges, edge);
                    }
                }
            }
        }
    };

    if (delta == GridPoint{})
    {
        result.valid   = true;
        result.changed = false;
        collectAffectedEdges(PositionLookup{});
        return result;
    }

    std::set<Cell> destinations;
    int            minDestX = std::numeric_limits<int>::max();
    int            maxDestX = std::numeric_limits<int>::min();
    int            minDestY = std::numeric_limits<int>::max();
    int            maxDestY = std::numeric_limits<int>::min();
    for (const auto *node : selected)
    {
        const auto position = translated(node->position, delta.x, delta.y);
        if (!destinations.emplace(position.x, position.y).second)
            throw ContractError("移动后的节点相互重叠");
        result.targetPositions.emplace(node->id, position);
        minDestX = std::min(minDestX, position.x);
        maxDestX = std::max(maxDestX, position.x);
        minDestY = std::min(minDestY, position.y);
        maxDestY = std::max(maxDestY, position.y);
    }

    if (mode == GridPlacementMode::Translate)
    {
        for (const auto &node : target.nodes)
        {
            if (!moving.contains(node.id) && destinations.contains({node.position.x, node.position.y}))
            {
                result.hasOverlap = true;
                result.error      = "移动位置与已有节点重叠";
                return result;
            }
        }
    }
    else if (mode == GridPlacementMode::InsertRow)
    {
        const auto span = static_cast<std::int64_t>(maxDestY) - static_cast<std::int64_t>(minDestY) + 1;
        for (const auto &node : target.nodes)
        {
            if (!moving.contains(node.id) && node.position.y >= minDestY)
                result.targetPositions.emplace(node.id, translated(node.position, 0, span));
        }
    }
    else if (mode == GridPlacementMode::InsertColumn)
    {
        const auto span = static_cast<std::int64_t>(maxDestX) - static_cast<std::int64_t>(minDestX) + 1;
        for (const auto &node : target.nodes)
        {
            if (!moving.contains(node.id) && node.position.x >= minDestX)
                result.targetPositions.emplace(node.id, translated(node.position, span, 0));
        }
    }
    else
    {
        throw ContractError("不支持的网格放置模式");
    }

    for (const auto &node : target.nodes)
    {
        const auto it = result.targetPositions.find(node.id);
        if (it != result.targetPositions.end() && it->second != node.position)
        {
            result.changed = true;
            break;
        }
    }

    auto candidatePos = [&](NodeId id) -> std::optional<GridPoint>
    {
        const auto it = result.targetPositions.find(id);
        if (it != result.targetPositions.end())
            return it->second;
        return std::nullopt;
    };
    collectAffectedEdges(candidatePos);
    result.valid = true;
    return result;
}
} // namespace

MoveInspection ProjectEditor::inspectMoveNodes(std::string_view flowId, std::span<const NodeId> nodes, GridPoint delta,
                                               GridPlacementMode mode) const
{
    try
    {
        return inspectMoveTargets(flow(flowId), nodes, delta, mode);
    }
    catch (const std::exception &error)
    {
        MoveInspection failed;
        failed.error = error.what();
        return failed;
    }
}

bool ProjectEditor::canMoveNodes(std::string_view flowId, std::span<const NodeId> nodes, GridPoint delta) const noexcept
{
    if (busy_)
        return false;
    const auto inspection = inspectMoveNodes(flowId, nodes, delta, GridPlacementMode::Translate);
    return inspection.valid && inspection.brokenRelations.empty();
}

bool ProjectEditor::moveNodes(std::string_view flowId, std::span<const NodeId> nodes, GridPoint delta,
                              GridPlacementMode mode, bool disconnectBroken)
{
    requireIdle();
    const auto inspection = inspectMoveTargets(flow(flowId), nodes, delta, mode);
    if (!inspection.valid)
        throw ContractError(inspection.error);
    if (!inspection.changed)
        return false;
    if (!inspection.brokenRelations.empty() && !disconnectBroken)
        throw ContractError("移动后连接不再满足上下层关系");

    if (inspection.brokenRelations.empty())
    {
        auto &target = flow(flowId);
        for (auto &node : target.nodes)
        {
            const auto it = inspection.targetPositions.find(node.id);
            if (it != inspection.targetPositions.end())
                node.position = it->second;
        }
        project_.dirty = true;
        return true;
    }

    ProjectEditor edit(project_);
    auto         &target = edit.flow(flowId);
    requireIncrement(target.structureRevision);
    std::set<NodeId> affectedTargets;
    for (const auto &relation : inspection.brokenRelations)
        affectedTargets.insert(relation.target.node);
    for (const auto targetId : affectedTargets)
        requireIncrement(findNode(target, targetId).executionRevision);

    for (auto &node : target.nodes)
    {
        const auto it = inspection.targetPositions.find(node.id);
        if (it != inspection.targetPositions.end())
            node.position = it->second;
    }
    for (const auto &relation : inspection.brokenRelations)
    {
        auto &node    = findNode(target, relation.target.node);
        auto &binding = node.stageBindings(relation.target.stage).at(relation.target.port);
        binding.source.reset();
    }
    for (const auto targetId : affectedTargets)
        ++findNode(target, targetId).executionRevision;
    ++target.structureRevision;
    commit(std::move(edit.project_));
    return true;
}

CopiedSelection ProjectEditor::copySelection(std::string_view flowId, std::span<const NodeId> nodes) const
{
    requireIdle();
    CopiedSelection result;
    for (const auto *node : selection(flow(flowId), nodes)) result.nodes.push_back(copyNodeConfiguration(*node));
    return result;
}

std::map<NodeId, NodeId> ProjectEditor::pasteSelection(std::string_view targetFlow,
                                                       const CopiedSelection &selection,
                                                       GridPoint preferredOffset)
{
    requireIdle();
    if (selection.nodes.empty())
        throw ContractError("没有可粘贴的节点");
    ProjectEditor edit(project_);
    auto         &target = edit.flow(targetFlow);
    requireIncrement(target.structureRevision);
    std::vector<const NodeDefinition *> selected;
    std::vector<GridPoint>              points;
    selected.reserve(selection.nodes.size());
    points.reserve(selection.nodes.size());
    for (const auto &node : selection.nodes)
    {
        selected.push_back(&node);
        points.push_back(node.position);
    }
    const auto [dx, dy] = nearestTranslation(points, target, preferredOffset);
    auto copied         = duplicateNodes(selected, project_.nextNodeId, dx, dy);
    target.nodes.reserve(target.nodes.size() + copied.nodes.size());
    for (auto &node : copied.nodes) target.nodes.push_back(std::move(node));
    edit.project_.nextNodeId += copied.nodes.size();
    ++target.structureRevision;
    commit(std::move(edit.project_));
    return copied.mapping;
}

bool ProjectEditor::setAlias(std::string_view flowId, NodeId id, std::string alias)
{
    requireIdle();
    ProjectEditor edit(project_);
    auto &node = findNode(edit.flow(flowId), id);
    validateUtf8(alias);
    if (node.alias == alias)
        return false;
    node.alias     = std::move(alias);
    commit(std::move(edit.project_));
    return true;
}

} // namespace visionrt
