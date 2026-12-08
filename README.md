# GP-MeasureDrag-Cpp（已归档）

> **状态：实验性，已归档，不再维护。**
> 实际使用的版本是 Lua 版：<https://github.com/NaughtDZ/GP-MeasureDrag>

## 为什么归档

这个仓库的目标是把 Lua 版的能力做成原生 C++ 扩展（可停靠窗口、arrange overlay）。
工程骨架、动作注册、原生面板、拖动改拍速、双模式、批量 MIDI 写回都跑通了，
但**始终无法复现 Lua 版的音符对齐精度**，最终放弃。

## 已解决的技术问题（记录下来备查）

调试过程中踩到的坑，都是实测确认过的：

| 问题 | 结论 |
|---|---|
| `Error: init failed` | `REAPERAPI_LoadAPI` **返回 0 才是成功**（返回未解析函数数）。写成 `if (!REAPERAPI_LoadAPI(...))` 会把成功当成失败。 |
| 插件根本不被加载 | DLL 文件名必须以 `reaper_` 开头；导出符号必须叫 `ReaperPluginEntry`。 |
| 小节号整体错一位 | `GetTempoTimeSigMarker` 的 `measureposOut` 是 **0-based**。改用 `TimeMap2_timeToBeats` 从时间反查小节号更稳妥。 |
| 缩放时画面拖影 | 窗口类必须带 `CS_HREDRAW \| CS_VREDRAW`，并处理 `WM_SIZE` 全量重绘。 |
| 拖动后第 13 小节飞到片段末尾 | `EnsureMarkerAtMeasure` 在拖拽点插入 marker 后，「前一段」的查找必须用 `measure < m`（严格小于），否则会选中自己，段长度变 0，解出的 BPM 被 clamp 到 1.0。 |
| `MIDI_GetAllEvts` 读不到数据 | **NeedBig 参数传 `nullptr` 不会回填 `sz`**。必须先给一块真实缓冲区，返回 false 时 `sz` 才是所需大小。 |
| 批量写回匹配不上音符 | 缓冲布局确实是 `{int offset, char flag, int msglen, msg[]}`；且 `MIDI_GetNote` 的 PPQ 与缓冲里的 tick **同单位**（比例 = 1.0，不假设 1/960 QN）。 |
| 网格吸附吸到看不见的线 | `SnapToGrid` 会返回非配置网格的点；`GetSetProjectGrid` 的 `division` 单位是全音符（0.25 = 四分音符），直接用还是乘 4 需实测确认。 |

## 未解决的关键差异：音符对齐精度

Lua 版能精确对齐，C++ 版不行。已排除的因素：

- 小节线落点误差：`target == actual`，**0.000 ms**
- 音符写回位置误差：`want == got`，**0.000 ms**
- PPQ 无小数，无 tick 量化损失

即**数据层三个环节的误差全为 0**，但主界面观察仍有偏移。
推测问题在**吸附目标的选择**（吸到了音符尾而非头，或吸到了非预期目标），
但未能在归档前定位。

## 性能数据（仅供记录）

| 写回方式 | 2790 音符耗时 | 精度 |
|---|---|---|
| 逐音符 `MIDI_SetNote` | 约 640–830 ms | 精确（double PPQ） |
| 批量 `MIDI_SetAllEvts` | **3.7 ms** | 受 tick 量化限制 |

批量路径快 200 倍以上，但如果追求完全精确，仍需逐音符写回。

## 构建

```bat
build.bat
```

需要 Visual Studio（MSVC）和 Windows SDK。`/utf-8` 必须，源码含中文。

产物：`build\reaper_gp_measuredrag.dll`，复制到 `%APPDATA%\REAPER\UserPlugins\`。

## 目录

```
src/main.cpp          全部实现（约 1900 行）
sdk/                  REAPER 扩展 SDK 头文件
build.bat             MSVC 构建脚本
_archived/            归档时留下的 DLL 与调试日志
```

## 许可

MIT
