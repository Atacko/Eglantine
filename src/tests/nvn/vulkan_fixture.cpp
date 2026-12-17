// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include "tests/nvn/vulkan_fixture.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <fmt/format.h>

#include "video_core/vulkan_common/vulkan_instance.h"
#include "video_core/vulkan_common/vulkan_library.h"

namespace {

using NvnTest::HeadlessVulkan;

constexpr const char* DeviceEnv = "EDEN_TEST_VK_DEVICE";
constexpr const char* RequireEnv = "EDEN_TEST_REQUIRE_GPU";
constexpr const char* ReportEnv = "EDEN_TEST_VK_REPORT";
constexpr const char* NvnHleEnv = "EDEN_NX2_NVN_HLE";

void SetEnvironment(const char* name, const char* value) {
#ifdef _WIN32
    _putenv_s(name, value != nullptr ? value : "");
#else
    if (value != nullptr) {
        setenv(name, value, 1);
    } else {
        unsetenv(name);
    }
#endif
}

std::string GetEnv(const char* name) {
    const char* value = std::getenv(name);
    return value == nullptr ? std::string{} : std::string{value};
}

bool EnvEnabled(const char* name) {
    const char* value = std::getenv(name);
    return value != nullptr && value[0] != '\0' && std::strcmp(value, "0") != 0;
}

std::string Trim(std::string_view text) {
    const size_t begin = text.find_first_not_of(" \t\r\n");
    if (begin == std::string_view::npos) {
        return {};
    }
    const size_t end = text.find_last_not_of(" \t\r\n");
    return std::string{text.substr(begin, end - begin + 1)};
}

std::string Lower(std::string_view text) {
    std::string result;
    result.reserve(text.size());
    for (const char character : text) {
        result.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(character))));
    }
    return result;
}

bool StartsWithIgnoreCase(std::string_view text, std::string_view prefix) {
    if (text.size() < prefix.size()) {
        return false;
    }
    for (size_t index = 0; index < prefix.size(); ++index) {
        const auto left = static_cast<unsigned char>(text[index]);
        const auto right = static_cast<unsigned char>(prefix[index]);
        if (std::tolower(left) != std::tolower(right)) {
            return false;
        }
    }
    return true;
}

enum class SelectorKind {
    Index,
    Vendor,
    Name,
};

struct DeviceSelector {
    SelectorKind kind{SelectorKind::Index};
    size_t index{0};
    u32 vendor{0};
    std::string name;
    bool explicit_selector{false};
    std::string error;
};

DeviceSelector ParseSelector(std::string_view raw) {
    DeviceSelector selector;
    const std::string trimmed = Trim(raw);
    if (trimmed.empty()) {
        return selector;
    }
    selector.explicit_selector = true;
    if (StartsWithIgnoreCase(trimmed, "vendor:")) {
        selector.kind = SelectorKind::Vendor;
        std::string_view digits{trimmed};
        digits.remove_prefix(7);
        if (digits.starts_with("0x") || digits.starts_with("0X")) {
            digits.remove_prefix(2);
        }
        if (digits.empty()) {
            selector.error = fmt::format("invalid vendor selector in {}={}", DeviceEnv, trimmed);
            return selector;
        }
        u64 value = 0;
        const auto [end, error] =
            std::from_chars(digits.data(), digits.data() + digits.size(), value, 16);
        if (error != std::errc{} || end != digits.data() + digits.size() || value > 0xffffffffULL) {
            selector.error = fmt::format("invalid vendor selector in {}={}", DeviceEnv, trimmed);
            return selector;
        }
        selector.vendor = static_cast<u32>(value);
        return selector;
    }
    const bool decimal = std::ranges::all_of(trimmed, [](char character) {
        return std::isdigit(static_cast<unsigned char>(character)) != 0;
    });
    if (decimal) {
        selector.kind = SelectorKind::Index;
        size_t value = 0;
        const auto [end, error] =
            std::from_chars(trimmed.data(), trimmed.data() + trimmed.size(), value);
        if (error != std::errc{} || end != trimmed.data() + trimmed.size()) {
            selector.index = static_cast<size_t>(-1);
        } else {
            selector.index = value;
        }
        return selector;
    }
    selector.kind = SelectorKind::Name;
    selector.name = Lower(trimmed);
    return selector;
}

bool Matches(const DeviceSelector& selector, size_t index,
             const VkPhysicalDeviceProperties& properties) {
    switch (selector.kind) {
    case SelectorKind::Index:
        return index == selector.index;
    case SelectorKind::Vendor:
        return properties.vendorID == selector.vendor;
    case SelectorKind::Name:
        return Lower(properties.deviceName).find(selector.name) != std::string::npos;
    }
    return false;
}

std::string DeviceList(const std::vector<VkPhysicalDevice>& devices,
                       const Vulkan::vk::InstanceDispatch& dld) {
    std::string list;
    for (size_t index = 0; index < devices.size(); ++index) {
        const VkPhysicalDeviceProperties properties =
            Vulkan::vk::PhysicalDevice(devices[index], dld).GetProperties();
        if (!list.empty()) {
            list += ", ";
        }
        list += fmt::format("{}: {} (vendor 0x{:04x})", index, properties.deviceName,
                            properties.vendorID);
    }
    return list;
}

std::string JsonEscape(std::string_view text) {
    std::string result;
    result.reserve(text.size());
    for (const char character : text) {
        switch (character) {
        case '"':
            result += "\\\"";
            break;
        case '\\':
            result += "\\\\";
            break;
        case '\b':
            result += "\\b";
            break;
        case '\f':
            result += "\\f";
            break;
        case '\n':
            result += "\\n";
            break;
        case '\r':
            result += "\\r";
            break;
        case '\t':
            result += "\\t";
            break;
        default:
            if (static_cast<unsigned char>(character) < 0x20) {
                result += fmt::format("\\u{:04x}", static_cast<unsigned>(character));
            } else {
                result.push_back(character);
            }
            break;
        }
    }
    return result;
}

void WriteDeviceReport(Vulkan::Device& device, const Vulkan::vk::PhysicalDevice& physical) {
    static std::once_flag reported;
    std::call_once(reported, [&device, &physical] {
        const VkPhysicalDeviceProperties properties = physical.GetProperties();
        VkPhysicalDeviceDriverProperties driver{};
        driver.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES;
        VkPhysicalDeviceProperties2 properties2{};
        properties2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
        properties2.pNext = &driver;
        physical.GetProperties2(properties2);
        const std::string driver_name =
            driver.driverName[0] != '\0' ? std::string{driver.driverName} : device.GetDriverName();
        const std::string driver_info = driver.driverInfo;
        std::fprintf(stderr, "nvn-test-device: %s (%s %s)\n", properties.deviceName,
                     driver_name.c_str(), driver_info.c_str());
        std::fflush(stderr);
        const char* report_path = std::getenv(ReportEnv);
        if (report_path == nullptr || report_path[0] == '\0') {
            return;
        }
        std::ofstream out(report_path, std::ios::binary | std::ios::trunc);
        if (!out) {
            std::fprintf(stderr, "nvn-test-device: cannot write report %s\n", report_path);
            return;
        }
        out << "{\n";
        out << "  \"deviceName\": \"" << JsonEscape(properties.deviceName) << "\",\n";
        out << "  \"vendorID\": " << properties.vendorID << ",\n";
        out << "  \"deviceID\": " << properties.deviceID << ",\n";
        out << "  \"driverName\": \"" << JsonEscape(driver_name) << "\",\n";
        out << "  \"driverInfo\": \"" << JsonEscape(driver_info) << "\",\n";
        out << "  \"apiVersion\": " << properties.apiVersion << ",\n";
        out << "  \"driverVersion\": " << properties.driverVersion << ",\n";
        out << "  \"enabledDeviceExtensions\": [";
        const auto& extensions = device.GetEnabledExtensions();
        bool first = true;
        for (const std::string& extension : extensions) {
            if (!first) {
                out << ", ";
            }
            first = false;
            out << '"' << JsonEscape(extension) << '"';
        }
        out << "]\n";
        out << "}\n";
        out.flush();
        if (!out) {
            std::fprintf(stderr, "nvn-test-device: failed to write report %s\n", report_path);
        }
    });
}

}

namespace NvnTest {

struct HeadlessVulkanState {
    bool saved_program{};
    bool program{};
    bool saved_graphics_path{};
    Settings::GraphicsPath graphics_path{};
    bool saved_pipeline_library{};
    bool pipeline_library{};
    bool cleared_env{};
    std::optional<std::string> env;

    ~HeadlessVulkanState() {
        if (cleared_env) {
            SetEnvironment(NvnHleEnv, env ? env->c_str() : nullptr);
        }
        if (saved_pipeline_library) {
            Settings::values.nvn_pipeline_library.SetValue(pipeline_library);
        }
        if (saved_graphics_path) {
            Settings::values.graphics_path.SetValue(graphics_path);
        }
        if (saved_program) {
            Settings::SetCurrentProgramIsSwitch2(program);
        }
    }
};

HeadlessVulkan::~HeadlessVulkan() = default;

std::unique_ptr<HeadlessVulkan> MakeHeadlessVulkan(HeadlessVulkanOptions options) {
    const std::string raw_selector = GetEnv(DeviceEnv);
    const bool require_gpu = EnvEnabled(RequireEnv);
    const DeviceSelector selector = ParseSelector(raw_selector);
    const std::string selector_label =
        selector.explicit_selector ? fmt::format("{}={}", DeviceEnv, Trim(raw_selector))
                                   : std::string{"default device"};
    if (!selector.error.empty()) {
        FAIL(fmt::format("{}", selector.error));
    }
    const auto fail = [&](const std::string& message) -> std::unique_ptr<HeadlessVulkan> {
        if (selector.explicit_selector || require_gpu) {
            FAIL(fmt::format("{} ({}; {})", message, selector_label,
                             require_gpu ? fmt::format("{} is set", RequireEnv)
                                         : std::string{"no device available"}));
        }
        return nullptr;
    };
    try {
        auto result = std::make_unique<HeadlessVulkan>();
        result->library = Vulkan::OpenLibrary(nullptr);
        if (!result->library) {
            return fail("no Vulkan library available for headless tests");
        }
        result->dld = std::make_unique<Vulkan::vk::InstanceDispatch>();
        result->instance = Vulkan::CreateInstance(*result->library, *result->dld,
                                                  VK_API_VERSION_1_1,
                                                  Core::Frontend::WindowSystemType::Headless, false);
        const std::vector<VkPhysicalDevice> devices = result->instance.EnumeratePhysicalDevices();
        if (devices.empty()) {
            if (selector.explicit_selector) {
                FAIL(fmt::format("{} matched no Vulkan device (no physical devices available)",
                                 selector_label));
            }
            return fail("no Vulkan device available for headless tests");
        }
        std::optional<size_t> selected;
        for (size_t index = 0; index < devices.size(); ++index) {
            const VkPhysicalDeviceProperties properties =
                Vulkan::vk::PhysicalDevice(devices[index], *result->dld).GetProperties();
            if (Matches(selector, index, properties)) {
                selected = index;
                break;
            }
        }
        if (!selected) {
            if (selector.explicit_selector) {
                FAIL(fmt::format("{} matched no Vulkan device; available: {}", selector_label,
                                 DeviceList(devices, *result->dld)));
            }
            return fail("no Vulkan device available for headless tests");
        }
        const Vulkan::vk::PhysicalDevice physical{devices[*selected], *result->dld};
        if (options.nvn_hle || options.graphics_path || options.nvn_pipeline_library) {
            result->state = std::make_unique<HeadlessVulkanState>();
            if (options.nvn_hle || options.graphics_path) {
                result->state->saved_program = true;
                result->state->program = Settings::CurrentProgramIsSwitch2();
                Settings::SetCurrentProgramIsSwitch2(true);
                result->state->saved_graphics_path = true;
                result->state->graphics_path = Settings::values.graphics_path.GetValue();
                const Settings::GraphicsPath path =
                    options.graphics_path.value_or(
                        options.nvn_hle && !*options.nvn_hle
                            ? Settings::GraphicsPath::Emulated
                            : Settings::GraphicsPath::Hle);
                Settings::values.graphics_path.SetValue(path);
                result->state->cleared_env = true;
                if (const char* env = std::getenv(NvnHleEnv)) {
                    result->state->env = std::string{env};
                }
                SetEnvironment(NvnHleEnv, nullptr);
            }
            if (options.nvn_pipeline_library) {
                result->state->saved_pipeline_library = true;
                result->state->pipeline_library =
                    Settings::values.nvn_pipeline_library.GetValue();
                Settings::values.nvn_pipeline_library.SetValue(*options.nvn_pipeline_library);
            }
        }
        result->device = std::make_unique<Vulkan::Device>(*result->instance, physical,
                                                          VK_NULL_HANDLE, *result->dld);
        WriteDeviceReport(*result->device, physical);
        return result;
    } catch (const Vulkan::vk::Exception& error) {
        return fail(fmt::format("Vulkan device creation failed: {}", error.what()));
    } catch (const std::exception& error) {
        return fail(fmt::format("Vulkan device creation failed: {}", error.what()));
    }
}

}
