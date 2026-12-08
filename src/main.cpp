#include "PCH.h"

#include "RE/B/BSGeometry.h"
#include "RE/B/BSLightingShaderMaterialBase.h"
#include "RE/B/BSLightingShaderProperty.h"
#include "RE/B/BSShaderMaterial.h"
#include "SKSE/Logger.h"
#include <spdlog/sinks/basic_file_sink.h>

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

#if GMF_ENABLE_CELL_ATTACH_PATCH
#include "RE/N/NiNode.h"
#include "RE/S/ScriptEventSourceHolder.h"
#include "RE/T/TESCellAttachDetachEvent.h"
#include "RE/T/TESObjectREFR.h"
#include <cstdint>
#include <mutex>
#include <unordered_set>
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

        logger->set_level(spdlog::level::info);
        logger->flush_on(spdlog::level::info);

        spdlog::set_default_logger(std::move(logger));
        spdlog::set_pattern("[%Y-%m-%d %T.%e] [%^%l%$] %v");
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

    bool PatchLightingShaderProperty(RE::BSLightingShaderProperty* a_shaderProperty)
    {
        if (!a_shaderProperty) {
            return false;
        }

        using Flag = RE::BSShaderProperty::EShaderPropertyFlag;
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
            PatchLightingShaderProperty(a_this);
            return result;
        }

        static inline REL::Relocation<decltype(SetupGeometry)> _SetupGeometry;
    };

#if GMF_ENABLE_CELL_ATTACH_PATCH
    bool PatchGeometryShader(RE::BSGeometry* a_geometry)
    {
        if (!a_geometry) {
            return false;
        }

        // CommonLibSSE-NG 16+ exposes the shader slot directly and checks the game's own RTTI,
        // which is safer than dynamic_cast on game objects.
        return PatchLightingShaderProperty(a_geometry->lightingShaderProp_cast());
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
                    PatchSceneObject(ref->Get3D());
                }
                ClearAttachPending(a_formID);
            });
            return;
        }

        if (auto ref = a_refHandle.get()) {
            PatchSceneObject(ref->Get3D());
        }
        ClearAttachPending(a_formID);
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
            return RE::BSEventNotifyControl::kContinue;
        }
    };

    CellAttachSink g_cellAttachSink;

    void RegisterEventSinks()
    {
        auto* sources = RE::ScriptEventSourceHolder::GetSingleton();
        if (!sources) {
            SKSE::log::error("Script event sources unavailable; cell-attach patching disabled.");
            return;
        }

        sources->AddEventSink<RE::TESCellAttachDetachEvent>(&g_cellAttachSink);
        SKSE::log::info("Cell-attach patching enabled.");
    }

    void OnSKSEMessage(SKSE::MessagingInterface::Message* a_message)
    {
        // Game event sources are only safe to use once the game data has loaded.
        if (a_message && a_message->type == SKSE::MessagingInterface::kDataLoaded) {
            RegisterEventSinks();
        }
    }
#endif
}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
    InitializeLogging();

    const auto* plugin = SKSE::PluginDeclaration::GetSingleton();
    SKSE::log::info("{} {} loading on Skyrim {}", plugin->GetName(), plugin->GetVersion(), REL::Module::get().version());

    SKSE::Init(a_skse);
    // write_vfunc patches the vtable directly, so no trampoline is needed.
    // The hook patches every lighting shader as its geometry is set up, so no startup sweep is needed.
    LightingSetupHook::Install();
    SKSE::log::info("BSLightingShaderProperty::SetupGeometry hook installed.");

#if GMF_ENABLE_CELL_ATTACH_PATCH
    if (auto* messaging = SKSE::GetMessagingInterface(); !messaging || !messaging->RegisterListener(OnSKSEMessage)) {
        SKSE::log::error("Failed to register SKSE message listener; cell-attach patching disabled.");
    }
#endif
    return true;
}
