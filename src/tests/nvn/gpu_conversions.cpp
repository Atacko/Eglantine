// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "common/common_types.h"
#include "tests/nvn/vulkan_fixture.h"
#include "video_core/renderer_vulkan/nvn/nvn_alias_gpu.h"
#include "video_core/renderer_vulkan/nvn/nvn_mesh_indirect.h"
#include "video_core/renderer_vulkan/nvn/nvn_quad_indirect.h"
#include "video_core/renderer_vulkan/nvn/nvn_vertex_stage.h"
#include "video_core/renderer_vulkan/nvn/nvn_vertex_stage_gpu.h"
#include "video_core/textures/decoders.h"
#include "video_core/vulkan_common/vulkan_device.h"
#include "video_core/vulkan_common/vulkan_memory_allocator.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"
#include "video_core/vulkan_common/vma.h"

namespace {

using NvnTest::HeadlessVulkan;
using NvnTest::MakeHeadlessVulkan;

namespace VN = Vulkan::Nvn;

class GpuRig {
public:
    explicit GpuRig(HeadlessVulkan& vulkan_)
        : vulkan{vulkan_}, device{*vulkan_.device}, vma{device.CreateThreadSafeAllocator()},
          allocator{std::make_unique<Vulkan::MemoryAllocator>(device, vma)} {
        pool = device.GetLogical().CreateCommandPool({
            .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
            .pNext = nullptr,
            .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
            .queueFamilyIndex = device.GetGraphicsFamily(),
        });
    }

    ~GpuRig() {
        void(device.GetLogical().WaitIdle());
        pool.reset();
        allocator.reset();
        vmaDestroyAllocator(vma);
    }

    GpuRig(const GpuRig&) = delete;
    GpuRig& operator=(const GpuRig&) = delete;

    [[nodiscard]] const Vulkan::Device& Device() const {
        return device;
    }

    [[nodiscard]] u64 Alignment() const {
        return (std::max<u64>)(device.GetStorageBufferAlignment(), 4);
    }

    [[nodiscard]] Vulkan::vk::Buffer Buffer(u64 size, VkBufferUsageFlags usage,
                                            Vulkan::MemoryUsage memory) const {
        return allocator->CreateBuffer(
            VkBufferCreateInfo{
                .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                .pNext = nullptr,
                .flags = 0,
                .size = size,
                .usage = usage,
                .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
                .queueFamilyIndexCount = 0,
                .pQueueFamilyIndices = nullptr,
            },
            memory);
    }

    [[nodiscard]] Vulkan::vk::Buffer Storage(u64 size, Vulkan::MemoryUsage memory) const {
        return Buffer(size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, memory);
    }

    void Run(const std::function<void(Vulkan::vk::CommandBuffer)>& record) const {
        Vulkan::vk::CommandBuffers buffers = pool.Allocate(1);
        const VkCommandBuffer raw = buffers[0];
        const Vulkan::vk::CommandBuffer cmd{raw, device.GetDispatchLoader()};
        cmd.Begin({
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
            .pNext = nullptr,
            .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
            .pInheritanceInfo = nullptr,
        });
        const VkMemoryBarrier host_to_device{
            .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
            .pNext = nullptr,
            .srcAccessMask = VK_ACCESS_HOST_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
        };
        cmd.PipelineBarrier(VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0,
                            host_to_device);
        record(cmd);
        const VkMemoryBarrier to_host{
            .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
            .pNext = nullptr,
            .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_HOST_READ_BIT,
        };
        cmd.PipelineBarrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0,
                            to_host);
        cmd.End();
        Vulkan::vk::Fence fence = device.GetLogical().CreateFence({
            .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
        });
        const VkSubmitInfo submit{
            .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
            .pNext = nullptr,
            .waitSemaphoreCount = 0,
            .pWaitSemaphores = nullptr,
            .pWaitDstStageMask = nullptr,
            .commandBufferCount = 1,
            .pCommandBuffers = &raw,
            .signalSemaphoreCount = 0,
            .pSignalSemaphores = nullptr,
        };
        {
            std::scoped_lock lock{vulkan.submit_mutex};
            Vulkan::vk::Check(device.GetGraphicsQueue().Submit(submit, *fence));
        }
        Vulkan::vk::Check(fence.Wait());
    }

private:
    HeadlessVulkan& vulkan;
    const Vulkan::Device& device;
    VmaAllocator vma{};
    std::unique_ptr<Vulkan::MemoryAllocator> allocator;
    Vulkan::vk::CommandPool pool;
};

void WriteBuffer(Vulkan::vk::Buffer& buffer, u64 offset, std::span<const u8> data) {
    const std::span<u8> mapped = buffer.Mapped();
    REQUIRE(offset + data.size() <= mapped.size());
    if (!data.empty()) {
        std::memcpy(mapped.data() + offset, data.data(), data.size());
    }
    buffer.Flush();
}

void FillBuffer(Vulkan::vk::Buffer& buffer, u8 value) {
    const std::span<u8> mapped = buffer.Mapped();
    std::memset(mapped.data(), value, mapped.size());
    buffer.Flush();
}

std::vector<u8> ReadBuffer(Vulkan::vk::Buffer& buffer, u64 offset, u64 size) {
    buffer.Invalidate();
    const std::span<const u8> mapped = buffer.Mapped();
    REQUIRE(offset + size <= mapped.size());
    std::vector<u8> out(static_cast<size_t>(size));
    if (size != 0) {
        std::memcpy(out.data(), mapped.data() + offset, static_cast<size_t>(size));
    }
    return out;
}

bool AllBytes(std::span<const u8> bytes, u8 value) {
    return std::ranges::all_of(bytes, [value](u8 byte) { return byte == value; });
}

void CheckBytes(std::span<const u8> got, std::span<const u8> want, std::string_view label) {
    size_t wrong = 0;
    size_t first = 0;
    for (size_t i = 0; i < got.size() && i < want.size(); ++i) {
        if (got[i] != want[i]) {
            if (wrong == 0) {
                first = i;
            }
            ++wrong;
        }
    }
    wrong += got.size() > want.size() ? got.size() - want.size() : want.size() - got.size();
    if (wrong != 0) {
        WARN(std::string{label} << ": " << wrong << " bytes differ; first at " << first << " got "
                                << int(got.empty() ? 0 : got[first]) << " want "
                                << int(want.empty() ? 0 : want[first]));
    }
    CHECK(wrong == 0);
}

template <typename T>
std::span<const u8> BytesOf(const std::vector<T>& values) {
    return {reinterpret_cast<const u8*>(values.data()), values.size() * sizeof(T)};
}

std::vector<u8> AsBytes(const std::vector<u32>& words) {
    return {reinterpret_cast<const u8*>(words.data()),
            reinterpret_cast<const u8*>(words.data() + words.size())};
}

u64 AlignUp(u64 value, u64 alignment) {
    return (value + alignment - 1) / alignment * alignment;
}

struct MeshCase {
    std::string_view name;
    u32 dimensions;
    u32 stride;
    u32 draws;
    u32 max_groups;
    u64 source_offset;
    u64 destination_offset;
    u64 parameters_offset;
    std::vector<u32> commands;
};

void CheckMeshCase(VN::MeshIndirectGpu& gpu, GpuRig& rig, const MeshCase& test) {
    INFO(std::string{test.name});
    const u64 alignment = rig.Alignment();
    REQUIRE(test.source_offset % 4 == 0);
    REQUIRE(test.stride % 4 == 0);
    REQUIRE(test.destination_offset % alignment == 0);
    REQUIRE(test.parameters_offset % alignment == 0);
    REQUIRE(test.draws > 0);
    const u32 command_words = test.dimensions == 3 ? 3 : 2;
    REQUIRE(test.commands.size() == size_t{test.draws} * command_words);
    const u32 stride_words = test.stride / 4;
    const u64 source_words_needed =
        test.source_offset / 4 + u64{test.draws - 1} * stride_words + command_words + 64;
    std::vector<u32> source_words(static_cast<size_t>(source_words_needed), 0xDEADBEEF);
    for (u32 draw = 0; draw < test.draws; ++draw) {
        for (u32 word = 0; word < command_words; ++word) {
            source_words[test.source_offset / 4 + u64{draw} * stride_words + word] =
                test.commands[size_t{draw} * command_words + word];
        }
    }
    const u64 source_size = u64{source_words.size()} * sizeof(u32);
    const u64 destination_size = test.destination_offset + u64{test.draws} * 12 + 64;
    const u64 parameters_size = test.parameters_offset + u64{test.draws} * 16 + 64;
    Vulkan::vk::Buffer source = rig.Storage(source_size, Vulkan::MemoryUsage::Upload);
    Vulkan::vk::Buffer destination = rig.Storage(destination_size, Vulkan::MemoryUsage::Download);
    Vulkan::vk::Buffer parameters = rig.Storage(parameters_size, Vulkan::MemoryUsage::Download);
    FillBuffer(destination, 0xA5);
    FillBuffer(parameters, 0x5A);
    WriteBuffer(source, 0, AsBytes(source_words));

    rig.Run([&](Vulkan::vk::CommandBuffer cmd) {
        gpu.Convert(cmd, *source, test.source_offset, test.stride, test.draws, test.dimensions,
                    test.max_groups, *destination, test.destination_offset, *parameters,
                    test.parameters_offset);
    });

    std::vector<u32> expected_destination(size_t{test.draws} * 3);
    std::vector<u32> expected_parameters(size_t{test.draws} * 4);
    for (u32 draw = 0; draw < test.draws; ++draw) {
        const u32* const command =
            source_words.data() + test.source_offset / 4 + u64{draw} * stride_words;
        u32 active = 0;
        u32* const params = expected_parameters.data() + size_t{draw} * 4;
        if (test.dimensions == 3) {
            const u32 x = command[0];
            const u32 y = command[1];
            const u32 z = command[2];
            params[0] = 0;
            params[1] = x;
            params[2] = y;
            params[3] = z;
            u64 count = 0;
            if (y != 0 && z != 0 && u64{x} <= (u64{test.max_groups} / y) / z) {
                count = u64{x} * y * z;
            }
            active = count <= test.max_groups ? static_cast<u32>(count) : 0;
        } else {
            const u32 count = command[0];
            const u32 first = command[1];
            params[0] = first;
            params[1] = count;
            params[2] = 1;
            params[3] = 1;
            active = count <= test.max_groups ? count : 0;
        }
        u32* const out = expected_destination.data() + size_t{draw} * 3;
        out[0] = active;
        out[1] = active > 0 ? 1 : 0;
        out[2] = active > 0 ? 1 : 0;
    }

    const std::vector<u8> got_destination =
        ReadBuffer(destination, test.destination_offset, u64{test.draws} * 12);
    const std::vector<u8> want_destination = AsBytes(expected_destination);
    CheckBytes(got_destination, want_destination, "mesh destination");
    const std::vector<u8> got_parameters =
        ReadBuffer(parameters, test.parameters_offset, u64{test.draws} * 16);
    const std::vector<u8> want_parameters = AsBytes(expected_parameters);
    CheckBytes(got_parameters, want_parameters, "mesh parameters");
    const std::vector<u8> destination_tail =
        ReadBuffer(destination, test.destination_offset + u64{test.draws} * 12, 64);
    CHECK(AllBytes(destination_tail, 0xA5));
    const std::vector<u8> parameters_tail =
        ReadBuffer(parameters, test.parameters_offset + u64{test.draws} * 16, 64);
    CHECK(AllBytes(parameters_tail, 0x5A));
    if (test.destination_offset != 0) {
        const std::vector<u8> destination_head =
            ReadBuffer(destination, 0, test.destination_offset);
        CHECK(AllBytes(destination_head, 0xA5));
    }
    if (test.parameters_offset != 0) {
        const std::vector<u8> parameters_head =
            ReadBuffer(parameters, 0, test.parameters_offset);
        CHECK(AllBytes(parameters_head, 0x5A));
    }
}

TEST_CASE("NVN mesh indirect conversion matches the CPU reference", "[nvn][gpu-conversion][mesh-indirect]") {
    auto vulkan = MakeHeadlessVulkan();
    if (!vulkan) {
        SKIP("no Vulkan device");
    }
    const Vulkan::Device& device = *vulkan->device;
    if (!VN::MeshIndirectGpu::Supported(device)) {
        SKIP("the device has no VK_KHR_push_descriptor with 3 descriptors for the mesh "
             "indirect conversion");
    }
    VN::MeshIndirectGpu gpu{device};
    GpuRig rig{*vulkan};
    const u64 alignment = rig.Alignment();

    const std::vector<MeshCase> cases{
        {
            .name = "1d normal",
            .dimensions = 1,
            .stride = 8,
            .draws = 5,
            .max_groups = 1'000'000,
            .source_offset = 0,
            .destination_offset = 0,
            .parameters_offset = 0,
            .commands = {0, 10, 3, 7, 1000, 5, 1, 0, 0, 0},
        },
        {
            .name = "1d zero and max_groups boundary",
            .dimensions = 1,
            .stride = 8,
            .draws = 6,
            .max_groups = 120,
            .source_offset = 0,
            .destination_offset = 0,
            .parameters_offset = 0,
            .commands = {0, 0, 1, 0, 120, 4, 121, 9, 119, 2, 4294967295u, 3},
        },
        {
            .name = "3d normal and zero dimensions",
            .dimensions = 3,
            .stride = 12,
            .draws = 6,
            .max_groups = 1'000'000,
            .source_offset = 0,
            .destination_offset = 0,
            .parameters_offset = 0,
            .commands = {1, 2, 3, 7, 5, 11, 0, 4, 5, 4, 0, 5, 4, 5, 0, 100, 1000, 1000},
        },
        {
            .name = "3d max_groups exact and over",
            .dimensions = 3,
            .stride = 12,
            .draws = 7,
            .max_groups = 120,
            .source_offset = 0,
            .destination_offset = 0,
            .parameters_offset = 0,
            .commands = {3, 5, 8, 4, 5, 8, 1, 2, 60, 1, 2, 61, 1, 2, 60, 0, 2, 60, 1, 0, 60},
        },
        {
            .name = "unaligned storage source offset and stride",
            .dimensions = 1,
            .stride = 36,
            .draws = 4,
            .max_groups = 500,
            .source_offset = alignment - 4,
            .destination_offset = alignment,
            .parameters_offset = alignment * 2,
            .commands = {5, 1, 0, 2, 500, 3, 501, 4},
        },
        {
            .name = "source offset past an alignment boundary",
            .dimensions = 3,
            .stride = 32,
            .draws = 4,
            .max_groups = 1024,
            .source_offset = alignment * 2 + 8,
            .destination_offset = alignment * 3,
            .parameters_offset = alignment * 5,
            .commands = {2, 3, 4, 8, 8, 8, 0, 3, 3, 17, 3, 17},
        },
    };
    for (const MeshCase& test : cases) {
        CheckMeshCase(gpu, rig, test);
    }

    std::mt19937 random(0x5EED1234u);
    MeshCase bulk{
        .name = "random 1d bulk",
        .dimensions = 1,
        .stride = 24,
        .draws = 1023,
        .max_groups = 4096,
        .source_offset = alignment + 12,
        .destination_offset = alignment,
        .parameters_offset = alignment * 2,
        .commands = {},
    };
    bulk.commands.reserve(size_t{bulk.draws} * 2);
    for (u32 draw = 0; draw < bulk.draws; ++draw) {
        u32 count = random() % 5000;
        if (draw % 17 == 0) {
            count = 0;
        }
        if (draw % 29 == 0) {
            count = bulk.max_groups;
        }
        if (draw % 31 == 0) {
            count = bulk.max_groups + 1;
        }
        if (draw % 37 == 0) {
            count = 0xFFFFFFFFu;
        }
        bulk.commands.push_back(count);
        bulk.commands.push_back(random());
    }
    CheckMeshCase(gpu, rig, bulk);

    MeshCase bulk3d{
        .name = "random 3d bulk",
        .dimensions = 3,
        .stride = 20,
        .draws = 513,
        .max_groups = 2000,
        .source_offset = 0,
        .destination_offset = alignment,
        .parameters_offset = alignment,
        .commands = {},
    };
    bulk3d.commands.reserve(size_t{bulk3d.draws} * 3);
    for (u32 draw = 0; draw < bulk3d.draws; ++draw) {
        u32 x = random() % 13;
        u32 y = random() % 13;
        u32 z = random() % 9;
        if (draw % 19 == 0) {
            y = 0;
        }
        if (draw % 23 == 0) {
            z = 0;
        }
        if (draw % 41 == 0) {
            x = 0;
        }
        if (draw % 43 == 0) {
            x = 4294967295u;
            y = 2;
            z = 2;
        }
        bulk3d.commands.push_back(x);
        bulk3d.commands.push_back(y);
        bulk3d.commands.push_back(z);
    }
    CheckMeshCase(gpu, rig, bulk3d);
}

struct QuadCase {
    std::string_view name;
    u32 stride;
    u32 draws;
    u64 source_offset;
    u64 destination_offset;
    std::vector<u32> commands;
};

void CheckQuadCase(VN::QuadIndirectGpu& gpu, GpuRig& rig, const QuadCase& test) {
    INFO(std::string{test.name});
    const u64 alignment = rig.Alignment();
    REQUIRE(test.source_offset % 4 == 0);
    REQUIRE(test.stride % 4 == 0);
    REQUIRE(test.destination_offset % alignment == 0);
    REQUIRE(test.draws > 0);
    REQUIRE(test.commands.size() == size_t{test.draws} * 4);
    const u32 stride_words = test.stride / 4;
    const u64 source_words_needed =
        test.source_offset / 4 + u64{test.draws - 1} * stride_words + 4 + 64;
    std::vector<u32> source_words(static_cast<size_t>(source_words_needed), 0xCAFEBABE);
    for (u32 draw = 0; draw < test.draws; ++draw) {
        for (u32 word = 0; word < 4; ++word) {
            source_words[test.source_offset / 4 + u64{draw} * stride_words + word] =
                test.commands[size_t{draw} * 4 + word];
        }
    }
    const u64 source_size = u64{source_words.size()} * sizeof(u32);
    const u64 destination_size = test.destination_offset + u64{test.draws} * 20 + 64;
    Vulkan::vk::Buffer source = rig.Storage(source_size, Vulkan::MemoryUsage::Upload);
    Vulkan::vk::Buffer destination = rig.Storage(destination_size, Vulkan::MemoryUsage::Download);
    FillBuffer(destination, 0x3C);
    WriteBuffer(source, 0, AsBytes(source_words));

    rig.Run([&](Vulkan::vk::CommandBuffer cmd) {
        gpu.Convert(cmd, *source, test.source_offset, test.stride, test.draws, *destination,
                    test.destination_offset);
    });

    std::vector<u32> expected(size_t{test.draws} * 5);
    for (u32 draw = 0; draw < test.draws; ++draw) {
        const u32* const command =
            source_words.data() + test.source_offset / 4 + u64{draw} * stride_words;
        const u64 quads = (std::min)(u64{command[0] / 4}, u64{VN::QUAD_INDIRECT_MAX_QUADS});
        u32* const out = expected.data() + size_t{draw} * 5;
        out[0] = static_cast<u32>(quads * 6);
        out[1] = command[1];
        out[2] = 0;
        out[3] = command[2];
        out[4] = command[3];
    }
    const std::vector<u8> got =
        ReadBuffer(destination, test.destination_offset, u64{test.draws} * 20);
    const std::vector<u8> want = AsBytes(expected);
    CheckBytes(got, want, "quad destination");
    const std::vector<u8> tail =
        ReadBuffer(destination, test.destination_offset + u64{test.draws} * 20, 64);
    CHECK(AllBytes(tail, 0x3C));
    if (test.destination_offset != 0) {
        const std::vector<u8> head = ReadBuffer(destination, 0, test.destination_offset);
        CHECK(AllBytes(head, 0x3C));
    }
}

TEST_CASE("NVN quad indirect conversion and generated indices match the CPU reference",
          "[nvn][gpu-conversion][quad-indirect]") {
    auto vulkan = MakeHeadlessVulkan();
    if (!vulkan) {
        SKIP("no Vulkan device");
    }
    const Vulkan::Device& device = *vulkan->device;
    if (!VN::QuadIndirectGpu::Supported(device)) {
        SKIP("the device has no VK_KHR_push_descriptor with 2 descriptors for the quad "
             "indirect conversion");
    }
    GpuRig rig{*vulkan};
    const u64 alignment = rig.Alignment();
    const u64 index_bytes = u64{VN::QUAD_INDIRECT_MAX_QUADS} * 6 * sizeof(u32);
    Vulkan::vk::Buffer index_buffer = rig.Buffer(
        index_bytes, VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        Vulkan::MemoryUsage::Upload);
    VN::QuadIndirectGpu gpu{device, std::move(index_buffer)};

    Vulkan::vk::Buffer index_readback = rig.Buffer(
        index_bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, Vulkan::MemoryUsage::Download);
    rig.Run([&](Vulkan::vk::CommandBuffer cmd) {
        cmd.CopyBuffer(gpu.IndexBuffer(), *index_readback,
                       VkBufferCopy{.srcOffset = 0, .dstOffset = 0, .size = index_bytes});
    });
    const std::vector<u8> got_indices = ReadBuffer(index_readback, 0, index_bytes);
    std::vector<u32> expected_indices(size_t{VN::QUAD_INDIRECT_MAX_QUADS} * 6);
    for (u32 quad = 0; quad < VN::QUAD_INDIRECT_MAX_QUADS; ++quad) {
        const u32 a = quad * 4;
        const std::array<u32, 6> indices{a, a + 1, a + 2, a, a + 2, a + 3};
        std::memcpy(expected_indices.data() + size_t{quad} * 6, indices.data(), sizeof(indices));
    }
    const std::vector<u8> want_indices = AsBytes(expected_indices);
    CheckBytes(got_indices, want_indices, "quad index buffer");

    const std::vector<QuadCase> cases{
        {
            .name = "normal and partial quads",
            .stride = 16,
            .draws = 7,
            .source_offset = 0,
            .destination_offset = 0,
            .commands = {0, 1, 0, 0, 4, 1, 2, 3, 12, 5, 7, 9, 6, 2, 4, 8, 16, 3, 2, 1, 3, 4, 5, 6,
                         7, 8, 9, 10},
        },
        {
            .name = "zero and maximum clamped counts",
            .stride = 16,
            .draws = 6,
            .source_offset = 0,
            .destination_offset = 0,
            .commands = {0, 1, 0, 0, 1, 2, 0, 0, 2, 2, 0, 0,
                         VN::QUAD_INDIRECT_MAX_QUADS * 4, 5, 6, 7,
                         VN::QUAD_INDIRECT_MAX_QUADS * 4 - 4, 8, 9, 10, 0xFFFFFFFFu, 11, 12, 13},
        },
        {
            .name = "non-zero aligned offsets and stride",
            .stride = 36,
            .draws = 4,
            .source_offset = alignment - 4,
            .destination_offset = alignment,
            .commands = {8, 1, 2, 3, 20, 4, 5, 6, 40, 7, 8, 9, 44, 10, 11, 12},
        },
        {
            .name = "source offset past an alignment boundary",
            .stride = 48,
            .draws = 3,
            .source_offset = alignment * 2 + 8,
            .destination_offset = alignment * 3,
            .commands = {4, 1, 1, 1, 9999, 2, 2, 2, 400, 3, 3, 3},
        },
    };
    for (const QuadCase& test : cases) {
        CheckQuadCase(gpu, rig, test);
    }

    std::mt19937 random(0x9E3779B9u);
    QuadCase bulk{
        .name = "random bulk",
        .stride = 28,
        .draws = 1025,
        .source_offset = alignment + 4,
        .destination_offset = alignment,
        .commands = {},
    };
    bulk.commands.reserve(size_t{bulk.draws} * 4);
    for (u32 draw = 0; draw < bulk.draws; ++draw) {
        u32 count = random();
        if (draw % 11 == 0) {
            count = 0;
        }
        if (draw % 13 == 0) {
            count = draw % 5;
        }
        if (draw % 17 == 0) {
            count = VN::QUAD_INDIRECT_MAX_QUADS * 4;
        }
        if (draw % 19 == 0) {
            count = 0xFFFFFFFFu;
        }
        bulk.commands.push_back(count);
        bulk.commands.push_back(random());
        bulk.commands.push_back(random());
        bulk.commands.push_back(random());
    }
    CheckQuadCase(gpu, rig, bulk);
}

struct VertexRegion {
    u64 source;
    u64 destination;
    u64 size;
};

void CheckVertexCase(VN::VertexStageGpu& gpu, GpuRig& rig, std::string_view name,
                     u64 source_buffer_offset, u64 source_window_range,
                     const std::vector<VertexRegion>& regions, u64 tasks_offset, u32 first,
                     u32 count, u32 extra_prefix_tasks) {
    INFO(std::string{name});
    const u64 alignment = rig.Alignment();
    REQUIRE(source_buffer_offset % alignment == 0);
    REQUIRE(tasks_offset % alignment == 0);
    REQUIRE(source_window_range > 0);
    REQUIRE(source_window_range % 16 == 0);
    u64 highest_destination_end = 0;
    for (const VertexRegion& region : regions) {
        highest_destination_end =
            (std::max)(highest_destination_end, region.destination + region.size);
    }
    std::mt19937 random(0x1234ABCDu);
    std::vector<u8> source_bytes(static_cast<size_t>(source_buffer_offset + source_window_range));
    for (u8& byte : source_bytes) {
        byte = static_cast<u8>(random());
    }
    std::vector<VN::VertexStageTask> tasks;
    std::vector<u8> expected(static_cast<size_t>(highest_destination_end + 64), 0x77);
    for (u32 i = 0; i < extra_prefix_tasks; ++i) {
        tasks.push_back({static_cast<u32>(source_window_range / 16 - 1),
                         static_cast<u32>(highest_destination_end / 16), 1, 0});
    }
    for (const VertexRegion& region : regions) {
        REQUIRE(region.source % 16 == region.destination % 16);
        REQUIRE(region.destination >= region.source % 16);
        const size_t before = tasks.size();
        VN::AppendVertexStageTasks(region.source, region.destination, region.size, tasks);
        REQUIRE(tasks.size() > before);
        const u64 head = region.source % 16;
        const u64 copied_source = region.source - head;
        const u64 copied_destination = region.destination - head;
        const u64 units = (head + region.size + 15) / 16;
        REQUIRE(copied_source + units * 16 <= source_buffer_offset + source_window_range);
        REQUIRE(copied_destination + units * 16 <= expected.size());
        std::memcpy(expected.data() + copied_destination,
                    source_bytes.data() + source_buffer_offset + copied_source,
                    static_cast<size_t>(units * 16));
    }
    const u64 tasks_bytes = std::max<u64>(tasks.size() * sizeof(VN::VertexStageTask), 16);
    const u64 tasks_region = tasks_offset + tasks_bytes;
    const u64 destination_size = expected.size();
    Vulkan::vk::Buffer source = rig.Storage(source_bytes.size(), Vulkan::MemoryUsage::Upload);
    Vulkan::vk::Buffer destination = rig.Storage(destination_size, Vulkan::MemoryUsage::Download);
    Vulkan::vk::Buffer tasks_buffer = rig.Storage(tasks_region, Vulkan::MemoryUsage::Upload);
    FillBuffer(destination, 0x77);
    FillBuffer(tasks_buffer, 0xEE);
    WriteBuffer(source, 0, source_bytes);
    WriteBuffer(tasks_buffer, tasks_offset, BytesOf(tasks));

    rig.Run([&](Vulkan::vk::CommandBuffer cmd) {
        gpu.Copy(cmd, *source, source_buffer_offset, source_window_range, *destination,
                 *tasks_buffer, tasks_offset, tasks_bytes, first, count);
    });

    const std::vector<u8> got = ReadBuffer(destination, 0, expected.size());
    CheckBytes(got, expected, "vertex stage destination");

    std::vector<u8> direct(static_cast<size_t>(highest_destination_end), 0x77);
    for (const VertexRegion& region : regions) {
        std::memcpy(direct.data() + region.destination,
                    source_bytes.data() + source_buffer_offset + region.source,
                    static_cast<size_t>(region.size));
    }
    for (const VertexRegion& region : regions) {
        const std::vector<u8> got_region =
            ReadBuffer(destination, region.destination, region.size);
        const std::span<const u8> want_region{direct.data() + region.destination,
                                              static_cast<size_t>(region.size)};
        CheckBytes(got_region, want_region, "vertex stage requested region");
    }
}

TEST_CASE("NVN vertex stage GPU copy matches the CPU staging reference",
          "[nvn][gpu-conversion][vertex-stage]") {
    auto vulkan = MakeHeadlessVulkan();
    if (!vulkan) {
        SKIP("no Vulkan device");
    }
    const Vulkan::Device& device = *vulkan->device;
    if (!VN::VertexStageGpu::Supported(device)) {
        SKIP("the device has no VK_KHR_push_descriptor with 3 descriptors for the vertex "
             "staging copy");
    }
    VN::VertexStageGpu gpu{device};
    GpuRig rig{*vulkan};
    const u64 alignment = rig.Alignment();
    const u64 source_alignment = gpu.SourceAlignment();
    REQUIRE(source_alignment >= 16);

    CheckVertexCase(
        gpu, rig, "aligned and unaligned regions", 0, 4096,
        {
            {0x0100, 0x0400, 0x0123},
            {0x0803, 0x0813, 0x0027},
            {0x0080, 0x1000, 0x0033},
            {0x0F3F, 0x203F, 0x0001},
        },
        alignment, 0, 6, 0);

    CheckVertexCase(gpu, rig, "non-zero source, tasks and first task", source_alignment, 4096,
                    {
                        {0x0200, 0x0100, 0x0200},
                        {0x0811, 0x0411, 0x0123},
                    },
                    alignment * 2, 2, 4, 2);

    CheckVertexCase(gpu, rig, "empty task table", source_alignment, 256, {}, alignment, 0, 0, 0);

    {
        INFO("vertex stage zero task count");
        Vulkan::vk::Buffer source = rig.Storage(4096, Vulkan::MemoryUsage::Upload);
        Vulkan::vk::Buffer destination = rig.Storage(1024, Vulkan::MemoryUsage::Download);
        Vulkan::vk::Buffer tasks_buffer = rig.Storage(alignment + 16, Vulkan::MemoryUsage::Upload);
        FillBuffer(destination, 0x55);
        FillBuffer(tasks_buffer, 0);
        std::vector<VN::VertexStageTask> tasks;
        VN::AppendVertexStageTasks(0x103, 0x203, 0x40, tasks);
        REQUIRE(tasks.size() == 1);
        WriteBuffer(tasks_buffer, alignment, BytesOf(tasks));
        rig.Run([&](Vulkan::vk::CommandBuffer cmd) {
            gpu.Copy(cmd, *source, 0, 4096, *destination, *tasks_buffer, alignment, 16, 0, 0);
        });
        const std::vector<u8> got = ReadBuffer(destination, 0, 1024);
        CHECK(AllBytes(got, 0x55));
    }

    constexpr u32 LARGE_TASKS = 65536;
    const u64 large_bytes = u64{LARGE_TASKS} * 16;
    std::vector<u8> large_source(static_cast<size_t>(large_bytes));
    for (size_t i = 0; i < large_source.size(); ++i) {
        large_source[i] = static_cast<u8>((i * 131 + i / 17) & 0xFF);
    }
    std::vector<u8> large_expected(static_cast<size_t>(large_bytes + 64), 0x99);
    std::vector<VN::VertexStageTask> large_tasks(LARGE_TASKS);
    for (u32 i = 0; i < LARGE_TASKS; ++i) {
        const u32 mapped = (u64{i} * 257) % LARGE_TASKS;
        large_tasks[i] = {mapped, i, 1, 0};
        std::memcpy(large_expected.data() + u64{i} * 16, large_source.data() + u64{mapped} * 16,
                    16);
    }
    Vulkan::vk::Buffer source = rig.Storage(large_bytes, Vulkan::MemoryUsage::Upload);
    Vulkan::vk::Buffer destination =
        rig.Storage(large_expected.size(), Vulkan::MemoryUsage::Download);
    Vulkan::vk::Buffer tasks_buffer = rig.Storage(large_bytes, Vulkan::MemoryUsage::Upload);
    FillBuffer(destination, 0x99);
    WriteBuffer(source, 0, large_source);
    WriteBuffer(tasks_buffer, 0, BytesOf(large_tasks));
    rig.Run([&](Vulkan::vk::CommandBuffer cmd) {
        gpu.Copy(cmd, *source, 0, large_bytes, *destination, *tasks_buffer, 0, large_bytes, 0,
                 LARGE_TASKS);
    });
    const std::vector<u8> got_large = ReadBuffer(destination, 0, large_expected.size());
    CheckBytes(got_large, large_expected, "vertex stage large task table");
}

struct AliasCase {
    std::string_view name;
    VN::AliasTransferGpu::Piece piece;
    u32 window_offset;
    u32 window_size;
    std::vector<u8> tight;
    std::vector<u8> window_initial;
    std::vector<u8> expected_tight_gather;
};

u64 AliasTightBytes(const VN::AliasTransferGpu::Piece& piece) {
    return u64{piece.cols} * piece.rows * piece.slices * piece.bytes_per_texel;
}

u64 BlockLinearByteOffset(u64 x_byte, u64 y, u64 z,
                          const VN::AliasTransferGpu::Piece& piece) {
    const u64 stride = u64{piece.cols} * piece.bytes_per_texel;
    const u64 gobs_in_x = (stride + 63) >> 6;
    const u64 x_shift = 9 + piece.tile_height + piece.tile_depth;
    const u64 block_size = gobs_in_x << x_shift;
    const u64 row_tile = u64{1} << (piece.tile_height + 3);
    const u64 block_rows = (u64{piece.rows} + row_tile - 1) / row_tile;
    const u64 slice_size = block_rows * block_size;
    const u64 depth_mask = (u64{1} << piece.tile_depth) - 1;
    const u64 offset_z = (z >> piece.tile_depth) * slice_size +
                         ((z & depth_mask) << (9 + piece.tile_height));
    const u64 block_y = y >> 3;
    const u64 height_mask = (u64{1} << piece.tile_height) - 1;
    const u64 offset_y = (block_y >> piece.tile_height) * block_size +
                         ((block_y & height_mask) << 9);
    const u64 offset_x = (x_byte >> 6) << x_shift;
    const u64 swizzled_x = (x_byte & 15) | ((x_byte & 16) << 1) | ((x_byte & 32) << 3);
    const u64 swizzled_y = ((y & 1) << 4) | ((y & 2) << 5) | ((y & 4) << 5);
    const u64 offset = offset_z + offset_y + offset_x + (swizzled_x | swizzled_y);
    const u64 difference = ((offset >> 5) ^ (offset >> 6)) & 1;
    return offset ^ (difference << 5) ^ (difference << 6);
}

void ApplyAliasReference(std::span<u8> scratch, VN::AliasTransferGpu::Mode mode,
                         u32 window_offset, u32 window_size,
                         const VN::AliasTransferGpu::Piece& piece) {
    if (piece.cols == 0 || piece.rows == 0 || piece.slices == 0 ||
        piece.bytes_per_texel == 0) {
        return;
    }
    for (u32 z = 0; z < piece.slices; ++z) {
        for (u32 y = 0; y < piece.rows; ++y) {
            for (u32 x = 0; x < piece.cols; ++x) {
                const u64 index = (u64{z} * piece.rows + y) * piece.cols + x;
                const u64 tight = u64{piece.tight_offset} + index * piece.bytes_per_texel;
                for (u32 b = 0; b < piece.bytes_per_texel; ++b) {
                    u64 offset = 0;
                    if (piece.pitch != 0) {
                        offset = u64{y} * piece.pitch + u64{x} * piece.bytes_per_texel + b;
                    } else {
                        offset = BlockLinearByteOffset(u64{x} * piece.bytes_per_texel + b, y, z,
                                                       piece);
                    }
                    const s64 at =
                        static_cast<s64>(piece.piece_base) + static_cast<s64>(offset);
                    if (at < 0 || static_cast<u64>(at) >= window_size) {
                        continue;
                    }
                    const u64 window = static_cast<u64>(window_offset) + static_cast<u64>(at);
                    if (mode == VN::AliasTransferGpu::Mode::Scatter) {
                        scratch[window] = scratch[tight + b];
                    } else {
                        scratch[tight + b] = scratch[window];
                    }
                }
            }
        }
    }
}

void SubmitAlias(GpuRig& rig, VN::AliasTransferGpu& gpu, VN::AliasTransferGpu::Mode mode,
                 Vulkan::vk::Buffer& scratch, u64 size, u32 window_offset, u32 window_size,
                 const VN::AliasTransferGpu::Piece& piece) {
    rig.Run([&](Vulkan::vk::CommandBuffer cmd) {
        gpu.Begin(cmd, *scratch, size);
        gpu.Dispatch(cmd, mode, window_offset, window_size, piece);
    });
}

TEST_CASE("NVN alias transfer GPU scatter and gather match the CPU reference",
          "[nvn][gpu-conversion][alias-transfer]") {
    auto vulkan = MakeHeadlessVulkan();
    if (!vulkan) {
        SKIP("no Vulkan device");
    }
    const Vulkan::Device& device = *vulkan->device;
    if (!VN::AliasTransferGpu::Supported(device)) {
        SKIP("the device has no VK_KHR_push_descriptor with 2 descriptors and 8-bit storage "
             "access for the alias transfer");
    }
    VN::AliasTransferGpu gpu{device};
    GpuRig rig{*vulkan};
    REQUIRE(gpu.MaxScratchBytes() ==
            (std::min)(u64{device.GetMaxStorageBufferRange()}, u64{1} << 30));

    const auto run_case = [&](const auto& maker, auto... args) {
        AliasCase test = maker(args...);
        INFO(std::string{test.name});
        const u64 tight_bytes = AliasTightBytes(test.piece);
        REQUIRE(test.tight.size() == tight_bytes);
        const u64 total =
            AlignUp((std::max)(u64{test.piece.tight_offset} + tight_bytes,
                               u64{test.window_offset} + test.window_size),
                    4);
        Vulkan::vk::Buffer scratch = rig.Storage(total, Vulkan::MemoryUsage::Download);
        std::vector<u8> initial(static_cast<size_t>(total), 0xCD);
        std::memcpy(initial.data() + test.piece.tight_offset, test.tight.data(),
                    test.tight.size());
        if (!test.window_initial.empty()) {
            std::memcpy(initial.data() + test.window_offset, test.window_initial.data(),
                        test.window_initial.size());
        }
        std::vector<u8> expected = initial;
        ApplyAliasReference(expected, VN::AliasTransferGpu::Mode::Scatter, test.window_offset,
                            test.window_size, test.piece);
        WriteBuffer(scratch, 0, initial);
        SubmitAlias(rig, gpu, VN::AliasTransferGpu::Mode::Scatter, scratch, total,
                    test.window_offset, test.window_size, test.piece);
        const std::vector<u8> got_scatter = ReadBuffer(scratch, 0, total);
        CheckBytes(got_scatter, expected, "alias scatter");

        std::vector<u8> after_scatter = expected;
        std::memset(after_scatter.data() + test.piece.tight_offset, 0x6B,
                    static_cast<size_t>(tight_bytes));
        WriteBuffer(scratch, 0, after_scatter);
        std::vector<u8> expected_gather = after_scatter;
        ApplyAliasReference(expected_gather, VN::AliasTransferGpu::Mode::Gather,
                            test.window_offset, test.window_size, test.piece);
        SubmitAlias(rig, gpu, VN::AliasTransferGpu::Mode::Gather, scratch, total,
                    test.window_offset, test.window_size, test.piece);
        const std::vector<u8> got_gather = ReadBuffer(scratch, 0, total);
        CheckBytes(got_gather, expected_gather, "alias gather");
    };

    const auto make_basic = [](std::mt19937& random) {
        AliasCase test{};
        test.name = "block linear scatter and gather";
        test.piece = {
            .tight_offset = 0,
            .piece_base = 0,
            .cols = 7,
            .rows = 5,
            .slices = 2,
            .bytes_per_texel = 4,
            .tile_height = 1,
            .tile_depth = 1,
            .pitch = 0,
        };
        test.window_offset = static_cast<u32>(
            AlignUp(AliasTightBytes(test.piece), 256));
        test.window_size = static_cast<u32>(Tegra::Texture::CalculateSize(
            true, test.piece.bytes_per_texel, test.piece.cols, test.piece.rows,
            test.piece.slices, test.piece.tile_height, test.piece.tile_depth));
        test.tight.resize(static_cast<size_t>(AliasTightBytes(test.piece)));
        for (u8& byte : test.tight) {
            byte = static_cast<u8>(random());
        }
        return test;
    };
    const auto make_bulk = [](std::mt19937& random) {
        AliasCase test{};
        test.name = "random block linear bulk";
        test.piece = {
            .tight_offset = 0,
            .piece_base = 0,
            .cols = 37,
            .rows = 29,
            .slices = 5,
            .bytes_per_texel = 8,
            .tile_height = 2,
            .tile_depth = 1,
            .pitch = 0,
        };
        test.window_offset = static_cast<u32>(
            AlignUp(AliasTightBytes(test.piece), 256));
        test.window_size = static_cast<u32>(Tegra::Texture::CalculateSize(
            true, test.piece.bytes_per_texel, test.piece.cols, test.piece.rows,
            test.piece.slices, test.piece.tile_height, test.piece.tile_depth));
        test.tight.resize(static_cast<size_t>(AliasTightBytes(test.piece)));
        for (u8& byte : test.tight) {
            byte = static_cast<u8>(random());
        }
        return test;
    };
    const auto make_linear_pitch = [](std::mt19937& random) {
        AliasCase test{};
        test.name = "linear pitch scatter and gather";
        test.piece = {
            .tight_offset = 0,
            .piece_base = 0,
            .cols = 6,
            .rows = 4,
            .slices = 1,
            .bytes_per_texel = 4,
            .tile_height = 0,
            .tile_depth = 0,
            .pitch = 32,
        };
        test.window_offset = 256;
        test.window_size = 4 * 32;
        test.tight.resize(static_cast<size_t>(AliasTightBytes(test.piece)));
        for (u8& byte : test.tight) {
            byte = static_cast<u8>(random());
        }
        return test;
    };
    const auto make_unaligned_byte_path = [](std::mt19937& random) {
        AliasCase test{};
        test.name = "unaligned window byte path";
        test.piece = {
            .tight_offset = 16,
            .piece_base = 1,
            .cols = 3,
            .rows = 2,
            .slices = 1,
            .bytes_per_texel = 4,
            .tile_height = 0,
            .tile_depth = 0,
            .pitch = 14,
        };
        test.window_offset = 256;
        test.window_size = 64;
        test.tight.resize(static_cast<size_t>(AliasTightBytes(test.piece)));
        for (u8& byte : test.tight) {
            byte = static_cast<u8>(random());
        }
        return test;
    };
    const auto make_clipped_partial = [](std::mt19937& random) {
        AliasCase test{};
        test.name = "partial texel clipping";
        test.piece = {
            .tight_offset = 0,
            .piece_base = 0,
            .cols = 4,
            .rows = 1,
            .slices = 1,
            .bytes_per_texel = 4,
            .tile_height = 0,
            .tile_depth = 0,
            .pitch = 0,
        };
        test.window_offset = 256;
        test.window_size = 10;
        test.tight.resize(static_cast<size_t>(AliasTightBytes(test.piece)));
        for (u8& byte : test.tight) {
            byte = static_cast<u8>(random());
        }
        return test;
    };
    const auto make_clipped_negative = [](std::mt19937& random) {
        AliasCase test{};
        test.name = "negative piece base clipping";
        test.piece = {
            .tight_offset = 0,
            .piece_base = -9,
            .cols = 5,
            .rows = 3,
            .slices = 2,
            .bytes_per_texel = 4,
            .tile_height = 1,
            .tile_depth = 0,
            .pitch = 0,
        };
        test.window_offset = 512;
        test.window_size = 70;
        test.tight.resize(static_cast<size_t>(AliasTightBytes(test.piece)));
        for (u8& byte : test.tight) {
            byte = static_cast<u8>(random());
        }
        return test;
    };
    const auto make_narrow_bpp = [](std::mt19937& random) {
        AliasCase test{};
        test.name = "one byte texels";
        test.piece = {
            .tight_offset = 0,
            .piece_base = 0,
            .cols = 9,
            .rows = 5,
            .slices = 2,
            .bytes_per_texel = 1,
            .tile_height = 1,
            .tile_depth = 0,
            .pitch = 0,
        };
        test.window_offset = 256;
        test.window_size = static_cast<u32>(Tegra::Texture::CalculateSize(
            true, test.piece.bytes_per_texel, test.piece.cols, test.piece.rows,
            test.piece.slices, test.piece.tile_height, test.piece.tile_depth));
        test.tight.resize(static_cast<size_t>(AliasTightBytes(test.piece)));
        for (u8& byte : test.tight) {
            byte = static_cast<u8>(random());
        }
        return test;
    };
    const auto make_two_byte = [](std::mt19937& random) {
        AliasCase test{};
        test.name = "two byte texels";
        test.piece = {
            .tight_offset = 0,
            .piece_base = 0,
            .cols = 11,
            .rows = 3,
            .slices = 2,
            .bytes_per_texel = 2,
            .tile_height = 0,
            .tile_depth = 1,
            .pitch = 0,
        };
        test.window_offset = 256;
        test.window_size = static_cast<u32>(Tegra::Texture::CalculateSize(
            true, test.piece.bytes_per_texel, test.piece.cols, test.piece.rows,
            test.piece.slices, test.piece.tile_height, test.piece.tile_depth));
        test.tight.resize(static_cast<size_t>(AliasTightBytes(test.piece)));
        for (u8& byte : test.tight) {
            byte = static_cast<u8>(random());
        }
        return test;
    };
    const auto make_sixteen_byte = [](std::mt19937& random) {
        AliasCase test{};
        test.name = "sixteen byte texels";
        test.piece = {
            .tight_offset = 0,
            .piece_base = 0,
            .cols = 5,
            .rows = 3,
            .slices = 2,
            .bytes_per_texel = 16,
            .tile_height = 1,
            .tile_depth = 1,
            .pitch = 0,
        };
        test.window_offset = static_cast<u32>(
            AlignUp(AliasTightBytes(test.piece), 256));
        test.window_size = static_cast<u32>(Tegra::Texture::CalculateSize(
            true, test.piece.bytes_per_texel, test.piece.cols, test.piece.rows,
            test.piece.slices, test.piece.tile_height, test.piece.tile_depth));
        test.tight.resize(static_cast<size_t>(AliasTightBytes(test.piece)));
        for (u8& byte : test.tight) {
            byte = static_cast<u8>(random());
        }
        return test;
    };
    const auto make_tile_aligned = [](std::mt19937& random) {
        AliasCase test{};
        test.name = "tile aligned block linear";
        test.piece = {
            .tight_offset = 0,
            .piece_base = 0,
            .cols = 32,
            .rows = 16,
            .slices = 4,
            .bytes_per_texel = 4,
            .tile_height = 2,
            .tile_depth = 1,
            .pitch = 0,
        };
        test.window_offset = static_cast<u32>(
            AlignUp(AliasTightBytes(test.piece), 256));
        test.window_size = static_cast<u32>(Tegra::Texture::CalculateSize(
            true, test.piece.bytes_per_texel, test.piece.cols, test.piece.rows,
            test.piece.slices, test.piece.tile_height, test.piece.tile_depth));
        test.tight.resize(static_cast<size_t>(AliasTightBytes(test.piece)));
        for (u8& byte : test.tight) {
            byte = static_cast<u8>(random());
        }
        return test;
    };
    const auto make_three_byte = [](std::mt19937& random) {
        AliasCase test{};
        test.name = "three byte texels slow path";
        test.piece = {
            .tight_offset = 0,
            .piece_base = 0,
            .cols = 5,
            .rows = 3,
            .slices = 1,
            .bytes_per_texel = 3,
            .tile_height = 0,
            .tile_depth = 0,
            .pitch = 0,
        };
        test.window_offset = 256;
        test.window_size = static_cast<u32>(Tegra::Texture::CalculateSize(
            true, test.piece.bytes_per_texel, test.piece.cols, test.piece.rows,
            test.piece.slices, test.piece.tile_height, test.piece.tile_depth));
        test.tight.resize(static_cast<size_t>(AliasTightBytes(test.piece)));
        for (u8& byte : test.tight) {
            byte = static_cast<u8>(random());
        }
        return test;
    };

    std::mt19937 random(0xA11A5u);
    run_case(make_basic, random);
    run_case(make_bulk, random);
    run_case(make_linear_pitch, random);
    run_case(make_unaligned_byte_path, random);
    run_case(make_clipped_partial, random);
    run_case(make_clipped_negative, random);
    run_case(make_narrow_bpp, random);
    run_case(make_two_byte, random);
    run_case(make_sixteen_byte, random);
    run_case(make_tile_aligned, random);
    run_case(make_three_byte, random);

    {
        AliasCase test = make_basic(random);
        INFO("alias matches CPU SwizzleTexture");
        const u64 tight_bytes = AliasTightBytes(test.piece);
        const u64 total = AlignUp(u64{test.window_offset} + test.window_size, 4);
        Vulkan::vk::Buffer scratch = rig.Storage(total, Vulkan::MemoryUsage::Download);
        std::vector<u8> initial(static_cast<size_t>(total), 0xCD);
        std::memcpy(initial.data(), test.tight.data(), test.tight.size());
        WriteBuffer(scratch, 0, initial);
        SubmitAlias(rig, gpu, VN::AliasTransferGpu::Mode::Scatter, scratch, total,
                    test.window_offset, test.window_size, test.piece);
        const std::vector<u8> got_window =
            ReadBuffer(scratch, test.window_offset, test.window_size);
        std::vector<u8> cpu_window(static_cast<size_t>(test.window_size), 0xCD);
        Tegra::Texture::SwizzleTexture(
            std::span<u8>{cpu_window.data(), cpu_window.size()},
            std::span<const u8>{test.tight.data(), static_cast<size_t>(tight_bytes)},
            test.piece.bytes_per_texel, test.piece.cols, test.piece.rows, test.piece.slices,
            test.piece.tile_height, test.piece.tile_depth, 0, true);
        CheckBytes(got_window, cpu_window, "alias vs CPU SwizzleTexture");
    }

    {
        INFO("alias zero dimensions do nothing");
        VN::AliasTransferGpu::Piece piece{
            .tight_offset = 0,
            .piece_base = 0,
            .cols = 0,
            .rows = 4,
            .slices = 1,
            .bytes_per_texel = 4,
            .tile_height = 0,
            .tile_depth = 0,
            .pitch = 0,
        };
        const u64 total = 1024;
        Vulkan::vk::Buffer scratch = rig.Storage(total, Vulkan::MemoryUsage::Download);
        const std::vector<u8> initial(static_cast<size_t>(total), 0x42);
        for (const auto mutate : {1, 2, 3}) {
            if (mutate == 2) {
                piece.cols = 4;
                piece.rows = 0;
            }
            if (mutate == 3) {
                piece.cols = 4;
                piece.rows = 4;
                piece.slices = 0;
            }
            WriteBuffer(scratch, 0, initial);
            SubmitAlias(rig, gpu, VN::AliasTransferGpu::Mode::Scatter, scratch, total, 256, 256,
                        piece);
            const std::vector<u8> got = ReadBuffer(scratch, 0, total);
            CheckBytes(got, initial, "alias zero dimension");
        }
    }
}

}

TEST_CASE("NVN mesh and quad indirect conversions record nothing for zero draws",
          "[nvn][gpu-conversion][mesh-indirect][quad-indirect]") {
    auto vulkan = MakeHeadlessVulkan();
    if (!vulkan) {
        SKIP("no Vulkan device");
    }
    const Vulkan::Device& device = *vulkan->device;
    if (!VN::MeshIndirectGpu::Supported(device) || !VN::QuadIndirectGpu::Supported(device)) {
        SKIP("the device has no VK_KHR_push_descriptor with 3 descriptors for the indirect "
             "conversions");
    }
    GpuRig rig{*vulkan};
    const u64 alignment = rig.Alignment();
    Vulkan::vk::Buffer index_buffer = rig.Buffer(
        u64{VN::QUAD_INDIRECT_MAX_QUADS} * 6 * sizeof(u32),
        VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        Vulkan::MemoryUsage::Upload);
    VN::MeshIndirectGpu mesh{device};
    VN::QuadIndirectGpu quad{device, std::move(index_buffer)};
    Vulkan::vk::Buffer source = rig.Storage(256, Vulkan::MemoryUsage::Upload);
    Vulkan::vk::Buffer destination = rig.Storage(alignment + 256, Vulkan::MemoryUsage::Download);
    Vulkan::vk::Buffer parameters = rig.Storage(alignment + 256, Vulkan::MemoryUsage::Download);
    FillBuffer(source, 0x11);
    FillBuffer(destination, 0xA5);
    FillBuffer(parameters, 0x5A);
    rig.Run([&](Vulkan::vk::CommandBuffer cmd) {
        mesh.Convert(cmd, *source, 16, 16, 0, 3, 1024, *destination, alignment, *parameters,
                     alignment);
        quad.Convert(cmd, *source, 16, 16, 0, *destination, alignment);
    });
    CHECK(AllBytes(ReadBuffer(destination, 0, alignment + 256), 0xA5));
    CHECK(AllBytes(ReadBuffer(parameters, 0, alignment + 256), 0x5A));
}
