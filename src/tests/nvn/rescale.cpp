// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later


#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "common/settings.h"
#include "shader_recompiler/frontend/ir/basic_block.h"
#include "shader_recompiler/frontend/ir/ir_emitter.h"
#include "shader_recompiler/frontend/ir/modifiers.h"
#include "shader_recompiler/frontend/ir/program.h"
#include "shader_recompiler/ir_opt/passes.h"
#include "shader_recompiler/object_pool.h"
#include "video_core/renderer_vulkan/nvn/nvn_draw_plan.h"
#include "video_core/renderer_vulkan/nvn/nvn_fsr3_gpu.h"
#include "video_core/renderer_vulkan/nvn/nvn_impl.h"
#include "video_core/renderer_vulkan/nvn/nvn_pass_state.h"
#include "video_core/renderer_vulkan/nvn/nvn_rescale.h"
#include "video_core/renderer_vulkan/pipeline_helper.h"
#include "video_core/upscaler.h"

namespace {

using namespace Vulkan::Nvn;
using Rescale::Factor;
using Rescale::Reason;
using Rescale::Shape;
using Rescale::State;

constexpr Factor X1{1, 0};
constexpr Factor X2{2, 0};
constexpr Factor X3_2{3, 1};
constexpr Factor X1_2{1, 1};
constexpr Factor X3_4{3, 2};
constexpr Factor X2_3{2, 0, 3};
constexpr Factor X4_3{4, 0, 3};

Shape SceneColor() {
    Shape shape;
    shape.two_d = true;
    shape.width = 864;
    shape.height = 480;
    return shape;
}

Shape SceneDepth() {
    Shape shape = SceneColor();
    shape.color = false;
    return shape;
}

Reason ReasonOf(const Factor& factor, auto edit) {
    Shape shape = SceneColor();
    edit(shape);
    return Rescale::Classify(factor, shape);
}

}

TEST_CASE("Rescale: scaled sizes are the emulated GPU's, for every Resolution setting",
          "[nvn][rescale]") {
    using Settings::ResolutionSetup;
    for (const auto setup :
         {ResolutionSetup::Res1_4X, ResolutionSetup::Res1_2X, ResolutionSetup::Res3_4X,
          ResolutionSetup::Res1X, ResolutionSetup::Res5_4X, ResolutionSetup::Res3_2X,
          ResolutionSetup::Res2X, ResolutionSetup::Res3X, ResolutionSetup::Res4X,
          ResolutionSetup::Res5X, ResolutionSetup::Res6X, ResolutionSetup::Res7X,
          ResolutionSetup::Res8X}) {
        Settings::ResolutionScalingInfo info;
        Settings::TranslateResolutionInfo(setup, info);
        const Factor factor{info.up_scale, info.down_shift, info.down_divisor};
        CHECK(factor.Active() == info.active);
        for (const u32 size : {0u, 1u, 3u, 480u, 853u, 854u, 864u, 1080u, 2560u}) {
            CHECK(factor.Scale(size) == info.ScaleUp(size));
        }
        CHECK(factor.UpFactor() == info.up_factor);
        CHECK(factor.DownFactor() == info.down_factor);
    }
    CHECK(X2.Scale(864) == 1728);
    CHECK(X2.Scale(480) == 960);
    CHECK(X1_2.Scale(1) == 1);
    CHECK(X3_4.Scale(480) == 360);
    CHECK_FALSE(X1.Active());
    const auto saved = Settings::values.resolution_info;
    Settings::TranslateResolutionInfo(Settings::ResolutionSetup::Res3_2X,
                                      Settings::values.resolution_info);
    CHECK(Rescale::CurrentFactor() == X3_2);
    Settings::values.resolution_info = saved;
}

TEST_CASE("Rescale: nominal handheld scales round texture dimensions and signed edges exactly",
          "[nvn][rescale][nominal-scale]") {
    CHECK(X2_3.Scale(1920) == 1280);
    CHECK(X2_3.Scale(1080) == 720);
    CHECK(X4_3.Scale(1920) == 2560);
    CHECK(X4_3.Scale(1080) == 1440);
    CHECK(X2_3.Scale(0) == 0);
    CHECK(X2_3.Scale(1) == 1);
    CHECK(X2_3.Scale(2048) == 1365);
    CHECK(X2_3.ScaleEnd(2048) == 1366);
    CHECK(X2_3.ScaleStart(-1) == -1);
    CHECK(X2_3.ScaleEnd(-1) == 0);
    CHECK(X2_3.ScaleStart(-5) == -4);
    CHECK(X2_3.ScaleEnd(-5) == -3);
    CHECK(X2_3.ScaleStart(std::numeric_limits<s32>::min()) == -1'431'655'766);
    CHECK(X2_3.ScaleEnd(std::numeric_limits<s32>::min()) == -1'431'655'765);
    CHECK(X2_3.ScaleStart(std::numeric_limits<s32>::max()) == 1'431'655'764);
    CHECK(X2_3.ScaleEnd(std::numeric_limits<s32>::max()) == 1'431'655'765);
    CHECK(X4_3.Scale(std::numeric_limits<u32>::max()) == std::numeric_limits<u32>::max());
    CHECK(Rescale::ScaleRect(X2_3, {-4, -2, 5, 3}) == Rescale::Rect{-3, -2, 4, 3});
    CHECK(Rescale::ScaleRect(X2_3, {std::numeric_limits<s32>::max() - 8, 0, 64, 1}) ==
          Rescale::Rect{1'431'655'759, 0, 43, 1});
    CHECK(Rescale::ScaleRect(X4_3, {0, 0, std::numeric_limits<u32>::max(), 1}).width ==
          std::numeric_limits<u32>::max());

    constexpr Factor INVERSE_720{3, 0, 2};
    constexpr Factor INVERSE_1440{3, 0, 4};
    CHECK(INVERSE_720.Scale(X2_3.Scale(1920)) == 1920);
    CHECK(INVERSE_1440.Scale(X4_3.Scale(1080)) == 1080);
    CHECK(INVERSE_1440.ScaleStart(2561) == 1920);
    CHECK(INVERSE_1440.ScaleEnd(2561) == 1921);
    CHECK(X2_3.DownFactor() == 1.5f);
    CHECK(X4_3.DownFactor() == 0.75f);
    constexpr Factor COMBINED{4, 1, 3};
    CHECK(COMBINED.ScaleStart(-4) == X2_3.ScaleStart(-4));
    CHECK(COMBINED.ScaleEnd(4) == X2_3.ScaleEnd(4));

    const VkViewport viewport{-2.25f, 2.25f, 1920.0f, -1080.0f, 0.25f, 0.75f};
    const VkViewport scaled_720 = Rescale::ScaleViewport(X2_3, viewport);
    CHECK(scaled_720.x == -2.0f);
    CHECK(scaled_720.y == 2.0f);
    CHECK(scaled_720.width == 1280.0f);
    CHECK(scaled_720.height == -720.0f);
    CHECK(scaled_720.minDepth == viewport.minDepth);
    CHECK(scaled_720.maxDepth == viewport.maxDepth);
    const VkViewport scaled_1440 = Rescale::ScaleViewport(X4_3, viewport);
    CHECK(scaled_1440.x == -3.0f);
    CHECK(scaled_1440.y == 3.0f);
    CHECK(scaled_1440.width == 2560.0f);
    CHECK(scaled_1440.height == -1440.0f);
    CHECK(Rescale::ScaleViewport(X2_3, {0, 0, 0.5f, 1, 0, 1}).width == 1.0f);
    CHECK(Rescale::ScaleCopy(X2_3, {0, 0, 0, 0, 1920, 1080}, 1280, 720, 1280, 720) ==
          Rescale::CopyRegion{0, 0, 0, 0, 1280, 720});

    const auto saved = Settings::values.resolution_info;
    Settings::values.resolution_info.up_scale = 4;
    Settings::values.resolution_info.down_shift = 0;
    Settings::values.resolution_info.down_divisor = 3;
    Settings::values.resolution_info.preserve_guest_dimensions = false;
    CHECK(Rescale::CurrentFactor() == X4_3);
    Settings::values.resolution_info = saved;
}

TEST_CASE("Rescale: nominal targets preserve guest texture dimensions and boot ratios",
          "[nvn][rescale][nominal-scale]") {
    using Target = Settings::Nx2RenderTarget;
    Settings::ResolutionScalingInfo info;
    Settings::TranslateResolutionInfo(Settings::ResolutionSetup::Res3_2X, info);
    Settings::TranslateNx2ResolutionInfo(Target::Legacy, false, info);
    CHECK(info.up_scale == 3);
    CHECK(info.down_shift == 1);
    CHECK(info.down_divisor == 1);
    CHECK_FALSE(info.preserve_guest_dimensions);

    const auto boot_factor = [&](Target target, bool docked) {
        Settings::TranslateNx2ResolutionInfo(target, docked, info);
        const Factor factor{info.up_scale, info.down_shift, info.down_divisor,
                            info.preserve_guest_dimensions};
        const u32 native_height = docked ? 1440u : 1080u;
        CHECK(factor.Scale(native_height) == info.ScaleUp(native_height));
        return factor;
    };
    const Factor handheld_720 = boot_factor(Target::Target720p, false);
    const Factor handheld_1440 = boot_factor(Target::Target1440p, false);
    CHECK(handheld_720 == Factor{2, 0, 3, true});
    CHECK(handheld_1440 == Factor{4, 0, 3, true});
    CHECK(boot_factor(Target::Target1080p, false) == Factor{1, 0, 1, true});
    CHECK(boot_factor(Target::Target2160p, false) == Factor{2, 0, 1, true});
    CHECK(boot_factor(Target::Target720p, true) == Factor{1, 1, 1, true});
    CHECK(boot_factor(Target::Target1080p, true) == Factor{3, 2, 1, true});
    CHECK(boot_factor(Target::Target1440p, true) == Factor{1, 0, 1, true});
    CHECK(boot_factor(Target::Target2160p, true) == Factor{3, 1, 1, true});

    for (const Factor factor : {handheld_720, handheld_1440}) {
        auto exact = SceneColor();
        exact.width = 1920;
        exact.height = 1080;
        CHECK(Rescale::Classify(factor, exact) == Reason::Eligible);
        CHECK(factor.KeepsGuestSize(720));
        for (const u32 odd : {719u, 721u}) {
            auto uneven = exact;
            uneven.height = odd;
            CHECK_FALSE(factor.KeepsGuestSize(odd));
            CHECK(Rescale::Classify(factor, uneven) == Reason::GuestSize);
            CHECK_FALSE(Rescale::PassScaled(factor, std::array{exact, uneven}, nullptr, {}));
            const Factor legacy{factor.up, factor.shift, factor.denominator};
            CHECK(Rescale::Classify(legacy, uneven) == Reason::Eligible);
            uneven.height = exact.height;
            uneven.width = odd;
            CHECK(Rescale::Classify(factor, uneven) == Reason::GuestSize);
        }
    }
}

TEST_CASE("Rescale: eligibility mirrors the emulated texture cache", "[nvn][rescale]") {
    CHECK(Rescale::Classify(X2, SceneColor()) == Reason::Eligible);
    CHECK(Rescale::Classify(X2, SceneDepth()) == Reason::Eligible);
    CHECK(Rescale::Classify(X1, SceneColor()) == Reason::Inactive);
    CHECK(ReasonOf(X2, [](Shape& s) { s.two_d = false; }) == Reason::NotTwoD);
    CHECK(ReasonOf(X2, [](Shape& s) { s.linear = true; }) == Reason::Linear);
    CHECK(ReasonOf(X2, [](Shape& s) { s.alias = true; }) == Reason::Alias);
    CHECK(ReasonOf(X2, [](Shape& s) { s.sparse = true; }) == Reason::Sparse);
    CHECK(ReasonOf(X2, [](Shape& s) { s.transcoded = true; }) == Reason::Transcoded);
    CHECK(ReasonOf(X2, [](Shape& s) { s.levels = 2; }) == Reason::Levels);
    CHECK(ReasonOf(X2, [](Shape& s) { s.samples = 4; }) == Reason::Multisampled);
    CHECK(ReasonOf(X2, [](Shape& s) { s.blit_ok = false; }) == Reason::NoBlit);
    CHECK(ReasonOf(X2, [](Shape& s) { s.height = 288; }) == Reason::TooSmall);
    CHECK(ReasonOf(X2, [](Shape& s) { s.height = 289; }) == Reason::Eligible);
    CHECK(ReasonOf(X2, [](Shape& s) {
              s.color = false;
              s.height = 64;
          }) == Reason::Eligible);
    CHECK(ReasonOf(X2, [](Shape& s) { s.max_dimension = 1727; }) == Reason::TooLarge);
    CHECK(ReasonOf(X2, [](Shape& s) { s.max_dimension = 1728; }) == Reason::Eligible);
    CHECK(ReasonOf(X2, [](Shape& s) { s.max_dimension = 959; }) == Reason::TooLarge);
    CHECK(Rescale::Classify(X1_2, SceneColor()) == Reason::Eligible);
    CHECK(std::string_view{Rescale::ReasonName(Reason::NoBlit)}.size() > 0);
}

TEST_CASE("Rescale: a pass is scaled only when every attachment is eligible", "[nvn][rescale]") {
    Rescale::SceneSizes scene;
    const std::array<Shape, 1> color{SceneColor()};
    const Shape depth = SceneDepth();
    const auto scaled = [&](const Factor& factor, std::span<const Shape> colors, const Shape* z) {
        return Rescale::PassScaled(factor, colors, z, scene);
    };
    CHECK(scaled(X2, color, nullptr));
    CHECK(scaled(X2, color, &depth));
    CHECK_FALSE(scaled(X1, color, &depth));
    Shape small = SceneColor();
    small.height = 200;
    const std::array<Shape, 2> mixed{SceneColor(), small};
    CHECK_FALSE(scaled(X2, mixed, nullptr));
    Shape no_blit_depth = SceneDepth();
    no_blit_depth.blit_ok = false;
    CHECK_FALSE(scaled(X2, color, &no_blit_depth));
    CHECK_FALSE(scaled(X2, {}, nullptr));
    CHECK_FALSE(scaled(X2, {}, &depth));
    scene.Add(864, 480);
    CHECK(scaled(X2, {}, &depth));
    Shape shadow_map = SceneDepth();
    shadow_map.width = 4096;
    shadow_map.height = 4096;
    CHECK_FALSE(scaled(X2, {}, &shadow_map));
    CHECK(scaled(X2, color, &shadow_map));
    CHECK(scene.Contains(864, 480));
    CHECK_FALSE(scene.Contains(480, 864));
    CHECK(scene.Size() == 1);
}

TEST_CASE("Rescale: viewports, scissors and clears scale with the pass", "[nvn][rescale]") {
    const VkViewport viewport{10.0f, 20.0f, 100.0f, -50.0f, 0.0f, 1.0f};
    const VkViewport doubled = Rescale::ScaleViewport(X2, viewport);
    CHECK(doubled.x == 20.0f);
    CHECK(doubled.y == 40.0f);
    CHECK(doubled.width == 200.0f);
    CHECK(doubled.height == -100.0f);
    CHECK(doubled.minDepth == 0.0f);
    CHECK(doubled.maxDepth == 1.0f);
    const VkViewport halved = Rescale::ScaleViewport(X1_2, VkViewport{3.0f, 5.0f, 101.0f, -51.0f, 0.2f, 0.9f});
    CHECK(halved.x == 2.0f);
    CHECK(halved.y == 3.0f);
    CHECK(halved.width == 51.0f);
    CHECK(halved.height == -26.0f);
    CHECK(halved.minDepth == 0.2f);
    CHECK(halved.maxDepth == 0.9f);

    CHECK(Rescale::ScaleRect(X2, {16, 32, 100, 50}) == Rescale::Rect{32, 64, 200, 100});
    CHECK(Rescale::ScaleRect(X2, {0, 0, 864, 480}) == Rescale::Rect{0, 0, 1728, 960});
    const Rescale::Rect left = Rescale::ScaleRect(X3_2, {0, 0, 333, 100});
    const Rescale::Rect right = Rescale::ScaleRect(X3_2, {333, 0, 531, 100});
    CHECK(left.x == 0);
    CHECK(static_cast<s32>(left.width) + left.x >= right.x);
    CHECK(right.x + static_cast<s32>(right.width) == 1296);
    for (s32 x = 0; x < 8; ++x) {
        CHECK(Rescale::ScaleRect(X1_2, {x, x, 1, 1}).width == 1);
        CHECK(Rescale::ScaleRect(X1_2, {x, x, 1, 1}).height == 1);
    }
    CHECK(Rescale::ScaleRect(X2, {5, 5, 0, 0}).width == 0);
}

TEST_CASE("Rescale: a copy between two scaled images", "[nvn][rescale]") {
    const Rescale::CopyRegion whole =
        Rescale::ScaleCopy(X2, {0, 0, 0, 0, 864, 480}, 1728, 960, 1728, 960);
    CHECK(whole == Rescale::CopyRegion{0, 0, 0, 0, 1728, 960});
    const Rescale::CopyRegion part =
        Rescale::ScaleCopy(X2, {16, 32, 48, 64, 100, 50}, 1728, 960, 1728, 960);
    CHECK(part == Rescale::CopyRegion{32, 64, 96, 128, 200, 100});
    const Rescale::CopyRegion clamped =
        Rescale::ScaleCopy(X2, {16, 32, 48, 64, 100, 50}, 1728, 960, 150, 960);
    CHECK(clamped.width == 54);
    CHECK(clamped.height == 100);
    CHECK(Rescale::ScaleCopy(X2, {0, 0, 900, 0, 10, 10}, 1728, 960, 1728, 960).width == 0);
}

TEST_CASE("Rescale: which image of a storage holds the newest pixels", "[nvn][rescale]") {
    CHECK_FALSE(Rescale::NativeIsStale(State::Native));
    CHECK(Rescale::NativeIsStale(State::Scaled));
    CHECK_FALSE(Rescale::NativeIsStale(State::Both));
    CHECK_FALSE(Rescale::TwinIsCurrent(State::Native));
    CHECK(Rescale::TwinIsCurrent(State::Scaled));
    CHECK(Rescale::TwinIsCurrent(State::Both));
    CHECK(Rescale::AfterNativeWrite() == State::Native);
    CHECK(Rescale::AfterScaledWrite() == State::Scaled);
    CHECK(Rescale::AfterBlit() == State::Both);
    State state = State::Native;
    state = Rescale::AfterScaledWrite();
    CHECK(Rescale::NativeIsStale(state));
    state = Rescale::AfterBlit();
    CHECK_FALSE(Rescale::NativeIsStale(state));
    CHECK(Rescale::TwinIsCurrent(state));
    state = Rescale::AfterNativeWrite();
    CHECK_FALSE(Rescale::TwinIsCurrent(state));
}

TEST_CASE("Rescale: the words that tell a shader which bindings are twins", "[nvn][rescale]") {
    Rescale::Words words;
    CHECK_FALSE(words.Any());
    words.SetTexture(0);
    words.SetTexture(37);
    words.SetImage(3);
    words.SetImage(33);
    const Rescale::Words::Data data = words.Get();
    CHECK(data.size() == 6);
    CHECK(data[0] == 1u);
    CHECK(data[1] == 1u << 5);
    CHECK(data[2] == 0u);
    CHECK(data[3] == 0u);
    CHECK(data[4] == 1u << 3);
    CHECK(data[5] == 1u << 1);
    CHECK(words.TextureIsSet(37));
    CHECK_FALSE(words.TextureIsSet(36));
    CHECK(words.ImageIsSet(33));
    words.SetTexture(Rescale::TEXTURE_BITS);
    words.SetImage(Rescale::IMAGE_BITS);
    CHECK(words.Get() == data);
    CHECK_FALSE(words.TextureIsSet(Rescale::TEXTURE_BITS));
    words.Clear();
    CHECK_FALSE(words.Any());

    Rescale::Words mine;
    Vulkan::RescalingPushConstant reference;
    for (u32 index = 0; index < 100; ++index) {
        const bool texture = index % 3 == 0;
        if (texture) {
            mine.SetTexture(index);
        }
        reference.PushTexture(texture);
    }
    for (u32 index = 0; index < 50; ++index) {
        const bool image = index % 5 == 1;
        if (image) {
            mine.SetImage(index);
        }
        reference.PushImage(image);
    }
    CHECK(mine.Get() == reference.Data());

    DrawPlan plan;
    plan.rescale_words.SetTexture(2);
    plan.Clear();
    CHECK_FALSE(plan.rescale_words.Any());
}

TEST_CASE("Rescale: push constants are only skipped when the words are the same", "[nvn][rescale]") {
    PassBoundState state;
    PassBoundState::PushWords scaled;
    scaled.words[0] = 0b101;
    scaled.down_factor = 0.5f;
    CHECK_FALSE(state.TakePushConstants(false, scaled));
    CHECK(state.TakePushConstants(false, scaled));
    PassBoundState::PushWords other = scaled;
    other.words[0] = 0b111;
    CHECK_FALSE(state.TakePushConstants(false, other));
    CHECK(state.TakePushConstants(false, other));
    other.down_factor = 1.0f;
    CHECK_FALSE(state.TakePushConstants(false, other));
    state.Reset();
    CHECK_FALSE(state.TakePushConstants(false));
    CHECK(state.TakePushConstants(false));
    CHECK(state.TakePushConstants(false, PassBoundState::PushWords{}));
}

TEST_CASE("Rescale: the twin is host-only; guest-visible sizes stay native", "[nvn][rescale]") {
    Storage native;
    native.extent = {864, 480, 1};
    native.layers = 1;
    native.levels = 1;
    native.desc.target = static_cast<s32>(TexTarget::Dim2D);
    native.desc.width = 864;
    native.desc.height = 480;
    native.desc.levels = 1;
    native.layout.size = 864 * 480 * 4;
    native.vram_bytes = 864 * 480 * 4;
    native.aspect = VK_IMAGE_ASPECT_COLOR_BIT;
    native.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    native.create_flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;

    const std::shared_ptr<Storage> twin = MakeScaledTwin(native, X2);
    CHECK(native.extent.width == 864);
    CHECK(native.extent.height == 480);
    CHECK(native.desc.width == 864);
    CHECK(native.desc.height == 480);
    CHECK(native.layout.size == 864u * 480u * 4u);
    CHECK(native.scale_state == State::Native);
    CHECK(native.scaled == nullptr);
    CHECK(twin->extent.width == 1728);
    CHECK(twin->extent.height == 960);
    CHECK(twin->extent.depth == 1);
    CHECK(twin->levels == 1);
    CHECK(twin->layers == 1);
    CHECK(twin->samples == VK_SAMPLE_COUNT_1_BIT);
    CHECK(twin->aspect == native.aspect);
    CHECK(twin->usage == native.usage);
    CHECK(twin->create_flags == native.create_flags);
    CHECK(twin->scale_owner == &native);
    CHECK(twin->contents_valid);
    CHECK(twin->origin == StorageOrigin::Gpu);
    CHECK_FALSE(twin->cached);
    CHECK(twin->scaled == nullptr);
    CHECK(twin->vram_bytes == 1728u * 960u * 4u);
    CHECK(twin->desc.target == native.desc.target);
    CHECK(twin->desc.format == native.desc.format);

    const std::shared_ptr<Storage> half = MakeScaledTwin(native, X1_2);
    CHECK(half->extent.width == 432);
    CHECK(half->extent.height == 240);
}

namespace {

struct IrFixture {
    explicit IrFixture(Shader::Stage stage) {
        program.stage = stage;
        program.post_order_blocks.push_back(&block);
    }

    Shader::IR::Inst* Add(Shader::IR::Opcode op, std::initializer_list<Shader::IR::Value> args,
                          Shader::IR::TextureInstInfo info) {
        return &*block.PrependNewInst(block.end(), op, args, info.raw);
    }
    Shader::IR::Inst* Fetch(Shader::TextureType type, u32 index, u32 x = 3) {
        Shader::IR::IREmitter ir{block};
        coords = type == Shader::TextureType::ColorArray2D
                     ? ir.CompositeConstruct(ir.Imm32(x), ir.Imm32(4u), ir.Imm32(1u))
                     : ir.CompositeConstruct(ir.Imm32(x), ir.Imm32(4u));
        Shader::IR::TextureInstInfo info{};
        info.descriptor_index.Assign(index);
        info.type.Assign(type);
        return Add(Shader::IR::Opcode::ImageFetch,
                   {Shader::IR::Value{}, coords, Shader::IR::Value{}, ir.Imm32(0u),
                    Shader::IR::Value{}},
                   info);
    }
    Shader::IR::Inst* Dimensions(Shader::TextureType type, u32 index) {
        Shader::IR::IREmitter ir{block};
        Shader::IR::TextureInstInfo info{};
        info.descriptor_index.Assign(index);
        info.type.Assign(type);
        return Add(Shader::IR::Opcode::ImageQueryDimensions,
                   {Shader::IR::Value{}, ir.Imm32(0u), ir.Imm1(false)}, info);
    }
    [[nodiscard]] size_t Count(Shader::IR::Opcode op) {
        size_t count = 0;
        for (const Shader::IR::Inst& inst : block.Instructions()) {
            count += inst.GetOpcode() == op ? 1 : 0;
        }
        return count;
    }

    Shader::ObjectPool<Shader::IR::Inst> pool;
    Shader::IR::Block block{pool};
    Shader::IR::Program program;
    Shader::IR::Value coords;
};

struct ScaledSetting {
    ScaledSetting() : saved{Settings::values.resolution_info} {
        Settings::TranslateResolutionInfo(Settings::ResolutionSetup::Res2X,
                                          Settings::values.resolution_info);
    }
    ~ScaledSetting() {
        Settings::values.resolution_info = saved;
    }
    Settings::ResolutionScalingInfo saved;
};

}

TEST_CASE("Rescale: the recompiler's pass keeps a shader in guest pixels (fragment)", "[nvn][rescale]") {
    using Shader::IR::Opcode;
    const ScaledSetting setting;
    IrFixture f{Shader::Stage::Fragment};
    Shader::IR::IREmitter ir{f.block};
    const Shader::IR::F32 frag_x = ir.GetAttribute(Shader::IR::Attribute::PositionX);
    Shader::IR::Inst* const frag_x_inst = frag_x.Inst();
    const Shader::IR::F32 used = ir.FPMul(frag_x, frag_x);
    (void)used;
    Shader::IR::Inst* const fetch = f.Fetch(Shader::TextureType::Color2D, 2);
    const Shader::IR::Value original_coords = f.coords;
    Shader::IR::Inst* const fetch_cube = f.Fetch(Shader::TextureType::ColorCube, 3);
    const Shader::IR::Value cube_coords = f.coords;
    Shader::IR::Inst* const dims = f.Dimensions(Shader::TextureType::Color2D, 2);
    (void)dims;

    Shader::Optimization::RescalingPass(f.program);

    CHECK(f.Count(Opcode::ResolutionDownFactor) >= 1);
    CHECK(f.Count(Opcode::FPMul32) >= 1);
    CHECK(frag_x_inst->GetOpcode() == Opcode::Identity);
    CHECK(frag_x_inst->Arg(0).Inst()->GetOpcode() == Opcode::FPMul32);
    CHECK(f.Count(Opcode::IsTextureScaled) == 2);
    CHECK(fetch->Arg(1).InstRecursive() != original_coords.InstRecursive());
    CHECK(f.Count(Opcode::FPFloor32) >= 2);
    CHECK((f.Count(Opcode::SDiv32) + f.Count(Opcode::UDiv32)) >= 2);
    CHECK(fetch_cube->Arg(1).InstRecursive() == cube_coords.InstRecursive());
}

TEST_CASE("Rescale: the recompiler's pass keeps a compute shader's reads in guest pixels",
          "[nvn][rescale]") {
    using Shader::IR::Opcode;
    const ScaledSetting setting;
    IrFixture f{Shader::Stage::Compute};
    Shader::IR::Inst* const fetch = f.Fetch(Shader::TextureType::Color2D, 0);
    const Shader::IR::Value original_coords = f.coords;
    Shader::IR::Inst* const array_fetch = f.Fetch(Shader::TextureType::ColorArray2D, 1);
    const Shader::IR::Value array_coords = f.coords;
    Shader::IR::Inst* const buffer_fetch = f.Fetch(Shader::TextureType::Color1D, 2);
    const Shader::IR::Value line_coords = f.coords;

    Shader::Optimization::RescalingPass(f.program);

    CHECK(fetch->Arg(1).InstRecursive() != original_coords.InstRecursive());
    CHECK(array_fetch->Arg(1).InstRecursive() != array_coords.InstRecursive());
    CHECK(f.Count(Opcode::IsTextureScaled) == 2);
    CHECK(f.Count(Opcode::IMul32) >= 2);
    CHECK(f.Count(Opcode::SelectU32) >= 4);
    CHECK(f.Count(Opcode::GetAttribute) == 0);
    CHECK(f.Count(Opcode::FPFloor32) == 0);
    CHECK(f.Count(Opcode::ResolutionDownFactor) == 0);
    CHECK(buffer_fetch->Arg(1).InstRecursive() == line_coords.InstRecursive());
}

TEST_CASE("Rescale: a 2/3 shader uses signed floor for fetches and inverse sizes for queries",
          "[nvn][rescale][nominal-scale-shader]") {
    using Shader::IR::Opcode;
    const ScaledSetting setting;
    Settings::TranslateNx2ResolutionInfo(Settings::Nx2RenderTarget::Target720p, false,
                                         Settings::values.resolution_info);
    IrFixture f{Shader::Stage::Compute};
    const auto* fetch = f.Fetch(Shader::TextureType::Color2D, 2, static_cast<u32>(-5));
    const auto* dimensions = f.Dimensions(Shader::TextureType::Color2D, 2);
    Shader::Optimization::RescalingPass(f.program);

    const auto* x = fetch->Arg(1).Inst()->Arg(0).Inst();
    REQUIRE(x->GetOpcode() == Opcode::SelectU32);
    CHECK(x->Arg(0).Inst()->GetOpcode() == Opcode::IsTextureScaled);
    const auto* signed_floor = x->Arg(1).Inst();
    REQUIRE(signed_floor->GetOpcode() == Opcode::SelectU32);
    CHECK(signed_floor->Arg(0).Inst()->GetOpcode() == Opcode::SLessThan);
    const auto* quotient = signed_floor->Arg(2).Inst();
    REQUIRE(quotient->GetOpcode() == Opcode::SDiv32);
    CHECK(quotient->Arg(1).U32() == 3);
    const auto* fix_negative = signed_floor->Arg(1).Inst();
    REQUIRE(fix_negative->GetOpcode() == Opcode::SelectU32);
    CHECK(fix_negative->Arg(0).Inst()->GetOpcode() == Opcode::IEqual);
    CHECK(fix_negative->Arg(1).Inst() == quotient);
    const auto* minus_one = fix_negative->Arg(2).Inst();
    REQUIRE(minus_one->GetOpcode() == Opcode::ISub32);
    CHECK(minus_one->Arg(0).Inst() == quotient);
    CHECK(minus_one->Arg(1).U32() == 1);

    const auto* width = dimensions->Arg(0).Inst()->Arg(0).Inst();
    REQUIRE(width->GetOpcode() == Opcode::SelectU32);
    CHECK(width->Arg(0).Inst()->GetOpcode() == Opcode::IsTextureScaled);
    const auto* inverse = width->Arg(1).Inst();
    REQUIRE(inverse->GetOpcode() == Opcode::UDiv32);
    CHECK(inverse->Arg(1).U32() == 2);
    const auto* extent_times_three = inverse->Arg(0).Inst();
    REQUIRE(extent_times_three->GetOpcode() == Opcode::IMul32);
    CHECK(extent_times_three->Arg(1).U32() == 3);
}

TEST_CASE("Upscaler: only an input of the game DLSS output size counts as upscaled",
          "[nvn][upscale]") {
    using VideoCore::Upscaler::IsUpscaledSize;
    using VideoCore::Upscaler::Rect;
    const std::array<Rect, 2> outputs{{{0, 0, 2560, 1440}, {64, 32, 640, 360}}};
    CHECK(IsUpscaledSize({0, 0, 2560, 1440}, outputs));
    CHECK(IsUpscaledSize({0, 0, 640, 360}, outputs));
    CHECK_FALSE(IsUpscaledSize({0, 0, 1920, 1080}, outputs));
    CHECK_FALSE(IsUpscaledSize({0, 0, 2560, 360}, outputs));
    CHECK_FALSE(IsUpscaledSize({0, 0, 2560, 1440}, {}));
}

TEST_CASE("Upscaler: FSR 3.1 needs images with a full mip pyramid", "[nvn][upscale]") {
    CHECK(Fsr3Gpu::PyramidLevels({3840, 2160}) == 11);
    CHECK(Fsr3Gpu::PyramidLevels({64, 36}) == 6);
    CHECK(Fsr3Gpu::PyramidLevels({48, 48}) == 5);
    CHECK(Fsr3Gpu::PyramidLevels({2, 2}) == 1);
    CHECK(Fsr3Gpu::SupportsSize({1280, 720}, {1920, 1080}));
    CHECK(Fsr3Gpu::SupportsSize({32, 32}, {64, 64}));
    CHECK_FALSE(Fsr3Gpu::SupportsSize({32, 32}, {48, 48}));
    CHECK_FALSE(Fsr3Gpu::SupportsSize({1, 720}, {1920, 1080}));
}

TEST_CASE("Upscaler: FSR 3.1 ignores an unusable pre-exposure", "[nvn][upscale]") {
    CHECK(Fsr3Gpu::UsablePreExposure(2.0f) == 2.0f);
    CHECK(Fsr3Gpu::UsablePreExposure(0.0f) == 1.0f);
    CHECK(Fsr3Gpu::UsablePreExposure(-1.0f) == 1.0f);
    CHECK(Fsr3Gpu::UsablePreExposure(std::numeric_limits<f32>::infinity()) == 1.0f);
    CHECK(Fsr3Gpu::UsablePreExposure(std::numeric_limits<f32>::quiet_NaN()) == 1.0f);
}

TEST_CASE("Upscaler: an FSR 3.1 history is dropped once no present used it", "[nvn][upscale]") {
    CHECK_FALSE(Fsr3Gpu::IsIdle(100, 100));
    CHECK_FALSE(Fsr3Gpu::IsIdle(100, 100 + Fsr3Gpu::IDLE_PRESENTS));
    CHECK(Fsr3Gpu::IsIdle(100, 101 + Fsr3Gpu::IDLE_PRESENTS));
}

TEST_CASE("Rescale: OoT's scene twin is taken by the upscaler at 2X and 3X", "[nvn][rescale][dlaa]") {
    using VideoCore::Upscaler::Backend;
    using VideoCore::Upscaler::PromoteNearNativeToDlaa;
    using VideoCore::Upscaler::UpscaleInputFitsOutput;
    constexpr u32 out_w = 2560;
    constexpr u32 out_h = 1440;
    const auto twin_fits = [&](const Factor& factor, u32 width, u32 height) {
        const Rescale::Rect scaled = Rescale::ScaleRect(factor, {0, 0, width, height});
        return UpscaleInputFitsOutput(scaled.width, scaled.height, out_w, out_h);
    };
    CHECK(Rescale::ScaleRect(X2, {0, 0, 854, 480}).width == 1708);
    CHECK(twin_fits(X2, 854, 480));
    CHECK(twin_fits(X2, 953, 536));
    const Rescale::Rect scaled_3x = Rescale::ScaleRect(Factor{3, 0}, {0, 0, 854, 480});
    CHECK(scaled_3x.width == 2562);
    CHECK(scaled_3x.height == 1440);
    CHECK(twin_fits(Factor{3, 0}, 854, 480));
    CHECK_FALSE(twin_fits(Factor{3, 0}, 953, 536));
    CHECK_FALSE(twin_fits(Factor{3, 0}, 1920, 1080));
    CHECK_FALSE(UpscaleInputFitsOutput(2562, 1000, out_w, out_h));
    CHECK_FALSE(UpscaleInputFitsOutput(2563, 1440, out_w, out_h));
    CHECK(UpscaleInputFitsOutput(2560, 1440, out_w, out_h));
    CHECK(PromoteNearNativeToDlaa(Backend::Dlss, 2562, 1440, out_w, out_h) == Backend::Dlaa);
    CHECK(PromoteNearNativeToDlaa(Backend::Dlss, 2560, 1440, out_w, out_h) == Backend::Dlaa);
    CHECK(PromoteNearNativeToDlaa(Backend::Dlss, 1708, 960, out_w, out_h) == Backend::Dlss);
    CHECK(PromoteNearNativeToDlaa(Backend::Dlss, 2859, 1608, out_w, out_h) == Backend::Dlss);
    CHECK(PromoteNearNativeToDlaa(Backend::Fsr, 2562, 1440, out_w, out_h) == Backend::Fsr);
    CHECK(PromoteNearNativeToDlaa(Backend::Dlaa, 2562, 1440, out_w, out_h) == Backend::Dlaa);
}
