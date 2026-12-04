# Python 自定义工具开发

当内建原生工具无法覆盖特定专有算法、复杂数学统计或定制文件协议时，您可以通过 Python 编写自定义工具并无缝接入 VisionRT 的强类型数据流、图像视口与并发执行引擎。

```{important}
开发与运行自定义 Python 工具前，请先在「设置 -> 平台设置」中完成外部 CPython 与 NumPy 环境的配置与探测校验，详见 {doc}`../concepts/python_environment`。
```

## 函数工具与类工具生命周期

VisionRT 支持**函数工具**与**类工具**两种 Python 实现形态，内置示例 {ref}`tool-HelloFunction` 与 {ref}`tool-HelloClass` 分别提供了完整可运行的参考模板：

| 形态 | 适用场景 | 生命周期方法 |
| --- | --- | --- |
| **函数工具** | 无状态纯计算、单步图像处理、轻量数据转换。 | 只需实现入口函数（等同 `execute`）；不支持 `init_params`。若需在函数上声明训练或释放钩子，可通过函数属性挂载。 |
| **类工具** | 需要预加载模型权重、维护初始化状态、缓存查找表或支持训练发布的算法。 | 实例化类对象后按需调用 `initialize`、`train`、`execute` 与 `release`。 |

### 生命周期调度规则

1. **按声明要求方法**：只有工具 JSON 声明了 `init_params` 时才要求实现 `initialize`；只有声明了 `train_params` 时才要求实现 `train`。
2. **`model_path` 自动注入**：当工具声明了训练模型路径且当前节点解析出非空路径时，运行时会在调用 `initialize` 前将解析后的路径写入目标对象的 `target.model_path` 属性。
3. **实例复用与释放**：只要节点的初始化参数、模型路径与初始化修订号未变化，连续运行会复用同一个 Python 类实例；配置变化或执行「运行时复位」时，平台调用 `release` 并等待外部存储释放后再销毁实例。

### 类工具骨架示例

```python
import numpy as np


class GainOffsetTool:
    def initialize(self, init_params):
        # 仅当工具声明了 init_params 时调用；若配置了模型路径，self.model_path 已就绪
        self.gain = init_params.get(1, 1.0)

    def execute(self, inputs):
        # 图像端口传入 NumPy 数组列表（每个元素对应批次中的一帧）
        images = inputs.get(1)
        if images is None:
            return {"outputs": {0: 1, 1: "缺少上游输入图像", 2: None}}

        offset = inputs.get(2, 0.0)
        result_images = []
        for img in images:
            scaled = np.clip(img.astype(np.float64) * self.gain + offset, 0, 255).astype(np.uint8)
            result_images.append(scaled)

        return {
            "outputs": {
                0: 0,
                1: "",
                2: result_images,
            },
            "detail": f"处理完成，共 {len(result_images)} 帧",
        }

    def release(self):
        # 释放大内存缓存或外部句柄
        pass
```

## 返回值契约

`execute` 与 `train` 的返回值必须是一个 Python `dict`，且遵守严格字段约束：

- **允许的顶层键**：仅允许包含 `outputs`（必需）与 `detail`（可选字符串，用于附带详细诊断文本），出现未知顶层键会被桥接层拒绝。
- **`outputs` 键必须是已声明的整型端口编号**：
  - `0`：业务状态码（`int`，`0` 表示业务成功，正整数表示工具自定义业务未达标状态）；
  - `1`：状态消息（`str`，UTF-8 中文或英文可读描述）；
  - `2` 及以上：您在工具编辑器中声明的全部业务输出端口。
- **业务成功必须发布全部业务输出**：当返回状态码 `0` 时，声明的每个业务输出都必须给出符合声明类型的值（或允许时的 `None`）；状态码非 `0` 时，未产出的业务输出返回 `None`（映射为 `Missing`）。

## 精确类型映射与零拷贝图像视图

`visionrt_python_bridge` 在原生 `PortValue` 与 Python 对象之间执行**严格类型匹配，拒绝隐式类型转换**：

| VisionRT 声明类型 | Python 侧对应类型 | 严格约束说明 |
| --- | --- | --- |
| 整数 (`int`) | `int`（`int32` 范围） | **严格拒绝 `bool`**（虽然 Python 中 `isinstance(True, int)` 为真，但桥接层显式禁止用 `bool` 充当整数），且不得超出 32 位有符号整数上下界。 |
| 浮点 (`double`) | `float`（`float64`） | **严格拒绝 `bool`**、拒绝 `NaN` 与 `Infinity` 非有限数。 |
| 布尔 (`bool`) | `bool` | 仅接受精确 `True` / `False`。 |
| 字符串 (`string`) | `str` | 必须为合法 UTF-8 字符串。 |
| 缺失值 (`Missing`) | `None` | 任何阶段缺失值均精确映射为 `None`，与空列表 `[]` 或 `0` 严格区分。 |
| 1~4 维数值/布尔数组 | `numpy.ndarray` | 仅精确匹配 `np.int32`、`np.float64`、`np.bool_`；连续数组以零拷贝视图导出并通过 capsule 保活底层所有权，非连续或只读数组自动安全拷贝。 |
| 字符串数组 | 嵌套 `list[str]` | 按声明维度对应 1~4 层 Python 列表。 |
| 图像 (`image`) | `list[numpy.ndarray]` | 与 OpenCV 像素存储建立零拷贝视图（单帧图像为长度为 1 的列表，多帧批次对应多元素列表），保留原通道与位深。 |
| 具体 ROI 形状 | 嵌套坐标列表 / 结构 | 转换错误会携带精确字段路径以便快速定位。 |
| 训练集 (`training_set`) | 数字 ID 字典（含 `field_types`） | 仅用于 `train` 方法接收训练样本元数据与回填原图。 |

```{warning}
从 Python 返回整数数组时请显式指定 `dtype=np.int32`，返回浮点数组时指定 `dtype=np.float64`。在 Windows 64 位 NumPy 中默认整型有时随版本表现为 `int32` 或 `int64`，显式声明 `dtype` 可彻底避免跨环境类型不匹配报错。
```

## 热刷新与调试建议

- **无需重启的热重载**：VisionRT 受管包加载器每次均从 `.py` 源码直接编译加载，不读写 `.pyc` 缓存文件。修改脚本保存后，只需确保流程处于空闲状态（必要时先点击顶部「运行时复位」释放旧实例），再点击 **工具 -> 刷新 Python 工具**，平台即递增加载代际并启用最新代码。
- **快速单步调试**：在画布中直接**双击自定义工具节点卡片**执行单节点运行，随后打开右下角 **日志** 窗口查看包含精确行号与堆栈的 Python 异常诊断信息。
- **官方双示例参考**：可直接查阅并克隆 {ref}`tool-HelloFunction` 与 {ref}`tool-HelloClass`，对照真实声明与脚本快速上手。
