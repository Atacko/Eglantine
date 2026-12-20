// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <array>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "tests/nvn/hle_rig.h"
#include "video_core/nvn/submit_hashes.h"
#include "video_core/nvn_draw_probe.h"

namespace {

using namespace VideoCommon::Nvn;
using NvnHleTest::Arg;
using NvnHleTest::Rig;

Arg I(u64 value) {
    return Rig::I(value);
}

struct SwitchReset {
    ~SwitchReset() {
        VideoCommon::NvnDrawProbe::SetSwitches({});
    }
};

struct SubmitHashRig {
    static constexpr u64 POOL = Rig::Obj(0);
    static constexpr u64 QUEUE = Rig::Obj(1);
    static constexpr u64 CMD = Rig::Obj(2);

    SubmitHashRig() {
        VideoCommon::NvnDrawProbe::SwitchValues values{};
        values[static_cast<size_t>(VideoCommon::NvnDrawProbe::Switch::SubmitHashes)] = true;
        VideoCommon::NvnDrawProbe::SetSwitches(values);
        REQUIRE(rig.recorder.MemoryPoolInitialize(POOL, Rig::STORAGE, 0x80000, 0));
        REQUIRE(rig.recorder.QueueInitialize(QUEUE));
        REQUIRE(rig.recorder.CommandBufferInitialize(CMD));
        rig.recorder.AddCommandMemory(CMD, POOL, 0, 0x10000);
        rig.recorder.BeginRecording(CMD);
    }

    void Fill(u64 address, size_t size, u8 seed) {
        std::vector<u8> bytes(size);
        for (size_t i = 0; i < size; ++i) {
            bytes[i] = static_cast<u8>(seed + i * 7);
        }
        REQUIRE(rig.memory.Write(address, bytes.data(), bytes.size()));
    }

    const Submission& Submit() {
        const u64 handle = rig.recorder.EndRecording(CMD);
        REQUIRE(rig.recorder.QueueSubmitCommands(QUEUE, std::array{handle}) != 0);
        return rig.sink.submissions.back();
    }

    Rig rig;
};

}

TEST_CASE("nvn submit hashes: capture bound buffers and detect changes after submit", "[nvn]") {
    SwitchReset reset;
    SubmitHashRig f;
    constexpr u64 ubo = Rig::STORAGE + 0x1000;
    constexpr u64 storage = Rig::STORAGE + 0x2000;
    constexpr u64 vertex = Rig::STORAGE + 0x4000;
    constexpr u64 index = Rig::STORAGE + 0x6000;
    constexpr u64 ubo_size = 0x100;
    constexpr u64 storage_size = 0x88;
    constexpr u64 vertex_size = 0x200;
    constexpr u64 index_count = 12;
    constexpr u64 index_size = index_count * 4;
    f.Fill(ubo, ubo_size, 1);
    f.Fill(storage, storage_size, 2);
    f.Fill(vertex, vertex_size, 3);
    f.Fill(index, index_size, 4);

    f.rig.Call("nvnCommandBufferBindUniformBuffer",
               {I(SubmitHashRig::CMD), I(0), I(0), I(ubo), I(0x44)});
    f.rig.Call("nvnCommandBufferBindStorageBuffer",
               {I(SubmitHashRig::CMD), I(0), I(0), I(storage), I(storage_size)});
    f.rig.Call("nvnCommandBufferBindVertexBuffer",
               {I(SubmitHashRig::CMD), I(0), I(vertex), I(vertex_size)});
    f.rig.Call("nvnCommandBufferDrawElements",
               {I(SubmitHashRig::CMD), I(4), I(2), I(index_count), I(index)});

    const Submission& submission = f.Submit();
    REQUIRE(submission.submit_hashes != nullptr);

    const std::array<std::pair<u64, u64>, 4> ranges{{
        {ubo, ubo_size},
        {storage, storage_size},
        {vertex, vertex_size},
        {index, index_size},
    }};
    for (const auto& [address, size] : ranges) {
        u64 expected = 0;
        REQUIRE(HashGuestRange(f.rig.memory, address, size, expected));
        u64 captured = 0;
        REQUIRE(FindSubmitHash(*submission.submit_hashes, address, size, captured));
        CHECK(captured == expected);
    }

    f.Fill(storage, storage_size, 99);
    u64 captured = 0;
    REQUIRE(FindSubmitHash(*submission.submit_hashes, storage, storage_size, captured));
    u64 changed = 0;
    REQUIRE(HashGuestRange(f.rig.memory, storage, storage_size, changed));
    CHECK(changed != captured);
}
