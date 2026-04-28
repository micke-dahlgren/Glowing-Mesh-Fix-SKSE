#include "PCH.h"

#include "RE/B/BSGeometry.h"
#include "RE/B/BSLightingShaderProperty.h"
#include "RE/B/BSLightingShaderMaterialBase.h"
#include "RE/B/BSShaderMaterial.h"
#include "RE/N/NiNode.h"
#include "RE/S/ScriptEventSourceHolder.h"
#include "RE/T/TESImageSpaceModifier.h"
#include "RE/T/TES.h"
#include "RE/T/TESCellAttachDetachEvent.h"
#include "RE/T/TESObjectREFR.h"
#include "SKSE/Logger.h"
#include <spdlog/sinks/basic_file_sink.h>
#include <algorithm>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_set>

// Optimization flag: disables cell-attach patch scheduling by default.
// This avoids large task-queue bursts during heavy cell streaming.
// SetupGeometry hook remains active and applies patches when geometry is built.
#ifndef GMF_ENABLE_CELL_ATTACH_PATCH
#define GMF_ENABLE_CELL_ATTACH_PATCH 0
#endif
// Optimization flag: when attach patching is enabled, require "live 3D" first.
// "Live 3D" means Get3D() is non-null and patch work can actually touch scene data.
// This skips premature attach events that would create redundant queue overhead.
#ifndef GMF_ATTACH_REQUIRES_3D
#define GMF_ATTACH_REQUIRES_3D 1
#endif

namespace
{
    void InitializeLogging()
    {
        auto logPath = SKSE::log::log_directory();
        if (!logPath) {
            SKSE::stl::report_and_fail("Unable to lookup SKSE logs directory.");
        }

        *logPath /= "GlowingMeshFix.log";

        auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(logPath->string(), true);
        auto logger = std::make_shared<spdlog::logger>("global log", std::move(sink));

        logger->set_level(spdlog::level::trace);
        logger->flush_on(spdlog::level::trace);

        spdlog::set_default_logger(std::move(logger));
        spdlog::set_pattern("[%Y-%m-%d %T.%e] [%^%l%$] %v");
    }


    void ClearSoftLightingFlag(RE::BSLightingShaderProperty& a_shaderProperty)
    {
        using Flag8 = RE::BSShaderProperty::EShaderPropertyFlag8;
        a_shaderProperty.SetFlags(Flag8::kSoftLighting, false);
    }

    void ClearSoftAndRimLightingFlags(RE::BSLightingShaderProperty& a_shaderProperty)
    {
        using Flag8 = RE::BSShaderProperty::EShaderPropertyFlag8;
        a_shaderProperty.SetFlags(Flag8::kSoftLighting, false);
        a_shaderProperty.SetFlags(Flag8::kRimLighting, false);
    }

    void ClearSoftRimAndBackLightingFlags(RE::BSLightingShaderProperty& a_shaderProperty)
    {
        using Flag8 = RE::BSShaderProperty::EShaderPropertyFlag8;
        a_shaderProperty.SetFlags(Flag8::kSoftLighting, false);
        a_shaderProperty.SetFlags(Flag8::kRimLighting, false);
        a_shaderProperty.SetFlags(Flag8::kBackLighting, false);
    }

    RE::BSLightingShaderMaterialBase* GetLightingMaterial(RE::BSLightingShaderProperty& a_shaderProperty)
    {
        if (!a_shaderProperty.material) {
            return nullptr;
        }
        if (a_shaderProperty.GetMaterialType() != RE::BSShaderMaterial::Type::kLighting) {
            return nullptr;
        }
        return static_cast<RE::BSLightingShaderMaterialBase*>(a_shaderProperty.material);
    }

    bool ZeroSoftLightPowerOnMaterial(RE::BSLightingShaderProperty& a_shaderProperty)
    {
        auto* lightingMaterial = GetLightingMaterial(a_shaderProperty);
        if (!lightingMaterial) {
            return false;
        }
        if (lightingMaterial->subSurfaceLightRolloff == 0.0f) {
            return false;
        }
        lightingMaterial->subSurfaceLightRolloff = 0.0f;
        return true;
    }

    bool ZeroRimLightPowerOnMaterial(RE::BSLightingShaderProperty& a_shaderProperty)
    {
        auto* lightingMaterial = GetLightingMaterial(a_shaderProperty);
        if (!lightingMaterial) {
            return false;
        }
        if (lightingMaterial->rimLightPower == 0.0f) {
            return false;
        }
        lightingMaterial->rimLightPower = 0.0f;
        return true;
    }

    bool ZeroBackLightPowerOnMaterial(RE::BSLightingShaderProperty& a_shaderProperty)
    {
        using Flag = RE::BSShaderProperty::EShaderPropertyFlag8;
        if (!a_shaderProperty.flags.any(RE::BSShaderProperty::EShaderPropertyFlag::kBackLighting)) {
            return false;
        }
        // Lighting material has no dedicated back-light power member in CommonLibSSE-NG.
        // Clearing the shader back-light flag is the safest equivalent to a zeroed effect.
        a_shaderProperty.SetFlags(Flag::kBackLighting, false);
        return true;
    }

    bool PatchLightingShaderProperty(RE::BSLightingShaderProperty* a_shaderProperty, RE::BSGeometry* a_geometry);

    class LightingSetupHook
    {
    public:
        static void Install()
        {
            REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_BSLightingShaderProperty[0] };
            _SetupGeometry = vtbl.write_vfunc(0x27, SetupGeometry);
        }

    private:
        static bool SetupGeometry(RE::BSLightingShaderProperty* a_this, RE::BSGeometry* a_geometry)
        {
            const bool result = _SetupGeometry(a_this, a_geometry);
            PatchLightingShaderProperty(a_this, a_geometry);
            return result;
        }

        static inline REL::Relocation<decltype(SetupGeometry)> _SetupGeometry;
    };

    bool PatchLightingShaderProperty(RE::BSLightingShaderProperty* a_shaderProperty, RE::BSGeometry* a_geometry)
    {
        if (!a_shaderProperty) {
            return false;
        }

        using Flag = RE::BSShaderProperty::EShaderPropertyFlag;
        (void)a_geometry;
        const bool hasSoft = a_shaderProperty->flags.any(Flag::kSoftLighting);
        const bool hasRim = a_shaderProperty->flags.any(Flag::kRimLighting);
        const bool hasBack = a_shaderProperty->flags.any(Flag::kBackLighting);
        const bool hasCombo = (hasSoft && hasRim) || (hasSoft && hasBack) || (hasRim && hasBack);
        const bool hasNone = !hasSoft && !hasRim && !hasBack;
        if (hasNone) {
            return false;
        }

        if (hasCombo) {
            ClearSoftRimAndBackLightingFlags(*a_shaderProperty);
            return true;
        }

        bool patched = false;

        if (hasSoft) {
            patched = ZeroSoftLightPowerOnMaterial(*a_shaderProperty) || patched;
        }

        if (hasRim) {
            patched = ZeroRimLightPowerOnMaterial(*a_shaderProperty) || patched;
        }

        if (hasBack) {
            patched = ZeroBackLightPowerOnMaterial(*a_shaderProperty) || patched;
        }


        return patched;
    }

    bool PatchGeometryShader(RE::BSGeometry* a_geometry)
    {
        if (!a_geometry) {
            return false;
        }

        auto& runtime = a_geometry->GetGeometryRuntimeData();
        bool patched = false;
        for (auto& property : runtime.properties) {
            if (auto* shaderProperty = dynamic_cast<RE::BSLightingShaderProperty*>(property.get())) {
                patched = PatchLightingShaderProperty(shaderProperty, a_geometry) || patched;
            }
        }
        return patched;
    }

    std::uint32_t PatchSceneObject(RE::NiAVObject* a_object)
    {
        if (!a_object) {
            return 0;
        }

        std::uint32_t patched = 0;
        if (auto* geometry = a_object->AsGeometry()) {
            patched += PatchGeometryShader(geometry) ? 1u : 0u;
        }

        if (auto* node = a_object->AsNode()) {
            const auto& children = node->GetChildren();
            for (const auto& child : children) {
                patched += PatchSceneObject(child.get());
            }
        }

        return patched;
    }

    void PatchReference(RE::TESObjectREFR* a_reference)
    {
        if (!a_reference) {
            return;
        }

        auto* object3D = a_reference->Get3D();
        const auto patched = PatchSceneObject(object3D);
        (void)patched;
    }

    void PatchAllCurrentlyLoadedReferences()
    {
        auto* tes = RE::TES::GetSingleton();
        if (!tes) {
            return;
        }

        tes->ForEachReference([&](RE::TESObjectREFR* a_reference) {
            PatchReference(a_reference);
            return RE::BSContainer::ForEachResult::kContinue;
        });
    }

    void QueuePatchAllReferences()
    {
        auto* task = SKSE::GetTaskInterface();
        if (!task) {
            PatchAllCurrentlyLoadedReferences();
            return;
        }

        task->AddTask([]() { PatchAllCurrentlyLoadedReferences(); });
    }

#if GMF_ENABLE_CELL_ATTACH_PATCH
    std::mutex g_pendingAttachMutex;
    std::unordered_set<std::uint32_t> g_pendingAttachRefs;

    bool TryMarkAttachPending(std::uint32_t a_formID)
    {
        std::scoped_lock lock(g_pendingAttachMutex);
        return g_pendingAttachRefs.insert(a_formID).second;
    }

    void ClearAttachPending(std::uint32_t a_formID)
    {
        std::scoped_lock lock(g_pendingAttachMutex);
        g_pendingAttachRefs.erase(a_formID);
    }

    void QueueDeferredAttachPatch(RE::NiPointer<RE::TESObjectREFR> a_refHandle, std::uint32_t a_formID)
    {
        if (auto* task = SKSE::GetTaskInterface()) {
            task->AddTask([a_refHandle, a_formID]() {
                if (auto ref = a_refHandle.get()) {
                    auto* object3D = ref->Get3D();
                    PatchSceneObject(object3D);
                }
                ClearAttachPending(a_formID);
            });
            return;
        }

        if (auto ref = a_refHandle.get()) {
            auto* object3D = ref->Get3D();
            PatchSceneObject(object3D);
        }
        ClearAttachPending(a_formID);
    }
#endif

    class CellAttachSink final : public RE::BSTEventSink<RE::TESCellAttachDetachEvent>
    {
    public:
        RE::BSEventNotifyControl ProcessEvent(
            const RE::TESCellAttachDetachEvent* a_event,
            RE::BSTEventSource<RE::TESCellAttachDetachEvent>*) override
        {
            if (!a_event || !a_event->attached || !a_event->reference) {
                return RE::BSEventNotifyControl::kContinue;
            }

#if GMF_ENABLE_CELL_ATTACH_PATCH
            auto refHandle = a_event->reference;
            auto ref = refHandle.get();
            if (!ref) {
                return RE::BSEventNotifyControl::kContinue;
            }

            const std::uint32_t formID = ref->GetFormID();
            if (!TryMarkAttachPending(formID)) {
                return RE::BSEventNotifyControl::kContinue;
            }

#if GMF_ATTACH_REQUIRES_3D
            if (!ref->Get3D()) {
                ClearAttachPending(formID);
                return RE::BSEventNotifyControl::kContinue;
            }
#endif
            // Defer patching to task queue; setup hook still provides correctness coverage.
            QueueDeferredAttachPatch(refHandle, formID);
#else
            // Attach patch path disabled for optimization: rely on setup hook patching only.
#endif
            return RE::BSEventNotifyControl::kContinue;
        }
    };

    CellAttachSink g_cellAttachSink;

    void RegisterEventSinks()
    {
        auto* sources = RE::ScriptEventSourceHolder::GetSingleton();
        if (!sources) {
            return;
        }

        sources->AddEventSink<RE::TESCellAttachDetachEvent>(&g_cellAttachSink);
    }

    float GetEffectLighting1Scale(RE::StaticFunctionTag*)
    {
        return 0.0f;
    }

    float GetEffectLighting2Scale(RE::StaticFunctionTag*)
    {
        return 0.0f;
    }

    bool SetEffectLightingScales(RE::StaticFunctionTag*, float, float)
    {
        // Keep loaded references in sync when settings are changed.
        QueuePatchAllReferences();
        return true;
    }

    bool RepatchLoadedReferencesNow(RE::StaticFunctionTag*)
    {
        QueuePatchAllReferences();
        return true;
    }

    bool RegisterPapyrus(RE::BSScript::IVirtualMachine* a_vm)
    {
        if (!a_vm) {
            return false;
        }

        a_vm->RegisterFunction("GetEffectLighting1Scale"sv, "GlowingMeshFix_Native"sv, GetEffectLighting1Scale);
        a_vm->RegisterFunction("GetEffectLighting2Scale"sv, "GlowingMeshFix_Native"sv, GetEffectLighting2Scale);
        a_vm->RegisterFunction("SetEffectLightingScales"sv, "GlowingMeshFix_Native"sv, SetEffectLightingScales);
        a_vm->RegisterFunction("RepatchLoadedReferencesNow"sv, "GlowingMeshFix_Native"sv, RepatchLoadedReferencesNow);
        return true;
    }

}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
    InitializeLogging();
    SKSE::Init(a_skse);
    SKSE::AllocTrampoline(1 << 8);
    LightingSetupHook::Install();

    if (auto* papyrus = SKSE::GetPapyrusInterface()) {
        papyrus->Register(RegisterPapyrus);
    }

    RegisterEventSinks();
    // Startup sweep keeps currently loaded references in sync immediately.
    QueuePatchAllReferences();
    return true;
}
