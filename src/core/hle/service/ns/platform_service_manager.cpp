// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2018 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <cstring>
#include <span>
#include <vector>
#include <boost/container/static_vector.hpp>

#include "common/assert.h"
#include "common/common_types.h"
#include "common/logging.h"
#include "common/swap.h"
#include "core/core.h"
#include "core/file_sys/content_archive.h"
#include "core/file_sys/nca_metadata.h"
#include "core/file_sys/registered_cache.h"
#include "core/file_sys/romfs.h"
#include "core/file_sys/system_archive/system_archive.h"
#include "core/hle/kernel/k_shared_memory.h"
#include "core/hle/kernel/k_process.h"
#include "core/hle/kernel/k_transfer_memory.h"
#include "core/hle/kernel/svc_results.h"
#include "core/memory.h"
#include "core/hle/kernel/kernel.h"
#include "core/hle/service/cmif_serialization.h"
#include "common/alignment.h"
#include "core/hle/service/filesystem/filesystem.h"
#include "core/hle/service/ipc_helpers.h"
#include "core/hle/service/ns/font_merge.h"
#include "core/hle/service/ns/platform_service_manager.h"

namespace Service::NS {

struct FontRegion {
    u32 offset;
    u32 size;
};

[[maybe_unused]] constexpr VAddr SHARED_FONT_MEM_VADDR{0x00000009d3016000ULL};
constexpr u32 EXPECTED_RESULT{0x7f9a0218};
constexpr u32 EXPECTED_MAGIC{0x36f81a1e};
constexpr u64 SHARED_FONT_MEM_SIZE{0x1100000};
constexpr FontRegion EMPTY_REGION{0, 0};

constexpr std::array<u32, 24> BUTTON_GLYPHS{
    0xE0A0, 0xE0A1, 0xE0A2, 0xE0A3, 0xE0A4, 0xE0A5, 0xE0A6, 0xE0A7, 0xE0A8, 0xE0A9, 0xE0B3, 0xE0B4,
    0xE0E0, 0xE0E1, 0xE0E2, 0xE0E3, 0xE0E4, 0xE0E5, 0xE0E6, 0xE0E7, 0xE0E8, 0xE0E9, 0xE0EF, 0xE0F0,
};

static void DecryptSharedFont(const std::span<u32 const> input, std::span<u8> output, std::size_t& offset) {
    ASSERT(offset + (input.size() * sizeof(u32)) < SHARED_FONT_MEM_SIZE && "Shared fonts exceeds 17mb!");
    ASSERT(input[0] == EXPECTED_MAGIC && "Failed to derive key, unexpected magic number");
    const u32 KEY = input[0] ^ EXPECTED_RESULT;
    std::vector<u32> transformed_font(input.size());
    std::transform(input.begin(), input.end(), transformed_font.begin(), [&KEY](u32 font_data) { return Common::swap32(font_data ^ KEY); });
    transformed_font[1] = Common::swap32(transformed_font[1]) ^ KEY;
    std::memcpy(output.data() + offset, transformed_font.data(), transformed_font.size() * sizeof(u32));
    offset += transformed_font.size() * sizeof(u32);
}

void DecryptSharedFontToTTF(const std::vector<u32>& input, std::vector<u8>& output) {
    ASSERT_MSG(input[0] == EXPECTED_MAGIC, "Failed to derive key, unexpected magic number");
    if (input.size() < 2) {
        LOG_ERROR(Service_NS, "Input font is empty");
        return;
    }
    const u32 KEY = input[0] ^ EXPECTED_RESULT;
    std::vector<u32> transformed_font(input.size());
    std::transform(input.begin(), input.end(), transformed_font.begin(), [&KEY](u32 font_data) { return Common::swap32(font_data ^ KEY); });
    std::memcpy(output.data(), transformed_font.data() + 2, (transformed_font.size() - 2) * sizeof(u32));
}

void EncryptSharedFont(const std::vector<u32>& input, std::vector<u8>& output, std::size_t& offset) {
    ASSERT(offset + (input.size() * sizeof(u32)) < SHARED_FONT_MEM_SIZE && "Shared fonts exceeds 17mb!");
    const auto key = Common::swap32(EXPECTED_RESULT ^ EXPECTED_MAGIC);
    std::vector<u32> transformed_font(input.size() + 2);
    transformed_font[0] = Common::swap32(EXPECTED_MAGIC);
    transformed_font[1] = Common::swap32(static_cast<u32>(input.size() * sizeof(u32))) ^ key;
    std::transform(input.begin(), input.end(), transformed_font.begin() + 2, [key](u32 in) { return in ^ key; });
    std::memcpy(output.data() + offset, transformed_font.data(), transformed_font.size() * sizeof(u32));
    offset += transformed_font.size() * sizeof(u32);
}

class INx2FontService final : public ServiceFramework<INx2FontService> {
public:
    explicit INx2FontService(Core::System& system_, Kernel::KTransferMemory* memory_,
                             std::vector<FontRegion> regions_)
        : ServiceFramework{system_, "nx2:pl:font"}, memory{memory_}, regions{std::move(regions_)} {
        memory->Open(kernel);
        static const FunctionInfo functions[] = {
            {0, &INx2FontService::GetFontData, "GetFontData"},
            {1, &INx2FontService::GetFontDataSet, "GetFontDataSet"},
        };
        RegisterHandlers(functions);
    }

    ~INx2FontService() override {
        memory->Close(kernel);
    }

private:
    struct Descriptor {
        u32_le flags;
        u32_le offset;
        u32_le size;
    };
    static_assert(sizeof(Descriptor) == 12);

    void GetFontData(HLERequestContext& ctx) {
        IPC::RequestParser rp{ctx};
        const u32 type = rp.Pop<u32>() & 0xff;
        const bool found = type < regions.size() && regions[type].size != 0;
        const FontRegion region = found ? regions[type] : EMPTY_REGION;
        LOG_INFO(Service_NS, "Switch 2 font type {}: found {}, offset {:#x}, size {:#x}",
                 type, found, region.offset, region.size);
        IPC::ResponseBuilder rb{ctx, 6};
        rb.Push(ResultSuccess);
        rb.Push<u32>(found ? 1 : 0);
        rb.Push<u32>(0);
        rb.Push<u32>(region.offset);
        rb.Push<u32>(region.size);
    }

    void GetFontDataSet(HLERequestContext& ctx) {
        const auto types = ctx.CanReadBuffer() ? ctx.ReadBuffer() : std::span<const u8>{};
        const auto capacity = ctx.CanWriteBuffer() ? ctx.GetWriteBufferNumElements<Descriptor>() : 0;
        std::vector<Descriptor> descriptors;
        for (const auto type : types) {
            if (descriptors.size() == capacity) {
                break;
            }
            if (type < regions.size() && regions[type].size != 0) {
                descriptors.push_back({0, regions[type].offset, regions[type].size});
            }
        }
        if (!descriptors.empty()) {
            ctx.WriteBuffer(descriptors);
        }
        LOG_INFO(Service_NS, "Switch 2 font set: {} requested, {} available", types.size(),
                 descriptors.size());
        IPC::ResponseBuilder rb{ctx, 4};
        rb.Push(ResultSuccess);
        rb.Push<u32>(descriptors.empty() ? 0 : 1);
        rb.Push<u32>(static_cast<u32>(descriptors.size()));
    }

    Kernel::KTransferMemory* memory;
    std::vector<FontRegion> regions;
};

struct IPlatformServiceManager::Impl {
    const FontRegion& GetSharedFontRegion(std::size_t index) const {
        return index < shared_font_regions.size() ? shared_font_regions[index] : EMPTY_REGION;
    }
    boost::container::static_vector<FontRegion, 8> shared_font_regions;
    boost::container::static_vector<FontRegion, 8> builtin_font_regions;
    boost::container::static_vector<u32, 8> builtin_font_sources;
    std::vector<u8> builtin_standard_font;
    u32 builtin_font_memory_size{};
    Kernel::KSharedMemory* builtin_font_memory{};
    std::array<u8, SHARED_FONT_MEM_SIZE> shared_font;
};

IPlatformServiceManager::IPlatformServiceManager(Core::System& system_, const char* service_name_)
    : ServiceFramework{system_, service_name_}, impl{std::make_unique<Impl>()} {
    // clang-format off
    static const FunctionInfo functions[] = {
        {0, D<&IPlatformServiceManager::RequestLoad>, "RequestLoad"},
        {1, D<&IPlatformServiceManager::GetLoadState>, "GetLoadState"},
        {2, D<&IPlatformServiceManager::GetSize>, "GetSize"},
        {3, D<&IPlatformServiceManager::GetSharedMemoryAddressOffset>, "GetSharedMemoryAddressOffset"},
        {4, D<&IPlatformServiceManager::GetSharedMemoryNativeHandle>, "GetSharedMemoryNativeHandle"},
        {5, D<&IPlatformServiceManager::GetSharedFontInOrderOfPriority>, "GetSharedFontInOrderOfPriority"},
        {6, D<&IPlatformServiceManager::GetSharedFontInOrderOfPriority>, "GetSharedFontInOrderOfPriorityForSystem"},
        {100, nullptr, "RequestApplicationFunctionAuthorization"},
        {101, nullptr, "RequestApplicationFunctionAuthorizationByProcessId"},
        {102, nullptr, "RequestApplicationFunctionAuthorizationByApplicationId"},
        {103, nullptr, "RefreshApplicationFunctionBlackListDebugRecord"},
        {104, nullptr, "RequestApplicationFunctionAuthorizationByProgramId"},
        {105, nullptr, "GetFunctionBlackListSystemVersionToAuthorize"},
        {106, nullptr, "GetFunctionBlackListVersion"},
        {1000, nullptr, "LoadNgWordDataForPlatformRegionChina"},
        {1001, nullptr, "GetNgWordDataSizeForPlatformRegionChina"},
        {2100, &IPlatformServiceManager::RequestLoadNxFont, "RequestLoadNxFont"},
        {2000, &IPlatformServiceManager::GetBuiltInFontSharedMemory, "GetBuiltInFontSharedMemory (Switch 2)"},
        {2010, &IPlatformServiceManager::GetBuiltInFontData, "GetBuiltInFontData (Switch 2)"},
        {2020, &IPlatformServiceManager::GetBuiltInFontDataSet, "GetBuiltInFontDataSet (Switch 2)"},
    };
    // clang-format on
    RegisterHandlers(functions);

    auto& fsc = system.GetFileSystemController();

    const auto* nand = fsc.GetSystemNANDContents();
    std::size_t offset = 0;
    std::array<FontRegion, SHARED_FONTS.size()> type_regions{};
    for (size_t font_index = 0; font_index < SHARED_FONTS.size(); ++font_index) {
        const auto& font = SHARED_FONTS[font_index];
        FileSys::VirtualFile romfs;
        const auto nca =
            nand->GetEntry(static_cast<u64>(font.first), FileSys::ContentRecordType::Data);
        if (nca) {
            romfs = nca->GetRomFS();
        }

        if (!romfs) {
            romfs = FileSys::SystemArchive::SynthesizeSystemArchive(static_cast<u64>(font.first));
        }

        if (!romfs) {
            LOG_ERROR(Service_NS, "Failed to find or synthesize {:016X}! Skipping", font.first);
            continue;
        }

        const auto extracted_romfs = FileSys::ExtractRomFS(romfs);
        if (!extracted_romfs) {
            LOG_ERROR(Service_NS, "Failed to extract RomFS for {:016X}! Skipping", font.first);
            continue;
        }
        const auto font_fp = extracted_romfs->GetFile(font.second);
        if (!font_fp) {
            LOG_ERROR(Service_NS, "{:016X} has no file \"{}\"! Skipping", font.first, font.second);
            continue;
        }
        std::vector<u32> font_data_u32(font_fp->GetSize() / sizeof(u32));
        font_fp->ReadBytes<u32>(font_data_u32.data(), font_fp->GetSize());
        std::transform(font_data_u32.begin(), font_data_u32.end(), font_data_u32.begin(),
                       Common::swap32);
        const FontRegion region{u32(offset + 8), u32((font_data_u32.size() * sizeof(u32)) - 8)};
        DecryptSharedFont(font_data_u32, impl->shared_font, offset);
        impl->shared_font_regions.push_back(region);
        type_regions[font_index] = region;
    }

    constexpr size_t standard_type = static_cast<size_t>(SharedFontType::JapanUSEuropeStandard);
    constexpr size_t extension_type = static_cast<size_t>(SharedFontType::NintendoExtended);
    if (type_regions[standard_type].size != 0 && type_regions[extension_type].size != 0) {
        const auto font_data = [&](const FontRegion& region) {
            return std::span<const u8>{impl->shared_font.data() + region.offset, region.size};
        };
        impl->builtin_standard_font = MergeGlyphs(font_data(type_regions[standard_type]),
                                                  font_data(type_regions[extension_type]),
                                                  BUTTON_GLYPHS);
    }

    u32 builtin_offset = 0;
    for (size_t type_index = 0; type_index < type_regions.size(); ++type_index) {
        const auto& region = type_regions[type_index];
        const u32 size = type_index == standard_type && !impl->builtin_standard_font.empty()
                             ? static_cast<u32>(impl->builtin_standard_font.size())
                             : region.size;
        impl->builtin_font_sources.push_back(region.offset);
        impl->builtin_font_regions.push_back({builtin_offset, size});
        builtin_offset = Common::AlignUp(builtin_offset + size, 0x1000);
    }
    impl->builtin_font_memory_size = std::max<u32>(builtin_offset, 0x1000);
}

void IPlatformServiceManager::RequestLoadNxFont(HLERequestContext& ctx) {
    IPC::RequestParser rp{ctx};
    const u32 flags = rp.Pop<u32>();
    const u32 requested_size = rp.Pop<u32>();
    auto transfer_object = ctx.GetObjectFromHandle<Kernel::KTransferMemory>(ctx.GetCopyHandle(0));
    auto* const transfer = transfer_object.GetPointerUnsafe();
    if (!transfer || !transfer->GetOwner()) {
        IPC::ResponseBuilder rb{ctx, 2};
        rb.Push(Kernel::ResultInvalidHandle);
        return;
    }
    if (requested_size > transfer->GetSize() || requested_size < impl->builtin_font_memory_size) {
        LOG_ERROR(Service_NS, "Font transfer memory too small: requested {:#x}, transfer {:#x}, fonts {:#x}",
                  requested_size, transfer->GetSize(), impl->builtin_font_memory_size);
        IPC::ResponseBuilder rb{ctx, 2};
        rb.Push(Kernel::ResultInvalidSize);
        return;
    }
    LOG_INFO(Service_NS, "Loading Switch 2 Nx fonts into transfer memory: flags {:#x}, size {:#x}",
             flags, requested_size);
    auto& memory = transfer->GetOwner()->GetMemory();
    const auto address = transfer->GetSourceAddress();
    for (size_t i = 0; i < impl->builtin_font_regions.size(); ++i) {
        const auto& region = impl->builtin_font_regions[i];
        if (region.size != 0) {
            memory.WriteBlock(address + region.offset,
                              impl->shared_font.data() + impl->builtin_font_sources[i], region.size);
        }
    }
    std::vector<FontRegion> regions{impl->builtin_font_regions.begin(),
                                    impl->builtin_font_regions.end()};
    IPC::ResponseBuilder rb{ctx, 2, 0, 1};
    rb.Push(ResultSuccess);
    rb.PushIpcInterface<INx2FontService>(ctx, system, transfer, std::move(regions));
}

void IPlatformServiceManager::GetBuiltInFontSharedMemory(HLERequestContext& ctx) {
    LOG_WARNING(Service_NS, "(STUBBED) Switch 2 GetBuiltInFontSharedMemory, {:#x} bytes",
                impl->builtin_font_memory_size);
    if (impl->builtin_font_memory == nullptr) {
        auto* const memory = Kernel::KSharedMemory::Create(kernel);
        if (const Result result = memory->Initialize(kernel, system.DeviceMemory(), nullptr,
                                                     Kernel::Svc::MemoryPermission::None,
                                                     Kernel::Svc::MemoryPermission::Read,
                                                     impl->builtin_font_memory_size);
            result.IsError()) {
            LOG_ERROR(Service_NS, "Failed to make {:#x} bytes of built-in font memory: {:#x}",
                      impl->builtin_font_memory_size, result.raw);
            memory->Close(kernel);
            IPC::ResponseBuilder rb{ctx, 2};
            rb.Push(result);
            return;
        }
        Kernel::KSharedMemory::Register(kernel, memory);
        u8* const data = memory->GetPointer();
        std::memset(data, 0, impl->builtin_font_memory_size);
        for (size_t i = 0; i < impl->builtin_font_regions.size(); ++i) {
            const u8* source = impl->shared_font.data() + impl->builtin_font_sources[i];
            if (i == static_cast<size_t>(SharedFontType::JapanUSEuropeStandard) &&
                !impl->builtin_standard_font.empty()) {
                source = impl->builtin_standard_font.data();
            }
            std::memcpy(data + impl->builtin_font_regions[i].offset, source,
                        impl->builtin_font_regions[i].size);
        }
        impl->builtin_font_memory = memory;
    }
    IPC::ResponseBuilder rb{ctx, 3, 1};
    rb.Push(ResultSuccess);
    rb.Push<u32>(impl->builtin_font_memory_size);
    rb.PushCopyObjects(ctx, *impl->builtin_font_memory);
}

void IPlatformServiceManager::GetBuiltInFontData(HLERequestContext& ctx) {
    IPC::RequestParser rp{ctx};
    const u32 args = rp.Pop<u32>();
    const u32 type = args & 0xff;
    const bool flag = ((args >> 8) & 1) != 0;
    const auto& regions = impl->builtin_font_regions;
    const bool found = type < regions.size() && regions[type].size != 0;
    const FontRegion region = found ? regions[type] : EMPTY_REGION;
    LOG_WARNING(Service_NS, "(STUBBED) Switch 2 GetBuiltInFontData type={} flag={} -> offset={:#x} size={:#x}",
                type, flag, region.offset, region.size);
    IPC::ResponseBuilder rb{ctx, 2 + 6};
    rb.Push(ResultSuccess);
    rb.Push<u32>(found ? 1 : 0);
    rb.Push<u32>(0);
    rb.Push<u32>(region.offset);
    rb.Push<u32>(region.size);
    rb.Push<u32>(0);
    rb.Push<u32>(0);
}

void IPlatformServiceManager::GetBuiltInFontDataSet(HLERequestContext& ctx) {
    struct Descriptor {
        u32_le flags;
        u32_le offset;
        u32_le size;
    };
    static_assert(sizeof(Descriptor) == 12);
    const auto all_types = ctx.ReadBuffer();
    const auto types = all_types.first((std::min<std::size_t>)(all_types.size(), 6));
    const auto capacity = std::min<std::size_t>(6, ctx.GetWriteBufferSize() / sizeof(Descriptor));
    const auto& regions = impl->builtin_font_regions;
    std::vector<Descriptor> descriptors;
    for (const u8 type : types) {
        if (descriptors.size() == capacity) {
            break;
        }
        if (type < regions.size() && regions[type].size != 0) {
            descriptors.push_back({0, regions[type].offset, regions[type].size});
        }
    }
    if (!descriptors.empty()) {
        ctx.WriteBuffer(descriptors);
    }
    LOG_DEBUG(Service_NS, "Switch 2 GetBuiltInFontDataSet: {} types requested, {} found",
              types.size(), descriptors.size());
    IPC::ResponseBuilder rb{ctx, 4};
    rb.Push(ResultSuccess);
    rb.Push<u32>(descriptors.empty() ? 0 : 1);
    rb.Push<u32>(static_cast<u32>(descriptors.size()));
}

IPlatformServiceManager::~IPlatformServiceManager() {
    if (impl->builtin_font_memory != nullptr) {
        impl->builtin_font_memory->Close(kernel);
    }
}

Result IPlatformServiceManager::RequestLoad(SharedFontType type) {
    LOG_DEBUG(Service_NS, "called, shared_font_type={}", type);
    R_SUCCEED();
}

Result IPlatformServiceManager::GetLoadState(Out<LoadState> out_load_state, SharedFontType type) {
    LOG_DEBUG(Service_NS, "called, shared_font_type={}", type);
    *out_load_state = LoadState::Loaded;
    R_SUCCEED();
}

Result IPlatformServiceManager::GetSize(Out<u32> out_size, SharedFontType type) {
    LOG_DEBUG(Service_NS, "called, shared_font_type={}", type);
    *out_size = impl->GetSharedFontRegion(static_cast<size_t>(type)).size;
    R_SUCCEED();
}

Result IPlatformServiceManager::GetSharedMemoryAddressOffset(Out<u32> out_shared_memory_offset,
                                                             SharedFontType type) {
    LOG_DEBUG(Service_NS, "called, shared_font_type={}", type);
    *out_shared_memory_offset = impl->GetSharedFontRegion(static_cast<size_t>(type)).offset;
    R_SUCCEED();
}

Result IPlatformServiceManager::GetSharedMemoryNativeHandle(OutCopyHandle<Kernel::KSharedMemory> out_shared_memory_native_handle) {
    LOG_DEBUG(Service_NS, "called");

    std::memcpy(kernel.GetFontSharedMem().GetPointer(), impl->shared_font.data(), impl->shared_font.size());

    *out_shared_memory_native_handle = &kernel.GetFontSharedMem();
    R_SUCCEED();
}

Result IPlatformServiceManager::GetSharedFontInOrderOfPriority(
    OutArray<u32, BufferAttr_HipcMapAlias> out_font_codes,
    OutArray<u32, BufferAttr_HipcMapAlias> out_font_offsets,
    OutArray<u32, BufferAttr_HipcMapAlias> out_font_sizes, Out<bool> out_fonts_are_loaded,
    Out<u32> out_font_count, Set::LanguageCode language_code) {
    LOG_DEBUG(Service_NS, "called, language_code={:#x}", language_code);

    constexpr size_t MaxElementCount = 6;

    const auto max_size = (std::min)({MaxElementCount, out_font_codes.size(), out_font_offsets.size(),
                                    out_font_sizes.size(), impl->shared_font_regions.size()});

    for (size_t i = 0; i < max_size; i++) {
        auto& region = impl->GetSharedFontRegion(i);

        out_font_codes[i] = static_cast<u32>(i);
        out_font_offsets[i] = region.offset;
        out_font_sizes[i] = region.size;
    }

    *out_fonts_are_loaded = true;
    *out_font_count = static_cast<u32>(max_size);
    R_SUCCEED();
}

}
