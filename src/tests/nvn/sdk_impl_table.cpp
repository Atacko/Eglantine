// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <cstring>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/hle/nvn/sdk_impl_table.h"


using namespace Core::NvnHle;

namespace {

constexpr u32 Ret = 0xD65F03C0;
constexpr u32 LdrX0 = 0xF9400000;
constexpr u32 StrX1 = 0xF9000001;
constexpr u32 LdrW0Flags = 0xB9402000;
constexpr u32 StrW1Flags = 0xB9002001;
constexpr u32 SxtwX8W1 = 0x93407C28;
constexpr u32 SxtwX9W2 = 0x93407C49;
constexpr u32 CmpW1Zero = 0x7100003F;
constexpr u32 OrrX8X8X9Lsl20 = 0xAA095108;
constexpr u32 OrrX0X8X9Lsl20 = 0xAA095100;
constexpr u32 CselX0XzrX8Eq = 0x9A8803E0;
constexpr u32 CselX0X8XzrNe = 0x9A9F1100;
constexpr u32 SxtwX0W1 = 0x93407C20;

constexpr u32 IMAGE_SIZE = 0x2000;
constexpr u32 CODE = 0x100;
constexpr u32 TABLE = 0x1000;

struct Image {
    std::vector<u8> bytes = std::vector<u8>(IMAGE_SIZE);
    std::vector<std::string> names{
        "nvnDeviceGetImageHandle",        "nvnDeviceGetTextureHandle",
        "nvnDlssNetworkBuilderGetDevice", "nvnDlssNetworkBuilderGetFlags",
        "nvnDlssNetworkBuilderSetDevice", "nvnDlssNetworkBuilderSetFlags",
    };
    u32 pc = CODE;

    void Word(u32 offset, u32 value) {
        std::memcpy(bytes.data() + offset, &value, sizeof(value));
    }
    u32 Function(std::initializer_list<u32> words) {
        const u32 start = pc;
        for (const u32 w : words) {
            Word(pc, w);
            pc += 4;
        }
        pc += 0x10;
        return start;
    }
    void Entry(u32 table, std::string_view name, u64 target) {
        const auto it = std::ranges::find(names, name);
        REQUIRE(it != names.end());
        const u64 offset = table + 8 * static_cast<u64>(it - names.begin());
        std::memcpy(bytes.data() + offset, &target, sizeof(target));
    }
};

Image MakeImage(std::initializer_list<u32> texture_handle) {
    Image image;
    REQUIRE(std::ranges::is_sorted(image.names));
    const u32 get_device = image.Function({LdrX0, Ret});
    const u32 set_device = image.Function({StrX1, Ret});
    const u32 get_flags = image.Function({LdrW0Flags, Ret});
    const u32 set_flags = image.Function({StrW1Flags, Ret});
    const u32 image_handle = image.Function({SxtwX0W1, Ret});
    const u32 handle = image.Function(texture_handle);
    image.Entry(TABLE, "nvnDlssNetworkBuilderGetDevice", get_device);
    image.Entry(TABLE, "nvnDlssNetworkBuilderSetDevice", set_device);
    image.Entry(TABLE, "nvnDlssNetworkBuilderGetFlags", get_flags);
    image.Entry(TABLE, "nvnDlssNetworkBuilderSetFlags", set_flags);
    image.Entry(TABLE, "nvnDeviceGetImageHandle", image_handle);
    image.Entry(TABLE, "nvnDeviceGetTextureHandle", handle);
    REQUIRE(image.pc < TABLE);
    return image;
}

TEST_CASE("NVN SDK buffer pool getter must read a free pointer field", "[nvn][sdk_pool]") {
    Image image;
    CHECK(SdkBufferPoolOffset(image.bytes, image.Function({0xf9400800, Ret})) == 0x10);
    CHECK(SdkBufferPoolOffset(image.bytes, image.Function({0xf9401400, Ret})) == 0x28);
    CHECK(SdkBufferPoolOffset(image.bytes, image.Function({0xf9400400, Ret})) == 0);
    CHECK(SdkBufferPoolOffset(image.bytes, image.Function({0xf9400c00, Ret})) == 0);
    CHECK(SdkBufferPoolOffset(image.bytes, image.Function({0xf9400800, 0})) == 0);
    CHECK(SdkBufferPoolOffset(image.bytes, IMAGE_SIZE - 4) == 0);
}

Image NullForZeroSdk() {
    return MakeImage({SxtwX8W1, SxtwX9W2, CmpW1Zero, OrrX8X8X9Lsl20, CselX0XzrX8Eq, Ret});
}

Image PlainSdk() {
    return MakeImage({SxtwX8W1, SxtwX9W2, OrrX0X8X9Lsl20, Ret});
}

}

TEST_CASE("nvn sdk implementation table: found by its DLSS accessors, entries by name",
          "[nvn][sdkimpl]") {
    const Image image = NullForZeroSdk();
    const std::vector<u64> tables = FindSdkImplTables(image.bytes, image.names);
    REQUIRE(tables == std::vector<u64>{TABLE});
    const auto handle =
        SdkImplOffset(image.bytes, image.names, tables, "nvnDeviceGetTextureHandle");
    REQUIRE(handle.has_value());
    CHECK(SdkImageWord(image.bytes, *handle) == SxtwX8W1);
    CHECK(!SdkImplOffset(image.bytes, image.names, tables, "nvnQueueSubmitCommands"));
    CHECK(!SdkImplOffset(image.bytes, image.names, {}, "nvnDeviceGetTextureHandle"));

    std::vector<std::string> unsorted = image.names;
    std::swap(unsorted[0], unsorted[1]);
    CHECK(FindSdkImplTables(image.bytes, unsorted).empty());
    Image broken = NullForZeroSdk();
    broken.Entry(TABLE, "nvnDlssNetworkBuilderGetFlags", CODE + 4);
    CHECK(FindSdkImplTables(broken.bytes, broken.names).empty());
}

TEST_CASE("nvn sdk implementation table: copies agree, tables that disagree give no entry",
          "[nvn][sdkimpl]") {
    constexpr u32 SECOND_TABLE = TABLE + 0x400;
    Image image = PlainSdk();
    const size_t table_bytes = 8 * image.names.size();
    std::copy_n(image.bytes.begin() + TABLE, table_bytes, image.bytes.begin() + SECOND_TABLE);
    std::vector<u64> tables = FindSdkImplTables(image.bytes, image.names);
    REQUIRE(tables == std::vector<u64>{TABLE, SECOND_TABLE});
    CHECK(SdkImplOffset(image.bytes, image.names, tables, "nvnDeviceGetImageHandle").has_value());
    image.Entry(SECOND_TABLE, "nvnDeviceGetImageHandle", CODE);
    tables = FindSdkImplTables(image.bytes, image.names);
    CHECK(!SdkImplOffset(image.bytes, image.names, tables, "nvnDeviceGetImageHandle"));
    CHECK(SdkImplOffset(image.bytes, image.names, tables, "nvnDeviceGetTextureHandle").has_value());
}

TEST_CASE("nvn sdk texture handle rule: only an SDK that tests the texture id nulls id 0",
          "[nvn][sdkimpl]") {
    const auto rule = [](const Image& image) {
        const std::vector<u64> tables = FindSdkImplTables(image.bytes, image.names);
        const auto handle =
            SdkImplOffset(image.bytes, image.names, tables, "nvnDeviceGetTextureHandle");
        REQUIRE(handle.has_value());
        return SdkTextureHandleNullForTextureZero(image.bytes, *handle);
    };
    CHECK(rule(NullForZeroSdk()));
    CHECK_FALSE(rule(PlainSdk()));
    CHECK(rule(MakeImage({SxtwX8W1, SxtwX9W2, CmpW1Zero, OrrX8X8X9Lsl20, CselX0X8XzrNe, Ret})));
    CHECK_FALSE(rule(MakeImage({SxtwX8W1, SxtwX9W2, CmpW1Zero, OrrX0X8X9Lsl20, Ret})));
    CHECK_FALSE(rule(MakeImage({SxtwX8W1, SxtwX9W2, OrrX8X8X9Lsl20, CselX0XzrX8Eq, Ret})));
    CHECK_FALSE(rule(MakeImage({SxtwX8W1, SxtwX9W2, CmpW1Zero, OrrX8X8X9Lsl20, CselX0XzrX8Eq,
                                SxtwX8W1, SxtwX8W1, SxtwX8W1, Ret})));
}
