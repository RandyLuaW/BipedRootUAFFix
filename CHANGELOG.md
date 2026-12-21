# Changelog

All notable changes to **Biped Root UAF CTD Fix** (`BipedRootUAFFix`) are documented here.
Format follows [Keep a Changelog](https://keepachangelog.com/); versioning uses `MAJOR.MINOR.PATCH`.

## [1.0.0] - 2026-12-21

First public release targeting **Skyrim Special Edition 1.5.97** (`SKSE64 2.0.20+`, Address Library SE format 1).

### Added
- **Layer 1 — GarbageCollector Slot `[2]` Ordering Guard** (`bEnableGCOrderFix = true`):
  - Atomically replaces `GarbageCollector` `slotTable[2]` (`REL::ID 516916`, `.data`) at `kInputLoaded`/`kDataLoaded` without patching `.text`.
  - Defers `NiRefObject` / skeleton `BSFadeNode` pops from Slot `[2]` (`storage+0x50`) while Slot `[1]` (`tempBipedAnims`, `storage+0x78`) is non-empty, delegating one pop per call to Slot `[1]` (`REL::ID 35510`) so `GarbageCollector::Collect`'s per-frame time budget is strictly respected.
- **Layer 2 — `BipedAnim::root` Lifetime Pinning** (`bEnableRootPinFix = true`):
  - Installs paired, self-checked `0xE8` call hooks at `Character::SetBiped+0x2B` (`REL::ID 39190+0x2B` → `35497`) and `BipedAnim::~BipedAnim+0x12` (`REL::ID 15491+0x12` → `15494`, chaining cleanly through Immersive Equipment Displays' `15494` prologue hook).
  - Pins `BipedAnim::root` (`"NPC Root [Root]"`) via `IncRefCount()` until `RemoveAllParts` completes, then releases outside a leaf mutex and hands off `refCount == 1` early-free catches to `AddTempNiObject` (`35495`).
  - Covers non-GC early-free paths (including `PlayerCharacter` skipping GC Slot `[2]` in `TESObjectREFR::Set3D` and external `BSTSmartPointer<BipedAnim>` holders outliving Slot `[1]`).
- Optional `Data/SKSE/Plugins/BipedRootUAFFix.ini` toggles (`bEnableGCOrderFix`, `bEnableRootPinFix`, `bVerboseLog`) and save/reload counter telemetry (`slot2Deferred`, `pinned`, `unpinned`, `activePins`, `uafPrevented`).
- Strict runtime version gate (safely disables on unsupported runtimes) and pre-install byte-pattern self-checks.
- FOMOD installer package (`BipedRootUAFCTDFix-1.0.0-SE-FOMOD.zip`, MO2 and Vortex compatible, validated against `ModConfig5.0.xsd`) with Standard and Diagnostic Logging presets.
