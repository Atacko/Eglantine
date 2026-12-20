// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: 2014 Citra Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "common/common_funcs.h"
#include "common/common_types.h"
#include "core/frontend/framebuffer_layout.h"
#include "video_core/gpu.h"
#include "video_core/rasterizer_interface.h"

namespace Core::Frontend {
class EmuWindow;
class GraphicsContext;
}

namespace VideoCommon::Nvn {
class Sink;
}

namespace VideoCore {

struct RendererSettings {
    std::atomic<bool> screenshot_requested{false};
    void* screenshot_bits{};
    std::function<void(bool)> screenshot_complete_callback;
    std::function<void(std::string)> screenshot_failed_callback;
    Layout::FramebufferLayout screenshot_framebuffer_layout;
    Service::Nvnflinger::LayerStackId screenshot_layer_stack{Service::Nvnflinger::LayerStackId::Default};
    std::atomic<bool> screenshot_claimed{false};

    [[nodiscard]] bool ClaimScreenshot() {
        if (!screenshot_requested.load() || screenshot_claimed.exchange(true)) {
            return false;
        }
        if (!screenshot_requested.load()) {
            screenshot_claimed.store(false);
            return false;
        }
        return true;
    }

    void ReleaseScreenshotClaim() {
        screenshot_claimed.store(false);
    }

    void FinishScreenshot() {
        screenshot_requested.store(false);
        screenshot_claimed.store(false);
    }

    void FailScreenshot(std::string error) {
        if (screenshot_failed_callback) {
            screenshot_failed_callback(std::move(error));
        } else {
            screenshot_complete_callback(false);
        }
        FinishScreenshot();
    }

    [[nodiscard]] bool CancelScreenshot() {
        if (!screenshot_requested.load()) {
            return true;
        }
        if (screenshot_claimed.exchange(true)) {
            return false;
        }
        screenshot_requested.store(false);
        screenshot_claimed.store(false);
        return true;
    }
};

class RendererBase {
public:
    YUZU_NON_COPYABLE(RendererBase);
    YUZU_NON_MOVEABLE(RendererBase);

    explicit RendererBase(Core::Frontend::EmuWindow& window,
                          std::unique_ptr<Core::Frontend::GraphicsContext> context);
    virtual ~RendererBase();

    virtual void Composite(std::span<const Tegra::FramebufferConfig> layers) = 0;

    virtual std::vector<u8> GetAppletCaptureBuffer() = 0;

    [[nodiscard]] virtual RasterizerInterface* ReadRasterizer() = 0;

    [[nodiscard]] virtual std::string GetDeviceVendor() const = 0;

    [[nodiscard]] virtual std::string GetDeviceName() const = 0;

    [[nodiscard]] virtual VideoCommon::Nvn::Sink* NvnSink() {
        return nullptr;
    }

    struct DeviceMemory {
        u64 used;
        u64 total;
    };

    [[nodiscard]] virtual std::optional<DeviceMemory> GetDeviceMemory() const {
        return std::nullopt;
    }


    [[nodiscard]] f32 GetCurrentFPS() const {
        return m_current_fps;
    }

    [[nodiscard]] int GetCurrentFrame() const {
        return m_current_frame;
    }

    [[nodiscard]] Core::Frontend::GraphicsContext& Context() {
        return *context;
    }

    [[nodiscard]] const Core::Frontend::GraphicsContext& Context() const {
        return *context;
    }

    [[nodiscard]] Core::Frontend::EmuWindow& GetRenderWindow() {
        return render_window;
    }

    [[nodiscard]] const Core::Frontend::EmuWindow& GetRenderWindow() const {
        return render_window;
    }

    [[nodiscard]] RendererSettings& Settings() {
        return renderer_settings;
    }

    [[nodiscard]] const RendererSettings& Settings() const {
        return renderer_settings;
    }

    void RefreshBaseSettings();

    bool IsScreenshotPending() const;

    void RequestScreenshot(void* data, std::function<void(bool)> callback,
                           const Layout::FramebufferLayout& layout,
                           Service::Nvnflinger::LayerStackId layer_stack =
                               Service::Nvnflinger::LayerStackId::Default,
                           std::function<void(std::string)> failed = {});

    [[nodiscard]] bool CancelScreenshot();

protected:
    Core::Frontend::EmuWindow& render_window;
    std::unique_ptr<Core::Frontend::GraphicsContext> context;
    f32 m_current_fps = 0.0f;
    int m_current_frame = 0;

    RendererSettings renderer_settings;
};

}
