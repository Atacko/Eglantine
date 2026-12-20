// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later


#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <tuple>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "video_core/renderer_vulkan/nvn/nvn_barrier.h"
#include "video_core/renderer_vulkan/nvn/nvn_draw.h"
#include "video_core/renderer_vulkan/nvn/nvn_draw_resources.h"
#include "video_core/renderer_vulkan/nvn/nvn_descriptor_template.h"
#include "video_core/renderer_vulkan/nvn/nvn_pass_state.h"
#include "video_core/renderer_vulkan/nvn/nvn_uniform_snapshot.h"
#include "video_core/renderer_vulkan/nvn/nvn_vertex_stage.h"

namespace {

using Vulkan::Nvn::PassBoundState;

TEST_CASE("NVN staged input rejects distant writes and keeps physical aliases", "[nvn][vertex]") {
    Vulkan::Nvn::StagedVertexPages pages;
    constexpr u64 base = 0x3217520000ULL;
    CHECK_FALSE(pages.MayOverlap(base, 4));
    pages.Note(base, 1);
    CHECK(pages.MayOverlap(base, 1));
    CHECK_FALSE(pages.MayOverlap(base + 0x1000000, 64));
    pages.Note(base - 1, 0x100000);
    for (u64 i = 0; i < 0x100000; i += 4096) {
        CHECK(pages.MayOverlap(base - 1 + i, 1));
    }
    CHECK(pages.MayOverlap(base - 0x200000, 0x200000));
    CHECK(pages.MayOverlap(base + 0xffffe, 2));
    CHECK_FALSE(pages.MayOverlap(base, 0));
    pages.Clear();
    CHECK_FALSE(pages.MayOverlap(base, 4));
}

template <typename T>
T Handle(std::uintptr_t value) {
    return reinterpret_cast<T>(value);
}

struct Descriptors {
    std::vector<PassBoundState::WriteSig> writes{{0, 6, 1}, {1, 1, 2}};
    std::vector<VkDescriptorBufferInfo> buffers{{Handle<VkBuffer>(0x10), 0, 256}};
    std::vector<PassBoundState::ImageSig> images{
        {Handle<VkSampler>(0x20), Handle<VkImageView>(0x30),
         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {Handle<VkSampler>(0x21), Handle<VkImageView>(0x31),
         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
};

}

TEST_CASE("NVN flip layout hints are shared across queues without retaining the target",
          "[nvn][pass_state]") {
    Vulkan::Nvn::FlipTargetList<int> first;
    Vulkan::Nvn::FlipTargetList<int> second;
    auto image = std::make_shared<int>();
    constexpr auto sampled = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    auto hint = std::make_shared<VkImageLayout>(sampled);
    first.Note(image, sampled, hint);
    second.Note(image, sampled, hint);
    CHECK_FALSE(first[0].MayNeedFlip());
    *hint = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    CHECK(first[0].MayNeedFlip());
    CHECK(second[0].MayNeedFlip());
    *hint = VK_IMAGE_LAYOUT_GENERAL;
    CHECK_FALSE(second[0].MayNeedFlip());
    *hint = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    CHECK(first[0].MayNeedFlip());
    image.reset();
    hint.reset();
    CHECK(first[0].target.expired());
    CHECK(second[0].target.expired());
}

TEST_CASE("NVN uniform lookup rechecks the live snapshot after drops and collisions",
          "[nvn][pass_state][nvn-uniform]") {
    using Vulkan::Nvn::UniformSnapshotView;
    using VideoCommon::Nvn::UniformSnapshot;
    constexpr size_t missing = UniformSnapshotView::npos;
    UniformSnapshotView view;
    UniformSnapshot snap;
    snap.ranges = {{0x1000, 0x1100, 0}, {0x9000, 0x9800, 0x100}};
    snap.bytes.resize(0x900);
    view.Reset(&snap, 4);
    CHECK(view.Find(0x1000, 0x100) == 0);
    CHECK(view.Find(0x1010, 0xf0) == 0);
    CHECK(view.Find(0x1010, 0xf1) == missing);
    CHECK(view.Find(0x1100, 1) == missing);
    CHECK(view.Find(0x9000, 1) == 1);
    CHECK(view.Find(0x1000, 1) == 0);
    CHECK(view.Find(0x9000, 0x800) == 1);
    CHECK(view.Drop(0x97ff, 0x9900) == 1);
    CHECK(view.Find(0x9000, 0x100) == missing);
    view.Reset(nullptr);
    CHECK(view.Find(0x9000, 1) == missing);
    snap.ranges.erase(snap.ranges.begin());
    view.Reset(&snap, 5);
    CHECK(view.Find(0x9000, 0x800) == 0);
    CHECK(view.Find(0x1000, 1) == missing);
    CHECK(view.Find(0x9000, ~u64{0}) == missing);
    CHECK(view.DropAll() == 1);
    CHECK(view.Find(0x9000, 1) == missing);
    CHECK(view.DropAll() == 0);
}

TEST_CASE("NVN uniform invalidation counts each live range only once",
          "[nvn][pass_state][nvn-uniform]") {
    Vulkan::Nvn::UniformSnapshotView view;
    VideoCommon::Nvn::UniformSnapshot snap;
    snap.ranges = {{0x1000, 0x1100, 0}, {0x9000, 0x9800, 0x100}};
    snap.bytes.resize(0x900);
    view.Reset(&snap, 5);
    CHECK(view.Drop(0, 0x1000) == 0);
    CHECK(view.Drop(0x9800, 0x9900) == 0);
    CHECK(view.DropOverlapping({{0x1000, 0x1010}}) == 1);
    CHECK(view.Drop(0x1000, 0x1100) == 0);
    CHECK(view.Find(0x9000, 1) == 1);
    CHECK(view.Drop(0x9700, 0x9801) == 1);
    CHECK(view.DropAll() == 0);
    CHECK(view.Layer(0x9000, snap.bytes.data(), 1) == 0);
    view.Reset(&snap, 6);
    CHECK(view.DropAll() == 2);
}

TEST_CASE("NVN uniform uploads are only reused for a live aligned range",
          "[nvn][pass_state][nvn-uniform]") {
    using Vulkan::Nvn::UniformSnapshotView;
    VideoCommon::Nvn::UniformSnapshot snap;
    snap.ranges = {{0x1020, 0x1300, 0}, {0x9000, 0x9200, 0x2e0}};
    snap.bytes.resize(0x4e0);
    UniformSnapshotView view;
    view.Reset(&snap, 1);
    const auto buffer = Handle<VkBuffer>(0x100);
    const auto other = Handle<VkBuffer>(0x200);
    CHECK_FALSE(view.Uploaded(0, 0x1100, 256).buffer);
    view.UploadAt(0) = {buffer, 0x420};
    view.UploadAt(1) = {other, 0x4000};
    const auto info = view.Uploaded(0, 0x1100, 0x200);
    CHECK(info.buffer == buffer);
    CHECK(info.offset == 0x500);
    CHECK(info.range == 0x200);
    CHECK_FALSE(view.Uploaded(0, 0x1020, 1).buffer);
    CHECK_FALSE(view.Uploaded(0, 0x1000, 1).buffer);
    CHECK_FALSE(view.Uploaded(0, 0x1300, 0).buffer);
    CHECK_FALSE(view.Uploaded(0, 0x1100, ~u64{0}).buffer);
    CHECK_FALSE(view.Uploaded(1, 0x1100, 256).buffer);
    CHECK_FALSE(view.Uploaded(UniformSnapshotView::npos, 0x1100, 256).buffer);
    const u8 byte = 17;
    REQUIRE(view.Layer(0x11ff, &byte, 1) == 1);
    CHECK_FALSE(view.Uploaded(0, 0x1100, 256).buffer);
    CHECK(view.Uploaded(1, 0x9000, 256).buffer == other);
    view.UploadAt(0) = {buffer, 0x620};
    CHECK(view.Uploaded(0, 0x1100, 256).offset == 0x700);
    REQUIRE(view.Drop(0x11ff, 0x1201) == 1);
    CHECK_FALSE(view.Uploaded(0, 0x1100, 256).buffer);
    view.Reset(&snap, 2);
    CHECK_FALSE(view.Uploaded(1, 0x9000, 256).buffer);
    view.Reset(nullptr);
    CHECK_FALSE(view.Uploaded(0, 0x1100, 256).buffer);
}

TEST_CASE("NVN dynamic values retain exact float bits and the force-record path",
          "[nvn][pass_state]") {
    using Vulkan::Nvn::ReplaceDynamicState;
    float width = 0.0f;
    CHECK_FALSE(ReplaceDynamicState(width, 0.0f, true));
    CHECK(ReplaceDynamicState(width, -0.0f, true));
    CHECK(std::bit_cast<u32>(width) == 0x80000000u);
    CHECK_FALSE(ReplaceDynamicState(width, -0.0f, true));
    CHECK(ReplaceDynamicState(width, -0.0f, false));
    const float nan = std::bit_cast<float>(0x7fc00001u);
    CHECK(ReplaceDynamicState(width, nan, true));
    CHECK_FALSE(ReplaceDynamicState(width, nan, true));
    CHECK(ReplaceDynamicState(width, std::bit_cast<float>(0x7fc00002u), true));
    VideoCommon::Nvn::ViewportRect current{0.0f, 0.0f, 640.0f, 480.0f};
    auto next = current;
    CHECK_FALSE(ReplaceDynamicState(current, next, true));
    next.width = 1280.0f;
    CHECK(ReplaceDynamicState(current, next, true));
    CHECK(current.width == 1280.0f);
    CHECK_FALSE(ReplaceDynamicState(current, next, true));
    CHECK(ReplaceDynamicState(current, next, false));
}

TEST_CASE("NVN pass state: descriptors are skipped only when identical on the same layout",
          "[nvn][pass_state]") {
    PassBoundState state;
    const auto layout = Handle<VkPipelineLayout>(0x100);
    Descriptors d;
    state.OnPipelineBind(layout, true);
    REQUIRE_FALSE(state.TakeDescriptors(layout, d.writes, d.buffers, d.images));
    REQUIRE(state.TakeDescriptors(layout, d.writes, d.buffers, d.images));

    SECTION("a changed buffer offset records again") {
        d.buffers[0].offset = 256;
        REQUIRE_FALSE(state.TakeDescriptors(layout, d.writes, d.buffers, d.images));
        REQUIRE(state.TakeDescriptors(layout, d.writes, d.buffers, d.images));
    }
    SECTION("a changed buffer range, view, sampler or layout records again") {
        auto buffers = d.buffers;
        buffers[0].range = 512;
        REQUIRE_FALSE(state.TakeDescriptors(layout, d.writes, buffers, d.images));
        auto images = d.images;
        images[1].view = Handle<VkImageView>(0x99);
        REQUIRE_FALSE(state.TakeDescriptors(layout, d.writes, buffers, images));
        images[1].sampler = Handle<VkSampler>(0x98);
        REQUIRE_FALSE(state.TakeDescriptors(layout, d.writes, buffers, images));
        images[1].layout = VK_IMAGE_LAYOUT_GENERAL;
        REQUIRE_FALSE(state.TakeDescriptors(layout, d.writes, buffers, images));
    }
    SECTION("a different write shape records again") {
        auto writes = d.writes;
        writes[1].count = 3;
        REQUIRE_FALSE(state.TakeDescriptors(layout, writes, d.buffers, d.images));
    }
    SECTION("a different pipeline layout disturbs the push set") {
        const auto other = Handle<VkPipelineLayout>(0x200);
        state.OnPipelineBind(other, true);
        REQUIRE_FALSE(state.TakeDescriptors(other, d.writes, d.buffers, d.images));
        state.OnPipelineBind(layout, true);
        REQUIRE_FALSE(state.TakeDescriptors(layout, d.writes, d.buffers, d.images));
    }
    SECTION("Reset (pass begin/end, command buffer start) forgets everything") {
        state.Reset();
        state.OnPipelineBind(layout, true);
        REQUIRE_FALSE(state.TakeDescriptors(layout, d.writes, d.buffers, d.images));
    }
    SECTION("an uncomparable push forgets the descriptors") {
        state.ForgetDescriptors();
        REQUIRE_FALSE(state.TakeDescriptors(layout, d.writes, d.buffers, d.images));
    }
}

TEST_CASE("NVN pass state: template descriptors elide identical buffer and image bindings",
          "[nvn][pass_state]") {
    PassBoundState state;
    const auto layout = Handle<VkPipelineLayout>(0x100);
    std::vector<VkDescriptorBufferInfo> buffers{{Handle<VkBuffer>(0x10), 0, 256}};
    std::vector<VkDescriptorImageInfo> images{
        {Handle<VkSampler>(0x20), Handle<VkImageView>(0x30),
         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {Handle<VkSampler>(0x21), Handle<VkImageView>(0x31),
         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
    state.OnPipelineBind(layout, true);
    REQUIRE_FALSE(state.TakeTemplateDescriptors(layout, buffers, images));
    REQUIRE(state.TakeTemplateDescriptors(layout, buffers, images));

    SECTION("a changed buffer offset or range records again") {
        buffers[0].offset = 128;
        REQUIRE_FALSE(state.TakeTemplateDescriptors(layout, buffers, images));
        REQUIRE(state.TakeTemplateDescriptors(layout, buffers, images));
        buffers[0].range = 512;
        REQUIRE_FALSE(state.TakeTemplateDescriptors(layout, buffers, images));
    }
    SECTION("a changed image view, sampler or layout records again") {
        auto next_images = images;
        next_images[1].imageView = Handle<VkImageView>(0x99);
        REQUIRE_FALSE(state.TakeTemplateDescriptors(layout, buffers, next_images));
        next_images[1].sampler = Handle<VkSampler>(0x98);
        REQUIRE_FALSE(state.TakeTemplateDescriptors(layout, buffers, next_images));
        next_images[1].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
        REQUIRE_FALSE(state.TakeTemplateDescriptors(layout, buffers, next_images));
        REQUIRE(state.TakeTemplateDescriptors(layout, buffers, next_images));
    }
    SECTION("a different pipeline layout invalidates template descriptors") {
        const auto other = Handle<VkPipelineLayout>(0x200);
        state.OnPipelineBind(other, true);
        REQUIRE_FALSE(state.TakeTemplateDescriptors(other, buffers, images));
        state.OnPipelineBind(layout, true);
        REQUIRE_FALSE(state.TakeTemplateDescriptors(layout, buffers, images));
    }
    SECTION("ForgetDescriptors and Reset clear template descriptor tracking") {
        state.ForgetDescriptors();
        REQUIRE_FALSE(state.TakeTemplateDescriptors(layout, buffers, images));
        REQUIRE(state.TakeTemplateDescriptors(layout, buffers, images));
        state.Reset();
        state.OnPipelineBind(layout, true);
        REQUIRE_FALSE(state.TakeTemplateDescriptors(layout, buffers, images));
    }
}

TEST_CASE("NVN descriptor templates read interleaved bindings from typed scratch arrays",
          "[nvn][pass_state][descriptor-template]") {
    using Vulkan::Nvn::DescriptorTemplateLayout;
    const DescriptorTemplateLayout layout{{2, 3, 1}};
    const std::array<VkDescriptorSetLayoutBinding, 5> bindings{{
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2, {}, nullptr},
        {1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, {}, nullptr},
        {2, VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, 1, {}, nullptr},
        {3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, {}, nullptr},
        {4, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, {}, nullptr},
    }};
    const std::array buffers{
        VkDescriptorBufferInfo{Handle<VkBuffer>(8), 0, 256},
        VkDescriptorBufferInfo{Handle<VkBuffer>(9), 64, 32},
    };
    std::array images{
        VkDescriptorImageInfo{Handle<VkSampler>(2), Handle<VkImageView>(3),
                              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        VkDescriptorImageInfo{Handle<VkSampler>(4), Handle<VkImageView>(5),
                              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        VkDescriptorImageInfo{VK_NULL_HANDLE, Handle<VkImageView>(6), VK_IMAGE_LAYOUT_GENERAL},
    };
    const std::array views{Handle<VkBufferView>(7)};
    std::vector<std::byte> scratch;
    auto offsets = layout.Offsets();
    std::array<VkDescriptorUpdateTemplateEntry, bindings.size()> entries;
    for (size_t i = 0; i < bindings.size(); ++i) {
        entries[i] = DescriptorTemplateLayout::Entry(bindings[i], offsets);
        CHECK(entries[i].dstBinding == bindings[i].binding);
        CHECK(entries[i].descriptorType == bindings[i].descriptorType);
        CHECK(entries[i].descriptorCount == bindings[i].descriptorCount);
    }

    const auto check = [&] {
        const auto* data =
            static_cast<const std::byte*>(layout.Pack(buffers, images, views, scratch));
        REQUIRE(data == scratch.data());
        CHECK(std::memcmp(data + entries[0].offset, &images[0], entries[0].stride) == 0);
        CHECK(std::memcmp(data + entries[0].offset + entries[0].stride, &images[1],
                          entries[0].stride) == 0);
        CHECK(std::memcmp(data + entries[1].offset, &buffers[0], entries[1].stride) == 0);
        CHECK(std::memcmp(data + entries[2].offset, &views[0], entries[2].stride) == 0);
        CHECK(std::memcmp(data + entries[3].offset, &buffers[1], entries[3].stride) == 0);
        CHECK(std::memcmp(data + entries[4].offset, &images[2], entries[4].stride) == 0);
    };
    check();
    images[2].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    check();
    CHECK(layout.Pack(buffers, images, {}, scratch) == nullptr);
    const DescriptorTemplateLayout buffers_only{{2, 0, 0}};
    CHECK(buffers_only.Pack(buffers, {}, {}, scratch) == buffers.data());
}

TEST_CASE("NVN pass state: bindless descriptor set elides identical same-layout binds",
          "[nvn][pass_state]") {
    PassBoundState state;
    const auto layout = Handle<VkPipelineLayout>(0x100);
    const auto other = Handle<VkPipelineLayout>(0x200);
    const auto set_a = Handle<VkDescriptorSet>(0x500);
    const auto set_b = Handle<VkDescriptorSet>(0x501);
    state.OnPipelineBind(layout, true);
    REQUIRE_FALSE(state.TakeBindlessSet(layout, set_a));
    REQUIRE(state.TakeBindlessSet(layout, set_a));

    SECTION("a changed bindless set records again") {
        REQUIRE_FALSE(state.TakeBindlessSet(layout, set_b));
        REQUIRE(state.TakeBindlessSet(layout, set_b));
    }
    SECTION("a different pipeline layout disturbs the bindless set") {
        state.OnPipelineBind(other, true);
        REQUIRE_FALSE(state.TakeBindlessSet(other, set_a));
        state.OnPipelineBind(layout, true);
        REQUIRE_FALSE(state.TakeBindlessSet(layout, set_a));
    }
    SECTION("ForgetBindlessSet and Reset clear bindless tracking") {
        state.ForgetBindlessSet();
        REQUIRE_FALSE(state.TakeBindlessSet(layout, set_a));
        REQUIRE(state.TakeBindlessSet(layout, set_a));
        state.Reset();
        state.OnPipelineBind(layout, true);
        REQUIRE_FALSE(state.TakeBindlessSet(layout, set_a));
    }
}

TEST_CASE("NVN pass state: a full flip target list replaces the entry used longest ago",
          "[nvn][pass_state]") {
    using List = Vulkan::Nvn::FlipTargetList<int>;
    List list;
    std::vector<std::shared_ptr<int>> images;
    for (size_t i = 0; i < List::CAPACITY; ++i) {
        images.push_back(std::make_shared<int>(static_cast<int>(i)));
        CHECK_FALSE(list.Note(images.back(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL));
    }
    REQUIRE(list.Size() == List::CAPACITY);
    CHECK_FALSE(list.Note(images[0], VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL));
    CHECK(list[0].sampled_layout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    list.Touch(1);
    const auto fresh = std::make_shared<int>(-1);
    CHECK(list.Note(fresh, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL));
    CHECK(list.Size() == List::CAPACITY);
    CHECK(list[2].target.lock() == fresh);
    CHECK(list[1].target.lock() == images[1]);
    CHECK(list[0].target.lock() == images[0]);
    const auto another = std::make_shared<int>(-2);
    CHECK(list.Note(another, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL));
    CHECK(list[3].target.lock() == another);
    list.Erase(0);
    CHECK(list.Size() == List::CAPACITY - 1);
    CHECK(list[0].target.lock() == images[List::CAPACITY - 1]);
}

TEST_CASE("NVN pass state: push constants survive layouts that keep the range",
          "[nvn][pass_state]") {
    PassBoundState state;
    const auto a = Handle<VkPipelineLayout>(0x100);
    const auto b = Handle<VkPipelineLayout>(0x200);
    state.OnPipelineBind(a, true);
    REQUIRE_FALSE(state.TakePushConstants(false));
    REQUIRE(state.TakePushConstants(false));
    REQUIRE_FALSE(state.TakePushConstants(true));
    REQUIRE(state.TakePushConstants(true));
    REQUIRE(state.TakePushConstants(false));
    state.OnPipelineBind(b, true);
    REQUIRE(state.TakePushConstants(true));
    state.OnPipelineBind(a, false);
    state.OnPipelineBind(b, true);
    REQUIRE_FALSE(state.TakePushConstants(false));
    state.Reset();
    state.OnPipelineBind(a, true);
    REQUIRE_FALSE(state.TakePushConstants(false));
}

TEST_CASE("NVN pass state: a feedback scratch serves only what it copied", "[nvn][pass_state]") {
    using Vulkan::Nvn::SubresourceSpan;
    const SubresourceSpan copied{0, 5, 0, 1};
    REQUIRE(copied.Covers({0, 5, 0, 1}));
    REQUIRE(copied.Covers({1, 2, 0, 1}));
    REQUIRE_FALSE(copied.Covers({0, 6, 0, 1}));
    REQUIRE_FALSE(copied.Covers({4, 2, 0, 1}));
    REQUIRE_FALSE(copied.Covers({0, 5, 0, 2}));
    const SubresourceSpan cube{1, 3, 2, 6};
    REQUIRE(cube.Covers({1, 3, 2, 6}));
    REQUIRE_FALSE(cube.Covers({0, 3, 2, 6}));
    REQUIRE_FALSE(cube.Covers({1, 3, 1, 6}));
    REQUIRE_FALSE(cube.Covers({1, 3, 2, 7}));
}

TEST_CASE("NVN pass state: cube faces share one 2D source until invalidation",
          "[nvn][pass_state]") {
    using namespace Vulkan::Nvn;
    FeedbackEpoch epoch;
    FeedbackSnapshot<int> snapshot;
    const auto source = std::make_shared<int>(1);
    const SubresourceSpan slice{0, 1, 0, 1};
    snapshot.Record(source, &epoch, epoch.value, slice);
    CHECK(snapshot.Serves(source, &epoch, epoch.value, slice));
    CHECK_FALSE(snapshot.Serves(source, &epoch, epoch.value, {0, 1, 0, 6}));
    epoch.OnBarrier();
    CHECK_FALSE(snapshot.Serves(source, &epoch, epoch.value, slice));
}

TEST_CASE("NVN pass state: a mip chain copies the freshly rendered mip, repeat draws do not",
          "[nvn][pass_state]") {
    using Vulkan::Nvn::FeedbackEpoch;
    using Vulkan::Nvn::FeedbackSnapshot;
    using Vulkan::Nvn::SubresourceSpan;
    const auto texture = std::make_shared<int>(0);
    const auto other_texture = std::make_shared<int>(1);
    const int context_a = 0;
    const int context_b = 0;
    const SubresourceSpan all_mips{0, 5, 0, 1};
    FeedbackEpoch epoch;
    FeedbackSnapshot<int> scratch;
    const auto draw = [&](const std::shared_ptr<int>& source, const void* context) {
        if (scratch.Serves(source, context, epoch.value, all_mips)) {
            return false;
        }
        scratch.Record(source, context, epoch.value, all_mips);
        return true;
    };

    epoch.OnTargetChange();
    epoch.OnPassEnd(false);
    REQUIRE(draw(texture, &context_a));
    epoch.OnPassEnd(true);
    REQUIRE_FALSE(draw(texture, &context_a));
    REQUIRE_FALSE(draw(texture, &context_a));
    REQUIRE_FALSE(draw(texture, &context_a));

    epoch.OnTargetChange();
    epoch.OnPassEnd(false);
    REQUIRE(draw(texture, &context_a));
    epoch.OnPassEnd(true);
    REQUIRE_FALSE(draw(texture, &context_a));

    epoch.OnBarrier();
    REQUIRE(draw(texture, &context_a));
    REQUIRE_FALSE(draw(texture, &context_a));

    epoch.OnPassEnd(false);
    REQUIRE(draw(texture, &context_a));

    REQUIRE(draw(other_texture, &context_a));
    REQUIRE(draw(texture, &context_a));
    REQUIRE(draw(texture, &context_b));
    REQUIRE_FALSE(scratch.Serves(texture, &context_b, epoch.value, {0, 6, 0, 1}));
    {
        const auto destroyed = std::make_shared<int>(2);
        scratch.Record(destroyed, &context_a, epoch.value, all_mips);
    }
    REQUIRE(scratch.from.expired());
    const auto replacement = std::make_shared<int>(0);
    REQUIRE_FALSE(scratch.Serves(replacement, &context_a, epoch.value, all_mips));
}

TEST_CASE("NVN pass state: vertex and index bindings", "[nvn][pass_state]") {
    PassBoundState state;
    const auto layout = Handle<VkPipelineLayout>(0x100);
    state.OnPipelineBind(layout, false);
    REQUIRE_FALSE(state.TakeStream(0, Handle<VkBuffer>(0x1), 0));
    REQUIRE_FALSE(state.TakeStream(2, Handle<VkBuffer>(0x2), 64));
    REQUIRE(state.TakeStream(0, Handle<VkBuffer>(0x1), 0));
    REQUIRE(state.TakeStream(2, Handle<VkBuffer>(0x2), 64));
    REQUIRE_FALSE(state.TakeStream(2, Handle<VkBuffer>(0x2), 128));
    REQUIRE_FALSE(state.TakeStream(0, Handle<VkBuffer>(0x3), 0));
    state.OnPipelineBind(Handle<VkPipelineLayout>(0x300), true);
    REQUIRE(state.TakeStream(0, Handle<VkBuffer>(0x3), 0));

    REQUIRE_FALSE(state.TakeIndexBuffer(Handle<VkBuffer>(0x5), 16, VK_INDEX_TYPE_UINT16));
    REQUIRE(state.TakeIndexBuffer(Handle<VkBuffer>(0x5), 16, VK_INDEX_TYPE_UINT16));
    REQUIRE_FALSE(state.TakeIndexBuffer(Handle<VkBuffer>(0x5), 16, VK_INDEX_TYPE_UINT32));
    REQUIRE_FALSE(state.TakeIndexBuffer(Handle<VkBuffer>(0x5), 32, VK_INDEX_TYPE_UINT32));
    state.ForgetIndexBuffer();
    REQUIRE_FALSE(state.TakeIndexBuffer(Handle<VkBuffer>(0x5), 32, VK_INDEX_TYPE_UINT32));

    state.Reset();
    REQUIRE_FALSE(state.TakeStream(0, Handle<VkBuffer>(0x3), 0));
    REQUIRE_FALSE(state.TakeIndexBuffer(Handle<VkBuffer>(0x5), 32, VK_INDEX_TYPE_UINT32));
}

namespace {

namespace VC = VideoCommon::Nvn;

struct Records {
    std::vector<u64> words;

    template <typename Payload>
    void Add(VC::Op op, const Payload& payload,
             std::initializer_list<VC::BufferRange> ranges = {}) {
        const size_t bytes =
            sizeof(VC::RecordHeader) + sizeof(Payload) + ranges.size() * sizeof(VC::BufferRange);
        const size_t size = (bytes + 7) / 8 * 8;
        const size_t at = words.size();
        words.resize(at + size / 8, 0);
        auto* base = reinterpret_cast<u8*>(&words[at]);
        const VC::RecordHeader header{static_cast<u16>(op), 0, static_cast<u32>(size)};
        std::memcpy(base, &header, sizeof(header));
        std::memcpy(base + sizeof(header), &payload, sizeof(Payload));
        size_t offset = sizeof(header) + sizeof(Payload);
        for (const VC::BufferRange& range : ranges) {
            std::memcpy(base + offset, &range, sizeof(range));
            offset += sizeof(range);
        }
    }
    void BindVertex(u32 first, std::initializer_list<VC::BufferRange> ranges) {
        Add(VC::Op::BindVertexBuffers,
            VC::BindVertexBuffersPayload{first, static_cast<u32>(ranges.size())}, ranges);
    }
    void Draws(u32 count) {
        for (u32 i = 0; i < count; ++i) {
            Add(VC::Op::DrawIndexed, VC::DrawIndexedPayload{});
        }
    }
    void DrawIndexed(u32 mode, u32 type, u32 count, u64 address, u64 indirect = 0) {
        VC::DrawIndexedPayload payload{};
        payload.mode = mode;
        payload.index_type = type;
        payload.count = count;
        payload.index_address = address;
        payload.indirect = indirect;
        Add(VC::Op::DrawIndexed, payload);
    }
    void End() {
        Add(VC::Op::End, u64{0});
    }
};

bool KeepsPass(VC::Op op) {
    return op != VC::Op::Dispatch;
}

constexpr Vulkan::Nvn::VertexStageLimits LIMITS{
    .min_draws = 2, .max_range_bytes = 0x1000, .max_total_bytes = 0x3000};

constexpr Vulkan::Nvn::IndexStageFilter NO_INDICES{};

}

TEST_CASE("NVN vertex staging: the pass's ranges up to the first op that ends it",
          "[nvn][pass_state]") {
    Records list;
    list.BindVertex(0, {{0x10000, 0x400}, {0x20000, 0x200}});
    list.Draws(2);
    list.BindVertex(1, {{0x30000, 0x100}});
    list.Draws(1);
    list.Add(VC::Op::Dispatch, VC::DispatchPayload{1, 1, 1});
    list.BindVertex(0, {{0x40000, 0x100}});
    list.Draws(5);
    list.End();

    const std::array<VC::BufferRange, 2> bound{{{0x50000, 0x80}, {0, 0}}};
    Vulkan::Nvn::VertexStageScan scan;
    Vulkan::Nvn::ScanPassVertexRanges(list.words, bound, LIMITS, NO_INDICES, KeepsPass, scan);
    REQUIRE(scan.draws == 3);
    REQUIRE(scan.ranges.size() == 4);
    CHECK(scan.ranges[0].address == 0x50000);
    CHECK(scan.ranges[1].address == 0x10000);
    CHECK(scan.ranges[2].address == 0x20000);
    CHECK(scan.ranges[3].address == 0x30000);
    CHECK(scan.bytes == 0x80 + 0x400 + 0x200 + 0x100);
}

TEST_CASE("NVN vertex staging: one copy per address, the largest size, within the limits",
          "[nvn][pass_state]") {
    Records list;
    list.BindVertex(0, {{0x10000, 0x100}});
    list.Draws(1);
    list.BindVertex(0, {{0x10000, 0x300}});
    list.Draws(1);
    list.BindVertex(0, {{0x10000, 0x200}});
    list.BindVertex(1, {{0x20000, 0x2000}});
    list.BindVertex(2, {{0x30000, 0}});
    list.BindVertex(3, {{0x40000, 0x1000}, {0x50000, 0x1000}, {0x60000, 0x1000}});
    list.Draws(1);
    list.End();

    Vulkan::Nvn::VertexStageScan scan;
    Vulkan::Nvn::ScanPassVertexRanges(list.words, {}, LIMITS, NO_INDICES, KeepsPass, scan);
    REQUIRE(scan.draws == 3);
    REQUIRE(scan.ranges.size() == 3);
    CHECK(scan.ranges[0].address == 0x10000);
    CHECK(scan.ranges[0].size == 0x300);
    CHECK(scan.ranges[1].address == 0x40000);
    CHECK(scan.ranges[2].address == 0x50000);
    CHECK(scan.bytes == 0x2300);
    CHECK(scan.capped);

    Records next;
    next.Draws(4);
    next.End();
    Vulkan::Nvn::ScanPassVertexRanges(next.words, {}, LIMITS, NO_INDICES, KeepsPass, scan);
    CHECK(scan.draws == 4);
    CHECK(scan.ranges.empty());
    CHECK(scan.bytes == 0);
    CHECK_FALSE(scan.capped);
}

TEST_CASE("NVN vertex staging: a malformed or missing list stops the scan", "[nvn][pass_state]") {
    Records list;
    list.BindVertex(0, {{0x10000, 0x100}});
    list.Draws(2);
    list.words.push_back(static_cast<u64>(VC::Op::Draw));
    list.BindVertex(0, {{0x20000, 0x100}});
    list.Draws(2);

    Vulkan::Nvn::VertexStageScan scan;
    Vulkan::Nvn::ScanPassVertexRanges(list.words, {}, LIMITS, NO_INDICES, KeepsPass, scan);
    CHECK(scan.draws == 2);
    REQUIRE(scan.ranges.size() == 1);
    CHECK(scan.ranges[0].address == 0x10000);

    Vulkan::Nvn::ScanPassVertexRanges({}, {}, LIMITS, NO_INDICES, KeepsPass, scan);
    CHECK(scan.draws == 0);
    CHECK(scan.ranges.empty());
}

TEST_CASE("NVN vertex staging: index ranges of the draws that bind their guest indices",
          "[nvn][pass_state]") {
    Records list;
    list.BindVertex(0, {{0x10000, 0x400}});
    list.DrawIndexed(4, 1, 0x30, 0x80000);
    list.DrawIndexed(4, 2, 0x10, 0x80000);
    list.DrawIndexed(4, 2, 0x40, 0x90000);
    list.DrawIndexed(4, 0, 0x20, 0xA0000);
    list.DrawIndexed(7, 1, 0x40, 0xB0000);
    list.DrawIndexed(2, 1, 0x40, 0xB1000);
    list.DrawIndexed(8, 1, 0x40, 0xB2000);
    list.DrawIndexed(4, 1, 0x40, 0xC0000, 0xD0000);
    list.DrawIndexed(4, 3, 0x40, 0xC1000);
    list.DrawIndexed(4, 1, 0x1000, 0xE0000);
    list.End();

    Vulkan::Nvn::VertexStageScan scan;
    Vulkan::Nvn::ScanPassVertexRanges(list.words, {}, LIMITS, NO_INDICES, KeepsPass, scan);
    CHECK(scan.draws == 10);
    REQUIRE(scan.ranges.size() == 1);

    Vulkan::Nvn::ScanPassVertexRanges(list.words, {}, LIMITS, {.enabled = true}, KeepsPass, scan);
    CHECK(scan.draws == 10);
    REQUIRE(scan.ranges.size() == 3);
    CHECK(scan.ranges[1].address == 0x80000);
    CHECK(scan.ranges[1].size == 0x60);
    CHECK(scan.ranges[2].address == 0x90000);
    CHECK(scan.ranges[2].size == 0x100);
    CHECK(scan.bytes == 0x400 + 0x60 + 0x100);

    Vulkan::Nvn::ScanPassVertexRanges(list.words, {}, LIMITS,
                                      {.enabled = true, .uint8_indices = true}, KeepsPass, scan);
    REQUIRE(scan.ranges.size() == 4);
    CHECK(scan.ranges[3].address == 0xA0000);
    CHECK(scan.ranges[3].size == 0x20);
}

TEST_CASE("NVN vertex staging: neighbouring ranges of a pool share one copy region",
          "[nvn][pass_state]") {
    using Vulkan::Nvn::VertexStageSource;
    constexpr Vulkan::Nvn::VertexStageLimits limits{.min_draws = 2,
                                                    .max_range_bytes = 0x1000,
                                                    .max_total_bytes = 0x100000,
                                                    .max_gap_bytes = 0x200,
                                                    .max_span_bytes = 0xD00};
    std::vector<VertexStageSource> sources{
        {.pool = 2, .offset = 0x1000, .size = 0x100, .address = 0xB1000},
        {.pool = 1, .offset = 0x1200, .size = 0x100, .address = 0xA1200},
        {.pool = 1, .offset = 0x1000, .size = 0x100, .address = 0xA1000},
        {.pool = 1, .offset = 0x1240, .size = 0x40, .address = 0xA1240},
        {.pool = 1, .offset = 0x1600, .size = 0x100, .address = 0xA1600},
        {.pool = 1, .offset = 0x1700, .size = 0xC00, .address = 0xA1700},
        {.pool = 1, .offset = 0x2300, .size = 0x100, .address = 0xA2300},
    };
    std::vector<Vulkan::Nvn::VertexStageSpan> spans;
    const u64 covered = Vulkan::Nvn::CoalesceVertexStageSources(sources, limits, spans);
    REQUIRE(spans.size() == 4);
    CHECK((spans[0].pool == 1 && spans[0].begin == 0x1000 && spans[0].end == 0x1300));
    CHECK((spans[1].pool == 1 && spans[1].begin == 0x1600 && spans[1].end == 0x2300));
    CHECK((spans[2].pool == 1 && spans[2].begin == 0x2300 && spans[2].end == 0x2400));
    CHECK((spans[3].pool == 2 && spans[3].begin == 0x1000 && spans[3].end == 0x1100));
    CHECK(covered == 0x300 + 0xD00 + 0x100 + 0x100);
    for (size_t i = 0; i < sources.size(); ++i) {
        const VertexStageSource& source = sources[i];
        const Vulkan::Nvn::VertexStageSpan& span = spans[source.span];
        CHECK(span.pool == source.pool);
        CHECK(source.offset >= span.begin);
        CHECK(source.offset + source.size <= span.end);
        if (i > 0) {
            CHECK(std::tie(sources[i - 1].pool, sources[i - 1].offset) <=
                  std::tie(source.pool, source.offset));
        }
    }
    CHECK(sources[0].address == 0xA1000);
    CHECK(sources[0].span == 0);
    CHECK(sources[2].address == 0xA1240);
    CHECK(sources[2].span == 0);
    CHECK(sources[6].address == 0xB1000);
    CHECK(sources[6].span == 3);
}

TEST_CASE("NVN vertex staging: merged gaps never exceed the bytes the draws read",
          "[nvn][pass_state]") {
    using Vulkan::Nvn::VertexStageSource;
    constexpr Vulkan::Nvn::VertexStageLimits limits{.min_draws = 2,
                                                    .max_range_bytes = 0x1000,
                                                    .max_total_bytes = 0x100000,
                                                    .max_gap_bytes = 0x1000,
                                                    .max_span_bytes = 0x100000};
    std::vector<VertexStageSource> sources{
        {.pool = 7, .offset = 0x0000, .size = 0x100, .address = 0x10000},
        {.pool = 7, .offset = 0x0180, .size = 0x100, .address = 0x10180},
        {.pool = 7, .offset = 0x0300, .size = 0x100, .address = 0x10300},
        {.pool = 7, .offset = 0x0800, .size = 0x100, .address = 0x10800},
    };
    std::vector<Vulkan::Nvn::VertexStageSpan> spans;
    const u64 covered = Vulkan::Nvn::CoalesceVertexStageSources(sources, limits, spans);
    REQUIRE(spans.size() == 2);
    CHECK((spans[0].begin == 0x0000 && spans[0].end == 0x0400));
    CHECK((spans[1].begin == 0x0800 && spans[1].end == 0x0900));
    CHECK(covered == 0x500);

    std::vector<VertexStageSource> none;
    CHECK(Vulkan::Nvn::CoalesceVertexStageSources(none, limits, spans) == 0);
    CHECK(spans.empty());
}

TEST_CASE("NVN vertex staging: copies outlive only pass ends that cannot write pool memory",
          "[nvn][pass_state]") {
    using Vulkan::Nvn::BreakCause;
    using Vulkan::Nvn::StagedVertexSurvives;
    for (const BreakCause cause :
         {BreakCause::SetRenderTargets, BreakCause::FeedbackCopy, BreakCause::LayoutChange,
          BreakCause::MaskedClear, BreakCause::ContentsUpload}) {
        CHECK(StagedVertexSurvives(cause, false, false));
        CHECK_FALSE(StagedVertexSurvives(cause, true, false));
        CHECK_FALSE(StagedVertexSurvives(cause, false, true));
    }
    for (const BreakCause cause :
         {BreakCause::Barrier, BreakCause::Dispatch, BreakCause::ReportCounter,
          BreakCause::ReportValue, BreakCause::ResetCounter, BreakCause::RenderCondition,
          BreakCause::OtherOp, BreakCause::MirrorUpload, BreakCause::IndirectUpload,
          BreakCause::PassBufferWrites, BreakCause::ShadowAlias, BreakCause::ReportRead,
          BreakCause::MeshIndirectConvert, BreakCause::SegmentEnd, BreakCause::Other}) {
        CHECK_FALSE(StagedVertexSurvives(cause, false, false));
    }
}

TEST_CASE("NVN vertex staging: a mesh indirect conversion break keeps the copies only for the span "
          "window",
          "[nvn][pass_state]") {
    using Vulkan::Nvn::BreakCause;
    using Vulkan::Nvn::StagedVertexSurvives;
    CHECK_FALSE(StagedVertexSurvives(BreakCause::MeshIndirectConvert, false, false));
    CHECK_FALSE(StagedVertexSurvives(BreakCause::MeshIndirectConvert, false, false, false));
    CHECK(StagedVertexSurvives(BreakCause::MeshIndirectConvert, false, false, true));
    CHECK_FALSE(StagedVertexSurvives(BreakCause::MeshIndirectConvert, true, false, true));
    CHECK_FALSE(StagedVertexSurvives(BreakCause::MeshIndirectConvert, false, true, true));
    CHECK_FALSE(StagedVertexSurvives(BreakCause::Dispatch, false, false, true));
    CHECK_FALSE(StagedVertexSurvives(BreakCause::OtherOp, false, false, true));
    CHECK(StagedVertexSurvives(BreakCause::SetRenderTargets, false, false, true));
}

TEST_CASE("NVN vertex staging span: the window goes on past render target changes",
          "[nvn][pass_state]") {
    Records list;
    list.BindVertex(0, {{0x10000, 0x100}});
    list.Draws(2);
    list.Add(VC::Op::SetRenderTargets, u64{0});
    list.BindVertex(0, {{0x20000, 0x100}});
    list.Draws(2);
    list.Add(VC::Op::SetRenderTargets, u64{0});
    list.BindVertex(0, {{0x30000, 0x100}});
    list.Draws(1);
    list.Add(VC::Op::Dispatch, VC::DispatchPayload{1, 1, 1});
    list.BindVertex(0, {{0x40000, 0x100}});
    list.Draws(9);
    list.End();
    const auto keeps = [](VC::Op op) { return op != VC::Op::Dispatch; };

    Vulkan::Nvn::VertexStageScan single;
    Vulkan::Nvn::ScanPassVertexRanges(
        list.words, {}, LIMITS, NO_INDICES,
        [&](VC::Op op) { return op != VC::Op::SetRenderTargets && keeps(op); }, single);
    CHECK(single.draws == 2);
    REQUIRE(single.ranges.size() == 1);
    CHECK(single.end > list.words.data());
    CHECK(single.end < list.words.data() + list.words.size());

    Vulkan::Nvn::VertexStageScan span;
    Vulkan::Nvn::ScanPassVertexRanges(list.words, {}, LIMITS, NO_INDICES,
                                      Vulkan::Nvn::SpanWindow{keeps}, span);
    CHECK(span.draws == 5);
    REQUIRE(span.ranges.size() == 3);
    CHECK(span.ranges[0].address == 0x10000);
    CHECK(span.ranges[1].address == 0x20000);
    CHECK(span.ranges[2].address == 0x30000);
    CHECK(span.end > single.end);
    const auto* stop = reinterpret_cast<const VC::RecordHeader*>(span.end);
    CHECK(VC::RecordOp(stop) == VC::Op::Dispatch);
}

TEST_CASE(
    "NVN vertex staging span: after a target change a barrier, condition or call ends the window",
    "[nvn][pass_state]") {
    const auto keeps = [](VC::Op) { return true; };
    for (const VC::Op stopper : {VC::Op::Barrier, VC::Op::SetRenderCondition, VC::Op::CallList}) {
        Records list;
        list.BindVertex(0, {{0x10000, 0x100}});
        list.Draws(1);
        list.Add(VC::Op::SetRenderTargets, u64{0});
        list.BindVertex(0, {{0x20000, 0x100}});
        list.Draws(1);
        list.Add(stopper, u64{0});
        list.BindVertex(0, {{0x30000, 0x100}});
        list.Draws(1);
        list.End();
        Vulkan::Nvn::VertexStageScan span;
        Vulkan::Nvn::ScanPassVertexRanges(list.words, {}, LIMITS, NO_INDICES,
                                          Vulkan::Nvn::SpanWindow{keeps}, span);
        CHECK(span.draws == 2);
        CHECK(span.ranges.size() == 2);
        CHECK(VC::RecordOp(reinterpret_cast<const VC::RecordHeader*>(span.end)) == stopper);
    }
    Records list;
    list.BindVertex(0, {{0x10000, 0x100}});
    list.Draws(1);
    list.Add(VC::Op::Barrier, u64{0});
    list.Draws(1);
    list.End();
    Vulkan::Nvn::VertexStageScan span;
    Vulkan::Nvn::ScanPassVertexRanges(list.words, {}, LIMITS, NO_INDICES,
                                      Vulkan::Nvn::SpanWindow{keeps}, span);
    CHECK(span.draws == 2);
    CHECK(VC::RecordOp(reinterpret_cast<const VC::RecordHeader*>(span.end)) == VC::Op::End);
    CHECK(span.end == list.words.data() + list.words.size() - 2);
}

TEST_CASE("NVN vertex staging: shader copy tasks cover whole 16-byte units, 64 KiB each",
          "[nvn][pass_state]") {
    using Vulkan::Nvn::VertexStageTask;
    std::vector<VertexStageTask> tasks;
    Vulkan::Nvn::AppendVertexStageTasks(0x1003, 0x2003, 0x20, tasks);
    REQUIRE(tasks.size() == 1);
    CHECK(tasks[0].source == 0x100);
    CHECK(tasks[0].destination == 0x200);
    CHECK(tasks[0].count == 3);

    constexpr u64 units = 2 * Vulkan::Nvn::VERTEX_STAGE_TASK_UNITS + 1;
    Vulkan::Nvn::AppendVertexStageTasks(0x10, 0x4010, units * 16, tasks);
    REQUIRE(tasks.size() == 4);
    CHECK(tasks[1].source == 1);
    CHECK(tasks[1].destination == 0x401);
    CHECK(tasks[1].count == Vulkan::Nvn::VERTEX_STAGE_TASK_UNITS);
    CHECK(tasks[2].source == 1 + Vulkan::Nvn::VERTEX_STAGE_TASK_UNITS);
    CHECK(tasks[2].destination == 0x401 + Vulkan::Nvn::VERTEX_STAGE_TASK_UNITS);
    CHECK(tasks[3].source == 1 + 2 * Vulkan::Nvn::VERTEX_STAGE_TASK_UNITS);
    CHECK(tasks[3].count == 1);

    tasks.clear();
    Vulkan::Nvn::AppendVertexStageTasks(0x40, 0x140, 0x11, tasks);
    REQUIRE(tasks.size() == 1);
    CHECK(tasks[0].source == 4);
    CHECK(tasks[0].destination == 0x14);
    CHECK(tasks[0].count == 2);
}

TEST_CASE("NVN pass state: state ops keep the pass, the provoking vertex too",
          "[nvn][pass_state]") {
    using Vulkan::Nvn::DrawContext;
    namespace VC = VideoCommon::Nvn;
    CHECK(DrawContext::OpKeepsPass(VC::Op::SetSampleMask));
    CHECK(DrawContext::OpKeepsPass(VC::Op::DrawMeshTasks));
    CHECK(DrawContext::OpKeepsPass(VC::Op::SetPatchSize));
    CHECK(DrawContext::OpKeepsPass(VC::Op::SetProvokingVertex));
    CHECK_FALSE(DrawContext::OpKeepsPass(VC::Op::Dispatch));
    CHECK_FALSE(DrawContext::OpKeepsPass(VC::Op::EvaluateDlss));
}

TEST_CASE("NVN draw plan: collisions preserve separate images and merge repeated uses",
          "[nvn][pass_state]") {
    Vulkan::Nvn::DrawPlan plan;
    std::array<std::shared_ptr<Vulkan::Nvn::Storage>, 96> images;
    for (u32 i = 0; i < images.size(); ++i) {
        images[i] = std::make_shared<Vulkan::Nvn::Storage>();
        CHECK(plan.UseImage(images[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true) == i);
    }
    for (u32 i = 0; i < images.size(); ++i) {
        CHECK(plan.UseImage(images[i], VK_IMAGE_LAYOUT_GENERAL, false, true) == i);
        CHECK(plan.images[i].storage == images[i].get());
        CHECK(plan.images[i].layout == VK_IMAGE_LAYOUT_GENERAL);
        CHECK(plan.images[i].write);
        CHECK_FALSE(plan.images[i].sample_only);
    }
    CHECK(plan.images.size() == images.size());
    plan.Clear();
    CHECK(plan.UseImage(images.back(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true) == 0);
    REQUIRE(plan.images.size() == 1);
    CHECK(plan.images.front().sample_only);
}

TEST_CASE("NVN draw plan tracks mirror uploads and image hazards per draw", "[nvn][pass_state]") {
    using Vulkan::Nvn::DrawPlan;
    using Vulkan::Nvn::Pool;
    using Vulkan::Nvn::Storage;

    Pool pool;
    DrawPlan plan;
    pool.backing = Pool::Backing::Imported;
    plan.UseRange(&pool, 0, 128, false);
    CHECK_FALSE(plan.mirror_ranges);
    plan.Clear();
    pool.backing = Pool::Backing::Mirror;
    plan.UseRange(&pool, 0, 128, false, DrawPlan::RangeUse::NO_INFO, false, false, true);
    CHECK_FALSE(plan.mirror_ranges);
    plan.UseRange(&pool, 128, 128, false);
    CHECK(plan.mirror_ranges);

    const auto image = std::make_shared<Storage>();
    plan.UseImage(image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true);
    CHECK_FALSE(plan.tracked_images);
    plan.UseImage(image, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, true);
    CHECK(plan.tracked_images);
    plan.Clear();
    CHECK_FALSE(plan.mirror_ranges);
    CHECK_FALSE(plan.tracked_images);
    plan.UseImage(image, VK_IMAGE_LAYOUT_GENERAL, true);
    CHECK(plan.tracked_images);
    plan.Clear();
    plan.UseImage(image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, false, false, false, true);
    CHECK(plan.tracked_images);
}

TEST_CASE("NVN draw plan: borrow only images pinned by this submission", "[nvn][pass_state]") {
    using Vulkan::Nvn::DrawPlan;
    using Vulkan::Nvn::Storage;

    DrawPlan plan;
    const auto pinned = std::make_shared<Storage>();
    Vulkan::Nvn::InFlight flight;
    flight.seq = 9;
    flight.RetainStorage(pinned);
    plan.flight = &flight;
    plan.UseImage(pinned, VK_IMAGE_LAYOUT_GENERAL);
    CHECK(pinned.use_count() == 2);
    CHECK(flight.touched.size() == 1);
    auto fresh = std::make_shared<Storage>();
    fresh->touched_seq = 8;
    const std::weak_ptr<Storage> previous{fresh};
    plan.UseImage(fresh, VK_IMAGE_LAYOUT_GENERAL);
    plan.UseImage(fresh, VK_IMAGE_LAYOUT_GENERAL);
    CHECK(fresh.use_count() == 2);
    fresh.reset();
    CHECK_FALSE(previous.expired());
    plan.Clear();
    CHECK_FALSE(previous.expired());
    CHECK(flight.touched.size() == 2);
    flight.touched.clear();
    CHECK(previous.expired());
}

TEST_CASE("NVN draw plan: image uses merge their layouts, sample-only only when every use samples",
          "[nvn][pass_state]") {
    using Vulkan::Nvn::DrawPlan;
    using Vulkan::Nvn::Storage;
    DrawPlan plan;
    const auto sampled = std::make_shared<Storage>();
    const auto written = std::make_shared<Storage>();

    const u32 first = plan.UseImage(sampled, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true);
    CHECK(plan.UseImage(sampled, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true) == first);
    const u32 second = plan.UseImage(written, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true);
    CHECK(plan.UseImage(written, VK_IMAGE_LAYOUT_GENERAL) == second);
    REQUIRE(plan.images.size() == 2);
    CHECK(plan.images[0].storage == sampled.get());
    CHECK(plan.images[0].layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    CHECK(plan.images[0].sample_only);
    CHECK(plan.images[1].storage == written.get());
    CHECK(plan.images[1].layout == VK_IMAGE_LAYOUT_GENERAL);
    CHECK_FALSE(plan.images[1].sample_only);

    plan.images.reserve(plan.images.capacity() + 1);
    REQUIRE(first == 0);
    REQUIRE(second == 1);
    CHECK(plan.images[first].layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    CHECK(plan.images[second].layout == VK_IMAGE_LAYOUT_GENERAL);

    plan.Clear();
    plan.UseImage(written, VK_IMAGE_LAYOUT_GENERAL);
    plan.UseImage(written, VK_IMAGE_LAYOUT_GENERAL, true);
    REQUIRE(plan.images.size() == 1);
    CHECK(plan.images[0].layout == VK_IMAGE_LAYOUT_GENERAL);
    CHECK_FALSE(plan.images[0].sample_only);
}

TEST_CASE("NVN barrier: only ORDER_PRIMITIVES and ORDER_INDIRECT_DATA wait for all earlier work",
          "[nvn][pass_state]") {
    using Vulkan::Nvn::NvnBarrierOrders;
    using Vulkan::Nvn::NvnBarrierOrdersAllWork;
    for (const u32 bits : {0x1u, 0x8u, 0x9u, 0x11u, 0x13u, 0x21u, 0x28u, 0x97u, 0x400u}) {
        INFO("bits " << bits);
        CHECK(NvnBarrierOrdersAllWork(bits));
        CHECK(NvnBarrierOrders(bits));
    }
    for (const u32 bits : {0x2u, 0x4u, 0x12u, 0x92u}) {
        INFO("bits " << bits);
        CHECK_FALSE(NvnBarrierOrdersAllWork(bits));
        CHECK(NvnBarrierOrders(bits));
    }
    for (const u32 bits : {0x0u, 0x10u, 0x20u, 0x40u, 0x80u, 0xF0u}) {
        INFO("bits " << bits);
        CHECK_FALSE(NvnBarrierOrdersAllWork(bits));
        CHECK_FALSE(NvnBarrierOrders(bits));
    }
}

TEST_CASE("NVN pass reads: a sampled image is tracked when a write keeps its layout",
          "[nvn][barrier]") {
    Vulkan::Nvn::DrawPlan::ImageUse use;
    use.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    CHECK_FALSE(use.ReadNeedsTracking());
    use.layout = VK_IMAGE_LAYOUT_GENERAL;
    CHECK(use.ReadNeedsTracking());
    use.is_storage_image = true;
    CHECK(use.ReadNeedsTracking());
}
