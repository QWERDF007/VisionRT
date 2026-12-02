#include "plugins/PluginLoader.h"
#include "LoadedModule.h"

#include "core/JsonFields.h"
#include "core/ToolPaths.h"

#include <algorithm>
#include <set>

#ifndef NOMINMAX
#    define NOMINMAX
#endif

#ifdef _WIN32
#    ifndef WIN32_LEAN_AND_MEAN
#        define WIN32_LEAN_AND_MEAN
#    endif
#    include <windows.h>
#else
#    include <QLibrary>
#endif

namespace visionrt {
namespace {

bool isPackageLibraryName(const std::filesystem::path &path)
{
    const auto name = path.filename().string();
#ifdef _WIN32
    return name == "visiontools.dll";
#elif defined(__APPLE__)
    return name == "libvisiontools.dylib" || name == "visiontools.dylib";
#else
    return name == "libvisiontools.so" || name == "visiontools.so";
#endif
}

struct SharedLibraryLoader
{
    std::unique_ptr<LoadedModule> owned = std::make_unique<LoadedModule>();

    bool open(const std::filesystem::path &libraryPath, ToolStatus &status)
    {
        if (!std::filesystem::exists(libraryPath))
        {
            status = makeStatus(ErrorCode::PluginLoadFailed, "模块库文件不存在：" + libraryPath.string());
            return false;
        }
#ifdef _WIN32
        static const DWORD directoryPolicyError = []
        {
            return SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS) ? ERROR_SUCCESS : GetLastError();
        }();
        if (directoryPolicyError != ERROR_SUCCESS)
        {
            status = makeStatus(ErrorCode::PluginLoadFailed,
                                "无法配置运行时 DLL 搜索目录（Win32 错误：" + std::to_string(directoryPolicyError)
                                    + "）");
            return false;
        }
        const auto absPath = std::filesystem::absolute(libraryPath).lexically_normal();
        owned->directory.reset(AddDllDirectory(absPath.parent_path().wstring().c_str()));
        if (!owned->directory)
        {
            const DWORD error = GetLastError();
            status = makeStatus(ErrorCode::PluginLoadFailed,
                                "无法注册运行时 DLL 目录 " + libraryPath.parent_path().string()
                                    + "（Win32 错误：" + std::to_string(error) + "）");
            return false;
        }
        DWORD      oldErrorMode = 0;
        const BOOL modeSet      = SetThreadErrorMode(SEM_FAILCRITICALERRORS, &oldErrorMode);
        HMODULE    handle       = LoadLibraryExW(absPath.wstring().c_str(), nullptr,
                                                 LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        const DWORD loadError   = handle ? 0 : GetLastError();
        if (modeSet)
            SetThreadErrorMode(oldErrorMode, nullptr);
        if (!handle)
        {
            status = makeStatus(ErrorCode::PluginLoadFailed,
                                "无法加载动态库 " + libraryPath.string() + "（Win32 错误：" + std::to_string(loadError)
                                    + "）");
            return false;
        }
        owned->handle = handle;
#else
        auto       lib      = std::make_shared<QLibrary>(QString::fromStdString(libraryPath.string()));
        const bool loadedOk = lib->load();
        if (!loadedOk)
        {
            status = makeStatus(ErrorCode::PluginLoadFailed, "无法加载动态库 " + libraryPath.string(),
                                lib->errorString().toStdString());
            return false;
        }
        owned->library = std::move(lib);
#endif
        return true;
    }

    template<typename Fn>
    Fn resolve(const char *symbolName) const
    {
#ifdef _WIN32
        return reinterpret_cast<Fn>(GetProcAddress(owned->handle, symbolName));
#else
        return reinterpret_cast<Fn>(owned->library->resolve(symbolName));
#endif
    }
};

} // namespace

std::filesystem::path PluginLoader::findPackageLibrary(const ToolsPackage &package)
{
    for (const auto &relative : package.index.runtimeFiles)
    {
        const auto candidate = resolveToolPath(package.root, json::relativePath(relative, "runtime_files"));
        if (isPackageLibraryName(candidate) && std::filesystem::is_regular_file(candidate))
            return candidate;
    }
#ifdef _WIN32
    const auto fallback = package.root / "bin" / "visiontools.dll";
#elif defined(__APPLE__)
    const auto fallback = package.root / "bin" / "libvisiontools.dylib";
#else
    const auto fallback = package.root / "bin" / "libvisiontools.so";
#endif
    if (std::filesystem::is_regular_file(fallback))
        return fallback;
    return {};
}

std::optional<PackageMetadata> PluginLoader::probePackageInfo(const ToolsPackage &package, ToolStatus *status)
{
    const auto libraryPath = findPackageLibrary(package);
    if (libraryPath.empty())
    {
        if (status)
            *status = makeStatus(ErrorCode::NotFound, "工具包未包含 visiontools 总库");
        return std::nullopt;
    }
    return probePackageLibrary(libraryPath, status);
}

std::optional<PackageMetadata> PluginLoader::probePackageLibrary(const std::filesystem::path &libraryPath,
                                                                   ToolStatus                  *status)
{
    ToolStatus          local;
    SharedLibraryLoader loader;
    if (!loader.open(libraryPath, local))
    {
        if (status)
            *status = local;
        return std::nullopt;
    }

    using PackageApiFn = const PackageApi *(VT_CALL *)() noexcept;
    const auto apiFunc = loader.resolve<PackageApiFn>("visiontoolsPackageApi");
    if (!apiFunc)
    {
        if (status)
            *status = makeStatus(ErrorCode::PluginLoadFailed,
                                 "动态库缺少入口符号 visiontoolsPackageApi：" + libraryPath.string());
        return std::nullopt;
    }

    const auto *api = apiFunc();
    if (!api)
    {
        if (status)
            *status = makeStatus(ErrorCode::PluginLoadFailed,
                                 "visiontoolsPackageApi() 返回空：" + libraryPath.string());
        return std::nullopt;
    }
    if (api->abi_major != PACKAGE_ABI_MAJOR)
    {
        if (status)
            *status = makeStatus(ErrorCode::PluginLoadFailed,
                                 "PackageApi 主版本不匹配（期望 " + std::to_string(PACKAGE_ABI_MAJOR) + "，实际 "
                                     + std::to_string(api->abi_major) + "）：" + libraryPath.string());
        return std::nullopt;
    }
    if (api->struct_bytes < sizeof(PackageApi) || !api->version_info)
    {
        if (status)
            *status = makeStatus(ErrorCode::PluginLoadFailed, "PackageApi 结构体大小或版本函数无效");
        return std::nullopt;
    }

    const auto *version = api->version_info();
    if (!version || version->struct_bytes < sizeof(ComponentVersionInfo))
    {
        if (status)
            *status = makeStatus(ErrorCode::PluginLoadFailed, "ComponentVersionInfo 元数据无效");
        return std::nullopt;
    }

    PackageMetadata result;
    result.buildInfo.version        = version->version ? version->version : "";
    result.buildInfo.commit         = version->commit ? version->commit : "";
    result.buildInfo.built_at_epoch = version->built_at_epoch;

    if (api->capability_count && api->capability_at)
    {
        const auto count = api->capability_count();
        result.capabilities.reserve(count);
        for (std::size_t i = 0; i < count; ++i)
        {
            const auto cap = api->capability_at(i);
            if (cap.key && cap.value)
                result.capabilities.emplace_back(cap.key, cap.value);
        }
    }

    if (status)
        *status = {};
    return result;
}

void PluginLoader::registerModule(std::string toolId, std::filesystem::path libraryPath)
{
    if (!libraryPath.empty())
        libraryPath = std::filesystem::absolute(libraryPath).lexically_normal();
    std::lock_guard lock(mutex_);
    failures_.clear();
    index_[std::move(toolId)] = std::move(libraryPath);
}

void PluginLoader::registerPackage(const ToolsPackage &package)
{
    std::map<std::string, std::filesystem::path, std::less<>> index;
    for (const auto &tool : package.tools)
    {
        if (tool.moduleLibrary.empty())
            continue;
        const auto path     = std::filesystem::absolute(tool.moduleLibrary).lexically_normal();
        const auto inserted = index.emplace(tool.definition.nameEn, path);
        // Two modules claiming one factory name would make the second tool silently
        // load the wrong library, so the combination is rejected instead (D-04).
        if (!inserted.second && inserted.first->second != path)
            throw ContractError("name_en '" + tool.definition.nameEn + "' is provided by two different modules: "
                                + inserted.first->second.string() + " and " + tool.moduleLibrary.string());
    }
    std::lock_guard lock(mutex_);
    failures_.clear();
    index_ = std::move(index);
}

void PluginLoader::loadImplementations(std::span<const std::string_view> toolIds)
{
    std::set<std::filesystem::path> paths;
    for (const auto toolId : toolIds)
    {
        const auto path = resolveModulePath(toolId);
        if (!path.empty())
            paths.insert(path);
    }
    for (const auto &path : paths)
    {
        ToolStatus status;
        loadModule(path, status);
    }
}

std::filesystem::path PluginLoader::resolveModulePath(std::string_view toolId) const
{
    std::lock_guard lock(mutex_);
    const auto      it = index_.find(toolId);
    return it == index_.end() ? std::filesystem::path{} : it->second;
}

Availability PluginLoader::availability(std::string_view toolId) const
{
    std::unique_lock lock(mutex_);
    const auto       entry = index_.find(toolId);
    if (entry == index_.end() || entry->second.empty())
        return {
            ToolAvailability::ImplementationUnavailable,
            makeStatus(ErrorCode::DataInvalid, "工具未关联模块：" + std::string(toolId))
        };
    const auto path = entry->second;
    if (const auto loaded = loadedModules_.find(path); loaded != loadedModules_.end())
    {
        if (loaded->second->registry.nativeFactories().contains(toolId))
            return {ToolAvailability::Available, {}};
        return {
            ToolAvailability::ImplementationUnavailable,
            makeStatus(ErrorCode::NotFound, "指定模块未注册工具工厂：" + std::string(toolId),
                       json::pathText(path).toStdString())
        };
    }
    if (const auto failure = failures_.find(path); failure != failures_.end())
        return {ToolAvailability::ImplementationUnavailable, failure->second};
    lock.unlock();
    std::error_code error;
    if (!std::filesystem::is_regular_file(path, error))
        return {
            ToolAvailability::ImplementationUnavailable,
            makeStatus(ErrorCode::PluginLoadFailed, "模块库文件不可用：" + std::string(toolId),
                       json::pathText(path).toStdString() + (error ? ": " + error.message() : ""))
        };
    return {
        ToolAvailability::ImplementationNotLoaded,
        makeStatus(ErrorCode::FailedPrecondition, "模块尚未加载：" + std::string(toolId))
    };
}

std::shared_ptr<const LoadedModule> PluginLoader::loadModule(const std::filesystem::path &libraryPath,
                                                             ToolStatus                  &status)
{
    if (libraryPath.empty())
    {
        status = makeStatus(ErrorCode::InvalidArgument, "模块库路径为空");
        return nullptr;
    }
    const auto       key = std::filesystem::absolute(libraryPath).lexically_normal();
    std::unique_lock lock(mutex_);
    for (;;)
    {
        if (const auto found = loadedModules_.find(key); found != loadedModules_.end())
        {
            status = {};
            return found->second;
        }
        if (const auto failed = failures_.find(key); failed != failures_.end())
        {
            status = failed->second;
            return nullptr;
        }
        const auto pending = loading_.find(key);
        if (pending == loading_.end())
        {
            loading_.emplace(key, PendingLoad{std::this_thread::get_id()});
            break;
        }
        if (pending->second.owner == std::this_thread::get_id())
        {
            // Loading the same library from its own callback is a re-entrancy problem, not a
            // missing file: Busy tells the caller to wait instead of repairing the package.
            status = makeStatus(ErrorCode::Busy, "检测到同路径模块重入加载：" + key.string());
            return nullptr;
        }
        loadedChanged_.wait(lock);
    }
    lock.unlock();

    ToolStatus                    local;
    std::shared_ptr<LoadedModule> module;
    // A module rejected after it was opened must outlive the mutex: its destructor unloads the
    // library, and module finalizers may call back into the loader.
    std::shared_ptr<LoadedModule> rejectedModule;
    try
    {
        module = loadModuleFile(key, local);
    }
    catch (const std::exception &error)
    {
        local = makeStatus(ErrorCode::PluginLoadFailed, "模块加载异常", error.what());
    }
    catch (...)
    {
        local = makeStatus(ErrorCode::PluginLoadFailed, "模块加载发生未知异常");
    }

    lock.lock();
    loading_.erase(key);
    if (module)
    {
        for (const auto &[path, active] : loadedModules_)
        {
            const bool referenced
                = std::any_of(index_.begin(), index_.end(), [&](const auto &entry) { return entry.second == path; });
            if (!referenced)
                continue;
            for (const auto &[id, factory] : module->registry.nativeFactories())
            {
                if (active->registry.nativeFactories().contains(id))
                {
                    local = makeStatus(ErrorCode::PluginLoadFailed, "不同模块注册了重复的工具工厂 ID：" + id);
                    break;
                }
            }
            if (!local)
                break;
        }
    }
    if (!local && module)
        rejectedModule = std::move(module);
    if (module)
    {
        loadedModules_[key] = module;
        status              = {};
    }
    else
    {
        failures_[key] = local;
        status         = local;
    }
    loadedChanged_.notify_all();
    lock.unlock();
    // Destroying the rejected module unloads its library, so it happens after the mutex is
    // released: module finalizers are foreign code and may call back into the loader.
    rejectedModule.reset();
    return module;
}

std::shared_ptr<LoadedModule> PluginLoader::loadModuleFile(const std::filesystem::path &libraryPath, ToolStatus &status)
{
    SharedLibraryLoader loader;
    if (!loader.open(libraryPath, status))
        return nullptr;

    using ModuleApiFn = const ModuleApi *(VT_CALL *)() noexcept;
    const auto apiFunc = loader.resolve<ModuleApiFn>("visiontoolsModuleApi");
    if (!apiFunc)
    {
        status = makeStatus(ErrorCode::PluginLoadFailed,
                            "动态库缺少入口符号 visiontoolsModuleApi：" + libraryPath.string());
        return nullptr;
    }

    std::shared_ptr<LoadedModule> loaded = std::move(loader.owned);
    const auto                   *api    = apiFunc();
    if (!api)
    {
        status = makeStatus(ErrorCode::PluginLoadFailed, "visiontoolsModuleApi() 返回空：" + libraryPath.string());
        return nullptr;
    }

    if (api->abi_major != MODULE_ABI_MAJOR)
    {
        status = makeStatus(ErrorCode::PluginLoadFailed,
                            "模块 ABI 主版本不匹配（期望 " + std::to_string(MODULE_ABI_MAJOR) + "，实际 "
                                + std::to_string(api->abi_major) + "）：" + libraryPath.string());
        return nullptr;
    }

    if (api->struct_bytes < sizeof(ModuleApi))
    {
        status = makeStatus(ErrorCode::PluginLoadFailed, "ModuleApi 结构体大小不匹配");
        return nullptr;
    }

    if (!api->register_tools)
    {
        status = makeStatus(ErrorCode::PluginLoadFailed, "ModuleApi 缺少工具注册函数");
        return nullptr;
    }
    status = api->register_tools(loaded->registry);
    if (!loaded->registry.registrationStatus())
        status = loaded->registry.registrationStatus();
    if (!status)
        return nullptr;
    loaded->path = libraryPath;
    status       = {};
    return loaded;
}

std::unique_ptr<IToolInstance> PluginLoader::createAdapter(std::string_view toolId)
{
    const auto path = resolveModulePath(toolId);
    ToolStatus status;
    auto       module = loadModule(path, status);
    if (!module)
        throw RegistryError(ToolAvailability::ImplementationUnavailable, std::move(status));
    return std::make_unique<DomainToolAdapter>(std::move(module), std::string(toolId));
}

std::size_t PluginLoader::loadedModuleCount() const
{
    std::lock_guard lock(mutex_);
    return loadedModules_.size();
}

DomainToolAdapter::DomainToolAdapter(std::shared_ptr<const LoadedModule> module, std::string toolId)
    : toolId_(std::move(toolId))
    , module_(std::move(module))
{
    const auto found = module_->registry.nativeFactories().find(toolId_);
    if (found == module_->registry.nativeFactories().end())
        throw RegistryError(
            ToolAvailability::ImplementationUnavailable,
            makeStatus(ErrorCode::NotFound, "指定模块未注册工具工厂：" + toolId_,
                       json::pathText(module_->path).toStdString()));
    factory_ = &found->second;
    ToolStatus createStatus;
    raw_ = factory_->create(&createStatus);
    if (!raw_ || !createStatus)
    {
        if (createStatus)
            createStatus = makeStatus(ErrorCode::PluginLoadFailed, "模块创建返回空实例：" + toolId_);
        release();
        throw RegistryError(ToolAvailability::ImplementationUnavailable, std::move(createStatus));
    }
}

DomainToolAdapter::~DomainToolAdapter()
{
    release();
}

ToolStatus DomainToolAdapter::initialize(const ToolConfiguration &initParams)
{
    if (!failureStatus_)
        return failureStatus_;
    if (!raw_ || initialized_)
        return makeStatus(ErrorCode::FailedPrecondition, "工具实例已释放或已初始化：" + toolId_);

    ToolStatus status;
    origin_ = DiagnosticOrigin::System;
    try
    {
        status = raw_->initialize(initParams);
        origin_ = DiagnosticOrigin::Tool;
    }
    catch (const std::exception &error)
    {
        status = makeStatus(ErrorCode::Internal, "工具初始化异常", error.what());
    }
    catch (...)
    {
        status = makeStatus(ErrorCode::Internal, "工具初始化发生未知异常");
    }

    if (!status)
    {
        failureStatus_ = status;
        return failureStatus_;
    }

    initialized_ = true;
    return status;
}

ToolResult DomainToolAdapter::execute(const Values &inputs)
{
    if (!raw_ || !initialized_)
    {
        const auto status
            = failureStatus_.code != 0
                  ? failureStatus_
                  : makeStatus(ErrorCode::FailedPrecondition, "工具实例尚未初始化，不能执行：" + toolId_);
        // A node that cannot be executed has no tool answer; the framework reports it as a
        // diagnostic instead of inventing output values.
        throw ContractError(status.detail.empty() ? status.message : status.message + "：" + status.detail);
    }
    // A plugin that throws never produced a complete output set, so the exception is the honest
    // report and the host turns it into a framework diagnostic.
    auto        result     = raw_->execute(inputs);
    const Owner dependency = std::const_pointer_cast<LoadedModule>(module_);
    for (auto &[id, value] : result.outputs) value = retainValue(value, dependency);
    return result;
}

ToolResult DomainToolAdapter::train(const Values &parameters)
{
    if (!raw_) throw ContractError("工具实例已释放");
    auto result = raw_->train(parameters);
    const Owner dependency = std::const_pointer_cast<LoadedModule>(module_);
    for (auto &[id, value] : result.outputs) value = retainValue(value, dependency);
    return result;
}

namespace {
class DomainEasyTouch final : public IEasyTouch
{
public:
    DomainEasyTouch(std::shared_ptr<const LoadedModule> module, const EasyTouchFactory &factory)
        : module_(std::move(module))
        , helper_(nullptr, factory.destroy)
    {
        ToolStatus status;
        helper_.reset(factory.create(&status));
        if (!helper_)
            throw RegistryError(ToolAvailability::ImplementationUnavailable, status);
    }

    EasyTouchCapabilities capabilities() const override
    {
        return helper_->capabilities();
    }

    EasyTouchPreview hover(const EasyTouchRequest &request) override
    {
        auto        result = helper_->hover(request);
        const Owner owner  = std::const_pointer_cast<LoadedModule>(module_);
        for (auto &layer : result.overlays)
        {
            layer.directions = layer.directions.retainedBy(owner);
            layer.frames     = layer.frames.retainedBy(owner);
        }
        return result;
    }

    EasyTouchCommit click(const EasyTouchRequest &request) override
    {
        auto        result = helper_->click(request);
        const Owner owner  = std::const_pointer_cast<LoadedModule>(module_);
        for (auto &s : result.suggestions) s.value = retainValue(s.value, owner);
        return result;
    }

private:
    std::shared_ptr<const LoadedModule>                              module_;
    std::unique_ptr<IEasyTouch, decltype(EasyTouchFactory::destroy)> helper_;
};
} // namespace

EasyTouchCapabilities PluginLoader::easyTouchCapabilities(std::string_view id) const
{
    std::lock_guard lock(mutex_);
    auto            entry = index_.find(id);
    if (entry == index_.end())
        return {};
    auto loaded = loadedModules_.find(entry->second);
    if (loaded == loadedModules_.end())
        return {};
    const auto &factories = loaded->second->registry.nativeFactories();
    auto        factory   = factories.find(id);
    return factory == factories.end() ? EasyTouchCapabilities{} : factory->second.capabilities;
}

std::unique_ptr<IEasyTouch> PluginLoader::createEasyTouch(std::string_view id)
{
    std::shared_ptr<const LoadedModule> module;
    {
        std::lock_guard lock(mutex_);
        module = loadedModules_.at(index_.at(std::string(id)));
    }
    return std::make_unique<DomainEasyTouch>(module, module->registry.nativeFactories().at(std::string(id)).easyTouch);
}

ToolStatus DomainToolAdapter::release()
{
    origin_ = DiagnosticOrigin::System;
    if (!raw_)
        return {};
    ToolStatus status;
    try
    {
        status = raw_->release();
        origin_ = DiagnosticOrigin::Tool;
    }
    catch (const std::exception &error)
    {
        // A release that throws is an internal defect: reporting it as NotFound told an operator
        // to look for a missing tool after a resource failure. The phase stays in the message.
        status = makeStatus(ErrorCode::Internal, "工具释放异常", error.what());
    }
    catch (...)
    {
        status = makeStatus(ErrorCode::Internal, "工具释放发生未知异常");
    }
    factory_->destroy(raw_);
    raw_         = nullptr;
    initialized_ = false;
    factory_     = nullptr;
    module_.reset();
    return status;
}

} // namespace visionrt
