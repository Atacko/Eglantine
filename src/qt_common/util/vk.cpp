// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: 2023 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <utility>
#include <vector>

#include "qt_common/qt_common.h"

#include "common/dynamic_library.h"
#include "common/logging.h"
#include "qt_common/util/vk.h"
#include "video_core/vulkan_common/vk_enum_string_helper.h"
#include "video_core/vulkan_common/vulkan_device.h"
#include "video_core/vulkan_common/vulkan_instance.h"
#include "video_core/vulkan_common/vulkan_library.h"
#include "video_core/vulkan_common/vulkan_surface.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"
#include "vulkan/vulkan_core.h"

class QWindow;

namespace VkDeviceInfo {
Record::Record(std::string_view name_, const std::vector<VkPresentModeKHR>& vsync_modes_,
               bool has_broken_compute_, Capabilities capabilities_)
    : name{name_}, vsync_support{vsync_modes_}, has_broken_compute{has_broken_compute_},
      capabilities{std::move(capabilities_)} {}

Record::~Record() = default;

void PopulateRecords(std::vector<Record>& records, QWindow* window) {
    using namespace Vulkan;

    QWindow test_window(window);
    test_window.setSurfaceType(QWindow::VulkanSurface);
    test_window.create();
    auto wsi = QtCommon::GetWindowSystemInfo(&test_window);

    vk::InstanceDispatch dld;
    const auto library = OpenLibrary();
    vk::Instance instance;
    if (const VkResult result = TryCreateInstance(*library, dld, VK_API_VERSION_1_1, instance,
                                                  wsi.type);
        result != VK_SUCCESS) {
        LOG_ERROR(Frontend, "Failed to create a Vulkan instance for device enumeration: {}",
                  string_VkResult(result));
        return;
    }
    std::vector<VkPhysicalDevice> physical_devices;
    if (const VkResult result = instance.EnumeratePhysicalDevices(physical_devices);
        result != VK_SUCCESS) {
        LOG_ERROR(Frontend, "Failed to enumerate Vulkan devices: {}", string_VkResult(result));
        return;
    }
    vk::SurfaceKHR surface;
    if (const VkResult result = TryCreateSurface(instance, wsi, surface); result != VK_SUCCESS) {
        LOG_ERROR(Frontend, "Failed to create a surface for device enumeration: {}",
                  string_VkResult(result));
        return;
    }

    records.clear();
    records.reserve(physical_devices.size());
    for (const VkPhysicalDevice device : physical_devices) {
        const auto physical_device = vk::PhysicalDevice(device, dld);
        std::string name = physical_device.GetProperties().deviceName;

        std::vector<VkPresentModeKHR> present_modes;
        if (const VkResult result = physical_device.GetSurfacePresentModesKHR(*surface, present_modes);
            result != VK_SUCCESS) {
            LOG_WARNING(Frontend, "Could not list present modes for {}: {}", name,
                        string_VkResult(result));
            continue;
        }

        VkPhysicalDeviceDriverProperties driver_properties{};
        driver_properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES;
        driver_properties.pNext = nullptr;
        VkPhysicalDeviceProperties2 properties{};
        properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2_KHR;
        properties.pNext = &driver_properties;
        dld.vkGetPhysicalDeviceProperties2(physical_device, &properties);

        const auto driverID = driver_properties.driverID;

        bool has_broken_compute{
            Vulkan::Device::CheckBrokenCompute(driverID, properties.properties.driverVersion)};

        std::string driver_string = Vulkan::vk::GetDriverName(driver_properties);

        if (driver_string.empty())
            driver_string = "Unknown";

        name = fmt::format("{} ({})", name, driver_string);

        Capabilities capabilities;
        capabilities.vendor_id = properties.properties.vendorID;
        capabilities.driver_id = static_cast<u32>(driverID);
        std::vector<VkExtensionProperties> extensions;
        if (const VkResult result = physical_device.EnumerateDeviceExtensionProperties(extensions);
            result == VK_SUCCESS) {
            for (const auto& extension : extensions) {
                capabilities.extensions.emplace_back(extension.extensionName);
            }
        } else {
            LOG_WARNING(Frontend, "Could not list the extensions of {}: {}", name,
                        string_VkResult(result));
        }

        records.push_back(
            VkDeviceInfo::Record(name, present_modes, has_broken_compute, std::move(capabilities)));
    }
}

}
