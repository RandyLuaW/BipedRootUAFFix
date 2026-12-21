<div align="center">

# Biped Root UAF CTD Fix

**面向《上古卷轴 5：天际》SE 1.5.97 的轻量级双层 SKSE64 修复插件：根治原版引擎 `BipedAnim::root` 裸指针悬空（Use-After-Free）闪退。**

[![License](https://img.shields.io/badge/license-MITNC--1.0%20(source--available)-lightgrey.svg)](LICENSE)
[![C++](https://img.shields.io/badge/C%2B%2B-23-blue.svg)](https://en.cppreference.com/w/cpp/23)
[![Platform](https://img.shields.io/badge/platform-Skyrim%20SE%201.5.97-lightgrey.svg)](#前置要求)
[![Release](https://img.shields.io/badge/release-v1.0.0-informational.svg)](https://github.com/RandyLuaW/BipedRootUAFFix/releases/tag/v1.0.0)

[English](README.md) ｜ 简体中文 ｜ [Releases](https://github.com/RandyLuaW/BipedRootUAFFix/releases)

</div>

---

## 这是什么

在 Skyrim Special Edition 1.5.97 中，`BipedAnim::root`（`+0x08`）以**无引用计数的裸 `NiNode*` 指针**保存角色骨架节点 `"NPC Root [Root]"`（由 `BipedAnim::BipedAnim` / `BipedAnim::SetRoot` 写入，不增加引用计数）。

当角色卸载 3D 进入 `TESObjectREFR::Set3D(nullptr)`（`REL::ID 19302`）时：

1. `Character::SetBiped(empty)`（`REL::ID 39190`）将旧 `BipedAnim` 交给 `GarbageCollector::AddTempBipedAnim`（`REL::ID 35497`），压入 **GC 槽 `[1]`**（`storage+0x68`）。
2. 随后 `TESObjectREFR::Set3D` 将旧骨架 `BSFadeNode` 交给 `GarbageCollector::AddTempNiObject`（`REL::ID 35495`），压入 **GC 槽 `[2]`**（`storage+0x50`）；而对 `PlayerCharacter` 则直接跳过槽 `[2]` 同步释放。

与显式先排空槽 `[1]` 再排空槽 `[2]` 的 `GarbageCollector::Clear`（`REL::ID 35503`）不同，每帧执行的 `GarbageCollector::Collect`（`REL::ID 35501`）采用持久化游标在 8 个槽位间按单帧时间预算轮询。一旦槽 `[2]` 抢先释放骨架，或外部 `BSTSmartPointer<BipedAnim>` 持有者使 `BipedAnim` 晚于槽 `[1]` 析构，`BipedAnim::RemovePart`（`REL::ID 15496`）就会在 `GetObjectByName`（`SkyrimSE.exe+0D419DD` / `REL::ID 74481+0x6D`）中解引用已释放的 `BipedAnim::root`，触发访问冲突闪退。

本模组为纯 SKSE DLL 插件：**无 ESP/ESL、无 Papyrus 脚本、零存档残留**，可随时安全安装或卸载。

## 修复原理

插件采用互补的双层防御，同时覆盖 GC 路径与非 GC 早释路径：

1. **第一层 — GarbageCollector 槽 `[2]` 排序守卫（`bEnableGCOrderFix = true`）**
   - 在 `kInputLoaded` / `kDataLoaded` 阶段原子替换 `.data` 段中的 `slotTable[2]`（`REL::ID 516916`，不修改 `.text` 代码段）。
   - 当槽 `[1]`（`storage+0x78`）非空时，将槽 `[2]` 本次弹出委托给槽 `[1]`（`REL::ID 35510`）弹出 1 个 `BipedAnim`，确保槽 `[1]` 永远先排空，同时严格遵循 `Collect` 单帧时间预算不引起卡顿。
2. **第二层 — `BipedAnim::root` 生命周期引用计数保活（`bEnableRootPinFix = true`）**
   - 经 `.text` 边界、前导指令字节与 `0xE8` 操作码双重自检后，成对 `write_call<5>` 挂钩 `Character::SetBiped+0x2B`（`39190+0x2B` → `35497`）与 `BipedAnim::~BipedAnim+0x12`（`15491+0x12` → `15494`）。
   - 入队前对 `biped->root` 调用 `IncRefCount()` 保活，待 `RemoveAllParts` 完整执行完毕后在叶锁外释放；若释放时检测到 `refCount == 1`（拦截到真实非 GC 早释 UAF），则在 GC 活跃时通过 `AddTempNiObject`（`35495`）优雅交回槽 `[2]`，关机/`Clear` 时直接同步释放。

## 它不做什么

- 不修复与此根因无关的闪退（缺失前置、损坏模型/动画、脚本异常或显存/内存耗尽）。
- 不替代也不要求关闭 SSE Engine Fixes — 请保持 `MemoryManager = true` 开启；TBB 只是把原版静默 UAF 稳定暴露出来，而非元凶。
- v1.0.0 不支持 Skyrim AE 1.6.x、AE 1.7.x 或 Skyrim VR；在非 1.5.97 运行时下插件会记录明确日志并安全自停用，不修改任何内存。

## 前置要求

| 组件 | 要求 |
|---|---|
| 游戏本体 | **仅限 Skyrim Special Edition 1.5.97** |
| SKSE64 | `2.0.20` 或更高版本 |
| Address Library | [Address Library for SKSE Plugins](https://www.nexusmods.com/skyrimspecialedition/mods/32444)（SE format 1 — `version-1-5-97-0.bin`） |

## 快速开始

1. 从 [GitHub Releases](https://github.com/RandyLuaW/BipedRootUAFFix/releases)（或 Nexus Mods）下载 `BipedRootUAFCTDFix-1.0.0-SE-FOMOD.zip`。
2. 使用 **Mod Organizer 2** 或 **Vortex** 安装，向导中选择 **Standard (Recommended)**（如需首次验证详细事件，可选 **Diagnostic Logging**）。
3. 通过 SKSE64 启动游戏，检查 `Documents\My Games\Skyrim Special Edition\SKSE\BipedRootUAFFix.log`：

```text
[Layer2] Installed paired root-pin hooks: SetBiped+0x2B (...), BipedDtor+0x12 (...)
[Layer1/kInputLoaded] Installed GC slot[2] ordering guard at ...
[Summary] Active state: Layer1(GCOrder)=true, Layer2(RootPin)=true
```

正常游玩存档（`F5`）或读档后会输出统计摘要行：

```text
[Stats/kSaveGame] slot2Deferred=..., pinned=..., unpinned=..., activePins=..., uafPrevented=...
```

## 配置说明

可选配置文件位于 `Data/SKSE/Plugins/BipedRootUAFFix.ini`（UTF-8；文件缺失时自动采用默认值）：

```ini
[Settings]
bEnableGCOrderFix = true
bEnableRootPinFix = true
bVerboseLog = false
```

## 兼容性

- **Immersive Equipment Displays (IED) v1.7.4**：完全兼容，包括开启 `BackgroundCloneNPC=2`。IED **并非**该闪退元凶；IED 挂钩位于 `15494` 函数头与 `35492`（`+0x05AA0C5`），本插件位于 `15491+0x12`、`39190+0x2B` 与 `.data` `slotTable[2]`，无论加载先后均零冲突。
- **SSE Engine Fixes**：完全兼容，请继续保持 `MemoryManager = true` 开启。
- **Simple Dual Sheath、po3_Tweaks、po3_LightPlacer、skyrim-freeze-fix、LoadingFlow、Threshold**：完全兼容，无任何挂点重叠。

## 从源码构建

详见 [docs/BUILDING.md](docs/BUILDING.md)（Visual Studio 2022、CMake 与 CommonLibSSE-NG SE 静态 CRT 构建步骤）。

## 免责与许可声明

本软件按**「原样」（AS IS）**提供，不附带任何明示或默示担保；安装任何 SKSE 插件前请先备份存档。本项目与 Bethesda Softworks、ZeniMax Media 或 SKSE 团队无任何隶属、背书或赞助关系。

本项目采用 **MIT + NO CLAUDE License (MITNC-1.0)**（`SPDX-License-Identifier: LicenseRef-MITNC-1.0`），完整正文与声明见 [LICENSE](LICENSE)、[NOTICE.txt](NOTICE.txt) 与 [THIRD-PARTY-NOTICES.txt](THIRD-PARTY-NOTICES.txt)。

> **许可性质说明**：由于第 2 节明确排除 Anthropic, PBC 及其关联方、模型与爬虫（*Excluded Parties*），MITNC-1.0 属于**源码公开（source-available）**自定义许可，而非 OSI 认证开源许可。对所有非排除方，适用标准 MIT 授权，但须遵守第 1 节（声明与向下传递）与第 2 节（No Claude Exclusion）。
