// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2018 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <atomic>
#include <cstdlib>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include "common/container/unordered_map.h"
#include <vector>

#include "common/common_types.h"
#include "common/logging.h"
#include "common/settings.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

VK_DEFINE_HANDLE(VmaAllocator)
VK_DEFINE_HANDLE(VmaPool)

#define FOR_EACH_VK_FEATURE_1_1(FEATURE)                                                           \
    FEATURE(KHR, 16BitStorage, 16BIT_STORAGE, bit16_storage)                                       \
    FEATURE(KHR, ShaderAtomicInt64, SHADER_ATOMIC_INT64, shader_atomic_int64)                      \
    FEATURE(KHR, ShaderDrawParameters, SHADER_DRAW_PARAMETERS, shader_draw_parameters)             \
    FEATURE(KHR, ShaderFloat16Int8, SHADER_FLOAT16_INT8, shader_float16_int8)                      \
    FEATURE(KHR, UniformBufferStandardLayout, UNIFORM_BUFFER_STANDARD_LAYOUT,                      \
            uniform_buffer_standard_layout)                                                        \
    FEATURE(KHR, VariablePointer, VARIABLE_POINTERS, variable_pointer)

#define FOR_EACH_VK_FEATURE_1_2(FEATURE)                                                           \
    FEATURE(EXT, DescriptorIndexing, DESCRIPTOR_INDEXING, descriptor_indexing)                     \
    FEATURE(EXT, HostQueryReset, HOST_QUERY_RESET, host_query_reset)                               \
    FEATURE(KHR, 8BitStorage, 8BIT_STORAGE, bit8_storage)                                          \
    FEATURE(KHR, BufferDeviceAddress, BUFFER_DEVICE_ADDRESS, buffer_device_address)                \
    FEATURE(KHR, TimelineSemaphore, TIMELINE_SEMAPHORE, timeline_semaphore)                        \
    FEATURE(KHR, VulkanMemoryModel, VULKAN_MEMORY_MODEL, vulkan_memory_model)

#define FOR_EACH_VK_FEATURE_1_3(FEATURE)                                                           \
    FEATURE(EXT, ImageRobustness, IMAGE_ROBUSTNESS, robust_image_access)                           \
    FEATURE(EXT, ShaderDemoteToHelperInvocation, SHADER_DEMOTE_TO_HELPER_INVOCATION,               \
            shader_demote_to_helper_invocation)                                                    \
    FEATURE(EXT, SubgroupSizeControl, SUBGROUP_SIZE_CONTROL, subgroup_size_control)                \
    FEATURE(KHR, Maintenance4, MAINTENANCE_4, maintenance4)                                        \
    FEATURE(KHR, Synchronization2, SYNCHRONIZATION_2, synchronization2)

#define FOR_EACH_VK_FEATURE_1_4(FEATURE)

#ifdef VK_EXT_primitive_restart_index
#define FOR_EACH_VK_PRIMITIVE_RESTART_INDEX_FEATURE(FEATURE)                                        \
    FEATURE(EXT, PrimitiveRestartIndex, PRIMITIVE_RESTART_INDEX, primitive_restart_index)
#else
#define FOR_EACH_VK_PRIMITIVE_RESTART_INDEX_FEATURE(FEATURE)
#endif

#ifdef VK_KHR_maintenance8
#define FOR_EACH_VK_MAINTENANCE_8_FEATURE(FEATURE)                                                  \
    FEATURE(KHR, Maintenance8, MAINTENANCE_8, maintenance8)
#else
#define FOR_EACH_VK_MAINTENANCE_8_FEATURE(FEATURE)
#endif

#define FOR_EACH_VK_FEATURE_EXT(FEATURE)                                                           \
    FEATURE(EXT, BorderColorSwizzle, BORDER_COLOR_SWIZZLE, border_color_swizzle)                   \
    FEATURE(EXT, ColorWriteEnable, COLOR_WRITE_ENABLE, color_write_enable)                         \
    FEATURE(EXT, ConditionalRendering, CONDITIONAL_RENDERING, conditional_rendering)               \
    FEATURE(EXT, CustomBorderColor, CUSTOM_BORDER_COLOR, custom_border_color)                      \
    FEATURE(EXT, DepthBiasControl, DEPTH_BIAS_CONTROL, depth_bias_control)                         \
    FEATURE(EXT, DepthClampControl, DEPTH_CLAMP_CONTROL, depth_clamp_control)                      \
    FEATURE(EXT, DepthClipControl, DEPTH_CLIP_CONTROL, depth_clip_control)                         \
    FEATURE(EXT, DescriptorBuffer, DESCRIPTOR_BUFFER, descriptor_buffer)                           \
    FEATURE(EXT, ExtendedDynamicState, EXTENDED_DYNAMIC_STATE, extended_dynamic_state)             \
    FEATURE(EXT, ExtendedDynamicState2, EXTENDED_DYNAMIC_STATE_2, extended_dynamic_state2)         \
    FEATURE(EXT, ExtendedDynamicState3, EXTENDED_DYNAMIC_STATE_3, extended_dynamic_state3)         \
    FEATURE(EXT, GraphicsPipelineLibrary, GRAPHICS_PIPELINE_LIBRARY, graphics_pipeline_library)    \
    FEATURE(EXT, 4444Formats, 4444_FORMATS, format_a4b4g4r4)                                       \
    FEATURE(EXT, IndexTypeUint8, INDEX_TYPE_UINT8, index_type_uint8)                               \
    FEATURE(EXT, LineRasterization, LINE_RASTERIZATION, line_rasterization)                        \
    FEATURE(EXT, MeshShader, MESH_SHADER, mesh_shader)                                             \
    FOR_EACH_VK_PRIMITIVE_RESTART_INDEX_FEATURE(FEATURE)                                           \
    FEATURE(EXT, PrimitiveTopologyListRestart, PRIMITIVE_TOPOLOGY_LIST_RESTART,                    \
            primitive_topology_list_restart)                                                       \
    FEATURE(EXT, ProvokingVertex, PROVOKING_VERTEX, provoking_vertex)                              \
    FEATURE(EXT, Robustness2, ROBUSTNESS_2, robustness2)                                           \
    FEATURE(EXT, TransformFeedback, TRANSFORM_FEEDBACK, transform_feedback)                        \
    FEATURE(EXT, VertexInputDynamicState, VERTEX_INPUT_DYNAMIC_STATE, vertex_input_dynamic_state)  \
    FEATURE(KHR, CooperativeMatrix, COOPERATIVE_MATRIX, cooperative_matrix)                        \
    FEATURE(KHR, Maintenance5, MAINTENANCE_5, maintenance5)                                        \
    FEATURE(KHR, Maintenance6, MAINTENANCE_6, maintenance6)                                        \
    FOR_EACH_VK_MAINTENANCE_8_FEATURE(FEATURE)                                                     \
    FEATURE(KHR, PipelineExecutableProperties, PIPELINE_EXECUTABLE_PROPERTIES,                     \
            pipeline_executable_properties)                                                        \
    FEATURE(KHR, ShaderQuadControl, SHADER_QUAD_CONTROL, shader_quad_control)                      \
    FEATURE(KHR, WorkgroupMemoryExplicitLayout, WORKGROUP_MEMORY_EXPLICIT_LAYOUT,                  \
            workgroup_memory_explicit_layout)

#define FOR_EACH_VK_EXTENSION(EXTENSION)                                                           \
    EXTENSION(EXT, ASTC_DECODE_MODE, astc_decode_mode)                                             \
    EXTENSION(EXT, CONSERVATIVE_RASTERIZATION, conservative_rasterization)                         \
    EXTENSION(EXT, DEPTH_RANGE_UNRESTRICTED, depth_range_unrestricted)                             \
    EXTENSION(EXT, EXTERNAL_MEMORY_HOST, external_memory_host)                                     \
    EXTENSION(EXT, MEMORY_BUDGET, memory_budget)                                                   \
    EXTENSION(EXT, ROBUSTNESS_2, robustness_2)                                                     \
    EXTENSION(EXT, SAMPLER_FILTER_MINMAX, sampler_filter_minmax)                                   \
    EXTENSION(EXT, SHADER_STENCIL_EXPORT, shader_stencil_export)                                   \
    EXTENSION(EXT, SHADER_VIEWPORT_INDEX_LAYER, shader_viewport_index_layer)                       \
    EXTENSION(EXT, TOOLING_INFO, tooling_info)                                                     \
    EXTENSION(EXT, VERTEX_ATTRIBUTE_DIVISOR, vertex_attribute_divisor)                             \
    EXTENSION(KHR, CREATE_RENDERPASS_2, create_renderpass2)                                        \
    EXTENSION(KHR, DEPTH_STENCIL_RESOLVE, depth_stencil_resolve)                                   \
    EXTENSION(KHR, DRAW_INDIRECT_COUNT, draw_indirect_count)                                       \
    EXTENSION(KHR, DRIVER_PROPERTIES, driver_properties)                                           \
    EXTENSION(KHR, PUSH_DESCRIPTOR, push_descriptor)                                               \
    EXTENSION(KHR, SAMPLER_MIRROR_CLAMP_TO_EDGE, sampler_mirror_clamp_to_edge)                     \
    EXTENSION(KHR, SHADER_FLOAT_CONTROLS, shader_float_controls)                                   \
    EXTENSION(KHR, SPIRV_1_4, spirv_1_4)                                                           \
    EXTENSION(KHR, SWAPCHAIN, swapchain)                                                           \
    EXTENSION(KHR, SWAPCHAIN_MUTABLE_FORMAT, swapchain_mutable_format)                             \
    EXTENSION(KHR, IMAGE_FORMAT_LIST, image_format_list)                                           \
    EXTENSION(KHR, MAINTENANCE_1, maintenance1)                                                    \
    EXTENSION(KHR, MAINTENANCE_2, maintenance2)                                                    \
    EXTENSION(KHR, MAINTENANCE_3, maintenance3)                                                    \
    EXTENSION(KHR, MAINTENANCE_7, maintenance7)                                                    \
    EXTENSION(KHR, PIPELINE_LIBRARY, pipeline_library)                                             \
    EXTENSION(NV, DEVICE_DIAGNOSTICS_CONFIG, device_diagnostics_config)                            \
    EXTENSION(NV, FRAGMENT_COVERAGE_TO_COLOR, fragment_coverage_to_color)                           \
    EXTENSION(NV, FRAMEBUFFER_MIXED_SAMPLES, framebuffer_mixed_samples)                            \
    EXTENSION(EXT, SAMPLE_LOCATIONS, sample_locations)                                             \
    EXTENSION(NV, GEOMETRY_SHADER_PASSTHROUGH, geometry_shader_passthrough)                        \
    EXTENSION(NV, VIEWPORT_ARRAY2, viewport_array2)                                                \
    EXTENSION(NV, VIEWPORT_SWIZZLE, viewport_swizzle)                                              \
    EXTENSION(EXT, FILTER_CUBIC, filter_cubic)                                                     \
    EXTENSION(IMG, FILTER_CUBIC, filter_cubic_img)                                                 \
    EXTENSION(QCOM, FILTER_CUBIC_WEIGHTS, filter_cubic_weights)

#define FOR_EACH_VK_MANDATORY_EXTENSION(EXTENSION_NAME)                                            \
    EXTENSION_NAME(VK_EXT_VERTEX_ATTRIBUTE_DIVISOR_EXTENSION_NAME)                                 \
    EXTENSION_NAME(VK_KHR_DRIVER_PROPERTIES_EXTENSION_NAME)                                        \
    EXTENSION_NAME(VK_KHR_SAMPLER_MIRROR_CLAMP_TO_EDGE_EXTENSION_NAME)                             \
    EXTENSION_NAME(VK_KHR_SHADER_FLOAT_CONTROLS_EXTENSION_NAME)

#define FOR_EACH_VK_RECOMMENDED_EXTENSION(EXTENSION_NAME)                                          \
    EXTENSION_NAME(VK_EXT_CONDITIONAL_RENDERING_EXTENSION_NAME)                                    \
    EXTENSION_NAME(VK_EXT_CONSERVATIVE_RASTERIZATION_EXTENSION_NAME)                               \
    EXTENSION_NAME(VK_EXT_DEPTH_BIAS_CONTROL_EXTENSION_NAME)                                       \
    EXTENSION_NAME(VK_EXT_DEPTH_RANGE_UNRESTRICTED_EXTENSION_NAME)                                 \
    EXTENSION_NAME(VK_EXT_EXTENDED_DYNAMIC_STATE_EXTENSION_NAME)                                   \
    EXTENSION_NAME(VK_EXT_EXTENDED_DYNAMIC_STATE_2_EXTENSION_NAME)                                 \
    EXTENSION_NAME(VK_EXT_EXTENDED_DYNAMIC_STATE_3_EXTENSION_NAME)                                 \
    EXTENSION_NAME(VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME)                                     \
    EXTENSION_NAME(VK_EXT_4444_FORMATS_EXTENSION_NAME)                                             \
    EXTENSION_NAME(VK_EXT_LINE_RASTERIZATION_EXTENSION_NAME)                                       \
    EXTENSION_NAME(VK_EXT_ROBUSTNESS_2_EXTENSION_NAME)                                             \
    EXTENSION_NAME(VK_EXT_VERTEX_INPUT_DYNAMIC_STATE_EXTENSION_NAME)                               \
    EXTENSION_NAME(VK_NV_GEOMETRY_SHADER_PASSTHROUGH_EXTENSION_NAME)                               \
    EXTENSION_NAME(VK_NV_VIEWPORT_ARRAY2_EXTENSION_NAME)                                           \
    EXTENSION_NAME(VK_NV_VIEWPORT_SWIZZLE_EXTENSION_NAME)

#define FOR_EACH_VK_MANDATORY_FEATURE(FEATURE_NAME)                                                \
    FEATURE_NAME(features, depthBiasClamp)                                                         \
    FEATURE_NAME(features, depthClamp)                                                             \
    FEATURE_NAME(features, drawIndirectFirstInstance)                                              \
    FEATURE_NAME(features, dualSrcBlend)                                                           \
    FEATURE_NAME(features, fillModeNonSolid)                                                       \
    FEATURE_NAME(features, fragmentStoresAndAtomics)                                               \
    FEATURE_NAME(features, geometryShader)                                                         \
    FEATURE_NAME(features, imageCubeArray)                                                         \
    FEATURE_NAME(features, independentBlend)                                                       \
    FEATURE_NAME(features, largePoints)                                                            \
    FEATURE_NAME(features, logicOp)                                                                \
    FEATURE_NAME(features, multiDrawIndirect)                                                      \
    FEATURE_NAME(features, multiViewport)                                                          \
    FEATURE_NAME(features, occlusionQueryPrecise)                                                  \
    FEATURE_NAME(features, robustBufferAccess)                                                     \
    FEATURE_NAME(features, samplerAnisotropy)                                                      \
    FEATURE_NAME(features, sampleRateShading)                                                      \
    FEATURE_NAME(features, shaderClipDistance)                                                     \
    FEATURE_NAME(features, shaderCullDistance)                                                     \
    FEATURE_NAME(features, shaderImageGatherExtended)                                              \
    FEATURE_NAME(features, shaderStorageImageWriteWithoutFormat)                                   \
    FEATURE_NAME(features, tessellationShader)                                                     \
    FEATURE_NAME(features, vertexPipelineStoresAndAtomics)                                         \
    FEATURE_NAME(features, wideLines)                                                              \
    FEATURE_NAME(host_query_reset, hostQueryReset)                                                 \
    FEATURE_NAME(shader_demote_to_helper_invocation, shaderDemoteToHelperInvocation)               \
    FEATURE_NAME(shader_draw_parameters, shaderDrawParameters)                                     \
    FEATURE_NAME(variable_pointer, variablePointers)                                               \
    FEATURE_NAME(variable_pointer, variablePointersStorageBuffer)

#define FOR_EACH_VK_RECOMMENDED_FEATURE(FEATURE_NAME)                                              \
    FEATURE_NAME(bit16_storage, storageBuffer16BitAccess)                                          \
    FEATURE_NAME(bit8_storage, storageBuffer8BitAccess)                                            \
    FEATURE_NAME(custom_border_color, customBorderColors)                                          \
    FEATURE_NAME(depth_bias_control, depthBiasControl)                                             \
    FEATURE_NAME(depth_bias_control, leastRepresentableValueForceUnormRepresentation)              \
    FEATURE_NAME(depth_bias_control, depthBiasExact)                                               \
    FEATURE_NAME(descriptor_indexing, descriptorBindingPartiallyBound)                             \
    FEATURE_NAME(descriptor_indexing, shaderSampledImageArrayNonUniformIndexing)                   \
    FEATURE_NAME(extended_dynamic_state, extendedDynamicState)                                     \
    FEATURE_NAME(format_a4b4g4r4, formatA4B4G4R4)                                                  \
    FEATURE_NAME(robust_image_access, robustImageAccess)                                           \
    FEATURE_NAME(index_type_uint8, indexTypeUint8)                                                 \
    FEATURE_NAME(primitive_topology_list_restart, primitiveTopologyListRestart)                    \
    FEATURE_NAME(provoking_vertex, provokingVertexLast)                                            \
    FEATURE_NAME(robustness2, nullDescriptor)                                                      \
    FEATURE_NAME(shader_float16_int8, shaderFloat16)                                               \
    FEATURE_NAME(shader_float16_int8, shaderInt8)                                                  \
    FEATURE_NAME(synchronization2, synchronization2)                                               \
    FEATURE_NAME(timeline_semaphore, timelineSemaphore)                                            \
    FEATURE_NAME(transform_feedback, transformFeedback)                                            \
    FEATURE_NAME(uniform_buffer_standard_layout, uniformBufferStandardLayout)                      \
    FEATURE_NAME(vertex_input_dynamic_state, vertexInputDynamicState)

#define FOR_EACH_VK_OPTIONAL_FEATURE(FEATURE_NAME)                                                 \
    FEATURE_NAME(bit16_storage, uniformAndStorageBuffer16BitAccess)                                \
    FEATURE_NAME(bit8_storage, uniformAndStorageBuffer8BitAccess)

namespace Vulkan {

class NsightAftermathTracker;

enum class FormatType { Linear, Optimal, Buffer };

const u32 GuestWarpSize = 32;

enum class NvidiaArchitecture {
    Arch_KeplerOrOlder,
    Arch_Maxwell,
    Arch_Pascal,
    Arch_Volta,
    Arch_Turing,
    Arch_AmpereOrNewer,
};

class Device {
public:
    explicit Device(VkInstance instance, vk::PhysicalDevice physical, VkSurfaceKHR surface,
                    const vk::InstanceDispatch& dld);
    ~Device();

    VkFormat GetSupportedFormat(VkFormat wanted_format, VkFormatFeatureFlags wanted_usage,
                                FormatType format_type) const;

    bool IsFormatSupported(VkFormat wanted_format, VkFormatFeatureFlags wanted_usage,
                           FormatType format_type) const;

    void ReportLoss() const;

    void SaveShader(std::span<const u32> spirv) const;

    std::string GetDriverName() const;

    const vk::DeviceDispatch& GetDispatchLoader() const {
        return dld;
    }

    VmaAllocator GetAllocator() const {
        return allocator;
    }

    enum class SeparatePool : u32 {
        SparsePages,
        DeviceBuffers,
        TransientImages,
    };
    static constexpr VkDeviceSize SeparatePoolBlockSize = 16ULL << 20;
    static constexpr VkDeviceSize TransientImageBlockSize = 128ULL << 20;

    VmaPool GetSeparatePool(SeparatePool kind, u32 memory_type, VmaAllocator user) const;

    VmaAllocator CreateThreadSafeAllocator() const;

    const vk::Device& GetLogical() const {
        return logical;
    }

    vk::PhysicalDevice GetPhysical() const {
        return physical;
    }

    VkInstance GetInstance() const {
        return instance;
    }

    VkPipelineCache StaticPipelineCache() const noexcept {
        return *static_pipeline_cache;
    }

    vk::Queue GetGraphicsQueue() const {
        return graphics_queue;
    }

    float GetTimestampPeriod() const {
        return properties.properties.limits.timestampPeriod;
    }

    vk::Queue GetPresentQueue() const {
        return present_queue;
    }

    u32 GetGraphicsFamily() const {
        return graphics_family;
    }

    u32 GetPresentFamily() const {
        return present_family;
    }

    u32 ApiVersion() const {
        return properties.properties.apiVersion;
    }

    u32 GetDeviceID() const {
        return properties.properties.deviceID;
    }

    u32 GetDriverVersion() const {
        return properties.properties.driverVersion;
    }

    std::string_view GetModelName() const {
        return properties.properties.deviceName;
    }

    VkDriverIdKHR GetDriverID() const {
        return properties.driver.driverID;
    }

    bool IsSparseBindingSupported() const {
        return features.features.sparseBinding && graphics_family_sparse_binding;
    }

    bool IsSparseResidencyImageSupported(VkImageType type) const {
        if (!IsSparseBindingSupported()) {
            return false;
        }
        switch (type) {
        case VK_IMAGE_TYPE_2D:
            return features.features.sparseResidencyImage2D;
        case VK_IMAGE_TYPE_3D:
            return features.features.sparseResidencyImage3D;
        default:
            return false;
        }
    }

    bool IsSparseResidencyImage2DSupported() const {
        return IsSparseBindingSupported() && features.features.sparseResidencyImage2D;
    }

    bool IsSparseResidencyAliasedSupported() const {
        return IsSparseResidencyImage2DSupported() && features.features.sparseResidencyAliased;
    }

    bool CanUseUnbackedSparseImages() const {
        static const char forced = [] {
            const char* value = std::getenv("EDEN_NX2_SPARSE_UNBACKED");
            return value == nullptr ? '\0' : value[0];
        }();
        if (forced == '0' || forced == '1') {
            return forced == '1';
        }
        const VkDriverIdKHR id = GetDriverID();
        if (id == VK_DRIVER_ID_MESA_RADV) {
            return properties.properties.sparseProperties.residencyNonResidentStrict == VK_TRUE;
        }
        return id != VK_DRIVER_ID_AMD_PROPRIETARY && id != VK_DRIVER_ID_AMD_OPEN_SOURCE;
    }

    bool SupportsExperimentalGeometry() const {
        const VkDriverIdKHR id = GetDriverID();
        return id != VK_DRIVER_ID_AMD_PROPRIETARY && id != VK_DRIVER_ID_AMD_OPEN_SOURCE &&
               id != VK_DRIVER_ID_MESA_RADV;
    }

    bool CanReadPipelineCacheDuringBuilds() const {
        return GetDriverID() != VK_DRIVER_ID_INTEL_PROPRIETARY_WINDOWS;
    }

    bool IsTiler() const {
        switch (GetDriverID()) {
        case VK_DRIVER_ID_QUALCOMM_PROPRIETARY:
        case VK_DRIVER_ID_ARM_PROPRIETARY:
        case VK_DRIVER_ID_SAMSUNG_PROPRIETARY:
        case VK_DRIVER_ID_MESA_TURNIP:
            return true;
        default:
            return false;
        }
    }

    bool ShouldBoostClocks() const;

    VkDeviceSize GetUniformBufferAlignment() const {
        return properties.properties.limits.minUniformBufferOffsetAlignment;
    }

    VkDeviceSize GetStorageBufferAlignment() const {
        return properties.properties.limits.minStorageBufferOffsetAlignment;
    }

    VkDeviceSize GetMaxStorageBufferRange() const {
        return properties.properties.limits.maxStorageBufferRange;
    }

    VkDeviceSize GetMaxUniformBufferRange() const {
        return properties.properties.limits.maxUniformBufferRange;
    }

    std::array<u32, 3> GetMaxComputeWorkGroupCount() const {
        const auto& count = properties.properties.limits.maxComputeWorkGroupCount;
        return {count[0], count[1], count[2]};
    }

    VkDeviceSize GetMaxPushConstantsSize() const {
        return properties.properties.limits.maxPushConstantsSize;
    }

#define FN_MAX_LIMIT_LIST \
    FN_MAX_LIMIT_ELEM(ComputeSharedMemorySize) \
    FN_MAX_LIMIT_ELEM(PerStageDescriptorSampledImages) \
    FN_MAX_LIMIT_ELEM(PerStageDescriptorStorageBuffers) \
    FN_MAX_LIMIT_ELEM(PerStageResources) \
    FN_MAX_LIMIT_ELEM(DescriptorSetSamplers) \
    FN_MAX_LIMIT_ELEM(DescriptorSetUniformBuffers) \
    FN_MAX_LIMIT_ELEM(DescriptorSetUniformBuffersDynamic) \
    FN_MAX_LIMIT_ELEM(DescriptorSetStorageBuffers) \
    FN_MAX_LIMIT_ELEM(DescriptorSetStorageBuffersDynamic) \
    FN_MAX_LIMIT_ELEM(DescriptorSetSampledImages) \
    FN_MAX_LIMIT_ELEM(DescriptorSetStorageImages) \
    FN_MAX_LIMIT_ELEM(DescriptorSetInputAttachments) \
    FN_MAX_LIMIT_ELEM(FramebufferWidth) \
    FN_MAX_LIMIT_ELEM(FramebufferHeight) \
    FN_MAX_LIMIT_ELEM(FramebufferLayers)
#define FN_MAX_LIMIT_ELEM(name) \
    u32 GetMax##name() const { return properties.properties.limits.max##name; }
FN_MAX_LIMIT_LIST
#undef FN_MAX_LIMIT_ELEM
#undef FN_MAX_LIMIT_LIST

    const VkPhysicalDeviceFloatControlsPropertiesKHR& FloatControlProperties() const {
        return properties.float_controls;
    }

    bool IsOptimalAstcSupported() const {
        return is_optimal_astc_supported;
    }

    bool IsGeometryShaderSupported() const {
        return features.features.geometryShader;
    }

    bool IsOptimalBcnSupported() const {
        return features.features.textureCompressionBC;
    }

    bool IsOptimalEtc2Supported() const {
        return features.features.textureCompressionETC2;
    }

    bool IsDescriptorAliasingSupported() const {
        return !has_broken_descriptor_aliasing;
    }

    bool IsSampledImageArrayNonUniformIndexingSupported() const {
        return features.descriptor_indexing.shaderSampledImageArrayNonUniformIndexing;
    }

    bool IsStorageImageArrayNonUniformIndexingSupported() const {
        return features.descriptor_indexing.shaderStorageImageArrayNonUniformIndexing;
    }

    bool IsUniformTexelBufferArrayNonUniformIndexingSupported() const {
        return features.descriptor_indexing.shaderUniformTexelBufferArrayNonUniformIndexing;
    }

    bool IsStorageTexelBufferArrayNonUniformIndexingSupported() const {
        return features.descriptor_indexing.shaderStorageTexelBufferArrayNonUniformIndexing;
    }

    bool IsFloat64Supported() const {
        return features.features.shaderFloat64;
    }

    bool IsFloat16Supported() const {
        return float16_math;
    }

    bool IsHostFloat16Supported() const {
        return host_float16_supported;
    }

    bool IsVulkanMemoryModelSupported() const {
        return features.vulkan_memory_model.vulkanMemoryModel;
    }

    bool IsInt8Supported() const {
        return features.shader_float16_int8.shaderInt8;
    }

    bool IsUniformAndStorageBuffer8BitAccessSupported() const {
        return features.bit8_storage.uniformAndStorageBuffer8BitAccess;
    }

    bool IsUniformAndStorageBuffer16BitAccessSupported() const {
        return features.bit16_storage.uniformAndStorageBuffer16BitAccess;
    }

    bool IsStorageBuffer8BitAccessSupported() const {
        return features.bit8_storage.storageBuffer8BitAccess;
    }

    bool IsStorageBuffer16BitAccessSupported() const {
        return features.bit16_storage.storageBuffer16BitAccess;
    }

    bool IsStorageImageMultisampleSupported() const {
        return features.features.shaderStorageImageMultisample;
    }

    bool IsWarpSizePotentiallyBiggerThanGuest() const {
        return is_warp_potentially_bigger;
    }

    bool IsGuestWarpSizeSupported(VkShaderStageFlagBits stage) const {
        return properties.subgroup_size_control.requiredSubgroupSizeStages & stage;
    }

    bool IsSubgroupFeatureSupported(VkSubgroupFeatureFlagBits feature) const {
        return properties.subgroup_properties.supportedOperations & feature;
    }

    VkShaderStageFlags GetSubgroupSupportedStages() const {
        return properties.subgroup_properties.supportedStages;
    }

    u32 GetDefaultSubgroupSize() const {
        return properties.subgroup_properties.subgroupSize;
    }

    u32 GetMaxSubgroupSize() const {
        return (std::max)(properties.subgroup_properties.subgroupSize,
                          properties.subgroup_size_control.maxSubgroupSize);
    }

    u32 MaxPushDescriptors() const {
        return properties.push_descriptor.maxPushDescriptors;
    }

    bool IsRobustBufferAccessEnabled() const {
        return features.features.robustBufferAccess == VK_TRUE;
    }

    bool IsExtDescriptorBufferSupported() const {
        return extensions.descriptor_buffer;
    }

    const VkPhysicalDeviceDescriptorBufferPropertiesEXT& DescriptorBufferProperties() const {
        return properties.descriptor_buffer;
    }

    bool IsBufferDeviceAddressSupported() const {
        return extensions.buffer_device_address;
    }

    bool IsFormatlessImageLoadSupported() const {
        return features.features.shaderStorageImageReadWithoutFormat;
    }

    bool IsStorageImageExtendedFormatsSupported() const {
        return features.features.shaderStorageImageExtendedFormats;
    }

    bool IsShaderInt64Supported() const {
        return features.features.shaderInt64;
    }

    bool IsShaderInt16Supported() const {
        return features.features.shaderInt16;
    }

    bool IsDepthBoundsSupported() const {
        return features.features.depthBounds;
    }

    bool IsBlitDepth24Stencil8Supported() const {
        return is_blit_depth24_stencil8_supported;
    }

    bool IsBlitDepth32Stencil8Supported() const {
        return is_blit_depth32_stencil8_supported;
    }

    bool IsNvViewportSwizzleSupported() const {
        return extensions.viewport_swizzle;
    }

    bool IsNvFragmentCoverageToColorSupported() const {
        return extensions.fragment_coverage_to_color;
    }

    bool IsNvFramebufferMixedSamplesSupported() const {
        return extensions.framebuffer_mixed_samples;
    }

    const VkPhysicalDeviceSampleLocationsPropertiesEXT& SampleLocationProperties() const {
        return properties.sample_locations;
    }

    VkSampleCountFlags GetFramebufferRasterSampleCounts() const {
        return properties.properties.limits.framebufferNoAttachmentsSampleCounts;
    }

    VkSampleCountFlags GetFramebufferDepthSampleCounts() const {
        const auto& limits = properties.properties.limits;
        return limits.framebufferDepthSampleCounts & limits.framebufferStencilSampleCounts;
    }

    bool IsNvViewportArray2Supported() const {
        return extensions.viewport_array2;
    }

    bool IsNvGeometryShaderPassthroughSupported() const {
        return extensions.geometry_shader_passthrough;
    }

    bool IsKhrUniformBufferStandardLayoutSupported() const {
        return extensions.uniform_buffer_standard_layout;
    }

    bool IsExtExternalMemoryHostSupported() const {
        return extensions.external_memory_host;
    }

    bool IsMultiDrawIndirectSupported() const {
        return features.features.multiDrawIndirect;
    }

    bool IsKhrDrawIndirectCountSupported() const {
        return extensions.draw_indirect_count;
    }

    bool IsExtGraphicsPipelineLibrarySupported() const {
        return extensions.graphics_pipeline_library;
    }

    bool IsKhrPushDescriptorSupported() const {
        return extensions.push_descriptor;
    }

    bool IsKhrPipelineExecutablePropertiesEnabled() const {
        return extensions.pipeline_executable_properties;
    }

    bool IsKhrSwapchainMutableFormatEnabled() const {
        return extensions.swapchain_mutable_format;
    }

    bool IsKhrShaderFloatControlsSupported() const {
        return extensions.shader_float_controls;
    }

    bool IsKhrWorkgroupMemoryExplicitLayoutSupported() const {
        return extensions.workgroup_memory_explicit_layout;
    }

    bool IsWorkgroupMemoryExplicitLayout8BitAccessSupported() const {
        return extensions.workgroup_memory_explicit_layout &&
               features.workgroup_memory_explicit_layout.workgroupMemoryExplicitLayout8BitAccess &&
               features.shader_float16_int8.shaderInt8;
    }

    bool IsWorkgroupMemoryExplicitLayout16BitAccessSupported() const {
        return extensions.workgroup_memory_explicit_layout &&
               features.workgroup_memory_explicit_layout.workgroupMemoryExplicitLayout16BitAccess &&
               features.features.shaderInt16;
    }

    bool IsCooperativeHmmaSupported() const {
        return extensions.cooperative_matrix;
    }

    bool IsKhrShaderQuadControlSupported() const {
        return extensions.shader_quad_control && features.shader_quad_control.shaderQuadControl;
    }

    bool IsTessellationSupported() const {
        return features.features.tessellationShader;
    }

    u32 GetMaxTessellationPatchSize() const {
        return properties.properties.limits.maxTessellationPatchSize;
    }

    const VkPhysicalDeviceMeshShaderPropertiesEXT& MeshShaderProperties() const {
        return properties.mesh_shader;
    }

    bool IsExtMeshShaderSupported() const {
        return extensions.mesh_shader && features.mesh_shader.taskShader &&
               features.mesh_shader.meshShader;
    }

    bool IsKhrImageFormatListSupported() const {
        return extensions.image_format_list || instance_version >= VK_API_VERSION_1_2;
    }

    bool IsTopologyListPrimitiveRestartSupported() const {
        return features.primitive_topology_list_restart.primitiveTopologyListRestart;
    }

    bool IsPatchListPrimitiveRestartSupported() const {
        return features.primitive_topology_list_restart.primitiveTopologyPatchListRestart;
    }

#ifdef VK_EXT_primitive_restart_index
    bool IsPrimitiveRestartIndexSupported() const {
        return features.primitive_restart_index.primitiveRestartIndex;
    }
#endif

    bool IsExtIndexTypeUint8Supported() const {
        return extensions.index_type_uint8;
    }

    bool IsExtSamplerFilterMinmaxSupported() const {
        return extensions.sampler_filter_minmax;
    }

    bool IsExtShaderStencilExportSupported() const {
        return extensions.shader_stencil_export;
    }

    bool IsKhrCreateRenderPass2Supported() const {
        return extensions.create_renderpass2 || instance_version >= VK_API_VERSION_1_2;
    }

    bool IsKhrDepthStencilResolveSupported() const {
        return (extensions.depth_stencil_resolve || instance_version >= VK_API_VERSION_1_2) &&
               IsKhrCreateRenderPass2Supported();
    }

    VkResolveModeFlags GetDepthResolveModes() const {
        return properties.depth_stencil_resolve.supportedDepthResolveModes;
    }

    VkResolveModeFlags GetStencilResolveModes() const {
        return properties.depth_stencil_resolve.supportedStencilResolveModes;
    }

    bool SupportsIndependentResolveNone() const {
        return properties.depth_stencil_resolve.independentResolveNone == VK_TRUE;
    }

    bool CanPerformDepthStencilOperations() const {
        return extensions.shader_stencil_export || is_blit_depth24_stencil8_supported ||
               is_blit_depth32_stencil8_supported;
    }

    bool IsExtDepthRangeUnrestrictedSupported() const {
        return extensions.depth_range_unrestricted;
    }

    bool IsExtDepthClipControlSupported() const {
        return extensions.depth_clip_control;
    }

    bool IsExtDepthClampControlSupported() const {
        return extensions.depth_clamp_control;
    }

    bool IsExtDepthBiasControlSupported() const {
        return extensions.depth_bias_control;
    }

    bool IsExtShaderViewportIndexLayerSupported() const {
        return extensions.shader_viewport_index_layer;
    }

    bool IsExtSubgroupSizeControlSupported() const {
        return extensions.subgroup_size_control;
    }

    bool IsHostQueryResetSupported() const {
        return features.host_query_reset.hostQueryReset != VK_FALSE;
    }

    bool IsExtTransformFeedbackSupported() const {
        return extensions.transform_feedback;
    }

    bool IsTransformFeedbackDrawSupported() const {
        return extensions.transform_feedback && properties.transform_feedback.transformFeedbackDraw;
    }

    bool IsTransformFeedbackQueriesSupported() const {
        return extensions.transform_feedback &&
               properties.transform_feedback.transformFeedbackQueries;
    }

    bool AreTransformFeedbackGeometryStreamsSupported() const {
        return features.transform_feedback.geometryStreams;
    }

    bool IsCustomBorderColorUsable() const {
        return extensions.custom_border_color &&
               features.custom_border_color.customBorderColors &&
               features.custom_border_color.customBorderColorWithoutFormat;
    }

    bool TryReserveCustomBorderColorSamplers(size_t count) const;

    void ReleaseCustomBorderColorSamplers(size_t count) const;

    bool IsExtColorWriteEnableSupported() const {
        return extensions.color_write_enable;
    }

    bool IsExtBorderColorSwizzleSupported() const {
        return extensions.border_color_swizzle;
    }

    bool NeedsBorderColorSwizzleMapping() const {
        return extensions.border_color_swizzle &&
               !features.border_color_swizzle.borderColorSwizzleFromImage;
    }

    bool IsBorderColorSwizzleFromImageSupported() const {
        return features.border_color_swizzle.borderColorSwizzleFromImage;
    }

    bool IsExtExtendedDynamicStateSupported() const {
        return extensions.extended_dynamic_state;
    }

    bool IsExtExtendedDynamicState2Supported() const {
        return extensions.extended_dynamic_state2;
    }

    bool IsExtExtendedDynamicState2ExtrasSupported() const {
        return features.extended_dynamic_state2.extendedDynamicState2LogicOp;
    }

    bool IsExtExtendedDynamicState3Supported() const {
        return extensions.extended_dynamic_state3;
    }

    bool IsExt4444FormatsSupported() const {
        return features.format_a4b4g4r4.formatA4B4G4R4;
    }

    bool IsExtExtendedDynamicState3BlendingSupported() const {
        return dynamic_state3_blending;
    }

    bool IsExtExtendedDynamicState3EnablesSupported() const {
        return dynamic_state3_enables;
    }

    bool IsExtFilterCubicSupported() const {
        return extensions.filter_cubic;
    }

    bool IsQcomFilterCubicWeightsSupported() const {
        return extensions.filter_cubic_weights;
    }

    bool IsExtLineRasterizationSupported() const {
        return extensions.line_rasterization;
    }

    bool SupportsRectangularLines() const {
        return features.line_rasterization.rectangularLines != VK_FALSE;
    }

    bool SupportsSmoothLines() const {
        return features.line_rasterization.smoothLines != VK_FALSE;
    }

    bool SupportsStippledRectangularLines() const {
        return features.line_rasterization.stippledRectangularLines != VK_FALSE;
    }

    bool SupportsAlphaToOne() const {
        return features.features.alphaToOne != VK_FALSE;
    }

    bool SupportsDynamicState2PatchControlPoints() const {
        return dynamic_state2_patch_control_points;
    }

    bool SupportsDynamicState3DepthClampEnable() const {
        return dynamic_state3_depth_clamp_enable;
    }

    bool SupportsDynamicState3PolygonMode() const {
        return dynamic_state3_polygon_mode;
    }

    bool SupportsDynamicState3ProvokingVertexMode() const {
        return dynamic_state3_provoking_vertex_mode;
    }

    bool SupportsDynamicState3LogicOpEnable() const {
        return dynamic_state3_logic_op_enable;
    }

    bool SupportsDynamicState3LineRasterizationMode() const {
        return dynamic_state3_line_raster_mode;
    }

    bool SupportsDynamicState3ConservativeRasterizationMode() const {
        return dynamic_state3_conservative_raster_mode;
    }

    bool SupportsDynamicState3LineStippleEnable() const {
        return dynamic_state3_line_stipple_enable;
    }

    bool SupportsDynamicState3AlphaToCoverageEnable() const {
        return dynamic_state3_alpha_to_coverage;
    }

    bool SupportsDynamicState3AlphaToOneEnable() const {
        return dynamic_state3_alpha_to_one;
    }

    bool IsExtVertexInputDynamicStateSupported() const {
        return extensions.vertex_input_dynamic_state;
    }

    bool IsExtShaderDemoteToHelperInvocationSupported() const {
        return extensions.shader_demote_to_helper_invocation;
    }

    bool IsExtConservativeRasterizationSupported() const {
        return extensions.conservative_rasterization;
    }

    bool IsExtProvokingVertexSupported() const {
        return extensions.provoking_vertex;
    }

    bool SupportsProvokingVertexFirstMode() const {
        return extensions.provoking_vertex;
    }

    bool SupportsProvokingVertexLastMode() const {
        return extensions.provoking_vertex && features.provoking_vertex.provokingVertexLast;
    }

    bool SupportsTransformFeedbackProvokingVertexPreservation() const {
        return extensions.provoking_vertex &&
               features.provoking_vertex.transformFeedbackPreservesProvokingVertex;
    }

    bool IsExtShaderAtomicInt64Supported() const {
        return extensions.shader_atomic_int64;
    }

    bool IsSharedInt64AtomicsSupported() const {
        return extensions.shader_atomic_int64 &&
               features.shader_atomic_int64.shaderSharedInt64Atomics;
    }

    bool IsExtExternalMemoryHost() const {
        return extensions.external_memory_host;
    }

    bool IsExtConditionalRendering() const {
        return extensions.conditional_rendering;
    }

    bool IsExtAstcDecodeModeSupported() const {
        return extensions.astc_decode_mode;
    }

    bool IsBindlessTableSupported() const;

    static constexpr u32 EMULATED_BINDLESS_TABLE_ARRAYS = 4;

    bool IsEmulatedBindlessTableSupported() const;

    const VkPhysicalDeviceDescriptorIndexingProperties& GetDescriptorIndexingProperties() const {
        return properties.descriptor_indexing;
    }

    bool IsDescriptorBindingPartiallyBoundSupported() const {
        return features.descriptor_indexing.descriptorBindingPartiallyBound;
    }

    bool HasTimelineSemaphore() const;

    bool HasSynchronization2() const {
        return extensions.synchronization2;
    }

    u32 SupportedSpirvVersion() const {
        if (instance_version >= VK_API_VERSION_1_3) {
            return 0x00010600U;
        }
        if (extensions.spirv_1_4) {
            return 0x00010400U;
        }
        return 0x00010300U;
    }

    bool IsIntegrated() const {
        return is_integrated;
    }

    bool HasDebuggingToolAttached() const {
        return has_renderdoc || has_nsight_graphics || has_radeon_gpu_profiler;
    }

    bool HasBrokenCompute() const {
        return has_broken_compute;
    }

    bool HasBrokenCubeImageCompatibility() const {
        return has_broken_cube_compatibility;
    }

    bool HasBrokenParallelShaderCompiling() const {
        return has_broken_parallel_compiling;
    }

    std::string_view GetVendorName() const {
        return properties.driver.driverName;
    }

    const std::set<std::string, std::less<>>& GetAvailableExtensions() const {
        return supported_extensions;
    }

    const std::set<std::string, std::less<>>& GetEnabledExtensions() const {
        return loaded_extensions;
    }

    u64 GetDeviceLocalMemory() const {
        return device_access_memory;
    }

    bool CanReportMemoryUsage() const {
        return extensions.memory_budget;
    }

    u64 GetDeviceMemoryUsage() const;

    u64 GetMainHeapSize() const;

    u64 GetDeviceMemoryBudget() const;

    struct DeviceMemoryPressure {
        u64 budget{};
        u64 occupied{};
        u64 replay_allocator_slack{};
    };

    [[nodiscard]] DeviceMemoryPressure GetDeviceMemoryPressure(
        VmaAllocator replay_allocator = nullptr) const;

    u64 GetDeviceMemorySlack() const;

    u32 GetSetsPerPool() const {
        return sets_per_pool;
    }

    bool SupportsD24DepthBuffer() const {
        return supports_d24_depth;
    }

    bool MustEmulateScaledFormats() const {
        return must_emulate_scaled_formats;
    }

    bool HasNullDescriptor() const {
        return features.robustness2.nullDescriptor;
    }

    bool MustEmulateBGR565() const;

    bool HasExactDepthBiasControl() const {
        return features.depth_bias_control.depthBiasExact;
    }

    u32 GetMaxVertexInputAttributes() const {
        return properties.properties.limits.maxVertexInputAttributes;
    }

    u32 GetMaxVertexInputBindings() const {
        return properties.properties.limits.maxVertexInputBindings;
    }

    u32 GetMaxViewports() const {
        return properties.properties.limits.maxViewports;
    }

    u32 GetMaxUserClipDistances() const {
        return properties.properties.limits.maxClipDistances;
    }

    bool SupportsConditionalBarriers() const {
        return supports_conditional_barriers;
    }

    bool SupportsMultiViewport() const {
        return features2.features.multiViewport;
    }

    bool IsKhrMaintenance1Supported() const {
        return extensions.maintenance1;
    }

    bool IsKhrMaintenance2Supported() const {
        return extensions.maintenance2;
    }

    bool IsKhrMaintenance3Supported() const {
        return extensions.maintenance3;
    }

    bool IsKhrMaintenance4Supported() const {
        return extensions.maintenance4;
    }

    bool IsKhrMaintenance5Supported() const {
        return extensions.maintenance5;
    }

    bool SupportsPolygonModePointSize() const {
        return extensions.maintenance5 && properties.maintenance5.polygonModePointSize;
    }

    bool SupportsDepthStencilSwizzleOne() const {
        return extensions.maintenance5 && properties.maintenance5.depthStencilSwizzleOneSupport;
    }

    bool SupportsEarlyFragmentTests() const {
        return extensions.maintenance5 &&
               properties.maintenance5.earlyFragmentMultisampleCoverageAfterSampleCounting &&
               properties.maintenance5.earlyFragmentSampleMaskTestBeforeSampleCounting;
    }

    bool IsKhrMaintenance6Supported() const {
        return extensions.maintenance6;
    }

    bool IsKhrMaintenance7Supported() const {
        return extensions.maintenance7;
    }

    bool IsKhrMaintenance8Supported() const {
#ifdef VK_KHR_maintenance8
        return features.maintenance8.maintenance8;
#else
        return false;
#endif
    }

    bool SupportsUint8Indices() const {
        return features.bit8_storage.storageBuffer8BitAccess &&
               features.bit16_storage.storageBuffer16BitAccess;
    }

    [[nodiscard]] static constexpr bool CheckBrokenCompute(VkDriverId driver_id,
                                                           u32 driver_version) {
        if (driver_id == VK_DRIVER_ID_INTEL_PROPRIETARY_WINDOWS) {
            const u32 major = VK_API_VERSION_MAJOR(driver_version);
            const u32 minor = VK_API_VERSION_MINOR(driver_version);
            const u32 patch = VK_API_VERSION_PATCH(driver_version);
            if (major == 0 && minor == 405 && patch < 286) {
                LOG_WARNING(
                    Render_Vulkan,
                    "Intel proprietary drivers 0.405.0 until 0.405.286 have broken compute");
                return true;
            }
        }
        return false;
    }

    bool IsNvidia() const noexcept {
        return properties.driver.driverID == VK_DRIVER_ID_NVIDIA_PROPRIETARY;
    }

    bool IsMoltenVK() const noexcept {
        return properties.driver.driverID == VK_DRIVER_ID_MOLTENVK;
    }

    u32 GetMinVertexInputBindingStrideAlignment() const noexcept {
        return IsMoltenVK() ? 4 : 1;
    }

    NvidiaArchitecture GetNvidiaArch() const noexcept {
        return nvidia_arch;
    }

    void InitializeGPULogging();
    void ShutdownGPULogging();

private:
    VmaAllocator CreateAllocator(bool externally_synchronized) const;

    bool SupportsBindlessTableOf(u32 images) const;

    bool GetSuitability(bool requires_swapchain);

    void RemoveUnsuitableExtensions();

    void RemoveExtension(bool& extension, const std::string& extension_name);
    void RemoveExtensionIfUnsuitable(bool is_suitable, const std::string& extension_name);

    template <typename Feature>
    void RemoveExtensionFeature(bool& extension, Feature& feature,
                                const std::string& extension_name);
    template <typename Feature>
    void RemoveExtensionFeatureIfUnsuitable(bool is_suitable, Feature& feature,
                                            const std::string& extension_name);

    void SetupFamilies(VkSurfaceKHR surface);

    void CollectToolingInfo();

    void CollectPhysicalMemoryInfo();

    std::vector<VkDeviceQueueCreateInfo> GetDeviceQueueCreateInfos() const;

    bool ComputeIsOptimalAstcSupported() const;

    bool TestDepthStencilBlits(VkFormat format) const;

    void LoadStaticPipelineCache();
    void SaveStaticPipelineCache() const;

private:
    VkInstance instance;
    VmaAllocator allocator{};
    mutable std::mutex separate_pools_mutex;
    mutable std::array<std::array<VmaPool, VK_MAX_MEMORY_TYPES>, 3> separate_pools{};
    vk::DeviceDispatch dld;
    vk::PhysicalDevice physical;
    vk::Device logical;
    vk::Queue graphics_queue;
    vk::Queue present_queue;
    vk::PipelineCache static_pipeline_cache;
    bool owns_static_pipeline_cache{};
    u32 instance_version{};
    u32 graphics_family{};
    u32 present_family{};
    bool graphics_family_sparse_binding{};

    struct Extensions {
#define EXTENSION(prefix, macro_name, var_name) bool var_name{};
#define FEATURE(prefix, struct_name, macro_name, var_name) bool var_name{};

        FOR_EACH_VK_FEATURE_1_1(FEATURE);
        FOR_EACH_VK_FEATURE_1_2(FEATURE);
        FOR_EACH_VK_FEATURE_1_3(FEATURE);
        FOR_EACH_VK_FEATURE_1_4(FEATURE);
        FOR_EACH_VK_FEATURE_EXT(FEATURE);
        FOR_EACH_VK_EXTENSION(EXTENSION);

#undef EXTENSION
#undef FEATURE
    };

    struct Features {
#define FEATURE_CORE(prefix, struct_name, macro_name, var_name)                                    \
    VkPhysicalDevice##struct_name##Features var_name{};
#define FEATURE_EXT(prefix, struct_name, macro_name, var_name)                                     \
    VkPhysicalDevice##struct_name##Features##prefix var_name{};

        FOR_EACH_VK_FEATURE_1_1(FEATURE_CORE);
        FOR_EACH_VK_FEATURE_1_2(FEATURE_CORE);
        FOR_EACH_VK_FEATURE_1_3(FEATURE_CORE);
        FOR_EACH_VK_FEATURE_1_4(FEATURE_CORE);
        FOR_EACH_VK_FEATURE_EXT(FEATURE_EXT);

#undef FEATURE_CORE
#undef FEATURE_EXT

        VkPhysicalDeviceFeatures features{};
    };

    struct Properties {
        VkPhysicalDeviceDriverProperties driver{};
        VkPhysicalDeviceSubgroupProperties subgroup_properties{};
        VkPhysicalDeviceFloatControlsProperties float_controls{};
        VkPhysicalDevicePushDescriptorPropertiesKHR push_descriptor{};
        VkPhysicalDeviceDescriptorBufferPropertiesEXT descriptor_buffer{};
        VkPhysicalDeviceSubgroupSizeControlProperties subgroup_size_control{};
        VkPhysicalDeviceTransformFeedbackPropertiesEXT transform_feedback{};
        VkPhysicalDeviceMaintenance5PropertiesKHR maintenance5{};
        VkPhysicalDeviceGraphicsPipelineLibraryPropertiesEXT graphics_pipeline_library{};
        VkPhysicalDeviceMeshShaderPropertiesEXT mesh_shader{};
        VkPhysicalDeviceDepthStencilResolveProperties depth_stencil_resolve{};
        VkPhysicalDeviceSampleLocationsPropertiesEXT sample_locations{};
        VkPhysicalDeviceCustomBorderColorPropertiesEXT custom_border_color{};
        VkPhysicalDeviceCooperativeMatrixPropertiesKHR cooperative_matrix{};
        VkPhysicalDeviceDescriptorIndexingProperties descriptor_indexing{};

        VkPhysicalDeviceProperties properties{};
    };

    Extensions extensions{};
    Features features{};
    Properties properties{};

    VkPhysicalDeviceFeatures2 features2{};
    VkPhysicalDeviceProperties2 properties2{};

    bool is_optimal_astc_supported{};
    bool is_blit_depth24_stencil8_supported{};
    bool is_blit_depth32_stencil8_supported{};
    bool is_warp_potentially_bigger{};
    bool float16_math{};
    bool is_integrated{};
    bool is_virtual{};
    bool is_non_gpu{};
    bool has_broken_compute{};
    bool has_broken_cube_compatibility{};
    bool host_float16_supported{};
    bool has_broken_descriptor_aliasing{};
    bool has_broken_parallel_compiling{};
    bool has_renderdoc{};
    bool has_nsight_graphics{};
    bool has_radeon_gpu_profiler{};
    bool supports_d24_depth{};
    bool must_emulate_scaled_formats{};
    bool dynamic_state2_patch_control_points{};
    bool dynamic_state3_blending{};
    bool dynamic_state3_enables{};
    bool dynamic_state3_depth_clamp_enable{};
    bool dynamic_state3_polygon_mode{};
    bool dynamic_state3_provoking_vertex_mode{};
    bool dynamic_state3_logic_op_enable{};
    bool dynamic_state3_line_raster_mode{};
    bool dynamic_state3_conservative_raster_mode{};
    bool dynamic_state3_line_stipple_enable{};
    bool dynamic_state3_alpha_to_coverage{};
    bool dynamic_state3_alpha_to_one{};
    bool supports_conditional_barriers{};
    mutable std::atomic<size_t> custom_border_color_samplers_used{};
    u64 device_access_memory{};
    u32 sets_per_pool{};
    NvidiaArchitecture nvidia_arch{NvidiaArchitecture::Arch_AmpereOrNewer};

    std::set<std::string, std::less<>> supported_extensions;
    std::set<std::string, std::less<>> loaded_extensions;
    bool streamline_extensions{};
    bool streamline_attached{};
    std::vector<size_t> valid_heap_memory;
    size_t main_heap{};
    u64 heap_size_limit{};

    ::Common::unordered_map<VkFormat, VkFormatProperties> format_properties;

    std::unique_ptr<NsightAftermathTracker> nsight_aftermath_tracker;
};

}
