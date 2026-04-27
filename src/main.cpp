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
    inline constexpr std::string_view kSkinTintDebugPrefix = "[GMF-SKINTINT]";
    inline constexpr std::string_view kSkinTintProbePrefix = "[GMF-SKINTINT-PROBE]";
    inline constexpr std::string_view kEyeEnvmapDebugPrefix = "[GMF-EYEENVMAP]";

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

    struct ShaderPassConfig
    {
        bool eyeEnvmap = true;
        bool eye = false;
        bool facegen = false;
        bool hairTint = false;
        bool skinTint = true;
        bool skinned = false;
        bool projectedUV = false;
        bool landscapeAndLOD = false;
        bool treeAnim = false;
        bool defaultLit = true;
        bool fallback = false;
    };

    inline constexpr ShaderPassConfig kShaderPasses{};

    enum class ShaderExecutionGroup : std::uint8_t
    {
        eyeEnvmap,
        eye,
        facegen,
        hairTint,
        skinTint,
        skinned,
        projectedUV,
        landscapeAndLOD,
        treeAnim,
        defaultLit,
        fallback
    };

    RE::BSShaderMaterial::Feature GetMaterialFeature(const RE::BSLightingShaderProperty& a_shaderProperty)
    {
        if (!a_shaderProperty.material) {
            return RE::BSShaderMaterial::Feature::kNone;
        }

        return a_shaderProperty.material->GetFeature();
    }

    bool IsSkinTintShaderType(const RE::BSLightingShaderProperty& a_shaderProperty)
    {
        const auto feature = GetMaterialFeature(a_shaderProperty);
        // Skin Tint is distinct from Hair Tint; treat FaceGen feature buckets as Skin Tint.
        return feature == RE::BSShaderMaterial::Feature::kFaceGen ||
               feature == RE::BSShaderMaterial::Feature::kFaceGenRGBTint;
    }

    bool IsEyeEnvmapShaderType(const RE::BSLightingShaderProperty& a_shaderProperty)
    {
        using Flag = RE::BSShaderProperty::EShaderPropertyFlag;
        const auto feature = GetMaterialFeature(a_shaderProperty);
        const bool eyeLike = feature == RE::BSShaderMaterial::Feature::kEye ||
                             a_shaderProperty.flags.any(Flag::kEyeReflect);
        return eyeLike && a_shaderProperty.flags.any(Flag::kSoftLighting);
    }

    std::string ToLowerCopy(std::string a_text)
    {
        std::transform(
            a_text.begin(),
            a_text.end(),
            a_text.begin(),
            [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return a_text;
    }

    bool IsProbeGeometry(const RE::BSGeometry* a_geometry)
    {
        if (!a_geometry || !a_geometry->name.c_str()) {
            return false;
        }
        const auto name = ToLowerCopy(std::string(a_geometry->name.c_str()));
        return name.find("handmale_big1stperson") != std::string::npos ||
               name.find("1stpersonmalehands_0") != std::string::npos;
    }

    float ReadMaterialFloatAtOffset(const RE::BSLightingShaderMaterialBase& a_material, std::size_t a_offset)
    {
        const auto* base = reinterpret_cast<const std::uint8_t*>(std::addressof(a_material));
        return *reinterpret_cast<const float*>(base + a_offset);
    }

    ShaderExecutionGroup ClassifyShaderExecutionGroup(const RE::BSLightingShaderProperty& a_shaderProperty)
    {
        const auto feature = GetMaterialFeature(a_shaderProperty);
        using Flag = RE::BSShaderProperty::EShaderPropertyFlag;
        switch (feature) {
        case RE::BSShaderMaterial::Feature::kEye:
            return ShaderExecutionGroup::eye;
        case RE::BSShaderMaterial::Feature::kFaceGen:
        case RE::BSShaderMaterial::Feature::kFaceGenRGBTint:
            return ShaderExecutionGroup::facegen;
        case RE::BSShaderMaterial::Feature::kHairTint:
            return ShaderExecutionGroup::hairTint;
        case RE::BSShaderMaterial::Feature::kLODLand:
        case RE::BSShaderMaterial::Feature::kLODLandNoise:
        case RE::BSShaderMaterial::Feature::kMultiTexLand:
        case RE::BSShaderMaterial::Feature::kMultiTexLandLODBlend:
        case RE::BSShaderMaterial::Feature::kLODObjectsHD:
        case RE::BSShaderMaterial::Feature::kCloud:
            return ShaderExecutionGroup::landscapeAndLOD;
        case RE::BSShaderMaterial::Feature::kTreeAnim:
            return ShaderExecutionGroup::treeAnim;
        default:
            break;
        }

        if (a_shaderProperty.flags.any(Flag::kProjectedUV)) {
            return ShaderExecutionGroup::projectedUV;
        }

        if (a_shaderProperty.flags.any(Flag::kSkinned)) {
            return ShaderExecutionGroup::skinned;
        }

        if (feature == RE::BSShaderMaterial::Feature::kDefault ||
            feature == RE::BSShaderMaterial::Feature::kEnvironmentMap ||
            feature == RE::BSShaderMaterial::Feature::kGlowMap ||
            feature == RE::BSShaderMaterial::Feature::kParallax ||
            feature == RE::BSShaderMaterial::Feature::kParallaxOcc ||
            feature == RE::BSShaderMaterial::Feature::kMultilayerParallax) {
            return ShaderExecutionGroup::defaultLit;
        }

        return ShaderExecutionGroup::fallback;
    }

    bool ShouldPatchGroup(ShaderExecutionGroup a_group)
    {
        switch (a_group) {
        case ShaderExecutionGroup::eyeEnvmap:
            return kShaderPasses.eyeEnvmap;
        case ShaderExecutionGroup::eye:
            return kShaderPasses.eye;
        case ShaderExecutionGroup::facegen:
            return kShaderPasses.facegen;
        case ShaderExecutionGroup::hairTint:
            return kShaderPasses.hairTint;
        case ShaderExecutionGroup::skinTint:
            return kShaderPasses.skinTint;
        case ShaderExecutionGroup::skinned:
            return kShaderPasses.skinned;
        case ShaderExecutionGroup::projectedUV:
            return kShaderPasses.projectedUV;
        case ShaderExecutionGroup::landscapeAndLOD:
            return kShaderPasses.landscapeAndLOD;
        case ShaderExecutionGroup::treeAnim:
            return kShaderPasses.treeAnim;
        case ShaderExecutionGroup::defaultLit:
            return kShaderPasses.defaultLit;
        case ShaderExecutionGroup::fallback:
            return kShaderPasses.fallback;
        default:
            return false;
        }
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

    void ClearSoftLightingFlagOnly(RE::BSLightingShaderProperty& a_shaderProperty)
    {
        using Flag8 = RE::BSShaderProperty::EShaderPropertyFlag8;
        a_shaderProperty.SetFlags(Flag8::kSoftLighting, false);
    }

    bool ApplyPatchForGroup(RE::BSLightingShaderProperty& a_shaderProperty, ShaderExecutionGroup a_group)
    {
        switch (a_group) {
        case ShaderExecutionGroup::eyeEnvmap:
            // Eye path: keep flags intact, only zero sub-surface amount.
            return ZeroSubsurfaceOnMaterial(a_shaderProperty);
        case ShaderExecutionGroup::eye:
            return false;
        case ShaderExecutionGroup::facegen:
            return false;
        case ShaderExecutionGroup::hairTint:
            return false;
        case ShaderExecutionGroup::skinTint:
            // Skin Tint path: keep shader flags intact, only neutralize lighting effects.
            return ZeroLightingEffectsOnMaterial(a_shaderProperty);
        case ShaderExecutionGroup::skinned:
            return false;
        case ShaderExecutionGroup::projectedUV:
            return false;
        case ShaderExecutionGroup::landscapeAndLOD:
            return false;
        case ShaderExecutionGroup::treeAnim:
            return false;
        case ShaderExecutionGroup::defaultLit:
            if (a_shaderProperty.flags.any(RE::BSShaderProperty::EShaderPropertyFlag::kRimLighting) &&
                a_shaderProperty.flags.any(RE::BSShaderProperty::EShaderPropertyFlag::kBackLighting)) {
                ClearSoftRimAndBackLightingFlags(a_shaderProperty);  // case 3: default + soft + rim + back
            } else if (a_shaderProperty.flags.any(RE::BSShaderProperty::EShaderPropertyFlag::kRimLighting)) {
                ClearSoftAndRimLightingFlags(a_shaderProperty);  // case 2: default + soft + rim
            } else {
                ClearSoftLightingFlag(a_shaderProperty);  // case 1: default + only soft
            }
            return true;
        case ShaderExecutionGroup::fallback:
            return false;
        default:
            return false;
        }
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
        const auto materialFeature = GetMaterialFeature(*a_shaderProperty);
        ShaderExecutionGroup group = ShaderExecutionGroup::fallback;
        if (IsEyeEnvmapShaderType(*a_shaderProperty)) {
            group = ShaderExecutionGroup::eyeEnvmap;
        } else if (materialFeature == RE::BSShaderMaterial::Feature::kDefault) {
            group = ShaderExecutionGroup::defaultLit;
        } else if (IsSkinTintShaderType(*a_shaderProperty)) {
            // NifSkope "Skin Tint" route.
            group = ShaderExecutionGroup::skinTint;
        } else {
            return false;
        }

        if (!ShouldPatchGroup(group)) {
            return false;
        }

        if (group == ShaderExecutionGroup::eyeEnvmap) {
            const auto geometryName = (a_geometry && a_geometry->name.c_str()) ? a_geometry->name.c_str() : "<null>";
            SKSE::log::warn(
                "{} before geometry='{}' feature={} soft={} envmap={} eyeReflect={} rim={} back={}",
                kEyeEnvmapDebugPrefix,
                geometryName,
                static_cast<std::uint32_t>(materialFeature),
                a_shaderProperty->flags.any(Flag::kSoftLighting),
                a_shaderProperty->flags.any(Flag::kEnvMap),
                a_shaderProperty->flags.any(Flag::kEyeReflect),
                a_shaderProperty->flags.any(Flag::kRimLighting),
                a_shaderProperty->flags.any(Flag::kBackLighting));
        }

        // Keep existing defaultLit behavior constrained to soft-lighting meshes.
        if (group == ShaderExecutionGroup::defaultLit &&
            !a_shaderProperty->flags.any(Flag::kSoftLighting)) {
            return false;
        }

        if (group == ShaderExecutionGroup::skinTint) {
            const auto geometryName = (a_geometry && a_geometry->name.c_str()) ? a_geometry->name.c_str() : "<null>";
            float materialEffect1 = -1.0f;
            float materialEffect2 = -1.0f;
            RE::BSLightingShaderMaterialBase* lightingMaterial = nullptr;
            if (a_shaderProperty->material &&
                a_shaderProperty->GetMaterialType() == RE::BSShaderMaterial::Type::kLighting) {
                lightingMaterial = static_cast<RE::BSLightingShaderMaterialBase*>(a_shaderProperty->material);
                materialEffect1 = lightingMaterial->subSurfaceLightRolloff;
                materialEffect2 = lightingMaterial->rimLightPower;
            }
            SKSE::log::warn(
                "{} before geometry='{}' feature={} group={} soft={} rim={} back={} prop1={} prop2={} mat1={} mat2={}",
                kSkinTintDebugPrefix,
                geometryName,
                static_cast<std::uint32_t>(materialFeature),
                static_cast<std::uint32_t>(group),
                a_shaderProperty->flags.any(Flag::kSoftLighting),
                a_shaderProperty->flags.any(Flag::kRimLighting),
                a_shaderProperty->flags.any(Flag::kBackLighting),
                a_shaderProperty->specularLODFade,
                a_shaderProperty->envmapLODFade,
                materialEffect1,
                materialEffect2);

            if (IsProbeGeometry(a_geometry) && lightingMaterial) {
                SKSE::log::warn(
                    "{} before geometry='{}' mat80={} mat84={} mat88={} mat8C={} mat90={} mat94={}",
                    kSkinTintProbePrefix,
                    geometryName,
                    ReadMaterialFloatAtOffset(*lightingMaterial, 0x80),
                    ReadMaterialFloatAtOffset(*lightingMaterial, 0x84),
                    ReadMaterialFloatAtOffset(*lightingMaterial, 0x88),
                    ReadMaterialFloatAtOffset(*lightingMaterial, 0x8C),
                    ReadMaterialFloatAtOffset(*lightingMaterial, 0x90),
                    ReadMaterialFloatAtOffset(*lightingMaterial, 0x94));
            }
        }

        const bool patched = ApplyPatchForGroup(*a_shaderProperty, group);
        if (group == ShaderExecutionGroup::eyeEnvmap) {
            const auto geometryName = (a_geometry && a_geometry->name.c_str()) ? a_geometry->name.c_str() : "<null>";
            SKSE::log::warn(
                "{} after geometry='{}' patched={} soft={} envmap={} eyeReflect={} rim={} back={}",
                kEyeEnvmapDebugPrefix,
                geometryName,
                patched,
                a_shaderProperty->flags.any(Flag::kSoftLighting),
                a_shaderProperty->flags.any(Flag::kEnvMap),
                a_shaderProperty->flags.any(Flag::kEyeReflect),
                a_shaderProperty->flags.any(Flag::kRimLighting),
                a_shaderProperty->flags.any(Flag::kBackLighting));
        }
        if (group == ShaderExecutionGroup::skinTint) {
            const auto geometryName = (a_geometry && a_geometry->name.c_str()) ? a_geometry->name.c_str() : "<null>";
            float materialEffect1 = -1.0f;
            float materialEffect2 = -1.0f;
            RE::BSLightingShaderMaterialBase* lightingMaterial = nullptr;
            if (a_shaderProperty->material &&
                a_shaderProperty->GetMaterialType() == RE::BSShaderMaterial::Type::kLighting) {
                lightingMaterial = static_cast<RE::BSLightingShaderMaterialBase*>(a_shaderProperty->material);
                materialEffect1 = lightingMaterial->subSurfaceLightRolloff;
                materialEffect2 = lightingMaterial->rimLightPower;
            }
            SKSE::log::warn(
                "{} after geometry='{}' feature={} group={} patched={} prop1={} prop2={} mat1={} mat2={}",
                kSkinTintDebugPrefix,
                geometryName,
                static_cast<std::uint32_t>(materialFeature),
                static_cast<std::uint32_t>(group),
                patched,
                a_shaderProperty->specularLODFade,
                a_shaderProperty->envmapLODFade,
                materialEffect1,
                materialEffect2);

            if (IsProbeGeometry(a_geometry) && lightingMaterial) {
                SKSE::log::warn(
                    "{} after geometry='{}' mat80={} mat84={} mat88={} mat8C={} mat90={} mat94={}",
                    kSkinTintProbePrefix,
                    geometryName,
                    ReadMaterialFloatAtOffset(*lightingMaterial, 0x80),
                    ReadMaterialFloatAtOffset(*lightingMaterial, 0x84),
                    ReadMaterialFloatAtOffset(*lightingMaterial, 0x88),
                    ReadMaterialFloatAtOffset(*lightingMaterial, 0x8C),
                    ReadMaterialFloatAtOffset(*lightingMaterial, 0x90),
                    ReadMaterialFloatAtOffset(*lightingMaterial, 0x94));
            }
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
