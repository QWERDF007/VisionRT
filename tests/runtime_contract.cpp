#include "core/NodeContracts.h"
#include "tools/ReceiveTool.h"

#include <visionrt/contracts/Parameters.h>
#include "runtime/Receiver.h"
#include "ToolResultAssertions.h"
#include "runtime/RuntimeEngine.h"
#include "core/ProjectEditor.h"
#include "core/ProjectStorage.h"
#include "core/ToolPackage.h"

#include <atomic>
#include <cassert>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <functional>
#include <iostream>
#include <mutex>
#include <thread>
#include <QTemporaryDir>

using namespace visionrt;
using namespace std::chrono_literals;

namespace {
class Function final : public IToolInstance
{
public:
    std::function<ToolResult(const Values &)> run;
    std::function<ToolStatus()>               init = []
    {
        return ToolStatus{};
    };
    std::function<ToolStatus()> close = []
    {
        return ToolStatus{};
    };

    ToolStatus initialize(const ToolConfiguration &configuration) override
    {
        return init();
    }

    ToolResult execute(const Values &inputs) override
    {
        return run(inputs);
    }

    ToolStatus release() override
    {
        return close();
    }
};

// 端口编号按声明顺序分配：输入从 1 起，唯一的业务输出固定 2。场景里仍写标签，只是为了让
// 断言读得出来，协议上流动的自始至终是编号。
PortId inputPort(std::string_view label)
{
    if (label == "a")
        return 1;
    if (label == "a_again")
        return 2;
    if (label == "b")
        return 3;
    if (label == "code")
        return 1;
    if (label == "message")
        return 2;
    return 1;   // 单输入工具：input / in
}

ToolDefinition definition(std::string id, std::vector<std::string> inputs = {})
{
    ToolDefinition d;
    d.nameEn           = id;

    d.nameZh  = id;
    d.version      = "1";
    d.kind         = ToolKind::Cpp;
    PortId next = 1;
    for (auto &input : inputs) d.inputs.push_back({next++, input, {Type::Int}});
    d.outputs.push_back({2, "Value", {Type::Int}});
    return d;
}

void install(
    ToolRegistry &registry, const ToolDefinition &d, std::function<ToolResult(const Values &)> run,
    std::function<ToolStatus()> init  = [] { return ToolStatus{}; },
    std::function<ToolStatus()> close = [] { return ToolStatus{}; })
{
    registry.registerCpp(d,
                         [=]()
                         {
                             auto instance   = std::make_unique<Function>();
                             instance->run   = run;
                             instance->init  = init;
                             instance->close = close;
                             return instance;
                         });
    registry.addDefinition(d);
}

NodeDefinition node(NodeId id, const ToolDefinition &d)
{
    NodeDefinition n;
    n.id               = id;
    n.position         = {0, static_cast<int>(id)};
    n.toolId           = d.nameEn;
    n.toolNameSnapshot = d.nameZh;
    for (auto &port : d.inputs)
    {
        n.signatures.inputs.emplace(port.id, port.type);
        n.inputs[port.id] = {};
    }
    for (auto &port : d.outputs) n.signatures.outputs.emplace(port.id, port.type);
    n.signatures.outputs.emplace(kStatusCodePort, TypeSpec{Type::Int});
    n.signatures.outputs.emplace(kStatusMessagePort, TypeSpec{Type::String});
    return n;
}

void bind(NodeDefinition &n, PortId input, NodeId source)
{
    n.inputs[input] = {
        BindingMode::Upstream, Missing{},
         SourcePort{source, 2}
    };
}

InputBinding literalBinding(PortValue value)
{
    return {BindingMode::Literal, std::move(value), std::nullopt};
}

RuntimeUpdate finish(RuntimeEngine &engine)
{
    const auto deadline = std::chrono::steady_clock::now() + 10s;
    while (std::chrono::steady_clock::now() < deadline)
    {
        auto update = engine.pollLatest();
        if (update.completion)
        {
            assert(update.state != RuntimeState::Idle);
            assert(!engine.acknowledgeCompletion({update.generation + 1, update.completion->token}));
            assert(engine.acknowledgeCompletion(*update.completion));
            return update;
        }
        std::this_thread::sleep_for(1ms);
    }
    throw std::runtime_error("runtime completion deadline exceeded");
}

ResultSlot::Snapshot snapshot(const RuntimeUpdate &update, NodeId id)
{
    for (auto &item : update.nodes)
        if (item.node == id)
            return item.snapshot;
    throw std::runtime_error("node update absent");
}

void branchesOverlapAndJoin()
{
    RuntimeEngine           engine(2);
    ToolRegistry            registry;
    std::mutex              mutex;
    std::condition_variable arrived;
    int                     active = 0;
    std::atomic<int>        visits = 0;
    auto                    branch = definition("test.branch");
    install(registry, branch,
            [&](const Values &)
            {
                std::unique_lock lock(mutex);
                ++active;
                ++visits;
                arrived.notify_all();
                if (!arrived.wait_for(lock, 2s, [&] { return active == 2; }))
                    return toolResult({{2, Missing{}}}, {1, "branches did not overlap"});
                return toolResult({{2, std::int32_t{7}}}, {});
            });
    auto join = definition("test.join", {"a", "a_again", "b"});
    install(registry, join,
            [](const Values &in)
            {
                return toolResult({{2, std::get<std::int32_t>(in.at(inputPort("a"))) + std::get<std::int32_t>(in.at(inputPort("a_again")))
                                   + std::get<std::int32_t>(in.at(inputPort("b")))}}, {});
            });
    auto a = node(1, branch), b = node(2, branch), c = node(3, join);
    bind(c, inputPort("a"), 1);
    bind(c, inputPort("a_again"), 1);
    bind(c, inputPort("b"), 2);
    ProjectDefinition project;
    project.flows.front().nodes = {a, b, c};
    assert(engine.start(project, registry, RunMode::Once));
    auto result = finish(engine);
    assert(visits == 2);
    assert(snapshot(result, 3)->status.code == 0);
    assert(std::get<std::int32_t>(snapshot(result, 3)->outputs.at(2)) == 21);
    assert(snapshot(result, 1)->round == snapshot(result, 3)->round);
    assert(result.flows.size() == 1 && result.flows.front().milliseconds > 0);
    // 单流程时“全流程”就是该流程的执行区间；每个节点的总计都落在它内部。
    assert(result.roundMilliseconds.has_value());
    assert(std::abs(*result.roundMilliseconds - result.flows.front().milliseconds) < 1e-3);
    for (auto id : {1, 2, 3})
        assert(snapshot(result, id)->timing.totalMs <= result.flows.front().milliseconds + 1e-3);
}

void failureReplacesOldValueAndManualUsesCache()
{
    RuntimeEngine engine(2);
    ToolRegistry  registry;
    int           calls  = 0;
    auto          source = definition("test.source");
    install(registry, source,
            [&](const Values &)
            {
                if (++calls == 1)
                    return toolResult({{2, std::int32_t{42}}}, {});
                return toolResult({}, {});
            });
    auto consumer = definition("test.consumer", {"input"});
    install(registry, consumer,
            [](const Values &in)
            {
                return toolResult({{2, isMissing(in.at(inputPort("input"))) ? std::int32_t{-99}
                                                                       : std::get<std::int32_t>(in.at(inputPort("input")))}}, {});
            });
    auto a = node(1, source), b = node(2, consumer);
    bind(b, inputPort("input"), 1);
    ProjectDefinition project;
    project.flows.front().nodes = {a, b};
    assert(engine.start(project, registry, RunMode::Once));
    auto first = finish(engine);
    assert(std::get<std::int32_t>(snapshot(first, 2)->outputs.at(2)) == 42);
    assert(engine.start(project, registry, RunMode::Node, 2));
    auto manual = finish(engine);
    assert(calls == 1);
    assert(std::get<std::int32_t>(snapshot(manual, 2)->outputs.at(2)) == 42);
    assert(snapshot(manual, 2)->session != snapshot(first, 2)->session);
    assert(engine.start(project, registry, RunMode::Once));
    auto defaults = finish(engine);
    // The tool omitted its business port: that is a contract failure, not a declaration default.
    // The consumer still runs and sees the missing upstream value as Missing.
    assert(snapshot(defaults, 1)->status.code != 0 && !snapshot(defaults, 1)->toolResultPublished);
    assert(isMissing(snapshot(defaults, 1)->outputs.at(2)));
    assert(std::get<std::int32_t>(snapshot(defaults, 2)->outputs.at(2)) == -99);
    assert(snapshot(defaults, 2)->disposition == NodeDisposition::Succeeded);
    assert(snapshot(defaults, 1)->round == snapshot(defaults, 2)->round);
    assert(snapshot(defaults, 1)->session == snapshot(defaults, 2)->session);
}

void initializationSuppressionRetryAndReset()
{
    RuntimeEngine engine(2);
    ToolRegistry  registry;
    int           initializations = 0, releases = 0, executions = 0, rounds = 0;
    bool          fail     = true;
    auto          resource = definition("test.resource");
    resource.initParams.push_back({1, "Resource", {Type::Int}, std::int32_t{1}});
    install(
        registry, resource,
        [&](const Values &)
        {
            ++executions;
            return toolResult({{2, std::int32_t{8}}}, {});
        },
        [&]
        {
            ++initializations;
            return fail ? ToolStatus{7, "resource initialization failed"} : ToolStatus{};
        },
        [&]
        {
            ++releases;
            return ToolStatus{9, "release diagnostic"};
        });
    auto observer = definition("test.observer", {"input"});
    observer.inputs[0].defaultValue = std::int32_t{0};
    install(registry, observer,
            [&](const Values &)
            {
                if (++rounds == 3)
                    engine.requestStop();
                return toolResult({{2, std::int32_t{rounds}}}, {});
            });
    auto a = node(1, resource), b = node(2, observer);
    bind(b, inputPort("input"), 1);
    ProjectDefinition project;
    project.dirty               = true;
    project.flows.front().nodes = {a, b};
    assert(engine.start(project, registry, RunMode::Loop));
    auto suppressed = finish(engine);
    assert(initializations == 1 && releases == 1 && executions == 0 && rounds == 3);
    assert(snapshot(suppressed, 1)->status.code == 7);
    assert(snapshot(suppressed, 1)->timing.initMs == 0);
    fail = false;
    assert(engine.start(project, registry, RunMode::Once));
    finish(engine);
    assert(initializations == 2 && executions == 1);
    assert(engine.start(project, registry, RunMode::Once));
    auto reused = finish(engine);
    assert(initializations == 2 && executions == 2);
    project.flows.front().nodes.front().initParams[1].literal = std::int32_t{2};
    assert(engine.start(project, registry, RunMode::Once));
    auto changed = finish(engine);
    assert(initializations == 3 && executions == 3 && releases == 2);
    // The tool's own release verdict is forwarded as reported instead of being replaced.
    assert(changed.nodes.front().lifecycleDiagnostic->status.code == 9);
    assert(changed.nodes.front().lifecycleDiagnostic->phase == NodePhase::Release);
    const auto generation = changed.generation;
    assert(engine.requestReset());
    auto reset = finish(engine);
    assert(reset.generation == generation + 1 && !snapshot(reset, 1));
    assert(reset.nodes.front().lifecycleDiagnostic->status.code == 9);
    assert(project.dirty && std::get<std::int32_t>(project.flows.front().nodes.front().initParams.at(1).literal) == 2);
    assert(releases == 3);
}

void stopDrainsCommittedFlowsAndFreezesConfiguration()
{
    RuntimeEngine           engine(2);
    ToolRegistry            registry;
    std::mutex              mutex;
    std::condition_variable gate;
    bool                    entered = false, proceed = false;
    std::atomic<int>        fastCalls{0}, slowCalls{0}, wakeups{0};
    engine.setCompletionCallback([&](RuntimeCompletion) { ++wakeups; });
    auto fast = definition("test.fast", {"input"});
    install(registry, fast,
            [&](const Values &in)
            {
                ++fastCalls;
                gate.notify_all();
                return toolResult({{2, in.at(inputPort("input"))}}, {});
            });
    auto slow = definition("test.slow");
    install(registry, slow,
            [&](const Values &)
            {
                ++slowCalls;
                std::unique_lock lock(mutex);
                entered = true;
                gate.notify_all();
                if (!gate.wait_for(lock, 2s, [&] { return proceed; }))
                    return toolResult({{2, Missing{}}}, {1, "test gate timeout"});
                return toolResult({{2, std::int32_t{1}}}, {});
            });
    auto a = node(1, fast), b = node(2, slow);
    a.inputs[inputPort("input")].literal = std::int32_t{17};
    ProjectDefinition project;
    project.flows = {
        {"fast", "fast", true, {a}},
        {"slow", "slow", true, {b}}
    };
    assert(engine.start(project, registry, RunMode::Loop));
    {
        std::unique_lock lock(mutex);
        assert(gate.wait_for(lock, 2s, [&] { return entered && fastCalls == 1; }));
    }
    project.flows.front().nodes.front().inputs[inputPort("input")].literal = std::int32_t{99};
    engine.requestStop();
    assert(!engine.start(project, registry, RunMode::Once));
    {
        std::lock_guard lock(mutex);
        proceed = true;
    }
    gate.notify_all();
    auto completed = finish(engine);
    assert(completed.round == 1 && fastCalls == 1 && slowCalls == 1);
    assert(std::get<std::int32_t>(snapshot(completed, 1)->outputs.at(2)) == 17);
    assert(completed.flows.size() == 2);
    const auto deadline = std::chrono::steady_clock::now() + 1s;
    while (wakeups == 0 && std::chrono::steady_clock::now() < deadline) std::this_thread::yield();
    assert(wakeups == 1);
}

void receiverPrecheckRejectsUnscheduledSources(const std::filesystem::path &toolsRoot)
{
    ToolRegistry registry;
    registry.registerPackage(readToolsPackage(toolsRoot));
    registry.loadNativeImplementations();
    registerReceiveTools(registry);
    std::atomic<int> sourceCalls{0};
    auto             source = definition("test.sender");
    install(registry, source,
            [&](const Values &)
            {
                ++sourceCalls;
                return toolResult({{2, std::int32_t{25}}}, {});
            });
    auto        sender  = node(1, source);
    const auto *receive = registry.find("ReceiveFlowResult");
    assert(receive);
    auto typed = *receive;
    for (auto &port : typed.outputs)
        if (port.typeFrom)
        {
            port.type = {Type::Int};
            port.typeFrom.reset();
        }
    registry.replaceDefinition(typed);
    auto receiver       = node(2, typed);
    receiver.initParams = {
        {ReceiveInitPorts::SourceFlow, literalBinding(std::string("sender"))},
        {ReceiveInitPorts::SourceNode, literalBinding(std::string(std::to_string(sender.id)))},
        {ReceiveInitPorts::SourcePort, literalBinding(std::int32_t{2})},
        {ReceiveInitPorts::Timeout,    literalBinding(std::int32_t{5000})}
    };
    ProjectDefinition project;
    project.flows = {
        {  "sender",   "sender", false,   {sender}},
        {"receiver", "receiver",  true, {receiver}}
    };
    RuntimeEngine engine(4);
    const auto    rejectedAt = std::chrono::steady_clock::now();
    const auto    rejected   = engine.start(project, registry, RunMode::Once);
    const auto    rejectedIn = std::chrono::steady_clock::now() - rejectedAt;
    assert(rejected.code == hostCode(ErrorCode::InvalidArgument));
    assert(rejected.message.find("sender") != std::string::npos);
    assert(rejected.message.find(sender.title()) != std::string::npos);
    assert(rejected.message.find(receiver.title()) != std::string::npos);
    assert(rejectedIn < 1s);
    assert(sourceCalls == 0);
    assert(engine.start(project, registry, RunMode::Node, receiver.id).code == hostCode(ErrorCode::InvalidArgument));
    assert(sourceCalls == 0);
    auto second = receiver;
    second.id     = 3;
    project.flows.push_back({"receiver2", "receiver2", true, {second}});
    assert(engine.start(project, registry, RunMode::Once).code == hostCode(ErrorCode::InvalidArgument));
    assert(sourceCalls == 0);
    project.flows.pop_back();
    project.flows[0].runSelected = true;
    assert(engine.start(project, registry, RunMode::Once));
    auto received = finish(engine);
    assert(snapshot(received, 2)->status.code == 0);
    assert(std::get<std::int32_t>(snapshot(received, 2)->outputs.at(2)) == 25);
    assert(std::get<std::int32_t>(snapshot(received, 2)->outputs.at(ReceivePorts::SourceStatus)) == 0);
    assert(sourceCalls == 1);
    auto relay       = node(4, typed);
    relay.initParams = {
        {ReceiveInitPorts::SourceFlow, literalBinding(std::string("receiver"))},
        {ReceiveInitPorts::SourceNode, literalBinding(std::string(std::to_string(receiver.id)))},
        {ReceiveInitPorts::SourcePort, literalBinding(std::int32_t{2})},
        {ReceiveInitPorts::Timeout,    literalBinding(std::int32_t{5000})}
    };
    project.flows.push_back({"relay", "relay", true, {relay}});
    assert(engine.start(project, registry, RunMode::Once));
    const auto chained = finish(engine);
    assert(snapshot(chained, 4)->status.code == 0);
    assert(std::get<std::int32_t>(snapshot(chained, 4)->outputs.at(2)) == 25);
    assert(sourceCalls == 2);
    auto first       = node(10, typed);
    first.initParams = {
        {ReceiveInitPorts::SourceFlow, literalBinding(std::string("b"))},
        {ReceiveInitPorts::SourceNode, literalBinding(std::string("11"))},
        {ReceiveInitPorts::SourcePort, literalBinding(std::int32_t{2})},
        {ReceiveInitPorts::Timeout,    literalBinding(std::int32_t{5000})}
    };
    auto secondNode       = node(11, typed);
    secondNode.initParams = {
        {ReceiveInitPorts::SourceFlow, literalBinding(std::string("a"))},
        {ReceiveInitPorts::SourceNode, literalBinding(std::string("10"))},
        {ReceiveInitPorts::SourcePort, literalBinding(std::int32_t{2})},
        {ReceiveInitPorts::Timeout,    literalBinding(std::int32_t{5000})}
    };
    ProjectDefinition cyclic;
    cyclic.flows = {
        {"a", "a", true, {first}},
        {"b", "b", true, {secondNode}}
    };
    const auto cyclicAt = std::chrono::steady_clock::now();
    const auto cycle    = engine.start(cyclic, registry, RunMode::Once);
    assert(cycle.code == hostCode(ErrorCode::InvalidArgument));
    assert(cycle.message.find("闭环") != std::string::npos);
    assert(cycle.message.find(first.title()) != std::string::npos);
    assert(cycle.message.find(secondNode.title()) != std::string::npos);
    assert(std::chrono::steady_clock::now() - cyclicAt < 1s);
    std::cout << "Receiver precheck rejects unscheduled sources and wait cycles\n";
}

void receiverConsumesFailures()
{
    ToolRegistry registry;
    auto         source = definition("test.failed_sender");
    install(registry, source,
            [](const Values &)
            {
                return toolResult({{2, Missing{}}}, {12, "源执行失败", "source detail"});
            });
    auto sender          = node(1, source);
    auto consumer        = definition("test.cursor");
    consumer.kind        = ToolKind::Host;
    consumer.hostBinding = "test.cursor.reader";
    registry.registerHostBinding("test.cursor.reader",
                         [name = std::to_string(sender.id)](const ToolDefinition &, const HostToolContext &services)
                         {
                             auto instance = std::make_unique<Function>();
                             instance->run = [reader = services.results, name](const Values &)
                             {
                                 ReceiveCursor  cursor;
                                 ReceiveRequest request{"sender", name, 2, {Type::Int}, 1000ms};
                                 auto           failed = reader->receive(request, cursor);
                                 request.timeout       = 0ms;
                                 auto       next       = reader->receive(request, cursor);
                                 // The failed source published no value, so the receiver reports
                                 // Missing with the source status instead of inventing a default.
                                 const bool consumed
                                     = failed.disposition == ReceiveDisposition::Missing
                                    && failed.sourceStatus.code == 12
                                    && failed.sourceStatus.message == "源执行失败"
                                    && failed.sourceStatus.detail == "source detail"
                                    && isMissing(failed.value)
                                    && next.disposition == ReceiveDisposition::Timeout;
                                 return toolResult({{2, std::int32_t{consumed ? 1 : 0}}}, {});
                             };
                             return instance;
                         });
    registry.addDefinition(consumer);
    ProjectDefinition project;
    project.flows = {
        {  "sender",   "sender", true,            {sender}},
        {"receiver", "receiver", true, {node(2, consumer)}}
    };
    RuntimeEngine engine(2);
    assert(engine.start(project, registry, RunMode::Once));
    auto received = finish(engine);
    assert(std::get<std::int32_t>(snapshot(received, 2)->outputs.at(2)) == 1);
}

void executionDiagnostics()
{
    for (int scenario = 0; scenario < 5; ++scenario)
    {
        RuntimeEngine engine(1);
        ToolRegistry  registry;
        const auto    tool = definition("test.diagnostic");
        if (scenario == 4)
            registry.addDefinition(tool);
        else
            install(
            registry, tool,
            [scenario](const Values &) -> ToolResult
            {
                if (scenario == 0)
                    throw std::runtime_error("third-party detail");
                if (scenario == 1)
                    return toolResult({{2, std::string("wrong type")}}, {});
                return toolResult({{2, std::int32_t{42}}}, {7, "业务条件未满足", "business detail"});
            },
            [scenario] { return scenario == 3 ? ToolStatus{6, "资源未准备", "init detail"} : ToolStatus{}; });
        auto consumer = definition("test.status.consumer", {"code", "message"});
        consumer.inputs[1].type = {Type::String};
        Values received;
        install(registry, consumer, [&](const Values &inputs) {
            received = inputs;
            return toolResult({{2, std::int32_t{42}}}, {});
        });
        ProjectDefinition project;
        project.flows.front().nodes = {node(1, tool), node(2, consumer)};
        auto &downstream = project.flows.front().nodes.back();
        downstream.inputs[1] = {BindingMode::Upstream, Missing{}, SourcePort{1, kStatusCodePort}};
        downstream.inputs[2] = {BindingMode::Upstream, Missing{}, SourcePort{1, kStatusMessagePort}};
        assert(engine.start(project, registry, RunMode::Once));
        const auto update = finish(engine);
        const auto result = snapshot(update, 1);
        assert(std::get<std::int32_t>(received.at(1)) == result->status.code);
        assert(std::get<std::string>(received.at(2)) == result->status.message);
        assert(result->status.message.find("节点") == std::string::npos);
        assert(result->toolResultPublished == (scenario == 2));
        assert(std::get<std::int32_t>(result->outputs.at(kStatusCodePort)) == result->status.code);
        assert(std::get<std::string>(result->outputs.at(kStatusMessagePort)) == result->status.message);
        if (scenario == 0)
        {
            assert(result->phase == NodePhase::Execute && result->status.code == -1);
            assert(result->status.message == "工具执行异常" && result->status.detail == "third-party detail");
        }
        else if (scenario == 1)
        {
            // A tool that answers outside its declaration produced bad data, not a bad call.
            assert(result->phase == NodePhase::Convert && result->status.code == -13);
            assert(!result->status.message.empty() && isMissing(result->outputs.at(2)));
        }
        else if (scenario == 2)
        {
            assert(result->phase == NodePhase::Execute && result->status.code == 7);
            // A business status keeps its message and detail apart all the way to the diagnostic.
            assert(result->status.message == "业务条件未满足" && result->status.detail == "business detail");
        }
        else if (scenario == 3)
        {
            assert(result->phase == NodePhase::Initialize && result->status.code == 6);
            assert(result->status.message == "资源未准备" && result->status.detail == "init detail");
        }
        else
        {
            assert(result->phase == NodePhase::Create);
            assert(result->status.code == hostCode(ErrorCode::ResourceUnavailable));
        }
    }
}

void managementWaitsForActiveInvocation()
{
    for (const bool reset : {true, false})
    {
        RuntimeEngine           engine(1);
        ToolRegistry            registry;
        std::mutex              mutex;
        std::condition_variable gate;
        bool                    entered = false, proceed = false, finishedExecution = false;
        std::atomic<bool>       releasedAfterExecution{false};
        auto                    resource = definition("test.reset_active");
        install(
            registry, resource,
            [&](const Values &)
            {
                std::unique_lock lock(mutex);
                entered = true;
                gate.notify_all();
                if (!gate.wait_for(lock, 2s, [&] { return proceed; }))
                    return toolResult({{2, Missing{}}}, {1, "test gate timeout"});
                finishedExecution = true;
                return toolResult({{2, std::int32_t{1}}}, {});
            },
            [] { return ToolStatus{}; },
            [&]
            {
                std::lock_guard lock(mutex);
                releasedAfterExecution = finishedExecution;
                return ToolStatus{};
            });
        ProjectDefinition project;
        project.flows.front().nodes = {node(1, resource)};
        assert(engine.start(project, registry, RunMode::Loop));
        {
            std::unique_lock lock(mutex);
            assert(gate.wait_for(lock, 2s, [&] { return entered; }));
        }
        if (reset)
            assert(engine.requestReset());
        else
        {
            project.flows.front().nodes.clear();
            assert(engine.requestSynchronize(project, registry));
        }
        assert(engine.pollLatest().state == RuntimeState::Stopping);
        assert(!releasedAfterExecution);
        {
            std::lock_guard lock(mutex);
            proceed = true;
        }
        gate.notify_all();
        const auto completed = finish(engine);
        assert(releasedAfterExecution);
        if (reset)
            assert(completed.generation == 2 && !snapshot(completed, 1));
        else
            assert(completed.generation == 1 && completed.nodes.empty());
    }
}

void executionMetricsAndTimingSeparation()
{
    RuntimeEngine engine(1);
    ToolRegistry  registry;
    auto          mockDef = definition("test.metrics");

    struct MetricsTool final
        : public IToolInstance
        , public IPythonExecutionMetrics
    {
        ToolStatus initialize(const ToolConfiguration &configuration) override
        {
            return {};
        }

        ToolResult execute(const Values &) override
        {
            std::this_thread::sleep_for(10ms);
            return toolResult({{2, std::int32_t{42}}}, {});
        }

        ToolStatus release() override
        {
            return {};
        }

        ExecutionMetrics pythonMetrics() const override
        {
            ExecutionMetrics m;
            m.waitGilMs      = 3.5;
            m.pythonInputMs  = 1.2;
            m.pythonCallMs   = 5.0;
            m.pythonOutputMs = 0.8;
            return m;
        }
    };

    registry.registerCpp(mockDef,
                         []() { return std::make_unique<MetricsTool>(); });
    registry.addDefinition(mockDef);
    auto              n = node(1, mockDef);
    ProjectDefinition project;
    project.dirty               = true;
    project.flows.front().nodes = {n};
    assert(engine.start(project, registry, RunMode::Once));
    auto completed = finish(engine);
    auto snap      = snapshot(completed, 1);
    assert(snap != nullptr);
    assert(snap->timing.adapterExecuteMs >= 5.0);
    assert(snap->timing.adapterExecuteMs > 0.0);
    assert(snap->timing.waitGilMs == 3.5);
    assert(snap->timing.pythonInputMs == 1.2);
    assert(snap->timing.pythonCallMs == 5.0);
    assert(snap->timing.pythonOutputMs == 0.8);
    // Python sub-items must not be duplicated into totalMs
    assert(snap->timing.totalMs >= snap->timing.adapterExecuteMs);

    // 工具、流程、全流程是同一时钟下的嵌套区间：单节点单流程时三者必须落在同一个区间上，
    // 差额只允许来自纳秒到毫秒的表示精度。
    assert(snap->startedNs > 0 && snap->endedNs > snap->startedNs);
    assert(completed.flows.size() == 1);
    assert(completed.roundMilliseconds.has_value());
    assert(std::abs(snap->timing.totalMs - completed.flows.front().milliseconds) < 1e-3);
    assert(std::abs(completed.flows.front().milliseconds - *completed.roundMilliseconds) < 1e-3);
    // 节点总计覆盖从输入准备到最后一个阶段结束；各阶段之和不能大于它，差额只能是阶段之间的
    // 调度帧，不应达到毫秒级。
    const auto phases = snap->timing.prepareMs + snap->timing.initMs + snap->timing.adapterExecuteMs
                      + snap->timing.validateMs;
    assert(snap->timing.totalMs + 1e-3 >= phases);
    assert(snap->timing.totalMs - phases < 0.5);
}

void timingRecordedOnFailure()
{
    RuntimeEngine engine(1);
    ToolRegistry  registry;
    auto          mockDef = definition("test.failure.metrics");

    struct FailingMetricsTool final
        : public IToolInstance
        , public IPythonExecutionMetrics
    {
        ToolStatus initialize(const ToolConfiguration &configuration) override
        {
            return {};
        }

        ToolResult execute(const Values &) override
        {
            std::this_thread::sleep_for(15ms);
            throw std::runtime_error("simulated failure after delay");
        }

        ToolStatus release() override
        {
            return {};
        }

        ExecutionMetrics pythonMetrics() const override
        {
            ExecutionMetrics m;
            m.waitGilMs      = 2.0;
            m.pythonInputMs  = 1.0;
            m.pythonCallMs   = 12.0;
            m.pythonOutputMs = 0.0;
            return m;
        }
    };

    registry.registerCpp(mockDef,
                         []() { return std::make_unique<FailingMetricsTool>(); });
    registry.addDefinition(mockDef);
    auto              n = node(1, mockDef);
    ProjectDefinition project;
    project.dirty               = true;
    project.flows.front().nodes = {n};
    assert(engine.start(project, registry, RunMode::Once));
    auto completed = finish(engine);
    auto snap      = snapshot(completed, 1);
    assert(snap != nullptr);
    assert(snap->status.code != 0); // Must be an error status
    // VR-07 check: timings were preserved even though execute failed
    assert(snap->timing.adapterExecuteMs >= 10.0);
    assert(snap->timing.waitGilMs == 2.0);
    assert(snap->timing.pythonCallMs == 12.0);
    assert(snap->timing.totalMs >= snap->timing.adapterExecuteMs);
}

void crossRoundPythonMetricIsolation()
{
    RuntimeEngine     engine(1);
    ToolRegistry      registry;
    auto              mockDef = definition("test.isolated.metrics", {"in"});
    std::atomic<bool> shouldFailInExecute{false};

    struct PersistentMetricsTool final
        : public IToolInstance
        , public IPythonExecutionMetrics
    {
        std::atomic<bool> &failExecute;

        explicit PersistentMetricsTool(std::atomic<bool> &flag)
            : failExecute(flag)
        {
        }

        ToolStatus initialize(const ToolConfiguration &configuration) override
        {
            return {};
        }

        ToolResult execute(const Values &) override
        {
            std::this_thread::sleep_for(15ms);
            if (failExecute.load())
            {
                throw std::runtime_error("simulated failure after delay in execute");
            }
            return toolResult({{2, std::int32_t{42}}}, {});
        }

        ToolStatus release() override
        {
            return {};
        }

        ExecutionMetrics pythonMetrics() const override
        {
            ExecutionMetrics m;
            m.waitGilMs      = 3.5;
            m.pythonInputMs  = 1.2;
            m.pythonCallMs   = 15.0;
            m.pythonOutputMs = 0.8;
            return m;
        }
    };

    registry.registerCpp(mockDef, [&]()
                         { return std::make_unique<PersistentMetricsTool>(shouldFailInExecute); });
    registry.addDefinition(mockDef);

    auto n                 = node(1, mockDef);
    n.inputs[inputPort("in")].mode    = BindingMode::Literal;
    n.inputs[inputPort("in")].literal = std::int32_t{10};

    ProjectDefinition project;
    project.dirty               = true;
    project.flows.front().nodes = {n};

    assert(engine.start(project, registry, RunMode::Once));
    auto r1    = finish(engine);
    auto snap1 = snapshot(r1, 1);
    assert(snap1 != nullptr);
    assert(snap1->status.code == 0);
    assert(snap1->timing.adapterExecuteMs >= 10.0);
    assert(snap1->timing.pythonCallMs == 15.0);

    project.flows.front().nodes.front().inputs[inputPort("in")].literal = std::string("not_an_int");
    assert(engine.start(project, registry, RunMode::Once));
    auto r2    = finish(engine);
    auto snap2 = snapshot(r2, 1);
    assert(snap2 != nullptr);
    assert(snap2->status.code == -2);
    assert(snap2->timing.prepareMs > 0);
    assert(snap2->timing.adapterExecuteMs == 0.0);
    assert(snap2->timing.adapterExecuteMs == 0.0);
    assert(snap2->timing.waitGilMs == 0.0);
    assert(snap2->timing.pythonInputMs == 0.0);
    assert(snap2->timing.pythonCallMs == 0.0);
    assert(snap2->timing.pythonOutputMs == 0.0);

    shouldFailInExecute.store(true);
    project.flows.front().nodes.front().inputs[inputPort("in")].literal = std::int32_t{20};
    assert(engine.start(project, registry, RunMode::Once));
    auto r3    = finish(engine);
    auto snap3 = snapshot(r3, 1);
    assert(snap3 != nullptr);
    assert(snap3->status.code == -1);
    assert(snap3->timing.adapterExecuteMs >= 10.0);
    assert(snap3->timing.waitGilMs == 3.5);
    assert(snap3->timing.pythonCallMs == 15.0);
    assert(snap3->timing.totalMs >= snap3->timing.adapterExecuteMs);
}

void hostBindingReceiverContract()
{
    ToolDefinition recvDef;
    recvDef.nameEn           = "test.custom.receiver";
    recvDef.nameZh  = "自定义接收";
    recvDef.version      = "1.0.0";
    recvDef.kind         = ToolKind::Host;

    recvDef.initParams = {
        {ReceiveInitPorts::SourceFlow, "源流程", {Type::String},   std::string{""}},
        {ReceiveInitPorts::SourceNode, "源节点", {Type::String},   std::string{""}},
        {ReceiveInitPorts::SourcePort, "源端口",    {Type::Int}, std::int32_t{2}},
        {ReceiveInitPorts::Timeout,    "超时",    {Type::Int}, std::int32_t{500}}
    };
    recvDef.outputs = {
        {    ReceivePorts::Value,   "接收值",    {Type::Int}},
        {ReceivePorts::SourceStatus,   "状态码",    {Type::Int}},
        {ReceivePorts::SourceStatusMessage, "状态消息", {Type::String}}
    };

    ToolsPackage pkg;
    pkg.root = std::filesystem::current_path();

    PackageTool pt;
    pt.definition  = recvDef;
    pt.definition.hostBinding = "visionrt.receiver";
    pkg.tools.push_back(pt);

    ToolDefinition unknownDef = recvDef;
    unknownDef.nameEn             = "test.unknown.receiver";
    PackageTool ptUnknown;
    ptUnknown.definition  = unknownDef;
    ptUnknown.definition.hostBinding = "visionrt.nonexistent_binding";
    pkg.tools.push_back(ptUnknown);

    ToolDefinition missingValDef = recvDef;
    missingValDef.nameEn             = "test.missing_val.receiver";
    missingValDef.outputs.clear();
    PackageTool ptMissingVal;
    ptMissingVal.definition  = missingValDef;
    ptMissingVal.definition.hostBinding = "visionrt.receiver";
    pkg.tools.push_back(ptMissingVal);

    ToolRegistry registry;
    registerReceiveTools(registry);
    registry.registerPackage(pkg);
    registry.loadNativeImplementations();

    auto availValid = registry.availability("test.custom.receiver");
    assert(availValid.state == ToolAvailability::Available);

    auto availUnknown = registry.availability("test.unknown.receiver");
    assert(availUnknown.state == ToolAvailability::ImplementationUnavailable);
    assert(testview::status(availUnknown).message == "宿主绑定未注册：visionrt.nonexistent_binding");

    bool thrownUnknown = false;
    try
    {
        registry.create("test.unknown.receiver");
    }
    catch (const RegistryError &error)
    {
        thrownUnknown = true;
        assert(error.reason == ToolAvailability::ImplementationUnavailable);
    }
    assert(thrownUnknown);

    bool thrownMissingVal = false;
    try
    {
        registry.create("test.missing_val.receiver");
    }
    catch (const ContractError &error)
    {
        thrownMissingVal = true;
        assert(std::string(error.what()).find("接收工具缺少 value 输出端口") != std::string::npos);
    }
    assert(thrownMissingVal);

    auto source = definition("test.sender");
    install(registry, source, [](const Values &) { return toolResult({{2, std::int32_t{999}}}, {}); });
    auto senderNode         = node(1, source);
    auto receiverNode       = node(2, *registry.find("test.custom.receiver"));
    receiverNode.initParams = {
        {ReceiveInitPorts::SourceFlow, literalBinding(std::string("sender_flow"))},
        {ReceiveInitPorts::SourceNode, literalBinding(std::string(std::to_string(senderNode.id)))},
        {ReceiveInitPorts::SourcePort, literalBinding(std::int32_t{2})},
        {ReceiveInitPorts::Timeout,    literalBinding(std::int32_t{500})}
    };
    ProjectDefinition project;
    project.flows = {
        {  "sender_flow",   "sender_flow", true,   {senderNode}},
        {"receiver_flow", "receiver_flow", true, {receiverNode}}
    };
    RuntimeEngine engine(2);
    assert(engine.start(project, registry, RunMode::Once));
    auto completed = finish(engine);
    assert(completed.completion.has_value());
    auto recvSnap = snapshot(completed, 2);
    assert(recvSnap != nullptr);
    assert(recvSnap->status.code == 0);
    assert(std::get<std::int32_t>(recvSnap->outputs.at(2)) == 999);
    assert(std::get<std::int32_t>(recvSnap->outputs.at(ReceivePorts::SourceStatus)) == 0);

    for (const auto &value : {std::string("01"), std::string("+1"), std::string(" 1"), std::string("1 "),
                              std::string("18446744073709551616")})
    {
        auto invalid                                            = project;
        invalid.flows[1].nodes[0].initParams[ReceiveInitPorts::SourceNode].literal = value;
        RuntimeEngine rejected(2);
        assert(rejected.start(invalid, registry, RunMode::Once));
        const auto result = snapshot(finish(rejected), receiverNode.id);
        assert(result->status.code == 1);
        assert(result->status.message.find("source_node_seq") != std::string::npos);
        // The run failed on its own declaration: the business port stays Missing and the status
        // message names the offending parameter.
        assert(isMissing(result->outputs.at(2)));
    }

    // Dynamic type: string
    ToolDefinition strRecvDef  = recvDef;
    strRecvDef.nameEn              = "test.str.receiver";
    strRecvDef.nameZh     = "字符串接收器";
    strRecvDef.outputs[0].type = {Type::String};
    ToolsPackage strPkg;
    strPkg.root = std::filesystem::current_path();
    PackageTool strPt;
    strPt.definition  = strRecvDef;
    strPt.definition.hostBinding = "visionrt.receiver";
    strPkg.tools.push_back(strPt);

    ToolRegistry strRegistry;
    registerReceiveTools(strRegistry);
    strRegistry.registerPackage(strPkg);
    strRegistry.loadNativeImplementations();

    auto strSource            = definition("test.str_sender");
    strSource.outputs[0].type = {Type::String};
    install(strRegistry, strSource,
            [](const Values &) { return toolResult({{2, std::string("dynamic host binding works")}}, {}); });
    auto strSenderNode         = node(1, strSource);
    auto strReceiverNode       = node(2, *strRegistry.find("test.str.receiver"));
    strReceiverNode.initParams = {
        {ReceiveInitPorts::SourceFlow, literalBinding(std::string("flow_str_sender"))},
        {ReceiveInitPorts::SourceNode, literalBinding(std::string(std::to_string(strSenderNode.id)))},
        {ReceiveInitPorts::SourcePort, literalBinding(std::int32_t{2})},
        {ReceiveInitPorts::Timeout,    literalBinding(std::int32_t{500})}
    };
    ProjectDefinition strProject;
    strProject.flows = {
        {  "flow_str_sender",   "flow_str_sender", true,   {strSenderNode}},
        {"flow_str_receiver", "flow_str_receiver", true, {strReceiverNode}}
    };
    RuntimeEngine strEngine(2);
    assert(strEngine.start(strProject, strRegistry, RunMode::Once));
    auto strCompleted = finish(strEngine);
    auto strSnap      = snapshot(strCompleted, 2);
    assert(strSnap != nullptr);
    assert(strSnap->status.code == 0);
    assert(std::get<std::string>(strSnap->outputs.at(2)) == "dynamic host binding works");
}
} // namespace

// Two-element outer level of the declared signature: the shape a readable container resize
// produced, now built from the same nested form a declaration uses.
template<class Scalar>
Array twoOuterOfRank(int rank)
{
    switch (rank)
    {
    case 1:
        return Array::fromNested(NestedVector<Scalar, 1>(2));
    case 2:
        return Array::fromNested(NestedVector<Scalar, 2>(2));
    case 3:
        return Array::fromNested(NestedVector<Scalar, 3>(2));
    case 4:
        return Array::fromNested(NestedVector<Scalar, 4>(2));
    }
    throw std::runtime_error("不支持的数组 rank");
}

Array twoOuterArray(const TypeSpec &type)
{
    switch (*type.dtype)
    {
    case DType::Int:
        return twoOuterOfRank<std::int32_t>(type.rank);
    case DType::Double:
        return twoOuterOfRank<double>(type.rank);
    case DType::Bool:
        return twoOuterOfRank<bool>(type.rank);
    case DType::String:
        return twoOuterOfRank<std::string>(type.rank);
    }
    throw std::runtime_error("未知数组 dtype");
}

void singleReceiverResolvesAllValueTypes(const std::filesystem::path &toolsRoot)
{
    std::vector<std::pair<TypeSpec, PortValue>> cases{
        {{Type::Int}, std::int32_t{25}},
        {{Type::Double}, 2.5},
        {{Type::Bool}, true},
        {{Type::String}, std::string("跨流程数据")},
        {{Type::Image}, DataRef<Image>(Image{cv::Mat::ones(2, 3, CV_8UC1)})},
        {{Type::Circle}, Circle::fromEncoded(ROI{{{3., 2., 3., 1.}}})},
        {{Type::Array, DType::String, 1}, Array::fromNested(NestedVector<std::string, 1>{"中文", "text"})},
        {{Type::Array, DType::String, 2}, Array::fromNested(NestedVector<std::string, 2>{{"中文", "text"}, {}})},
        {{Type::Array, DType::Int, 2}, Array::fromNested(NestedVector<std::int32_t, 2>{{123456789, -17}, {}})},
        {{Type::Array, DType::Double, 1}, Array::fromNested(NestedVector<double, 1>{1.5, 2.5})},
        {{Type::Array, DType::Double, 2}, Array::fromNested(NestedVector<double, 2>{{0.25, 0.75}, {}})}
    };
    for (const auto &type : Array::supportedTypes()) cases.emplace_back(type, twoOuterArray(type));
    RuntimeEngine engine(2);
    for (const auto &[type, value] : cases)
    {
        ToolRegistry registry;
        registry.registerPackage(readToolsPackage(toolsRoot));
        registry.loadNativeImplementations();
        registerReceiveTools(registry);
        auto source = definition("test.typed.sender");
        source.outputs.front().type = type;
        install(registry, source, [value](const Values &) { return toolResult({{2, value}}, {}); });
        ProjectEditor editor;
        const auto sourceFlow = editor.addFlow("source");
        const auto sender = editor.addNode(sourceFlow, source, {});
        const auto receiver = editor.addNode("flow_1", *registry.find("ReceiveFlowResult"), {});
        assert(!engine.start(editor.project(), registry, RunMode::Once));
        editor.setLiteral("flow_1", receiver, ReceiveInitPorts::SourceFlow, std::string(sourceFlow), PortStage::Init);
        editor.setLiteral("flow_1", receiver, ReceiveInitPorts::SourceNode, std::string(std::to_string(sender)), PortStage::Init);
        editor.setLiteral("flow_1", receiver, ReceiveInitPorts::SourcePort, std::int32_t{2}, PortStage::Init);
        editor.setLiteral("flow_1", receiver, ReceiveInitPorts::Timeout, std::int32_t{1000}, PortStage::Init);
        ProjectStorage storage(registry);
        QTemporaryDir temporary;
        assert(temporary.isValid());
        auto project = editor.project();
        const auto file = std::filesystem::u8path(temporary.path().toUtf8().toStdString()) / std::filesystem::path(u8"工程.vrtapp");
        storage.save(project, file);
        const auto loaded = storage.load(file);
        for (const auto &d : loaded.diagnostics) std::cerr << "DIAG " << d.message << "\n";
        assert(loaded.diagnostics.empty());
        assert(loaded.project.flows.front().nodes.front().signatures.outputs.at(2) == type);
        assert(engine.start(loaded.project, registry, RunMode::Once));
        const auto result = snapshot(finish(engine), receiver);
        assert(result->status.code == 0);
        assert(equalValues(result->outputs.at(2), value));
        if (type == TypeSpec{Type::Int})
        {
            auto sinkDefinition = definition("test.integer.sink", {"input"});
            install(registry, sinkDefinition, [](const Values &) { return toolResult({{2, std::int32_t{0}}}, {}); });
            const auto sink = editor.addNode("flow_1", sinkDefinition, {0, 1});
            editor.setSource("flow_1", sink, inputPort("input"), SourcePort{receiver, ReceivePorts::Value});
            editor.setMode("flow_1", sink, inputPort("input"), BindingMode::Upstream);
            source.outputs.front().type = {Type::String};
            ToolRegistry changedRegistry;
            changedRegistry.registerPackage(readToolsPackage(toolsRoot));
            changedRegistry.loadNativeImplementations();
            registerReceiveTools(changedRegistry);
            install(changedRegistry, source,
                    [](const Values &) { return toolResult({{2, std::string("changed")}}, {}); });
            install(changedRegistry, sinkDefinition, [](const Values &) { return toolResult({{2, std::int32_t{0}}}, {}); });
            const auto rejected = engine.start(editor.project(), changedRegistry, RunMode::Once);
            assert(!rejected && rejected.message.find("类型不兼容") != std::string::npos);
            const auto reconciled = ProjectStorage(changedRegistry).reconcile(editor.project());
            assert(reconciled.project.flows.front().nodes.front().signatures.outputs.at(2) == TypeSpec{Type::String});
            assert(std::any_of(reconciled.diagnostics.begin(), reconciled.diagnostics.end(), [](const auto &diagnostic)
                { return diagnostic.code == ProjectStorageCode::InvalidReference; }));
        }
    }
    std::cout << "Single receiver executed " << cases.size() << " concrete type contracts after save/reopen\n";
}

void stopWakesReceiverWait(const std::filesystem::path &toolsRoot)
{
    ToolRegistry registry;
    registry.registerPackage(readToolsPackage(toolsRoot));
    registry.loadNativeImplementations();
    registerReceiveTools(registry);
    auto source = definition("test.waiting_sender");
    std::mutex              gateMutex;
    std::condition_variable gate;
    bool                    released = false;
    install(registry, source,
            [&](const Values &)
            {
                std::unique_lock lock(gateMutex);
                gate.wait_for(lock, 5s, [&] { return released; });
                return toolResult({{2, std::int32_t{1}}}, {});
            });
    auto sender = node(1, source);
    auto typed = *registry.find("ReceiveFlowResult");
    for (auto &port : typed.outputs)
        if (port.typeFrom)
        {
            port.type = {Type::Int};
            port.typeFrom.reset();
        }
    registry.replaceDefinition(typed);
    auto receiver = node(2, typed);
    receiver.signatures.outputs.emplace(ReceivePorts::Value, TypeSpec{Type::Int});
    receiver.initParams = {
        {ReceiveInitPorts::SourceFlow, literalBinding(std::string("sender"))},
        {ReceiveInitPorts::SourceNode, literalBinding(std::string(std::to_string(sender.id)))},
        {ReceiveInitPorts::SourcePort, literalBinding(std::int32_t{2})},
        {ReceiveInitPorts::Timeout,    literalBinding(std::int32_t{10000})}
    };
    ProjectDefinition project;
    project.flows = {
        {  "sender",   "sender", true,   {sender}},
        {"receiver", "receiver", true, {receiver}}
    };
    enum class Termination { Stop, Reset, Destruction };
    for (const auto termination : {Termination::Stop, Termination::Reset, Termination::Destruction})
    {
        {
            std::lock_guard lock(gateMutex);
            released = false;
        }
        auto engine = std::make_unique<RuntimeEngine>(2);
        assert(engine->start(project, registry, RunMode::Loop));
        bool waiting = false;
        for (int attempt = 0; attempt < 100 && !waiting; ++attempt)
        {
            const auto update = engine->pollLatest();
            for (const auto &item : update.nodes)
                waiting = item.node == 2 && item.active;
            if (!waiting)
                std::this_thread::sleep_for(10ms);
        }
        assert(waiting);
        const auto started = std::chrono::steady_clock::now();
        const auto release = [&]
        {
            {
                std::lock_guard lock(gateMutex);
                released = true;
            }
            gate.notify_all();
        };
        if (termination == Termination::Destruction)
        {
            std::thread opener(
                [&]
                {
                    std::this_thread::sleep_for(50ms);
                    release();
                });
            engine.reset();
            opener.join();
        }
        else
        {
            if (termination == Termination::Reset)
                assert(engine->requestReset());
            else
                engine->requestStop();
            release();
            const auto result = finish(*engine);
            if (termination == Termination::Reset)
                assert(result.generation == 2 && !snapshot(result, 2));
            else
            {
                const auto cancelled = snapshot(result, 2);
                assert(cancelled && cancelled->status.code == kCancelledStatus);
                assert(cancelled->disposition == NodeDisposition::Canceled);
                assert(cancelled->status.message == "运行已取消");
            }
        }
        const auto elapsed = std::chrono::steady_clock::now() - started;
        assert(elapsed < 1s);
    }
    std::cout << "Stop, reset and destruction wake receiver waits\n";
}

void singleNodeUpstreamValidity()
{
    RuntimeEngine engine(2);
    ToolRegistry  registry;
    int           executions[3] = {0, 0, 0};
    auto          first = definition("test.chain.first");
    install(registry, first,
            [&](const Values &)
            {
                ++executions[0];
                return toolResult({{2, std::int32_t{1}}}, {});
            });
    auto middle = definition("test.chain.middle", {"input"});
    install(registry, middle,
            [&](const Values &in)
            {
                ++executions[1];
                return toolResult({{2, std::get<std::int32_t>(in.at(inputPort("input"))) + 1}}, {});
            });
    auto last = definition("test.chain.last", {"input"});
    install(registry, last,
            [&](const Values &in)
            {
                ++executions[2];
                return toolResult({{2, std::get<std::int32_t>(in.at(inputPort("input"))) + 1}}, {});
            });
    auto a = node(1, first), b = node(2, middle), c = node(3, last);
    bind(b, inputPort("input"), 1);
    bind(c, inputPort("input"), 2);
    ProjectDefinition project;
    project.flows.front().nodes = {a, b, c};
    assert(engine.start(project, registry, RunMode::Once));
    finish(engine);
    assert(executions[0] == 1 && executions[1] == 1 && executions[2] == 1);

    project.flows.front().nodes[0].executionRevision = 1;
    // Direct single-node execution runs without pre-blocking on stale upstream revisions.
    assert(engine.start(project, registry, RunMode::Node, 3));
    finish(engine);
    assert(engine.start(project, registry, RunMode::Node, 2));
    finish(engine);
    assert(executions[1] == 2 && executions[2] == 2);

    assert(engine.start(project, registry, RunMode::Node, 1));
    finish(engine);
    assert(executions[0] == 2);
    assert(engine.start(project, registry, RunMode::Node, 2));
    finish(engine);
    assert(executions[1] == 3);
    assert(engine.start(project, registry, RunMode::Node, 3));
    finish(engine);
    assert(executions[2] == 3);

    project.flows.front().nodes[0].executionRevision = 2;
    assert(engine.start(project, registry, RunMode::Node, 1));
    finish(engine);
    assert(executions[0] == 3);
    assert(engine.start(project, registry, RunMode::Node, 3));
    finish(engine);
    assert(executions[2] == 4);
    assert(engine.start(project, registry, RunMode::Node, 2));
    finish(engine);
    assert(engine.start(project, registry, RunMode::Node, 3));
    finish(engine);
    assert(executions[2] == 5);

    project.flows.front().nodes[1].alias = "重命名不影响结果";
    project.flows.front().nodes[1].position = {4, 2};
    assert(engine.start(project, registry, RunMode::Node, 3));
    finish(engine);
    assert(executions[2] == 6);
    std::cout << "Single-node execution runs directly without upstream pre-blocking\n";
}

void declaredDefaultsAtExecution()
{
    for (const bool initialization : {false, true})
        for (const bool explicitDefault : {false, true})
            for (const bool explicitMissing : {false, true})
            {
                RuntimeEngine engine(1);
                ToolRegistry registry;
                auto declared = definition("test.defaults");
                // 同一个参数在两种场景里各占一条命名空间：初始化 1，业务输入 1。
                PortDefinition limit;
                limit.id           = 1;
                limit.nameEn       = "limit";
                limit.nameZh       = "限制";
                limit.type         = TypeSpec{Type::Int};
                limit.defaultValue = explicitDefault ? PortValue{std::int32_t{5}} : defaultValue(limit.type);
                const auto expected = explicitDefault ? std::int32_t{5} : std::int32_t{0};
                (initialization ? declared.initParams : declared.inputs).push_back(limit);
                int initialized = 0;
                int executed = 0;
                install(registry, declared,
                        [&](const Values &inputs)
                        {
                            ++executed;
                            if (!initialization)
                                // A missing literal is normalised to the declared default, and an
                                // omitted default is the type's empty value: the tool never sees an
                                // invented value it did not declare.
                                assert(equalValues(inputs.at(inputPort("limit")), PortValue{expected}));
                            return toolResult({{2, std::int32_t{1}}}, {});
                        },
                        [&]
                        {
                            ++initialized;
                            return ToolStatus{};
                        });
                auto configured = node(1, declared);
                if (initialization)
                {
                    configured.signatures.initParams.emplace(1, TypeSpec{Type::Int});
                    if (explicitMissing)
                        configured.initParams.emplace(1, literalBinding(Missing{}));
                }
                else if (!explicitMissing)
                    configured.inputs.erase(1);
                ProjectDefinition project;
                project.flows.front().nodes = {configured};
                assert(engine.start(project, registry, RunMode::Once));
                const auto result = snapshot(finish(engine), 1);
                assert(static_cast<bool>(result->status));
                assert(initialized == 1);
                assert(executed == 1);
            }
    // A port without an explicit default is normalised to the type's empty value, so an omitted
    // literal executes with 0 instead of becoming a parameter error.
    {
        RuntimeEngine engine(1);
        ToolRegistry  registry;
        auto          declared = definition("test.defaults.no_default");
        PortDefinition limit;
        limit.id     = 1;
        limit.nameEn = "limit";
        limit.nameZh = "限制";
        limit.type   = TypeSpec{Type::Int};
        declared.inputs.push_back(limit);
        int executed = 0;
        install(registry, declared,
                [&](const Values &inputs)
                {
                    ++executed;
                    assert(equalValues(inputs.at(inputPort("limit")), PortValue{std::int32_t{0}}));
                    return toolResult({{2, std::int32_t{1}}}, {});
                });
        auto configured = node(1, declared);
        configured.inputs.emplace(1, InputBinding{BindingMode::Literal, Missing{}, std::nullopt});
        ProjectDefinition project;
        project.flows.front().nodes = {configured};
        assert(engine.start(project, registry, RunMode::Once));
        const auto result = snapshot(finish(engine), 1);
        assert(static_cast<bool>(result->status));
        assert(executed == 1);
    }
    std::cout << "Declared defaults materialise Missing; the type empty value is the single fallback\n";
}

void managementDiagnosticsPreserveStatus()
{
    {
        RuntimeEngine     engine(1);
        ToolRegistry      registry;
        ProjectDefinition project;
        const auto        empty = engine.start(project, registry, RunMode::Once);
        assert(empty.code == hostCode(ErrorCode::FailedPrecondition) && empty.message == "请至少选择一个非空流程");
        const auto missing = engine.start(project, registry, RunMode::Node, 99);
        assert(missing.code == hostCode(ErrorCode::NotFound) && missing.message == "目标节点不存在：99");
    }
    for (int scenario = 0; scenario < 3; ++scenario)
    {
        RuntimeEngine engine(1);
        assert(engine.requestRefresh(
            [scenario]() -> ToolStatus
            {
                if (scenario == 1)
                    throw ContractError("管理配置无效");
                if (scenario == 2)
                    throw std::runtime_error("foreign management detail");
                return {9, "资源刷新失败", "original refresh detail"};
            }));
        const auto completed = finish(engine);
        assert(completed.diagnostics.size() == 1);
        const auto &event = completed.diagnostics.front();
        assert(event.generation == completed.generation && event.phase == RuntimePhase::Management);
        const auto &status = event.status();
        if (scenario == 0)
            assert(status.code == 9 && status.message == "资源刷新失败" && status.detail == "original refresh detail");
        else if (scenario == 1)
            assert(status.code == -2 && status.message == "管理配置无效" && status.detail.empty());
        else
            assert(status.code == -1 && status.message == "运行时管理异常"
                   && status.detail == "foreign management detail");
        assert(engine.pollLatest().diagnostics.empty());
    }
}

void optionalOutputsAndCachedMissing()
{
    ToolRegistry registry;
    bool          publishValue  = false;
    bool          publishDouble = false;
    auto          source        = definition("test.optional_output");
    source.kind                = ToolKind::Host;
    source.hostBinding         = "test.optional_output";
    registry.addDefinition(source);
    registry.registerHostBinding(source.hostBinding,
                                 [&publishValue, &publishDouble](const ToolDefinition &, const HostToolContext &)
                                 {
                                     auto instance = std::make_unique<Function>();
                                     instance->run  = [&publishValue, &publishDouble](const Values &)
                                     {
                                         if (publishDouble)
                                             return toolResult({{2, 3.5}}, {});
                                         return publishValue ? toolResult({{2, std::int32_t{0}}}, {})
                                                             : toolResult({{2, Missing{}}}, {});
                                     };
                                     return instance;
                                 });
    int       middleCalls = 0;
    PortValue lastInput   = Missing{};
    auto      middle      = definition("test.optional_input", {"input"});
    install(registry, middle,
            [&middleCalls, &lastInput](const Values &inputs)
            {
                ++middleCalls;
                lastInput = inputs.at(inputPort("input"));
                return toolResult({{2, std::int32_t{42}}}, {});
            });
    auto sink = definition("test.optional_sink", {"input"});
    install(registry, sink, [](const Values &inputs) { return toolResult({{2, inputs.at(inputPort("input"))}}, {}); });
    ProjectDefinition project;
    auto              first = node(1, source), second = node(2, middle), third = node(3, sink);
    bind(second, inputPort("input"), 1);
    bind(third, inputPort("input"), 2);
    project.flows.front().nodes = {first, second, third};

    {
        // A successful tool that omits a declared business output is a contract failure. The host no
        // longer substitutes the declaration default, and no downstream node runs on invented data.
        RuntimeEngine engine(1);
        assert(engine.start(project, registry, RunMode::Once));
        const auto failed = finish(engine);
        assert(snapshot(failed, 1)->status.code != 0
               && snapshot(failed, 1)->status.message.find("未发布输出端口") != std::string::npos);
        // The downstream node still runs, but it receives Missing: the host did not invent the
        // declaration default on the failed tool's behalf.
        assert(isMissing(lastInput));
    }

    publishValue = true;
    RuntimeEngine engine(1);
    assert(engine.start(project, registry, RunMode::Once));
    auto full = finish(engine);
    assert(snapshot(full, 1)->status.code == 0
           && equalValues(snapshot(full, 1)->outputs.at(2), PortValue{std::int32_t{0}}));
    assert(snapshot(full, 1)->outputTypes == first.signatures.outputs);
    assert(snapshot(full, 2)->status.code == 0 && snapshot(full, 3)->status.code == 0
           && equalValues(lastInput, PortValue{std::int32_t{0}}));
    assert(engine.start(project, registry, RunMode::Node, 3));
    auto cached = finish(engine);
    assert(snapshot(cached, 3)->status.code == 0);
    assert(std::get<std::int32_t>(snapshot(cached, 3)->outputs.at(2)) == 42);
    auto changed            = source;
    changed.outputs[0].type = {Type::Double};
    registry.replaceDefinition(changed);
    auto doubleRun = project;
    doubleRun.flows.front().nodes[0].signatures.outputs[2] = {Type::Double};
    doubleRun.flows.front().nodes[1].inputs[inputPort("input")] = {};
    publishDouble = true;
    assert(engine.start(doubleRun, registry, RunMode::Node, 1));
    auto sourceUpdated = finish(engine);
    assert(snapshot(sourceUpdated, 1) && snapshot(sourceUpdated, 1)->status.code == 0);
    // Restore Int contract while node 1's cached snapshot still holds Double:
    // incompatible cached upstream output delivers Missing{} in direct single-node run.
    registry.replaceDefinition(source);
    assert(engine.start(project, registry, RunMode::Node, 2));
    auto incompatible = finish(engine);
    assert(snapshot(incompatible, 2) && snapshot(incompatible, 2)->status.code == 0 && isMissing(lastInput));
}

void failedBusinessOutputsRemainInputs()
{
    // A tool that reports a non-zero business status may still publish valid values. The host
    // forwards them unchanged and never turns the status into a scheduling block.
    ToolRegistry registry;
    const auto   source = definition("test.failed_publication");
    install(registry, source,
            [](const Values &)
            {
                return toolResult({{2, std::int32_t{99}}}, {7, "业务执行失败"});
            });
    auto required      = definition("test.required_consumer", {"input"});
    int  requiredCalls = 0;
    install(registry, required,
            [&](const Values &inputs)
            {
                ++requiredCalls;
                assert(std::get<std::int32_t>(inputs.at(inputPort("input"))) == 99);
                return toolResult({{2, std::int32_t{1}}}, {});
            });
    int optionalCalls = 0;
    auto optional     = definition("test.optional_consumer", {"input"});
    install(registry, optional,
            [&](const Values &inputs)
            {
                ++optionalCalls;
                assert(std::get<std::int32_t>(inputs.at(inputPort("input"))) == 99);
                return toolResult({{2, std::int32_t{42}}}, {});
            });
    auto observer           = definition("test.status_consumer", {"code", "message"});
    observer.inputs[1].type = {Type::String};
    install(registry, observer,
            [](const Values &inputs)
            {
                assert(std::get<std::int32_t>(inputs.at(inputPort("code"))) == 7);
                assert(std::get<std::string>(inputs.at(inputPort("message"))) == "业务执行失败");
                return toolResult({{2, inputs.at(inputPort("code"))}}, {});
            });
    auto first = node(1, source), second = node(2, required), third = node(3, optional), fourth = node(4, observer);
    bind(second, inputPort("input"), 1);
    bind(third, inputPort("input"), 1);
    fourth.inputs[inputPort("code")] = {BindingMode::Upstream, Missing{}, SourcePort{1, kStatusCodePort}};
    fourth.inputs[inputPort("message")] = {BindingMode::Upstream, Missing{}, SourcePort{1, kStatusMessagePort}};
    ProjectDefinition project;
    project.flows.front().nodes = {first, second, third, fourth};
    RuntimeEngine engine(1);
    assert(engine.start(project, registry, RunMode::Once));
    const auto result = finish(engine);
    assert(snapshot(result, 1)->status.code == 7);
    // A tool answers with one message; the host neither rewrites it nor invents a detail.
    assert(snapshot(result, 1)->status.message == "业务执行失败" && snapshot(result, 1)->status.detail.empty());
    assert(std::get<std::int32_t>(snapshot(result, 1)->outputs.at(2)) == 99);
    assert(requiredCalls == 1);
    assert(optionalCalls == 1);
    assert(snapshot(result, 2)->disposition == NodeDisposition::Succeeded);
    assert(snapshot(result, 2)->status.code == 0);
    assert(snapshot(result, 3)->status.code == 0 && snapshot(result, 4)->status.code == 0);
}

void businessNegativeIsNotCancellation()
{
    RuntimeEngine engine(1);
    ToolRegistry  registry;
    const auto    tool = definition("test.negative_status");
    install(registry, tool,
            [](const Values &)
            { return toolResult({{2, std::int32_t{1}}}, {kCancelledStatus, "业务负数"}); });
    ProjectDefinition project;
    project.flows.front().nodes = {node(1, tool)};
    assert(engine.start(project, registry, RunMode::Once));
    const auto result = snapshot(finish(engine), 1);
    // A tool answers with a legal negative business code; the scheduler did not cancel anything.
    assert(result->disposition == NodeDisposition::Succeeded);
    assert(result->toolResultPublished);
    assert(result->status.code == kCancelledStatus && result->status.message == "业务负数");
    assert(std::get<std::int32_t>(result->outputs.at(kStatusCodePort)) == kCancelledStatus);
    assert(std::get<std::string>(result->outputs.at(kStatusMessagePort)) == "业务负数");
}


struct FlawedAuthorOutputs : public OutputParametersBase
{
    std::optional<std::int32_t> payload;

    void writeFields(OutputWriter &writer) override
    {
        if (payload)
        {
            // Defect: writing reserved status port
            writer.integer(kStatusCodePort, 0);
            writer.integer(2, *payload);
        }
        else
        {
            writer.missing(2);
        }
    }
};

void authorContractErrorPassesThroughBusinessBoundary()
{
    RuntimeEngine engine(2);
    ToolRegistry  registry;
    auto          flawedTool = definition("test.flawed.pack");
    install(registry, flawedTool,
            [](const Values &) -> ToolResult
            {
                FlawedAuthorOutputs outputs;
                try
                {
                    outputs.payload = 999;
                }
                catch (const std::exception &error)
                {
                    outputs.payload.reset();
                    outputs.status = {1005, "业务计算失败", error.what()};
                }
                return outputs.pack();
            });

    auto n = node(1, flawedTool);
    ProjectDefinition project;
    project.flows.front().nodes = {n};

    assert(engine.start(project, registry, RunMode::Once));
    auto outcome = finish(engine);
    const auto snap = snapshot(outcome, 1);
    assert(snap->status.code == hostCode(ErrorCode::DataInvalid));
    assert(!snap->toolResultPublished);
    assert(std::get<std::int32_t>(snap->outputs.at(kStatusCodePort)) == snap->status.code);
    assert(std::get<std::string>(snap->outputs.at(kStatusMessagePort)) == snap->status.message);
}

void activityEventsFollowExecution()
{
    RuntimeEngine engine(2);
    ToolRegistry  registry;
    auto          tool = definition("test.activity");
    install(registry, tool, [](const Values &) { return toolResult({{2, std::int32_t{5}}}, {}); });
    auto             node1 = node(1, tool);
    ProjectDefinition project;
    project.flows.front().nodes = {node1};
    assert(engine.start(project, registry, RunMode::Once));
    const auto result = finish(engine);
    assert(snapshot(result, 1)->status.code == 0);

    std::vector<NodeActivityEvent> events;
    for (auto batch = engine.drainActivity(); !batch.empty(); batch = engine.drainActivity())
        events.insert(events.end(), batch.begin(), batch.end());

    // A node that actually executed produces one enter and one leave, with the run's epoch.
    assert(events.size() >= 2);
    assert(events.front().node == node1.id && events.front().kind == ActivityKind::EnteredExecution);
    assert(events.back().node == node1.id && events.back().kind == ActivityKind::LeftExecution);
    for (const auto &event : events)
    {
        assert(event.generation == result.generation);
        assert(event.session == result.session);
        assert(event.round == snapshot(result, 1)->round);
    }
    for (std::size_t index = 1; index < events.size(); ++index)
        assert(events[index].sequence > events[index - 1].sequence);
}

void missingPluginFillsStatusWithoutExecution()
{
    ToolRegistry registry;
    auto         good = definition("test.good_node");
    install(registry, good, [](const Values &) { return toolResult({{2, std::int32_t{42}}}, {}); });
    auto consumer = definition("test.consumer_node", {"input"});
    bool consumerSawMissing = false;
    install(registry, consumer,
            [&](const Values &inputs)
            {
                consumerSawMissing = std::holds_alternative<Missing>(inputs.at(1));
                return toolResult({{2, std::int32_t{consumerSawMissing ? 7 : 0}}}, {});
            });

    auto validNode = node(1, good);
    validNode.position = {0, 0};

    NodeDefinition missingNode;
    missingNode.id                  = 2;
    missingNode.toolId              = "missing.plugin.tool";
    missingNode.toolNameSnapshot    = "缺失工具";
    missingNode.toolVersionSnapshot = "1.0.0";
    missingNode.position            = {0, 1};
    // Preserved incoming wire on a missing-definition node does not block execution.
    missingNode.inputs[1] = {BindingMode::Upstream, Missing{}, SourcePort{1, 2}};

    auto downstreamNode = node(3, consumer);
    downstreamNode.position = {0, 2};
    downstreamNode.inputs[1] = {BindingMode::Upstream, Missing{}, SourcePort{2, 2}};

    ProjectDefinition project;
    project.flows.front().nodes = {validNode, missingNode, downstreamNode};

    RuntimeEngine engine(2);
    // Running a flow containing a wired missing-tool node succeeds: valid nodes run normally,
    // the missing node is skipped and filled with ErrorCode::ToolMissing status, and downstream
    // nodes wired to it receive Missing instead of blocking the run.
    assert(engine.start(project, registry, RunMode::Once));
    const auto onceResult = finish(engine);
    assert(snapshot(onceResult, 1) && snapshot(onceResult, 1)->status.code == 0
           && std::get<std::int32_t>(snapshot(onceResult, 1)->outputs.at(2)) == 42);
    const auto missingOnce = snapshot(onceResult, 2);
    assert(missingOnce && missingOnce->disposition == NodeDisposition::Failed
           && missingOnce->phase == NodePhase::Create
           && missingOnce->status.code == hostCode(ErrorCode::ToolMissing)
           && missingOnce->status.message.find("missing.plugin.tool") != std::string::npos
           && std::get<std::int32_t>(missingOnce->outputs.at(kStatusCodePort)) == hostCode(ErrorCode::ToolMissing)
           && std::get<std::string>(missingOnce->outputs.at(kStatusMessagePort)) == missingOnce->status.message
           && !missingOnce->timing.prepareMeasured && !missingOnce->timing.toolCallMeasured);
    const auto consumerOnce = snapshot(onceResult, 3);
    assert(consumerOnce && consumerOnce->status.code == 0 && consumerSawMissing
           && std::get<std::int32_t>(consumerOnce->outputs.at(2)) == 7);

    // Single-node run on the missing node also publishes ErrorCode::ToolMissing without executing a tool.
    assert(engine.start(project, registry, RunMode::Node, 2));
    const auto missingSingle = snapshot(finish(engine), 2);
    assert(missingSingle && missingSingle->status.code == hostCode(ErrorCode::ToolMissing)
           && !missingSingle->timing.toolCallMeasured);

    // Single-node run on a valid node in the same flow remains unaffected.
    assert(engine.start(project, registry, RunMode::Node, 1));
    const auto validSingle = snapshot(finish(engine), 1);
    assert(validSingle && validSingle->status.code == 0
           && std::get<std::int32_t>(validSingle->outputs.at(2)) == 42);
}

void upstreamInitAndTrainBindingsReinitializeAndReuse()
{
    RuntimeEngine engine(2);
    ToolRegistry  registry;
    std::int32_t  producedFactor = 10;
    std::string   producedModel  = "models/v1.zip";
    std::vector<NodeId> order;
    std::mutex          orderMutex;

    auto producer = definition("test.stage_producer");
    producer.outputs.push_back({3, "ModelPath", {Type::String}});
    install(registry, producer,
            [&](const Values &)
            {
                {
                    std::lock_guard lock(orderMutex);
                    order.push_back(1);
                }
                return toolResult({{2, producedFactor}, {3, producedModel}}, {});
            });

    int         initializations = 0;
    int         releases        = 0;
    int         executions      = 0;
    std::int32_t activeFactor   = 0;
    std::string  activeModel;

    struct ConfigurableTool final : public IToolInstance
    {
        int                 &initializations;
        int                 &releases;
        int                 &executions;
        std::int32_t        &activeFactor;
        std::string         &activeModel;
        std::vector<NodeId> &order;
        std::mutex          &orderMutex;

        ConfigurableTool(int &inits, int &rels, int &execs, std::int32_t &factor, std::string &model,
                         std::vector<NodeId> &ord, std::mutex &mtx)
            : initializations(inits)
            , releases(rels)
            , executions(execs)
            , activeFactor(factor)
            , activeModel(model)
            , order(ord)
            , orderMutex(mtx)
        {
        }

        ToolStatus initialize(const ToolConfiguration &configuration) override
        {
            ++initializations;
            activeFactor = std::get<std::int32_t>(configuration.parameters.at(1));
            activeModel  = configuration.modelPath.generic_string();
            return {};
        }

        ToolResult execute(const Values &) override
        {
            {
                std::lock_guard lock(orderMutex);
                order.push_back(2);
            }
            ++executions;
            return toolResult({{2, activeFactor}}, {});
        }

        ToolStatus release() override
        {
            ++releases;
            return {};
        }
    };

    auto consumer = definition("test.stage_consumer");
    consumer.initParams.push_back({1, "Factor", {Type::Int}, std::int32_t{1}});
    consumer.trainParams.push_back({1, "Param", {Type::String}, std::string{"default"}});
    normalizeToolDefinition(consumer);
    registry.registerCpp(consumer,
                         [&]()
                         {
                             return std::make_unique<ConfigurableTool>(
                                 initializations, releases, executions, activeFactor, activeModel, order, orderMutex);
                         });
    registry.addDefinition(consumer);

    auto p = node(1, producer);
    auto c = node(2, consumer);
    c.signatures.initParams.emplace(1, TypeSpec{Type::Int});
    c.signatures.trainParams.emplace(kModelPathPort, TypeSpec{Type::String});
    c.initParams[1]              = {BindingMode::Upstream, std::int32_t{1}, SourcePort{1, 2}};
    c.trainParams[kModelPathPort] = {BindingMode::Upstream, std::string{"models/default.zip"}, SourcePort{1, 3}};

    ProjectDefinition project;
    // Deliberately list consumer before producer to verify DAG topological sorting covers init/train edges.
    project.flows.front().nodes = {c, p};
    engine.setResourceRoot(std::filesystem::current_path());

    assert(engine.start(project, registry, RunMode::Once));
    auto first = finish(engine);
    assert(order == (std::vector<NodeId>{1, 2}));
    assert(initializations == 1 && releases == 0 && executions == 1);
    assert(std::get<std::int32_t>(snapshot(first, 2)->outputs.at(2)) == 10);
    assert(activeModel.ends_with("models/v1.zip"));

    // Identical upstream init/train values reuse the live tool instance without re-initializing.
    order.clear();
    assert(engine.start(project, registry, RunMode::Once));
    auto second = finish(engine);
    assert(order == (std::vector<NodeId>{1, 2}));
    assert(initializations == 1 && releases == 0 && executions == 2);
    assert(std::get<std::int32_t>(snapshot(second, 2)->outputs.at(2)) == 10);

    // Changing upstream init value releases and re-initializes the instance.
    producedFactor = 25;
    assert(engine.start(project, registry, RunMode::Once));
    auto third = finish(engine);
    assert(initializations == 2 && releases == 1 && executions == 3);
    assert(std::get<std::int32_t>(snapshot(third, 2)->outputs.at(2)) == 25);

    // Changing upstream train model path also triggers re-initialization.
    producedModel = "models/v2.zip";
    assert(engine.start(project, registry, RunMode::Once));
    auto fourth = finish(engine);
    assert(initializations == 3 && releases == 2 && executions == 4);
    assert(activeModel.ends_with("models/v2.zip"));
    assert(std::get<std::int32_t>(snapshot(fourth, 2)->outputs.at(2)) == 25);

    // Single-node run executes directly even when upstream revision changed; re-running upstream updates value.
    project.flows.front().nodes[1].executionRevision = 1;
    assert(engine.start(project, registry, RunMode::Node, 2));
    finish(engine);
    assert(executions == 5);
    producedFactor = 30;
    assert(engine.start(project, registry, RunMode::Node, 1));
    finish(engine);
    assert(engine.start(project, registry, RunMode::Node, 2));
    auto single = finish(engine);
    assert(initializations == 4 && releases == 3 && executions == 6);
    assert(std::get<std::int32_t>(snapshot(single, 2)->outputs.at(2)) == 30);
    std::cout << "Upstream init/train bindings drive DAG order, hot-path reuse and dynamic re-initialization\n";
}

void unconnectedUpstreamStatusDefaultsToZero()
{
    RuntimeEngine engine(2);
    ToolRegistry  registry;

    ToolDefinition producer;
    producer.nameEn  = "test.status_producer";
    producer.nameZh  = "状态源";
    producer.version = "1";
    producer.kind    = ToolKind::Cpp;
    producer.outputs = {{2, "码", {Type::Int}}};
    install(registry, producer, [](const Values &)
    {
        return toolResult({{2, std::int32_t{42}}});
    });

    ToolDefinition consumer;
    consumer.nameEn  = "test.status_consumer";
    consumer.nameZh  = "状态消费者";
    consumer.version = "1";
    consumer.kind    = ToolKind::Cpp;
    consumer.outputs = {{2, "收到状态", {Type::Int}}};
    install(registry, consumer, [](const Values &inputs)
    {
        const auto found = inputs.find(kUpstreamStatusPort);
        assert(found != inputs.end() && std::holds_alternative<std::int32_t>(found->second));
        return toolResult({{2, std::get<std::int32_t>(found->second)}});
    });

    ProjectEditor editor;
    const auto    src = editor.addNode("flow_1", *registry.find(producer.nameEn), {0, 0});
    const auto    dst = editor.addNode("flow_1", *registry.find(consumer.nameEn), {0, 1});
    const auto   &defaultStatus = editor.project().flows.front().nodes[1].inputs.at(kUpstreamStatusPort);
    assert(defaultStatus.mode == BindingMode::Upstream && !defaultStatus.source);

    // Unconnected upstream status resolves to 0, not Missing.
    assert(engine.start(editor.project(), registry, RunMode::Once));
    auto first = finish(engine);
    assert(std::get<std::int32_t>(snapshot(first, dst)->outputs.at(2)) == 0);

    // Connected upstream status delivers upstream output.
    assert(editor.bindFreeInput("flow_1", {src, 2}, {dst, kUpstreamStatusPort, PortStage::Inputs}));
    assert(engine.start(editor.project(), registry, RunMode::Once));
    auto second = finish(engine);
    assert(std::get<std::int32_t>(snapshot(second, dst)->outputs.at(2)) == 42);

    // Manual Literal override delivers the entered literal value.
    assert(editor.setMode("flow_1", dst, kUpstreamStatusPort, BindingMode::Literal, PortStage::Inputs));
    assert(editor.setLiteral("flow_1", dst, kUpstreamStatusPort, std::int32_t{9}, PortStage::Inputs));
    assert(engine.start(editor.project(), registry, RunMode::Once));
    auto third = finish(engine);
    assert(std::get<std::int32_t>(snapshot(third, dst)->outputs.at(2)) == 9);
    std::cout << "Unconnected upstream status defaults to 0\n";
}

int main(int argc, char **argv)
try
{
    assert(argc == 2);
    std::cout << "1\n"; optionalOutputsAndCachedMissing();
    std::cout << "2\n"; failedBusinessOutputsRemainInputs();
    std::cout << "3\n"; declaredDefaultsAtExecution();
    std::cout << "4\n"; managementDiagnosticsPreserveStatus();
    std::cout << "5\n"; singleNodeUpstreamValidity();
    std::cout << "6\n"; stopWakesReceiverWait(argv[1]);
    std::cout << "7\n"; branchesOverlapAndJoin();
    std::cout << "8\n"; failureReplacesOldValueAndManualUsesCache();
    std::cout << "9\n"; initializationSuppressionRetryAndReset();
    std::cout << "10\n"; stopDrainsCommittedFlowsAndFreezesConfiguration();
    std::cout << "11\n"; receiverPrecheckRejectsUnscheduledSources(argv[1]);
    std::cout << "12\n"; singleReceiverResolvesAllValueTypes(argv[1]);
    std::cout << "13\n"; receiverConsumesFailures();
    std::cout << "14\n"; hostBindingReceiverContract();
    std::cout << "15\n"; executionDiagnostics();
    std::cout << "16\n"; managementWaitsForActiveInvocation();
    std::cout << "17\n"; executionMetricsAndTimingSeparation();
    std::cout << "18\n"; timingRecordedOnFailure();
    std::cout << "19\n"; crossRoundPythonMetricIsolation();
    std::cout << "20\n"; businessNegativeIsNotCancellation();
    std::cout << "21\n"; authorContractErrorPassesThroughBusinessBoundary();
    std::cout << "22\n"; activityEventsFollowExecution();
    std::cout << "23\n"; missingPluginFillsStatusWithoutExecution();
    std::cout << "24\n"; upstreamInitAndTrainBindingsReinitializeAndReuse();
    std::cout << "25\n"; unconnectedUpstreamStatusDefaultsToZero();
    std::cout << "runtime contracts passed\n";
    return 0;
}
catch (const std::exception &e)
{
    std::cerr << "CAUGHT EXCEPTION: " << e.what() << std::endl;
    return 1;
}
