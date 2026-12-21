Biped Root UAF CTD Fix (BipedRootUAFFix) v1.0.0
===============================================
Author: RandyLua (GitHub: @RandyLuaW)
Repository: https://github.com/RandyLuaW/BipedRootUAFFix
License: MIT + NO CLAUDE License (MITNC-1.0) — source-available (see licenses/)

TARGET RUNTIME
--------------
- Strictly Skyrim Special Edition v1.5.97
- SKSE64 2.0.20+
- Address Library for SKSE Plugins (SE format 1 / version-1-5-97-0.bin)
- Pure SKSE DLL plugin: no ESP/ESL, no Papyrus scripts, zero save footprint.

WHAT IT FIXES
-------------
Prevents the vanilla Skyrim SE 1.5.97 BipedAnim::root dangling raw-pointer
Use-After-Free CTD (SkyrimSE.exe+0D419DD / REL::ID 74481+0x6D -> 15496+0xFF ->
15494+0x5E -> 15491+0x17 -> GarbageCollector::Collect) via two complementary
layers:

  1. Layer 1 (bEnableGCOrderFix = true): Defers GarbageCollector Slot [2]
     (NiRefObject / skeleton BSFadeNode) pops while Slot [1] (BipedAnim) is
     non-empty, delegating one pop per call to Slot [1] under the vanilla
     per-frame time budget.
  2. Layer 2 (bEnableRootPinFix = true): Pins BipedAnim::root ("NPC Root [Root]")
     via IncRefCount() from AddTempBipedAnim until BipedAnim::~BipedAnim
     finishes RemoveAllParts, covering non-GC early-free paths (PlayerCharacter
     Set3D and external BSTSmartPointer<BipedAnim> holders).

HOW TO VERIFY
-------------
After launching Skyrim SE 1.5.97 via SKSE, inspect:
  Documents\My Games\Skyrim Special Edition\SKSE\BipedRootUAFFix.log

You should see:
  [Layer2] Installed paired root-pin hooks: ...
  [Layer1/kInputLoaded] Installed GC slot[2] ordering guard ...
  [Summary] Active state: Layer1(GCOrder)=true, Layer2(RootPin)=true

Saving (F5) or reloading after moving through doors writes a summary line:
  [Stats/kSaveGame] slot2Deferred=..., pinned=..., unpinned=..., activePins=..., uafPrevented=...

CONFIGURATION
-------------
Edit SKSE\Plugins\BipedRootUAFFix.ini to toggle either layer or bVerboseLog.
Keep SSE Engine Fixes MemoryManager = true enabled; it is NOT the root cause.
