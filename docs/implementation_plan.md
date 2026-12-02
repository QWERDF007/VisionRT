# EasyTouch 跨“宿主交互渲染引擎 + 独立扩展辅助类契约”详细实施方案

> **执行就绪说明**：本文档面向可独立接手开发的 Agent 编写，包含全部三仓精确路径、完整 C++/QML 契约签名、算法规格、边界校验条件、文件改动清单、构建同步顺序与验证命令。执行前请遵循仓库根目录 `AGENTS.md`（TDD、零历史兼容、零过度兜底、开发前期仅跑定向测试、全文本与代码禁用间隔号 `U+00B7`）。

---

## 0. 全局架构总览与铁律边界

### 0.1 涉及的三个代码仓与镜像关系

| 仓/目录 | 绝对路径 | 职责与同步约束 |
| :--- | :--- | :--- |
| **共享契约仓（主）** | `D:\Project\VisionRT\3rdparty\VisionRTContracts` | 协议枚举、`IEasyTouch`、注册描述符、`MODULE_ABI_MAJOR` 唯一修改源 |
| **共享契约仓（镜像）** | `D:\Project\VisionTools\3rdparty\VisionRTContracts` | **必须与主契约仓保持字节一致**，Phase 1 修改后立即镜像同步 |
| **工具包仓** | `D:\Project\VisionTools` | 4 款原生工具伴生 EasyTouch 辅助类、JSON 清理、算法单测与 `dist/VisionTools.zip` 打包 |
| **宿主工作台仓** | `D:\Project\VisionRT` | Core 能力校验、Plugins 适配器、Validator 校验、UI 调度/视口渲染/QML 及工作台契约测试 |

### 0.2 已与用户对齐的硬约束（严禁偏离）

1. **零 JSON 耦合**：彻底移除工具 JSON 与 `PortDefinition` 中的 `"easy_touch"` 字段；JSON 保持 `schema_version: 5`，解析器严格拒绝旧 `"easy_touch"` 键。
2. **扩展对象 + 伴生辅助类模式（Extension Object + Companion Class）**：
   - 从 `IToolInstance` 彻底移除 `easyTouch(...)`，`IToolInstance` 只保留 `initialize` / `execute` / `train` / `release`。
   - 定义独立扩展接口 `visionrt::IEasyTouch`（`capabilities()`、`hover()`、`click()`），具体工具通过类内 `using EasyTouch = XxxEasyTouch;` 挂接伴生类，`visionrt::registerClass<Tool>` 通过 C++20 Concept 自动装配到 `ToolFactoryDescriptor`，模块注册代码一行不改。
   - 移除 `SuggestionLimit`，由工具自身接收当前参数快照 `parameters`、`existingRegions` 与 `append (Ctrl)` 完成真实 `easyTouch+` 区间并集扩张与极性冲突裁决。
3. **显式运行模式不变**：处理态与训练态点击提交后，**仅原子写入 ROI/参数（训练态同步更新草稿），不自动触发 `runNode`/`runOnce`，不在参数行添加脉冲高亮或额外徽标**。
4. **Python 桥接暂不接入**：本轮不修改 `D:\Project\VisionRT\src\python_bridge`。
5. **环境与代码纪律**：
   - 任何 `python` / `cmake` / `ctest` 调用均经 `D:\Project\VisionRT\tools\build.cmd`（或 `D:\Project\VisionTools\tools\build.cmd`）执行，避免沙箱 `0xc0000022`。
   - 全部新增/修改代码、注释、文档、测试中**严禁出现间隔号 `U+00B7`**。

### 0.3 跨仓依赖与执行顺序

```mermaid
flowchart TD
    P1["Phase 1: VisionRTContracts<br/>ProtocolEnums + EasyTouch.h + Registry/Module(ABI 18) + FunctionTool<br/>同步至 VisionTools/3rdparty/VisionRTContracts"]
    P2["Phase 2: VisionRT Core / Plugins / Validator<br/>ToolDefinition 能力校验 + PluginLoader 适配 + ToolRegistry + validate_tool"]
    P3["Phase 3: VisionTools 原生工具 + 打包同步<br/>4 款伴生类 + 3 份 JSON 清理 + 单测 + 打包 VisionTools.zip 同步到 VisionRT/build"]
    P4["Phase 4: VisionRT UI / 视口 / QML<br/>AssistPreview + Color + ImageViewport/RoiOverlay + AppController + QML"]
    P5["Phase 5: 全量受影响契约测试改造与定向绿灯"]
    P6["Phase 6: 实机 VisionRT.exe 目检 + 静态检查 + docs/WORKLOG/aoci_maintain"]

    P1 --> P2 --> P3 --> P4 --> P5 --> P6
```

> **为什么 Phase 2 在 Phase 3 之前？**
> `VisionTools/tools/package_tools.py` 打包时会调用 `D:\Project\VisionRT\build\bin\visionrt_validate_tool.exe` 校验新 ABI 18 工具包与 `EasyTouchCapabilities`。先编出新版 `visionrt_validate_tool.exe`（Phase 2），再编并打包 `VisionTools`（Phase 3），最后联调 `VisionRT` UI 与工作台测试（Phase 4-5），全程零循环阻塞。

---

## Phase 1：VisionRTContracts（共享契约与扩展对象接口）

### 1.1 [MODIFY] `3rdparty/VisionRTContracts/include/visionrt/contracts/ProtocolEnums.def`

- **删除**：`SuggestionLimit` 枚举块（原第 55-59 行）。
- **新增**（放到原 `SuggestionLimit` 位置）：
  ```cpp
  VRT_ENUM_BEGIN(EasyTouchTone, int)
  VRT_ENUM_VALUE(Preview, 0)
  VRT_ENUM_VALUE(Good, 1)
  VRT_ENUM_VALUE(Warning, 2)
  VRT_ENUM_VALUE(Error, 3)
  VRT_ENUM_END(EasyTouchTone)
  VRT_ENUM_BEGIN(EasyTouchRegionAction, int)
  VRT_ENUM_VALUE(None, 0)
  VRT_ENUM_VALUE(Replace, 1)
  VRT_ENUM_VALUE(Append, 2)
  VRT_ENUM_VALUE(SetAll, 3)
  VRT_ENUM_END(EasyTouchRegionAction)
  ```
- **说明**：`D:\Project\VisionRT\tools\export_ui_enums.cpp` 与 `D:\Project\VisionTools\tools\export_protocol_enums.cpp` 均直接包含 `ProtocolEnums.def`，新增枚举将自动导出到 C++ 与 QML `VisionRT.Ui`。因 `EasyTouchCapabilities` 不走 JSON 序列化，`DeclarationNames.def` 无需添加这两项的 JSON 线名。

### 1.2 [NEW] `3rdparty/VisionRTContracts/include/visionrt/contracts/EasyTouch.h`

- 创建独立头文件（`VisionRTContracts/CMakeLists.txt` 的 `install(DIRECTORY include/ ...)` 会自动安装该头，无需改 `CMakeLists.txt`）：
  ```cpp
  #pragma once

  #include "visionrt/contracts/Affine2D.h"
  #include "visionrt/contracts/Declaration.h"
  #include "visionrt/contracts/GeometryValues.h"
  #include "visionrt/contracts/ProtocolEnums.h"
  #include "visionrt/contracts/Tool.h"

  #include <optional>
  #include <string>
  #include <vector>

  namespace visionrt {

  // Processing-stage EasyTouch declaration supplied by the tool's IEasyTouch companion.
  // When target is specified, omitted image/alignment inherit from target's port relations.
  // When target is omitted, image is required (supports pure parameter calibration or hover-only HUD).
  struct EasyTouchProcessingSpec
  {
      std::optional<PortRef> image;
      std::optional<PortRef> target;
      std::optional<PortRef> alignment;
      bool                   hover  = true;
      bool                   click  = true;
      bool                   append = false;
      bool operator==(const EasyTouchProcessingSpec &) const = default;
  };

  // Training-stage EasyTouch declaration. Uses the active training record's image directly.
  // When field is specified, dataset is required and must reference a TrainingSet port.
  struct EasyTouchTrainingSpec
  {
      std::optional<PortRef> dataset;
      std::optional<PortId>  field;
      bool                   hover  = true;
      bool                   click  = true;
      bool                   append = false;
      bool operator==(const EasyTouchTrainingSpec &) const = default;
  };

  struct EasyTouchCapabilities
  {
      std::optional<EasyTouchProcessingSpec> processing;
      std::optional<EasyTouchTrainingSpec>   training;
      bool empty() const noexcept { return !processing && !training; }
      bool operator==(const EasyTouchCapabilities &) const = default;
  };

  // One semantic visual layer in current-image coordinates.
  struct EasyTouchOverlay
  {
      EasyTouchTone     tone   = EasyTouchTone::Preview;
      bool              filled = false;
      RegionGroup       regions;
      Direction         directions;
      CoordinateFrame2D frames;

      bool empty() const noexcept
      {
          return regions.empty() && directions.images() == 0 && frames.images() == 0;
      }

      bool operator==(const EasyTouchOverlay &) const = default;
  };

  struct ParameterSuggestion
  {
      PortStage stage = PortStage::Inputs;
      PortId    port  = 0;
      PortValue value;
  };

  // Snapshot handed to IEasyTouch::hover / IEasyTouch::click.
  // image always holds a single frame (size == 1); cursor is in current image coordinates;
  // alignment maps reference coordinates -> current image coordinates (identity in Training).
  struct EasyTouchRequest
  {
      PortStage      stage       = PortStage::Inputs;
      bool           append      = false;
      PortId         targetPort  = 0; // 0 when non-ROI; Inputs port id or Training field id otherwise
      PortId         datasetPort = 0; // Train dataset port id; 0 in Processing
      int            imageIndex  = 0;
      DataRef<Image> image{Image{}};
      cv::Point2d    cursor{0.0, 0.0};
      Affine2D       alignment;
      RegionGroup    existingRegions; // all current regions on this frame/record (reference coords)
      RegionGroup    seedRegions;     // cursor-nearby subset when !append (reference coords)
      Values         parameters;      // current resolved non-heavy parameters of active stage
      Values         outputs;         // optional latest valid non-image outputs of selected node
  };

  // Hover response is strictly read-only at the type level (no suggestions or ROI mutations).
  struct EasyTouchPreview
  {
      bool                          valid = false;
      EasyTouchTone                 tone  = EasyTouchTone::Preview;
      std::string                   message;
      std::vector<EasyTouchOverlay> overlays;
  };

  // Click response carries optional ROI mutation (reference coords) and calibrated parameter values.
  struct EasyTouchCommit
  {
      bool                             valid        = false;
      EasyTouchTone                    tone         = EasyTouchTone::Preview;
      std::string                      message;
      EasyTouchRegionAction            regionAction = EasyTouchRegionAction::None;
      RegionGroup                      candidate;
      std::vector<ParameterSuggestion> suggestions;
  };

  // Extension Object interface for interactive point-and-click assistance.
  // Owned independently of IToolInstance so tools can hold lightweight per-frame caches cleanly.
  class IEasyTouch
  {
  public:
      virtual ~IEasyTouch() = default;
      virtual EasyTouchCapabilities capabilities() const = 0;
      virtual EasyTouchPreview      hover(const EasyTouchRequest &)
      {
          return {false, EasyTouchTone::Preview, {}, {}};
      }
      virtual EasyTouchCommit       click(const EasyTouchRequest &)
      {
          return {false, EasyTouchTone::Error, "不支持智能点选提交", EasyTouchRegionAction::None, {}, {}};
      }
  };

  } // namespace visionrt
  ```

### 1.3 [MODIFY] `3rdparty/VisionRTContracts/include/visionrt/contracts/Tool.h`

- **删除**：`ParameterSuggestion`、`EasyTouchRequest`、`EasyTouchResult` 结构体（原第 79-102 行）以及 `IToolInstance::easyTouch(...)` 虚方法（原第 117-120 行）。
- 保留 `IToolInstance` 四个核心方法：`initialize`、`execute`、`train`、`release`。

### 1.4 [MODIFY] `Declaration.h`、`Declaration.cpp`、`DeclarationJson.cpp`

- `Declaration.h`：从 `PortDefinition` 中删除 `bool easyTouch = false;`（原第 84 行）。
- `Declaration.cpp`：从 `PortDefinition::operator==` 删除 `&& easyTouch == other.easyTouch`（原第 17 行）。
- `DeclarationJson.cpp`：
  - 第 165 行允许字段白名单中删除 `"easy_touch"`；
  - 第 179、188 行禁用字段检查列表中删除 `"easy_touch"`；
  - 删除第 273 行 `port.easyTouch = optionalBool(item, "easy_touch", where);`；
  - 删除第 489-493 行写回 `"easy_touch"` 分支。

### 1.5 [MODIFY] `Registry.h`、`Module.h`、`FunctionTool.h`

- **`Module.h`**：将 `constexpr std::uint32_t MODULE_ABI_MAJOR = 17;` 升级为 **`18`**。
- **`Registry.h`**：包含 `"visionrt/contracts/EasyTouch.h"`，新增 `EasyTouchFactory` 并扩展 `ToolFactoryDescriptor`：
  ```cpp
  struct EasyTouchFactory
  {
      IEasyTouch *(VT_CALL *create)(ToolStatus *) noexcept = nullptr;
      void (VT_CALL *destroy)(IEasyTouch *) noexcept       = nullptr;
  };

  struct ToolFactoryDescriptor
  {
      const char *tool_id;
      IToolInstance *(VT_CALL *create)(ToolStatus *) noexcept;
      void (VT_CALL *destroy)(IToolInstance *) noexcept;
      EasyTouchFactory easy_touch{};
  };
  ```
- **`FunctionTool.h`**：
  - 在 `detail` 命名空间新增 `createEasyTouch<Helper>(ToolStatus *) noexcept`（捕获 `std::exception` 与 `...`，填 `kContractViolationStatus`）与 `destroyEasyTouch(IEasyTouch *) noexcept { delete instance; }`。
  - 新增 Concept 与辅助工厂构造：
    ```cpp
    template<class Tool>
    concept HasEasyTouch = requires { typename Tool::EasyTouch; }
        && std::is_base_of_v<IEasyTouch, typename Tool::EasyTouch>
        && std::is_default_constructible_v<typename Tool::EasyTouch>;

    template<class Helper>
        requires std::is_base_of_v<IEasyTouch, Helper> && std::is_default_constructible_v<Helper>
    constexpr EasyTouchFactory makeEasyTouchFactory() noexcept
    {
        return EasyTouchFactory{&detail::createEasyTouch<Helper>, &detail::destroyEasyTouch};
    }
    ```
  - 更新 `registerClass<Tool>`：
    ```cpp
    template<class Tool, std::size_t Size>
        requires std::is_base_of_v<IToolInstance, Tool> && std::is_default_constructible_v<Tool>
    ToolStatus registerClass(IToolRegistry &registry, const char (&toolId)[Size]) noexcept
    {
        static_assert(Size > 1, "工具 ID 不能为空");
        EasyTouchFactory easyTouch{};
        if constexpr (HasEasyTouch<Tool>)
            easyTouch = makeEasyTouchFactory<typename Tool::EasyTouch>();
        return registry.add(
            ToolFactoryDescriptor{toolId, &detail::createClass<Tool>, &detail::destroyInstance, easyTouch});
    }
    ```
  - 新增函数工具伴生类重载（零成本前瞻支持）：
    ```cpp
    template<auto Function, class EasyTouchHelper, std::size_t Size>
        requires std::is_same_v<decltype(Function), ToolResult (*)(const Values &)>
              && std::is_base_of_v<IEasyTouch, EasyTouchHelper> && std::is_default_constructible_v<EasyTouchHelper>
    ToolStatus registerFunction(IToolRegistry &registry, const char (&toolId)[Size]) noexcept
    {
        static_assert(Size > 1, "工具 ID 不能为空");
        return registry.add(ToolFactoryDescriptor{toolId, &detail::createFunction<Function>, &detail::destroyInstance,
                                                  makeEasyTouchFactory<EasyTouchHelper>()});
    }
    ```

### 1.6 [MODIFY] Contracts 契约测试与镜像同步

- `3rdparty/VisionRTContracts/tests/test_declaration_contract.cpp`：
  - 移除端口 `"easy_touch": true` 测试与断言；
  - 新增负例测试：传入含端口级 `"easy_touch": true` 的 JSON 时 `readToolDeclaration` 抛出 `ContractError`（未知字段拒绝）。
- `3rdparty/VisionRTContracts/tests/tool_registration_test.cpp`：
  - 删除第 113 行 `assert(!untrained.easyTouch({}).valid);`；
  - 新增带 `using EasyTouch = SampleEasyTouch;` 的测试工具类 `AssistedTool`，断言：
    1. `registerClass<Counter>` 注册后 `descriptor.easy_touch.create == nullptr && descriptor.easy_touch.destroy == nullptr`；
    2. `registerClass<AssistedTool>` 自动填充 `easy_touch.create != nullptr && easy_touch.destroy != nullptr`；
    3. 通过 `easy_touch.create(&status)` 创建实例，验证 `capabilities()`、`hover()`、`click()` 正常往返，并经 `easy_touch.destroy(...)` 释放。
- **同步到 `VisionTools`**：把 `D:\Project\VisionRT\3rdparty\VisionRTContracts` 中全部改动文件镜像复制到 `D:\Project\VisionTools\3rdparty\VisionRTContracts`（确保 `git diff` 完全一致）。
- **Phase 1 验证命令**：
  ```powershell
  D:\Project\VisionRT\tools\build.cmd cmake --build D:\Project\VisionRT\3rdparty\VisionRTContracts\build --config Release -j 8
  D:\Project\VisionRT\tools\build.cmd ctest --test-dir D:\Project\VisionRT\3rdparty\VisionRTContracts\build -C Release -L sdk -E test_isolated_installation --output-on-failure
  ```

---

## Phase 2：VisionRT Core / Plugins / Validator

### 2.1 [MODIFY] `src/core/include/core/ToolDefinition.h` 与 `src/core/ToolDefinition.cpp`

- `ToolDefinition.h` 引入 `"visionrt/contracts/EasyTouch.h"` 并声明：
  ```cpp
  struct ResolvedEasyTouch
  {
      PortStage              stage = PortStage::Inputs;
      std::optional<PortRef> image;       // Processing 必有值；Training 为空
      std::optional<PortRef> alignment;   // Processing 可选；Training 为空
      std::optional<PortId>  datasetPort; // Training 可选
      const PortDefinition  *targetPort = nullptr; // 可空（无 ROI 纯参数或纯悬停）
      bool                   hover  = false;
      bool                   click  = false;
      bool                   append = false;
  };

  VISIONRT_CORE_API void validateEasyTouchCapabilities(const ToolDefinition        &def,
                                                       const EasyTouchCapabilities &capabilities);

  VISIONRT_CORE_API std::optional<ResolvedEasyTouch> resolveEasyTouch(const ToolDefinition        &def,
                                                                      const EasyTouchCapabilities &capabilities,
                                                                      PortStage                    stage);
  ```
- `ToolDefinition.cpp`：
  - 删除 `validatePorts` 中 `easyTouchCount` 与 `if (port.easyTouch)` 块（原第 114、134、148、163-169 行）及 `retypePort` 中 `if (port.easyTouch)`（原第 563-567 行）。
  - 实现 `resolveEasyTouch` 与 `validateEasyTouchCapabilities`（二者共用同一套严格校验逻辑，SSOT）：
    - **通用规则**：
      - `def.visibility == ToolVisibility::Internal && !capabilities.empty()` $\to$ 抛 `ContractError`。
      - `capabilities.processing` 存在时：
        - 须满足 `hover || click`；若 `append && !click` 抛 `ContractError`。
        - 若 `target` 存在：须 `target->stage == PortStage::Inputs`，端口存在且 `isShapeType(port->type.type)`。
        - 有效 `image`：`spec.image ? spec.image : (targetPort ? targetPort->image : std::nullopt)`；若两者均显式存在且不等抛 `ContractError`。最终 `image` 必须存在，端口存在且 `type.type == Type::Image`，且阶段为 `Inputs` 或 `Outputs`（若 `targetPort` 存在，要求 `image->stage == PortStage::Inputs` 以保证编辑坐标基准一致）。
        - 有效 `alignment`：`spec.alignment ? spec.alignment : (targetPort ? targetPort->alignment : std::nullopt)`；若两者均显式存在且不等抛 `ContractError`；若存在则端口存在且 `stage == PortStage::Inputs`、`type == kAlignmentType`、`!typeFrom`。
      - `capabilities.training` 存在时：
        - 须满足 `def.trainable()`（`!def.trainParams.empty()`）。
        - 须满足 `hover || click`；若 `append && !click` 抛 `ContractError`。
        - 若 `field` 存在：`dataset` 必须存在。
        - 若 `dataset` 存在：须 `dataset->stage == PortStage::Train`，端口存在且 `type == TypeSpec{Type::TrainingSet}`；若 `field` 存在，在 `datasetPort->fields` 中查找 `id == *field`，须存在且 `isShapeType(fieldPort->type.type)`。
    - `resolveEasyTouch(def, capabilities, stage)`：
      - 若 `stage == PortStage::Inputs` 且 `capabilities.processing` 存在，调用校验后返回对应 `ResolvedEasyTouch`；
      - 若 `stage == PortStage::Train` 且 `capabilities.training` 存在，调用校验后返回对应 `ResolvedEasyTouch`；
      - 其他情况返回 `std::nullopt`。

### 2.2 [MODIFY] `src/core/include/core/NativeImplementationProvider.h`

- 引入 `"visionrt/contracts/EasyTouch.h"`，在 `NativeImplementationProvider` 增加两个虚方法：
  ```cpp
  virtual std::optional<EasyTouchCapabilities> easyTouchCapabilities(std::string_view toolId) const = 0;
  virtual std::unique_ptr<IEasyTouch>          createEasyTouchAdapter(std::string_view toolId)      = 0;
  ```

### 2.3 [MODIFY] `src/core/include/core/ToolRegistry.h` 与 `src/core/ToolRegistry.cpp`

- `ToolRegistry::NativeFactory` 扩展为：
  ```cpp
  struct NativeFactory
  {
      decltype(ToolFactoryDescriptor::create)  create;
      decltype(ToolFactoryDescriptor::destroy) destroy;
      EasyTouchFactory                         easyTouch{};
  };
  ```
- `ToolRegistry::add(const ToolFactoryDescriptor &descriptor)`：
  - 新增校验：`if (bool(descriptor.easy_touch.create) != bool(descriptor.easy_touch.destroy))` 拒绝并写入 `ErrorCode::InvalidArgument` 状态（防止半套工厂泄漏实例）。
  - 保存 `NativeFactory{descriptor.create, descriptor.destroy, descriptor.easy_touch}`。
- `ToolRegistry` 公开扩展接口（支持 DLL 插件与进程内 `registerCpp` 测试桩）：
  ```cpp
  using EasyTouchFactoryFn = std::function<std::unique_ptr<IEasyTouch>()>;

  void registerCpp(ToolDefinition contract, ToolFactory factory, EasyTouchFactoryFn easyTouch = {});
  std::optional<EasyTouchCapabilities> easyTouchCapabilities(std::string_view id) const;
  std::unique_ptr<IEasyTouch>          createEasyTouch(std::string_view id) const;
  ```
- `ToolRegistry::CppImplementation` 增加：
  ```cpp
  EasyTouchFactoryFn                   easyTouchFactory;
  std::optional<EasyTouchCapabilities> easyTouchCaps;
  ```
  - 在 `registerCpp` 中：若 `easyTouch` 非空，立即调用一次 `auto helper = easyTouch();` 取出 `caps = helper->capabilities()`，执行 `validateEasyTouchCapabilities(contract, caps)`（不合法在注册期立即失败！）并缓存到 `easyTouchCaps`。
- `ToolRegistry::easyTouchCapabilities(id)`：
  - 查找 `definition`；若 `kind == ToolKind::Cpp`：先查 `cpp_` 的 `easyTouchCaps`，再委托 `nativeProvider_->easyTouchCapabilities(id)`；其他返回 `std::nullopt`。
- `ToolRegistry::createEasyTouch(id)`：
  - 校验 `availability(id).state == ToolAvailability::Available`；
  - 若 `cpp_` 命中且 `easyTouchFactory` 非空则返回 `easyTouchFactory()`；
  - 否则若 `nativeProvider_` 非空则返回 `nativeProvider_->createEasyTouchAdapter(id)`；
  - 否则抛 `RegistryError(ToolAvailability::ImplementationUnavailable, "工具未提供智能点选实现：" + std::string(id))`。

### 2.4 [MODIFY] `src/plugins/include/plugins/PluginLoader.h` 与 `src/plugins/PluginLoader.cpp`

- `PluginLoader` 新增重写与缓存成员：
  - 公开接口：`std::optional<EasyTouchCapabilities> easyTouchCapabilities(std::string_view toolId) const override;`、`std::unique_ptr<IEasyTouch> createEasyTouchAdapter(std::string_view toolId) override;`。
  - 私有成员：`mutable std::map<std::string, std::optional<EasyTouchCapabilities>, std::less<>> easyTouchCaps_;`（在 `registerModule` 与 `registerPackage` 中与 `failures_.clear()` 同步清空）。
  - `easyTouchCapabilities(toolId)` 实现：
    1. 锁 `mutex_`，查 `easyTouchCaps_` 命中则直接返回；
    2. 查 `index_` 与 `loadedModules_`，若模块未加载或未注册该工具或 `factory.easyTouch.create == nullptr`，写入 `std::nullopt`（仅在模块已加载时缓存 `std::nullopt`，未加载时不缓存以免后续加载看不到）并返回 `std::nullopt`；
    3. 拷贝 `std::shared_ptr<const LoadedModule> module` 与 `EasyTouchFactory ef` 后**释放锁**，调用 `ef.create(&status)` 获取临时 `IEasyTouch *`，在 RAII 守卫内调用 `caps = raw->capabilities()` 并 `ef.destroy(raw)`（捕获异常时记日志并返回 `std::nullopt`）；
    4. 重新加锁写入 `easyTouchCaps_[std::string(toolId)] = caps` 并返回。
  - `createEasyTouchAdapter(toolId)` 实现：调用 `loadModule(resolveModulePath(toolId), status)` 取得 `module`，返回 `std::make_unique<DomainEasyTouchAdapter>(std::move(module), std::string(toolId))`。
- **`DomainToolAdapter`**：删除 `easyTouch(const EasyTouchRequest &)` 声明与实现。
- **`DomainEasyTouchAdapter`**（新增于 `PluginLoader.h/.cpp`）：
  ```cpp
  class VISIONRT_PLUGINS_API DomainEasyTouchAdapter final : public IEasyTouch
  {
  public:
      DomainEasyTouchAdapter(std::shared_ptr<const LoadedModule> module, std::string toolId);
      ~DomainEasyTouchAdapter() override;

      EasyTouchCapabilities capabilities() const override;
      EasyTouchPreview      hover(const EasyTouchRequest &request) override;
      EasyTouchCommit       click(const EasyTouchRequest &request) override;

  private:
      std::string                         toolId_;
      std::shared_ptr<const LoadedModule> module_;
      EasyTouchFactory                    factory_{};
      IEasyTouch                         *raw_ = nullptr;
  };
  ```
  - 构造：校验 `found->second.easyTouch.create && found->second.easyTouch.destroy`，创建 `raw_`，失败抛 `RegistryError`；
  - 析构：若 `raw_` 非空先调用 `factory_.destroy(raw_)` 置空，再 `module_.reset()`；
  - `hover(request)`：调用 `auto preview = raw_->hover(request);`，构造 `const Owner dependency = std::const_pointer_cast<LoadedModule>(module_);`，对每个 `overlay` 执行：
    ```cpp
    overlay.directions = overlay.directions.retainedBy(dependency);
    overlay.frames     = overlay.frames.retainedBy(dependency);
    ```
  - `click(request)`：调用 `auto commit = raw_->click(request);`，对每个 `suggestion` 执行 `suggestion.value = retainValue(suggestion.value, dependency);`。

### 2.5 [MODIFY] `tools/visionrt_validate_tool.cpp` 与 `tests/definition_json_contract.cpp`

- `visionrt_validate_tool.cpp`（第 83 行 `Available` 分支内）：
  ```cpp
  if (const auto caps = registry.easyTouchCapabilities(definition.nameEn))
  {
      visionrt::validateEasyTouchCapabilities(definition, *caps);
      std::cout << "EasyTouch capabilities validated: " << definition.nameEn << '\n';
  }
  ```
- `tests/definition_json_contract.cpp`：
  - 移除第 78、102 行 `regions.easyTouch` 测试；
  - 新增 `validateEasyTouchCapabilities` + `resolveEasyTouch` 的正例与负例断言（处理态继承 `image`/`alignment`、无 `target` 纯参数、纯悬停 `click=false`、训练态 `dataset+field`、`append=true && click=false` 拒绝、非形状 `target` 拒绝、`Internal` 工具拒绝）。
- **Phase 2 验证命令**（先编出新版 `visionrt_validate_tool.exe` 与 `definition_json_contract`）：
  ```powershell
  D:\Project\VisionRT\tools\build.cmd cmake --build D:\Project\VisionRT\build --config Release --target visionrt_core visionrt_plugins visionrt_validate_tool definition_json_contract -j 8
  D:\Project\VisionRT\tools\build.cmd ctest --test-dir D:\Project\VisionRT\build -C Release -R "^definition_json_contract$" --output-on-failure
  ```

---

## Phase 3：VisionTools 4 款工具伴生辅助类与工具包打包

### 3.1 [NEW] `D:\Project\VisionTools\src\common\EasyTouchCache.h`

4 款工具的 `IEasyTouch` 辅助类都需要将当前单帧图像转为 8 位灰度并缓存（避免高频鼠标悬停重复 `cvtColor`），抽一个极简仅头文件的共享类避免重复：

```cpp
#pragma once

#include "common/EdgeProfile.h"
#include "common/ImageSupport.h"

#include <opencv2/core.hpp>

#include <string_view>

namespace visiontools::common {

class GrayFrameCache
{
public:
    const cv::Mat &grayscale(const cv::Mat &source, std::string_view context)
    {
        requireSupportedImage(source, std::string(context));
        if (source.data == sourceData_ && source.rows == sourceSize_.height && source.cols == sourceSize_.width
            && source.type() == sourceType_ && !gray_.empty())
            return gray_;
        gray_       = edge::grayscale(source);
        sourceData_ = source.data;
        sourceSize_ = source.size();
        sourceType_ = source.type();
        return gray_;
    }

private:
    const unsigned char *sourceData_ = nullptr;
    cv::Size             sourceSize_{};
    int                  sourceType_ = -1;
    cv::Mat              gray_;
};

} // namespace visiontools::common
```

### 3.2 工具声明 JSON 清理（仅 3 个文件，移除旧 `"easy_touch": true`）

1. `D:\Project\VisionTools\assets\tools\builtin\测量\圆测量.json`：删除 `inputs[1]` 的 `"easy_touch": true,`。
2. `D:\Project\VisionTools\assets\tools\builtin\测量\行间距测量.json`：删除 `inputs[1]` 的 `"easy_touch": true,`。
3. `D:\Project\VisionTools\assets\tools\builtin\处理\识别\通过直边确定对齐.json`：删除 `train_params[0].fields[0]` 的 `"easy_touch": true,`。
4. `D:\Project\VisionTools\assets\tools\builtin\处理\识别\通过匹配确定对齐.json`：**零修改**。

### 3.3 工具 1：`MeasureCircle`（`CircleTool.h` / `CircleTool.cpp`）

- **`CircleTool.h`**：
  - 引入 `<visionrt/contracts/EasyTouch.h>`；
  - 声明 `class CircleEasyTouch final : public visionrt::IEasyTouch`（含 `capabilities()`、`hover()`、`click()` 与 `common::GrayFrameCache cache_;`）；
  - `CircleTool` 删除 `easyTouch(...)` 声明，添加 `using EasyTouch = CircleEasyTouch;`。
- **`CircleEasyTouch` 行为规格**：
  - `capabilities()`：
    ```cpp
    visionrt::EasyTouchCapabilities caps;
    caps.processing = visionrt::EasyTouchProcessingSpec{
        .target = visionrt::PortRef{visionrt::PortStage::Inputs, p::in::ROIS},
        .hover  = true,
        .click  = true,
        .append = true,
    };
    return caps;
    ```
  - 共用定位入口 `locate(request)`：校验 `request.image.get().size() == 1` 与 `request.alignment.isSimilarity()`，经 `cache_.grayscale(...)` 转灰度，传 `searchCenter = request.cursor`、`seeds = request.seedRegions`、`alignment = request.alignment`、`searchRadius = 256` 调用 `locateCircle(...)`。
  - 读取当前参数工具函数（从 `request.parameters`）：
    - `curPolarity`：查 `p::in::POLARITY`（`std::string`）；
    - `curHalfWidth`：查 `p::in::SEARCH_HALF_WIDTH`（`double`）。
  - **`hover(request)`**：
    - `locate` 失败返回 `{false, Preview, {}, {}}`（空白处静默清空预览）；
    - 判断追加极性冲突：`bool polarityConflict = request.append && !request.existingRegions.empty() && curPolarity && *curPolarity != "any" && *curPolarity != located.polarity;`
    - 构造返回：
      - `valid = true`
      - `tone = polarityConflict ? EasyTouchTone::Warning : EasyTouchTone::Preview`
      - `overlays = {{tone, true, located.preview, {}, {}}}`
      - `message`：若冲突为 `"极性与当前设置冲突，请将边缘极性设为任意"`；否则为 `located.quality + " | " + polarityLabel(located.polarity)`（`"暗到亮"` / `"亮到暗"`）。
  - **`click(request)`**：
    - `locate` 失败返回 `{false, Error, located.quality, None, {}, {}}`；
    - **非追加（`!request.append || request.existingRegions.empty()`）**：
      - `valid = true`，`tone = Good`，`regionAction = Replace`，`candidate = located.proposal`；
      - `suggestions = {SEARCH_HALF_WIDTH = located.searchHalfWidth, SIGMA = located.sigma, POLARITY = located.polarity}`。
    - **追加（`request.append && !request.existingRegions.empty()`）**：
      - 若 `curPolarity` 缺失或为 `Missing`：返回 `{false, Error, "追加失败：当前边缘极性参数缺失"}`；
      - 若 `*curPolarity != "any" && *curPolarity != located.polarity`：返回 `{false, Error, "候选圆边缘极性与当前设置冲突，请将边缘极性设为任意"}`；
      - 若 `curHalfWidth` 缺失或为 `Missing`：返回 `{false, Error, "追加失败：当前径向半搜索宽度缺失"}`；
      - 区间并集扩张：`const double mergedHalfWidth = std::max(*curHalfWidth, located.searchHalfWidth);`
      - 返回 `valid = true`，`tone = Good`，`regionAction = Append`，`candidate = located.proposal`；仅当 `mergedHalfWidth > *curHalfWidth + 1e-9` 时往 `suggestions` 写入 `{Inputs, SEARCH_HALF_WIDTH, mergedHalfWidth}`（否则 `suggestions` 为空，保持当前全局参数不变）。

### 3.4 工具 2：`MeasureRowSpacing`（`ParameterLocation.{h,cpp}` + `RowSpacingTool.{h,cpp}`）

- **`ParameterLocation.h` / `ParameterLocation.cpp`**：
  - `LocationResult` 新增 `std::vector<roi::Record> edgeSegments;`；
  - 在 `locateRowSpacing`（第 421 行附近）由 `rectangle` 与 `measurement.pairs` 生成 `edgeSegments`（与 `RowSpacingTool.cpp:182-200` 完全同源）：
    ```cpp
    const auto   currentView = visionrt::RectangleView(rectangle);
    const double radians     = currentView.angle() * kPi / 180.0;
    const auto   dir         = cv::Point2d{std::cos(radians), std::sin(radians)};
    const auto   normVec     = cv::Point2d{-std::sin(radians), std::cos(radians)};
    const auto   rectCenter  = currentView.center();
    const double halfSeg     = std::max(1.0, std::min(currentView.height() / 2.0, 8.0));
    for (const auto &pairItem : measurement.pairs)
    {
        const auto first  = rectCenter + dir * pairItem.first;
        const auto second = rectCenter + dir * pairItem.second;
        for (const auto &edgePt : {first, second})
            result.edgeSegments.push_back(roi::segmentValue(edgePt.x - normVec.x * halfSeg,
                                                            edgePt.y - normVec.y * halfSeg,
                                                            edgePt.x + normVec.x * halfSeg,
                                                            edgePt.y + normVec.y * halfSeg));
    }
    ```
- **`RowSpacingTool.h` / `RowSpacingTool.cpp`**：
  - 删除 `RowSpacingTool::easyTouch`，挂接 `using EasyTouch = RowSpacingEasyTouch;`（含 `common::GrayFrameCache`）。
  - `capabilities()`：`processing = {.target = PortRef{Inputs, ROIS}, .hover = true, .click = true, .append = true}`。
  - **`hover(request)`**：
    - `locateRowSpacing` 失败返回 `{false, Preview, {}, {}}`；
    - 判断追加极性冲突：`bool conflict = request.append && !request.existingRegions.empty() && curPolarity && *curPolarity != located.polarity;`
    - 双图层预览：
      1. `{conflict ? Warning : Preview, true, located.preview, {}, {}}`（半透明搜索矩形）；
      2. `{conflict ? Warning : Good, false, located.edgeSegments, {}, {}}`（边缘配对线段）；
    - `message`：冲突时 `"物体极性与当前设置冲突"`；否则 `located.quality + " | " + (located.polarity == "bright" ? "亮目标" : "暗目标")`。
  - **`click(request)`**：
    - 非追加（`!request.append || request.existingRegions.empty()`）：`regionAction = Replace`，`candidate = located.proposal`，`suggestions = [OBJECT_POLARITY, WIDTH_MIN, WIDTH_MAX]`。
    - 追加（`request.append && !request.existingRegions.empty()`）：
      - 必须从 `request.parameters` 读到非 `Missing` 的 `OBJECT_POLARITY`、`WIDTH_MIN`、`WIDTH_MAX`（任一缺失返回 `valid = false, tone = Error`，消息含 `"冲突"`/`"缺失"` 清晰说明）；
      - 若 `*curPolarity != located.polarity`，返回 `valid = false, tone = Error`，消息 `"新增区域物体极性冲突（当前 " + *curPolarity + "，候选 " + located.polarity + "）"`；
      - **真实区间并集扩张**：
        ```cpp
        const double mergedMin = std::min(*curWidthMin, located.widthMin);
        const double mergedMax = std::max(*curWidthMax, located.widthMax);
        ```
      - 返回 `valid = true, tone = Good, regionAction = Append, candidate = located.proposal`；若 `mergedMin < *curWidthMin - 1e-9` 则写入 `WIDTH_MIN = mergedMin`，若 `mergedMax > *curWidthMax + 1e-9` 则写入 `WIDTH_MAX = mergedMax`。

### 3.5 工具 3：`DetermineAlignmentWithStraightBorder`（`StraightEdgeProbe.{h,cpp}` + `DetermineAlignmentWithStraightBorderTool.{h,cpp}`）

- **`StraightEdgeProbe.h` / `StraightEdgeProbe.cpp`**：
  - `EdgeProbeResult` 新增：
    - `std::optional<roi::Record> fittedSegment;`（拟合直线段，当前图像坐标）
    - `std::vector<double> searchDirection;`（`searchDirectionRecord(SearchRectangle{middle, length, kBandHeight, degrees(angle)})`，当前图像坐标）
  - 在 `probeStraightEdge`（第 226 行附近）填充：
    ```cpp
    result.fittedSegment   = roi::segmentValue(found->start.x, found->start.y, found->end.x, found->end.y);
    result.searchDirection = searchDirectionRecord(SearchRectangle{middle, length, kBandHeight, degrees(angle)});
    ```
- **`DetermineAlignmentWithStraightBorderTool.h` / `.cpp`**：
  - 删除 `easyTouch(...)`，挂接 `using EasyTouch = StraightBorderEasyTouch;`（含 `common::GrayFrameCache`）。
  - `capabilities()`：`training = {.dataset = PortRef{Train, DATASET}, .field = field::REGIONS, .hover = true, .click = true, .append = true}`。
  - 构造 `EdgeProbeRequest`：当 `request.append` 时 `query.parameterRegions = request.existingRegions;`（使 `estimateParameters` 跨已有直边与新直边联合估计统一对比度/宽度/极性）；非追加时 `query.parameterRegions = {};`。
  - **`hover(request)`**：
    - `probeStraightEdge` 失败返回 `{false, Preview, {}, {}}`；
    - 判断追加是否导致极性放宽：若 `request.append && !request.existingRegions.empty() && curPolarity && *curPolarity != "any" && probed.polarity == "any"`，记 `polarityWidened = true`；
    - 三要素多图层预览：
      1. `{polarityWidened ? Warning : Preview, true, probed.preview, {}, {}}`（半透明搜索矩形）；
      2. `{Good, false, {*probed.fittedSegment}, {}, {}}`（绿色拟合直边线段）；
      3. `{polarityWidened ? Warning : Preview, false, {}, visionrt::Direction::fromNested({{probed.searchDirection}}), {}}`（搜索方向箭头）；
    - `message`：若 `polarityWidened` 为 `"跃迁方向与已有直边相反，追加将自动切为任意"`；否则格式为 `"直边 对比度 " + fmt(probed.contrast) + " | 宽 " + std::to_string(probed.width) + " | " + polarityLabel(probed.polarity)`。
  - **`click(request)`**：
    - `valid = true, tone = Good`，`regionAction = request.append ? Append : Replace`，`candidate = probed.proposal`，`suggestions = [Train.POLARITY, Train.CONTRAST, Train.EDGE_WIDTH]`。

### 3.6 工具 4：`DetermineAlignmentWithMatching`（新建 `MatchingProbe.{h,cpp}` + `AlignByMatchingTool.{h,cpp}`）

- **`MatchingProbe.h` / `MatchingProbe.cpp`**（加入到 `D:\Project\VisionTools\src\recognition\CMakeLists.txt`）：
  ```cpp
  namespace visiontools::recognition {

  struct MatchingProbeRequest
  {
      cv::Point2d    cursor;
      MatchingMethod method      = MatchingMethod::Shape;
      int            numFeatures = 128;
      int            searchRadius = 96;
  };

  struct MatchingProbeResult
  {
      bool                     valid          = false; // true when cursor is inside valid image bounds
      bool                     good           = false; // true -> green cursor (trainable), false -> red cursor
      roi::Record              candidateRect;          // current / reference image coords (training has identity alignment)
      std::vector<roi::Record> featurePoints;          // sampled salient points (Point record) for green preview
      double                   modelContrast  = 10.0;
      double                   searchContrast = 5.0;
      std::string              message;
  };

  MatchingProbeResult probeMatchingTemplate(const cv::Mat &gray, const MatchingProbeRequest &request);

  } // namespace visiontools::recognition
  ```
- **精确算法实现规格（确保确定性、毫秒级、零歧义）**：
  1. **边界检查**：若 `gray.empty()` 或 `cursor` 在图像外，返回 `{valid = false, good = false, message = "光标超出图像范围"}`。
  2. **局部窗口**：`half = std::clamp(request.searchRadius, 32, 160)`，以 `cursor` 为中心裁剪 `cv::Rect window` 到 `[0, gray.cols) x [0, gray.rows)`；若 `window.width < 24 || window.height < 24` 返回 `valid = false`。
  3. **默认兜底光标框**：`defaultSide = std::clamp(std::min(window.width, window.height) / 2, 32, 128)`，中心对齐到 `cursor` 并夹紧在图像内，生成 `fallbackRect = roi::rectangle(cx, cy, defaultSide, defaultSide, 0.0)`（即使质量不合格也要返回该红框，模拟 MERLIC 红光标！）。
  4. **梯度与结构张量计算**：对 `gray(window)` 计算 3x3 `Sobel` `gx, gy`（`CV_32F`）与幅值 `mag = sqrt(gx^2 + gy^2)`（归一化到近似灰度差尺度：`mag / 4.0`）。
  5. **按 `MatchingMethod` 分类判定**：
     - **`MatchingMethod::Shape`**：
       - 收集局部窗内 `mag > 2.0` 的像素；若有效梯度点总数 `< 24` 或 90 分位梯度 `p90 < 8.0` $\to$ `good = false`，`candidateRect = fallbackRect`，`message = "特征对比度过低，请移至边缘清晰区域"`。
       - 自适应阈值：`thresh = std::clamp(p90 * 0.55, 8.0, 200.0)`；在 `mag >= thresh` 的二值掩膜上找包含或最靠近 `cursor` 的连通域/边缘点集（合并半径 `min(half * 0.75, 80.0)` 内显著边缘点，若点集过小退回中心半径 `defaultSide / 2` 内边缘点）。
       - 计算该边缘点集上的结构张量 `(Jxx, Jxy, Jyy)` 与两特征值：
         $$\lambda_{1,2} = \frac{J_{xx} + J_{yy} \pm \sqrt{(J_{xx} - J_{yy})^2 + 4 J_{xy}^2}}{2}, \quad \text{anisotropyRatio} = \frac{\lambda_2}{\lambda_1 + 10^{-6}}$$
         - 判定标准：若有效边缘点数 `< 24` 或 `anisotropyRatio < 0.08`（说明区域内仅含单一方向直边，沿边滑动存在位置退化！）$\to$ `good = false`，`candidateRect = fallbackRect`，`message = "特征仅含单一方向边缘，缺少角点或二维结构"`。
       - 合格（`good = true`）：
         - 以显著边缘点集的轴对齐外接框外扩 `6 px`（夹紧宽高至 `[28, min(window.width, 256)]` 并留在图像内）作为 `candidateRect`；
         - 均匀抽样最多 `64` 个显著边缘点编码为 1 条 `roi::point(pts)` 存入 `featurePoints`；
         - `modelContrast = std::clamp(std::round(thresh * 10.0) / 10.0, 5.0, 255.0)`；
         - `searchContrast = std::clamp(std::round(modelContrast * 0.5 * 10.0) / 10.0, 2.0, modelContrast)`；
         - `message = "特征良好 | 建议对比度 " + fmt1(modelContrast)`。
     - **`MatchingMethod::Correlation`**：
       - 在 `fallbackRect` 对应图像块上计算灰度均值与标准差 `stddev` 及梯度点结构张量 `anisotropyRatio`；
       - 若 `stddev < 8.0 || anisotropyRatio < 0.05` $\to$ `good = false`，`message = "局部灰度纹理不足，不适合相关性匹配"`；
       - 否则 `good = true`，`candidateRect = fallbackRect`，`modelContrast = std::clamp(std::round(stddev), 5.0, 255.0)`，`searchContrast = std::max(2.0, std::round(modelContrast * 0.5))`，`message = "纹理良好 | 标准差 " + fmt1(stddev)`。
- **`AlignByMatchingTool.h` / `.cpp`**：
  - 挂接 `using EasyTouch = MatchingEasyTouch;`（含 `common::GrayFrameCache`）。
  - `capabilities()`：
    ```cpp
    visionrt::EasyTouchCapabilities caps;
    caps.training = visionrt::EasyTouchTrainingSpec{
        .dataset = visionrt::PortRef{visionrt::PortStage::Train, p::train::DATASET},
        .field   = p::field::TEMPLATE_ROI,
        .hover   = true,
        .click   = true,
        .append  = false, // 模板区域 max=1，显式禁止 Ctrl 追加
    };
    return caps;
    ```
  - 从 `request.parameters` 读取 `p::train::METHOD`（缺省 `"shape"`）与 `p::train::NUM_FEATURES`（缺省 `128`）。
  - **`hover(request)`**：
    - `probed.valid == false` $\to$ `{false, Preview, {}, {}}`；
    - `probed.good == true` $\to$ `{true, Good, probed.message, {{Good, true, {probed.candidateRect}, {}, {}}, {Good, false, probed.featurePoints, {}, {}}}}`；
    - `probed.good == false` $\to$ `{true, Error, probed.message, {{Error, true, {probed.candidateRect}, {}, {}}}}`（**注意 `valid = true` + `tone = Error` 以渲染红色光标**！）。
  - **`click(request)`**：
    - `!probed.valid || !probed.good` $\to$ `{false, Error, probed.message.empty() ? "当前位置特征不足，无法建立稳定匹配模板" : probed.message, None, {}, {}}`；
    - `probed.good == true` $\to$ `{true, Good, probed.message, Replace, {probed.candidateRect}, {{Train, MODEL_CONTRAST, probed.modelContrast}, {Train, SEARCH_CONTRAST, probed.searchContrast}}}`。

### 3.7 [MODIFY] VisionTools 测试与工具包重打包同步

- `D:\Project\VisionTools\tests\test_geometry_contract.cpp`：
  - 将 `CircleTool::easyTouch` 改为直接实例化 `metrology::CircleTool::EasyTouch helper;`；
  - 验证 `capabilities()`、`hover()` 只读预览与极性冲突 `Warning`、`click()` 替换与 `Ctrl` 追加扩张 `SEARCH_HALF_WIDTH`；
  - 新增 `RowSpacingTool::EasyTouch` 单元测试：验证 `hover()` 双图层（矩形 + 非空 `edgeSegments`）、`click()` 替换、不同宽度条带 `append = true` 时 `[WIDTH_MIN, WIDTH_MAX]` 真实并集扩张、以及相反极性拒绝。
- `D:\Project\VisionTools\tests\test_recognition_contract.cpp`：
  - 将直边工具测试改为 `DetermineAlignmentWithStraightBorderTool::EasyTouch helper;`，验证 `hover()` 返回 3 图层（矩形 + `Line` 线段 + `Direction` 箭头）以及 `click()` 替换与追加联合估计；
  - 新增 `AlignByMatchingTool::EasyTouch` 测试：
    1. 在纯色平坦区域 `hover()` 返回 `valid == true && tone == EasyTouchTone::Error`，`click()` 返回 `valid == false`；
    2. 在单方向竖直条纹区域 `hover()` 返回 `tone == EasyTouchTone::Error`（1D 退化保护）；
    3. 在高对比度 2D L 形/十字角点图案上 `hover()` 返回 `valid == true && tone == EasyTouchTone::Good`（含非空特征采样点），`click()` 返回 `valid == true && regionAction == Replace` + 2 条对比度建议且用该结果调用 `AlignByMatchingTool::train` 与 `execute` 匹配成功！
- `D:\Project\VisionTools\tests\test_module_contract.cpp`：
  - 验证 `MeasureCircle`、`MeasureRowSpacing`、`DetermineAlignmentWithStraightBorder`、`DetermineAlignmentWithMatching` 的 `ToolFactoryDescriptor::easy_touch.create != nullptr`，而 `ReadImage` 等无 EasyTouch 工具为 `nullptr`。
- **Phase 3 验证与打包同步命令**：
  ```powershell
  D:\Project\VisionTools\tools\build.cmd cmake --build D:\Project\VisionTools\build --config Release -j 8
  D:\Project\VisionTools\tools\build.cmd ctest --test-dir D:\Project\VisionTools\build -C Release -R "^(test_geometry_contract|test_recognition_contract|test_matching_tools_contract|test_module_contract|test_package.*)$" --output-on-failure
  D:\Project\VisionRT\tools\build.cmd python D:\Project\VisionTools\tools\package_tools.py --build-dir D:\Project\VisionTools\build --install-dir D:\Project\VisionTools\dist\VisionTools --validator D:\Project\VisionRT\build\bin\visionrt_validate_tool.exe --allow-dirty
  # 同步最新工具包到 VisionRT 构建树（供后续 UI 契约测试与实机使用）
  Remove-Item -Recurse -Force D:\Project\VisionRT\build\tools-package,D:\Project\VisionRT\build\bin\tools-package -ErrorAction SilentlyContinue
  Copy-Item -Recurse D:\Project\VisionTools\dist\VisionTools D:\Project\VisionRT\build\tools-package
  Copy-Item -Recurse D:\Project\VisionTools\dist\VisionTools D:\Project\VisionRT\build\bin\tools-package
  ```

---

## Phase 4：VisionRT UI 调度、视口渲染与 QML

### 4.1 [MODIFY] `src/ui/include/ui/AssistPreview.h` 与 `src/ui/AssistPreview.cpp`

- `AssistOutcome` 完整结构：
  ```cpp
  struct AssistOutcome
  {
      AssistContext                    context;
      bool                             learn        = false;
      bool                             append       = false;
      bool                             valid        = false;
      ToolStatus                       status;
      EasyTouchTone                    tone         = EasyTouchTone::Preview;
      QString                          quality; // 承载悬停 HUD / 质量评估 / 失败说明
      std::vector<EasyTouchOverlay>    overlays;
      EasyTouchRegionAction            regionAction = EasyTouchRegionAction::None;
      RegionGroup                      candidate;
      Values                           outputs; // 训练输出
      std::vector<ParameterSuggestion> suggestions;
  };
  ```
- `AssistPreview` 私有成员：
  - 保留 `std::unique_ptr<IToolInstance> instance_;`（供 `request.training` 与 `workbench_assist_release_contract` 既有训练/执行测试）；
  - 新增 `std::unique_ptr<IEasyTouch> easyTouchInstance_;`（仅供 `request.easyTouch`）；
  - `releaseInstance()` 依次释放 `easyTouchInstance_.reset()` 与原有 `instance_->release()` / `instance_.reset()`，并置空 `instanceSession_`。
- `AssistPreview::execute` 分支逻辑：
  - 会话切换判断：`if (instanceSession_ != sessionPtr) { releaseInstance(); instanceSession_ = sessionPtr; }`
  - **`if (request.easyTouch)`**：
    - 惰性创建：`if (!easyTouchInstance_) easyTouchInstance_ = session.registry->createEasyTouch(session.helper.nameEn);`
    - `phase = Phase::Execute;`
    - 若 `!request.learn`（悬停）：
      - 调用 `auto preview = easyTouchInstance_->hover(*request.easyTouch);`
      - 边界一次性校验：遍历 `preview.overlays` 中所有 `region` 调用 `validateRoi(region)`；
      - `outcome.valid = preview.valid && (!preview.overlays.empty() || !preview.message.empty());`
      - `outcome.tone = preview.tone;`、`outcome.quality = helperMessage(preview.message);`、`outcome.overlays = std::move(preview.overlays);`、`outcome.status = {};`。
    - 若 `request.learn`（点击）：
      - 调用 `auto commit = easyTouchInstance_->click(*request.easyTouch);`
      - `outcome.valid = commit.valid;`、`outcome.tone = commit.tone;`、`outcome.quality = helperMessage(commit.message);`
      - 若 `outcome.valid`：
        - 若 `commit.regionAction != EasyTouchRegionAction::None`：校验 `!commit.candidate.empty()` 且每条 `validateRoi(record)`；
        - 若 `commit.regionAction == EasyTouchRegionAction::None && commit.suggestions.empty()`：`outcome.valid = false;`；
        - 赋值 `outcome.regionAction`、`outcome.candidate`、`outcome.suggestions`。
      - `outcome.status = {};`。
  - **`else`**（训练执行或非 EasyTouch 辅助调用）：保持原有 `instance_` 懒创建 + `initialize`/`train`/`execute` 逻辑不变。
- `Q_DECLARE_METATYPE`：确保 `visionrt::EasyTouchOverlay`、`visionrt::AssistOutcome` 已注册。

### 4.2 [MODIFY] `src/ui/include/ui/Color.h` 与 `src/ui/Color.cpp`

- `Color.h` 新增属性：
  ```cpp
  VISIONRT_Q_PROPERTY_AUTO(QColor, EasyTouchGood)
  VISIONRT_Q_PROPERTY_AUTO(QColor, EasyTouchWarning)
  VISIONRT_Q_PROPERTY_AUTO(QColor, EasyTouchError)
  VISIONRT_Q_PROPERTY_AUTO(qreal, EasyTouchFillOpacity)
  ```
- `Color.cpp` 初始化值：
  ```cpp
  ROIPreview(QColor("#00B4FF"));
  EasyTouchGood(QColor("#45B045"));
  EasyTouchWarning(QColor("#F59E0B"));
  EasyTouchError(QColor("#ED1C24"));
  EasyTouchFillOpacity(0.20);
  ```

### 4.3 [MODIFY] `ImageViewport.h`、`ImageViewport.cpp`、`ImageViewportRoi.cpp`、`RoiOverlay.cpp`

- **`ImageViewport.h`**：
  - 引入 `"visionrt/contracts/EasyTouch.h"`；
  - 新增只读属性：
    ```cpp
    Q_PROPERTY(QString assistHudText READ assistHudText NOTIFY assistHudChanged)
    Q_PROPERTY(int assistHudTone READ assistHudTone NOTIFY assistHudChanged)
    ```
  - 方法升级：
    ```cpp
    void setAssistPreview(std::vector<EasyTouchOverlay> overlays, QString hudText = {},
                          EasyTouchTone hudTone = EasyTouchTone::Preview);
    void setAssistCapabilities(bool active, bool hoverEnabled, bool clickEnabled);
    void setAssistActive(bool value); // 转发至 setAssistCapabilities(value, value, value)
    QString assistHudText() const { return assistHudText_; }
    int     assistHudTone() const noexcept { return static_cast<int>(assistHudTone_); }
    ```
  - 信号升级：
    - `void assistHudChanged();`
    - `void assistHover(const QPointF &imagePoint, bool append);`
  - 私有成员替换/新增：
    - 将 `ROI assistPreview_;` 替换为 `std::vector<EasyTouchOverlay> assistOverlays_;`、`QString assistHudText_;`、`EasyTouchTone assistHudTone_ = EasyTouchTone::Preview;`；
    - 新增 `bool assistHoverEnabled_ = false;`、`bool assistClickEnabled_ = false;`、`bool ctrlHeld_ = false;`。
- **`ImageViewport.cpp`**：
  - `setGeneration`：清空 `assistOverlays_`、`assistHudText_` 并触发 `assistHudChanged()`。
  - `setAssistPreview(...)`：比较变更后更新 `assistOverlays_`、`assistHudText_`、`assistHudTone_`，必要时调 `overlaysUpdated()` 与 `emit assistHudChanged()`。
  - `setAssistCapabilities(active, hoverEnabled, clickEnabled)`：更新三标志；`!active || !hoverEnabled` 时清空预览与 HUD；`!active || !clickEnabled` 且 `gesture_ == Gesture::Assist` 时 `clearGesture()`；调 `updateCursor()` 并在 `assistActive_` 变化时 `emit assistActiveChanged()`。
  - `eventFilter`：与 `altHeld_` 同级监听 `Qt::Key_Control` 与 `QEvent::WindowDeactivate` 更新 `ctrlHeld_`：
    ```cpp
    bool nextCtrl = ctrlHeld_;
    if (event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease)
    {
        const auto *key = static_cast<QKeyEvent *>(event);
        nextCtrl = key->key() == Qt::Key_Control ? event->type() == QEvent::KeyPress
                                                 : key->modifiers().testFlag(Qt::ControlModifier);
    }
    else if (event->type() == QEvent::WindowDeactivate)
        nextCtrl = false;
    if (nextCtrl != ctrlHeld_)
    {
        ctrlHeld_ = nextCtrl;
        if (assistActive_ && assistHoverEnabled_ && pointerInside_ && hasImage()
            && drawShape_ == DrawNone && gesture_ == Gesture::None)
            emit assistHover(itemToImage(pointerPosition_), ctrlHeld_);
    }
    ```
    并在 `observeWindow` 切换窗口时重置 `ctrlHeld_ = false;`。
- **`ImageViewportRoi.cpp`**：
  - `mousePressEvent`：将 `ctrlAssist` 条件改为 `assistActive_ && assistClickEnabled_ && event->modifiers().testFlag(Qt::ControlModifier)`；进入 `Gesture::Assist` 条件增加 `&& assistClickEnabled_`。
  - `updateCursor()`：当 `(drawShape_ != DrawNone && canEdit()) || (assistActive_ && (assistHoverEnabled_ || assistClickEnabled_) && hasImage())` 使用 `Qt::CrossCursor`。
  - `hoverEnterEvent` / `hoverMoveEvent`：更新 `ctrlHeld_ = event->modifiers().testFlag(Qt::ControlModifier);`，并在 `assistActive_ && assistHoverEnabled_ && hasImage() && drawShape_ == DrawNone` 时 `emit assistHover(itemToImage(event->position()), ctrlHeld_);`。
  - `hoverLeaveEvent`：清空 `assistHudText_`（若非空并发 `assistHudChanged()`），并在 `assistActive_` 时 `emit assistLeave();`。
- **`RoiOverlay.cpp`**：
  - 将原第 195-196 行 `for (const auto &group : v.assistPreview_)` 替换为完整多图层渲染：
    ```cpp
    const auto toneColor = [&](EasyTouchTone tone) -> QColor
    {
        switch (tone)
        {
        case EasyTouchTone::Preview:  return c.ROIPreview();
        case EasyTouchTone::Good:     return c.EasyTouchGood();
        case EasyTouchTone::Warning:  return c.EasyTouchWarning();
        case EasyTouchTone::Error:    return c.EasyTouchError();
        }
        return c.ROIPreview();
    };
    for (const auto &overlay : v.assistOverlays_)
    {
        const QColor color = toneColor(overlay.tone);
        const qreal  fill  = overlay.filled ? c.EasyTouchFillOpacity() : 0.0;
        for (const auto &region : overlay.regions)
            shape(region, color, s.ROIInputStrokeWidth(), fill);
        if (overlay.directions.images() > 0)
        {
            for (std::size_t i = 0; i < overlay.directions.count(0); ++i)
            {
                const auto dir = overlay.directions.at(0, i);
                arrow(map({dir.start().x, dir.start().y}), map({dir.end().x, dir.end().y}),
                      color, s.ROIArrowStrokeWidth(), s.ROIArrowHeadSize());
            }
        }
        if (overlay.frames.images() > 0)
        {
            for (std::size_t i = 0; i < overlay.frames.count(0); ++i)
            {
                const auto frame  = overlay.frames.at(0, i);
                const auto origin = map({frame.origin().x, frame.origin().y});
                arrow(origin, map({frame.xEnd().x, frame.xEnd().y}), c.CoordinateAxisX(),
                      s.CoordinateAxisStrokeWidth(), s.CoordinateArrowHeadSize());
                arrow(origin, map({frame.yEnd().x, frame.yEnd().y}), c.CoordinateAxisY(),
                      s.CoordinateAxisStrokeWidth(), s.CoordinateArrowHeadSize());
            }
        }
    }
    ```

### 4.4 [MODIFY] `AppController_p.h`、`AppController.h`、`AppController.cpp`、`AppControllerAssist.cpp`、`AppControllerTraining.cpp`

- **`AppController.h`**：
  - 新增 QML 属性（共用 `NOTIFY assistChanged`）：
    ```cpp
    Q_PROPERTY(bool assistSupportsAppend READ assistSupportsAppend NOTIFY assistChanged)
    Q_PROPERTY(QString assistHoverText READ assistHoverText NOTIFY assistChanged)
    Q_PROPERTY(int assistHoverTone READ assistHoverTone NOTIFY assistChanged)
    ```
  - 方法签名更新：`Q_INVOKABLE bool assistHover(double x, double y, bool append = false);`（默认 `append = false` 兼容现有 C++ 2 参调用！）。
- **`AppController_p.h`**：
  - 将 `ROI assistPreviewRois;` 替换为：
    ```cpp
    std::vector<EasyTouchOverlay> assistPreviewOverlays;
    QString                       assistHoverText;
    EasyTouchTone                 assistHoverTone      = EasyTouchTone::Preview;
    bool                          assistHoverEnabled   = false;
    bool                          assistClickEnabled   = false;
    bool                          assistSupportsAppend = false;
    ```
  - 删除旧 `EasyTouchTarget` 嵌套结构，直接复用 `std::optional<ResolvedEasyTouch> easyTouchSpec() const;`。
- **`AppController.cpp`（`outcomeReady` 连接，第 217-245 行）**：
  - 悬停结果接收：
    ```cpp
    if (!assistContextCurrent(outcome.context) || !outcome.valid)
    {
        clearAssistPreview();
        return;
    }
    assistPreviewOverlays = outcome.overlays;
    assistHoverText       = outcome.quality;
    assistHoverTone       = outcome.tone;
    assistPreviewContext  = outcome.context;
    if (auto *viewport = presentation.viewport())
        viewport->setAssistPreview(assistPreviewOverlays, assistHoverText, assistHoverTone);
    emit q->assistChanged();
    ```
- **`AppControllerAssist.cpp`**：
  - **`easyTouchSpec()`**：
    1. 取 `const auto *tool = effectiveTool();`；
    2. 查 `const auto caps = registry.easyTouchCapabilities(tool->nameEn);`（无则 return `std::nullopt`）；
    3. 调用 `const auto resolved = resolveEasyTouch(*tool, *caps, trainingMode ? PortStage::Train : PortStage::Inputs);`；
    4. 若 `trainingMode`：要求 `training && training->active()`；若 `resolved->datasetPort` 存在，要求 `training->datasetParameter() && *training->datasetParameter() == *resolved->datasetPort`。
    5. 返回 `resolved`。
  - **`assistContext(reason)`**：
    - `trainingMode == true`：要求 `training->selected() >= 0 && !trainingAssistImage.empty()`，记录 `trainingSerial` 与 `trainingRecord`。
    - `trainingMode == false`：
      - 若 `spec->image->stage == PortStage::Inputs`：沿用现有上游快照查图逻辑；
      - 若 `spec->image->stage == PortStage::Outputs`：查 `context.source = presentation.displaySnapshot(*node)` 及对应输出图像批次，校验 `context.imageIndex` 合法。
  - **`assistRequest(learn, append, point, reason)`**：
    - 若 `!learn && !spec->hover` $\to$ 返回空；
    - 若 `learn && !spec->click` $\to$ 设 `*reason = "当前工具仅支持悬停预览，不支持点击修改参数"` 并返回空；
    - 若 `learn && append && !spec->append` $\to$ 设 `*reason = "当前工具不支持 Ctrl 追加（easyTouch+）"` 并返回空；
    - 构造 `EasyTouchRequest et`：
      - `et.stage = spec->stage;`
      - `et.append = append && spec->append;`
      - `et.targetPort = spec->targetPort ? spec->targetPort->id : 0;`
      - `et.datasetPort = spec->datasetPort.value_or(0);`
      - `et.imageIndex = trainingMode ? training->selected() : context->imageIndex;`
      - `et.cursor = {point.x(), point.y()};`
      - **训练态**：
        - `et.image = DataRef<Image>(Image{trainingAssistImage});`
        - 若 `spec->targetPort` 存在：`et.existingRegions = training->regions(training->selected());`；`et.seedRegions = et.append ? et.existingRegions : filterNearCursor(et.existingRegions, et.alignment, point, 8.0);`
        - 填充 `et.parameters`：遍历 `training->parameters()`，跳过 `Type::TrainingSet`（避免拷贝训练图像像素），其余标量/枚举/路径参数原样填入。
      - **处理态**：
        - `et.image` 浅拷贝单帧并保留 `batch.owner()`；
        - 若 `spec->alignment` 存在，解析对应 `alignmentSlice`（无效则返回失败原因）；
        - 若 `spec->targetPort` 存在：
          - 当 `learn && binding.mode == BindingMode::Upstream` 拒绝并返回 `"点选目标由上游提供"`；
          - 取出当前图的全部已有区域填入 `et.existingRegions`，若 `!et.append` 按 `nearCursor(..., 8.0)` 筛出 `et.seedRegions`。
        - 填充 `et.parameters`：遍历 `tool->inputs`，跳过 `Type::Image` 与宿主保留口 `0`，将其余端口当前值 `resolvedInput(node, port.id)` 填入 `et.parameters`；
        - 填充 `et.outputs`：若存在有效 `displaySnapshot(*node)` 且 `!snapshot->training`，拷贝其中非 `Type::Image` 输出端口填入 `et.outputs`。
  - **共用建议校验 helper（`validateSuggestions`）**：处理态与训练态统一调用同一校验逻辑：
    - 查找 `suggestion.stage` 对应端口列表（`Init` / `Train` / `Inputs`）；
    - 拒绝未知端口、`isMissing(suggestion.value)`、`validateToolValue(*param, suggestion.value)` 失败、以及目标端口为 `BindingMode::Upstream` 绑定。
  - **`applyAssistOutcome(outcome)`（处理态提交）**：
    - `clearAssistPreview()`；若 `!outcome.valid`，写 `LogLevel::Warn`（使用 `outcome.quality`）返回；
    - 根据 `outcome.regionAction`：
      - `None`：不写 ROI 端口；
      - `Replace` / `Append` / `SetAll`：要求 `spec->targetPort != nullptr` 且非 `Upstream`；构造更新后的 `placed[index]`（若 `placed.size() == 1 && index > 0` 按原逻辑展开批次长度）；
        - `Replace` / `SetAll`：`placed[index] = outcome.candidate;`
        - `Append`：`placed[index].insert(end, candidate.begin(), candidate.end());`
        - 若 `spec->targetPort->maxRegions > 0 && static_cast<int>(placed[index].size()) > spec->targetPort->maxRegions` 拒绝并写告警日志返回；
        - 推入 `writes`；
    - 校验并追加所有 `outcome.suggestions` 至 `writes`；
    - 若 `!writes.empty()` 且 `editor.setLiteralWrites(flow.toStdString(), node.id, writes)` 返回 true $\to$ `changed();`（**显式运行：不自动跑节点，不加参数高亮**）。
  - **`applyTrainingAssist(outcome)`（训练态提交，位于 `AppControllerTraining.cpp`）**：
    - 校验 `trainingSerial` 与 `trainingRecord` 仍匹配；若 `!outcome.valid`，写 `LogLevel::Warn` 返回；
    - 构造 `auto draft = *training;`；
    - 按 `outcome.regionAction` 更新 `draft.setRegions(index, ...)`（`Append`/`SetAll` 检查 `training->regionBudget()` 上限；`None` 跳过）；
    - 校验所有 `outcome.suggestions`（复用同一规则），`PortStage::Train` 同步写入 `draft.setParameter(s.port, s.value)` 并全部推入 `writes`；
    - 单次 `editor.setLiteralWrites(flow.toStdString(), node->id, writes)`，成功提交 `*training = std::move(draft);`，按是否修改工程调用 `changed()` 或 `trainingEdited()`（**不自动运行训练，不加参数高亮**）。
  - **`publishAssistState` / `refreshAssist`**：
    - 同步更新 `assistHoverEnabled`、`assistClickEnabled`、`assistSupportsAppend`，并调用 `viewport->setAssistCapabilities(enabled, assistHoverEnabled, assistClickEnabled)`；
    - `assistPreview()` 返回 `assistPreviewOverlays` 中所有 `overlay.regions` 的扁平 `QVariantList`（保持测试查询便利）。

### 4.5 [MODIFY] `src/ui/qml/ResultsImageView.qml` 与 `src/ui/qml/ResultsImageToolbar.qml`

- **`ResultsImageView.qml`**：
  - 更新信号转发：
    ```qml
    onAssistHover: function (point, append) {
        root.controller.assistHover(point.x, point.y, append);
    }
    ```
  - 在 `probeAnchor` 内新增轻量悬浮 HUD（与 `pixelTooltip` 同构，无多余装饰）：
    ```qml
    QuiToolTip {
        objectName: "assistTooltip"
        text: viewport.assistHudText
        visible: viewport.pixelText.length === 0 && text.length > 0
        delay: 0
        timeout: -1
        focus: false
        closePolicy: Popup.NoAutoClose
        x: probeAnchor.x + implicitWidth + 16 < root.width ? 16 : -implicitWidth - 16
        y: probeAnchor.y + implicitHeight + 16 < root.height ? 16 : -implicitHeight - 16
    }
    ```
- **`ResultsImageToolbar.qml`**：
  - 更新 `easyTouchToggle` 的 `text`（悬浮提示）：
    ```qml
    text: root.controller.easyTouchEnabled
          ? (root.controller.assistAvailable
             ? (root.controller.assistSupportsAppend
                ? "智能点选（EasyTouch）：已开启（单击替换，Ctrl+单击追加）"
                : "智能点选（EasyTouch）：已开启（单击替换）")
             : "智能点选（EasyTouch）：已开启，" + (root.controller.assistDisabledReason || "当前不可用"))
          : "智能点选（EasyTouch）：已关闭"
    ```

---

## Phase 5：全量受影响契约测试改造清单

| 测试文件 | 精确改造与新增断言 |
| :--- | :--- |
| `tests/assist_viewport_contract.cpp` | 1. 适配 `assistHover(QPointF, bool)` 信号；<br>2. 新增断言：指针停在视口内时按下/松开 `Qt::Key_Control` 实时重发 `assistHover(pt, true)` 与 `assistHover(pt, false)`；<br>3. 新增断言：`setAssistCapabilities(true, true, false)`（纯悬停）时发 `assistHover` 但左键不发 `assistClicked`；`setAssistCapabilities(true, false, true)`（纯点击）时不发 `assistHover` 但发 `assistClicked`；<br>4. 验证 `setAssistPreview` 更新 `assistHudText` 与 `assistHudTone`，`hoverLeave` 自动清空 `assistHudText`。 |
| `tests/viewport_contract.cpp` | 新增多图层 `EasyTouchOverlay` 渲染像素断言：传入 `Good`（绿）半透明填充圆 + `Error`（红）填充框 + `Preview`（天蓝）方向箭头，抓图校验三色像素均准确绘制在对应坐标。 |
| `tests/workbench_assist_contract.cpp` | 1. 保持 `MeasureCircle` 悬停（不脏工程、预览非空、含 `assistHoverText`）、单击替换（单事务、标为 `stale` **且不自动重跑**）、`Ctrl+单击` 追加、多图索引与非单位对齐逆变换断言；<br>2. 扩展 `MeasureRowSpacing` 用例：制作一张含不同宽度条带（如 10px 与 20px）的图，验证 `Ctrl+单击` 宽 20px 条带后 **`WIDTH_MAX` 真实并集扩张**（大于原值），同时保留 `Missing` 参数拒绝与相反极性拒绝断言。 |
| `tests/workbench_assist_release_contract.cpp` | 1. 保留原有 `LatchedReleaseTool` 屏障测试；<br>2. 新增 `LatchedEasyTouch`（实现 `IEasyTouch`，在析构中阻塞闩锁），验证关闭 EasyTouch 或关闭窗口时 `AssistPreview` 对 `IEasyTouch` 实例同样保持 `busy()` 排空屏障。 |
| `tests/fixtures/authoring_probe.cpp` + `tests/workbench_authoring_contract.cpp` | 1. 移除所有 JSON 里的 `"easy_touch": true` 与 `setMeasureEasyTouch`；<br>2. 在 `authoring_probe.cpp` 注册 4 个探针工具（均经 `registerClass` 自动发现）：<br>   - `ProbeMeasure`（带 `EasyTouch` 伴生类，非标准端口编号，提交 ROI + `Inputs` + `Init`）；<br>   - `ProbeMeasurePlain`（无 `EasyTouch` 伴生类，同端口 JSON，验证 `assistActive() == false` 且拒点击）；<br>   - `ProbeParamOnly`（带 `EasyTouch`，`target = nullopt`，`regionAction = None`，验证无 ROI 纯参数标定）；<br>   - `ProbeHoverOnly`（带 `EasyTouch`，`hover = true, click = false`，验证悬停返回 `assistHoverText` 且左键不改参数）。 |
| `tests/workbench_training_contract.cpp` | 新增 `DetermineAlignmentWithMatching` 端到端训练态 EasyTouch 断言：<br>1. 打开 `弯曲引脚检测.vrtapp` 并选中匹配对齐节点切入训练态；<br>2. 确认 `app.assistAvailable() == true && app.assistSupportsAppend() == false`；<br>3. 悬停平坦背景区 $\to$ `assistHoverTone() == EasyTouchTone::Error`，点击被拒且训练记录不变；<br>4. 悬停引脚特征区 $\to$ `assistHoverTone() == EasyTouchTone::Good`，点击更新模板框与对比度且不自动落盘模型；<br>5. `assistClick(x, y, true)`（`Ctrl+单击`）被宿主拦截，日志包含 `"不支持 Ctrl 追加"`。 |

---

## Phase 6：验证、实机验收与收尾清单

### 6.1 定向编译与自动化契约测试（全部须 100% 通过）

```powershell
# 1. VisionRTContracts
D:\Project\VisionRT\tools\build.cmd cmake --build D:\Project\VisionRT\3rdparty\VisionRTContracts\build --config Release -j 8
D:\Project\VisionRT\tools\build.cmd ctest --test-dir D:\Project\VisionRT\3rdparty\VisionRTContracts\build -C Release -L sdk -E test_isolated_installation --output-on-failure

# 2. VisionTools 编译 + 测试 + 打包（带 visionrt_validate_tool --load 校验 EasyTouch 能力）
D:\Project\VisionTools\tools\build.cmd cmake --build D:\Project\VisionTools\build --config Release -j 8
D:\Project\VisionTools\tools\build.cmd ctest --test-dir D:\Project\VisionTools\build -C Release -R "^(test_geometry_contract|test_recognition_contract|test_matching_tools_contract|test_module_contract|test_package.*)$" --output-on-failure
D:\Project\VisionRT\tools\build.cmd python D:\Project\VisionTools\tools\package_tools.py --build-dir D:\Project\VisionTools\build --install-dir D:\Project\VisionTools\dist\VisionTools --validator D:\Project\VisionRT\build\bin\visionrt_validate_tool.exe --allow-dirty

# 3. 同步最新工具包至 VisionRT/build 后编译并运行 VisionRT 定向测试
D:\Project\VisionRT\tools\build.cmd cmake --build D:\Project\VisionRT\build --config Release --target VisionRT visionrt_validate_tool definition_json_contract tools_package_contract plugin_contract assist_viewport_contract viewport_contract workbench_assist_contract workbench_assist_release_contract workbench_training_contract workbench_authoring_contract example_pipelines_contract -j 8
D:\Project\VisionRT\tools\build.cmd ctest --test-dir D:\Project\VisionRT\build -C Release -R "^(definition_json_contract|tools_package_contract|plugin_contract|assist_viewport_contract|viewport_contract|workbench_assist_contract|workbench_assist_release_contract|workbench_training_contract|workbench_authoring_contract|example_pipelines_contract)$" --output-on-failure
```

### 6.2 静态与纪律门禁

- 三仓执行 `git diff --check` 必须零告警。
- 检查三仓全部新增/修改文件中 Unicode `U+00B7`（间隔号）出现次数必须为 `0`。
- 代码自审确认：无残留旧 `PortDefinition::easyTouch`、`IToolInstance::easyTouch`、`SuggestionLimit`、`easy_touch` JSON 字段，无无意义的单一调用私有 helper，无补丁式修改说明注释。

### 6.3 实机运行验证（使用真实 `build\bin\VisionRT.exe`）

启动 `D:\Project\VisionRT\build\bin\VisionRT.exe` 分别验证并截屏目检：
1. **处理态（`MeasureCircle` / `MeasureRowSpacing`）**：悬停显示天蓝半透明预测框 + 绿色边缘线段 + 跟随指针短 HUD；单击提交 ROI 与推荐参数且节点保持显式待重跑；按住/松开 `Ctrl` 悬停即时刷新，不同宽度条带 `Ctrl+单击` 扩展宽度区间，相反极性拒绝并提示。
2. **训练态多直边（`识别线缆颜色.vrtapp` `DetermineAlignmentWithStraightBorder`）**：训练态悬停显示搜索矩形 + 绿色拟合直线 + 搜索方向箭头三要素预览，单击与 `Ctrl+单击` 追加直边。
3. **训练态单选匹配（`弯曲引脚检测.vrtapp` `DetermineAlignmentWithMatching`）**：训练态悬停平坦区域显示红色光标（单击拒绝），悬停引脚特征角点区显示绿色光标 + 特征采样点（单击提交模板框与对比度）；`Ctrl+单击` 被宿主拦截。

### 6.4 收尾同步

- 按需更新 `D:\Project\VisionRT\docs\README.md` 与 `D:\Project\VisionTools\docs\README.md`（只维护索引与唯一信息，不复述代码）。
- 按规范更新 `D:\Project\VisionRT\WORKLOG.md` 与 `D:\Project\VisionTools\WORKLOG.md`（最新在前，记录目标、状态、验证证据、下一步）。
- 所有文件达到最终稳定状态后，调用一次 `aoci_maintain` 维护并对齐 AOCI 认知索引。
- 完成后创建 `walkthrough.md` 总结改动、测试结果与实机验证证据。
