# VisionRT 与 VisionTools 架构分析

> 本文档梳理 VisionRT 宿主平台、VisionRTContracts 共享契约层与 VisionTools 工具包的分层边界、核心机制、端到端数据流及构建发布链路，并指向各主题的唯一源码入口。
>
> **分析依据**：VisionRT 0.2.0 仓库源码、`3rdparty/VisionRTContracts` 子模块（Module ABI 18 / Package ABI 1 / 声明 Schema 5）、VisionTools 0.1.0 源码仓库（`CMakeLists.txt`、`src/`、`assets/tools/`、`python/`、`tools/` 及 `dist/VisionTools.module_index.json`）。

## 1. 三仓分层与依赖边界

整个系统按“稳定契约 + 宿主平台 + 可替换工具包”拆分为三个独立仓库：

| 层级 / 仓库 | 职责定位 | 核心交付物 | 依赖方向 | 唯一入口 |
| --- | --- | --- | --- | --- |
| **VisionRTContracts** | 零宿主依赖的 C++20 共享接口与 ABI 层 | `VisionRT::Contracts`、原生枚举导出器 | 仅依赖 C++20 STL 与 OpenCV core | `3rdparty/VisionRTContracts/docs/README.md` |
| **VisionRT** | 工程编排、并发运行时、插件/Python 宿主与 Qt Quick 工作台 | `VisionRT.exe`、8 个业务 DLL、`visionrt_validate_tool.exe` | 消费 `VisionRTContracts`，运行期按索引动态加载 `VisionTools` | `CMakeLists.txt`、`docs/README.md` |
| **VisionTools** | 可独立构建、校验与热替换的算法和逻辑工具集合 | 包级总库 `visiontools.dll`、3 个原生算法 DLL、25 份 v5 JSON 声明、Python 逻辑与示例包、`module_index.json` | 仅链接 `VisionRTContracts`、OpenCV 与 `InferRT::vision`，不依赖宿主 | `VisionTools/CMakeLists.txt`、`VisionTools/docs/README.md` |

### 外部依赖与子模块治理

- **固定子模块（`.gitmodules`）**：`VisionRTContracts`（`main`）、`QuickUI`（`main`，通用 Qt Quick 控件与 Light 主题）、`adaptagrams`（`visionrt`，静态编译为 `visionrt_avoid` 供正交避障布线）、`taskflow`（`master`，并发 DAG 调度）、`pybind11`（`master`，仅用于桥接 DLL 且启用 `PYBIND11_NOPYTHON`）、`spdlog`（`v1.15.3`，静态链接供内部模块使用）。
- **统一本机依赖清单（`tools/dependencies.json`）**：集中声明 Qt 6、OpenCV 4.8 与构建期 CPython 开发资源路径，由 `cmake/ConfigDependencyDefaults.cmake` 与 `tools/dependency_utils.py` 共享读取，避免构建脚本与打包脚本各自维护路径。

## 2. 共享契约层（VisionRTContracts）

`3rdparty/VisionRTContracts` 构成宿主与工具之间的唯一接口真相源，消除双向耦合。

### 2.1 二进制 ABI 与扩展接口

| 契约 | 版本 / 形式 | 入口符号或基类 | 核心职责与约束 | 源码入口 |
| --- | --- | --- | --- | --- |
| 包级 ABI | `PACKAGE_ABI_MAJOR = 1` | `visiontoolsPackageApi()` | 提供组件版本与前向可扩展的 `PackageCapability` 键值对，带 `struct_bytes` 校验 | `3rdparty/VisionRTContracts/include/visionrt/contracts/PackageApi.h` |
| 模块 ABI | `MODULE_ABI_MAJOR = 18` | `visiontoolsModuleApi()` | 暴露 `register_tools(IToolRegistry&) noexcept`，工厂不接收宿主服务对象 | `3rdparty/VisionRTContracts/include/visionrt/contracts/Module.h` |
| 执行生命周期 | C++ 虚接口 | `IToolInstance` | 固定四阶段：`initialize(ToolConfiguration)`、`execute(Values)`、`train(Values)`、`release()` | `3rdparty/VisionRTContracts/include/visionrt/contracts/Tool.h` |
| 智能点选 | 伴生扩展接口 | `IEasyTouch` | 独立于 `IToolInstance` 持有的轻量伴生对象，提供 `capabilities()`、只读 `hover()` 与可写 `click()` | `3rdparty/VisionRTContracts/include/visionrt/contracts/EasyTouch.h` |

### 2.2 核心语义与内存不变量

1. **数字端口身份与四阶段命名空间**：端口由 `(工具/节点, 阶段, uint32 PortId)` 唯一确定，改名与重排不改编号。宿主保留端口固定为：
   - `inputs.0`（`kUpstreamStatusPort`）：上层工具状态；
   - `train_params.0`（`kModelPathPort`）：宿主为可训练工具自动注入的单模型资源包（`.zip`）路径；
   - `outputs.0` / `outputs.1`（`kStatusCodePort` / `kStatusMessagePort`）：由 `toolResult(...)` 打包的状态码与状态消息；业务输出从 `2` 起编，业务输入/训练/数据集字段从 `1` 起编。
2. **强类型与显式 Missing**：标量收敛为 `int`（`int32`）、`double`（`float64`）、`bool`、`string` 四类；数组采用方括号线协议（`int[]`、`double[][]`，1 至 4 维）；业务类型覆盖 `Image`、5 种具体形状（`Point` / `Line` / `Circle` / `RotatedRectangle` / `Polygon`）、`Direction`、`CoordinateFrame2D`、`Affine2D`、`TrainingSet`；缺失业务值统一以 `Missing` 表达，与空数组或默认值严格区分（`TypeSpec.h`、`Value.h`、`ShapeValues.h`、`GeometryValues.h`）。
3. **跨边界零拷贝与模块保活**：`DataRef<T>` 携带共享可写数据与自定义 `Owner`。原生 DLL 输出或 Python NumPy 视图返回的值均借 `Owner` 延长动态库句柄或 Python 对象寿命，直到最后一个读者释放（`DataRef.h`）。
4. **单源枚举与流式训练归档**：协议与宿主枚举集中定义于 `.def` 表，经无 Qt/业务链接依赖的原生工具 `visionrt_enum_export` 同步生成 C++、QML 与 Python 定义（`tools/export_ui_enums.cpp`）；`TrainingArchive` 基于流式 `ZipArchive` 按需读取 `manifest.json` 与 `model.bin`，推理加载模型时跳过同包内训练原图解压（`TrainingArchive.h`、`ZipArchive.h`）。

## 3. VisionRT 宿主平台架构

宿主通过 `cmake/AddModule.cmake` 统一构建动态库（默认隐藏符号、自动生成导出头与日志注册绑定），形成六层单向依赖结构：

| 层次 | CMake 目标 | 核心职责 | 关键源码入口 |
| --- | --- | --- | --- |
| **基础与可观测层** | `visionrt_common`、`visionrt_log` | 宿主/Contracts 版本聚合、RAII 多模块日志器绑定、异步日志、每日轮转文件、UI 邮箱与重复错误聚合 | `src/common/Version.cpp`、`src/log/LogService.cpp` |
| **领域与契约层** | `visionrt_core` | v5 声明归一与校验、工具包发现、注册表、工程模型与 `.vrtapp` 持久化、事务编辑器、动态契约、输入归一与输出校验 | `src/core/ToolDefinition.cpp`、`src/core/ProjectEditor.cpp`、`src/core/ProjectStorage.cpp`、`src/core/NodeContracts.cpp` |
| **插件与 Python 适配层** | `visionrt_plugins`、`visionrt_python`、`visionrt_python_bridge` | 原生 DLL 探测加载与 RAII 保活、隔离子进程 Python 探测、运行期动态加载桥接与代际热刷新 | `src/plugins/PluginLoader.cpp`、`src/python/PythonProbe.cpp`、`src/python/PythonBackend.cpp`、`src/python_bridge/PythonRuntime.cpp` |
| **并发运行时层** | `visionrt_runtime` | 冻结工程与 Taskflow DAG 编译、多流程/单节点调度、实例复用、跨流程有界等待接收、只读快照（共享像素仍可写）与读回确认 | `src/runtime/RuntimeEngine.cpp`、`src/runtime/NodeRuntime.cpp`、`src/runtime/Receiver.cpp` |
| **宿主内建控制工具** | `visionrt_tools` | 进程内注册控制流宿主绑定：`visionrt.receiver`（跨流程接收）与 `visionrt.select`（分支合流） | `src/tools/ReceiveTool.cpp`、`src/tools/SelectTool.cpp` |
| **工作台交互层** | `visionrt_ui`、`VisionRT.exe` | `AppController` 编排、结果展示与异步帧/缩略图转换、正交避障布线、视口与 ROI/EasyTouch 交互、训练会话、工具编辑器与离线手册启动 | `src/main.cpp`、`src/ui/AppController.cpp`、`src/ui/ResultPresentation.cpp`、`src/ui/ImageViewport.cpp`、`src/ui/qml/Main.qml` |

### 3.1 领域模型、动态契约与工程存储（`src/core`）

- **依赖倒置**：`visionrt_core` 通过 `NativeImplementationProvider` 抽象访问原生插件加载器，`core` 不反向链接 `visionrt_plugins`。
- **三阶段统一绑定**：`NodeDefinition` 对 `initParams`、`trainParams`、`inputs` 统一采用 `BindingMap`（`src/core/include/core/Project.h`），均支持 `Literal` 与 `Upstream`；图像端口强制仅允许 `Upstream`；`inputs.0` 默认 `Upstream` 并在未连线运行期回落 `0`。
- **事务编辑与动态契约**：工程参数与绑定由 `ProjectEditor` 校验提交，并分别推进初始化修订与执行修订；`NodeContracts` 负责动态节点（如表达式、条件分支、合流、跨流程接收）的端口派生、单模型路径解析（统一从 `train_params.0` 相对 `resourceRoot` 解析）以及从训练 `.zip` 按需回填原图像素。
- **`.vrtapp` 格式 10 容器**：`ProjectArchive` / `ProjectStorage` 原子读写含唯一 `program.json` 的 ZIP 容器；连线目标显式记录 `stage`；未知工具保留原始 JSON；`TrainingSet` 在工程中只存元数据与几何标注，不内嵌像素。

### 3.2 并发调度、跨流程接收与读回屏障（`src/runtime`）

- **冻结配置与 DAG 执行**：`RuntimeEngine::start` 将工程冻结为 `FrozenRun`，汇总 `Init` / `Train` / `Inputs` 三阶段依赖构建 Taskflow DAG，支持单次、循环与单节点直接运行（单节点运行不覆盖缓存全流程图，上游不可用或类型不匹配时传 `Missing`）。
- **懒加载与热路径复用**：`NodeRuntime` 不预建 Python 或缺失工具实例；仅当归一化初始化参数、解析后的 `modelPath` 或配置变化时重建并重新初始化，否则跨轮次复用实例。
- **业务状态与框架错误分离**：工具返回非零业务码仍计为 `Succeeded` 并发布工具结果，仅框架异常或契约违约计为 `Failed`；流程耗时按本轮所有节点 `[startedNs, endedNs]` 的最早起点到最晚终点计算，包含间隙。
- **跨流程接收**：`Receiver` 在启动前静态校验 `visionrt.receiver` 的字面量配置与接收器直接互等闭环；运行期由容量为 `workers - 1` 的 `WaitBudget` 预留生产线程，按严格递增的 `publication` 游标等待同代际会话快照。
- **快照与确认协议**：工作线程不访问任何 `QObject`，通过 `NodeSnapshot` 与合并唤醒的 `ActivityMailbox` 交付结果；启用 GUI 读回时，非循环轮次等待图像和文本读者，循环不逐轮等待。最终完成由宿主调用 `acknowledgeCompletion`，引擎才释放 `Busy` 回到 `Idle`。

### 3.3 零捆绑 Python 隔离机制（`src/python` + `src/python_bridge`）

- **隔离子进程探测（`PythonProbe`）**：以 `-I -B` 模式在独立子进程探测用户选定的解释器，强制校验主次版本与编译期一致、64 位、非 Debug、非 Free-Threaded 及 NumPy 可用。
- **零静态链接与按需预载（`PythonBackend`）**：宿主主链不静态链接 `python3*.dll` 或 `visionrt_python_bridge.dll`；运行期先精确预载探测到的 CPython DLL，再动态解析 `PythonBridgeApi.h` 的 C 符号，不使用 `PATH` 兜底。
- **代际热刷新与严格值桥（`PythonRuntime` / `PythonInterop` / `PythonStorage`）**：
  - `managed_packages.py` 以 `(包根, generation)` 隔离命名空间直接编译源码（不写 `.pyc`），要求无存活实例后才递增代际刷新；
  - 类型转换严格区分 `bool` 与数值、`None` 映射 `Missing`、Dense 非字符串数组与 OpenCV 图像以零拷贝 NumPy 视图传递，并通过 `PythonStorage` 追踪外部 `Owner` 引用计数，关闭前释放 GIL 等待全部外部视图归零。

### 3.4 工作台编排与 UI 架构（`src/ui`）

`AppController` 按职责拆分为 12 个实现文件（`AppController*.cpp`），驱动以下核心子系统：

- **增量模型层**：`NodeListModel`（150ms 运行态绿灯防抖，异常/取消/缺失零延迟切出）、`ParameterListModel`（复合键 O(1) 定位，保持编辑焦点不重建委托）、`OutputModel`（数据与下游关系双视图）、`TrainingRecordModel`（按记录身份增量同步）。
- **异步渲染与循环抑制**：`ResultPresentation` 编排四阶段图像与几何叠加；`DisplayConverter` 在后台合并转换主图与 240px 缩略图批次写入 `ThumbnailStore`，由 `ThumbnailImageProvider` 以 `image://visionrt_results` 和 `image://visionrt_training` 异步提供给 QML；循环运行时抑制图像与缩略图渲染以保证吞吐。
- **视口、ROI 与 EasyTouch**：`ImageViewport` + `RoiEditSession` + `RoiOverlay` 负责 5 种具体形状的绘制与手柄编辑（拖动预览 33ms 合批刷新参数模型）、`Alt` 像素探测及 `Ctrl+点击` 追加；`AssistPreview` 在独立工作线程执行 40ms 合并的 `IEasyTouch::hover`、`click` 与异步 `train`，并与运行时共用后台排空屏障。
- **训练草稿与自定义工具 IDE**：`TrainingSession` 隔离多数据集草稿，点选与编辑不直接修改生产模型，显式训练后发布到 `.zip` 训练归档；`ToolEditorController` + `CustomToolStore` 先校验全部草稿，再逐项删除和保存。单份声明原子写入，整批没有回滚保障。
- **正交布线与安全持久化**：`WireRouter` 依托 `visionrt_avoid` 计算同端点合并的正交路径；`UiPreferences` 在软件目录内按键合并原子读写，拒绝以默认文档覆写损坏或未知 Schema 文件。

## 4. VisionTools 工具包架构

`VisionTools`（0.1.0）采用“共享静态基座 + 3 个原生算法 DLL + 1 个包级总库 DLL + v5 声明与 Python 资产 + 独立打包和文档链路”的插件化架构，源码与构建入口见 `VisionTools/CMakeLists.txt` 与 `VisionTools/docs/README.md`。

### 4.1 源码目录与模块职责

| 源码目录 | 产物 / 角色 | 核心职责与关键模块 |
| --- | --- | --- |
| `src/common/` | `visiontools_common`（静态库） | 统一错误码（`errors/CommonToolErrors.def`、`ToolError`）、几何变换（`GeometryTransform`）、ROI 适配（`RoiSupport`）、平面标定映射（`PlanarCalibration`）、产品路径解析（`ProductPaths`）、EasyTouch 帧封装（`EasyTouchFrame.h`）、上层状态短路（`UpstreamStatus.h`）与版本信息（`Version`） |
| `src/preprocess/` | `vst_image.dll`（动态库） | 图像读取与序列缓存（`ReadImageTool`、`ImageSequence`）、图像裁剪（`ImageCropTool`）、自适应二值化（`AdaptiveBinaryTool`）、图像对齐（`AlignImageTool`）、5 类 ROI 创建（`CreateRoiTool.h`）与投影 ROI（`RoiProjectionTool`），由 `PreprocessModule.cpp` 统一注册 |
| `src/metrology/` | `vst_metrology.dll`（动态库） | 六角标定板识别与拟合（`CalibrationPlate`、`CalibrationFit`、`CalibrationModel`、`CalibrateCameraTool`）、去畸变校正（`RectifyImageTool`）、亚像素圆测量（`CircleMeasureKernel`、`CircleTool`）与行间距测量（`RowSpacingKernel`、`RowSpacingTool`、`ParameterLocation`），由 `MetrologyModule.cpp` 统一注册 |
| `src/recognition/` | `vst_recognition.dll`（动态库） | 直边训练与对齐（`StraightEdgeLocator`、`StraightEdgeProbe`、`StraightEdgeModel`、`TrainStraightBorders`、`DetermineAlignmentWithStraightBorderTool`）、基于 `InferRT::vision` 的形状/模板匹配（`TemplateMatcher`、`MatchingTraining`、`AlignByMatchingTool`、`CheckPresenceTool`、`LocateByMatchingTool`）与多区域颜色识别（`ColorModel`、`TrainColorModel`、`RecognizeColorTool`），由 `RecognitionModule.cpp` 统一注册 |
| `src/package/` | `visiontools.dll`（包级总库） | 实现 `VisionToolsPackage.cpp`，导出 `visiontoolsPackageApi()`（`PACKAGE_ABI_MAJOR = 1`），提供组件版本及 `distribution`、`modules`、`contracts_version`、`contracts_commit` 能力表 |
| `assets/tools/` | 25 份 v5 JSON 声明 | `builtin/`（23 份）与 `custom/Python/示例/`（2 份），目录结构直接映射为工作台工具库分类树 |
| `python/` | 作者 SDK 与 Python 工具包 | `author_sdk/visiontools_sdk/` 为作者 SDK 唯一源码；`builtin/logic/` 为受限表达式与条件分支包；`custom/examples/` 为 `hello_function` / `hello_class` 示例 |
| `tools/` 与 `cmake/` | 打包、校验、代码生成与文档 | `package_catalog.json`、`package_payload.py`、`package_tools.py`、`release_check.py`、`export_protocol_enums.cpp`、`build_docs.py` 与 `GenerateToolMetadata.cmake` |

### 4.2 CMake 构建拓扑、代码生成与 `InferRT::vision` 依赖

根构建 `VisionTools/CMakeLists.txt`（C++20、开启 PIC）按清晰的单向依赖拓扑组织外部库、代码生成与目标安装：

1. **核心依赖接入**：
   - `VisionRT::Contracts`：经子模块 `3rdparty/VisionRTContracts` 引入，与宿主保持同一二进制与值契约；
   - `OpenCV`：经 `cmake/ConfigOpenCV.cmake` 定位并链接至 `visiontools_common` 及各原生模块；
   - `InferRT::vision`：经 `cmake/ConfigInferRT.cmake` 通过 `find_package(InferRT CONFIG REQUIRED COMPONENTS vision)` 引入（要求存在 `include/inferrt/vision/Vision.hpp`），由 `visiontools_common`（`PUBLIC`）与 `visiontools_recognition`（`PRIVATE`）链接，支撑形状/模板匹配算子，并在安装期自动收集 `inferrt_core.dll` 与 `inferrt_vision.dll` 进入运行依赖闭包；
   - `Python`：仅在 `VISIONTOOLS_BUILD_TESTS && VISIONTOOLS_BUILD_PYTHON_TESTS` 开启时引入测试解释器，不进入任何原生 DLL 链接链。
2. **构建期代码生成与单源同步**：
   - `visionrt_generate_version_data` 生成 `build/generated/VisionToolsVersionData.h`，统一驱动版本与 Git 提交信息；
   - `cmake/GenerateToolMetadata.cmake` 在配置阶段扫描 `assets/tools/*.json` 生成 `build/generated/common/errors/ToolMetadata.h`（提供 `parameterName(tool, stage, id)`），使错误提示中的参数名称与声明 JSON 保持单一真相源；
   - `visiontools_enum_export`（`tools/export_protocol_enums.cpp`）以无业务链接的原生可执行文件生成 `build/python/visiontools_sdk/enums.py`，与 `python/author_sdk/visiontools_sdk/__init__.py` 组合为 `visiontools_author_sdk` 目标，打包时由 `tools/package_payload.py` 注入各个 Python 工具包；
   - `file(GENERATE)` 输出 `resolved_dependencies.json`（汇总 `variant`、校验器路径、作者 SDK 路径、各模块 DLL 路径与 `VisionToolsRuntime` 组件）和 `devenv_paths.txt`（`InferRT` 与 `OpenCV` 运行库目录）供打包与开发测试复用。
3. **目标链接与运行依赖闭包**：
   - `visiontools_common`（`STATIC`）作为内部公共基座，被 `visiontools_preprocess`、`visiontools_metrology`、`visiontools_recognition` 与 `visiontools` 私有链接；
   - `install(TARGETS ... RUNTIME_DEPENDENCIES ... COMPONENT VisionToolsRuntime)` 自动从 `InferRT` 与 `OpenCV` 目录解析并安装非系统 DLL（排除 `api-ms-*`、`ext-ms-*` 与 `System32`），最终在发行包 `module_index.json` 的 `runtime_files` 中固化 `bin/inferrt_core.dll`、`bin/inferrt_vision.dll`、`bin/opencv_world480.dll` 与 `bin/visiontools.dll`。

### 4.3 25 个工具分布、分类与 EasyTouch 能力

依据 `VisionTools/tools/package_catalog.json` 与 `VisionTools/dist/VisionTools.module_index.json`，当前工具包提供 **25 个可见工具**（0 内部隐藏工具），覆盖四种实现形态：

| 实现形态（`implementation.kind`） | 归属模块 / 绑定 | 数量 | 包含工具（`tool_id`） |
| --- | --- | --- | --- |
| 原生 C++（`cpp`） | `visiontools_preprocess`（`bin/vst_image.dll`） | 10 | `ReadImage`、`CropImage`、`AdaptiveThreshold`、`AlignImage`、`CreatePoint`、`CreateLine`、`CreateCircle`、`CreateRotatedRectangle`、`CreatePolygon`、`ProjectRoi` |
| 原生 C++（`cpp`） | `visiontools_metrology`（`bin/vst_metrology.dll`） | 4 | `CalibrateCamera`、`RectifyImage`、`MeasureCircle`、`MeasureRowSpacing` |
| 原生 C++（`cpp`） | `visiontools_recognition`（`bin/vst_recognition.dll`） | 5 | `DetermineAlignmentWithStraightBorder`、`DetermineAlignmentWithMatching`、`CheckPresenceWithMatching`、`LocateWithMatching`、`RecognizeColor` |
| 宿主绑定（`host`） | `visionrt.receiver`、`visionrt.select` | 2 | `ReceiveFlowResult`、`SelectBranch` |
| Python 类（`python_class`） | `python/builtin/logic`、`python/custom/examples/hello_class` | 3 | `EvaluateExpression`、`ConditionalBranch`、`HelloClass` |
| Python 函数（`python_function`） | `python/custom/examples/hello_function` | 1 | `HelloFunction` |

其中智能点选（`IEasyTouch` 伴生扩展）在原生工具侧覆盖圆测量（`CircleTool.cpp`）、行间距测量（`RowSpacingTool.cpp`）、直边对齐（`DetermineAlignmentWithStraightBorderTool.cpp`）、匹配训练与定位（`MatchingTraining.cpp`、`LocateByMatchingTool.cpp`）及对齐图像（`AlignImageTool.cpp`）。

### 4.4 包级索引、v5 声明与 Python 逻辑引擎

- **包级索引与加载校验**：发行包通过 `.visiontools-package.json`、`build_info.json` 与 `module_index.json`（`schema_version: 1`）暴露模块、声明与运行库清单；宿主 `src/core/ModuleIndex.cpp` 拒绝越包路径、重复工具身份、未知模块引用与空模块，`src/core/ToolPackage.cpp` 在发现阶段仅校验声明与文件存在而不加载 DLL。
- **v5 扁平声明与动态节点模型**：声明直接组织四阶段端口（`init_params`、`train_params`、`inputs`、`outputs`）与跨阶段引用（`"image": "inputs.1"`、`"alignment": "inputs.2"`）。智能点选能力由实现注册提供。`EvaluateExpression`（`node_model: expression`）、`ConditionalBranch`（`node_model: condition`）、`SelectBranch`（`node_model: select`）与 `ReceiveFlowResult`（`type_from`）与宿主 `NodeContracts` 协同在工程配置期派生动态端口。
- **受限 AST 表达式引擎与作者 SDK**：`EvaluateExpression` 与 `ConditionalBranch` 共用 `python/builtin/logic/common/engine.py`（基于 vendored `simpleeval`），开放白名单函数与字面量列表，禁用属性访问、导入、赋值、推导式与 lambda，并强制执行硬性资源预算（单表达式最多 4096 字符、512 AST 节点、单次求值累计最多 100000 元素、字符串最多 1000000 字符、数组 1 至 4 维、强校验 `int32` / `float64` / `bool` / `string` 与 NumPy dtype）。各 Python 包随附构建期装配的 `visiontools_sdk`（`enums.py` + `InputReader` / `success` / `failure` / `skipped` / `status`），统一上层状态短路检查（`inputs.get(0, 0)`）与整型端口输出打包。

## 5. 端到端核心数据流

1. **发现与注册流**：`ToolPackage` 读取 `module_index.json` 与声明目录，合并 `CustomToolStore` 中的用户工具并执行 Schema 校验（不加载 DLL） -> `ToolRegistry` 登记声明、宿主工具、Python 工厂与原生提供者 -> `ToolTreeModel` 投影分类树与可用性。
2. **编辑与持久化流**：QML 控件经 Request-Echo 校验提交到 `AppController` -> `ProjectEditor` 校验三阶段绑定与类型兼容性，原子更新 `ProjectDefinition` 并推进修订 -> `ProjectStorage` / `ProjectArchive` 写入 `.vrtapp`（`format_version = 10`）。
3. **运行与读回流**：`RuntimeEngine::start` 冻结配置并编译 Taskflow DAG -> 工作线程经 `NodeRuntime` 懒加载/复用实例执行原生 DLL 或 Python 桥接，发布不可变 `NodeSnapshot` -> `ActivityMailbox` 合并唤醒 GUI -> `ResultPresentation` 调度 `DisplayConverter` 后台转图并写入 `ThumbnailStore` -> QML 增量刷新节点状态、参数/输出表与视口 -> 排空后调用 `acknowledgeCompletion` 返回 `Idle`。
4. **训练与 EasyTouch 闭环**：点击训练或开启点选 -> `AssistPreview` 在独立线程调用伴生 `IEasyTouch::hover`（40ms 合并，只读语义图层）或 `click`（返回区域动作与参数建议，事务写入草稿，不自动运行） -> 用户显式触发训练 -> 后台调用 `IToolInstance::train`，将 `manifest.json`、原图与 `model.bin` 发布至 `train_params.0` 指向的 `.zip` 归档，并推进初始化修订供后续运行热重载。

## 6. 构建、测试与便携发行链路

| 阶段 | 唯一入口 | 关键设计约束 |
| --- | --- | --- |
| **构建与预设** | `tools/build.cmd`、`CMakePresets.json`、`CMakeLists.txt` | C++20 + Ninja Release；版本仅由根 `project(...)` 声明；`visionrt_python_bridge` 仅作构建依赖不进 `VisionRT.exe` 启动链接；开发树通过 `visionrt_examples` 同步 5 个综合示例 |
| **分组契约测试** | `tests/CMakeLists.txt`、`cmake/AddTest.cmake` | 按成本分组注册 130+ 项契约与基准测试（含 `sdk`、`backend`、`bridge`、`ui`、`package` 等）；UI 测试共享桌面资源锁；支持 `tools/verify_ui_notifications.cjs` 基于 CDB/PDB 做原生通知与生命周期取证 |
| **离线手册装配** | `config/doc_contract.json`、`tools/build_docs.py`、`tools/docs_integrity.py` | 合并宿主手册与 `VisionTools` 工具文档（展开 `AUTO_TOOL_REFERENCE_TOCTREE`），核对发行声明 SHA-256 与离线 HTML/CSS/图片/中文分词完整性，失败保留旧站点 |
| **工具包构建与独立打包** | `VisionTools/tools/build.cmd`、`VisionTools/tools/package_tools.py`、`VisionTools/tools/package_payload.py`、`VisionTools/tools/release_check.py` | 基于 `resolved_dependencies.json` 与 `package_catalog.json` 装配原生 DLL、运行依赖闭包（`InferRT` / `OpenCV` / `visiontools.dll`）、v5 声明与注入 `visiontools_sdk` 的 Python 包，调用宿主 `visionrt_validate_tool` 校验并通过 `release_check.py` 执行真实宿主分发契约 |
| **工具包静态与加载校验** | `tools/visionrt_validate_tool.cpp` | 支持 `--package` 与 `--load`：先校 `PackageApi`、再校声明与索引、最后加载全部模块校验工厂注册（不建执行实例） |
| **便携发行与 PE 审计** | `tools/package_app.py`、`tools/runtime_dependencies.py`、`cmake/Deploy.cmake.in` | 暂存区严格 JSON lint + `visionrt_validate_tool` + 手册声明 SHA 校验通过后才替换；读取 PE 导入表审计全闭包，拒绝发行目录出现 `python3*.dll`/`python.exe` 且禁止从 `VisionRT.exe` 可达链静态导入 CPython，输出 `package-evidence.json` |
| **安装目录所有权边界** | `tools/package_app.py`（`InstallOwnership`） | 便携目录统一承载程序与数据；升级与 `--force-clean` 按安装清单仅替换产品文件，严格保留 `custom-tools`、`assets`、`logs` 与 `ui-preferences.json` |
