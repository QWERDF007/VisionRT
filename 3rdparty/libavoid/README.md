# libavoid

VisionRT 的流程画布使用 libavoid 计算正交避障连线。构建入口见 [ConfigLibavoid.cmake](../../cmake/ConfigLibavoid.cmake)。

- 上游：[Adaptagrams](https://github.com/mjwybrow/adaptagrams)，目录 `cola/libavoid`，基点 `840ebcff20dbba36ad03a2160edf7cbaf9859984`。
- 导入版本：[VisionRT 分支提交 8045a6b](https://github.com/QWERDF007/adaptagrams/commit/8045a6b86206567d6e5e06a6ff21083f0a7e3a32)。相对上游仅修改 `assertions.h`：MSVC 调试构建使用标准断言，不依赖 MFC 的 `afx.h` 或 `ASSERT`。
- 更新时按固定提交导入上述目录顶层的 `.cpp` 和 `.h`，核对 CMake 源文件清单，保留源码头声明，并运行 `libavoid_contract` 和 `wire_router_contract`。
