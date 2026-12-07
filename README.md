# GP-MeasureDrag-Cpp

REAPER C++ 扩展版 **GP-MeasureDrag** —— 拖动小节线改拍速，目标是把 Lua 版做成真正嵌入 arrange 的原生扩展。

## 当前状态

**骨架阶段**：DLL 能加载、能注册 action、能弹窗。

- ✅ C++ 扩展工程（MSVC）
- ✅ `REAPER_PLUGIN_ENTRY` 加载
- ✅ 注册 Action：`GP: Toggle MeasureDrag`
- ⏳ 原生面板窗口
- ⏳ arrange 时间轴 overlay
- ⏳ 拖动小节线实时改 tempo

## 构建

需要 **Visual Studio**（带 MSVC）和 **Windows SDK**。

```bat
build.bat
```

产物：`build\reaper_gp_measuredrag.dll`

脚本会自动调用 `vcvars64.bat`，编译参数：

```
cl /LD /EHsc /O2 /std:c++17 /utf-8 /I sdk src\main.cpp /link /OUT:build\reaper_gp_measuredrag.dll user32.lib
```

> `/utf-8` 是必须的：源码里有中文提示，不加的话 MSVC 会按 GBK 解析报错。

## 安装

把 `build\reaper_gp_measuredrag.dll` 复制到：

```
%APPDATA%\REAPER\UserPlugins\
```

启动 REAPER，在 Action List 里搜索：

```
GP: Toggle MeasureDrag
```

绑定快捷键或放到工具栏即可。

## 目录结构

```
GP-MeasureDrag-Cpp/
├── src/
│   └── main.cpp          # 扩展入口
├── sdk/                  # REAPER SDK 头文件
│   ├── reaper_plugin.h
│   └── reaper_plugin_functions.h
├── build.bat             # 编译脚本
├── build/                # 产物（不入库）
└── README.md
```

## SDK

来自 [justinfrankel/reaper-sdk](https://github.com/justinfrankel/reaper-sdk)（官方 C/C++ 扩展 mini-SDK）。

## 与 Lua 版的关系

Lua 版仍然可用，仓库在 [NaughtDZ/GP-MeasureDrag](https://github.com/NaughtDZ/GP-MeasureDrag)。

C++ 版要解决 Lua 版做不到的事：

- 真正画在 arrange 时间轴条里（overlay）
- 拖动时不受 `defer` 帧率限制
- 直接 hook 鼠标、原生绘制

## License

MIT

