# 系统要求与目录结构

VisionRT 采用 Windows 绿色便携式安装形态，无需修改系统注册表，也不向操作系统全局目录写入运行缓存。本节说明运行环境要求、目录组织边界、升级保留策略以及自动化命令行参数。

## 运行环境要求

| 项目 | 最低要求 | 推荐配置 |
| --- | --- | --- |
| **操作系统** | Windows 10 (64 位) | Windows 10 / 11 (64 位) |
| **处理器** | 4 核 x86-64 处理器 | 8 核及以上（支持多流程 Taskflow 并行调度） |
| **内存** | 8 GB RAM | 16 GB 及以上（处理高分辨率批次图像与模板训练） |
| **显卡 / 显示** | 支持 Direct3D 11 或软件渲染，1280 x 720 | 1920 x 1080 及以上分辨率，支持硬件加速 |
| **磁盘空间** | 1 GB 可用空间 | 预留 5 GB 以上存放图像样本、训练资源包与日志 |
| **Python 环境（可选）** | 仅运行自定义 Python 工具或表达式工具时需要 | 64 位非调试版 CPython（匹配宿主构建主次版本）并安装 NumPy |

```{note}
VisionRT 发行包**不内置 Python 解释器**。全部原生 C++ 工具（图像读取、预处理、标定校正、圆/行距测量、直边/匹配对齐、颜色识别、存在性检测等）开箱即用；仅当您使用 {ref}`tool-EvaluateExpression` 或自定义 Python 工具时，才需按 {doc}`../concepts/python_environment` 选择外部解释器。
```

## 便携目录结构与所有权边界

整个安装目录可以整体复制到另一台 Windows 机器直接运行。安装目录严格区分**产品发行文件**（升级时自动校验并更新）与**用户运行资产**（升级时始终保留，绝不覆盖）：

![VisionRT 便携安装目录结构与产品和用户数据所有权边界图](../_images/install_layout.svg)

| 路径 | 归属 | 用途说明 |
| --- | --- | --- |
| `VisionRT.exe` 及宿主 / Qt / OpenCV DLL | 产品文件 | 工作台主程序与运行库，不含外部 CPython 运行时。 |
| `tools/` | 产品文件 | 随包部署的 `VisionTools` 原生工具包、声明 JSON、模块索引与内建 Python 示例。 |
| `doc/` | 产品文件 | 与当前工具包声明严格匹配的离线 HTML 说明文档（入口 `doc/index.html` 与清单 `doc/doc_manifest.json`）。 |
| `examples/` | 产品文件 | 五个随包综合示例 `.vrtapp` 工程、集中测试图像与预训练资源包（只读保护，修改需另存）。 |
| `install-manifest.json` | 产品文件 | 记录本次部署安装的全部产品文件所有权清单，保障后续升级精准替换、不误删用户文件。 |
| `custom-tools/` | **用户数据** | 通过自定义工具编辑器创建的 Python 工具声明（`.json`）与脚本目录。 |
| `assets/` | **用户数据** | 训练工具发布时默认分配的 `.zip` 训练资源包目录（含训练原图与模型文件）。 |
| `logs/` | **用户数据** | 按日期轮转的运行日志文件，记录应用诊断与运行期错误。 |
| `ui-preferences.json` | **用户数据** | 持久化保存平台设置（Python 解释器路径、日志等级、内建编辑开关）、EasyTouch 偏好与最近打开工程列表。 |

```{important}
为了确保整目录可便携移动，工作台在启动时会主动禁用 Qt 磁盘着色器缓存，并将所有偏好、用户工具和日志统一落在当前安装目录下。请确保您对安装目录具备读写权限（不要将软件解压到需要管理员提权的 `C:\Program Files` 只读目录中直接运行）。
```

## 升级部署与用户数据保护

当使用新版安装包或工具包覆盖部署到同一安装目录时，部署器会依据 `install-manifest.json` 校验文件所有权：

- **产品文件**：旧版不再包含的产品文件会被自动清理，新版主程序、工具包、配套示例与离线手册同步更新。
- **用户数据**：`custom-tools/`、`assets/`、`logs/`、`ui-preferences.json` 以及您自行保存在目录中的工程文件均不属于产品所有权，升级过程中**完整保留**。
- **文档与工具版本联动**：离线文档与发行工具声明通过 SHA 摘要绑定，确保手册中的端口契约表与当前安装的 `tools/` 始终完全一致。

## 命令行启动参数

除直接双击 `VisionRT.exe` 外，软件支持通过命令行参数快速打开工程、指定并发线程数或执行自动化验证：

```powershell
# 启动时直接打开指定工程并自动执行一次
.\VisionRT.exe --project "D:\Projects\inspection.vrtapp" --run-once

# 指定 Taskflow 并行工作线程数（正整数，默认取 max(2, CPU 核心数)）
.\VisionRT.exe --workers 8 --project "D:\Projects\inspection.vrtapp"

# 选中指定节点并输出界面截图后自动退出（常用于自动化验收）
.\VisionRT.exe --project "examples\综合示例\多分支视觉检测\多分支视觉检测.vrtapp" `
  --select-node 5 --run-once --screenshot "D:\out\circle.png" --screenshot-delay 1500
```

| 参数 | 说明 |
| --- | --- |
| `--help` / `--version` | 输出命令行帮助或当前 VisionRT 版本号。 |
| `--workers <count>` | 指定运行时 Taskflow 并发工作线程数（必须为正整数）。 |
| `--project <file>` | 启动后自动加载指定的 `.vrtapp` 工程文件。 |
| `--select-node <nodeId>` | 与 `--project` 配合，启动加载后自动选中指定编号的节点。 |
| `--select-image <stage:port>` | 启动后自动切换至指定阶段与端口的图像输出（例如 `outputs:2`）。 |
| `--run-once` | 与 `--project` 配合，工程加载完成后自动执行一次全流程。 |
| `--screenshot <path>` | 等待界面稳定后截取主窗口画面保存到指定 PNG 文件并自动退出。 |
| `--screenshot-delay <ms>` | 截图前等待延迟（毫秒，默认 `1000`）。 |
