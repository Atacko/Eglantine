// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "video_core/host1x/nx2_video_decoder.h"
#include "video_core/host1x/syncpoint_manager.h"

namespace {

using Bytes = std::vector<u8>;
using Sets = std::vector<Bytes>;

constexpr std::string_view Avc = "video/avc";
const Bytes Sps{0x67, 0x42, 0x00, 0x1e, 0x9a};
const Bytes Pps{0x68, 0xce, 0x38, 0x80};
const Bytes Idr{0x65, 0x88, 0x84, 0x00, 0x33};
const Bytes Slice{0x41, 0x9a, 0x02, 0x04};

Bytes AnnexB(std::initializer_list<const Bytes*> nals) {
    Bytes out;
    for (const Bytes* nal : nals) {
        out.insert(out.end(), {0, 0, 0, 1});
        out.insert(out.end(), nal->begin(), nal->end());
    }
    return out;
}

Bytes LengthPrefixed(std::initializer_list<const Bytes*> nals) {
    Bytes out;
    for (const Bytes* nal : nals) {
        const u32 size = static_cast<u32>(nal->size());
        out.insert(out.end(), {static_cast<u8>(size >> 24), static_cast<u8>(size >> 16),
                               static_cast<u8>(size >> 8), static_cast<u8>(size)});
        out.insert(out.end(), nal->begin(), nal->end());
    }
    return out;
}

}

TEST_CASE("H264 parameter sets are kept once each, newest last", "[video_core][savestate]") {
    Sets sets;
    Tegra::Host1x::CollectVideoParameterSets(Avc, AnnexB({&Sps, &Pps, &Idr}), sets);
    REQUIRE(sets == Sets{Sps, Pps});
    Tegra::Host1x::CollectVideoParameterSets(Avc, AnnexB({&Slice}), sets);
    REQUIRE(sets == Sets{Sps, Pps});
    Tegra::Host1x::CollectVideoParameterSets(Avc, LengthPrefixed({&Sps, &Idr}), sets);
    REQUIRE(sets == Sets{Pps, Sps});

    for (u8 id = 0; id < 40; ++id) {
        const Bytes pps{0x68, id, 0x80};
        Tegra::Host1x::CollectVideoParameterSets(Avc, AnnexB({&pps}), sets);
    }
    REQUIRE(sets.size() == Tegra::Host1x::MaxVideoParameterSets);
    REQUIRE(sets.back() == Bytes{0x68, 39, 0x80});

    Sets vp9;
    Tegra::Host1x::CollectVideoParameterSets("video/x-vnd.on2.vp9", AnnexB({&Sps}), vp9);
    REQUIRE(vp9.empty());
}

TEST_CASE("H264 recovery keyframes get the kept parameter sets", "[video_core][savestate]") {
    const Sets sets{Sps, Pps};

    Bytes annex_b = AnnexB({&Idr});
    Tegra::Host1x::PrependVideoParameterSets(Avc, sets, annex_b);
    REQUIRE(annex_b == AnnexB({&Sps, &Pps, &Idr}));
    REQUIRE(Tegra::Host1x::ClassifyVideoRecoveryPacket(Avc, annex_b) ==
            Tegra::Host1x::VideoRecoveryPacket::Keyframe);

    Bytes prefixed = LengthPrefixed({&Idr});
    Tegra::Host1x::PrependVideoParameterSets(Avc, sets, prefixed);
    REQUIRE(prefixed == LengthPrefixed({&Sps, &Pps, &Idr}));

    const Bytes updated_sps{0x67, 0x64, 0x00, 0x20, 0xac};
    Bytes sps_only = AnnexB({&updated_sps, &Idr});
    Tegra::Host1x::PrependVideoParameterSets(Avc, sets, sps_only);
    REQUIRE(sps_only == AnnexB({&updated_sps, &Pps, &Idr}));

    Bytes complete = AnnexB({&updated_sps, &Pps, &Idr});
    const Bytes before = complete;
    Tegra::Host1x::PrependVideoParameterSets(Avc, sets, complete);
    REQUIRE(complete == before);
}

TEST_CASE("Syncpoints advance to saved values in one step", "[video_core][savestate]") {
    Tegra::Host1x::SyncpointManager syncpoints;
    int early = 0;
    int late = 0;
    syncpoints.RegisterGuestAction(3, 5, [&] { ++early; });
    syncpoints.RegisterGuestAction(3, 10, [&] { ++late; });
    syncpoints.AdvanceForSaveState(3, 7, 9);
    REQUIRE(syncpoints.GetGuestSyncpointValue(3) == 7);
    REQUIRE(syncpoints.GetHostSyncpointValue(3) == 9);
    REQUIRE(early == 1);
    REQUIRE(late == 0);

    syncpoints.SetGuestValueForSaveState(4, 0xFFFF'FFF0U);
    int wrapped = 0;
    syncpoints.RegisterGuestAction(4, 0xFFFF'FFF8U, [&] { ++wrapped; });
    syncpoints.AdvanceForSaveState(4, 4, 0);
    REQUIRE(syncpoints.GetGuestSyncpointValue(4) == 4);
    REQUIRE(wrapped == 1);
}
