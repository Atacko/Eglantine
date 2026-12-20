// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: 2023 yuzu Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <atomic>
#include <deque>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include "video_core/page_filter.h"
#include "common/container/unordered_map.h"
#include "common/container/unordered_set.h"
#include <vector>
#include <boost/container/small_vector.hpp>
#include <boost/container/static_vector.hpp>
#include <queue>

#include "common/common_types.h"
#include "common/spin_recursive_mutex.h"
#include "common/hash.h"
#include "common/literals.h"
#include "common/lru_cache.h"
#include <ranges>
#include "common/scratch_buffer.h"
#include "common/slot_vector.h"
#include "video_core/texture_cache/pending_download.h"
#include "common/thread_worker.h"
#include "video_core/compatible_formats.h"
#include "video_core/control/channel_state_cache.h"
#include "video_core/delayed_destruction_ring.h"
#include "video_core/engines/fermi_2d.h"
#include "video_core/game_dlss_status.h"
#include "video_core/surface.h"
#include "video_core/texture_cache/descriptor_table.h"
#include "video_core/texture_cache/image_base.h"
#include "video_core/texture_cache/image_info.h"
#include "video_core/texture_cache/image_view_base.h"
#include "video_core/texture_cache/render_targets.h"
#include "video_core/texture_cache/types.h"
#include "video_core/texture_cache/util.h"
#include "video_core/textures/texture.h"

namespace Tegra {
namespace Control {
struct ChannelState;
}
}

namespace VideoCommon {

enum class DepthFeedback { None, Capture, Reuse };

inline thread_local std::optional<VideoCore::Surface::PixelFormat> g_blit_source_format;

using Tegra::Texture::TICEntry;
using Tegra::Texture::TSCEntry;
using VideoCore::Surface::PixelFormat;
using namespace Common::Literals;

inline constexpr u32 MinFeedbackRegionWidth = 4096;

struct ImageViewInOut {
    u32 index{};
    bool blacklist{};
    ImageViewId id{};
};

struct SampledBindingInput {
    GPUVAddr address;
    GPUVAddr buffer_address;
    u32 value;
    u8 stage;
    u8 slot;
};

struct SampledBindingMemo {
    struct Entry {
        const u8* handle;
        const u8* texture;
        const u8* sampler;
        TICEntry tic;
        TSCEntry tsc;
        SampledBindingInput input;
        ImageViewInOut view;
        SamplerId sampler_id;
        u32 tic_index{};
        u32 sampler_index{};
    };

    std::vector<Entry> entries;
    size_t channel{};
    size_t memory_id{};
    GPUVAddr syncpoint_shim{};
    u64 map_serial{};
    u64 image_generation{};
    u64 sampler_generation{};
    bool linked_sampler{};
};

struct AsyncDecodeContext {
    ImageId image_id;
    Common::ScratchBuffer<u8> decoded_data;
    boost::container::small_vector<BufferImageCopy, 16> copies;
    std::mutex mutex;
    std::atomic_bool complete;
    bool cancelled{};
};

using TextureCacheGPUMap = ::Common::unordered_map<u64, std::vector<ImageId>, Common::IdentityHash<u64>>;

class TextureCacheChannelInfo : public ChannelInfo {
public:
    TextureCacheChannelInfo() = delete;
    TextureCacheChannelInfo(Tegra::Control::ChannelState& state) noexcept;
    TextureCacheChannelInfo(const TextureCacheChannelInfo& state) = delete;
    TextureCacheChannelInfo& operator=(const TextureCacheChannelInfo&) = delete;

    DescriptorTable<TICEntry, ImageViewId> graphics_image_table;
    DescriptorTable<TSCEntry, SamplerId> graphics_sampler_table;
    DescriptorTable<TICEntry, ImageViewId> compute_image_table;
    DescriptorTable<TSCEntry, SamplerId> compute_sampler_table;

    std::unordered_map<TICEntry, ImageViewId> image_views;
    std::unordered_map<TSCEntry, SamplerId> samplers;

    struct ValidImageEntry {
        std::array<u64, 4> raw{};
        size_t memory_id{};
        u64 map_serial{};
        bool valid{};
    };
    std::array<ValidImageEntry, 64> valid_image_entries{};
    struct ResolvedImageEntry {
        std::array<u64, 4> raw{};
        size_t memory_id{};
        u64 map_serial{};
        ImageViewId id{};
    };
    std::array<ResolvedImageEntry, 256> resolved_image_entries{};

    TextureCacheGPUMap* gpu_page_table = nullptr;
    TextureCacheGPUMap* sparse_page_table = nullptr;
};

template <class P>
class TextureCache : public VideoCommon::ChannelSetupCaches<TextureCacheChannelInfo> {
    static constexpr u64 YUZU_PAGEBITS = 20;

    static constexpr bool ENABLE_VALIDATION = P::ENABLE_VALIDATION;
    static constexpr bool FRAMEBUFFER_BLITS = P::FRAMEBUFFER_BLITS;
    static constexpr bool HAS_EMULATED_COPIES = P::HAS_EMULATED_COPIES;
    static constexpr bool HAS_DEVICE_MEMORY_INFO = P::HAS_DEVICE_MEMORY_INFO;
    static constexpr bool IMPLEMENTS_ASYNC_DOWNLOADS = P::IMPLEMENTS_ASYNC_DOWNLOADS;

    static constexpr size_t UNSET_CHANNEL{(std::numeric_limits<size_t>::max)()};

#ifdef YUZU_LEGACY
    static constexpr s64 TARGET_THRESHOLD = 3_GiB;
#else
    static constexpr s64 TARGET_THRESHOLD = 4_GiB;
#endif

    u64 gc_deletes{};
    u64 gc_costly_deletes{};
    u64 gc_download_deletes{};
    u64 stale_deletes{};
    u64 stale_upload_skips{};
    u64 async_decodes_queued{};
    u64 images_created{};
    u64 images_uploaded{};
    u64 uploaded_bytes{};
    u64 largest_upload{};
    u64 layer_uploads{};
    bool native_thresholds_applied{};
    u64 native_critical_memory{};
    u64 native_expected_memory{};
    u64 budget_check_frames{};
    u32 seen_pressure_events{};
    u64 pressure_margin{};
    u64 pressure_quiet_frames{};
    u64 slack_margin{};
    u64 astc_opaque_images{};
    u64 astc_alpha_images{};
    Common::ScratchBuffer<u8> astc_scan_buffer;
    u64 images_deleted{};
    std::map<u64, std::pair<u32, GPUVAddr>> created_shapes;
    std::unordered_map<GPUVAddr, u32> created_addresses;
    u64 creations_at_existing_address{};
    u64 creations_with_join{};
    u64 creations_with_gpu_join{};
    u64 creations_with_full_gpu_join{};
    bool debug_stats{};

    static constexpr s64 DEFAULT_EXPECTED_MEMORY = 1_GiB + 125_MiB;
    static constexpr s64 DEFAULT_CRITICAL_MEMORY = 1_GiB + 625_MiB;
    static constexpr u64 MaxCriticalMemory = 5_GiB;
    static constexpr size_t GC_EMERGENCY_COUNTS = 2;

    using Runtime = typename P::Runtime;
    using Image = typename P::Image;
    using ImageAlloc = typename P::ImageAlloc;
    using ImageView = typename P::ImageView;
    using Sampler = typename P::Sampler;
    using Framebuffer = typename P::Framebuffer;
    using AsyncBuffer = typename P::AsyncBuffer;
    using BufferType = typename P::BufferType;

    static constexpr u32 LayerUploadMinSize = 64U << 20;
    static constexpr size_t LargeScratchCapacity = 64U << 20;

    bool UploadInChunks(Image& image);

    [[nodiscard]] bool UploadsByLayer(const ImageBase& image) const noexcept;

    void MarkLayersWritten(Image& image, ImageId image_id, DAddr cpu_addr, size_t size);

    void MarkLayersRemapped(Image& image, GPUVAddr gpu_addr, size_t size);

    void MarkRangeWritten(Image& image, ImageId image_id, DAddr cpu_addr, size_t size);

    template <typename Func>
    void ForEachWrittenRange(Image& image, ImageId image_id, DAddr cpu_addr, size_t size,
                             Func&& func);

    void RefreshSparseTiles(Image& image);

    void RefreshUnmappedSparseTiles(Image& image, ImageId image_id);

    bool BindSparseTiles(Image& image, std::span<const LevelRect> rects);

    bool BackSparseTilesWhole(Image& image);

    bool UploadWrittenLayers(Image& image);

    void RefreshSparseLayers(Image& image);

    std::vector<u32> BindSparseLayers(Image& image, std::span<const u32> layers);

    void UploadLayers(Image& image, std::span<const u32> layers);

    struct PendingUnswizzle {
        ImageId image_id;
        VideoCommon::ImageInfo info;
        Tegra::MemoryManager* memory;
        size_t current_offset = 0;
        size_t total_size = 0;
        AsyncBuffer staging_buffer;
        size_t last_submitted_offset = 0;
        size_t bytes_per_slice;
        bool initialized = false;
    };

    struct BlitImages {
        ImageId dst_id;
        ImageId src_id;
        PixelFormat dst_format;
        PixelFormat src_format;
    };

public:
    VideoCommon::PageFilter page_filter;

    explicit TextureCache(Runtime&, Tegra::MaxwellDeviceMemoryManager&);

    void TickFrame();

    size_t InvalidateAstcTranscodes() requires requires(const Runtime& rt, const Image& image) {
        rt.CanFuseAstc(image);
    };

    [[nodiscard]] const ImageView& GetImageView(ImageViewId id) const noexcept;

    void FindBindlessDepthTextures(u32 max_id, std::vector<u32>& ids, std::vector<u64>& keys);

    void FindBindlessCompareSamplers(u32 max_id, std::vector<u32>& ids);

    [[nodiscard]] ImageViewId BindlessTextureView(u32 id);

    [[nodiscard]] SamplerId BindlessSampler(u32 id);

    [[nodiscard]] bool GraphicsSamplersLinked() const noexcept;

    [[nodiscard]] bool IsImageViewAlive(ImageViewId id) const noexcept {
        return slot_image_views.Contains(id);
    }

    [[nodiscard]] u64 FrameTick() const noexcept {
        return frame_tick;
    }

    [[nodiscard]] u64 GraphicsBindingGeneration() const noexcept;

    [[nodiscard]] std::pair<bool, bool> Nx2ViewWrittenState(ImageViewId id) const noexcept {
        if (id == NULL_IMAGE_VIEW_ID) {
            return {};
        }
        const auto& view = slot_image_views[id];
        if (view.IsBuffer() || !view.image_id) {
            return {};
        }
        const ImageBase& image = slot_images[view.image_id];
        const bool gpu_modified = True(image.flags & ImageFlagBits::GpuModified);
        return {gpu_modified,
                gpu_modified && image.modification_tick > frame_start_modification_tick};
    }

    [[nodiscard]] ImageView& GetImageView(ImageViewId id) noexcept;

    [[nodiscard]] ImageView& GetImageView(u32 index) noexcept;

    bool PublishComputeCollisionImage(u32 index);

    void MarkModification(ImageId id) noexcept;

    void FillImageViews(std::span<ImageViewInOut> views, bool compute, bool blacklist = true,
                        bool replace_feedback = true);
    bool ReuseSampledBindings(const SampledBindingMemo& memo, bool linked_sampler,
                              std::span<ImageViewInOut> views, std::span<SamplerId> samplers,
                              bool verify);
    void RememberSampledBindings(SampledBindingMemo& memo, bool linked_sampler,
                                 std::span<const SampledBindingInput> inputs,
                                 std::span<const ImageViewInOut> views,
                                 std::span<const SamplerId> samplers);
    void FinishReusedSampledBindings(std::span<ImageViewInOut> views);

    [[nodiscard]] bool FeedbackReplaced() const noexcept {
        return feedback_replaced;
    }

    void ReplaceAttachmentFeedbackViews(std::span<ImageViewInOut> views,
                                        DepthFeedback depth_feedback = DepthFeedback::None);

    void EndDepthFeedback() noexcept {
        depth_feedback_source = {};
    }

    void SetFeedbackDrawRegion(std::optional<Region2D> region) {
        feedback_draw_region = region;
    }

    void CheckFeedbackLoop(std::span<const ImageViewInOut> views);

    [[nodiscard]] bool SamplesRenderTarget(std::span<const ImageViewInOut> views);

    Sampler* GetSampler(u32 index, bool compute);

    SamplerId GetSamplerId(u32 index, bool compute);

    [[nodiscard]] const Sampler& GetSampler(SamplerId id) const noexcept;

    [[nodiscard]] Sampler& GetSampler(SamplerId id) noexcept;

    void SynchronizeDescriptors(bool compute);

    bool RescaleRenderTargets();

    void UpdateRenderTargets(bool is_clear);

    Framebuffer* GetFramebuffer(u8 color_slots = 0xff);

    [[nodiscard]] bool ColorTargetHasPriorFrameOutput() noexcept;
    [[nodiscard]] bool ColorTargetWrittenBeforeThisFrame() noexcept;

private:
    [[nodiscard]] bool ColorTargetWrittenBefore(bool require_uncleared) noexcept;

public:

    [[nodiscard]] const RenderTargets& GetRenderTargets() const noexcept {
        return render_targets;
    }

    [[nodiscard]] Image* GetDepthImage() noexcept {
        return rt_depth_image_id ? &slot_images[rt_depth_image_id] : nullptr;
    }

    void WriteMemory(DAddr cpu_addr, size_t size, std::string_view source = "unspecified");

    void DownloadMemory(DAddr cpu_addr, size_t size);

    std::optional<VideoCore::RasterizerDownloadArea> GetFlushArea(DAddr cpu_addr, u64 size);

    [[nodiscard]] bool HasPendingBufferDownload(DAddr cpu_addr, size_t size);

    void UnmapMemory(DAddr cpu_addr, size_t size);

    void UnmapGPUMemory(size_t as_id, GPUVAddr gpu_addr, size_t size);

    bool BlitImage(const Tegra::Engines::Fermi2D::Surface& dst,
                   const Tegra::Engines::Fermi2D::Surface& src,
                   const Tegra::Engines::Fermi2D::Config& copy);

    bool TemporalUpscale(const Tegra::Engines::Fermi2D::Surface& dst,
                         const Tegra::Engines::Fermi2D::Surface& src,
                         const Tegra::Engines::Fermi2D::Surface& motion_vectors,
                         const Tegra::Texture::TICEntry* depth, std::array<f32, 2> jitter,
                         std::array<f32, 2> motion_scale);

    bool CameraMotionUpscale(const Tegra::Engines::Fermi2D::Surface& dst,
                             const Tegra::Engines::Fermi2D::Surface& src,
                             const ImageInfo& depth_info, GPUVAddr depth_address,
                             std::array<u32, 2> render_size,
                             const std::array<f32, 16>& reprojection, std::array<f32, 2> jitter,
                             bool reset);

    std::optional<VideoCore::GameDlssProbe> ProbeGameDlssOutput(
        const Tegra::Engines::Fermi2D::Surface& dst, const Tegra::Engines::Fermi2D::Surface& src);

    [[nodiscard]] std::pair<ImageView*, bool> TryFindFramebufferImageView(
        const Tegra::FramebufferConfig& config, DAddr cpu_addr);

    [[nodiscard]] bool HasUncommittedFlushes() const noexcept;

    [[nodiscard]] bool HasAsyncFlushWork() const noexcept;

    [[nodiscard]] bool ShouldWaitAsyncFlushes() const noexcept;

    void CommitAsyncFlushes();

    void PopAsyncFlushes();

    [[nodiscard]] ImageId DmaImageId(const Tegra::DMA::ImageOperand& operand, bool is_upload);

    [[nodiscard]] std::pair<Image*, BufferImageCopy> DmaBufferImageCopy(
        const Tegra::DMA::ImageCopy& copy_info, const Tegra::DMA::BufferOperand& buffer_operand,
        const Tegra::DMA::ImageOperand& image_operand, ImageId image_id, bool modifies_image);

    void DownloadImageIntoBuffer(Image* image, BufferType buffer, size_t buffer_offset,
                                 std::span<const VideoCommon::BufferImageCopy> copies,
                                 GPUVAddr address = 0, size_t size = 0);

    [[nodiscard]] bool IsRegionGpuModified(DAddr addr, size_t size);
    bool PrepareBufferCopyToImage(GPUVAddr address, size_t size);

    [[nodiscard]] bool IsRescaling() const noexcept;

    [[nodiscard]] bool IsRescaling(const ImageViewBase& image_view) const noexcept;

    void CreateChannel(Tegra::Control::ChannelState& channel) final override;

    void PrepareImage(ImageId image_id, bool is_modification, bool invalidate,
                      bool color_attachment = false);

    Common::SpinRecursiveMutex mutex;

private:
    template <typename Func>
    static void ForEachCPUPage(DAddr addr, size_t size, Func&& func) {
        static constexpr bool RETURNS_BOOL = std::is_same_v<std::invoke_result<Func, u64>, bool>;
        const u64 page_end = (addr + size - 1) >> YUZU_PAGEBITS;
        for (u64 page = addr >> YUZU_PAGEBITS; page <= page_end; ++page) {
            if constexpr (RETURNS_BOOL) {
                if (func(page)) {
                    break;
                }
            } else {
                func(page);
            }
        }
    }

    template <typename Func>
    static void ForEachGPUPage(GPUVAddr addr, size_t size, Func&& func) {
        static constexpr bool RETURNS_BOOL = std::is_same_v<std::invoke_result<Func, u64>, bool>;
        const u64 page_end = (addr + size - 1) >> YUZU_PAGEBITS;
        for (u64 page = addr >> YUZU_PAGEBITS; page <= page_end; ++page) {
            if constexpr (RETURNS_BOOL) {
                if (func(page)) {
                    break;
                }
            } else {
                func(page);
            }
        }
    }

    void OnGPUASRegister(size_t map_id) final override;

    void RunGarbageCollector();

    ImageViewId VisitImageView(u32 index, bool compute);

    FramebufferId GetFramebufferId(const RenderTargets& key);

    [[nodiscard]] bool IsDownloadable(const ImageBase& image) const noexcept;

    void RefreshContents(Image& image, ImageId image_id);

    template <typename StagingBuffer>
    void UploadImageContents(Image& image, StagingBuffer& staging_buffer);

    [[nodiscard]] ImageViewId CreateImageView(const TICEntry& config);

    [[nodiscard]] ImageId FindOrInsertImage(const ImageInfo& info, GPUVAddr gpu_addr,
                                            RelaxedOptions options = RelaxedOptions{});

    [[nodiscard]] ImageId FindImage(const ImageInfo& info, GPUVAddr gpu_addr,
                                    RelaxedOptions options);

    [[nodiscard]] ImageId InsertImage(const ImageInfo& info, GPUVAddr gpu_addr,
                                      RelaxedOptions options);

    [[nodiscard]] ImageId JoinImages(const ImageInfo& info, GPUVAddr gpu_addr, DAddr cpu_addr,
                                    RelaxedOptions options);

    [[nodiscard]] ImageId FindDMAImage(const ImageInfo& info, GPUVAddr gpu_addr);

    [[nodiscard]] std::optional<BlitImages> GetBlitImages(
        const Tegra::Engines::Fermi2D::Surface& dst, const Tegra::Engines::Fermi2D::Surface& src,
        const Tegra::Engines::Fermi2D::Config& copy);

    [[nodiscard]] SamplerId FindSampler(const TSCEntry& config, bool compute);

    [[nodiscard]] ImageViewId FindColorBuffer(size_t index);

    [[nodiscard]] ImageViewId FindDepthBuffer();

    [[nodiscard]] bool UsePaddedTargetWidths() const;
    void ClipPaddedTarget(ImageInfo& info) const;
    [[nodiscard]] ImageViewId FindRenderTargetView(const ImageInfo& info, GPUVAddr gpu_addr);

    template <typename Func>
    void ForEachImageInRegion(DAddr cpu_addr, size_t size, Func&& func);

    template <typename Func>
    void ForEachImageInRegionGPU(size_t as_id, GPUVAddr gpu_addr, size_t size, Func&& func);

    template <typename Func>
    void ForEachSparseImageInRegion(size_t as_id, GPUVAddr gpu_addr, size_t size, Func&& func);

    template <typename Func>
    void ForEachSparseSegment(ImageBase& image, Func&& func);

    [[nodiscard]] ImageViewId FindOrEmplaceImageView(ImageId image_id, const ImageViewInfo& info);

    void RegisterImage(ImageId image);

    void UnregisterImage(ImageId image);

    void TrackImage(ImageBase& image, ImageId image_id);

    void UntrackImage(ImageBase& image, ImageId image_id);

    void DeleteImage(ImageId image, bool immediate_delete = false);

    void RemoveImageViewReferences(std::span<const ImageViewId> removed_views);

    std::unordered_map<ImageViewId, boost::container::small_vector<std::pair<size_t, TICEntry>, 2>>
        image_view_descriptors;

    void RemoveFramebuffers(std::span<const ImageViewId> removed_views);

    void MarkModification(ImageBase& image) noexcept;

    void ArmImageReadTraps(ImageBase& image);

    void SynchronizeAliases(ImageId image_id);

    void PrepareImageView(ImageViewId image_view_id, bool is_modification, bool invalidate,
                          bool color_attachment = false);

    void CopyImage(ImageId dst_id, ImageId src_id, std::vector<ImageCopy> copies);

    void BindRenderTarget(ImageViewId* old_id, ImageViewId new_id);

    [[nodiscard]] std::pair<FramebufferId, ImageViewId> RenderTargetFromImage(
        ImageId, const ImageViewInfo& view_info);

    [[nodiscard]] bool IsFullClear(ImageViewId id);

    [[nodiscard]] std::pair<u32, u32> PrepareDmaImage(ImageId dst_id, GPUVAddr base_addr,
                                                      bool mark_as_modified);

    bool ImageCanRescale(ImageBase& image);
    void InvalidateScale(Image& image);
    bool ScaleUp(Image& image);
    bool ScaleDown(Image& image);
    u64 GetScaledImageSizeBytes(const ImageBase& image);

    u64 ImageMemoryBytes(const Image& image) const;

    void QueueAsyncDecode(Image& image, ImageId image_id);
    void TickAsyncDecode();

    void QueueAsyncUnswizzle(Image& image, ImageId image_id);
    void TickAsyncUnswizzle();

    Runtime& runtime;

    Tegra::MaxwellDeviceMemoryManager& device_memory;
    std::deque<TextureCacheGPUMap> gpu_page_table_storage;

    RenderTargets render_targets;
    u64 render_targets_serial = 0;
    u32 rt_active_mask = 0;
    std::array<ImageId, 8> rt_image_id{};
    ImageId rt_depth_image_id{};
    u64 texture_bindings_serial = 0;
    u64 last_feedback_loop_serial = 0;
    u64 last_feedback_texture_serial = 0;
    bool last_feedback_loop_result = false;
    FramebufferId last_framebuffer_id{};
    u64 last_framebuffer_serial = 0;
    u8 last_framebuffer_color_slots{};

    ::Common::unordered_map<RenderTargets, FramebufferId> framebuffers;
    ::Common::unordered_map<u64, std::vector<ImageMapId>, Common::IdentityHash<u64>> page_table;
    ::Common::unordered_map<ImageId, boost::container::small_vector<ImageViewId, 16>> sparse_views;

    DAddr virtual_invalid_space{};

    void ApplyThresholdOverrides(bool log = true);

    [[nodiscard]] std::optional<DAddr> ImageCpuAddress(GPUVAddr gpu_addr, size_t size) const;

    bool has_deleted_images = false;
    bool feedback_replaced = false;
    bool clearing_render_targets = false;
    bool is_rescaling = false;
    bool depth_target_padded = false;
    RenderTargetClip render_target_clip;
    u64 total_used_memory = 0;
    u64 minimum_memory;
    u64 expected_memory;
    u64 critical_memory;
    u64 native_heap_budget{};
    size_t gpu_unswizzle_maxsize = 0;
    size_t swizzle_chunk_size = 0;
    u32 swizzle_slices_per_batch = 0;

    struct BufferDownload {
        GPUVAddr address;
        size_t size;
        DAddr device_address;
    };

    using PendingDownload = PendingImageDownload<Image>;

    Common::SlotVector<Image> slot_images;
    Common::SlotVector<ImageMapView> slot_map_views;
    Common::SlotVector<ImageView> slot_image_views;
    Common::SlotVector<ImageAlloc> slot_image_allocs;
    Common::SlotVector<Sampler> slot_samplers;
    Common::SlotVector<Framebuffer> slot_framebuffers;
    Common::SlotVector<BufferDownload> slot_buffer_downloads;


    std::vector<PendingDownload> uncommitted_downloads;
    std::deque<std::vector<PendingDownload>> committed_downloads;
    std::vector<AsyncBuffer> uncommitted_async_buffers;
    std::deque<std::vector<AsyncBuffer>> async_buffers;
    std::deque<AsyncBuffer> async_buffers_death_ring;

    struct LRUItemParams {
        using ObjectType = ImageId;
        using TickType = u64;
    };
    Common::LeastRecentlyUsedCache<LRUItemParams> lru_cache;

 #ifdef YUZU_LEGACY
    static constexpr size_t TICKS_TO_DESTROY = 6;
 #else
    static constexpr size_t TICKS_TO_DESTROY = 8;
#endif
    DelayedDestructionRing<Image, TICKS_TO_DESTROY> sentenced_images;
    std::array<u64, TICKS_TO_DESTROY> sentenced_image_bytes{};
    size_t sentenced_image_index = 0;
    struct GpuSentencedImage {
        u64 tick;
        u64 bytes;
        Image image;
    };
    std::deque<GpuSentencedImage> gpu_sentenced_images;
    u64 gpu_sentenced_bytes{};

    std::unordered_map<u64, u64> block_image_bytes;
    u64 block_image_bytes_frame{~0ULL};
    DelayedDestructionRing<ImageView, TICKS_TO_DESTROY> sentenced_image_view;
    DelayedDestructionRing<Framebuffer, TICKS_TO_DESTROY> sentenced_framebuffers;

    ::Common::unordered_map<GPUVAddr, ImageAllocId> image_allocs_table;

    Common::ScratchBuffer<u8> swizzle_data_buffer;
    Common::ScratchBuffer<u8> unswizzle_data_buffer;

    u64 modification_tick = 0;
    u64 frame_start_modification_tick = 0;
    u64 frame_tick = 0;
    struct BindlessDepthScan {
        std::vector<TICEntry> entries;
        std::vector<TICEntry> previous;
        std::vector<bool> is_depth;
    } bindless_depth_scan;
    u64 sparse_tiles_refreshed = 0;

    std::vector<std::unique_ptr<AsyncDecodeContext>> async_decodes;
    Common::ThreadWorker texture_decode_worker{1, "TextureDecoder", {},
                                               Common::ThreadPlacement::Efficiency};
    std::vector<std::pair<DAddr, u64>> uploaded_ranges;

    std::deque<PendingUnswizzle> unswizzle_queue;
    u8 current_unswizzle_frame{};

    struct FeedbackShadow {
        ImageId id;
        u64 last_frame;
        ImageId source{};
        u64 source_tick{};
        std::optional<ImageCopy> dirty_region{};
    };
    std::vector<FeedbackShadow> feedback_shadows;
    std::optional<Region2D> feedback_draw_region;
    ImageId depth_feedback_source{};

    boost::container::small_vector<ImageId, 4> join_overlap_ids;
    ::Common::unordered_set<ImageId> join_overlaps_found;
    boost::container::small_vector<ImageId, 4> join_left_aliased_ids;
    boost::container::small_vector<ImageId, 4> join_right_aliased_ids;
    ::Common::unordered_set<ImageId> join_ignore_textures;
    boost::container::small_vector<ImageId, 4> join_bad_overlap_ids;
    struct JoinCopy {
        bool is_alias;
        ImageId id;
    };
    boost::container::small_vector<JoinCopy, 4> join_copies_to_do;
    ::Common::unordered_map<ImageId, size_t> join_alias_indices;
};

}
