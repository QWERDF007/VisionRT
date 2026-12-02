#include "core/ToolRegistry.h"

#include "core/DefinitionJson.h"
#include "core/ToolPackage.h"

#include <algorithm>

namespace visionrt {
namespace {
std::string pathText(const std::filesystem::path &path)
{
    const auto text = path.generic_u8string();
    return {reinterpret_cast<const char *>(text.data()), text.size()};
}

void align(const ToolDefinition &definition, const ToolDefinition &contract)
{
    if (definition.kind != contract.kind || definition.nameEn != contract.nameEn)
        throw ContractError("C++ 工具种类或名称与注册合同不一致：" + definition.nameEn);
    const auto portsMatch = [](const auto &actual, const auto &expected, PortStage stage, const char *direction)
    {
        const auto business = [stage](const auto &port)
        {
            return !isReservedPort(stage, port.id);
        };
        if (std::count_if(actual.begin(), actual.end(), business)
            != std::count_if(expected.begin(), expected.end(), business))
            throw ContractError(std::string("C++ 合同端口数量不一致：") + direction);
        for (const auto &port : actual)
        {
            if (!business(port))
                continue;
            const auto other
                = std::find_if(expected.begin(), expected.end(), [&](const auto &item) { return item.id == port.id; });
            if (other == expected.end() || !compatible(port.type, other->type))
                throw ContractError(std::string("C++ 合同端口不一致：") + direction + "." + portLabel(port.id));
        }
    };
    portsMatch(definition.initParams, contract.initParams, PortStage::Init, "init_params");
    portsMatch(definition.inputs, contract.inputs, PortStage::Inputs, "inputs");
    portsMatch(definition.outputs, contract.outputs, PortStage::Outputs, "outputs");
}

} // namespace

ToolDefinition parseDefinition(const std::filesystem::path &path, bool builtin)
{
    return parseToolDefinitionFile(path, {builtin ? ToolOrigin::Builtin : ToolOrigin::Custom, {}});
}

ToolStatus ToolRegistry::add(const ToolFactoryDescriptor &descriptor) noexcept
{
    if (!registrationStatus_)
        return registrationStatus_;
    try
    {
        if (!descriptor.tool_id || isBlankMessage(descriptor.tool_id))
            registrationStatus_ = makeStatus(ErrorCode::InvalidArgument, "工具工厂 ID 不能为空");
        else if (!descriptor.create || !descriptor.destroy)
            registrationStatus_
                = makeStatus(ErrorCode::InvalidArgument, "工具工厂函数不完整：" + std::string(descriptor.tool_id));
        else
        {
            EasyTouchCapabilities caps;
            const auto            extension = descriptor.easy_touch;
            if (extension.create)
            {
                ToolStatus                                               status;
                std::unique_ptr<IEasyTouch, decltype(extension.destroy)> helper(extension.create(&status),
                                                                                extension.destroy);
                if (!helper)
                    return registrationStatus_ = status;
                caps = helper->capabilities();
            }
            if (!nativeFactories_
                     .emplace(descriptor.tool_id, NativeFactory{descriptor.create, descriptor.destroy, extension, caps})
                     .second)
                registrationStatus_
                    = makeStatus(ErrorCode::InvalidArgument, "工具工厂 ID 重复：" + std::string(descriptor.tool_id));
        }
    }
    catch (const std::exception &error)
    {
        registrationStatus_ = makeStatus(ErrorCode::Internal, "工具工厂注册失败", error.what());
    }
    catch (...)
    {
        registrationStatus_ = makeStatus(ErrorCode::Internal, "工具工厂注册发生未知异常");
    }
    return registrationStatus_;
}

void ToolRegistry::registerPackage(const ToolsPackage &package)
{
    std::vector<ToolDefinition>                     definitions;
    std::map<std::string, std::size_t, std::less<>> index;
    for (const auto &tool : package.tools)
    {
        auto definition = tool.definition;
        normalizeToolDefinition(definition);
        validateToolDefinition(definition);
        validateContract(definition);
        if (!index.emplace(definition.nameEn, definitions.size()).second)
            throw ContractError("工具包内 name_en 重复：" + definition.nameEn);
        definitions.push_back(std::move(definition));
    }
    if (nativeProvider_)
        nativeProvider_->registerPackage(package);
    definitions_ = std::move(definitions);
    index_       = std::move(index);
    python_.clear();
}

void ToolRegistry::loadNativeImplementations() const
{
    if (!nativeProvider_)
        return;
    std::vector<std::string_view> toolIds;
    for (const auto &definition : definitions_)
        if (definition.kind == ToolKind::Cpp && !cpp_.contains(definition.nameEn))
            toolIds.push_back(definition.nameEn);
    nativeProvider_->loadImplementations(toolIds);
}

void ToolRegistry::addDefinition(ToolDefinition definition)
{
    normalizeToolDefinition(definition);
    validateToolDefinition(definition);
    if (const auto *previous = find(definition.nameEn))
        throw ContractError("name_en 重复：" + definition.nameEn + "，声明位于 " + pathText(previous->definitionPath)
                            + " 和 " + pathText(definition.definitionPath));
    validateContract(definition);
    const auto index = definitions_.size();
    const auto id    = definition.nameEn;
    definitions_.push_back(std::move(definition));
    index_.emplace(id, index);
}

void ToolRegistry::replaceDefinition(ToolDefinition definition)
{
    const auto existing = index_.find(definition.nameEn);
    if (existing == index_.end())
    {
        addDefinition(std::move(definition));
        return;
    }
    normalizeToolDefinition(definition);
    validateToolDefinition(definition);
    validateContract(definition);
    definitions_[existing->second] = std::move(definition);
    python_.erase(existing->first);
}

void ToolRegistry::registerCpp(ToolDefinition contract, ToolFactory factory, AssistFactory assist)
{
    if (!factory || contract.kind != ToolKind::Cpp)
        throw ContractError("C++ 工厂注册无效：需要 cpp 工具种类和非空工厂");
    normalizeToolDefinition(contract);
    validateToolDefinition(contract);
    const auto id = contract.nameEn;
    if (cpp_.contains(id))
        throw ContractError("C++ 工厂 name_en 重复：" + id);
    if (const auto *definition = find(id))
        align(*definition, contract);
    const auto caps = assist ? assist()->capabilities() : EasyTouchCapabilities{};
    cpp_.emplace(id, CppImplementation{std::move(contract), std::move(factory), std::move(assist), caps});
}

EasyTouchCapabilities ToolRegistry::easyTouchCapabilities(std::string_view id) const
{
    if (auto it = cpp_.find(id); it != cpp_.end())
        return it->second.capabilities;
    return nativeProvider_ ? nativeProvider_->easyTouchCapabilities(id) : EasyTouchCapabilities{};
}

std::unique_ptr<IEasyTouch> ToolRegistry::createEasyTouch(std::string_view id) const
{
    if (auto it = cpp_.find(id); it != cpp_.end())
        return it->second.assist();
    return nativeProvider_->createEasyTouch(id);
}

void ToolRegistry::validateContract(const ToolDefinition &definition) const
{
    if (definition.kind == ToolKind::Cpp)
    {
        const auto implementation = cpp_.find(definition.nameEn);
        if (implementation != cpp_.end())
            align(definition, implementation->second.contract);
    }
}

void ToolRegistry::setPythonImplementation(std::string toolId, ToolFactory factory, ToolStatus status)
{
    const auto *definition = find(toolId);
    if (!definition || (definition->kind != ToolKind::PythonFunction && definition->kind != ToolKind::PythonClass))
        throw ContractError("注册 Python 实现需要已加载的 Python 工具声明：" + toolId);
    std::shared_ptr<PythonLoadState> loadState;
    PythonFactoryResolver            resolve;
    if (const auto *pyFunctor = factory.target<PythonFactoryFunctor>())
    {
        loadState = pyFunctor->loadState;
        resolve   = pyFunctor->resolve;
    }
    if (!loadState)
        loadState = std::make_shared<PythonLoadState>(std::move(status));
    python_.insert_or_assign(std::move(toolId),
                             PythonImplementation{std::move(factory), std::move(resolve), std::move(loadState)});
}

void ToolRegistry::registerHostBinding(std::string bindingName, HostBindingFactory factory)
{
    if (bindingName.empty() || !factory)
        throw ContractError("宿主绑定注册无效：名称和工厂不能为空");
    hostBindingExecutors_[std::move(bindingName)] = std::move(factory);
}

const ToolDefinition *ToolRegistry::find(std::string_view id) const
{
    const auto found = index_.find(id);
    return found == index_.end() ? nullptr : &definitions_[found->second];
}

Availability ToolRegistry::availability(std::string_view id) const
{
    const auto *definition = find(id);
    if (!definition)
        return {
            ToolAvailability::DefinitionMissing,
            makeStatus(ErrorCode::ToolMissing, "工具定义缺失：" + std::string(id))
        };
    if (definition->kind == ToolKind::Host)
    {
        const auto &bindingName = definition->hostBinding;
        if (hostBindingExecutors_.contains(bindingName))
        {
            return {ToolAvailability::Available, {}};
        }
        return {
            ToolAvailability::ImplementationUnavailable,
            makeStatus(ErrorCode::ResourceUnavailable, "宿主绑定未注册：" + bindingName)
        };
    }
    if (definition->kind == ToolKind::Cpp)
    {
        if (cpp_.contains(definition->nameEn))
            return {ToolAvailability::Available, {}};
        if (nativeProvider_)
            return nativeProvider_->availability(definition->nameEn);
        return {
            ToolAvailability::ImplementationUnavailable,
            makeStatus(ErrorCode::ResourceUnavailable, "C++ 实现不可用：" + definition->nameEn,
                       pathText(definition->definitionPath))
        };
    }
    const auto implementation = python_.find(id);
    if (implementation != python_.end())
    {
        if (implementation->second.loadState)
        {
            const auto snap = implementation->second.loadState->snapshot();
            if (!snap.status)
                return {ToolAvailability::ImplementationUnavailable, snap.status};
            if (implementation->second.factory && snap.status)
                return {ToolAvailability::Available, {}};
        }
    }
    return {
        ToolAvailability::ImplementationUnavailable,
        makeStatus(ErrorCode::PythonUnavailable, "Python 实现尚未加载：" + std::string(id))
    };
}

std::unique_ptr<IToolInstance> ToolRegistry::create(std::string_view id, const HostToolContext &host) const
{
    const auto *definition = find(id);
    if (!definition)
        throw RegistryError(ToolAvailability::DefinitionMissing, availability(id).status);
    return create(*definition, host);
}

std::unique_ptr<IToolInstance> ToolRegistry::create(const ToolDefinition &definition,
                                                    const HostToolContext &host) const
{
    const std::string_view id    = definition.nameEn;
    const auto             state = availability(id);
    if (state.state != ToolAvailability::Available)
        throw RegistryError(state.state, state.status);
    for (const auto &port : definition.outputs)
        if (port.typeFrom)
            throw ContractError("工具输出类型尚未解析：" + definition.nameEn + "." + portLabel(port.id));
    if (definition.kind == ToolKind::Host)
    {
        const auto execIt = hostBindingExecutors_.find(definition.hostBinding);
        if (execIt != hostBindingExecutors_.end() && execIt->second)
        {
            auto instance = execIt->second(definition, host);
            if (!instance)
                throw RegistryError(ToolAvailability::ImplementationUnavailable,
                                    "宿主绑定工厂返回空实例：" + std::string(id));
            return instance;
        }
        throw RegistryError(ToolAvailability::ImplementationUnavailable, "宿主绑定未注册：" + definition.hostBinding);
    }
    if (definition.kind == ToolKind::Cpp)
    {
        const auto it = cpp_.find(definition.nameEn);
        if (it != cpp_.end() && it->second.factory)
        {
            auto instance = it->second.factory();
            if (!instance)
                throw RegistryError(ToolAvailability::ImplementationUnavailable,
                                    "工具工厂返回空实例：" + std::string(id));
            return instance;
        }
        if (nativeProvider_)
            return nativeProvider_->createAdapter(definition.nameEn);
    }
    const auto it = python_.find(id);
    if (it == python_.end() || !it->second.factory)
        throw RegistryError(ToolAvailability::ImplementationUnavailable,
                            makeStatus(ErrorCode::PythonUnavailable, "Python 实现尚未加载：" + std::string(id)));
    try
    {
        // A node contract adds ports the packaged declaration cannot state, so the instance is
        // built from the contract being created rather than from the registered declaration.
        auto instance = it->second.resolve ? it->second.resolve(definition)() : it->second.factory();
        if (!instance)
            throw RegistryError(ToolAvailability::ImplementationUnavailable,
                                makeStatus(ErrorCode::ResourceUnavailable, "工具工厂返回空实例：" + std::string(id)));
        return instance;
    }
    catch (const RegistryError &error)
    {
        if (it->second.loadState && error.reason == ToolAvailability::ImplementationUnavailable)
            it->second.loadState->update(error.status);
        throw;
    }
}

} // namespace visionrt
