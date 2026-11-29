#include "core/Error.h"
#include "core/InputNormalizer.h"
#include "core/NodeContracts.h"
#include "RuntimeInternal.h"

#include <core/ToolValueValidation.h>

#include <algorithm>
#include <chrono>
#include <set>
#include <stdexcept>

namespace visionrt::runtime_detail {
namespace {
using Clock = std::chrono::steady_clock;

double milliseconds(Clock::duration duration)
{
    return std::chrono::duration<double, std::milli>(duration).count();
}

bool sameParameters(const Values &a, const Values &b)
{
    if (a.size() != b.size())
        return false;
    auto right = b.begin();
    for (const auto &[key, value] : a)
    {
        if (key != right->first || !equalValues(value, right->second))
            return false;
        ++right;
    }
    return true;
}

const char *exceptionSummary(NodePhase phase)
{
    switch (phase)
    {
    case NodePhase::Create:
        return "工具实例创建异常";
    case NodePhase::Prepare:
        return "准备输入异常";
    case NodePhase::Initialize:
        return "工具初始化异常";
    case NodePhase::Execute:
        return "工具执行异常";
    case NodePhase::Convert:
        return "输出校验异常";
    case NodePhase::Release:
        return "工具释放异常";
    }
    std::terminate();
}

DiagnosticOrigin lifecycleOrigin(const IToolInstance &instance, ToolKind kind)
{
    if (const auto *adapter = dynamic_cast<const ILifecycleDiagnostics *>(&instance))
        return adapter->lifecycleOrigin();
    return kind == ToolKind::Host ? DiagnosticOrigin::System : DiagnosticOrigin::Tool;
}

std::unique_ptr<IToolInstance> createInstance(const NodeDefinition &node, const ToolRegistry &registry,
                                              const std::shared_ptr<IResultReader> &reader, ToolStatus &status)
{
    try
    {
        const auto *definition = registry.find(node.toolId);
        if (!definition)
            throw RegistryError(ToolAvailability::DefinitionMissing,
                                makeStatus(ErrorCode::ToolMissing, "工具定义缺失：" + node.toolId));
        return registry.create(nodeContract(node, *definition), HostToolContext{reader});
    }
    catch (const RegistryError &error)
    {
        status = error.status;
    }
    catch (const ContractError &error)
    {
        status = {hostCode(ErrorCode::InvalidArgument), error.what()};
    }
    catch (const std::exception &error)
    {
        status = {hostCode(ErrorCode::Internal), exceptionSummary(NodePhase::Create), error.what()};
    }
    catch (...)
    {
        status = {hostCode(ErrorCode::Internal), "工具实例创建发生未知异常"};
    }
    return {};
}
} // namespace

InstanceConfiguration::InstanceConfiguration(const NodeDefinition &node, const ToolRegistry &registry, const std::filesystem::path &base)
    : toolId(node.toolId)
    , availability(registry.availability(node.toolId).state)
    , resourceRoot(base)
    , initializationRevision(node.initializationRevision)
    , outputs(node.signatures.outputs)
{
    if (const auto *definition = registry.find(toolId))
    {
        version    = definition->version;
        kind       = definition->kind;
        parameters = nodeParameters(node, *definition);
        modelPath  = nodeModelPath(node, *definition, base);
        for (const auto &[port, binding] : node.initParams)
            initBindings.emplace(port, BindingSignature{binding.mode, binding.source});
        if (!definition->trainParams.empty())
        {
            if (const auto found = node.trainParams.find(kModelPathPort); found != node.trainParams.end())
                trainBindings.emplace(kModelPathPort, BindingSignature{found->second.mode, found->second.source});
        }
    }
}

bool InstanceConfiguration::operator==(const InstanceConfiguration &other) const
{
    return toolId == other.toolId && version == other.version && kind == other.kind
        && availability == other.availability && resourceRoot == other.resourceRoot && outputs == other.outputs
        && initBindings == other.initBindings && trainBindings == other.trainBindings
        && modelPath == other.modelPath && initializationRevision == other.initializationRevision
        && sameParameters(parameters, other.parameters);
}

void NodeRuntime::configure(const NodeDefinition &node, const ToolRegistry &registry, InstanceConfiguration next,
                            bool retry)
{
    if (configuration && *configuration == next && (instance || !retry))
        return;
    release();
    configuration     = std::move(next);
    // Python declarations import and construct on the first execution; configuring a node must not load code.
    deferredCreate    = configuration->kind == ToolKind::PythonFunction
                   || configuration->kind == ToolKind::PythonClass;
    preparation.store({}, std::memory_order_release);
    if (deferredCreate || configuration->availability != ToolAvailability::Available)
        return;
    ToolStatus status;
    instance = createInstance(node, registry, reader, status);
    if (!status)
    {
        preparation.store(std::make_shared<const NodeDiagnostic>(
                              NodeDiagnostic{id, node.toolId, NodePhase::Create, std::move(status)}),
                          std::memory_order_release);
        report(*preparation.load());
    }
}

std::shared_ptr<const NodeDiagnostic> NodeRuntime::release() noexcept
{
    initialized = false;
    initializedParams.clear();
    initializedModelPath.clear();
    if (!instance)
        return {};
    ToolStatus status;
    auto origin = DiagnosticOrigin::System;
    try
    {
        status = instance->release();
        origin = lifecycleOrigin(*instance, configuration->kind);
    }
    catch (const std::exception &error)
    {
        status = {hostCode(ErrorCode::Internal), exceptionSummary(NodePhase::Release), error.what()};
    }
    catch (...)
    {
        status = {hostCode(ErrorCode::Internal), "工具释放发生未知异常"};
    }
    instance.reset();
    if (!status)
    {
        // The tool's own release verdict is kept as reported; the host only forwards it.
        auto diagnostic = std::make_shared<const NodeDiagnostic>(
            NodeDiagnostic{id, configuration->toolId, NodePhase::Release, std::move(status), origin});
        lifecycle.store(diagnostic, std::memory_order_release);
        report(*diagnostic);
        return diagnostic;
    }
    return {};
}

void NodeRuntime::reset() noexcept
{
    lifecycle.store({}, std::memory_order_release);
    release();
    configuration.reset();
    deferredCreate = false;
    preparation.store({}, std::memory_order_release);
    slot.publish({});
    active.store(false, std::memory_order_release);
}

void NodeRuntime::run(const std::shared_ptr<const RoundContext> &context)
{
    // A stop that landed before this task started must not enter execute or
    // publish a fabricated result for a node the user never observed running.
    if (context->stop && context->stop->stop_requested())
        return;

    struct ScopeTimer
    {
        Clock::time_point start = Clock::now();
        double           &target;
        bool             *measured = nullptr;
        bool              active   = true;

        explicit ScopeTimer(double &destination, bool *measuredFlag = nullptr)
            : target(destination)
            , measured(measuredFlag)
        {
            target = 0.0;
            if (measured)
                *measured = true;
        }

        ~ScopeTimer()
        {
            if (active)
                target = milliseconds(Clock::now() - start);
        }

        void stop()
        {
            if (active)
            {
                target = milliseconds(Clock::now() - start);
                active = false;
            }
        }
    };

    // One contiguous window per node execution: it starts when input preparation starts and ends
    // when the last measured stage ends. Framework work outside it (snapshot assembly, publishing)
    // belongs to the scheduler and shows up in the flow and session numbers instead, so the node
    // card, the hover card and the flow timing cannot disagree about the same node.
    Clock::time_point windowStart;
    Clock::time_point windowEnd;
    // Only a completed last stage closes the window; an exception closes it where it escaped, so the
    // stages that did run are never dropped and the cleanup after a failure is never counted.
    bool              windowClosed = false;
    auto              snapshot     = std::make_shared<NodeSnapshot>();
    snapshot->node              = id;
    snapshot->generation        = context->generation;
    snapshot->session           = context->session;
    snapshot->round             = context->round;
    snapshot->publication       = ++publication;
    const auto &frozen          = *context->frozen;
    const auto &config          = *frozen.nodes.at(id);
    const auto *definition      = &frozen.contracts.at(id);
    snapshot->toolId            = definition->nameEn;
    snapshot->outputTypes       = resolvedOutputTypes(*definition);
    snapshot->executionRevision = config.executionRevision;
    const auto availability     = frozen.registry.availability(config.toolId);
    if (availability.state != ToolAvailability::Available)
    {
        snapshot->disposition = NodeDisposition::Failed;
        snapshot->phase       = NodePhase::Create;
        snapshot->status      = availability.status;
        for (const auto &port : definition->outputs)
            if (!isReservedPort(PortStage::Outputs, port.id))
                snapshot->outputs.emplace(port.id, Missing{});
        snapshot->outputs.insert_or_assign(kStatusCodePort, snapshot->status.code);
        snapshot->outputs.insert_or_assign(kStatusMessagePort, snapshot->status.message);
        report({id, config.toolId, NodePhase::Create, snapshot->status, DiagnosticOrigin::System});
        slot.publish(std::move(snapshot));
        return;
    }
    // Python tools report their own inner stages; copying them in one place keeps a stage from being
    // counted twice or inherited from a previous round.
    const auto applyPythonMetrics = [&]
    {
        auto *python = dynamic_cast<IPythonExecutionMetrics *>(instance.get());
        if (!python)
            return;
        const auto metrics                      = python->pythonMetrics();
        snapshot->timing.pythonBridge           = metrics.pythonBridge;
        snapshot->timing.pythonInputMeasured    = metrics.pythonInputMeasured;
        snapshot->timing.pythonCallMeasured     = metrics.pythonCallMeasured;
        snapshot->timing.pythonOutputMeasured   = metrics.pythonOutputMeasured;
        snapshot->timing.waitGilMs              = metrics.waitGilMs;
        snapshot->timing.pythonInputMs          = metrics.pythonInputMs;
        snapshot->timing.pythonCallMs           = metrics.pythonCallMs;
        snapshot->timing.pythonOutputMs         = metrics.pythonOutputMs;
    };

    ToolResult      result;
    NodeDisposition disposition  = NodeDisposition::Running;
    auto            phase            = NodePhase::Prepare;
    // The framework's own verdict for this node. It is never derived from a tool's business status:
    // a tool that ran and answered is a success even when it reports a non-zero code.
    ToolStatus      frameworkStatus;
    ToolStatus      businessStatus;
    bool            frameworkFailure = false;
    bool            diagnosticPublished = false;
    bool            enteredExecute   = false;

    // Execution activity spans instance creation, initialization and execution.
    // Publish the snapshot before closing the window.
    struct ExecutionWindow
    {
        std::atomic<bool>                &active;
        std::shared_ptr<ActivityMailbox>  mailbox;
        NodeActivityEvent                 event;
        bool                              posted = false;

        void enter()
        {
            active.store(true, std::memory_order_release);
            if (!mailbox)
                return;
            event.kind = ActivityKind::EnteredExecution;
            mailbox->post(event);
            posted = true;
        }

        ~ExecutionWindow()
        {
            if (posted)
            {
                event.kind = ActivityKind::LeftExecution;
                mailbox->post(event);
            }
            active.store(false, std::memory_order_release);
        }
    } executionWindow{
        active, context->activity,
        NodeActivityEvent{context->generation, context->session, context->round, 0, id,
                          ActivityKind::EnteredExecution}};

    try
    {
        auto resolveStageBindings
            = [&](PortStage stage, const std::vector<PortDefinition> &ports, const BindingMap &bindings,
                  std::set<PortId> &upstreamPorts) -> Values
        {
            Values resolved;
            for (const auto &port : ports)
            {
                // Every node owns its default: a shared array default would let one node's edit
                // change another node's value.
                PortValue  value   = portDefault(port);
                const auto binding = bindings.find(port.id);
                if (binding != bindings.end())
                {
                    const auto &entry = binding->second;
                    if (entry.mode == BindingMode::Literal)
                        value = entry.literal;
                    else if (!entry.source)
                    {
                        if (stage == PortStage::Inputs && port.id == kUpstreamStatusPort)
                        {
                            value = portDefault(port);
                        }
                        else
                        {
                            value = Missing{};
                            upstreamPorts.insert(port.id);
                        }
                    }
                    else
                    {
                        upstreamPorts.insert(port.id);
                        const auto upstream = frozen.runtimes.at(entry.source->node)->slot.latest();
                        snapshot->inputUses.push_back({port.id, entry.source->node, entry.source->port,
                                                       upstream ? upstream->publication : 0, stage});
                        if (frozen.mode != RunMode::Node
                            && (!upstream || upstream->generation != context->generation
                                || upstream->session != context->session || upstream->round != context->round))
                        {
                            throw ContractError("上游结果不属于本次执行轮次");
                        }
                        if (!upstream || upstream->generation != context->generation)
                        {
                            value = Missing{};
                        }
                        else
                        {
                            const auto found      = upstream->outputs.find(entry.source->port);
                            const auto outputType = upstream->outputTypes.find(entry.source->port);
                            if (found == upstream->outputs.end() || outputType == upstream->outputTypes.end())
                            {
                                if (frozen.mode == RunMode::Node || !frozen.registry.find(upstream->toolId))
                                    value = Missing{};
                                else
                                    throw ContractError("上游输出端口不存在");
                            }
                            else if (frozen.mode == RunMode::Node && !compatible(outputType->second, port.type))
                            {
                                value = Missing{};
                            }
                            else
                            {
                                // A failed tool may still publish valid diagnostics or partial results;
                                // dropping them would hide data the tool actually produced.
                                value = found->second;
                            }
                        }
                    }
                }
                resolved.emplace(port.id, std::move(value));
            }
            return resolved;
        };

        Values           inputs;
        std::set<PortId> upstreamInputs;
        Values           initValues;
        std::set<PortId> upstreamInit;
        Values           trainValues;
        std::set<PortId> upstreamTrain;
        {
            windowStart = Clock::now();
            ScopeTimer prepareTimer(snapshot->timing.prepareMs, &snapshot->timing.prepareMeasured);
            inputs = resolveStageBindings(PortStage::Inputs, definition->inputs, config.inputs, upstreamInputs);
            inputs = normalizeInputs(definition->inputs, std::move(inputs), nullptr, &upstreamInputs);
            if (definition->derivesPorts())
                initValues = configuration->parameters;
            else
                initValues = resolveStageBindings(PortStage::Init, definition->initParams, config.initParams,
                                                  upstreamInit);
            if (!definition->trainParams.empty())
                trainValues = resolveStageBindings(PortStage::Train, definition->trainParams, config.trainParams,
                                                   upstreamTrain);
            prepareTimer.stop();
            windowEnd = Clock::now();
        }

        // The UI's running state starts here: input preparation passed and the node
        // is about to create/initialize/execute the tool. The RAII scope ends it on every exit path.
        executionWindow.enter();
        double deferredCreateMs = 0.0;
        if (!instance && deferredCreate)
        {
            snapshot->timing.initMeasured = true;
            const auto createStart = Clock::now();
            ToolStatus status;
            instance = createInstance(config, frozen.registry, reader, status);
            deferredCreateMs = milliseconds(Clock::now() - createStart);
            if (!status)
            {
                preparation.store(std::make_shared<const NodeDiagnostic>(
                                      NodeDiagnostic{id, config.toolId, NodePhase::Create, std::move(status)}),
                                  std::memory_order_release);
                report(*preparation.load());
            }
            else
                preparation.store({}, std::memory_order_release);
        }
        phase = NodePhase::Initialize;
        reader->bind(context);
        if (instance)
        {
            const auto normalizedParams  = normalizeInputs(definition->initParams, initValues, nullptr, &upstreamInit);
            const auto resolvedModelPath = resolveModelPath(trainValues, *definition, configuration->resourceRoot);
            const bool needsInitialize   = !initialized || !sameParameters(initializedParams, normalizedParams)
                                        || initializedModelPath != resolvedModelPath;
            if (needsInitialize)
            {
                if (initialized)
                {
                    release();
                    ToolStatus createStatus;
                    instance = createInstance(config, frozen.registry, reader, createStatus);
                    if (!createStatus)
                    {
                        preparation.store(std::make_shared<const NodeDiagnostic>(
                                              NodeDiagnostic{id, config.toolId, NodePhase::Create,
                                                             std::move(createStatus)}),
                                          std::memory_order_release);
                        report(*preparation.load());
                    }
                    else
                        preparation.store({}, std::memory_order_release);
                }
                if (instance)
                {
                    ToolStatus status;
                    auto       origin = DiagnosticOrigin::System;
                    {
                        ScopeTimer initTimer(snapshot->timing.initMs, &snapshot->timing.initMeasured);
                        try
                        {
                            status = instance->initialize(ToolConfiguration{normalizedParams, resolvedModelPath});
                            origin = lifecycleOrigin(*instance, configuration->kind);
                        }
                        catch (const RegistryError &error)
                        {
                            status = error.status;
                        }
                        catch (const ContractError &error)
                        {
                            status = {hostCode(ErrorCode::InvalidArgument), error.what()};
                        }
                        catch (const std::exception &error)
                        {
                            status = {hostCode(ErrorCode::Internal), exceptionSummary(NodePhase::Initialize),
                                      error.what()};
                        }
                        catch (...)
                        {
                            status = {hostCode(ErrorCode::Internal), "未知的初始化异常"};
                        }
                        initTimer.stop();
                        windowEnd = Clock::now();
                    }
                    if (!status)
                    {
                        release();
                        preparation.store(std::make_shared<const NodeDiagnostic>(
                                              NodeDiagnostic{id, config.toolId, NodePhase::Initialize,
                                                             std::move(status), origin}),
                                          std::memory_order_release);
                        report(*preparation.load());
                    }
                    else
                    {
                        initialized          = true;
                        initializedParams    = normalizedParams;
                        initializedModelPath = resolvedModelPath;
                    }
                }
            }
        }
        snapshot->timing.initMs += deferredCreateMs;
        phase = NodePhase::Execute;
        if (instance)
        {
            enteredExecute = true;
            snapshot->timing.toolCallMeasured = true;
            {
                ScopeTimer execTimer(snapshot->timing.adapterExecuteMs);
                result = instance->execute(inputs);
                execTimer.stop();
                windowEnd = Clock::now();
            }
            applyPythonMetrics();
        }
        else
        {
            // No instance ever existed, so there is no tool answer to show. The gate that stopped
            // the node owns its terminal state instead.
            const auto diagnostic = preparation.load(std::memory_order_acquire);
            frameworkStatus       = diagnostic->status;
            diagnosticPublished   = true;
            phase                 = diagnostic->phase;
            frameworkFailure      = true;
        }
        {
            const auto invocationPhase = phase;
            phase                      = NodePhase::Convert;
            ScopeTimer convertTimer(snapshot->timing.validateMs, &snapshot->timing.validateMeasured);
            if (!frameworkFailure)
            {
                // The tool owns its declared business ports and its status. A non-zero business
                // code is legal data and never turns into a framework failure.
                businessStatus = validateToolExecution(definition->outputs, result.outputs, result.detail);
                for (const auto &output : definition->outputs)
                {
                    if (!output.sameGeometryAs)
                        continue;
                    for (const auto &input : definition->inputs)
                    {
                        if (isGeometryType(input.type.type) && input.image && *input.image == *output.sameGeometryAs)
                            snapshot->geometryInputs.emplace(input.id, inputs.at(input.id));
                    }
                }
            }
            convertTimer.stop();
            windowEnd    = Clock::now();
            windowClosed = true;
            phase = invocationPhase;
        }
    }
    catch (const RegistryError &error)
    {
        frameworkStatus  = error.status;
        frameworkFailure = true;
    }
    catch (const ContractError &error)
    {
        // A contract broken while the tool runs or its answer is published is bad data, not a bad
        // call: the caller passed nothing invalid, the tool answered outside its declaration. A
        // contract broken while the inputs are assembled is the caller's argument.
        const bool dataPhase = phase == NodePhase::Execute || phase == NodePhase::Convert;
        const auto code      = dataPhase ? ErrorCode::DataInvalid : ErrorCode::InvalidArgument;
        frameworkStatus  = {hostCode(code), error.what()};
        frameworkFailure = true;
    }
    catch (const std::exception &error)
    {
        frameworkStatus  = {hostCode(ErrorCode::Internal), exceptionSummary(phase), error.what()};
        frameworkFailure = true;
    }
    catch (...)
    {
        frameworkStatus  = {hostCode(ErrorCode::Internal), exceptionSummary(phase), "未知异常"};
        frameworkFailure = true;
    }
    if (enteredExecute && instance)
        applyPythonMetrics();
    if (frameworkFailure)
    {
        // A failed node publishes its status while business outputs remain unavailable.
        result.outputs.clear();
        snapshot->geometryInputs.clear();
        snapshot->status = std::move(frameworkStatus);
        for (const auto &port : definition->outputs)
            if (!isReservedPort(PortStage::Outputs, port.id))
                result.outputs.emplace(port.id, Missing{});
    }
    else
    {
        // Only a tool that actually returned a result owns the two status ports. They are the
        // existing output ports the UI already shows, filled from the one status the tool reported.
        snapshot->status              = std::move(businessStatus);
        snapshot->toolResultPublished = true;
    }
    if (disposition == NodeDisposition::Running)
    {
        if (frameworkFailure)
            disposition = NodeDisposition::Failed;
        else if (context->stop && context->stop->stop_requested() && snapshot->status.code == kCancelledStatus)
            // Cancellation needs the scheduler fact; a tool's negative code alone never means the
            // user cancelled. The host receiver reports kCancelledStatus only after observing that
            // same stop, so both signals together identify a genuinely cancelled invocation.
            disposition = NodeDisposition::Canceled;
        else
            disposition = NodeDisposition::Succeeded;
    }
    snapshot->disposition = disposition;
    snapshot->phase   = phase;
    if (snapshot->status.code == 0 && snapshot->status.message.empty())
        snapshot->status.message = "运行成功";
    result.outputs.insert_or_assign(kStatusCodePort, snapshot->status.code);
    result.outputs.insert_or_assign(kStatusMessagePort, snapshot->status.message);
    snapshot->outputs = std::move(result.outputs);
    if (windowStart != Clock::time_point{})
    {
        if (!windowClosed)
            windowEnd = Clock::now();
        snapshot->timing.totalMs = milliseconds(windowEnd - windowStart);
        snapshot->startedNs = std::chrono::duration_cast<std::chrono::nanoseconds>(windowStart.time_since_epoch()).count();
        snapshot->endedNs   = std::chrono::duration_cast<std::chrono::nanoseconds>(windowEnd.time_since_epoch()).count();
    }
    if (!snapshot->status && disposition != NodeDisposition::Canceled
        && !diagnosticPublished)
        report({id, config.toolId, phase, snapshot->status,
                snapshot->toolResultPublished && definition->kind != ToolKind::Host
                    ? DiagnosticOrigin::Tool : DiagnosticOrigin::System});
    slot.publish(std::move(snapshot));
}
} // namespace visionrt::runtime_detail
