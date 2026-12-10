#pragma once

#include "core/Export.h"
#include "core/Project.h"

#include <functional>
#include <span>
#include <string_view>
#include <utility>

namespace visionrt {
#define VRT_ENUM_FILE "core/GridPlacement.def"
#include <visionrt/contracts/EnumDeclarations.h>

using DependencyEdge = std::pair<NodeId, NodeId>;
// Only effective upstream bindings contribute edges. Invalid active references throw.
VISIONRT_CORE_API std::vector<DependencyEdge> dependencyEdges(const FlowDefinition &flow);
VISIONRT_CORE_API bool                        hasDependencyCycle(const FlowDefinition &flow);

struct InputPort
{
    NodeId    node  = 0;
    PortId    port  = 0;
    PortStage stage = PortStage::Inputs;
    bool      operator==(const InputPort &) const = default;
};

struct PortRelation
{
    SourcePort source;
    InputPort target;
    bool operator==(const PortRelation &) const = default;
};

enum class BindingError
{
    None = 0,
    Self,
    OtherFlow,
    SameOrUpperRow,
    MissingPort,
    TypeMismatch,
    Cycle,
};

struct BindingCheck
{
    BindingError reason = BindingError::None;
    std::string  message;
    explicit operator bool() const noexcept { return reason == BindingError::None; }
};

using PositionLookup = std::function<std::optional<GridPoint>(NodeId)>;

VISIONRT_CORE_API BindingCheck validateBinding(const FlowDefinition &flow, NodeId sourceNodeId, PortId sourcePort,
                            NodeId targetNodeId, PortId targetInputPort,
                            const PositionLookup &positions = {},
                            PortStage targetStage = PortStage::Inputs);

// A guard is a Bool control dependency with the same row/ownership rules as data
// edges. It never carries images, arrays or ROI values.

struct CandidateInput
{
    NodeId    node{};
    PortId    port      = 0;
    bool      connected = false;
    bool      occupied  = false;
    PortStage stage     = PortStage::Inputs;
};

VISIONRT_CORE_API const std::optional<SourcePort> &effectiveSource(const InputBinding &binding);
VISIONRT_CORE_API std::vector<CandidateInput> candidateInputsWithState(const FlowDefinition &flow, const SourcePort &source);

struct PortRelations
{
    std::vector<PortRelation> active;
    std::vector<std::string> errors;
};

struct MoveInspection
{
    bool                        valid      = false;
    bool                        hasOverlap = false;
    bool                        changed    = false;
    std::string                 error;
    std::map<NodeId, GridPoint> targetPositions;
    std::vector<PortRelation>   brokenRelations;
    std::vector<DependencyEdge> affectedEdges;
    std::vector<DependencyEdge> brokenEdges;
};

VISIONRT_CORE_API PortRelations portRelations(const FlowDefinition &flow);

// Immutable node configuration captured at copy time. It holds no snapshot,
// runtime instance, image output or source identity, so later source edits or
// deletion cannot change a paste.
struct CopiedSelection
{
    std::vector<NodeDefinition> nodes;
};

// One value a proposal writes. The stage says which side of the node is edited: an initialization
// parameter or a literal input, never an output or an upstream connection.
struct LiteralWrite
{
    PortStage stage = PortStage::Inputs;
    PortId    port  = 0;
    PortValue value;
};

// GUI-thread owned. Rejected commands throw ContractError without changing configuration.
// Successful bool commands return whether persistent configuration actually changed.
class VISIONRT_CORE_API ProjectEditor
{
public:
    explicit ProjectEditor(ProjectDefinition project = {});

    const ProjectDefinition &project() const noexcept
    {
        return project_;
    }

    bool busy() const noexcept
    {
        return busy_;
    }

    void setBusy(bool busy) noexcept
    {
        busy_ = busy;
    }

    void replaceProject(ProjectDefinition project);

    void markSaved() noexcept
    {
        project_.dirty = false;
    }

    bool        renameProject(std::string name);
    std::string addFlow(std::string name = {});
    bool        renameFlow(std::string_view flowId, std::string name);
    bool        setRunSelected(std::string_view flowId, bool selected);
    // Returns the adjacent surviving flow ID for the caller's view selection.
    std::string removeFlow(std::string_view flowId);
    std::string copyFlow(std::string_view flowId, std::string name = {});

    NodeId                   addNode(std::string_view flowId, const ToolDefinition &tool, GridPoint preferred,
                                     GridPlacementMode mode = GridPlacementMode::Translate);
    bool                     removeNodes(std::string_view flowId, std::span<const NodeId> nodes);
    MoveInspection           inspectMoveNodes(std::string_view flowId, std::span<const NodeId> nodes, GridPoint delta,
                                              GridPlacementMode mode = GridPlacementMode::Translate) const;
    bool                     canMoveNodes(std::string_view flowId, std::span<const NodeId> nodes, GridPoint delta) const noexcept;
    bool                     moveNodes(std::string_view flowId, std::span<const NodeId> nodes, GridPoint delta,
                                       GridPlacementMode mode = GridPlacementMode::Translate,
                                       bool disconnectBroken = false);
    CopiedSelection          copySelection(std::string_view flowId, std::span<const NodeId> nodes) const;
    std::map<NodeId, NodeId> pasteSelection(std::string_view targetFlow, const CopiedSelection &selection,
                                            GridPoint preferredOffset);
    bool                     setAlias(std::string_view flowId, NodeId node, std::string alias);

    bool bindFreeInput(std::string_view flowId, const SourcePort &source, const InputPort &target);
    bool setBinding(std::string_view flowId, NodeId node, PortId input, InputBinding binding,
                    PortStage stage = PortStage::Inputs);
    bool setMode(std::string_view flowId, NodeId node, PortId input, BindingMode mode,
                 PortStage stage = PortStage::Inputs);
    bool setSource(std::string_view flowId, NodeId node, PortId input, std::optional<SourcePort> source,
                   PortStage stage = PortStage::Inputs);
    bool unbind(std::string_view flowId, NodeId node, PortId input, PortStage stage = PortStage::Inputs);
    bool setLiteral(std::string_view flowId, NodeId node, PortId input, PortValue value,
                    PortStage stage = PortStage::Inputs);
    // One transaction for a proposal that touches several values (ROI plus recommended parameters,
    // or an initialization parameter and the input it initializes). Every target is validated before
    // anything is written, parameters currently fed from upstream are refused instead of being silently
    // disconnected, and the whole proposal raises exactly one node execution revision. The optional
    // preparation saves associated files after validation and before committing the configuration.
    bool setLiteralWrites(std::string_view flowId, NodeId node, std::span<const LiteralWrite> writes,
                          std::function<void()> prepare = {});
    // Raises the node's execution revision without touching its configuration. Used when an
    // external asset the node reads (trained data) changed and the tool must initialize again.
    bool reloadNode(std::string_view flowId, NodeId node);
    // One transaction: validate the candidate configuration, materialise its
    // contract, verify bindings, then commit exactly one revision.
    bool setExpressionConfig(std::string_view flowId, NodeId node, ExpressionConfig config,
                             const ToolDefinition &tool);
    // One transaction for switching a condition node between its formula and
    // upstream-Bool source. Inactive bindings stay stored for switching back.
    bool setConditionMode(std::string_view flowId, NodeId node, BindingMode mode, const ToolDefinition &tool);
    bool setSelectType(std::string_view flowId, NodeId node, TypeSpec type, const ToolDefinition &tool);

    std::size_t             referenceCount(std::string_view flowId, const SourcePort &source) const;
    std::vector<SourcePort> compatibleSources(std::string_view flowId, NodeId node, PortId input,
                                              PortStage stage = PortStage::Inputs) const;
    std::vector<InputPort>  compatibleInputs(std::string_view flowId, const SourcePort &source) const;

private:
    void                  commit(ProjectDefinition project);
    void                  requireIdle() const;
    FlowDefinition       &flow(std::string_view id);
    const FlowDefinition &flow(std::string_view id) const;
    ProjectDefinition     project_;
    bool                  busy_ = false;
};

} // namespace visionrt
