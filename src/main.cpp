// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Copyright (c) 2026 RandyLua (GitHub: @RandyLuaW)

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>

#include <spdlog/sinks/basic_file_sink.h>

namespace logger = SKSE::log;
using namespace std::literals;

// Verify exact SE 1.5.97 BipedAnim layout at compile time.
static_assert(sizeof(RE::BipedAnim) == 0x2778, "Unexpected RE::BipedAnim size for SE 1.5.97");
static_assert(offsetof(RE::BipedAnim, root) == 0x08, "Unexpected RE::BipedAnim::root offset");

namespace
{
    constexpr std::string_view kPluginName = "BipedRootUAFFix"sv;
    constexpr REL::Version     kPluginVersion{ 1, 0, 0, 0 };
    constexpr std::string_view kPluginVersionStr = "1.0.0"sv;

    // Verified Skyrim SE 1.5.97 REL::IDs (from SkyrimSE.exe 1.5.97 + version-1-5-97-0.bin):
    //   514180 (+0x01EBEB30): GarbageCollector** g_singleton (.data)
    //   516915 (+0x02F26AD8): GarbageCollector slotTable[1] -> Slot1_PopBipedAnim (.data)
    //   516916 (+0x02F26AE0): GarbageCollector slotTable[2] -> Slot2_PopNiRefObject (.data)
    //   35510  (+0x005AB4E0): GC_Slot1_PopBipedAnim(GCStorage* storage) -> pops storage+0x68 (count at +0x78)
    //   35511  (+0x005AB570): GC_Slot2_PopNiRefObject(GCStorage* storage) -> pops storage+0x50 (count at +0x60)
    //   35495  (+0x005AA4C0): GarbageCollector::AddTempNiObject(GC* this, NiObject* obj)
    //   35497  (+0x005AA6B0): GarbageCollector::AddTempBipedAnim(GC* this, BSTSmartPointer<BipedAnim>& biped)
    //   39190  (+0x00693E00): Character::SetBiped (vtable+0x408); +0x2B = E8 call 35497 (preceded by 48 8B D7)
    //   15491  (+0x001C60A0): BipedAnim::~BipedAnim; +0x12 = E8 call 15494 (preceded by 48 8B D9)
    //   15494  (+0x001C61A0): BipedAnim::RemoveAllParts (IED hooks prologue here, NOT 15491+0x12)
    constexpr std::uint64_t kID_GCSingleton       = 514180;
    constexpr std::uint64_t kID_GCSlotTable1      = 516915;
    constexpr std::uint64_t kID_GCSlotTable2      = 516916;
    constexpr std::uint64_t kID_GCSlot1Pop        = 35510;
    constexpr std::uint64_t kID_GCSlot2Pop        = 35511;
    constexpr std::uint64_t kID_GCAddTempNiObject = 35495;
    constexpr std::uint64_t kID_GCAddTempBiped    = 35497;
    constexpr std::uint64_t kID_CharacterSetBiped = 39190;
    constexpr std::uint64_t kID_BipedAnimDtor     = 15491;
    constexpr std::uint64_t kID_BipedRemoveAll    = 15494;

    constexpr std::uintptr_t kOff_SetBipedCallAddTempBiped = 0x2B;
    constexpr std::uintptr_t kOff_BipedDtorCallRemoveAll   = 0x12;
    constexpr std::uintptr_t kOff_GCStorageBipedCount      = 0x78;

    using GCSlotPopFn       = std::uint32_t (*)(void* a_storage);
    using GCAddTempBipedFn  = void (*)(void* a_gc, RE::BSTSmartPointer<RE::BipedAnim>* a_biped);
    using GCAddTempNiObjFn  = void (*)(void* a_gc, RE::NiObject* a_obj);
    using BipedRemoveAllFn  = void (*)(RE::BipedAnim* a_biped);

    struct Config
    {
        bool enableGCOrderFix = true;   // Layer 1: defer GC slot[2] NiRefObject pop while slot[1] BipedAnim queue is non-empty
        bool enableRootPinFix = true;   // Layer 2: pin BipedAnim::root refcount from AddTempBipedAnim until ~BipedAnim completes RemoveAllParts
        bool verboseLog       = false;  // Extra per-event diagnostics (keep false in normal play)
    };

    Config g_config{};

    // Layer 1 state
    std::atomic<bool>          g_layer1Installed{ false };
    std::atomic<GCSlotPopFn>   g_origSlot1Pop{ nullptr };
    std::atomic<GCSlotPopFn>   g_origSlot2Pop{ nullptr };
    std::atomic<std::uint64_t> g_slot2DeferredCount{ 0 };

    // Layer 2 state
    bool                                         g_layer2Installed = false;
    REL::Relocation<GCAddTempBipedFn>            g_origAddTempBiped;
    REL::Relocation<BipedRemoveAllFn>            g_origRemoveAllParts;
    REL::Relocation<GCAddTempNiObjFn>            g_addTempNiObject;
    void**                                       g_gcSingletonPtr = nullptr;

    // Raw NiNode* values (manually IncRefCount/DecRefCount) so process exit teardown
    // never invokes DecRefCount on torn-down game allocator memory.
    std::mutex                                   g_pinMutex;
    std::unordered_map<RE::BipedAnim*, RE::NiNode*> g_pinnedRoots;
    std::atomic<std::size_t>                     g_activePinCount{ 0 };

    std::atomic<std::uint64_t> g_totalPinnedCount{ 0 };
    std::atomic<std::uint64_t> g_totalUnpinnedCount{ 0 };
    std::atomic<std::uint64_t> g_uafPreventedCount{ 0 };
    std::atomic<std::uint64_t> g_lastReportedPinned{ 0 };
    std::atomic<std::uint64_t> g_lastReportedDeferred{ 0 };

    std::string Trim(std::string_view a_sv)
    {
        std::size_t start = 0;
        while (start < a_sv.size() && std::isspace(static_cast<unsigned char>(a_sv[start]))) {
            ++start;
        }
        std::size_t end = a_sv.size();
        while (end > start && std::isspace(static_cast<unsigned char>(a_sv[end - 1]))) {
            --end;
        }
        return std::string{ a_sv.substr(start, end - start) };
    }

    std::string ToLower(std::string a_s)
    {
        std::transform(a_s.begin(), a_s.end(), a_s.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        return a_s;
    }

    bool ParseBool(std::string_view a_val, bool a_default)
    {
        const auto s = ToLower(Trim(a_val));
        if (s == "1" || s == "true" || s == "yes" || s == "on") {
            return true;
        }
        if (s == "0" || s == "false" || s == "no" || s == "off") {
            return false;
        }
        return a_default;
    }

    void LoadConfig()
    {
        const std::filesystem::path iniPath = "Data/SKSE/Plugins/BipedRootUAFFix.ini";
        std::error_code ec;
        const bool exists = std::filesystem::exists(iniPath, ec);
        if (ec) {
            logger::warn("Failed to stat '{}': {}; using defaults", iniPath.string(), ec.message());
            return;
        }
        if (!exists) {
            logger::info("No INI found at '{}'; using defaults (GCOrderFix={}, RootPinFix={}, VerboseLog={})",
                iniPath.string(), g_config.enableGCOrderFix, g_config.enableRootPinFix, g_config.verboseLog);
            return;
        }

        std::ifstream in(iniPath, std::ios::binary);
        if (!in.is_open()) {
            logger::warn("Failed to open '{}'; using defaults", iniPath.string());
            return;
        }

        std::string line;
        bool firstLine = true;
        while (std::getline(in, line)) {
            if (firstLine) {
                firstLine = false;
                if (line.size() >= 3 &&
                    static_cast<unsigned char>(line[0]) == 0xEF &&
                    static_cast<unsigned char>(line[1]) == 0xBB &&
                    static_cast<unsigned char>(line[2]) == 0xBF) {
                    line.erase(0, 3);
                } else if (line.size() >= 2 &&
                    ((static_cast<unsigned char>(line[0]) == 0xFF && static_cast<unsigned char>(line[1]) == 0xFE) ||
                     (static_cast<unsigned char>(line[0]) == 0xFE && static_cast<unsigned char>(line[1]) == 0xFF))) {
                    logger::warn("INI '{}' appears to be UTF-16 encoded (unsupported; save as UTF-8); using defaults", iniPath.string());
                    return;
                }
            }
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            if (const auto comment = line.find_first_of(";#"); comment != std::string::npos) {
                line.resize(comment);
            }
            const auto eq = line.find('=');
            if (eq == std::string::npos) {
                continue;
            }
            const auto key = ToLower(Trim(std::string_view(line).substr(0, eq)));
            const auto val = Trim(std::string_view(line).substr(eq + 1));
            if (key == "benablegcorderfix") {
                g_config.enableGCOrderFix = ParseBool(val, g_config.enableGCOrderFix);
            } else if (key == "benablerootpinfix") {
                g_config.enableRootPinFix = ParseBool(val, g_config.enableRootPinFix);
            } else if (key == "bverboselog") {
                g_config.verboseLog = ParseBool(val, g_config.verboseLog);
            }
        }

        logger::info("Loaded '{}': bEnableGCOrderFix={}, bEnableRootPinFix={}, bVerboseLog={}",
            iniPath.string(), g_config.enableGCOrderFix, g_config.enableRootPinFix, g_config.verboseLog);
    }

    bool IsInTextSegment(std::uintptr_t a_addr, std::size_t a_len) noexcept
    {
        const auto seg = REL::Module::get().segment(REL::Segment::textx);
        const auto base = seg.address();
        const auto end  = base + seg.size();
        return a_addr >= base && a_addr + a_len <= end;
    }

    bool IsInDataSegment(std::uintptr_t a_addr, std::size_t a_len) noexcept
    {
        const auto seg = REL::Module::get().segment(REL::Segment::data);
        const auto base = seg.address();
        const auto end  = base + seg.size();
        return a_addr >= base && a_addr + a_len <= end;
    }

    template <std::size_t N>
    bool VerifyCall5Site(
        const char*                        a_label,
        std::uintptr_t                     a_callSite,
        const std::array<std::uint8_t, N>& a_expectedPreBytes,
        std::uintptr_t                     a_expectedTarget)
    {
        if (!IsInTextSegment(a_callSite - N, N + 5)) {
            logger::error("[SelfCheck] {}: address 0x{:X} is outside .text segment", a_label, a_callSite);
            return false;
        }

        const auto* prePtr = reinterpret_cast<const std::uint8_t*>(a_callSite - N);
        if (std::memcmp(prePtr, a_expectedPreBytes.data(), N) != 0) {
            logger::error("[SelfCheck] {}: prologue/preceding bytes mismatch at 0x{:X}", a_label, a_callSite - N);
            return false;
        }

        const auto* sitePtr = reinterpret_cast<const std::uint8_t*>(a_callSite);
        if (sitePtr[0] != 0xE8) {
            logger::error("[SelfCheck] {}: expected opcode 0xE8 at 0x{:X}, found 0x{:02X}", a_label, a_callSite, sitePtr[0]);
            return false;
        }

        std::int32_t disp = 0;
        std::memcpy(&disp, sitePtr + 1, sizeof(disp));
        const auto decodedTarget = static_cast<std::uintptr_t>(
            static_cast<std::intptr_t>(a_callSite + 5) + static_cast<std::intptr_t>(disp));

        if (decodedTarget != a_expectedTarget) {
            logger::warn("[SelfCheck] {}: call target at 0x{:X} is 0x{:X} (vanilla 0x{:X}); another plugin may have chained a hook, will chain cleanly",
                a_label, a_callSite, decodedTarget, a_expectedTarget);
        } else {
            logger::info("[SelfCheck] {}: verified E8 call at 0x{:X} -> 0x{:X}", a_label, a_callSite, decodedTarget);
        }
        return true;
    }

    // =========================================================================
    // Layer 1: GC Slot[2] (NiRefObject) defers while Slot[1] (BipedAnim) > 0
    // =========================================================================
    std::uint32_t Slot2_DeferUntilBipedEmpty(void* a_storage) noexcept
    {
        if (a_storage) {
            const auto bipedCount = *reinterpret_cast<const std::uint32_t*>(
                reinterpret_cast<const std::byte*>(a_storage) + kOff_GCStorageBipedCount);
            if (bipedCount != 0) {
                const auto total = g_slot2DeferredCount.fetch_add(1, std::memory_order_relaxed) + 1;
                if (g_config.verboseLog && (total <= 20 || (total % 1000) == 0)) {
                    logger::info("[GCOrder] Deferred slot[2] NiRefObject pop while slot[1] has {} BipedAnim(s) (total deferred={})",
                        bipedCount, total);
                }
                return g_origSlot1Pop.load(std::memory_order_acquire)(a_storage);
            }
        }
        return g_origSlot2Pop.load(std::memory_order_acquire)(a_storage);
    }

    void TryInstallLayer1(const char* a_stage)
    {
        if (!g_config.enableGCOrderFix || g_layer1Installed.load(std::memory_order_acquire)) {
            return;
        }

        const auto gcSingAddr  = REL::ID(kID_GCSingleton).address();
        const auto slot1Addr   = REL::ID(kID_GCSlotTable1).address();
        const auto slot2Addr   = REL::ID(kID_GCSlotTable2).address();
        const auto expectSlot1 = REL::ID(kID_GCSlot1Pop).address();
        const auto expectSlot2 = REL::ID(kID_GCSlot2Pop).address();

        if (!IsInDataSegment(gcSingAddr, sizeof(void*)) ||
            !IsInDataSegment(slot1Addr, sizeof(void*)) ||
            !IsInDataSegment(slot2Addr, sizeof(void*))) {
            logger::error("[Layer1/{}] GC globals outside .data segment (sing=0x{:X}, s1=0x{:X}, s2=0x{:X}); refusing install",
                a_stage, gcSingAddr, slot1Addr, slot2Addr);
            return;
        }

        void* gcSingleton = *reinterpret_cast<void* const*>(gcSingAddr);
        if (!gcSingleton) {
            logger::info("[Layer1/{}] GarbageCollector singleton not yet initialized; will retry later", a_stage);
            return;
        }

        auto* slot1Ptr = reinterpret_cast<GCSlotPopFn*>(slot1Addr);
        auto* slot2Ptr = reinterpret_cast<GCSlotPopFn*>(slot2Addr);
        const auto curSlot1 = std::atomic_ref<GCSlotPopFn>(*slot1Ptr).load(std::memory_order_acquire);
        const auto curSlot2 = std::atomic_ref<GCSlotPopFn>(*slot2Ptr).load(std::memory_order_acquire);

        if (!curSlot1 || !curSlot2) {
            logger::info("[Layer1/{}] GC slot table not yet populated; will retry later", a_stage);
            return;
        }

        if (reinterpret_cast<std::uintptr_t>(curSlot1) != expectSlot1 ||
            reinterpret_cast<std::uintptr_t>(curSlot2) != expectSlot2) {
            logger::error("[Layer1/{}] GC slot table mismatch: slot[1]=0x{:X} (expect 0x{:X}), slot[2]=0x{:X} (expect 0x{:X}); refusing install",
                a_stage,
                reinterpret_cast<std::uintptr_t>(curSlot1), expectSlot1,
                reinterpret_cast<std::uintptr_t>(curSlot2), expectSlot2);
            return;
        }

        g_origSlot1Pop.store(curSlot1, std::memory_order_release);
        g_origSlot2Pop.store(curSlot2, std::memory_order_release);
        std::atomic_thread_fence(std::memory_order_release);

        std::atomic_ref<GCSlotPopFn>(*slot2Ptr).store(&Slot2_DeferUntilBipedEmpty, std::memory_order_release);
        g_layer1Installed.store(true, std::memory_order_release);

        logger::info("[Layer1/{}] Installed GC slot[2] ordering guard at 0x{:X} (orig slot[1]=0x{:X}, orig slot[2]=0x{:X})",
            a_stage, slot2Addr, expectSlot1, expectSlot2);
    }

    // =========================================================================
    // Layer 2: Pin BipedAnim::root refcount from AddTempBipedAnim -> ~BipedAnim
    // =========================================================================
    void Hook_AddTempBipedAnim(void* a_gc, RE::BSTSmartPointer<RE::BipedAnim>* a_bipedPtr)
    {
        RE::NiNode* replacedOldRoot = nullptr;

        if (a_bipedPtr) {
            if (auto* biped = a_bipedPtr->get(); biped && biped->root) {
                auto* root = biped->root;
                // Only pin live NiRefObject instances (refCount > 0).
                if (root->GetRefCount() > 0) {
                    bool newlyPinned = false;
                    try {
                        std::scoped_lock lk(g_pinMutex);
                        auto [it, inserted] = g_pinnedRoots.try_emplace(biped, root);
                        if (inserted) {
                            root->IncRefCount();  // atomic lock inc; zero callbacks
                            g_activePinCount.fetch_add(1, std::memory_order_release);
                            newlyPinned = true;
                        } else if (it->second != root) {
                            replacedOldRoot = it->second;
                            root->IncRefCount();
                            it->second = root;
                        }
                    } catch (...) {
                        // Never allow C++ allocation exceptions to cross engine hook boundaries.
                    }
                    if (newlyPinned) {
                        const auto total = g_totalPinnedCount.fetch_add(1, std::memory_order_relaxed) + 1;
                        if (g_config.verboseLog && (total <= 20 || (total % 500) == 0)) {
                            logger::info("[RootPin] Pinned biped=0x{:X} root=0x{:X} refCount={} (totalPinned={}, active={})",
                                reinterpret_cast<std::uintptr_t>(biped),
                                reinterpret_cast<std::uintptr_t>(root),
                                root->GetRefCount(),
                                total,
                                g_activePinCount.load(std::memory_order_relaxed));
                        }
                    }
                }
            }
        }

        if (replacedOldRoot) {
            replacedOldRoot->DecRefCount();
        }

        g_origAddTempBiped(a_gc, a_bipedPtr);
    }

    void Hook_DtorRemoveAllParts(RE::BipedAnim* a_biped)
    {
        // Run original RemoveAllParts (chains seamlessly through IED's prologue hook on 15494)
        // while our pinned root reference guarantees biped->root stays alive.
        g_origRemoveAllParts(a_biped);

        if (!a_biped || g_activePinCount.load(std::memory_order_acquire) == 0) {
            return;
        }

        RE::NiNode* pinnedRoot = nullptr;
        {
            std::scoped_lock lk(g_pinMutex);
            if (auto it = g_pinnedRoots.find(a_biped); it != g_pinnedRoots.end()) {
                pinnedRoot = it->second;
                g_pinnedRoots.erase(it);
                g_activePinCount.fetch_sub(1, std::memory_order_release);
            }
        }

        if (!pinnedRoot) {
            return;
        }

        g_totalUnpinnedCount.fetch_add(1, std::memory_order_relaxed);

        // If refCount == 1 right now, every other owner (including BSFadeNode / GC slot[2] or
        // PlayerCharacter's direct Set3D release) already dropped this node while BipedAnim was
        // still alive: our pin literally just prevented a Use-After-Free crash!
        if (pinnedRoot->GetRefCount() == 1) {
            const auto saved = g_uafPreventedCount.fetch_add(1, std::memory_order_relaxed) + 1;
            if (saved <= 25 || (saved % 100) == 0) {
                logger::info("[RootPin] Prevented dangling BipedAnim::root UAF #{} (biped=0x{:X}, root=0x{:X}, activePins={})",
                    saved,
                    reinterpret_cast<std::uintptr_t>(a_biped),
                    reinterpret_cast<std::uintptr_t>(pinnedRoot),
                    g_activePinCount.load(std::memory_order_relaxed));
            }
            // Hand off destruction to GC slot[2] if GC is active (AddTempNiObject checks TLS[0x678]
            // and is a safe no-op during GC Clear / shutdown, where DecRefCount destroys synchronously).
            if (g_gcSingletonPtr && g_addTempNiObject.address() != 0) {
                if (void* gc = *g_gcSingletonPtr) {
                    g_addTempNiObject(gc, pinnedRoot);
                }
            }
        }

        // Always release outside g_pinMutex.
        pinnedRoot->DecRefCount();
    }

    void InstallLayer2()
    {
        if (!g_config.enableRootPinFix) {
            logger::info("[Layer2] Disabled via INI");
            return;
        }

        const auto setBipedAddr  = REL::ID(kID_CharacterSetBiped).address();
        const auto addBipedAddr  = REL::ID(kID_GCAddTempBiped).address();
        const auto bipedDtorAddr = REL::ID(kID_BipedAnimDtor).address();
        const auto removeAllAddr = REL::ID(kID_BipedRemoveAll).address();
        const auto addNiObjAddr  = REL::ID(kID_GCAddTempNiObject).address();
        const auto gcSingAddr    = REL::ID(kID_GCSingleton).address();

        const auto siteAddBiped  = setBipedAddr + kOff_SetBipedCallAddTempBiped;
        const auto siteRemoveAll = bipedDtorAddr + kOff_BipedDtorCallRemoveAll;

        // Verified preceding bytes in SkyrimSE.exe 1.5.97:
        //   SetBiped+0x28: 48 8B D7  (mov rdx, rdi)
        //   BipedDtor+0x0F: 48 8B D9 (mov rbx, rcx)
        constexpr std::array<std::uint8_t, 3> kPreSetBiped{ 0x48, 0x8B, 0xD7 };
        constexpr std::array<std::uint8_t, 3> kPreBipedDtor{ 0x48, 0x8B, 0xD9 };

        // Validate BOTH hooks before patching EITHER (atomic pair: never pin without unpin!).
        const bool ok1 = VerifyCall5Site("Character::SetBiped+0x2B", siteAddBiped, kPreSetBiped, addBipedAddr);
        const bool ok2 = VerifyCall5Site("BipedAnim::~BipedAnim+0x12", siteRemoveAll, kPreBipedDtor, removeAllAddr);
        const bool ok3 = IsInTextSegment(addNiObjAddr, 16) && IsInDataSegment(gcSingAddr, sizeof(void*));

        if (!ok1 || !ok2 || !ok3) {
            logger::error("[Layer2] Self-check failed (ok1={}, ok2={}, ok3={}); refusing to install Layer 2 hooks",
                ok1, ok2, ok3);
            return;
        }

        {
            std::scoped_lock lk(g_pinMutex);
            g_pinnedRoots.reserve(256);
        }

        g_addTempNiObject = addNiObjAddr;
        g_gcSingletonPtr  = reinterpret_cast<void**>(gcSingAddr);

        auto& trampoline = SKSE::GetTrampoline();
        g_origAddTempBiped   = trampoline.write_call<5>(siteAddBiped, &Hook_AddTempBipedAnim);
        g_origRemoveAllParts = trampoline.write_call<5>(siteRemoveAll, &Hook_DtorRemoveAllParts);
        g_layer2Installed    = true;

        logger::info("[Layer2] Installed paired root-pin hooks: SetBiped+0x2B (0x{:X} -> orig 0x{:X}), BipedDtor+0x12 (0x{:X} -> orig 0x{:X})",
            siteAddBiped, g_origAddTempBiped.address(),
            siteRemoveAll, g_origRemoveAllParts.address());
    }

    void LogStatsIfChanged(const char* a_eventName)
    {
        const auto pinned   = g_totalPinnedCount.load(std::memory_order_relaxed);
        const auto unpinned = g_totalUnpinnedCount.load(std::memory_order_relaxed);
        const auto active   = g_activePinCount.load(std::memory_order_relaxed);
        const auto deferred = g_slot2DeferredCount.load(std::memory_order_relaxed);
        const auto saved    = g_uafPreventedCount.load(std::memory_order_relaxed);

        const auto prevPinned   = g_lastReportedPinned.exchange(pinned, std::memory_order_relaxed);
        const auto prevDeferred = g_lastReportedDeferred.exchange(deferred, std::memory_order_relaxed);

        if (pinned != prevPinned || deferred != prevDeferred || saved > 0) {
            logger::info("[Stats/{}] slot2Deferred={}, pinned={}, unpinned={}, activePins={}, uafPrevented={}",
                a_eventName, deferred, pinned, unpinned, active, saved);
        }
    }

    void OnSKSEMessage(SKSE::MessagingInterface::Message* a_msg)
    {
        if (!a_msg) {
            return;
        }

        switch (a_msg->type) {
        case SKSE::MessagingInterface::kInputLoaded:
            TryInstallLayer1("kInputLoaded");
            break;
        case SKSE::MessagingInterface::kDataLoaded:
            TryInstallLayer1("kDataLoaded");
            if (g_config.enableGCOrderFix && !g_layer1Installed.load(std::memory_order_acquire)) {
                logger::warn("[Layer1/kDataLoaded] GC ordering guard did not install; Layer 2 root pinning remains active as fallback");
            }
            logger::info("[Summary] Active state: Layer1(GCOrder)={}, Layer2(RootPin)={}",
                g_layer1Installed.load(std::memory_order_acquire), g_layer2Installed);
            break;
        case SKSE::MessagingInterface::kPreLoadGame:
            LogStatsIfChanged("kPreLoadGame");
            break;
        case SKSE::MessagingInterface::kSaveGame:
            LogStatsIfChanged("kSaveGame");
            break;
        case SKSE::MessagingInterface::kNewGame:
            LogStatsIfChanged("kNewGame");
            break;
        default:
            break;
        }
    }

    bool InitLogger() noexcept
    {
        try {
            auto path = logger::log_directory();
            if (!path) {
                return false;
            }
            *path /= "BipedRootUAFFix.log"sv;

            auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(path->string(), true);
            auto log  = std::make_shared<spdlog::logger>("global log"s, std::move(sink));
            log->set_level(spdlog::level::info);
            log->flush_on(spdlog::level::info);
            spdlog::set_default_logger(std::move(log));
            spdlog::set_pattern("[%H:%M:%S.%e] [%l] %v");
            return true;
        } catch (...) {
            return false;
        }
    }
}

SKSEPluginInfo(
    .Version              = kPluginVersion,
    .Name                 = kPluginName,
    .Author               = "RandyLua"sv,
    .SupportEmail         = ""sv,
    .StructCompatibility  = SKSE::StructCompatibility::Dependent,
    .RuntimeCompatibility = SKSE::VersionIndependence::AddressLibraryPre1_6_629,
    .MinimumSKSEVersion   = REL::Version{ 0, 2, 0, 20 })

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
    SKSE::Init(a_skse);

    if (!InitLogger()) {
        return false;
    }

    const auto runtimeVer = REL::Module::get().version();
    logger::info("{} v{} loading on Skyrim {} ({})",
        kPluginName, kPluginVersionStr,
        REL::Module::IsSE() ? "SE" : (REL::Module::IsAE() ? "AE" : "VR"),
        runtimeVer.string());

    if (!REL::Module::IsSE() || runtimeVer != SKSE::RUNTIME_SSE_1_5_97) {
        logger::error("Unsupported runtime {} (this build strictly targets Skyrim SE 1.5.97); disabling plugin safely",
            runtimeVer.string());
        return true;
    }

    LoadConfig();

    if (g_config.enableRootPinFix) {
        SKSE::AllocTrampoline(64);
        InstallLayer2();
    }

    if (auto* messaging = SKSE::GetMessagingInterface()) {
        messaging->RegisterListener(OnSKSEMessage);
    } else {
        logger::error("Failed to obtain SKSE MessagingInterface; Layer 1 GC ordering guard cannot be registered");
    }

    return true;
}
