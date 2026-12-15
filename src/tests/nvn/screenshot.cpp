// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

// Capture and screenshot helpers of the NVN replay: the rectangle a present draws the guest's
// picture in, the rectangle a readback draws it in, and the conversion of the read-back picture
// into the BGRA image of a capture file or a RendererBase::RequestScreenshot.

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <memory>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "common/hdr.h"
#include "common/settings_enums.h"
#include "core/frontend/emu_window.h"
#include "core/frontend/framebuffer_layout.h"
#include "core/frontend/graphics_context.h"
#include "video_core/renderer_base.h"
#include "video_core/renderer_vulkan/nvn/nvn_rescale.h"
#include "video_core/renderer_vulkan/nvn/nvn_screenshot.h"
#include "video_core/renderer_vulkan/nvn/nvn_settings_notice.h"

namespace {

using Vulkan::Nvn::ConvertFramePixel;
using Vulkan::Nvn::ConvertPicture;
using Vulkan::Nvn::FramePixelFormat;
using Vulkan::Nvn::FitPresentRect;
using Vulkan::Nvn::Picture;
using Vulkan::Nvn::PixelRect;
using Vulkan::Nvn::PresentRectOf;
using Vulkan::Nvn::ScreenRect;

/// B G R A bytes of every pixel of a 4-byte pixel image.
std::vector<u8> Bgra(std::initializer_list<std::array<u8, 4>> pixels) {
    std::vector<u8> bytes;
    for (const auto& pixel : pixels) {
        bytes.insert(bytes.end(), pixel.begin(), pixel.end());
    }
    return bytes;
}

Picture Pic(u32 width, u32 height, FramePixelFormat format = FramePixelFormat::Bgra8) {
    Picture picture;
    picture.width = width;
    picture.height = height;
    picture.format = format;
    return picture;
}

} // namespace

TEST_CASE("NVN screenshot: present rectangle keeps the aspect ratio and centres", "[nvn][screenshot]") {
    // Same aspect: the whole frame.
    CHECK(FitPresentRect(1280, 720, 1920, 1080) == PixelRect{0, 0, 1920, 1080});
    // Wider frame: bars left and right.
    CHECK(FitPresentRect(1280, 720, 2000, 720) == PixelRect{360, 0, 1280, 720});
    // Taller frame: bars above and below (562.5 rounds to 563, the same formula the blit uses).
    CHECK(FitPresentRect(1280, 720, 1000, 1000) == PixelRect{0, 218, 1000, 563});
    // Unknown extents: the whole frame.
    CHECK(FitPresentRect(0, 720, 640, 360) == PixelRect{0, 0, 640, 360});
    CHECK(FitPresentRect(1280, 720, 0, 0) == PixelRect{0, 0, 0, 0});
    // Never empty, never outside the frame.
    const PixelRect sliver = FitPresentRect(10000, 1, 100, 100);
    CHECK(sliver.width == 100);
    CHECK(sliver.height == 1);
    CHECK(sliver.y + sliver.height <= 100);
}

TEST_CASE("NVN present rectangle follows the window layout's screen", "[nvn][screenshot]") {
    // 4:3 aspect ratio setting in a 1920x1080 window: the layout's pillarboxed screen rectangle,
    // whatever the game's picture size (the emulated GPU's presentation stretches it into it).
    const Common::Rectangle<u32> four_three{240, 0, 1680, 1080};
    CHECK(PresentRectOf(four_three, 1920, 1080, 1280, 720, 1920, 1080) ==
          PixelRect{240, 0, 1440, 1080});
    // Stretch: the whole frame even for a 4:3 picture.
    const Common::Rectangle<u32> stretch{0, 0, 1920, 1080};
    CHECK(PresentRectOf(stretch, 1920, 1080, 640, 480, 1920, 1080) ==
          PixelRect{0, 0, 1920, 1080});
    // A screen rectangle reaching past the frame is cut at its edge.
    CHECK(PresentRectOf(Common::Rectangle<u32>{100, 50, 2500, 1200}, 1920, 1080, 1280, 720, 1920,
                        1080) == PixelRect{100, 50, 1820, 1030});
    // No window (zero layout), a layout of another size than the frame (the window was resized
    // after the frame was acquired) or an empty rectangle: fit the picture into the frame.
    CHECK(PresentRectOf({}, 0, 0, 1280, 720, 1000, 1000) == FitPresentRect(1280, 720, 1000, 1000));
    CHECK(PresentRectOf(four_three, 1280, 720, 1280, 720, 1920, 1080) ==
          FitPresentRect(1280, 720, 1920, 1080));
    CHECK(PresentRectOf(Common::Rectangle<u32>{500, 0, 500, 1080}, 1920, 1080, 1280, 720, 1920,
                        1080) == FitPresentRect(1280, 720, 1920, 1080));
    CHECK(PresentRectOf(Common::Rectangle<u32>{1920, 0, 2000, 1080}, 1920, 1080, 1280, 720, 1920,
                        1080) == FitPresentRect(1280, 720, 1920, 1080));
}

TEST_CASE("NVN presentation uses the physical layout once", "[nvn][screenshot]") {
    struct Case {
        u32 width;
        u32 height;
        Settings::AspectRatio aspect;
        PixelRect expected;
    };
    const std::array cases{
        Case{1920, 1080, Settings::AspectRatio::R16_9, {0, 0, 1920, 1080}},
        Case{1920, 1200, Settings::AspectRatio::R16_9, {0, 60, 1920, 1080}},
        Case{2560, 1080, Settings::AspectRatio::R16_9, {320, 0, 1920, 1080}},
        Case{1000, 1000, Settings::AspectRatio::R16_9, {0, 218, 1000, 563}},
        Case{2560, 1080, Settings::AspectRatio::Stretch, {0, 0, 2560, 1080}},
        Case{1920, 1080, Settings::AspectRatio::R4_3, {240, 0, 1440, 1080}},
        Case{1920, 1200, Settings::AspectRatio::R16_10, {0, 0, 1920, 1200}},
        Case{2520, 1080, Settings::AspectRatio::R21_9, {0, 0, 2520, 1080}},
        Case{1440, 810, Settings::AspectRatio::R16_9, {0, 0, 1440, 810}},
    };
    for (const auto& item : cases) {
        const auto layout = Layout::DefaultFrameLayout(item.width, item.height, item.aspect);
        // The guest crop may have a different aspect; it must not cause a second fit.
        CHECK(PresentRectOf(layout.screen, layout.width, layout.height, 640, 480, item.width,
                            item.height) == item.expected);
    }
}

TEST_CASE("Fullscreen fill follows the framebuffer through resize and refresh", "[nvn][screenshot]") {
    class TestWindow final : public Core::Frontend::EmuWindow {
    public:
        using EmuWindow::MapToTouchScreen;

        std::unique_ptr<Core::Frontend::GraphicsContext> CreateSharedContext() const override {
            return {};
        }
        bool IsShown() const override {
            return true;
        }
    };

    TestWindow window;
    window.UpdateCurrentFramebufferLayout(3440, 1440);
    window.SetFramebufferFill(true);
    const auto ultrawide = window.GetFramebufferLayout();
    CHECK(PresentRectOf(ultrawide.screen, ultrawide.width, ultrawide.height, 2560, 1440, 3440,
                        1440) == PixelRect{0, 0, 3440, 1440});
    CHECK(window.MapToTouchScreen(1720, 360) == std::pair{0.5f, 0.25f});

    window.UpdateCurrentFramebufferLayout(1920, 1200);
    window.RefreshFramebufferLayout();
    CHECK(window.GetFramebufferLayout().screen == Common::Rectangle<u32>{0, 0, 1920, 1200});

    window.SetFramebufferFill(false);
    const auto configured = Layout::DefaultFrameLayout(1920, 1200);
    CHECK(window.GetFramebufferLayout().screen == configured.screen);
}

TEST_CASE("Switch 2 startup window fits available monitor area", "[nvn][screenshot]") {
    const auto fit = Layout::FitWindowToDisplay(2560, -120, 2560, 1400, 16, 39, 46,
                                                 Settings::AspectRatio::R16_9);
    CHECK(fit.x >= 2560);
    CHECK(fit.y >= -120);
    CHECK(fit.x + static_cast<s32>(fit.width) + 16 <= 5120);
    CHECK(fit.y + static_cast<s32>(fit.height) + 39 <= 1280);
    const auto layout = Layout::DefaultFrameLayout(fit.width, fit.height - 46,
                                                    Settings::AspectRatio::R16_9);
    const auto rect = PresentRectOf(layout.screen, layout.width, layout.height, 1280, 720,
                                    layout.width, layout.height);
    CHECK(rect.width >= 2300);
    CHECK(rect.height >= 1300);
    const auto stretch = Layout::FitWindowToDisplay(-1920, 0, 1920, 1200, 16, 39, 46,
                                                     Settings::AspectRatio::Stretch);
    CHECK(stretch.x == -1920);
    CHECK(stretch.y == 0);
    CHECK(stretch.width == 1904);
    CHECK(stretch.height == 1161);
    for (const auto& [width, height] : std::array{std::pair{1920U, 1200U},
                                                  std::pair{3440U, 1440U},
                                                  std::pair{1200U, 1200U},
                                                  std::pair{1707U, 960U}}) {
        const auto window = Layout::FitWindowToDisplay(0, 0, width, height, 16, 39, 46,
                                                        Settings::AspectRatio::R16_9);
        const auto picture = Layout::DefaultFrameLayout(window.width, window.height - 46,
                                                         Settings::AspectRatio::R16_9);
        const auto destination = PresentRectOf(picture.screen, picture.width, picture.height,
                                               640, 480, picture.width, picture.height);
        CHECK(destination.width >= picture.width - 1);
        CHECK(destination.height >= picture.height - 1);
        CHECK(window.width + 16 <= width);
        CHECK(window.height + 39 <= height);
    }
}

TEST_CASE("Requested picture size uses display DPI and fits the window", "[nvn][screenshot]") {
    const auto at_one = Layout::FitRequestedWindowSize(1920, 1080, 1.0, 3000, 1800, 16, 39, 46,
                                                       Settings::AspectRatio::R16_9);
    CHECK(at_one.width == 1920);
    CHECK(at_one.height == 1126);
    const auto at_one_and_half = Layout::FitRequestedWindowSize(
        1920, 1080, 1.5, 3000, 1800, 16, 39, 46, Settings::AspectRatio::R16_9);
    CHECK(at_one_and_half.width == 1280);
    CHECK(at_one_and_half.height == 766);
    const auto clamped = Layout::FitRequestedWindowSize(3840, 2160, 2.0, 1400, 900, 16, 39, 46,
                                                        Settings::AspectRatio::R16_9);
    CHECK(clamped.width + 16 <= 1400);
    CHECK(clamped.height + 39 <= 900);
    CHECK(clamped.width == 1384);
    const auto four_three = Layout::FitRequestedWindowSize(1920, 1080, 1.0, 3000, 1800, 16, 39, 0,
                                                           Settings::AspectRatio::R4_3);
    CHECK(four_three.width == 1440);
    CHECK(four_three.height == 1080);
}

TEST_CASE("CropRectOf is the part of the texture nvnWindowSetCrop shows", "[nvn][screenshot]") {
    using Vulkan::Nvn::CropRectOf;
    // Dynamic resolution: a 2560x1440 render in a 3840x2160 texture.
    CHECK(CropRectOf(0, 0, 2560, 1440, 3840, 2160) == PixelRect{0, 0, 2560, 1440});
    CHECK(CropRectOf(64, 32, 100, 50, 3840, 2160) == PixelRect{64, 32, 100, 50});
    // Unset (zero size) or empty or outside: the whole texture.
    CHECK(CropRectOf(0, 0, 0, 0, 3840, 2160) == PixelRect{0, 0, 3840, 2160});
    CHECK(CropRectOf(0, 0, -5, 10, 3840, 2160) == PixelRect{0, 0, 3840, 2160});
    CHECK(CropRectOf(4000, 0, 100, 100, 3840, 2160) == PixelRect{0, 0, 3840, 2160});
    // Past the edge: cut there. Negative origin: cut at zero.
    CHECK(CropRectOf(3800, 2100, 200, 200, 3840, 2160) == PixelRect{3800, 2100, 40, 60});
    CHECK(CropRectOf(-10, -10, 100, 100, 3840, 2160) == PixelRect{0, 0, 90, 90});
}

TEST_CASE("NVN chooses area sampling for bounded reduction of the visible crop", "[nvn][screenshot]") {
    using Settings::ScalingFilter;
    using Vulkan::Nvn::WindowFilterFor;
    CHECK(WindowFilterFor(ScalingFilter::ScaleForce, 2560, 1440, 1920, 1080) ==
          ScalingFilter::Area);
    CHECK(WindowFilterFor(ScalingFilter::ScaleForce, 2560, 1440, 1280, 720) ==
          ScalingFilter::Area);
    CHECK(WindowFilterFor(ScalingFilter::ScaleForce, 3840, 2160, 1920, 1080) ==
          ScalingFilter::Area);
    CHECK(WindowFilterFor(ScalingFilter::ScaleForce, 5120, 2880, 1280, 720) ==
          ScalingFilter::Area);
    CHECK(WindowFilterFor(ScalingFilter::ScaleForce, 5120, 1440, 1280, 720) ==
          ScalingFilter::Area);
    CHECK(WindowFilterFor(ScalingFilter::ScaleForce, 5120, 1439, 1280, 720) ==
          ScalingFilter::ScaleForce);
    CHECK(WindowFilterFor(ScalingFilter::ScaleForce, 1920, 1080, 1600, 1080) ==
          ScalingFilter::Area);
    CHECK(WindowFilterFor(ScalingFilter::ScaleForce, 2561, 1440, 1280, 720) ==
          ScalingFilter::ScaleForce);
    CHECK(WindowFilterFor(ScalingFilter::ScaleForce, 1920, 1080, 1920, 1080) ==
          ScalingFilter::ScaleForce);
    CHECK(WindowFilterFor(ScalingFilter::ScaleForce, 1280, 720, 1920, 1080) ==
          ScalingFilter::ScaleForce);
    CHECK(WindowFilterFor(ScalingFilter::ScaleForce, 3840, 2160, 1920, 2400) ==
          ScalingFilter::ScaleForce);
    CHECK(WindowFilterFor(ScalingFilter::NearestNeighbor, 2560, 1440, 1920, 1080) ==
          ScalingFilter::NearestNeighbor);
}

TEST_CASE("NVN linear blit covers whole one or two texels on each axis", "[nvn][screenshot]") {
    using Vulkan::Nvn::AreaBlitMatches;
    using Vulkan::Nvn::AreaHasAlignedKernel;
    CHECK(AreaBlitMatches(3, 5, 3, 5));
    CHECK(AreaBlitMatches(6, 5, 3, 5));
    CHECK(AreaBlitMatches(3, 10, 3, 5));
    CHECK(AreaBlitMatches(6, 10, 3, 5));
    CHECK_FALSE(AreaBlitMatches(5, 10, 3, 5));
    CHECK_FALSE(AreaBlitMatches(7, 10, 3, 5));
    CHECK_FALSE(AreaBlitMatches(0, 0, 0, 0));
    CHECK_FALSE(AreaBlitMatches(12, 20, 3, 5));
    CHECK(AreaHasAlignedKernel(12, 20, 3, 5));
    CHECK(AreaHasAlignedKernel(12, 10, 3, 5));
    CHECK(AreaHasAlignedKernel(3, 20, 3, 5));
    CHECK_FALSE(AreaHasAlignedKernel(12, 19, 3, 5));
    CHECK_FALSE(AreaHasAlignedKernel(0, 0, 0, 0));
}

TEST_CASE("NVN presented crop follows the actual sampled image", "[nvn][screenshot]") {
    using Vulkan::Nvn::NormalizePresentCrop;
    using Vulkan::Nvn::ScalePresentCrop;
    const PixelRect crop{256, 144, 1536, 864};
    const Common::Rectangle<f32> uv{0.1f, 0.1f, 0.7f, 0.7f};
    CHECK(NormalizePresentCrop(crop, 2560, 1440) == uv);
    auto twin_crop = ScalePresentCrop(crop, {2, 0}, 5120, 2880);
    CHECK(twin_crop == PixelRect{512, 288, 3072, 1728});
    CHECK(NormalizePresentCrop(twin_crop, 5120, 2880) == uv);
    CHECK(ScalePresentCrop({1, 1, 2560, 1440}, {1, 1}, 1280, 720) ==
          PixelRect{0, 0, 1280, 720});
    CHECK(ScalePresentCrop({11, 7, 3, 5}, {3, 1}, 3840, 2160) ==
          PixelRect{16, 10, 5, 8});
}

TEST_CASE("NVN screenshot: pixel conversion", "[nvn][screenshot]") {
    u8 out[4];
    const u8 bgra[4] = {1, 2, 3, 4};
    ConvertFramePixel(bgra, FramePixelFormat::Bgra8, Common::Hdr::Encoding::Srgb, 203.0f, out);
    CHECK(std::vector<u8>(out, out + 4) == std::vector<u8>{1, 2, 3, 4});

    ConvertFramePixel(bgra, FramePixelFormat::Rgba8, Common::Hdr::Encoding::Srgb, 203.0f, out);
    CHECK(std::vector<u8>(out, out + 4) == std::vector<u8>{3, 2, 1, 4});

    // R16G16B16A16_SFLOAT, sRGB encoded values: 1.0, 0.5, -1.0 (R G B), alpha is dropped.
    const u8 half[8] = {0x00, 0x3c, 0x00, 0x38, 0x00, 0xbc, 0x00, 0x00};
    ConvertFramePixel(half, FramePixelFormat::Rgba16F, Common::Hdr::Encoding::Srgb, 203.0f, out);
    CHECK(out[0] == 0);   // B: negative clamps to 0
    CHECK(out[1] == 128); // G: 0.5
    CHECK(out[2] == 255); // R: 1.0
    CHECK(out[3] == 255);
}

TEST_CASE("NVN screenshot: HDR frames are tone mapped like the frame capture", "[nvn][screenshot]") {
    // scRGB, 1.0 = 80 nits, paper white 80 nits: R G B = 1.0 0.25 0.0
    const u8 half[8] = {0x00, 0x3c, 0x00, 0x34, 0x00, 0x00, 0x00, 0x3c};
    const f32 paper_white = 80.0f;
    u8 out[4];
    ConvertFramePixel(half, FramePixelFormat::Rgba16F, Common::Hdr::Encoding::ScRgbLinear,
                      paper_white, out);
    const Common::Hdr::Rgb expected = Common::Hdr::ToneMapToSdr(
        {1.0f, 0.25f, 0.0f}, Common::Hdr::Encoding::ScRgbLinear, paper_white);
    const auto quantize = [](f32 value) {
        return static_cast<u8>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
    };
    CHECK(out[0] == quantize(expected.b));
    CHECK(out[1] == quantize(expected.g));
    CHECK(out[2] == quantize(expected.r));
    CHECK(out[3] == 255);
    // The HDR source is really converted, not read as sRGB: dim linear light is brighter in sRGB.
    CHECK(out[1] > 64);
}

TEST_CASE("NVN screenshot: the readback draws the picture into the layout's screen rectangle",
          "[nvn][screenshot]") {
    // The nx2:vi2 capture layout at 16:9: the whole 1280x720 image.
    CHECK(ScreenRect({0, 0, 1280, 720}, 1280, 720) == PixelRect{0, 0, 1280, 720});
    // A 4:3 screen in a wide request: the rectangle itself (the picture is stretched into it,
    // as the emulated path's screenshot does).
    CHECK(ScreenRect({160, 0, 1120, 720}, 1280, 720) == PixelRect{160, 0, 960, 720});
    // Clamped to the image.
    CHECK(ScreenRect({100, 50, 5000, 5000}, 640, 360) == PixelRect{100, 50, 540, 310});
    // Empty or outside: the whole image.
    CHECK(ScreenRect({}, 640, 360) == PixelRect{0, 0, 640, 360});
    CHECK(ScreenRect({700, 0, 800, 360}, 640, 360) == PixelRect{0, 0, 640, 360});
}

TEST_CASE("NVN screenshot: a picture is converted pixel by pixel", "[nvn][screenshot]") {
    const std::vector<u8> pixels = Bgra({{10, 20, 30, 0}, {40, 50, 60, 7}, {70, 80, 90, 0}, {1, 2, 3, 0}});
    // Captures keep the alpha of an 8-bit picture, rows as read.
    std::vector<u8> kept(16, 0x55);
    REQUIRE(ConvertPicture(pixels, Pic(2, 2), false, kept));
    CHECK(kept == pixels);
    // Screenshots are opaque.
    std::vector<u8> opaque(16, 0x55);
    REQUIRE(ConvertPicture(pixels, Pic(2, 2), true, opaque));
    CHECK(opaque == Bgra({{10, 20, 30, 255}, {40, 50, 60, 255}, {70, 80, 90, 255}, {1, 2, 3, 255}}));
    // RGBA pictures are swapped to BGRA.
    std::vector<u8> swapped(4);
    REQUIRE(ConvertPicture(Bgra({{1, 2, 3, 255}}), Pic(1, 1, FramePixelFormat::Rgba8), true, swapped));
    CHECK(swapped == Bgra({{3, 2, 1, 255}}));
}

TEST_CASE("NVN screenshot: HDR pictures are tone mapped with their encoding", "[nvn][screenshot]") {
    // Two scRGB pixels, 1.0 = 80 nits: (1.0, 0.25, 0.0) and (0, 0, 0).
    const std::vector<u8> half{0x00, 0x3c, 0x00, 0x34, 0x00, 0x00, 0x00, 0x3c,
                               0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x3c};
    Picture picture = Pic(2, 1, FramePixelFormat::Rgba16F);
    picture.encoding = Common::Hdr::Encoding::ScRgbLinear;
    picture.paper_white_nits = 80.0f;
    std::vector<u8> out(8);
    REQUIRE(ConvertPicture(half, picture, false, out));
    u8 first[4];
    ConvertFramePixel(half.data(), FramePixelFormat::Rgba16F, Common::Hdr::Encoding::ScRgbLinear,
                      80.0f, first);
    CHECK(std::vector<u8>(out.begin(), out.begin() + 4) == std::vector<u8>(first, first + 4));
    CHECK(out[1] > 64); // converted, not read as sRGB
    CHECK(std::vector<u8>(out.begin() + 4, out.end()) == std::vector<u8>{0, 0, 0, 255});
}

TEST_CASE("NVN screenshot: a picture that does not fit fails and leaves black", "[nvn][screenshot]") {
    const std::vector<u8> pixels(3 * 4, 0xff); // 3 pixels for a 2x2 picture
    std::vector<u8> out(2 * 2 * 4, 0x55);
    CHECK_FALSE(ConvertPicture(pixels, Pic(2, 2), true, out));
    CHECK(out == Bgra({{0, 0, 0, 255}, {0, 0, 0, 255}, {0, 0, 0, 255}, {0, 0, 0, 255}}));

    std::vector<u8> small(4);
    const std::vector<u8> picture_pixels(2 * 2 * 4, 0x80);
    CHECK_FALSE(ConvertPicture(picture_pixels, Pic(2, 2), true, small));
    CHECK(small == Bgra({{0, 0, 0, 255}}));
    CHECK_FALSE(ConvertPicture(picture_pixels, Pic(0, 0), true, out));
}

TEST_CASE("NVN screenshot: a request is claimed by exactly one renderer", "[nvn][screenshot]") {
    VideoCore::RendererSettings settings;
    CHECK_FALSE(settings.ClaimScreenshot()); // nothing requested
    settings.screenshot_requested = true;
    CHECK(settings.ClaimScreenshot());
    CHECK_FALSE(settings.ClaimScreenshot()); // the Composite path and the replay never both serve it
    settings.ReleaseScreenshotClaim();       // the claimant could not render it: still pending
    CHECK(settings.screenshot_requested);
    CHECK(settings.ClaimScreenshot());
    settings.FinishScreenshot();
    CHECK_FALSE(settings.screenshot_requested);
    CHECK_FALSE(settings.ClaimScreenshot()); // answered: nothing to serve
    settings.screenshot_requested = true;    // a new request can be claimed again
    CHECK(settings.ClaimScreenshot());
}

TEST_CASE("Screenshot: an HDR10 frame of an SDR scene comes out as the SDR frame",
          "[nvn][screenshot][hdr]") {
    // What an HDR10 swapchain frame holds for an SDR picture at the user's paper white: each
    // sRGB code value as light relative to paper white, BT.709 -> BT.2020, PQ encoded. The
    // screenshot must give the SDR picture back (the same scene as an SDR frame), not a washed
    // out or darkened one.
    using Common::Hdr::Encoding;
    for (const f32 paper_white : {80.0f, 203.0f, 400.0f}) {
        for (const Common::Hdr::Rgb sdr : {Common::Hdr::Rgb{0.05f, 0.05f, 0.05f},
                                           Common::Hdr::Rgb{0.2f, 0.4f, 0.8f},
                                           Common::Hdr::Rgb{0.8f, 0.4f, 0.2f},
                                           Common::Hdr::Rgb{0.5f, 0.5f, 0.5f},
                                           Common::Hdr::Rgb{0.85f, 0.85f, 0.85f}}) {
            const Common::Hdr::Rgb nits{Common::Hdr::SrgbToLinear(sdr.r) * paper_white,
                                        Common::Hdr::SrgbToLinear(sdr.g) * paper_white,
                                        Common::Hdr::SrgbToLinear(sdr.b) * paper_white};
            const Common::Hdr::Rgb bt2020 = Common::Hdr::Bt709ToBt2020(nits);
            const Common::Hdr::Rgb pq{Common::Hdr::PqEncode(bt2020.r),
                                      Common::Hdr::PqEncode(bt2020.g),
                                      Common::Hdr::PqEncode(bt2020.b)};
            const Common::Hdr::Rgb out =
                Common::Hdr::ToneMapToSdr(pq, Encoding::Pq2020, paper_white);
            CHECK(std::abs(out.r - sdr.r) < 2.0f / 255.0f);
            CHECK(std::abs(out.g - sdr.g) < 2.0f / 255.0f);
            CHECK(std::abs(out.b - sdr.b) < 2.0f / 255.0f);
        }
        // SDR white: bright (not the washed out grey of reading PQ as sRGB) and not clipped.
        const f32 white = Common::Hdr::PqEncode(paper_white);
        const f32 mapped =
            Common::Hdr::ToneMapToSdr({white, white, white}, Encoding::Pq2020, paper_white).g;
        CHECK(mapped > 0.93f);
        CHECK(mapped < 1.0f);
    }
}
