// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2021 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <compare>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <string_view>
#include <type_traits>
#include <deque>
#include <fmt/core.h>

#include "common/settings_enums.h"
#include "common/assert.h"
#include "common/exception_boundary.h"
#include "common/fs/fs_util.h"
#include "common/fs/path_util.h"
#include "common/logging.h"
#include "common/settings.h"
#include "common/time_zone.h"

#if defined(__linux__ ) && defined(ARCHITECTURE_arm64)
#include <unistd.h>
#endif

namespace Settings {

template <>
void Setting<CpuBackend, true>::LoadString(const std::string& input) {
    if (input == ToString(CpuBackend::Dynarmic)) {
        SetValue(CpuBackend::Dynarmic);
        return;
    }
#ifdef HAS_NCE
    if (input == ToString(CpuBackend::Nce)) {
        SetValue(CpuBackend::Nce);
        return;
    }
#endif
#ifdef HAS_SCARLETNX
    if (input == ToString(CpuBackend::ScarletNx)) {
        SetValue(CpuBackend::ScarletNx);
        return;
    }
#endif
    SetValue(GetDefault());
}

// Clang 14 and earlier have errors when explicitly instantiating these classes
#ifndef CANNOT_EXPLICITLY_INSTANTIATE
#define SETTING(TYPE, RANGED) template class Setting<TYPE, RANGED>
#define SWITCHABLE(TYPE, RANGED) template class SwitchableSetting<TYPE, RANGED>

SETTING(AppletMode, false);
SETTING(AudioEngine, false);
SETTING(bool, false);
SETTING(int, false);
SETTING(std::string, false);
SETTING(u16, false);
SWITCHABLE(AnisotropyMode, true);
SWITCHABLE(AntiAliasing, false);
SWITCHABLE(AspectRatio, true);
SWITCHABLE(AstcDecodeMode, true);
SWITCHABLE(AstcRecompression, true);
SWITCHABLE(AudioMode, true);
SWITCHABLE(CpuBackend, true);
SWITCHABLE(CpuAccuracy, true);
SWITCHABLE(FullscreenMode, true);
SWITCHABLE(GpuAccuracy, true);
SWITCHABLE(Language, true);
SWITCHABLE(MemoryLayout, true);
SWITCHABLE(NvdecEmulation, false);
SWITCHABLE(Region, true);
SWITCHABLE(RendererBackend, true);
SWITCHABLE(ScalingFilter, false);
SWITCHABLE(FrameGenType, false);
SWITCHABLE(SpirvOptimizeMode, true);
SWITCHABLE(TimeZone, true);
SETTING(VSyncMode, true);
SWITCHABLE(bool, false);
SWITCHABLE(int, false);
SWITCHABLE(int, true);
SWITCHABLE(s64, false);
SWITCHABLE(u16, true);
SWITCHABLE(u32, false);
SWITCHABLE(u8, false);
SWITCHABLE(u8, true);

// Used in UISettings
// TODO see if we can move this to uisettings.cpp
SWITCHABLE(ConfirmStop, true);

#undef SETTING
#undef SWITCHABLE
#endif

Values values;

u32 EffectiveJitCodeCacheSizeMiB(u32 configured_size_mib) {
    if constexpr (!JitCodeCacheSizeConfigurable) {
        return 128;
    }

    if (const char* env = std::getenv("EDEN_JIT_CODE_CACHE_MB"); env && *env != '\0') {
        char* end = nullptr;
        const unsigned long parsed = std::strtoul(env, &end, 10);
        if (end != env && *end == '\0') {
            return static_cast<u32>(std::clamp<u64>(parsed, JitCodeCacheMinMiB, JitCodeCacheMaxMiB));
        }
    }
    return configured_size_mib;
}

std::string GetTimeZoneString(TimeZone time_zone) {
    const auto time_zone_index = static_cast<std::size_t>(time_zone);
    ASSERT(time_zone_index < Common::TimeZone::GetTimeZoneStrings().size());

    if (time_zone_index != 0) {
        return Common::TimeZone::GetTimeZoneStrings()[time_zone_index];
    }
    if (auto location = Common::TryGetHostTimeZone()) {
        return std::move(*location);
    }
    return Common::TimeZone::FindSystemTimeZone();
}

/// Logs every setting's value, modified ones first, hiding the token secrets.
void LogSettings() {
    std::deque<std::string> settings_list;
    for (auto& [category, settings] : values.linkage.by_category) {
        for (const auto& setting : settings) {
            // Hide the token secrets, for security reasons.
            if (setting->Id() != values.eden_token.Id() && setting->Id() != values.mcp_token.Id()) {
                auto const is_default = setting->ToString() == setting->DefaultToString();
                auto const name = fmt::format(
                    "{:c}{:c} {}.{}",
                    is_default ? '-' : 'M',
                    setting->UsingGlobal() ? '-' : 'C', TranslateCategory(category),
                    setting->GetLabel());
                if (is_default)
                    settings_list.push_back(fmt::format("{}: {}", name, setting->Canonicalize()));
                else
                    settings_list.push_front(fmt::format("{}: {}", name, setting->Canonicalize()));
            }
        }
    }
    LOG_INFO(Config, "Eden Configuration:");
    for (auto const& e : settings_list)
        LOG_INFO(Config, "{}", e);
#define LOG_PATH(NAME) \
    LOG_INFO(Config, #NAME ": {}", Common::FS::PathToUTF8String(Common::FS::GetEdenPath(Common::FS::EdenPath::NAME)))
    LOG_PATH(CacheDir);
    LOG_PATH(ConfigDir);
    LOG_PATH(LoadDir);
    LOG_PATH(NANDDir);
    LOG_PATH(SaveDir);
    LOG_PATH(SDMCDir);
#undef LOG_PATH
}

bool GetDebugKnobAt(u8 i) {
    return (values.debug_knobs.GetValue() & (1 << (i & 0xF))) != 0;
}

void UpdateGPUAccuracy() {
    values.current_gpu_accuracy = values.gpu_accuracy.GetValue();
}

bool IsGPULevelHigh() {
    return values.current_gpu_accuracy == GpuAccuracy::High;
}

bool IsDMALevelDefault() {
    return values.dma_accuracy.GetValue() == DmaAccuracy::Default;
}

bool IsDMALevelSafe() {
    return values.dma_accuracy.GetValue() == DmaAccuracy::Safe;
}

bool IsGPUFenceBehaviorDefault() {
    return values.gpu_fence_behavior.GetValue() == GpuFenceBehavior::Default;
}

bool IsGPUFenceBehaviorBalanced() {
    return values.gpu_fence_behavior.GetValue() == GpuFenceBehavior::Balanced;
}

bool IsGPUFenceBehaviorAccurate() {
    return values.gpu_fence_behavior.GetValue() == GpuFenceBehavior::Accurate;
}

bool IsFastmemEnabled() {
    if (values.cpu_accuracy.GetValue() == Settings::CpuAccuracy::Debugging)
        return bool(values.cpuopt_fastmem);
    else if (values.cpu_accuracy.GetValue() == CpuAccuracy::Unsafe)
        return bool(values.cpuopt_unsafe_host_mmu);
#if defined(__linux__) && defined(ARCHITECTURE_arm64)
    // Only 4kb systems support host MMU right now
    // TODO: Support this
    return getpagesize() == 4096;
#elif !defined(__APPLE__) && !defined(__ANDROID__) && !defined(_WIN32) && !defined(__linux__) && !defined(__FreeBSD__)
    return false;
#else
    return true;
#endif
}

static bool is_nce_enabled = false;

void SetNceEnabled(bool is_39bit) {
    const bool is_nce_selected = values.cpu_backend.GetValue() == CpuBackend::Nce;
    if (is_nce_selected && !IsFastmemEnabled()) {
        LOG_WARNING(Common, "Fastmem is required to natively execute code in a performant manner, "
                            "falling back to Dynarmic");
    }
    if (is_nce_selected && !is_39bit) {
        LOG_WARNING(
            Common,
            "Program does not utilize 39-bit address space, unable to natively execute code");
    }
    is_nce_enabled = IsFastmemEnabled() && is_nce_selected && is_39bit;
}

bool IsNceEnabled() {
    return is_nce_enabled;
}

static u64 current_program_id = 0;

void SetCurrentProgramID(u64 program_id) {
    current_program_id = program_id;
}

u64 GetCurrentProgramID() {
    return current_program_id;
}

static bool current_program_is_switch2 = false;

void SetCurrentProgramIsSwitch2(bool is_switch2) {
    current_program_is_switch2 = is_switch2;
}

bool CurrentProgramIsSwitch2() {
    return current_program_is_switch2;
}

NvnHleChoice ChooseNvnHle(const char* environment, GraphicsPath setting, bool switch2_program) {
    if (environment != nullptr) {
        const bool off = std::string_view{environment} == "0";
        return {!off, off ? NvnHleReason::EnvironmentOff : NvnHleReason::EnvironmentOn};
    }
    if (setting != GraphicsPath::Hle) {
        return {false, NvnHleReason::SettingEmulated};
    }
    if (!switch2_program) {
        return {false, NvnHleReason::NotSwitch2};
    }
    return {true, NvnHleReason::SettingHle};
}

NvnHleChoice ResolveNvnHle() {
    return ChooseNvnHle(std::getenv("EDEN_NX2_NVN_HLE"), values.graphics_path.GetValue(),
                        current_program_is_switch2);
}

bool EmulatedBindlessTable() {
    const char* const environment = std::getenv("EDEN_NX2_BINDLESS_TABLE");
    const bool enabled = environment == nullptr || environment[0] != '0';
    return enabled && current_program_is_switch2 && !ResolveNvnHle().hle;
}

const char* NvnHleReasonText(NvnHleReason reason) {
    switch (reason) {
    case NvnHleReason::EnvironmentOn:
        return "EDEN_NX2_NVN_HLE is set";
    case NvnHleReason::EnvironmentOff:
        return "EDEN_NX2_NVN_HLE=0";
    case NvnHleReason::SettingHle:
        return "Graphics path setting: VTX-HLE (NVN)";
    case NvnHleReason::SettingEmulated:
        return "Graphics path setting: Emulated GPU";
    case NvnHleReason::NotSwitch2:
        return "the program is not a Switch 2 one (the HLE targets the Switch 2 NVN SDK)";
    }
    return "";
}

static std::optional<AstcRecompression> astc_recompression_override;

AstcRecompression GetAstcRecompression() {
    return astc_recompression_override.value_or(values.astc_recompression.GetValue());
}

u64 GetVramReserve(u64 budget) {
    const int mib = values.vram_reserve_mib.GetValue();
    if (mib < 0) {
        return budget / 8 < (u64{1} << 30) ? budget / 8 : (u64{1} << 30);
    }
    const u64 reserve = static_cast<u64>(mib) << 20;
    return reserve < budget ? reserve : budget;
}

void SetAstcRecompressionOverride(std::optional<AstcRecompression> recompression) {
    astc_recompression_override = recompression;
}

bool IsDockedMode() {
    return values.use_docked_mode.GetValue() == Settings::ConsoleMode::Docked;
}

float Volume() {
    if (values.audio_muted) {
        return 0.0f;
    }
    return values.volume.GetValue() / static_cast<f32>(values.volume.GetDefault());
}

const char* TranslateCategory(Category category) {
    switch (category) {
    case Category::Android:
        return "Android";
    case Category::Audio:
        return "Audio";
    case Category::Core:
        return "Core";
    case Category::Cpu:
    case Category::CpuDebug:
    case Category::CpuUnsafe:
        return "Cpu";
    case Category::Overlay:
        return "Overlay";
    case Category::Renderer:
    case Category::RendererAdvanced:
    case Category::RendererHacks:
    case Category::RendererDebug:
    case Category::RendererExtensions:
    case Category::RendererMemory:
        return "Renderer";
    case Category::System:
    case Category::SystemAudio:
        return "System";
    case Category::DataStorage:
        return "Data Storage";
    case Category::Debugging:
    case Category::DebuggingGraphics:
        return "Debugging";
    case Category::GpuDriver:
        return "GpuDriver";
    case Category::LibraryApplet:
        return "LibraryApplet";
    case Category::Miscellaneous:
        return "Miscellaneous";
    case Category::Network:
        return "Network";
    case Category::WebService:
        return "WebService";
    case Category::AddOns:
        return "DisabledAddOns";
    case Category::Controls:
        return "Controls";
    case Category::Ui:
    case Category::UiGeneral:
        return "UI";
    case Category::UiAudio:
        return "UiAudio";
    case Category::UiLayout:
        return "UILayout";
    case Category::UiGameList:
        return "UIGameList";
    case Category::Screenshots:
        return "Screenshots";
    case Category::Shortcuts:
        return "Shortcuts";
    case Category::Multiplayer:
        return "Multiplayer";
    case Category::Services:
        return "Services";
    case Category::Paths:
        return "Paths";
    case Category::MaxEnum:
        break;
    }
    return "Miscellaneous";
}

void TranslateResolutionInfo(ResolutionSetup setup, ResolutionScalingInfo& info) {
    info.downscale = false;
    info.down_divisor = 1;
    info.preserve_guest_dimensions = false;
    switch (setup) {
    case ResolutionSetup::Res1_4X:
        info.up_scale = 1;
        info.down_shift = 2;
        info.downscale = true;
        break;
    case ResolutionSetup::Res1_2X:
        info.up_scale = 1;
        info.down_shift = 1;
        info.downscale = true;
        break;
    case ResolutionSetup::Res3_4X:
        info.up_scale = 3;
        info.down_shift = 2;
        info.downscale = true;
        break;
    case ResolutionSetup::Res1X:
        info.up_scale = 1;
        info.down_shift = 0;
        break;
    case ResolutionSetup::Res3_2X:
        info.up_scale = 3;
        info.down_shift = 1;
        break;
    case ResolutionSetup::Res5_4X:
        info.up_scale = 5;
        info.down_shift = 2;
        break;
    case ResolutionSetup::Res2X:
        info.up_scale = 2;
        info.down_shift = 0;
        break;
    case ResolutionSetup::Res3X:
        info.up_scale = 3;
        info.down_shift = 0;
        break;
    case ResolutionSetup::Res4X:
        info.up_scale = 4;
        info.down_shift = 0;
        break;
    case ResolutionSetup::Res5X:
        info.up_scale = 5;
        info.down_shift = 0;
        break;
    case ResolutionSetup::Res6X:
        info.up_scale = 6;
        info.down_shift = 0;
        break;
    case ResolutionSetup::Res7X:
        info.up_scale = 7;
        info.down_shift = 0;
        break;
    case ResolutionSetup::Res8X:
        info.up_scale = 8;
        info.down_shift = 0;
        break;
    default:
        UNREACHABLE();
    }
    info.up_factor = static_cast<f32>(info.up_scale) / (1U << info.down_shift);
    info.down_factor = static_cast<f32>(1U << info.down_shift) / info.up_scale;
    info.active = info.up_scale != 1 || info.down_shift != 0;
}

void TranslateNx2ResolutionInfo(Nx2RenderTarget target, bool docked,
                                ResolutionScalingInfo& info) {
    if (target == Nx2RenderTarget::Legacy) {
        return;
    }
    switch (target) {
    case Nx2RenderTarget::Target720p:
        info.up_scale = docked ? 1 : 2;
        info.down_divisor = docked ? 2 : 3;
        break;
    case Nx2RenderTarget::Target1080p:
        info.up_scale = docked ? 3 : 1;
        info.down_divisor = docked ? 4 : 1;
        break;
    case Nx2RenderTarget::Target1440p:
        info.up_scale = docked ? 1 : 4;
        info.down_divisor = docked ? 1 : 3;
        break;
    case Nx2RenderTarget::Target2160p:
        info.up_scale = docked ? 3 : 2;
        info.down_divisor = docked ? 2 : 1;
        break;
    default:
        return;
    }
    info.down_shift = 0;
    while ((info.down_divisor & 1u) == 0) {
        info.down_divisor >>= 1;
        ++info.down_shift;
    }
    const u32 denominator = info.down_divisor << info.down_shift;
    info.up_factor = static_cast<f32>(info.up_scale) / denominator;
    info.down_factor = static_cast<f32>(denominator) / info.up_scale;
    info.active = info.up_scale != denominator;
    info.downscale = info.up_scale < denominator;
    info.preserve_guest_dimensions = true;
}

std::optional<Nx2RenderTarget> MatchingNx2RenderTarget(ResolutionSetup setup, bool docked) {
    ResolutionScalingInfo info{};
    TranslateResolutionInfo(setup, info);
    const u32 scaled = (docked ? 1440u : 1080u) * info.up_scale;
    const u32 denominator = 1u << info.down_shift;
    for (const auto& [height, target] : {
             std::pair{720u, Nx2RenderTarget::Target720p},
             std::pair{1080u, Nx2RenderTarget::Target1080p},
             std::pair{1440u, Nx2RenderTarget::Target1440p},
             std::pair{2160u, Nx2RenderTarget::Target2160p}}) {
        if (scaled == height * denominator) {
            return target;
        }
    }
    return std::nullopt;
}

void UpdateRescalingInfo() {
    TranslateResolutionInfo(values.resolution_setup.GetValue(), values.resolution_info);
}

u32 FrameGenMultiplier() {
    return std::clamp(values.frame_gen_multiplier.GetValue(), MIN_FRAME_GEN_MULTIPLIER,
                      MAX_FRAME_GEN_MULTIPLIER);
}

size_t FrameGenGenerations() {
    if (!values.frame_gen.GetValue()) {
        return 0;
    }
    return FrameGenMultiplier() - 1;
}

size_t FrameGenMaxGenerations() {
    if (!values.frame_gen.GetValue()) {
        return 0;
    }
    if (values.frame_gen_target_rate.GetValue() != 0) {
        return MAX_FRAME_GEN_MULTIPLIER - 1;
    }
    return FrameGenMultiplier() - 1;
}

void RestoreGlobalState(bool is_powered_on) {
    // If a game is running, DO NOT restore the global settings state
    if (is_powered_on) {
        return;
    }

    for (const auto& reset : values.linkage.restore_functions) {
        reset();
    }

    // Reset per-game flags
    values.use_squashed_iterated_blend = false;
}

static bool configuring_global = true;

bool IsConfiguringGlobal() {
    return configuring_global;
}

void SetConfiguringGlobal(bool is_global) {
    configuring_global = is_global;
}

u16 SpeedLimit() {
    switch (SpeedMode(values.current_speed_mode)) {
    case SpeedMode::Standard:
        return values.speed_limit.GetValue();
    case SpeedMode::Turbo:
        return values.turbo_speed_limit.GetValue();
    case SpeedMode::Slow:
        return values.slow_speed_limit.GetValue();
    default:
        UNIMPLEMENTED();
    }

    return 100;
}

u32 FrameRateCap() {
    switch (values.frame_pacing_mode.GetValue()) {
    case FramePacingMode::Target_Auto:
        return 0;
    case FramePacingMode::Target_30:
        return 30;
    case FramePacingMode::Target_60:
        return 60;
    case FramePacingMode::Target_90:
        return 90;
    case FramePacingMode::Target_120:
        return 120;
    }
    return 0;
}

void SetSpeedMode(const SpeedMode& mode) {
    values.current_speed_mode.SetValue(mode);

    switch (mode) {
    case SpeedMode::Turbo:
    case SpeedMode::Slow:
        values.use_speed_limit.SetValue(true);
        break;
    case SpeedMode::Standard:
    default:
        break;
    }
}

void ToggleStandardMode() {
    values.use_speed_limit.SetValue(!values.use_speed_limit.GetValue());
    SetSpeedMode(SpeedMode::Standard);
}

void ToggleTurboMode() {
    if (values.current_speed_mode.GetValue() != SpeedMode::Turbo)
        SetSpeedMode(SpeedMode::Turbo);
    else
        SetSpeedMode(SpeedMode::Standard);
}

void ToggleSlowMode() {
    if (values.current_speed_mode.GetValue() != SpeedMode::Slow)
        SetSpeedMode(SpeedMode::Slow);
    else
        SetSpeedMode(SpeedMode::Standard);
}

bool IsOpenGL() {
    const auto backend = Settings::values.renderer_backend.GetValue();
    switch (backend) {
    case RendererBackend::OpenGL_GLSL:
    case RendererBackend::OpenGL_GLASM:
    case RendererBackend::OpenGL_SPIRV:
        return true;
    default:
        return false;
    }
}

} // namespace Settings
