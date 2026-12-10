#include "core/ProjectEditor.h"
#include "core/ToolRegistry.h"
#include "core/DefinitionJson.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <limits>
#include <iostream>
#include <string_view>

using namespace visionrt;

namespace {
template<class F>
void rejects(F &&operation, std::string_view reason = {})
{
    bool rejected = false;
    try
    {
        operation();
    }
    catch (const ContractError &error)
    {
        assert(std::string_view(error.what()).find(reason) != std::string_view::npos);
        rejected = true;
    }
    assert(rejected);
}

ToolDefinition integerTool()
{
    ToolDefinition tool;
    tool.nameEn          = "test.integer";
    tool.nameZh = "整数";
    tool.kind        = ToolKind::Cpp;
    tool.inputs      = {
        {1, "输入一", {Type::Int}, std::int32_t{10}},
        {2, "输入二", {Type::Int}, std::int32_t{20}}
    };
    tool.initParams = {
        {0, "初值", {Type::Int}, std::int32_t{1}}
    };
    tool.outputs = {
        {2, "输出", {Type::Int}}
    };
    return tool;
}

const NodeDefinition &node(const ProjectEditor &editor, NodeId id)
{
    for (const auto &flow : editor.project().flows)
        for (const auto &item : flow.nodes)
            if (item.id == id)
                return item;
    throw ContractError("Test node absent");
}

void portProjectionRetainsIdentityAndRejectsInvalidReferences()
{
    auto tool = integerTool();
    tool.outputs.push_back({3, "另一输出", {Type::Int}});
    ProjectEditor editor;
    const auto source = editor.addNode("flow_1", tool, {0, 0});
    const auto target = editor.addNode("flow_1", tool, {0, 1});
    const auto branch = editor.addNode("flow_1", tool, {0, 2});
    editor.setBinding("flow_1", target, 1, {BindingMode::Upstream, Missing{}, SourcePort{source, 2}});
    editor.setBinding("flow_1", target, 2, {BindingMode::Upstream, Missing{}, SourcePort{source, 3}});
    editor.setBinding("flow_1", branch, 1, {BindingMode::Upstream, Missing{}, SourcePort{source, 2}});
    editor.setSource("flow_1", branch, 2, SourcePort{target, 2});
    const auto projection = portRelations(editor.project().flows.front());
    assert(projection.errors.empty());
    assert((projection.active == std::vector<PortRelation>{
        {{source, 2}, {target, 1}},
        {{source, 3}, {target, 2}},
        {{source, 2}, {branch, 1}}
    }));
    assert(dependencyEdges(editor.project().flows.front()).size() == 2);
    assert(editor.referenceCount("flow_1", {source, 2}) == 2);
    assert(editor.referenceCount("flow_1", {source, 3}) == 1);

    auto flow = editor.project().flows.front();
    flow.nodes[1].inputs.at(1).source = SourcePort{source, 99};
    const auto missingPort = portRelations(flow);
    assert(missingPort.active.size() == 2 && missingPort.errors.size() == 1);
    assert(missingPort.errors.front().find("99") != std::string::npos);
    rejects([&] { dependencyEdges(flow); });
    flow.nodes[1].inputs.at(1).source = SourcePort{999, 2};
    assert(portRelations(flow).active.size() == 2 && portRelations(flow).errors.size() == 1);
    rejects([&] { dependencyEdges(flow); });

    flow = editor.project().flows.front();
    flow.nodes[0].signatures.outputs.at(2) = {Type::Array, DType::Double, 2};
    const auto incompatible = portRelations(flow);
    assert(incompatible.active.size() == 1 && incompatible.errors.size() == 2);
    assert((incompatible.active.front() == PortRelation{{source, 3}, {target, 2}}));
    rejects([&] { dependencyEdges(flow); });
    flow.nodes[0].signatures.outputs.erase(2);
    assert(portRelations(flow).active.size() == 1 && portRelations(flow).errors.size() == 2);
    flow.nodes.push_back(flow.nodes.front());
    rejects([&] { portRelations(flow); });
    assert(portRelations(editor.project().flows.front()).active == projection.active);
}

void cycleRejectionIsAtomic()
{
    ProjectEditor editor;
    const auto    tool  = integerTool();
    const auto    a     = editor.addNode("flow_1", tool, {0, 1});
    const auto    b     = editor.addNode("flow_1", tool, {0, 2});
    const auto    c     = editor.addNode("flow_1", tool, {0, 3});
    const auto    spare = editor.addNode("flow_1", tool, {0, 0});
    editor.setBinding("flow_1", b, 1,
                      {
                          BindingMode::Upstream, std::int32_t{10},
                           SourcePort{a, 2}
    });
    editor.setBinding("flow_1", b, 2,
                      {
                          BindingMode::Upstream, std::int32_t{20},
                           SourcePort{a, 2}
    });
    editor.setBinding("flow_1", c, 1,
                      {
                          BindingMode::Upstream, std::int32_t{10},
                           SourcePort{b, 2}
    });
    editor.setBinding("flow_1", a, 1,
                      {
                          BindingMode::Upstream, std::int32_t{10},
                           SourcePort{spare, 2}
    });
    assert(dependencyEdges(editor.project().flows.front()).size() == 3);
    assert(editor.referenceCount("flow_1", {a, 2}) == 2);
    editor.markSaved();
    const auto execution = node(editor, a).executionRevision;
    const auto structure = editor.project().flows.front().structureRevision;
    rejects([&] { editor.setSource("flow_1", a, 1, SourcePort{c, 2}); });
    assert(!editor.project().dirty);
    assert(node(editor, a).executionRevision == execution);
    assert(editor.project().flows.front().structureRevision == structure);
    assert((node(editor, a).inputs.at(1).source == SourcePort{spare, 2}));
    const auto candidates = editor.compatibleSources("flow_1", a, 1);
    assert(std::find(candidates.begin(), candidates.end(), SourcePort{c, 2}) == candidates.end());
    assert(std::find(candidates.begin(), candidates.end(), SourcePort{spare, 2}) != candidates.end());
}

void inactiveDraftsOnlyDirty()
{
    ProjectEditor editor;
    const auto    tool      = integerTool();
    const auto    a         = editor.addNode("flow_1", tool, {0, 0});
    const auto    b         = editor.addNode("flow_1", tool, {0, 1});
    const auto    structure = editor.project().flows.front().structureRevision;
    editor.markSaved();
    assert(editor.setSource("flow_1", b, 1, SourcePort{a, 2}));
    assert(editor.project().dirty);
    assert(node(editor, b).executionRevision == 0);
    assert(editor.project().flows.front().structureRevision == structure);
    assert(dependencyEdges(editor.project().flows.front()).empty());
    editor.setMode("flow_1", b, 1, BindingMode::Upstream);
    assert(node(editor, b).executionRevision == 1);
    assert(editor.referenceCount("flow_1", {a, 2}) == 1);
    editor.setSource("flow_1", a, 1, SourcePort{b, 2});
    assert(node(editor, a).executionRevision == 0);
    editor.markSaved();
    rejects([&] { editor.setMode("flow_1", a, 1, BindingMode::Upstream); });
    assert(!editor.project().dirty);
    assert(node(editor, a).inputs.at(1).mode == BindingMode::Literal);
    assert((node(editor, a).inputs.at(1).source == SourcePort{b, 2}));
    editor.markSaved();
    editor.setLiteral("flow_1", b, 1, std::int32_t{99});
    assert(editor.project().dirty);
    assert(node(editor, b).executionRevision == 1);
    assert(editor.project().flows.front().structureRevision == structure + 1);
    editor.markSaved();
    assert(!editor.setLiteral("flow_1", b, 1, std::int32_t{99}));
    assert(!editor.project().dirty);
    editor.unbind("flow_1", b, 1);
    assert(node(editor, b).inputs.at(1).mode == BindingMode::Upstream);
    assert(!node(editor, b).inputs.at(1).source);
    assert(std::get<std::int32_t>(node(editor, b).inputs.at(1).literal) == 99);
    editor.setMode("flow_1", b, 1, BindingMode::Literal);
    assert(node(editor, b).executionRevision == 3);
    editor.setLiteral("flow_1", b, 0, std::int32_t{42}, PortStage::Init);
    assert(node(editor, b).executionRevision == 4);
    editor.markSaved();
    rejects([&] { editor.setLiteral("flow_1", b, 1, true); });
    assert(!editor.project().dirty);
    assert(node(editor, b).executionRevision == 4);

    auto arrays                = integerTool();
    arrays.inputs.front().type = {Type::Array, DType::Int, 1};
    const auto makeValue       = []
    {
        return Array::fromNested(NestedVector<std::int32_t, 1>{2, 9});
    };
    arrays.inputs.front().defaultValue = makeValue();
    const auto arrayNode               = editor.addNode("flow_1", arrays, {2, 0});
    editor.markSaved();
    assert(!editor.setLiteral("flow_1", arrayNode, 1, makeValue()));
    assert(!editor.project().dirty);
    assert(node(editor, arrayNode).executionRevision == 0);
}

void copiesRemapInternalSourcesAndPreserveOriginals()
{
    ProjectEditor editor;
    auto          tool = integerTool();
    tool.initParams.push_back({1, "来源流程", {Type::String}, std::string("flow_1")});
    tool.initParams.push_back({2, "来源节点", {Type::String}, std::string("0")});
    const auto external   = editor.addNode("flow_1", tool, {0, 0});
    const auto a          = editor.addNode("flow_1", tool, {0, 1});
    const auto b          = editor.addNode("flow_1", tool, {0, 2});
    const auto downstream = editor.addNode("flow_1", tool, {0, 3});
    editor.setBinding("flow_1", a, 1,
                      {
                          BindingMode::Upstream, std::int32_t{71},
                           SourcePort{external, 2}
    });
    editor.setBinding("flow_1", b, 1,
                      {
                          BindingMode::Upstream, std::int32_t{72},
                           SourcePort{a, 2}
    });
    editor.setSource("flow_1", b, 2, SourcePort{external, 2});
    editor.setBinding("flow_1", downstream, 1,
                      {
                          BindingMode::Upstream, std::int32_t{73},
                           SourcePort{b, 2}
    });
    editor.setAlias("flow_1", a, "复制备注");
    editor.setLiteral("flow_1", a, 0, std::int32_t{24}, PortStage::Init);
    const auto snapshot = editor.copySelection("flow_1", std::array{a, b});
    editor.setAlias("flow_1", a, "已修改");
    editor.setLiteral("flow_1", a, 1, std::int32_t{99});
    const auto mapping = editor.pasteSelection("flow_1", snapshot, {0, 0});
    const auto newA    = mapping.at(a);
    const auto newB    = mapping.at(b);
    assert(newA != a && newB != b && newA != newB);
    assert(!node(editor, newA).inputs.at(1).source);
    assert(node(editor, newA).inputs.at(1).mode == BindingMode::Upstream);
    assert((node(editor, newB).inputs.at(1).source == SourcePort{newA, 2}));
    assert(!node(editor, newB).inputs.at(2).source);
    assert((node(editor, downstream).inputs.at(1).source == SourcePort{b, 2}));
    assert(node(editor, newA).alias == "复制备注");
    assert(std::get<std::int32_t>(node(editor, newA).initParams.at(0).literal) == 24);
    assert(std::get<std::int32_t>(node(editor, newA).inputs.at(1).literal) == 71);
    assert(node(editor, newA).position.x == node(editor, newB).position.x);
    assert(node(editor, newB).position.y - node(editor, newA).position.y == 1);
    assert(node(editor, newA).position != node(editor, a).position);
    assert(node(editor, newA).executionRevision == 0);
    const auto  newFlow = editor.copyFlow("flow_1");
    const auto &copied  = editor.project().flows.back();
    assert(copied.id == newFlow && copied.id != "flow_1");
    assert(copied.name != editor.project().flows.front().name);
    assert(copied.runSelected);
    assert(copied.nodes.size() == editor.project().flows.front().nodes.size());
    assert((copied.nodes[1].inputs.at(1).source == SourcePort{copied.nodes[0].id, 2}));
    assert(std::get<std::int32_t>(copied.nodes[1].initParams.at(0).literal) == 24);
    assert(std::get<std::string>(copied.nodes[1].initParams.at(1).literal) == "flow_1");
    assert(std::get<std::string>(copied.nodes[1].initParams.at(2).literal) == "0");
}

void movementAndDeletionAreAtomic()
{
    ProjectEditor editor;
    const auto    tool = integerTool();
    const auto    a    = editor.addNode("flow_1", tool, {0, 0});
    const auto    b    = editor.addNode("flow_1", tool, {1, 0});
    const auto    blocker = editor.addNode("flow_1", tool, {2, 0});
    (void)blocker;
    const auto    near = editor.addNode("flow_1", tool, {2, 0});
    assert((node(editor, near).position == GridPoint{2, -1}));
    const auto    c    = editor.addNode("flow_1", tool, {2, 2});
    editor.setBinding("flow_1", c, 1,
                      {
                          BindingMode::Upstream, std::int32_t{10},
                           SourcePort{b, 2}
    });
    editor.setSource("flow_1", near, 1, SourcePort{b, 2});
    const auto structure = editor.project().flows.front().structureRevision;
    editor.markSaved();
    assert(!editor.canMoveNodes("flow_1", std::array{a, b}, {1, 0}));
    assert(!editor.project().dirty);
    rejects([&] { editor.moveNodes("flow_1", std::array{a, b}, {1, 0}); });
    assert(!editor.project().dirty);
    assert((node(editor, a).position == GridPoint{0, 0}));
    assert((node(editor, b).position == GridPoint{1, 0}));
    assert(editor.canMoveNodes("flow_1", std::array{a, b}, {0, 1}));
    editor.moveNodes("flow_1", std::array{a, b}, {0, 1});
    assert(!editor.canMoveNodes("flow_1", std::array{c}, {0, -1}));
    assert((node(editor, a).position == GridPoint{0, 1}));
    assert((node(editor, b).position == GridPoint{1, 1}));
    assert(node(editor, a).executionRevision == 0);
    assert(editor.project().flows.front().structureRevision == structure);
    editor.removeNodes("flow_1", std::array{a, b});
    assert(!node(editor, c).inputs.at(1).source);
    assert(!node(editor, near).inputs.at(1).source);
    assert(node(editor, c).executionRevision == 2);
    assert(node(editor, near).executionRevision == 0);
    assert(editor.project().flows.front().structureRevision == structure + 1);
    const auto next = editor.addNode("flow_1", tool, {0, 0});
    assert(next > near);
    editor.removeNodes("flow_1", std::array{next});
    assert(editor.addNode("flow_1", tool, {0, 0}) > next);
}

void flowsAndBusyGuard()
{
    ProjectEditor editor;
    const auto    tool   = integerTool();
    const auto    a      = editor.addNode("flow_1", tool, {0, 0});
    const auto    second = editor.addFlow("第二流程");
    editor.setRunSelected(second, false);
    editor.renameFlow(second, "改名");
    assert(!editor.project().flows.back().runSelected);
    editor.markSaved();
    rejects([&] { editor.renameFlow(second, "流程1"); });
    assert(!editor.project().dirty);
    assert(editor.removeFlow(second) == "flow_1");
    rejects([&] { editor.removeFlow("flow_1"); });
    const auto third = editor.addFlow("第三流程");
    assert(third != second);
    editor.markSaved();
    editor.setBusy(true);
    rejects([&] { editor.renameProject("busy"); }, "运行或管理期间不能修改工程配置");
    rejects([&] { editor.addFlow(); });
    rejects([&] { editor.renameFlow("flow_1", "busy"); });
    rejects([&] { editor.setRunSelected("flow_1", false); });
    rejects([&] { editor.removeFlow(third); });
    rejects([&] { editor.copyFlow("flow_1"); });
    rejects([&] { editor.addNode("flow_1", tool, {0, 0}); });
    rejects([&] { editor.removeNodes("flow_1", std::array{a}); });
    assert(!editor.canMoveNodes("flow_1", std::array{a}, {1, 0}));
    rejects([&] { editor.moveNodes("flow_1", std::array{a}, {1, 0}); });
    rejects([&] { (void)editor.copySelection("flow_1", std::array{a}); });
    rejects([&] { (void)editor.pasteSelection(third, CopiedSelection{}, {0, 0}); });
    rejects([&] { editor.setAlias("flow_1", a, "busy"); });
    rejects([&] { editor.setLiteral("flow_1", a, 1, std::int32_t{4}); });
    rejects([&] { editor.setLiteral("flow_1", a, 0, std::int32_t{4}, PortStage::Init); });
    rejects([&] { editor.setMode("flow_1", a, 1, BindingMode::Upstream); });
    rejects([&] { editor.unbind("flow_1", a, 1); });
    rejects([&] { editor.replaceProject({}); });
    assert(!editor.project().dirty);
    editor.setBusy(false);
    editor.setAlias("flow_1", a, "备注");
    assert(node(editor, a).title() == "备注-0");
    assert(node(editor, a).executionRevision == 0);
}

void exhaustedCountersAndCoordinateOverflowRejectWithoutChanges()
{
    ProjectEditor editor;
    const auto    tool = integerTool();
    const auto    a    = editor.addNode("flow_1", tool, {std::numeric_limits<int>::max(), 2});
    const auto    b    = editor.addNode("flow_1", tool, {0, 1});
    editor.markSaved();
    assert(!editor.canMoveNodes("flow_1", std::array{a, b}, {1, 0}));
    rejects([&] { editor.moveNodes("flow_1", std::array{a, b}, {1, 0}); });
    assert(!editor.project().dirty);
    assert((node(editor, b).position == GridPoint{0, 1}));
    const auto snapshot = editor.copySelection("flow_1", std::array{a, b});
    auto exhausted       = editor.project();
    exhausted.nextNodeId = std::numeric_limits<NodeId>::max();
    editor.replaceProject(exhausted);
    rejects([&] { editor.addNode("flow_1", tool, {4, 0}); });
    rejects([&] { (void)editor.pasteSelection("flow_1", snapshot, {0, 2}); });
    rejects([&] { editor.copyFlow("flow_1"); });
    assert(!editor.project().dirty);
    assert(editor.project().nextNodeId == std::numeric_limits<NodeId>::max());
    assert(editor.project().flows.size() == 1 && editor.project().flows.front().nodes.size() == 2);
    exhausted.nextNodeId = 2;
    exhausted.nextFlowId = std::numeric_limits<std::uint64_t>::max();
    editor.replaceProject(exhausted);
    rejects([&] { editor.addFlow(); });
    assert(!editor.project().dirty);
    exhausted.nextFlowId                                    = 2;
    exhausted.flows.front().nodes.front().executionRevision = std::numeric_limits<std::uint64_t>::max();
    editor.replaceProject(exhausted);
    rejects([&] { editor.setLiteral("flow_1", a, 1, std::int32_t{123}); });
    rejects([&] { editor.setLiteral("flow_1", a, 0, std::int32_t{123}, PortStage::Init); });
    assert(!editor.project().dirty);
    assert(std::get<std::int32_t>(node(editor, a).inputs.at(1).literal) == 10);
    assert(std::get<std::int32_t>(node(editor, a).initParams.at(0).literal) == 1);
    exhausted.flows.front().nodes.front().executionRevision = 0;
    exhausted.flows.front().structureRevision               = std::numeric_limits<std::uint64_t>::max();
    editor.replaceProject(exhausted);
    rejects(
        [&]
        {
            editor.setBinding("flow_1", a, 1,
                              {
                                  BindingMode::Upstream, std::int32_t{10},
                                   SourcePort{b, 2}
            });
        });
    rejects([&] { editor.removeNodes("flow_1", std::array{a}); });
    assert(!editor.project().dirty);
    assert(!node(editor, a).inputs.at(1).source);
    // An inactive source is a persisted draft, not a graph/revision update.
    assert(editor.setSource("flow_1", a, 1, SourcePort{b, 2}));
    assert(node(editor, a).executionRevision == 0);
}

void compatibilityAndRelationshipMenusUseEffectiveInputs()
{
    ProjectEditor editor;
    const auto    tool           = integerTool();
    const auto    a              = editor.addNode("flow_1", tool, {0, 0});
    const auto    b              = editor.addNode("flow_1", tool, {0, 2});
    auto          boolean        = integerTool();
    boolean.outputs.front().type = {Type::Bool};
    const auto incompatible      = editor.addNode("flow_1", boolean, {0, 1});
    const auto otherFlow         = editor.addFlow();
    const auto otherNode         = editor.addNode(otherFlow, tool, {0, 0});
    editor.markSaved();
    rejects([&] { editor.setSource("flow_1", b, 1, SourcePort{incompatible, 2}); });
    rejects([&] { editor.setSource("flow_1", b, 1, SourcePort{otherNode, 2}); });
    assert(!editor.project().dirty);
    const auto candidates = editor.compatibleSources("flow_1", b, 1);
    assert(std::find(candidates.begin(), candidates.end(), SourcePort{a, 2}) != candidates.end());
    assert(std::find(candidates.begin(), candidates.end(), SourcePort{incompatible, 2}) == candidates.end());
    assert(std::find(candidates.begin(), candidates.end(), SourcePort{otherNode, 2}) == candidates.end());
    editor.setBinding("flow_1", b, 1,
                      {
                          BindingMode::Upstream, std::int32_t{10},
                           SourcePort{a, 2}
    });
    const auto inputs = editor.compatibleInputs("flow_1", {a, 2});
    assert(std::find(inputs.begin(), inputs.end(), InputPort{b, 1}) == inputs.end());
    assert(std::find(inputs.begin(), inputs.end(), InputPort{b, 2}) != inputs.end());
    const auto reverseInputs = editor.compatibleInputs("flow_1", {b, 2});
    assert(std::find(reverseInputs.begin(), reverseInputs.end(), InputPort{a, 1}) == reverseInputs.end());
    editor.setSource("flow_1", b, 2, SourcePort{a, 2});
    assert(editor.referenceCount("flow_1", {a, 2}) == 1);
    editor.setMode("flow_1", b, 2, BindingMode::Upstream);
    assert(editor.referenceCount("flow_1", {a, 2}) == 2);
    assert((dependencyEdges(editor.project().flows.front())
            == std::vector<DependencyEdge>{
                {a, b}
    }));
}
void bindingEffectiveSourceDraftsAndOccupiedContract()
{
    ProjectEditor editor;
    const auto tool = integerTool();
    const auto a = editor.addNode("flow_1", tool, {0, 0});
    const auto c = editor.addNode("flow_1", tool, {1, 0});
    const auto b = editor.addNode("flow_1", tool, {0, 2});

    // 1. Literal with old draft source
    editor.setBinding("flow_1", b, 1,
                      {BindingMode::Literal, std::int32_t{42}, SourcePort{a, 2}});
    assert(node(editor, b).inputs.at(1).mode == BindingMode::Literal);
    assert(node(editor, b).inputs.at(1).source == SourcePort(a, 2));
    assert(!effectiveSource(node(editor, b).inputs.at(1)).has_value());

    // candidateInputsWithState must treat Literal with draft as Free (connected=false, occupied=false)
    const auto candsA = candidateInputsWithState(editor.project().flows.front(), {a, 2});
    const auto itBFirstA = std::find_if(candsA.begin(), candsA.end(), [&](const auto &item) {
        return item.node == b && item.port == 1;
    });
    assert(itBFirstA != candsA.end());
    assert(!itBFirstA->connected && !itBFirstA->occupied);

    // compatibleInputs must include b.first
    const auto inputsC = editor.compatibleInputs("flow_1", {c, 2});
    assert(std::find(inputsC.begin(), inputsC.end(), InputPort{b, 1}) != inputsC.end());

    // bindFreeInput from c must succeed, overwriting old draft source and switching to Upstream
    assert(editor.bindFreeInput("flow_1", {c, 2}, {b, 1}));
    assert(node(editor, b).inputs.at(1).mode == BindingMode::Upstream);
    assert(node(editor, b).inputs.at(1).source == SourcePort(c, 2));
    assert(effectiveSource(node(editor, b).inputs.at(1)).value() == SourcePort(c, 2));

    // 2. Upstream occupied: candidateInputsWithState for a must report occupied=true
    const auto candsA_after = candidateInputsWithState(editor.project().flows.front(), {a, 2});
    const auto itBFirstA_after = std::find_if(candsA_after.begin(), candsA_after.end(), [&](const auto &item) {
        return item.node == b && item.port == 1;
    });
    assert(itBFirstA_after != candsA_after.end());
    assert(!itBFirstA_after->connected && itBFirstA_after->occupied);

    // bindFreeInput from a while occupied must throw
    rejects([&] { editor.bindFreeInput("flow_1", {a, 2}, {b, 1}); }, "输入端口已关联上游");

    // Connected candidate: for c, it must be connected=true, occupied=false
    const auto candsC = candidateInputsWithState(editor.project().flows.front(), {c, 2});
    const auto itBFirstC = std::find_if(candsC.begin(), candsC.end(), [&](const auto &item) {
        return item.node == b && item.port == 1;
    });
    assert(itBFirstC != candsC.end());
    assert(itBFirstC->connected && !itBFirstC->occupied);
}
} // namespace

void receiverOutputFollowsItsSource()
{
    const auto    receiver = parseToolDefinitionJson(R"json({
  "name_en": "ReceiveFlowResult",
  "name_zh": "跨流程接收",
  "version": "1.0.0",
  "implementation": {
    "kind": "host",
    "binding": "visionrt.receiver"
  },
  "init_params": [
    {
      "id": 1,
      "name_en": "source_flow_id",
      "name_zh": "源流程",
      "type": "string"
    },
    {
      "id": 2,
      "name_en": "source_node_seq",
      "name_zh": "源节点",
      "type": "string"
    },
    {
      "id": 3,
      "name_en": "source_port_id",
      "name_zh": "源端口",
      "type": "int"
    }
  ],
  "outputs": [
    {
      "id": 2,
      "name_en": "value",
      "name_zh": "数据",
      "type_from": {
        "flow": "init.1",
        "node": "init.2",
        "port": "init.3"
      }
    }
  ],
  "schema_version": 5
})json",
                                                     {}, {ToolOrigin::Builtin, {}});
    ProjectEditor editor;
    const auto sourceFlow = editor.addFlow("source");
    const auto sender = editor.addNode(sourceFlow, integerTool(), {});
    auto arrays = integerTool();
    arrays.nameEn = "test.arrays";
    arrays.outputs.front().type = {Type::Array, DType::Double, 2};
    const auto arraySender = editor.addNode(sourceFlow, arrays, {1, 0});
    const auto receive = editor.addNode("flow_1", receiver, {});
    assert(!node(editor, receive).signatures.outputs.contains(2));
    editor.setLiteral("flow_1", receive, 1, std::string(sourceFlow), PortStage::Init);
    editor.setLiteral("flow_1", receive, 2, std::string(std::to_string(sender)), PortStage::Init);
    editor.setLiteral("flow_1", receive, 3, std::int32_t{2}, PortStage::Init);
    assert(node(editor, receive).signatures.outputs.at(2) == TypeSpec{Type::Int});
    const auto sink = editor.addNode("flow_1", integerTool(), {0, 10});
    editor.setSource("flow_1", sink, 1, SourcePort{receive, 2});
    editor.setMode("flow_1", sink, 1, BindingMode::Upstream);
    assert(dependencyEdges(editor.project().flows.front()).size() == 1);
    const auto otherSink = editor.addNode("flow_1", integerTool(), {10, 10});
    const auto replacement = editor.addNode("flow_1", integerTool(), {10, 0});
    editor.setBinding("flow_1", otherSink, 1,
                      {BindingMode::Upstream, Missing{}, SourcePort{receive, 2}});
    const auto revision = node(editor, receive).executionRevision;
    for (const auto &value :
         {std::string("0") + std::to_string(sender), "+" + std::to_string(sender), " " + std::to_string(sender),
          std::to_string(sender) + " ", std::string("18446744073709551616")})
    {
        editor.setLiteral("flow_1", receive, 2, value, PortStage::Init);
        assert(!node(editor, receive).signatures.outputs.contains(2));
        assert(node(editor, receive).outputTypeErrors.at(2).find("源节点序号") != std::string::npos);
    }
    editor.setLiteral("flow_1", receive, 2, std::string(std::to_string(arraySender)), PortStage::Init);
    assert(node(editor, receive).signatures.outputs.at(2) == arrays.outputs.front().type);
    assert(node(editor, receive).executionRevision > revision);
    rejects([&] { dependencyEdges(editor.project().flows.front()); });
    const auto sources = editor.compatibleSources("flow_1", sink, 1);
    assert(std::find(sources.begin(), sources.end(), SourcePort{replacement, 2}) != sources.end());
    const auto inputs = editor.compatibleInputs("flow_1", {replacement, 2});
    assert(std::find(inputs.begin(), inputs.end(), InputPort{sink, 2}) != inputs.end());
    assert(std::find(inputs.begin(), inputs.end(), InputPort{sink, 1}) == inputs.end());
    assert(editor.setSource("flow_1", sink, 1, SourcePort{replacement, 2}));
    assert(portRelations(editor.project().flows.front()).errors.size() == 1);
    rejects([&] { dependencyEdges(editor.project().flows.front()); });
    const auto beforeCycle = node(editor, replacement).inputs.at(1).source;
    rejects([&] { editor.setBinding("flow_1", replacement, 1,
                    {BindingMode::Upstream, Missing{}, SourcePort{sink, 2}}); });
    assert(node(editor, replacement).inputs.at(1).source == beforeCycle);
    assert(editor.unbind("flow_1", otherSink, 1));
    assert(portRelations(editor.project().flows.front()).errors.empty());
    assert(dependencyEdges(editor.project().flows.front()).size() == 1);
    editor.setLiteral("flow_1", receive, 3, std::int32_t{9}, PortStage::Init);
    assert(!node(editor, receive).signatures.outputs.contains(2));
    editor.setLiteral("flow_1", receive, 3, std::int32_t{2}, PortStage::Init);
    assert(node(editor, receive).signatures.outputs.at(2) == arrays.outputs.front().type);
    editor.renameFlow(sourceFlow, "renamed");
    assert(node(editor, receive).signatures.outputs.at(2) == arrays.outputs.front().type);
    editor.setAlias(sourceFlow, arraySender, "new source");
    assert(node(editor, receive).signatures.outputs.at(2) == arrays.outputs.front().type);
    const auto copied = editor.pasteSelection(
        sourceFlow, editor.copySelection("flow_1", std::array{receive}), {4, 0});
    assert(!node(editor, copied.at(receive)).signatures.outputs.contains(2));
    const auto chainFlow = editor.addFlow("chain");
    const auto chain = editor.addNode(chainFlow, receiver, {});
    editor.setLiteral(chainFlow, chain, 1, std::string("flow_1"), PortStage::Init);
    editor.setLiteral(chainFlow, chain, 2, std::string(std::to_string(receive)), PortStage::Init);
    editor.setLiteral(chainFlow, chain, 3, std::int32_t{2}, PortStage::Init);
    assert(node(editor, chain).signatures.outputs.at(2) == arrays.outputs.front().type);
    auto exhausted = editor.project();
    for (auto &flow : exhausted.flows)
        for (auto &item : flow.nodes)
            if (item.id == receive) item.executionRevision = std::numeric_limits<std::uint64_t>::max();
    ProjectEditor atomic(std::move(exhausted));
    rejects([&] { atomic.removeNodes(sourceFlow, std::array{arraySender}); });
    assert(node(atomic, arraySender).id == arraySender);
    assert(node(atomic, receive).signatures.outputs.at(2) == arrays.outputs.front().type);
    editor.removeNodes(sourceFlow, std::array{arraySender});
    assert(!node(editor, receive).signatures.outputs.contains(2));
    assert(!node(editor, chain).signatures.outputs.contains(2));
    editor.setLiteral("flow_1", receive, 1, std::string(chainFlow), PortStage::Init);
    editor.setLiteral("flow_1", receive, 2, std::string(std::to_string(chain)), PortStage::Init);
    assert(!node(editor, receive).signatures.outputs.contains(2));
    assert(!node(editor, chain).signatures.outputs.contains(2));
}

void stageBindingsAndImageUpstreamOnlyContract()
{
    ToolDefinition tool;
    tool.nameEn  = "test.stage_bindings";
    tool.nameZh  = "三阶段绑定";
    tool.version = "1";
    tool.kind    = ToolKind::Cpp;
    tool.initParams = {
        {1, "初始化数值", {Type::Int}, std::int32_t{5}},
        {2, "初始化图像", {Type::Image}, DataRef<Image>(Image{})}
    };
    tool.trainParams = {
        {1, "训练参数", {Type::String}, std::string("cfg")}
    };
    tool.inputs = {
        {1, "输入数值", {Type::Int}, std::int32_t{1}},
        {2, "输入图像", {Type::Image}, DataRef<Image>(Image{})}
    };
    tool.outputs = {
        {2, "输出数值", {Type::Int}},
        {3, "输出图像", {Type::Image}},
        {4, "输出路径", {Type::String}}
    };

    ProjectEditor editor;
    const auto    src = editor.addNode("flow_1", tool, {0, 0});
    const auto    dst = editor.addNode("flow_1", tool, {0, 1});

    // Image ports in both Init and Inputs must default to Upstream and refuse Literal.
    assert(node(editor, dst).initParams.at(2).mode == BindingMode::Upstream);
    assert(node(editor, dst).inputs.at(2).mode == BindingMode::Upstream);
    rejects([&] { editor.setMode("flow_1", dst, 2, BindingMode::Literal, PortStage::Init); });
    rejects([&] { editor.setMode("flow_1", dst, 2, BindingMode::Literal, PortStage::Inputs); });

    // Host upstream-status port defaults to Upstream (unconnected, literal 0) and still allows Literal mode.
    const auto &statusBinding = node(editor, dst).inputs.at(kUpstreamStatusPort);
    assert(statusBinding.mode == BindingMode::Upstream && !statusBinding.source
           && std::get<std::int32_t>(statusBinding.literal) == 0);
    assert(editor.setMode("flow_1", dst, kUpstreamStatusPort, BindingMode::Literal, PortStage::Inputs));
    assert(node(editor, dst).inputs.at(kUpstreamStatusPort).mode == BindingMode::Literal);
    assert(editor.setMode("flow_1", dst, kUpstreamStatusPort, BindingMode::Upstream, PortStage::Inputs));
    assert(node(editor, dst).inputs.at(kUpstreamStatusPort).mode == BindingMode::Upstream);

    // Non-image Init and Train ports default to Literal and can bind upstream.
    assert(node(editor, dst).initParams.at(1).mode == BindingMode::Literal);
    assert(node(editor, dst).trainParams.at(0).mode == BindingMode::Literal);
    assert(editor.bindFreeInput("flow_1", {src, 2}, {dst, 1, PortStage::Init}));
    assert(editor.bindFreeInput("flow_1", {src, 4}, {dst, 0, PortStage::Train}));
    assert(editor.bindFreeInput("flow_1", {src, 3}, {dst, 2, PortStage::Init}));

    const auto relations = portRelations(editor.project().flows.front());
    assert(relations.errors.empty() && relations.active.size() == 3);
    assert(dependencyEdges(editor.project().flows.front()).size() == 1);

    // Upstream-bound Init/Train ports refuse direct setLiteralWrites.
    const std::array<LiteralWrite, 1> initWrite{{{PortStage::Init, 1, std::int32_t{9}}}};
    const std::array<LiteralWrite, 1> trainWrite{{{PortStage::Train, 0, std::string("other.zip")}}};
    rejects([&] { editor.setLiteralWrites("flow_1", dst, initWrite); });
    rejects([&] { editor.setLiteralWrites("flow_1", dst, trainWrite); });

    // Hierarchy check protects Init/Train upstream wires on moveNodes.
    rejects([&] { editor.moveNodes("flow_1", std::array{dst}, {0, -2}); });

    // Copy & paste remaps internal Init/Train upstream sources.
    const auto copied = editor.copySelection("flow_1", std::array{src, dst});
    const auto mapped = editor.pasteSelection("flow_1", copied, {2, 0});
    assert((node(editor, mapped.at(dst)).initParams.at(1).source == SourcePort{mapped.at(src), 2}));
    assert((node(editor, mapped.at(dst)).trainParams.at(0).source == SourcePort{mapped.at(src), 4}));

    // Removing source clears Init/Train upstream sources.
    editor.removeNodes("flow_1", std::array{src});
    assert(!node(editor, dst).initParams.at(1).source);
    assert(!node(editor, dst).trainParams.at(0).source);
    assert(node(editor, dst).initParams.at(2).mode == BindingMode::Upstream && !node(editor, dst).initParams.at(2).source);
}

void moveInspectionInsertShiftAndAtomicDisconnectContract()
{
    ProjectEditor editor;
    auto          tool   = integerTool();
    tool.outputs.push_back({3, "图像输出", {Type::Image}});
    tool.inputs.push_back({3, "输入图像", {Type::Image}, DataRef<Image>(Image{})});
    tool.initParams.push_back({1, "初始化整数", {Type::Int}, std::int32_t{0}});
    tool.trainParams.push_back({1, "训练整数", {Type::Int}, std::int32_t{0}});

    const auto n0 = editor.addNode("flow_1", tool, {0, 0});
    const auto n1 = editor.addNode("flow_1", tool, {0, 1});
    const auto n2 = editor.addNode("flow_1", tool, {0, 2});
    const auto n3 = editor.addNode("flow_1", tool, {1, 1});
    assert(editor.bindFreeInput("flow_1", {n0, 2}, {n1, 1, PortStage::Init}));
    assert(editor.bindFreeInput("flow_1", {n0, 3}, {n1, 3, PortStage::Inputs}));
    assert(editor.bindFreeInput("flow_1", {n1, 2}, {n2, 1, PortStage::Train}));
    assert(editor.bindFreeInput("flow_1", {n0, 2}, {n3, 1, PortStage::Inputs}));

    // 1. Translate overlap check reports hasOverlap=true, valid=false
    const auto overlap = editor.inspectMoveNodes("flow_1", std::array{n2}, {0, -1}, GridPlacementMode::Translate);
    assert(!overlap.valid && overlap.hasOverlap && !overlap.error.empty());

    // 2. Translate valid move preserves bindings and reports affectedEdges
    const auto validShift = editor.inspectMoveNodes("flow_1", std::array{n3}, {1, 0}, GridPlacementMode::Translate);
    assert(validShift.valid && !validShift.hasOverlap && validShift.changed);
    assert(validShift.brokenRelations.empty() && validShift.brokenEdges.empty());
    assert((validShift.affectedEdges == std::vector<DependencyEdge>{{n0, n3}}));
    assert((validShift.targetPositions.at(n3) == GridPoint{2, 1}));

    // 3. InsertRow shifts all non-moving nodes with y >= insertStartY downward, zero overlap
    const auto rowInsert = editor.inspectMoveNodes("flow_1", std::array{n2}, {0, -1}, GridPlacementMode::InsertRow);
    assert(rowInsert.valid && !rowInsert.hasOverlap && rowInsert.changed);
    assert((rowInsert.targetPositions.at(n2) == GridPoint{0, 1}));
    assert((rowInsert.targetPositions.at(n1) == GridPoint{0, 2}));
    assert((rowInsert.targetPositions.at(n3) == GridPoint{1, 2}));
    assert(rowInsert.brokenRelations.size() == 1);
    assert(rowInsert.brokenRelations.front().source.node == n1
           && rowInsert.brokenRelations.front().target.node == n2
           && rowInsert.brokenRelations.front().target.stage == PortStage::Train);
    assert((rowInsert.brokenEdges == std::vector<DependencyEdge>{{n1, n2}}));
    assert((rowInsert.affectedEdges == std::vector<DependencyEdge>{{n1, n2}}));

    // Moving without disconnectBroken throws and leaves project untouched.
    editor.markSaved();
    rejects([&] { editor.moveNodes("flow_1", std::array{n2}, {0, -1}, GridPlacementMode::InsertRow, false); });
    assert(!editor.project().dirty);
    assert((node(editor, n1).position == GridPoint{0, 1}));
    assert((node(editor, n2).position == GridPoint{0, 2}));

    // Moving with disconnectBroken atomically shifts nodes, disconnects only brokenRelations, and bumps revisions.
    const auto prevStructRev = editor.project().flows.front().structureRevision;
    const auto prevN2ExecRev = node(editor, n2).executionRevision;
    const auto prevN1ExecRev = node(editor, n1).executionRevision;
    assert(editor.moveNodes("flow_1", std::array{n2}, {0, -1}, GridPlacementMode::InsertRow, true));
    assert((node(editor, n2).position == GridPoint{0, 1}));
    assert((node(editor, n1).position == GridPoint{0, 2}));
    assert((node(editor, n3).position == GridPoint{1, 2}));
    assert(!node(editor, n2).trainParams.at(1).source);
    assert((node(editor, n1).initParams.at(1).source == SourcePort{n0, 2}));
    assert((node(editor, n1).inputs.at(3).source == SourcePort{n0, 3}));
    assert(node(editor, n2).executionRevision == prevN2ExecRev + 1);
    assert(node(editor, n1).executionRevision == prevN1ExecRev);
    assert(editor.project().flows.front().structureRevision == prevStructRev + 1);

    // 4. InsertColumn shifts non-moving nodes with x >= insertStartX rightward and preserves valid bindings.
    const auto colInsert = editor.inspectMoveNodes("flow_1", std::array{n2}, {1, 0}, GridPlacementMode::InsertColumn);
    assert(colInsert.valid && colInsert.changed && colInsert.brokenRelations.empty());
    assert((colInsert.targetPositions.at(n2) == GridPoint{1, 1}));
    assert((colInsert.targetPositions.at(n3) == GridPoint{2, 2}));
    assert(editor.moveNodes("flow_1", std::array{n2}, {1, 0}, GridPlacementMode::InsertColumn, false));
    assert((node(editor, n2).position == GridPoint{1, 1}));
    assert((node(editor, n3).position == GridPoint{2, 2}));

    // 5. addNode with InsertRow / InsertColumn shifts existing nodes without breaking existing wires.
    const auto insertedRowNode = editor.addNode("flow_1", tool, {0, 2}, GridPlacementMode::InsertRow);
    assert((node(editor, insertedRowNode).position == GridPoint{0, 2}));
    assert((node(editor, n1).position == GridPoint{0, 3}));
    assert((node(editor, n3).position == GridPoint{2, 3}));
    assert((node(editor, n1).initParams.at(1).source == SourcePort{n0, 2}));

    const auto insertedColNode = editor.addNode("flow_1", tool, {2, 0}, GridPlacementMode::InsertColumn);
    assert((node(editor, insertedColNode).position == GridPoint{2, 0}));
    assert((node(editor, n3).position == GridPoint{3, 3}));

    // 6. Inspect detects multi-stage violation (Init + Inputs) when moving n1 to row of n0 without overlap.
    const auto aboveSource = editor.inspectMoveNodes("flow_1", std::array{n1}, {1, -3}, GridPlacementMode::Translate);
    assert(aboveSource.valid && aboveSource.brokenRelations.size() == 2);
    assert((aboveSource.brokenEdges == std::vector<DependencyEdge>{{n0, n1}}));
}

int main()
{
    // Every scenario reports its own failure: a later one must not vanish because an earlier one
    // threw outside the handler.
    try
    {
        receiverOutputFollowsItsSource();
        portProjectionRetainsIdentityAndRejectsInvalidReferences();
        cycleRejectionIsAtomic();
        inactiveDraftsOnlyDirty();
        copiesRemapInternalSourcesAndPreserveOriginals();
        movementAndDeletionAreAtomic();
        flowsAndBusyGuard();
        exhaustedCountersAndCoordinateOverflowRejectWithoutChanges();
        compatibilityAndRelationshipMenusUseEffectiveInputs();
        bindingEffectiveSourceDraftsAndOccupiedContract();
        stageBindingsAndImageUpstreamOnlyContract();
        moveInspectionInsertShiftAndAtomicDisconnectContract();
    }
    catch (const std::exception &error)
    {
        std::cerr << error.what() << std::endl;
        return 1;
    }
}
