# VisionRT 说明文档

VisionRT 是面向工业视觉检测、定位引导与精密测量的图形化低代码工作台。通过将采集、预处理、标定测量、对齐识别、逻辑分支与自定义 Python 工具以数据流形式组合为工程（`.vrtapp`），您可以在零胶水代码的前提下完成算法调试、样本训练、多流程并行调度与产线部署。

本手册随发行包完整离线安装，覆盖从入门上手、界面操作、核心运行机制、全部内建工具参考到综合示例工程与 Python 扩展开发的完整知识体系。

<div class="portal-grid">
  <a class="portal-card" href="getting_started/quickstart.html">
    <div class="portal-card-title">快速上手与示例实战</div>
    <div class="portal-card-desc">了解端到端构建流程，跟随内置示例工程一步步熟悉界面区域、拖拽工具、建立连线、查看结果与调参保存。</div>
    <div class="portal-card-cta">从这里开始 →</div>
  </a>
  <a class="portal-card" href="workbench/overview.html">
    <div class="portal-card-title">工作台界面与交互</div>
    <div class="portal-card-desc">掌握七大功能区布局、流程画布与多页签、图像视口与 ROI 手柄编辑、四阶段参数与输出面板以及快捷键。</div>
    <div class="portal-card-cta">熟悉工作台 →</div>
  </a>
  <a class="portal-card" href="tool_reference/index.html">
    <div class="portal-card-title">工具参考手册</div>
    <div class="portal-card-desc">查阅全部内建工具与 Python 示例工具的算法原理、配置步骤、端口契约、参数调优策略与业务状态码释义。</div>
    <div class="portal-card-cta">查阅全部工具 →</div>
  </a>
  <a class="portal-card" href="examples/index.html">
    <div class="portal-card-title">综合示例与扩展开发</div>
    <div class="portal-card-desc">拆解五个随包工业视觉工程，学习自定义工具编辑器、Python 扩展开发规范以及高频故障的快速诊断方法。</div>
    <div class="portal-card-cta">深入应用开发 →</div>
  </a>
</div>

## 推荐阅读路径

- **首次接触 VisionRT**：依次阅读 {doc}`getting_started/quickstart` 与 {doc}`getting_started/first_project_walkthrough`，10 分钟内跑通首个视觉检测工程并掌握核心操作闭环。
- **日常方案搭建与调参**：按需查阅 {doc}`workbench/viewport_and_roi`、{doc}`workbench/parameters_and_outputs` 及 {doc}`concepts/training_and_easytouch`，并在左侧**工具参考**中按分类直达目标工具页。
- **学习完整产线范式**：从 {doc}`examples/index` 挑选与您场景相近的示例工程（如多分支测量、标定去畸变、线缆识色或引脚检测），对照节点链路和实测结果举一反三。
- **开发自定义算法**：先在 {doc}`concepts/python_environment` 配置并校验外部 CPython 环境，再阅读 {doc}`tool_development/tool_editor` 与 {doc}`tool_development/python_tools`。

```{tip}
左侧顶部搜索栏支持**离线中文分词与英文标识符混合检索**。您可以直接输入工具中文名（如「通过匹配确定对齐」）、英文工具标识（如 `DetermineAlignmentWithMatching`）、核心概念（如 `EasyTouch`、`缺失值`、`标定`）或故障现象关键词，立即定位目标章节。
```

```{toctree}
:maxdepth: 2
:hidden:
:caption: 入门与总览

getting_started/quickstart
getting_started/first_project_walkthrough
getting_started/installation
```

```{toctree}
:maxdepth: 2
:hidden:
:caption: 工作台界面

workbench/overview
workbench/library_and_canvas
workbench/viewport_and_roi
workbench/parameters_and_outputs
workbench/settings_and_logs
workbench/shortcuts
```

```{toctree}
:maxdepth: 2
:hidden:
:caption: 核心概念与机制

concepts/ports_and_dataflow
concepts/execution_and_status
concepts/training_and_easytouch
concepts/python_environment
```

<!-- AUTO_TOOL_REFERENCE_TOCTREE -->

```{toctree}
:maxdepth: 2
:hidden:
:caption: 示例与扩展开发

examples/index
tool_development/tool_editor
tool_development/python_tools
```

```{toctree}
:maxdepth: 2
:hidden:
:caption: 辅助与故障诊断

reference/troubleshooting
reference/glossary
```
