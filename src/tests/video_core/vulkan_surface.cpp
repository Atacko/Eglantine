// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "video_core/vulkan_common/vulkan_surface.h"

TEST_CASE("Vulkan surface creation reports unsupported window systems", "[vulkan_surface]") {
    const Vulkan::vk::InstanceDispatch dispatch{};
    const Vulkan::vk::Instance instance{VK_NULL_HANDLE, dispatch};
    Vulkan::vk::SurfaceKHR surface;

    REQUIRE(Vulkan::TryCreateSurface(instance, {}, surface) == VK_ERROR_INITIALIZATION_FAILED);
    REQUIRE_FALSE(static_cast<bool>(surface));
}

TEST_CASE("Vulkan instance creation returns the driver's failure", "[vulkan_surface]") {
    struct Probe {
        static VKAPI_ATTR VkResult VKAPI_CALL Create(const VkInstanceCreateInfo*,
                                                    const VkAllocationCallbacks*, VkInstance*) {
            return VK_ERROR_INCOMPATIBLE_DRIVER;
        }
    };
    Vulkan::vk::InstanceDispatch dispatch{};
    dispatch.vkCreateInstance = Probe::Create;
    Vulkan::vk::Instance instance;

    REQUIRE(Vulkan::vk::Instance::Create({}, {}, dispatch, instance) ==
            VK_ERROR_INCOMPATIBLE_DRIVER);
    REQUIRE_FALSE(static_cast<bool>(instance));
}

TEST_CASE("Vulkan device enumeration preserves the output on failure", "[vulkan_surface]") {
    struct Probe {
        static VKAPI_ATTR VkResult VKAPI_CALL Enumerate(VkInstance, uint32_t* count,
                                                       VkPhysicalDevice* devices) {
            if (!devices) {
                *count = 2;
                return VK_SUCCESS;
            }
            return VK_ERROR_INITIALIZATION_FAILED;
        }
    };
    Vulkan::vk::InstanceDispatch dispatch{};
    dispatch.vkEnumeratePhysicalDevices = Probe::Enumerate;
    const Vulkan::vk::Instance instance{VK_NULL_HANDLE, dispatch};
    std::vector<VkPhysicalDevice> devices{VK_NULL_HANDLE};

    REQUIRE(instance.EnumeratePhysicalDevices(devices) == VK_ERROR_INITIALIZATION_FAILED);
    REQUIRE(devices.size() == 1);
}

TEST_CASE("Vulkan render pass creation reports driver rejection", "[vulkan_surface]") {
    struct Probe {
        static VKAPI_ATTR VkResult VKAPI_CALL Create(VkDevice, const VkRenderPassCreateInfo*,
                                                    const VkAllocationCallbacks*, VkRenderPass*) {
            return VK_ERROR_FORMAT_NOT_SUPPORTED;
        }

        static VKAPI_ATTR VkResult VKAPI_CALL Create2(VkDevice, const VkRenderPassCreateInfo2*,
                                                      const VkAllocationCallbacks*, VkRenderPass*) {
            return VK_ERROR_OUT_OF_DEVICE_MEMORY;
        }
    };
    Vulkan::vk::DeviceDispatch dispatch{};
    dispatch.vkCreateRenderPass = Probe::Create;
    dispatch.vkCreateRenderPass2 = Probe::Create2;
    const Vulkan::vk::Device device{VK_NULL_HANDLE, dispatch};
    Vulkan::vk::RenderPass render_pass;

    REQUIRE(device.CreateRenderPass({}, render_pass) == VK_ERROR_FORMAT_NOT_SUPPORTED);
    REQUIRE_FALSE(static_cast<bool>(render_pass));
    REQUIRE(device.CreateRenderPass2({}, render_pass) == VK_ERROR_OUT_OF_DEVICE_MEMORY);
    REQUIRE_FALSE(static_cast<bool>(render_pass));
}

TEST_CASE("Vulkan shader module creation returns the driver rejection", "[vulkan_surface]") {
    struct Probe {
        static VKAPI_ATTR VkResult VKAPI_CALL Create(VkDevice, const VkShaderModuleCreateInfo*,
                                                     const VkAllocationCallbacks*, VkShaderModule*) {
            return VK_ERROR_INVALID_SHADER_NV;
        }
    };
    Vulkan::vk::DeviceDispatch dispatch{};
    dispatch.vkCreateShaderModule = Probe::Create;
    const Vulkan::vk::Device device{VK_NULL_HANDLE, dispatch};
    Vulkan::vk::ShaderModule module;

    REQUIRE(device.CreateShaderModule({}, module) == VK_ERROR_INVALID_SHADER_NV);
    REQUIRE_FALSE(static_cast<bool>(module));
}

#if defined(VK_USE_PLATFORM_XLIB_KHR) && !defined(__HAIKU__) && !defined(__ANDROID__)
namespace {

VKAPI_ATTR VkResult VKAPI_CALL RejectXlibSurface(VkInstance, const VkXlibSurfaceCreateInfoKHR*,
                                               const VkAllocationCallbacks*, VkSurfaceKHR*) {
    return VK_ERROR_OUT_OF_HOST_MEMORY;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetTestInstanceProc(VkInstance, const char*) {
    return reinterpret_cast<PFN_vkVoidFunction>(RejectXlibSurface);
}

}

TEST_CASE("Vulkan surface creation preserves driver errors", "[vulkan_surface]") {
    Vulkan::vk::InstanceDispatch dispatch{};
    dispatch.vkGetInstanceProcAddr = GetTestInstanceProc;
    const Vulkan::vk::Instance instance{VK_NULL_HANDLE, dispatch};
    const Core::Frontend::EmuWindow::WindowSystemInfo window{
        .type = Core::Frontend::WindowSystemType::X11,
    };
    Vulkan::vk::SurfaceKHR surface;

    REQUIRE(Vulkan::TryCreateSurface(instance, window, surface) == VK_ERROR_OUT_OF_HOST_MEMORY);
    REQUIRE_FALSE(static_cast<bool>(surface));
}
#endif

TEST_CASE("Vulkan present mode enumeration retries a changed count", "[vulkan_surface]") {
    struct Probe {
        static VKAPI_ATTR VkResult VKAPI_CALL Query(VkPhysicalDevice device, VkSurfaceKHR,
                                                    u32* count, VkPresentModeKHR* modes) {
            auto& probe = *reinterpret_cast<Probe*>(device);
            if (!modes) {
                *count = probe.fetched ? 2 : 1;
                return VK_SUCCESS;
            }
            if (!probe.fetched) {
                probe.fetched = true;
                modes[0] = VK_PRESENT_MODE_FIFO_KHR;
                return VK_INCOMPLETE;
            }
            modes[0] = VK_PRESENT_MODE_FIFO_KHR;
            modes[1] = VK_PRESENT_MODE_MAILBOX_KHR;
            return VK_SUCCESS;
        }

        bool fetched{};
    } probe;
    Vulkan::vk::InstanceDispatch dispatch{};
    dispatch.vkGetPhysicalDeviceSurfacePresentModesKHR = Probe::Query;
    const Vulkan::vk::PhysicalDevice device{reinterpret_cast<VkPhysicalDevice>(&probe), dispatch};
    std::vector<VkPresentModeKHR> modes;

    REQUIRE(device.GetSurfacePresentModesKHR(VK_NULL_HANDLE, modes) == VK_SUCCESS);
    const std::vector expected{VK_PRESENT_MODE_FIFO_KHR, VK_PRESENT_MODE_MAILBOX_KHR};
    REQUIRE(modes == expected);
}

TEST_CASE("A failed Vulkan enumeration keeps the previous result", "[vulkan_surface]") {
    struct Probe {
        static VKAPI_ATTR VkResult VKAPI_CALL Query(VkPhysicalDevice, VkSurfaceKHR, u32* count,
                                                    VkPresentModeKHR* modes) {
            *count = 1;
            if (!modes) {
                return VK_SUCCESS;
            }
            modes[0] = VK_PRESENT_MODE_FIFO_KHR;
            return VK_ERROR_SURFACE_LOST_KHR;
        }
    };
    Vulkan::vk::InstanceDispatch dispatch{};
    dispatch.vkGetPhysicalDeviceSurfacePresentModesKHR = Probe::Query;
    const Vulkan::vk::PhysicalDevice device{VK_NULL_HANDLE, dispatch};
    const std::vector previous{VK_PRESENT_MODE_MAILBOX_KHR};
    auto modes = previous;

    REQUIRE(device.GetSurfacePresentModesKHR(VK_NULL_HANDLE, modes) == VK_ERROR_SURFACE_LOST_KHR);
    REQUIRE(modes == previous);
}
