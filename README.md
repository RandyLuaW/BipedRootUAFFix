<div align="center">

# Biped Root UAF CTD Fix

**A minimal dual-layer SKSE64 plugin for Skyrim SE 1.5.97 that prevents the vanilla `BipedAnim::root` dangling raw-pointer Use-After-Free CTD during `GarbageCollector` teardown and 3D unload.**

[![License](https://img.shields.io/badge/license-MITNC--1.0%20(source--available)-lightgrey.svg)](LICENSE)
[![C++](https://img.shields.io/badge/C%2B%2B-23-blue.svg)](https://en.cppreference.com/w/cpp/23)
[![Platform](https://img.shields.io/badge/platform-Skyrim%20SE%201.5.97-lightgrey.svg)](#requirements)
[![Release](https://img.shields.io/badge/release-v1.0.0-informational.svg)](https://github.com/RandyLuaW/BipedRootUAFFix/releases/tag/v1.0.0)

English ｜ [简体中文](README.zh-CN.md) ｜ [Releases](https://github.com/RandyLuaW/BipedRootUAFFix/releases)

</div>

---

## What this is

In Skyrim Special Edition 1.5.97, `BipedAnim::root` (`+0x08`) holds a **non-owning raw `NiNode*` pointer** to the actor's `"NPC Root [Root]"` skeleton node (initialized in `BipedAnim::BipedAnim` / `BipedAnim::SetRoot` without `IncRefCount`).

When an actor unloads 3D in `TESObjectREFR::Set3D(nullptr)` (`REL::ID 19302`):

1. `Character::SetBiped(empty)` (`REL::ID 39190`) passes the old `BipedAnim` to `GarbageCollector::AddTempBipedAnim` (`REL::ID 35497`), queuing it into **GC Slot `[1]`** (`storage+0x68`).
2. `TESObjectREFR::Set3D` then passes the old skeleton `BSFadeNode` to `GarbageCollector::AddTempNiObject` (`REL::ID 35495`), queuing it into **GC Slot `[2]`** (`storage+0x50`) — or, for `PlayerCharacter`, skipping Slot `[2]` and releasing the skeleton synchronously.

Unlike `GarbageCollector::Clear` (`REL::ID 35503`), which explicitly drains all of Slot `[1]` before touching Slot `[2]`, the per-frame `GarbageCollector::Collect` (`REL::ID 35501`) polls its 8 slots round-robin with a persistent cursor under a per-frame time budget. Whenever Slot `[2]` frees the skeleton before `BipedAnim::~BipedAnim` (`REL::ID 15491`) runs — or when an external `BSTSmartPointer<BipedAnim>` holder outlives Slot `[1]` — `BipedAnim::RemovePart` (`REL::ID 15496`) dereferences the freed `BipedAnim::root` inside `GetObjectByName` (`SkyrimSE.exe+0D419DD` / `REL::ID 74481+0x6D`), triggering an access violation CTD.

It is a pure SKSE DLL plugin: **no ESP/ESL, no Papyrus scripts, and zero save footprint**. Safe to install or remove mid-save.

## How the fix works

Two independent, complementary layers protect both GC and non-GC teardown paths:

1. **Layer 1 — GarbageCollector Slot `[2]` Ordering Guard (`bEnableGCOrderFix = true`)**
   - Atomically replaces `slotTable[2]` (`REL::ID 516916`, writable `.data` section, zero `.text` code patch) at `kInputLoaded`/`kDataLoaded`.
   - Whenever `storage->tempBipedAnims.size()` (`storage+0x78`) is non-zero, Slot `[2]` delegates one pop to Slot `[1]` (`REL::ID 35510`), guaranteeing Slot `[1]` drains first while strictly respecting `Collect`'s per-frame QPC time budget.
2. **Layer 2 — `BipedAnim::root` Lifetime Pinning (`bEnableRootPinFix = true`)**
   - After validating `.text` bounds, preceding instruction bytes, and `0xE8` opcodes, installs paired `write_call<5>` hooks at `Character::SetBiped+0x2B` (`39190+0x2B` → `35497`) and `BipedAnim::~BipedAnim+0x12` (`15491+0x12` → `15494`).
   - Pins `biped->root` via `IncRefCount()` before queuing and releases it outside a leaf mutex after `RemoveAllParts` finishes. If `refCount == 1` at release (catching a non-GC early-free UAF), hands the node back to GC Slot `[2]` via `AddTempNiObject` (`35495`) when GC is active, or frees it synchronously during shutdown/`Clear`.

## What this does not do

- Does not fix unrelated Skyrim CTDs (missing masters, broken NIFs/animations, script corruption, or out-of-memory crashes).
- Does not replace or disable SSE Engine Fixes — keep `MemoryManager = true` enabled; TBB merely exposes the underlying vanilla UAF deterministically.
- Does not support Skyrim AE 1.6.x, AE 1.7.x, or Skyrim VR in v1.0.0. On unsupported runtimes the plugin logs an explicit message and disables itself safely without patching memory.

## Requirements

| Component | Requirement |
|---|---|
| Game | **Skyrim Special Edition 1.5.97** only |
| SKSE64 | `2.0.20` or newer |
| Address Library | [Address Library for SKSE Plugins](https://www.nexusmods.com/skyrimspecialedition/mods/32444) (SE format 1 — `version-1-5-97-0.bin`) |

## Quick start

1. Download `BipedRootUAFCTDFix-1.0.0-SE-FOMOD.zip` from [GitHub Releases](https://github.com/RandyLuaW/BipedRootUAFFix/releases) (or Nexus Mods).
2. Install via **Mod Organizer 2** or **Vortex** and select **Standard (Recommended)** (or **Diagnostic Logging** for verbose first-run verification).
3. Launch Skyrim SE 1.5.97 via SKSE64 and verify `Documents\My Games\Skyrim Special Edition\SKSE\BipedRootUAFFix.log`:

```text
[Layer2] Installed paired root-pin hooks: SetBiped+0x2B (...), BipedDtor+0x12 (...)
[Layer1/kInputLoaded] Installed GC slot[2] ordering guard at ...
[Summary] Active state: Layer1(GCOrder)=true, Layer2(RootPin)=true
```

Saving (`F5`) or reloading writes a concise summary line:

```text
[Stats/kSaveGame] slot2Deferred=..., pinned=..., unpinned=..., activePins=..., uafPrevented=...
```

## Configuration

Optional file at `Data/SKSE/Plugins/BipedRootUAFFix.ini` (UTF-8; missing file uses defaults):

```ini
[Settings]
bEnableGCOrderFix = true
bEnableRootPinFix = true
bVerboseLog = false
```

## Compatibility

- **Immersive Equipment Displays (IED) v1.7.4**: Fully compatible, including `BackgroundCloneNPC=2`. IED is **not** the root cause of this crash; IED hooks `15494` prologue and `35492` (`+0x05AA0C5`), whereas this plugin hooks `15491+0x12`, `39190+0x2B`, and `.data` `slotTable[2]` — zero overlap regardless of load order.
- **SSE Engine Fixes**: Fully compatible; keep `MemoryManager = true` enabled.
- **Simple Dual Sheath, po3_Tweaks, po3_LightPlacer, skyrim-freeze-fix, LoadingFlow, Threshold**: Fully compatible (zero overlapping hooks).

## Building

See [docs/BUILDING.md](docs/BUILDING.md) for Visual Studio 2022, CMake, and CommonLibSSE-NG SE build instructions.

## Disclaimer and License

This software is provided **"AS IS"**, without warranty of any kind. Back up your saves before installing any SKSE plugin. This project is not affiliated with, endorsed by, or sponsored by Bethesda Softworks, ZeniMax Media, or the SKSE team.

Licensed under the **MIT + NO CLAUDE License (MITNC-1.0)** (`SPDX-License-Identifier: LicenseRef-MITNC-1.0`). See [LICENSE](LICENSE), [NOTICE.txt](NOTICE.txt), and [THIRD-PARTY-NOTICES.txt](THIRD-PARTY-NOTICES.txt).

> **Note on license classification:** Because Section 2 excludes Anthropic, PBC and its Affiliates, models, and crawlers (*Excluded Parties*), MITNC-1.0 is a **source-available** custom license rather than an OSI-approved open-source license. For all non-Excluded parties, standard MIT permissions apply subject to Section 1 (Notice and Flow-Down) and Section 2 (No Claude Exclusion).
