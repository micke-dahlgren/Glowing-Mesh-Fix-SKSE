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
#include <string>
#include <string_view>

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

    bool ZeroLightingEffectsOnMaterial(RE::BSLightingShaderProperty& a_shaderProperty)
    {
        if (!a_shaderProperty.material) {
            return false;
        }
        if (a_shaderProperty.GetMaterialType() != RE::BSShaderMaterial::Type::kLighting) {
            return false;
        }
        auto* lightingMaterial = static_cast<RE::BSLightingShaderMaterialBase*>(a_shaderProperty.material);

        // These two material floats line up with NIF "Lighting Effect 1/2" behavior.
        lightingMaterial->subSurfaceLightRolloff = 0.0f;  // Lighting Effect 1
        lightingMaterial->rimLightPower = 0.0f;           // Lighting Effect 2
        return true;
    }

    bool ZeroSubsurfaceOnMaterial(RE::BSLightingShaderProperty& a_shaderProperty)
    {
        if (!a_shaderProperty.material) {
            return false;
        }
        if (a_shaderProperty.GetMaterialType() != RE::BSShaderMaterial::Type::kLighting) {
            return false;
        }
        auto* lightingMaterial = static_cast<RE::BSLightingShaderMaterialBase*>(a_shaderProperty.material);
        lightingMaterial->subSurfaceLightRolloff = 0.0f;
        return true;
    }

    bool ZeroRimLightPowerOnMaterial(RE::BSLightingShaderProperty& a_shaderProperty)
    {
        if (!a_shaderProperty.material) {
            return false;
        }
        if (a_shaderProperty.GetMaterialType() != RE::BSShaderMaterial::Type::kLighting) {
            return false;
        }
        auto* lightingMaterial = static_cast<RE::BSLightingShaderMaterialBase*>(a_shaderProperty.material);
        lightingMaterial->rimLightPower = 0.0f;
        return true;
    }

    void ClearBackLightingFlag(RE::BSLightingShaderProperty& a_shaderProperty)
    {
        using Flag8 = RE::BSShaderProperty::EShaderPropertyFlag8;
        a_shaderProperty.SetFlags(Flag8::kBackLighting, false);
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

        // Catch-all rule 1 (highest priority):
        // if all three are present, remove all three flags.
        if (hasRim && hasBack) {
            ClearSoftRimAndBackLightingFlags(*a_shaderProperty);
            return true;
        }

        bool patched = false;
        // Catch-all rule 2:
        // if soft is present, zero sub-surface amount.
        if (hasSoft) {
            patched = ZeroSubsurfaceOnMaterial(*a_shaderProperty) || patched;
        }

        // Catch-all rule 4:
        // if rim is present, zero rim-light amount.
        if (hasRim) {
            patched = ZeroRimLightPowerOnMaterial(*a_shaderProperty) || patched;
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

            // Defer patching to task queue to avoid touching partially-constructed 3D.
            auto refHandle = a_event->reference;
            if (auto* task = SKSE::GetTaskInterface()) {
                task->AddTask([refHandle]() {
                    if (auto ref = refHandle.get()) {
                        PatchReference(ref);
                    }
                });
            } else {
                PatchReference(a_event->reference.get());
            }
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
        // MVP mode ignores MCM slider values and always forces soft/rim/back off.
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
    QueuePatchAllReferences();
    return true;
}
