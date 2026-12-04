# 综合示例

VisionRT 安装包自带五个贴近真实产线的综合示例工程，全部位于安装目录下的 `examples/综合示例/`，可直接通过主菜单 **文件 -> 打开示例…** 一键加载体验。

## 能力矩阵与选型导览

您可以根据自己的检测任务、是否涉及模型训练以及当前是否已配置外部 Python 环境，快速挑选最匹配的参考工程：

| 示例工程 | 典型工业场景 | 涉及训练 | 需 Python 环境 | 核心使用工具 |
| --- | --- | --- | --- | --- |
| {doc}`multi_branch_inspection` | 同源图像并行提取与精密几何圆测量 | 否 | 否 | {ref}`tool-ReadImage`、{ref}`tool-ProjectROI`、{ref}`tool-CropImage`、{ref}`tool-AdaptiveThreshold`、{ref}`tool-MeasureCircle` |
| {doc}`cable_color_recognition` | 工件直边定位补偿与多工位颜色判别 | 是 | 否 | {ref}`tool-ReadImage`、{ref}`tool-DetermineAlignmentWithStraightBorder`、{ref}`tool-RecognizeColor` |
| {doc}`ruler_calibration_measurement` | 平面相机标定与物理毫米级周期行距测量 | 是 | 是 | {ref}`tool-ReadImage`、{ref}`tool-CalibrateCamera`、{ref}`tool-MeasureRowSpacing`、{ref}`tool-EvaluateExpression` |
| {doc}`distorted_ruler_rectification` | 强畸变镜头标定、去畸变图像校正与精密统计 | 是 | 是 | {ref}`tool-ReadImage`、{ref}`tool-CalibrateCamera`、{ref}`tool-RectifyImage`、{ref}`tool-MeasureRowSpacing`、{ref}`tool-EvaluateExpression` |
| {doc}`bent_pin_inspection` | 多帧批量匹配对齐、表达式门控与双数据集引脚存在性检测 | 是 | 是 | {ref}`tool-ReadImage`、{ref}`tool-DetermineAlignmentWithMatching`、{ref}`tool-EvaluateExpression`、{ref}`tool-CheckPresenceWithMatching` |

## 使用随包示例的三条约定

1. **原始示例只读保护**：安装目录 `examples/` 下的 `.vrtapp` 文件不可直接覆盖保存。如需调整参数或改建流程，请按 `Ctrl+Shift+S`（**文件 -> 另存为…**）保存到个人目录后再操作。
2. **相对路径基于安装目录**：示例中引用的集中图片目录（`examples/images/`）与预训练 `.zip` 资源包（各示例 `assets/` 子目录）均相对安装根目录解析，整包拷贝到其他机器也能直接运行。
3. **练习重新训练请另设模型路径**：如果您希望在副本工程中练习重新标注与训练模型，请先在节点的「训练」参数页把模型路径改为新的 `.zip` 文件路径，再点击应用训练，以免覆盖示例自带的预训练资源包。

```{note}
标注「需 Python 环境」的三个示例包含了 {ref}`tool-EvaluateExpression` 节点用于统计汇总或动态公差计算。在运行它们前，请先按 {doc}`../concepts/python_environment` 配置好匹配主次版本的外部 64 位 CPython 与 NumPy 环境。
```

```{toctree}
:maxdepth: 1

multi_branch_inspection
cable_color_recognition
ruler_calibration_measurement
distorted_ruler_rectification
bent_pin_inspection
```
