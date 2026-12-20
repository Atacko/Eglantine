// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include "video_core/renderer_vulkan/nvn/nvn_draw_resources.h"
#include "video_core/renderer_vulkan/nvn/nvn_impl.h"

namespace Vulkan::Nvn {

struct DrawPlan {
    struct ImageUse {
        Storage* storage;
        VkImageLayout layout;
        bool needs_contents{false};
        bool skip{false};
        bool sample_only{false};
        bool write{false};
        bool write_only{false};
        bool will_overwrite{false};
        bool is_storage_image{false};
        bool view_format_needs_unrestricted{false};
        bool needs_upgrade_storage{false};
        bool needs_upgrade_formats{false};
        VkFormat view_format{VK_FORMAT_UNDEFINED};
        bool layout_only{false};
        bool from_bindless_prime{false};

        [[nodiscard]] bool ReadNeedsTracking() const noexcept {
            return is_storage_image || layout == VK_IMAGE_LAYOUT_GENERAL;
        }
    };
    struct RangeUse {
        static constexpr u32 NO_INFO = ~u32{0};
        Pool* pool;
        u64 offset;
        u64 size;
        bool write;
        bool shadowable{false};
        u32 info_index{NO_INFO};
        bool redirected{false};
        bool creates_mirror{false};
        bool direct_imported{false};
        u8 shadow_index{0xFF};
    };
    struct ImageBinding {
        u32 index;
        u32 use_index;
        Texture* texture;
        ViewKey key;
        VkImageViewType dummy_type;
        bool is_image;
        bool scratch;
    };
    struct ImageDiagnostic {
        size_t binding;
        std::shared_ptr<Texture> game_texture{};
        u32 stage{};
        u32 slot{};
        u64 sampler_serial{};
        u32 texture_id{};
    };
    struct FeedbackCopy {
        std::shared_ptr<Storage> source;
        std::shared_ptr<Storage> scratch;
        std::shared_ptr<Texture> scratch_texture;
        u32 level;
        u32 levels;
        u32 layer;
        u32 layers;
        u32 retype_layers{0};
        bool retype_row{false};
    };
    struct UniformCopy {
        VkBuffer src;
        u64 src_offset;
        VkBuffer dst;
        u64 dst_offset;
        u64 size;
    };
    InFlight* flight{};
    std::vector<std::shared_ptr<Storage>> retained;
    std::vector<ImageUse> images;
    u64 image_mask{};
    std::vector<RangeUse> ranges;
    std::vector<ImageBinding> bindings;
    std::vector<ImageDiagnostic> diagnostics;
    std::vector<FeedbackCopy> feedback;
    std::vector<UniformCopy> uniform_copies;
    VkDescriptorSet set{VK_NULL_HANDLE};
    bool graphics{true};
    bool read_only_depth{};
    bool raw_global{false};
    bool shadow_candidates{false};
    bool raw_global_writes{false};
    bool raw_stores_written_through{false};
    bool image_writes{false};
    bool buffer_writes{};
    bool mirror_ranges{};
    bool tracked_images{};
    bool flush_inline{false};
    bool images_resolved{};
    Rescale::Words rescale_words;

    void Clear() {
        flight = nullptr;
        retained.clear();
        images.clear();
        image_mask = 0;
        ranges.clear();
        bindings.clear();
        diagnostics.clear();
        feedback.clear();
        uniform_copies.clear();
        set = VK_NULL_HANDLE;
        read_only_depth = false;
        raw_global_writes = false;
        raw_stores_written_through = false;
        raw_global = false;
        shadow_candidates = false;
        image_writes = false;
        buffer_writes = false;
        mirror_ranges = false;
        tracked_images = false;
        flush_inline = false;
        images_resolved = false;
        rescale_words.Clear();
    }
    u32 UseImage(const std::shared_ptr<Storage>& storage, VkImageLayout layout,
                  bool sample_only = false, bool write = false, bool write_only_image = false,
                  bool is_storage_img = false, VkFormat view_fmt = VK_FORMAT_UNDEFINED,
                  bool layout_only = false, bool from_bindless_prime = false) {
        image_writes |= write;
        tracked_images |= is_storage_img || layout == VK_IMAGE_LAYOUT_GENERAL;
        const u64 bit = u64{1} << ((reinterpret_cast<uintptr_t>(storage.get()) >> 6) & 63);
        if (image_mask & bit) {
            for (u32 i = 0; i < images.size(); ++i) {
                ImageUse& use = images[i];
                if (use.storage == storage.get()) {
                    if (use.layout != layout) {
                        images_resolved = false;
                        use.layout = VK_IMAGE_LAYOUT_GENERAL;
                        tracked_images = true;
                    }
                    use.sample_only = use.sample_only && sample_only;
                    use.write |= write;
                    use.write_only = use.write_only && write_only_image;
                    use.is_storage_image |= is_storage_img;
                    use.layout_only &= layout_only;
                    use.from_bindless_prime &= from_bindless_prime;
                    if (view_fmt != VK_FORMAT_UNDEFINED) {
                        if (use.view_format == VK_FORMAT_UNDEFINED) {
                            use.view_format = view_fmt;
                        } else if (view_fmt != use.view_format &&
                                   !storage->FormatListAllows(view_fmt)) {
                            use.view_format_needs_unrestricted = true;
                        }
                    }
                    return i;
                }
            }
        }
        image_mask |= bit;
        if (flight) {
            flight->RetainStorage(storage);
        } else {
            retained.push_back(storage);
        }
        images.push_back({
            .storage = storage.get(),
            .layout = layout,
            .sample_only = sample_only,
            .write = write,
            .write_only = write_only_image,
            .is_storage_image = is_storage_img,
            .view_format = view_fmt,
            .layout_only = layout_only,
            .from_bindless_prime = from_bindless_prime,
        });
        return static_cast<u32>(images.size() - 1);
    }
    void UseRange(Pool* pool, u64 offset, u64 size, bool write, u32 info_index = RangeUse::NO_INFO,
                  bool shadowable = false, bool creates_mirror = false,
                  bool direct_imported = false) {
        if (pool != nullptr) {
            buffer_writes |= write;
            mirror_ranges |= !direct_imported && pool->backing == Pool::Backing::Mirror;
            ranges.push_back({pool, offset, size, write, shadowable, info_index, false,
                              creates_mirror, direct_imported});
        }
    }
};

}
