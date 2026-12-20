// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <array>
#include <atomic>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <thread>
#include <unordered_map>

#include <boost/asio.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "common/fs/file.h"
#include "common/fs/fs_util.h"
#include "common/page_table.h"
#include "common/scope_exit.h"
#include "common/zstd_compression.h"
#include "core/core.h"
#include "core/debugger/nx2_debug_server.h"
#include "core/debugger/nx2_debug_tools.h"
#include "core/device_memory.h"
#include "core/hle/kernel/k_process.h"
#include "core/hle/kernel/kernel.h"
#include "core/memory.h"
#include "tests/core/system_test_context.h"
#include "tests/temp_path.h"
#include "video_core/nvn_draw_probe.h"
#include "video_core/nx2_debug_control.h"
#include "video_core/renderer_base.h"
#include "video_core/renderer_vulkan/nvn/nvn_debug_capture.h"
#include "video_core/renderer_vulkan/nvn/nvn_debug_read.h"

namespace {

using namespace std::chrono_literals;
using Core::Nx2Debug::ClientGone;
using Core::Nx2Debug::Handlers;
using nlohmann::json;

Handlers EchoHandlers() {
    return {
        {"echo", [](const json& params, const ClientGone&) { return params; }},
        {"fail",
         [](const json&, const ClientGone&) -> json { throw std::runtime_error{"broken"}; }},
    };
}

void MapPage(Common::PageTable& table, u64 page, u8* host, Common::PageType type) {
    auto& entry = table.entries.GetAndFault(page);
    entry.Store(false, Common::PageType::Memory, 1,
                reinterpret_cast<uintptr_t>(host) - (page << 12));
    if (type == Common::PageType::RasterizerCachedMemory) {
        entry.MarkRasterizerCached();
    }
}

struct GuestPages {
    GuestPages() {
        system.Initialize();
        auto& table = process.GetPageTable().GetImpl();
        table.Resize(20, 12);
        backing = system.DeviceMemory().buffer.BackingBasePointer() + 0x10000;
        std::memset(backing, 0, 0x4000);
        MapPage(table, 4, backing + 0x1000, Common::PageType::Memory);
        MapPage(table, 5, backing, Common::PageType::Memory);
        MapPage(table, 7, backing + 0x2000, Common::PageType::RasterizerCachedMemory);
        MapPage(table, 8, backing + 0x3000, Common::PageType::Memory);
        process.GetMemory().SetCurrentPageTable(process);
    }
    ~GuestPages() {
        system.Kernel().UnregisterKernelObject(&process);
    }

    ScopedSystemTestContext context;
    Core::System system;
    Kernel::KProcess process{system.Kernel()};
    u8* backing{};
};

}

TEST_CASE("Debug server endpoints are loopback only", "[core][nx2_debug_server]") {
    std::string error;
    const auto port_only = Core::Nx2Debug::ParseEndpoint("7777", error);
    REQUIRE(port_only);
    REQUIRE(port_only->host == "127.0.0.1");
    REQUIRE(port_only->port == 7777);
    const auto localhost = Core::Nx2Debug::ParseEndpoint("localhost:1234", error);
    REQUIRE(localhost);
    REQUIRE(localhost->host == "127.0.0.1");
    const auto ipv6 = Core::Nx2Debug::ParseEndpoint("[::1]:80", error);
    REQUIRE(ipv6);
    REQUIRE(ipv6->host == "::1");
    REQUIRE_FALSE(Core::Nx2Debug::ParseEndpoint("0.0.0.0:7777", error));
    REQUIRE(error.find("loopback") != std::string::npos);
    REQUIRE_FALSE(Core::Nx2Debug::ParseEndpoint("192.168.1.2:7777", error));
    REQUIRE_FALSE(Core::Nx2Debug::ParseEndpoint("127.0.0.1:", error));
    REQUIRE_FALSE(Core::Nx2Debug::ParseEndpoint("127.0.0.1:70000", error));
    REQUIRE_FALSE(Core::Nx2Debug::ParseEndpoint("12ab", error));
}

TEST_CASE("Debug server requests map to handlers", "[core][nx2_debug_server]") {
    const Handlers handlers = EchoHandlers();
    REQUIRE(json::parse(Core::Nx2Debug::HandleRequest(
                handlers, R"({"id":7,"method":"echo","params":{"a":1}})")) ==
            json{{"id", 7}, {"result", {{"a", 1}}}});
    REQUIRE(json::parse(Core::Nx2Debug::HandleRequest(handlers, R"({"id":"x","method":"echo"})")) ==
            json{{"id", "x"}, {"result", json::object()}});
    REQUIRE(json::parse(Core::Nx2Debug::HandleRequest(handlers, R"({"id":1,"method":"fail"})")) ==
            json{{"id", 1}, {"error", "broken"}});
    const json unknown =
        json::parse(Core::Nx2Debug::HandleRequest(handlers, R"({"id":2,"method":"nope"})"));
    REQUIRE(unknown["id"] == 2);
    REQUIRE(unknown["error"].get<std::string>().find("unknown method") != std::string::npos);
    const json garbage = json::parse(Core::Nx2Debug::HandleRequest(handlers, "{not json"));
    REQUIRE(garbage["id"].is_null());
    REQUIRE(garbage.contains("error"));
    const json bad_params = json::parse(
        Core::Nx2Debug::HandleRequest(handlers, R"({"id":3,"method":"echo","params":[1]})"));
    REQUIRE(bad_params.contains("error"));
    CHECK(json::parse(Core::Nx2Debug::HandleRequest(handlers, R"({"id":4,"method":3})")) ==
          json{{"id", 4}, {"error", "method is not a string"}});
}

TEST_CASE("Debug server shader hashes need all 16 hex digits", "[core][nx2_debug_server]") {
    REQUIRE(Core::Nx2Debug::ParseShaderHash("00000000621c4755") == 0x621c4755ULL);
    REQUIRE(Core::Nx2Debug::ParseShaderHash("3DDFB1D7621C4755") == 0x3ddfb1d7621c4755);
    REQUIRE(Core::Nx2Debug::ParseShaderHash("0x3ddfb1d7621c4755") == 0x3ddfb1d7621c4755);
    for (const char* bad : {"621c4755", "3ddfb1d7", "0x621c4755", "", "0x", "3ddfb1d7621c47551",
                            "3ddfb1d7621c475g", "-ddfb1d7621c4755", " 3ddfb1d7621c475"}) {
        try {
            (void)Core::Nx2Debug::ParseShaderHash(bad);
            FAIL("accepted " << bad);
        } catch (const std::runtime_error& error) {
            REQUIRE(std::string_view{error.what()}.find("16 hex digits") != std::string_view::npos);
        }
    }
}

TEST_CASE("Debug server base64 pads like RFC 4648", "[core][nx2_debug_server]") {
    const auto encode = [](std::string_view text) {
        return Core::Nx2Debug::Base64({reinterpret_cast<const u8*>(text.data()), text.size()});
    };
    REQUIRE(encode("") == "");
    REQUIRE(encode("f") == "Zg==");
    REQUIRE(encode("fo") == "Zm8=");
    REQUIRE(encode("foo") == "Zm9v");
    REQUIRE(encode("foobar") == "Zm9vYmFy");
}

TEST_CASE("Debug server answers over loopback TCP", "[core][nx2_debug_server]") {
    Core::Nx2Debug::Server server{{"127.0.0.1", 0}, EchoHandlers()};
    REQUIRE(server.Port() != 0);
    boost::asio::io_context io;
    boost::asio::ip::tcp::socket socket{io};
    socket.connect({boost::asio::ip::make_address("127.0.0.1"), server.Port()});
    const std::string requests = "{\"id\":1,\"method\":\"echo\",\"params\":{\"n\":1}}\n\r\n{\"id\":"
                                 "2,\"method\":\"fail\"}\r\n";
    boost::asio::write(socket, boost::asio::buffer(requests));
    std::string input;
    for (int line = 0; line < 2; ++line) {
        const size_t length =
            boost::asio::read_until(socket, boost::asio::dynamic_buffer(input), '\n');
        const json response = json::parse(input.substr(0, length - 1));
        input.erase(0, length);
        if (line == 0) {
            REQUIRE(response == json{{"id", 1}, {"result", {{"n", 1}}}});
        } else {
            REQUIRE(response == json{{"id", 2}, {"error", "broken"}});
        }
    }
}

constexpr auto EMULATED = VideoCore::Nx2Debug::Consumer::EmulatedGpu;
constexpr auto NVN = VideoCore::Nx2Debug::Consumer::Nvn;

std::atomic<VideoCore::Nx2Debug::Consumer> g_active_consumer{EMULATED};

VideoCore::Nx2Debug::Consumer ActiveConsumerForTest() {
    return g_active_consumer.load();
}

struct ControlSession {
    ControlSession() {
        g_active_consumer = EMULATED;
        VideoCore::Nx2Debug::SetConsumerResolver(&ActiveConsumerForTest);
        VideoCore::Nx2Debug::BeginSession();
    }
    ~ControlSession() {
        VideoCore::Nx2Debug::EndSession();
        VideoCore::Nx2Debug::SetConsumerResolver(nullptr);
    }
    ControlSession(const ControlSession&) = delete;
    ControlSession& operator=(const ControlSession&) = delete;
};

VideoCore::Nx2Debug::CaptureRequest Capture(bool sampled = false) {
    return {.directory = "dir", .sampled = sampled, .buffers = sampled};
}

TEST_CASE("Debug control routes requests to the active path when they are serviced",
          "[core][nx2_debug_server]") {
    using namespace VideoCore::Nx2Debug;
    const ControlSession session;
    const ConsumerScope emulated{EMULATED};
    const ConsumerScope nvn{NVN};
    const Submission capture = RequestCapture(Capture());
    REQUIRE(capture.error.empty());
    const Submission read = RequestGpuRead({.gpu_address = 0x1000, .size = 4});
    REQUIRE(read.error.empty());
    REQUIRE(capture.ticket != read.ticket);

    g_active_consumer = NVN;
    REQUIRE_FALSE(TakeCapture(EMULATED));
    REQUIRE_FALSE(TakeGpuRead(EMULATED));
    REQUIRE(HasRequests());
    const auto taken = TakeCapture(NVN);
    REQUIRE(taken);
    REQUIRE(taken->ticket == capture.ticket);
    const auto taken_read = TakeGpuRead(NVN);
    REQUIRE(taken_read);
    REQUIRE(taken_read->ticket == read.ticket);
    REQUIRE_FALSE(HasRequests());

    FinishCapture(capture.ticket, {});
    const auto finished = WaitCapture(capture.ticket, 1s);
    REQUIRE(finished);
    REQUIRE(finished->error.empty());
    REQUIRE(finished->consumer == NVN);
    FinishGpuRead(read.ticket, {.bytes = {7}});
    const auto bytes = WaitGpuRead(read.ticket, 1s);
    REQUIRE(bytes);
    REQUIRE(bytes->consumer == NVN);
}

TEST_CASE("Debug control hands requests to the other path when the active one is gone",
          "[core][nx2_debug_server]") {
    using namespace VideoCore::Nx2Debug;
    const ControlSession session;
    REQUIRE_FALSE(RoutedConsumer());
    REQUIRE(RequestCapture(Capture()).error ==
            "no Vulkan renderer is running to service the request");
    REQUIRE_FALSE(RequestGpuRead({.gpu_address = 0, .size = 4}).error.empty());

    const ConsumerScope nvn{NVN};
    g_active_consumer = EMULATED;
    REQUIRE(RoutedConsumer() == NVN);
    const Submission capture = RequestCapture(Capture());
    REQUIRE(capture.error.empty());
    {
        const ConsumerScope emulated{EMULATED};
        REQUIRE_FALSE(TakeCapture(NVN));
    }
    const auto taken = TakeCapture(NVN);
    REQUIRE(taken);
    REQUIRE(taken->ticket == capture.ticket);
}

TEST_CASE("Debug control refuses a second capture while one is queued or running",
          "[core][nx2_debug_server]") {
    using namespace VideoCore::Nx2Debug;
    const ControlSession session;
    const ConsumerScope emulated{EMULATED};
    const Submission first = RequestCapture(Capture());
    REQUIRE(first.error.empty());
    REQUIRE(RequestCapture(Capture()).error == "another capture is in progress");
    REQUIRE(TakeCapture(EMULATED));
    REQUIRE(RequestCapture(Capture()).error == "another capture is in progress");
    FinishCapture(first.ticket, {});
    REQUIRE(WaitCapture(first.ticket, 1s));
    const Submission second = RequestCapture(Capture());
    REQUIRE(second.error.empty());
    CancelCapture(second.ticket);
    REQUIRE(RequestCapture(Capture()).error.empty());
}

TEST_CASE("Debug control hands captures to the rasterizer once", "[core][nx2_debug_server]") {
    using namespace VideoCore::Nx2Debug;
    const ControlSession session;
    const ConsumerScope emulated{EMULATED};
    REQUIRE_FALSE(HasRequests());
    const Submission submitted = RequestCapture(Capture(true));
    REQUIRE(HasRequests());
    const auto request = TakeCapture(EMULATED);
    REQUIRE(request);
    REQUIRE(request->ticket == submitted.ticket);
    REQUIRE(request->sampled);
    REQUIRE(request->buffers);
    REQUIRE_FALSE(HasRequests());
    REQUIRE_FALSE(TakeCapture(EMULATED));
    REQUIRE(CaptureLive(submitted.ticket));
    REQUIRE_FALSE(WaitCapture(submitted.ticket, 1ms));
    const u64 ticket = submitted.ticket;
    std::thread writer{[ticket] { FinishCapture(ticket, {.error = "disk full"}); }};
    const auto result = WaitCapture(ticket, 10s);
    writer.join();
    REQUIRE(result);
    REQUIRE(result->error == "disk full");
    REQUIRE(result->consumer == EMULATED);
    REQUIRE_FALSE(CaptureLive(ticket));
}

TEST_CASE("Debug control drops results of canceled captures", "[core][nx2_debug_server]") {
    using namespace VideoCore::Nx2Debug;
    const ControlSession session;
    const ConsumerScope emulated{EMULATED};
    const Submission queued = RequestCapture(Capture());
    CancelCapture(queued.ticket);
    REQUIRE_FALSE(HasRequests());
    REQUIRE_FALSE(TakeCapture(EMULATED));

    const Submission running = RequestCapture(Capture());
    REQUIRE(TakeCapture(EMULATED));
    CancelCapture(running.ticket);
    REQUIRE_FALSE(CaptureLive(running.ticket));
    FinishCapture(running.ticket, {});
    REQUIRE_FALSE(WaitCapture(running.ticket, 1ms));

    const Submission read = RequestGpuRead({.gpu_address = 0, .size = 4});
    REQUIRE(TakeGpuRead(EMULATED));
    CancelGpuRead(read.ticket);
    FinishGpuRead(read.ticket, {.bytes = {1}});
    REQUIRE_FALSE(WaitGpuRead(read.ticket, 1ms));
}

TEST_CASE("Debug control session end drops every request and late result",
          "[core][nx2_debug_server]") {
    using namespace VideoCore::Nx2Debug;
    u64 old_capture{};
    u64 old_read{};
    {
        const ControlSession session;
        const ConsumerScope emulated{EMULATED};
        old_capture = RequestCapture(Capture()).ticket;
        REQUIRE(TakeCapture(EMULATED));
        old_read = RequestGpuRead({.gpu_address = 0, .size = 4}).ticket;
        REQUIRE(TakeGpuRead(EMULATED));
        const std::array<u64, 1> hashes{0x42};
        static_cast<void>(SetRejected(hashes, true));
        REQUIRE(HasRequests());
        EndSession();
        REQUIRE_FALSE(HasRequests());
        REQUIRE_FALSE(TakeRejectChange());
        REQUIRE_FALSE(CaptureLive(old_capture));
        REQUIRE(RequestCapture(Capture()).error == "the debug session is closed");
        REQUIRE(RequestGpuRead({.gpu_address = 0, .size = 4}).error ==
                "the debug session is closed");
        const auto begin = std::chrono::steady_clock::now();
        REQUIRE_FALSE(WaitCapture(old_capture, 30s));
        REQUIRE_FALSE(WaitGpuRead(old_read, 30s));
        REQUIRE(std::chrono::steady_clock::now() - begin < 10s);
    }
    const ControlSession session;
    const ConsumerScope emulated{EMULATED};
    FinishCapture(old_capture, {});
    FinishGpuRead(old_read, {});
    REQUIRE_FALSE(CaptureLive(old_capture));
    const Submission fresh = RequestCapture(Capture());
    REQUIRE(fresh.error.empty());
    REQUIRE(fresh.ticket != old_capture);
    REQUIRE_FALSE(WaitCapture(old_capture, 1ms));

    std::thread stopper{[] {
        std::this_thread::sleep_for(20ms);
        EndSession();
    }};
    const auto begin = std::chrono::steady_clock::now();
    REQUIRE_FALSE(WaitCapture(fresh.ticket, 30s));
    stopper.join();
    REQUIRE(std::chrono::steady_clock::now() - begin < 10s);
}

TEST_CASE("Debug control fails running requests when their renderer stops",
          "[core][nx2_debug_server]") {
    using namespace VideoCore::Nx2Debug;
    const ControlSession session;
    const ConsumerScope emulated{EMULATED};
    g_active_consumer = NVN;
    u64 capture{};
    u64 read{};
    {
        const ConsumerScope nvn{NVN};
        capture = RequestCapture(Capture()).ticket;
        read = RequestGpuRead({.gpu_address = 0, .size = 4}).ticket;
        REQUIRE(TakeCapture(NVN));
        REQUIRE(TakeGpuRead(NVN));
    }
    const auto stopped = WaitCapture(capture, 1s);
    REQUIRE(stopped);
    REQUIRE(stopped->error == "the VTX-HLE (NVN) renderer stopped before the request finished");
    REQUIRE(stopped->consumer == NVN);
    const auto stopped_read = WaitGpuRead(read, 1s);
    REQUIRE(stopped_read);
    REQUIRE_FALSE(stopped_read->error.empty());
    REQUIRE(RoutedConsumer() == EMULATED);
}

TEST_CASE("Debug control counts reject generations", "[core][nx2_debug_server]") {
    VideoCore::Nx2Debug::BeginSession();
    REQUIRE_FALSE(VideoCore::Nx2Debug::AnyRejected());
    REQUIRE_FALSE(VideoCore::Nx2Debug::IsRejected(0x1234));
    const std::array<u64, 2> hashes{0x1234, 0x5678};
    const u64 generation = VideoCore::Nx2Debug::SetRejected(hashes, true);
    REQUIRE(VideoCore::Nx2Debug::IsRejected(0x1234));
    REQUIRE(VideoCore::Nx2Debug::SetRejected(hashes, true) == generation);
    REQUIRE_FALSE(VideoCore::Nx2Debug::WaitRejectApplied(generation, 1ms));
    const auto change = VideoCore::Nx2Debug::TakeRejectChange();
    REQUIRE(change);
    REQUIRE_FALSE(VideoCore::Nx2Debug::TakeRejectChange());
    VideoCore::Nx2Debug::NoteRejectApplied(change->generation);
    REQUIRE(VideoCore::Nx2Debug::WaitRejectApplied(generation, 1ms));
    const std::array<u64, 2> both{0x1234, 0x5678};
    VideoCore::Nx2Debug::SetRejected(both, false);
    REQUIRE_FALSE(VideoCore::Nx2Debug::AnyRejected());
    REQUIRE(VideoCore::Nx2Debug::TakeRejectChange()->unrejected);
    VideoCore::Nx2Debug::EndSession();
}

TEST_CASE("Debug memory reads guest pages and names the first unmapped byte",
          "[core][nx2_debug_server]") {
    GuestPages guest;
    for (u32 i = 0; i < 0x4000; ++i) {
        guest.backing[i] = static_cast<u8>(i * 7 + (i >> 12));
    }
    auto& memory = guest.process.GetMemory();
    std::array<u8, 0x20> out{};
    REQUIRE_FALSE(Core::Nx2Debug::ReadGuestMemory(memory, 0x4ff0, out));
    REQUIRE(std::memcmp(out.data(), guest.backing + 0x1ff0, 0x10) == 0);
    REQUIRE(std::memcmp(out.data() + 0x10, guest.backing, 0x10) == 0);
    REQUIRE_FALSE(Core::Nx2Debug::ReadGuestMemory(memory, 0x7000, out));
    REQUIRE(std::memcmp(out.data(), guest.backing + 0x2000, out.size()) == 0);
    REQUIRE(Core::Nx2Debug::ReadGuestMemory(memory, 0x5ff0, out) == 0x6000ULL);
    REQUIRE(Core::Nx2Debug::ReadGuestMemory(memory, 0x6800, out) == 0x6800ULL);
    REQUIRE(Core::Nx2Debug::ReadGuestMemory(memory, 0x100000, out) == 0x100000ULL);
    REQUIRE(Core::Nx2Debug::ReadGuestMemory(memory, (1ULL << 48) | 0x4000, out) ==
            ((1ULL << 48) | 0x4000));
}

TEST_CASE("Debug memory search spans mapped pages, stops at limits and resumes",
          "[core][nx2_debug_server]") {
    GuestPages guest;
    constexpr std::array<u8, 5> pattern{0xde, 0xad, 0xbe, 0xef, 0x11};
    const auto plant = [&](u8* host, size_t first, size_t count) {
        std::memcpy(host, pattern.data() + first, count);
    };
    plant(guest.backing + 0x1ffe, 0, 2);
    plant(guest.backing, 2, 3);
    plant(guest.backing + 0x0ffe, 0, 2);
    plant(guest.backing + 0x2010, 0, 5);
    plant(guest.backing + 0x3000, 0, 5);
    plant(guest.backing + 0x3100, 0, 5);
    auto& memory = guest.process.GetMemory();
    const auto later = std::chrono::steady_clock::now() + 60s;

    const auto all =
        Core::Nx2Debug::SearchGuestMemory(memory, pattern, 0x1000, 0x20000, 256, later);
    REQUIRE(all.hits == std::vector<u64>{0x4ffe, 0x7010, 0x8000, 0x8100});
    REQUIRE(all.complete);
    REQUIRE(all.scanned == 0x4000);

    const auto first =
        Core::Nx2Debug::SearchGuestMemory(memory, pattern, 0x1000, 0x20000, 2, later);
    REQUIRE(first.hits == std::vector<u64>{0x4ffe, 0x7010});
    REQUIRE_FALSE(first.complete);
    REQUIRE(first.next == 0x7011);
    const auto rest =
        Core::Nx2Debug::SearchGuestMemory(memory, pattern, first.next, 0x20000, 2, later);
    REQUIRE(rest.hits == std::vector<u64>{0x8000, 0x8100});

    const auto inside =
        Core::Nx2Debug::SearchGuestMemory(memory, pattern, 0x4fff, 0x8004, 256, later);
    REQUIRE(inside.hits == std::vector<u64>{0x7010});

    const auto expired = Core::Nx2Debug::SearchGuestMemory(memory, pattern, 0x4000, 0x9000, 256,
                                                           std::chrono::steady_clock::now());
    REQUIRE(expired.hits.empty());
    REQUIRE_FALSE(expired.complete);
    REQUIRE(expired.next == 0x4000);
}

TEST_CASE("Debug memory patterns are hex byte pairs", "[core][nx2_debug_server]") {
    const std::vector<u8> one{0x00, 0x00, 0x80, 0x3f};
    REQUIRE(Core::Nx2Debug::ParseHexBytes("0000803f") == one);
    REQUIRE(Core::Nx2Debug::ParseHexBytes("0x00 00 80 3F") == one);
    for (const char* bad : {"", "0x", "abc", "zz", "0x-1"}) {
        CAPTURE(bad);
        REQUIRE_THROWS_AS(Core::Nx2Debug::ParseHexBytes(bad), std::runtime_error);
    }
}

TEST_CASE("Debug memory formats as hex, words and floats", "[core][nx2_debug_server]") {
    std::array<u8, 16> bytes{};
    const std::array<float, 4> floats{1.0f, std::numeric_limits<float>::quiet_NaN(),
                                      -std::numeric_limits<float>::infinity(), -2.5f};
    std::memcpy(bytes.data(), floats.data(), bytes.size());
    REQUIRE(Core::Nx2Debug::FormatMemory(std::span{bytes}.first(4), "hex") ==
            json{{"hex", "0000803f"}});
    REQUIRE(Core::Nx2Debug::FormatMemory(bytes, "f32") ==
            json{{"f32", {1.0, "nan", "-inf", -2.5}}});
    REQUIRE(Core::Nx2Debug::FormatMemory(std::span{bytes}.first(4), "u32") ==
            json{{"u32", {0x3f800000u}}});
    REQUIRE(Core::Nx2Debug::FormatMemory(std::span{bytes}.first(8), "u64") ==
            json{{"u64", {"0x7fc000003f800000"}}});
    REQUIRE_THROWS_AS(Core::Nx2Debug::FormatMemory(std::span{bytes}.first(12), "u64"),
                      std::runtime_error);
    REQUIRE_THROWS_AS(Core::Nx2Debug::FormatMemory(bytes, "f16"), std::runtime_error);
}

TEST_CASE("Debug control hands GPU reads to the rasterizer once", "[core][nx2_debug_server]") {
    using namespace VideoCore::Nx2Debug;
    const ControlSession session;
    const ConsumerScope emulated{EMULATED};
    const Submission submitted = RequestGpuRead({.gpu_address = 0x1000, .size = 8});
    REQUIRE(HasRequests());
    const auto request = TakeGpuRead(EMULATED);
    REQUIRE(request);
    REQUIRE(request->gpu_address == 0x1000);
    REQUIRE(request->size == 8);
    REQUIRE_FALSE(HasRequests());
    REQUIRE_FALSE(TakeGpuRead(EMULATED));
    const u64 ticket = submitted.ticket;
    std::thread rasterizer{[ticket] {
        GpuReadResult result{};
        result.bytes = {1, 2, 3};
        result.address_space = 9;
        FinishGpuRead(ticket, std::move(result));
    }};
    const auto result = WaitGpuRead(ticket, 10s);
    rasterizer.join();
    REQUIRE(result);
    REQUIRE(result->bytes == std::vector<u8>{1, 2, 3});
    REQUIRE(result->address_space == 9);
    REQUIRE(result->consumer == EMULATED);

    const Submission canceled = RequestGpuRead({.gpu_address = 0, .size = 4});
    CancelGpuRead(canceled.ticket);
    REQUIRE_FALSE(HasRequests());
    REQUIRE_FALSE(WaitGpuRead(canceled.ticket, 1ms));
}

TEST_CASE("Debug control delivers ASTC fusion requests in order", "[core][nx2_debug_server]") {
    using namespace VideoCore::Nx2Debug;
    BeginSession();
    auto disable = RequestAstcFusion(false);
    auto query = RequestAstcFusion(std::nullopt);
    REQUIRE(HasRequests());
    auto request = TakeAstcFusion();
    REQUIRE(request);
    REQUIRE(request->enable == false);
    request->result.set_value({.supported = true, .enabled = false, .marked_for_refresh = 6});
    REQUIRE(disable.wait_for(1ms) == std::future_status::ready);
    REQUIRE(disable.get().marked_for_refresh == 6);

    REQUIRE(HasRequests());
    request = TakeAstcFusion();
    REQUIRE(request);
    REQUIRE_FALSE(request->enable.has_value());
    request->result.set_value({.supported = true, .enabled = false, .marked_for_refresh = 0});
    REQUIRE(query.wait_for(1ms) == std::future_status::ready);
    REQUIRE_FALSE(query.get().enabled);
    REQUIRE_FALSE(HasRequests());

    auto pending = RequestAstcFusion(true);
    EndSession();
    REQUIRE_FALSE(HasRequests());
    REQUIRE(pending.wait_for(1ms) == std::future_status::ready);
    REQUIRE_THROWS_AS(pending.get(), std::future_error);
}

TEST_CASE("Debug server tells a waiting handler that its client left", "[core][nx2_debug_server]") {
    std::atomic<bool> noticed{};
    Handlers handlers{{"wait", [&noticed](const json&, const ClientGone& client_gone) -> json {
                           const auto deadline = std::chrono::steady_clock::now() + 10s;
                           while (!client_gone()) {
                               if (std::chrono::steady_clock::now() >= deadline) {
                                   return {};
                               }
                               std::this_thread::sleep_for(2ms);
                           }
                           noticed = true;
                           return {};
                       }}};
    Core::Nx2Debug::Server server{{"127.0.0.1", 0}, std::move(handlers)};
    {
        boost::asio::io_context io;
        boost::asio::ip::tcp::socket socket{io};
        socket.connect({boost::asio::ip::make_address("127.0.0.1"), server.Port()});
        boost::asio::write(socket,
                           boost::asio::buffer(std::string{"{\"id\":1,\"method\":\"wait\"}\n"}));
        std::this_thread::sleep_for(50ms);
    }
    const auto deadline = std::chrono::steady_clock::now() + 10s;
    while (!noticed && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(5ms);
    }
    REQUIRE(noticed);
}

TEST_CASE("Debug input steps parse buttons, sticks and frames", "[core][nx2_debug_server]") {
    const auto step = Core::Nx2Debug::ParseInputStep(
        json{{"buttons", {"A", "ZL"}}, {"left_stick", {1.0, -0.5}}, {"frames", 3}});
    REQUIRE(step.frames == 3);
    REQUIRE(step.input.buttons == (Core::HID::NpadButton::A | Core::HID::NpadButton::ZL));
    REQUIRE(step.input.left->x == Core::HID::HID_JOYSTICK_MAX);
    REQUIRE(step.input.left->y == -16384);
    REQUIRE_FALSE(step.input.right);
    const auto idle = Core::Nx2Debug::ParseInputStep(json{{"frames", 1}});
    REQUIRE(idle.input.buttons == Core::HID::NpadButton::None);
    for (const json& bad :
         {json{{"buttons", {"A"}}}, json{{"frames", 0}}, json{{"frames", 36001}},
          json{{"frames", 1}, {"buttons", {"Home"}}}, json{{"frames", 1}, {"stick_l", {0, 0}}},
          json{{"frames", 1}, {"left_stick", {1.5, 0}}}, json{{"frames", 1}, {"right_stick", {0}}},
          json::array()}) {
        CAPTURE(bad.dump());
        REQUIRE_THROWS_AS(Core::Nx2Debug::ParseInputStep(bad), std::exception);
    }
}

TEST_CASE("Debug input steps follow the present count exactly", "[core][nx2_debug_server]") {
    std::vector<Core::Nx2Debug::InputStep> steps(3);
    steps[0] = {.input = {.buttons = Core::HID::NpadButton::A, .left = {}, .right = {}},
                .frames = 2};
    steps[1] = {.input = {}, .frames = 1};
    steps[2] = {.input = {.buttons = Core::HID::NpadButton::B, .left = {}, .right = {}},
                .frames = 1};
    REQUIRE_FALSE(Core::Nx2Debug::InputAt(steps, 10, 9));
    REQUIRE(Core::Nx2Debug::InputAt(steps, 10, 10)->buttons == Core::HID::NpadButton::A);
    REQUIRE(Core::Nx2Debug::InputAt(steps, 10, 11)->buttons == Core::HID::NpadButton::A);
    REQUIRE(Core::Nx2Debug::InputAt(steps, 10, 12)->buttons == Core::HID::NpadButton::None);
    REQUIRE(Core::Nx2Debug::InputAt(steps, 10, 13)->buttons == Core::HID::NpadButton::B);
    REQUIRE_FALSE(Core::Nx2Debug::InputAt(steps, 10, 14));
}

TEST_CASE("Injected input merges buttons and replaces sticks while installed",
          "[core][nx2_debug_server]") {
    Core::HID::EmulatedController controller{Core::HID::NpadIdType::Player1};
    REQUIRE(controller.GetNpadButtons().raw == Core::HID::NpadButton::None);
    Core::HID::InjectedInput input{.buttons = Core::HID::NpadButton::A | Core::HID::NpadButton::ZR,
                                   .left = Core::HID::AnalogStickState{.x = -30000, .y = 20000},
                                   .right = {}};
    bool active = true;
    controller.SetInputInjector([&]() -> std::optional<Core::HID::InjectedInput> {
        return active ? std::optional{input} : std::nullopt;
    });
    using enum Core::HID::NpadButton;
    REQUIRE(controller.GetNpadButtons().raw == (A | ZR | StickLLeft | StickLUp));
    REQUIRE(controller.GetSticks().left.x == -30000);
    REQUIRE(controller.GetSticks().left.y == 20000);
    REQUIRE(controller.GetSticks().right.x == 0);
    active = false;
    REQUIRE(controller.GetNpadButtons().raw == None);
    active = true;
    controller.SetInputInjector({});
    REQUIRE(controller.GetNpadButtons().raw == None);
    REQUIRE(controller.GetSticks().left.x == 0);
}

TEST_CASE("Debug server draw hashes take 1 to 16 hex digits", "[core][nx2_debug_server]") {
    REQUIRE(Core::Nx2Debug::ParseDrawHash("621c4755") == 0x621c4755);
    REQUIRE(Core::Nx2Debug::ParseDrawHash("0x3DDFB1D7621C4755") == 0x3ddfb1d7621c4755);
    for (const char* bad : {"", "0x", "3ddfb1d7621c47551", "3ddfb1d7621c475g", " 621c4755"}) {
        REQUIRE_THROWS_AS(Core::Nx2Debug::ParseDrawHash(bad), std::runtime_error);
    }
}

TEST_CASE("Debug server nvn_stats keeps the latest heartbeat lines", "[core][nx2_debug_server]") {
    const std::vector<std::string> lines{
        "[1] Core <Info> [nvn] status: presents=10",
        "[1] Core <Info> [nvn] memory: synthetic lists 1",
        "[1] Render.Vulkan <Info> [nvn] gpuprof 10 s window (10.0 s): presents=300",
        "[1] Render.Vulkan <Info> [nvn] gpuprof 10 s window: gpu ms per frame old",
        "[1] Render.Vulkan <Info> [nvn] storage census: 5 images, estimated MiB (count): old",
        "[2] Core <Info> [nvn] status: presents=20",
        "[2] Core <Info> [nvn] replay stage=3 seq=9 completed=8",
        "[2] Render.Vulkan <Info> [nvn] gpuprof 10 s window (10.0 s): presents=600",
        "[2] Render.Vulkan <Info> [nvn] gpuprof 10 s window: gpu ms per frame new",
        "[2] Render.Vulkan <Info> [nvn] gpuprof tags top  1: other",
        "[2] Render.Vulkan <Info> [nvn] storage census: 7 images, estimated MiB (count): new",
        "[2] Render.Vulkan <Info> [nvn] storage census: cache holders MiB (count): a",
        "[2] Render.Vulkan <Info> [nvn] storage census: #1 64x64x1",
    };
    const json stats = Core::Nx2Debug::NvnStatsFromLog(lines, 2);
    REQUIRE(stats["status"] == lines[5]);
    REQUIRE(stats["memory"] == lines[1]);
    REQUIRE(stats["replay_stage"] == lines[6]);
    REQUIRE(stats["gpuprof_window"] == json{lines[7], lines[8]});
    REQUIRE(stats["storage_census"] == json{lines[10], lines[11]});
    REQUIRE(stats["storage_census_total"] == 3);
    REQUIRE_FALSE(stats.contains("note"));
    const json empty = Core::Nx2Debug::NvnStatsFromLog({}, 2);
    REQUIRE(empty["memory"].is_null());
    REQUIRE(empty["gpuprof_window"].empty());
    REQUIRE(empty.contains("note"));
}

TEST_CASE("NVN draw probe skips by stage hash and takes a census per full frame",
          "[core][nx2_debug_server]") {
    namespace Probe = VideoCommon::NvnDrawProbe;
    Probe::Reset();
    SCOPE_EXIT {
        Probe::Reset();
    };
    REQUIRE_FALSE(Probe::Active());
    Probe::DrawInfo a{};
    a.hashes[0] = 0xa0;
    a.hashes[1] = 0xa1;
    a.count = 3;
    Probe::DrawInfo b{};
    b.hashes[0] = 0xb0;
    b.count = 6;

    Probe::SetSkip({0xa1}, Probe::SkipMode::Skip);
    REQUIRE(Probe::Active());
    REQUIRE(Probe::OnDraw(a));
    REQUIRE_FALSE(Probe::OnDraw(b));
    Probe::SetSkip({0xa1}, Probe::SkipMode::Only);
    REQUIRE_FALSE(Probe::OnDraw(a));
    REQUIRE(Probe::OnDraw(b));
    Probe::SetSkip({}, Probe::SkipMode::Skip);
    REQUIRE_FALSE(Probe::Active());

    REQUIRE_FALSE(Probe::ArmCensus(1));
    REQUIRE(Probe::Active());
    (void)Probe::OnDraw(b);
    Probe::OnPresent();
    REQUIRE(Probe::LastCensus().present == 0);
    (void)Probe::OnDraw(a);
    (void)Probe::OnDraw(b);
    (void)Probe::OnDraw(b);
    Probe::OnPresent();
    const Probe::Census census = Probe::LastCensus();
    REQUIRE(census.present != 0);
    REQUIRE(census.draws == 3);
    REQUIRE(census.rows.size() == 2);
    REQUIRE(census.rows[0].first.hashes[0] == 0xb0);
    REQUIRE(census.rows[0].draws == 2);
    REQUIRE(census.rows[0].elements == 12);
    REQUIRE_FALSE(Probe::Active());

    const Tests::TempDir temp_dir{"eden-nvn-draw-probe-test"};
    const std::filesystem::path& directory = temp_dir.Path();
    const std::string dir = Common::FS::ToUTF8String(directory.generic_u8string());
    Probe::ArmDump(0xb0, dir);
    REQUIRE_FALSE(Probe::DumpRequested(a).has_value());
    const auto ticket = Probe::DumpRequested(b);
    REQUIRE(ticket.has_value());
    REQUIRE(ticket->path.starts_with(dir + "/nvn-draw-dump-00000000000000b0-p"));
    REQUIRE(ticket->count == 1);
    REQUIRE_FALSE(Probe::DumpRequested(b).has_value());
    REQUIRE_FALSE(Probe::Active());
    REQUIRE_FALSE(Probe::GetDump().done);
    Probe::WriteDump(*ticket, "draw\n");
    REQUIRE(Probe::GetDump().done);
    REQUIRE(Probe::GetDump().path == ticket->path);
}

TEST_CASE("NVN draw probe frame census covers exactly the next full frame",
          "[core][nx2_debug_server]") {
    namespace Probe = VideoCommon::NvnDrawProbe;
    Probe::Reset();
    SCOPE_EXIT {
        Probe::Reset();
    };
    Probe::DrawInfo a{};
    a.hashes[0] = 0xa0;
    a.count = 3;
    Probe::DispatchInfo dispatch{};
    dispatch.hash = 0xc0;
    dispatch.groups = {2, 1, 1};

    const u64 token = Probe::ArmFrameCensus();
    REQUIRE(token != 0);
    REQUIRE(Probe::Active());
    (void)Probe::OnDraw(a);
    Probe::Census census;
    REQUIRE(Probe::TakeFrameCensus(token, census) == Probe::FrameCensus::Pending);
    Probe::OnPresent();
    REQUIRE_FALSE(Probe::ArmCensus(1));
    Probe::OnPresent();
    REQUIRE(Probe::TakeFrameCensus(token, census) == Probe::FrameCensus::Ready);
    REQUIRE(census.draws == 0);
    REQUIRE(Probe::TakeFrameCensus(token, census) == Probe::FrameCensus::Gone);

    const u64 second = Probe::ArmFrameCensus();
    REQUIRE(second != token);
    Probe::OnPresent();
    (void)Probe::OnDraw(a);
    (void)Probe::OnDraw(a);
    (void)Probe::OnDispatch(dispatch);
    REQUIRE(Probe::TakeFrameCensus(second, census) == Probe::FrameCensus::Pending);
    Probe::OnPresent();
    REQUIRE(Probe::TakeFrameCensus(second, census) == Probe::FrameCensus::Ready);
    REQUIRE(census.draws == 2);
    REQUIRE(census.rows.size() == 1);
    REQUIRE(census.rows[0].elements == 6);
    REQUIRE(census.dispatches == 1);
    REQUIRE(census.dispatch_rows[0].groups == 2);
    REQUIRE(census.present != 0);
    REQUIRE_FALSE(Probe::Active());

    const u64 canceled = Probe::ArmFrameCensus();
    Probe::CancelFrameCensus(canceled);
    REQUIRE(Probe::TakeFrameCensus(canceled, census) == Probe::FrameCensus::Gone);
    REQUIRE_FALSE(Probe::Active());

    const u64 reset = Probe::ArmFrameCensus();
    Probe::OnPresent();
    Probe::Reset();
    REQUIRE(Probe::TakeFrameCensus(reset, census) == Probe::FrameCensus::Gone);
    REQUIRE_FALSE(Probe::Active());
}

TEST_CASE("NVN draw probe dumps the next dispatches of a compute program into one file",
          "[core][nx2_debug_server]") {
    namespace Probe = VideoCommon::NvnDrawProbe;
    Probe::Reset();
    const Tests::TempDir temp_dir{"eden-nvn-dispatch-probe-test"};
    const std::filesystem::path& directory = temp_dir.Path();
    SCOPE_EXIT {
        Probe::Reset();
    };
    const std::string dir = Common::FS::ToUTF8String(directory.generic_u8string());
    const Probe::DispatchInfo sky{.hash = 0xfd1176a6c7fe62ce, .groups = {1, 1, 1}};
    const Probe::DispatchInfo other{.hash = 0xc1, .groups = {8, 1, 1}};
    Probe::DrawInfo draw{};
    draw.hashes[0] = 0xfd1176a6c7fe62ce;

    Probe::ArmDump(sky.hash, dir, 2);
    REQUIRE(Probe::Active());
    REQUIRE(Probe::GetDump().count == 2);
    REQUIRE_FALSE(Probe::DumpRequested(other).has_value());
    const auto first = Probe::DumpRequested(sky);
    REQUIRE(first.has_value());
    REQUIRE(first->path.starts_with(dir + "/nvn-dispatch-dump-fd1176a6c7fe62ce-p"));
    REQUIRE((first->index == 0 && first->count == 2));
    REQUIRE(Probe::GetDump().kind == "dispatch");
    REQUIRE_FALSE(Probe::DumpRequested(draw).has_value());
    REQUIRE(Probe::Active());

    std::array<u8, 0x60> c3{};
    const std::array<f32, 4> exposure{8.0f, 1.0f, 0.5f, -2.0f};
    std::memcpy(c3.data() + 0x10, exposure.data(), sizeof(exposure));
    const u32 marker = 0xdeadbeef;
    std::memcpy(c3.data() + 0x50, &marker, sizeof(marker));
    std::string section = "NVN dispatch dump 1 of 2\nbinding 2 compute c3 uniform slot 0:\n";
    Probe::AppendRows(section, c3);
    Probe::WriteDump(*first, section);
    REQUIRE(Probe::GetDump().written == 1);
    REQUIRE_FALSE(Probe::GetDump().done);

    const auto second = Probe::DumpRequested(sky);
    REQUIRE(second.has_value());
    REQUIRE((second->index == 1 && second->path == first->path));
    REQUIRE_FALSE(Probe::Active());
    REQUIRE_FALSE(Probe::DumpRequested(sky).has_value());
    Probe::WriteDump(*second, "NVN dispatch dump 2 of 2\n");
    const Probe::DumpState state = Probe::GetDump();
    REQUIRE((state.done && state.written == 2 && state.error.empty()));
    REQUIRE(state.path == first->path);

    const std::string text =
        Common::FS::ReadStringFromFile(first->path, Common::FS::FileType::BinaryFile);
    INFO(text);
    REQUIRE(text == section + "NVN dispatch dump 2 of 2\n");
    REQUIRE(text.find("  000000: zeros\n") != std::string::npos);
    REQUIRE(text.find("  000010: 00 00 00 41 00 00 80 3f 00 00 00 3f 00 00 00 c0 | f32 8 1 0.5 -2 "
                      "| u32 1090519040 1065353216 1056964608 3221225472\n") != std::string::npos);
    REQUIRE(text.find("  000020..00004f: zeros (3 rows)\n") != std::string::npos);
    REQUIRE(text.find("  000050: ef be ad de") != std::string::npos);

    Probe::ArmDump(sky.hash, dir, 99);
    REQUIRE(Probe::GetDump().count == Probe::MaxDumpCount);
    Probe::WriteDump(*second, "late\n");
    REQUIRE(Probe::GetDump().written == 0);
}

TEST_CASE("NVN draw probe skips dispatches by compute hash and takes their census",
          "[core][nx2_debug_server]") {
    namespace Probe = VideoCommon::NvnDrawProbe;
    Probe::Reset();
    SCOPE_EXIT {
        Probe::Reset();
    };
    const Probe::DispatchInfo direct{.hash = 0xc0, .groups = {4, 2, 1}, .indirect = false};
    const Probe::DispatchInfo indirect{.hash = 0xc0, .groups = {}, .indirect = true};
    const Probe::DispatchInfo other{.hash = 0xc1, .groups = {8, 1, 1}, .indirect = false};
    Probe::DrawInfo draw{};
    draw.hashes[0] = 0xa0;

    Probe::SetSkip({0xc0}, Probe::SkipMode::Skip);
    REQUIRE(Probe::Active());
    REQUIRE(Probe::OnDispatch(direct));
    REQUIRE(Probe::OnDispatch(indirect));
    REQUIRE_FALSE(Probe::OnDispatch(other));
    REQUIRE_FALSE(Probe::OnDraw(draw));
    Probe::SetSkip({0xa0, 0xc0}, Probe::SkipMode::Only);
    REQUIRE_FALSE(Probe::OnDraw(draw));
    REQUIRE(Probe::OnDispatch(direct));
    REQUIRE_FALSE(Probe::OnDispatch(other));
    Probe::SetSkip({}, Probe::SkipMode::Only);
    REQUIRE(Probe::OnDraw(draw));
    REQUIRE_FALSE(Probe::OnDispatch(direct));

    Probe::SetSkip({0xc0}, Probe::SkipMode::Skip);
    REQUIRE_FALSE(Probe::ArmCensus(1));
    (void)Probe::OnDispatch(other);
    Probe::OnPresent();
    REQUIRE(Probe::LastCensus().dispatch_rows.empty());
    (void)Probe::OnDispatch(direct);
    (void)Probe::OnDispatch(direct);
    (void)Probe::OnDispatch(indirect);
    (void)Probe::OnDispatch(other);
    (void)Probe::OnDraw(draw);
    Probe::OnPresent();
    const Probe::Census census = Probe::LastCensus();
    REQUIRE(census.present != 0);
    REQUIRE(census.draws == 1);
    REQUIRE(census.dispatches == 4);
    REQUIRE(census.skipped_dispatches == 3);
    REQUIRE(census.dispatch_rows.size() == 2);
    const Probe::DispatchRow& first = census.dispatch_rows[0];
    REQUIRE(first.hash == 0xc0);
    REQUIRE(first.count == 3);
    REQUIRE(first.groups == 16);
    REQUIRE(first.indirect == 1);
    REQUIRE(first.skipped == 3);
    const Probe::DispatchRow& second = census.dispatch_rows[1];
    REQUIRE(second.hash == 0xc1);
    REQUIRE(second.count == 1);
    REQUIRE(second.groups == 8);
    REQUIRE(second.indirect == 0);
    REQUIRE(second.skipped == 0);

    REQUIRE(Probe::Active());
    Probe::SetSkip({}, Probe::SkipMode::Skip);
    REQUIRE_FALSE(Probe::Active());
}

namespace {

std::vector<json> ReadManifest(const std::filesystem::path& directory) {
    std::vector<json> entries;
    std::ifstream file{directory / "manifest.jsonl"};
    for (std::string line; std::getline(file, line);) {
        entries.push_back(json::parse(line));
    }
    return entries;
}

void WriteManifest(const std::filesystem::path& directory, std::span<const json> entries) {
    std::ofstream file{directory / "manifest.jsonl"};
    for (const json& entry : entries) {
        file << entry.dump() << '\n';
    }
}

Vulkan::Nvn::DebugCaptureJob TestCaptureJob(const std::filesystem::path& directory, u64 ticket) {
    Vulkan::Nvn::DebugCaptureJob job{
        .ticket = ticket,
        .directory = directory,
        .frame = 812,
        .seconds = 40.25,
        .after_draws = 9,
        .picture = {.width = 2, .height = 2},
        .picture_pixels = std::vector<u8>(16, 0x80),
        .census = R"({"kind":"pipeline","index":0,"hashes":{"vertex":"00000000000000aa"},)"
                  R"("draws":9})"
                  "\n",
        .census_summary = R"("census_present":811,"draws":9,"dispatches":0)",
    };
    job.raw = {
        .format = VideoCore::Surface::PixelFormat::A8B8G8R8_UNORM,
        .width = 2,
        .height = 2,
        .crop = {.x = 0, .y = 0, .width = 2, .height = 2},
        .gpu_addr = 0x8000000,
        .data = {0, 0, 0, 255, 255, 0, 0, 255, 0, 255, 0, 255, 255, 255, 255, 255},
    };
    return job;
}

const json& EntryOfKind(const std::vector<json>& entries, std::string_view kind) {
    for (const json& entry : entries) {
        if (entry.value("kind", std::string{}) == kind) {
            return entry;
        }
    }
    FAIL("no manifest entry of kind " << kind);
    return entries.front();
}

}

TEST_CASE("VTX-HLE capture writes the frame, a raw present entry, the census and a summary",
          "[core][nx2_debug_server]") {
    const Tests::TempDir temp{"nvn-capture"};
    const auto job = TestCaptureJob(temp.Path(), 1);
    const auto outcome = Vulkan::Nvn::WriteDebugCapture(job, {}, [] { return true; });
    REQUIRE(outcome.error.empty());
    REQUIRE(outcome.images == 1);
    REQUIRE_FALSE(outcome.truncated);
    REQUIRE_FALSE(outcome.aborted);
    const auto entries = ReadManifest(temp.Path());
    REQUIRE(entries.size() == 4);
    const json& frame = entries.front();
    REQUIRE(frame["kind"] == "frame");
    REQUIRE(frame["frame"] == 812);
    REQUIRE(frame["seconds"] == 40.25);
    REQUIRE(frame["vtx_hle"] == true);
    REQUIRE(frame["image"] == "present.png");

    const json& present = EntryOfKind(entries, "present");
    const std::string name = present["name"];
    REQUIRE(name == "0000_present_A8B8G8R8_UNORM_2x2_8000000");
    REQUIRE(present["after_draws"] == 9);
    REQUIRE(present["format"] == "A8B8G8R8_UNORM");
    REQUIRE(present["width"] == 2);
    REQUIRE(present["height"] == 2);
    REQUIRE(present["depth"] == 1);
    REQUIRE(present["gpu_addr"] == "0x8000000");
    REQUIRE(present["rescaled"] == false);
    REQUIRE(present["crop"]["width"] == 2);
    REQUIRE(present["raw"] == name + ".raw.zst");
    REQUIRE(present["png"] == name + ".png");
    REQUIRE(present["preview"] == "raw");
    REQUIRE(present["presentation_png"] == "present.png");
    REQUIRE_FALSE(present.contains("skipped"));
    REQUIRE(present["min"] == json::array({0.0, 0.0, 0.0, 1.0}));
    REQUIRE(present["max"] == json::array({1.0, 1.0, 1.0, 1.0}));
    REQUIRE(present["nan"] == json::array({0, 0, 0, 0}));

    std::ifstream raw_file{temp.Path() / (name + ".raw.zst"), std::ios::binary};
    const std::vector<u8> compressed{std::istreambuf_iterator<char>{raw_file}, {}};
    REQUIRE(Common::Compression::DecompressDataZSTD(compressed) == job.raw.data);
    REQUIRE(std::filesystem::exists(temp.Path() / (name + ".png")));
    REQUIRE(std::filesystem::exists(temp.Path() / "present.png"));

    REQUIRE(EntryOfKind(entries, "pipeline")["draws"] == 9);
    const json& summary = entries.back();
    REQUIRE(summary["kind"] == "summary");
    REQUIRE(summary["vtx_hle"] == true);
    REQUIRE(summary["images"] == 1);
    REQUIRE(summary["bytes"] == outcome.bytes);
    REQUIRE(summary["bytes"].get<size_t>() > 0);
    REQUIRE(summary["passes"].is_null());
    REQUIRE(summary["truncated"] == false);
    REQUIRE(summary["census_present"] == 811);
    REQUIRE(summary["draws"] == 9);
    REQUIRE(summary["dispatches"] == 0);
    REQUIRE_FALSE(summary.contains("aborted"));
}

TEST_CASE("VTX-HLE capture falls back to the window picture when the raw image is not usable",
          "[core][nx2_debug_server]") {
    const Tests::TempDir temp{"nvn-capture-fallback"};
    SECTION("format the preview cannot read back") {
        auto job = TestCaptureJob(temp.Path(), 1);
        job.raw.skipped = "format";
        job.raw.data.clear();
        const auto outcome = Vulkan::Nvn::WriteDebugCapture(job, {}, [] { return true; });
        REQUIRE(outcome.error.empty());
        REQUIRE(outcome.images == 0);
        REQUIRE_FALSE(outcome.truncated);
        const auto entries = ReadManifest(temp.Path());
        const json& present = EntryOfKind(entries, "present");
        REQUIRE(present["skipped"] == "format");
        REQUIRE(present["raw"].is_null());
        REQUIRE(present["png"] == "present.png");
        REQUIRE(present["preview"] == "presentation");
        REQUIRE(entries.back()["images"] == 0);
    }
    SECTION("over the byte cap") {
        const auto job = TestCaptureJob(temp.Path(), 1);
        const auto outcome =
            Vulkan::Nvn::WriteDebugCapture(job, {.max_bytes = 8}, [] { return true; });
        REQUIRE(outcome.error.empty());
        REQUIRE(outcome.truncated);
        const auto entries = ReadManifest(temp.Path());
        REQUIRE(EntryOfKind(entries, "present")["skipped"] == "size");
        REQUIRE(entries.back()["truncated"] == true);
        REQUIRE_FALSE(std::filesystem::exists(
            temp.Path() / "0000_present_A8B8G8R8_UNORM_2x2_8000000.raw.zst"));
    }
    SECTION("skipped for size when the readback was not recorded") {
        auto job = TestCaptureJob(temp.Path(), 1);
        job.raw.skipped = "size";
        job.raw.data.clear();
        const auto outcome = Vulkan::Nvn::WriteDebugCapture(job, {}, [] { return true; });
        REQUIRE(outcome.truncated);
        REQUIRE(ReadManifest(temp.Path()).back()["truncated"] == true);
    }
}

TEST_CASE("VTX-HLE capture closes the manifest when the capture is canceled",
          "[core][nx2_debug_server]") {
    const Tests::TempDir temp{"nvn-capture-cancel"};
    const auto job = TestCaptureJob(temp.Path(), 1);
    const auto outcome = Vulkan::Nvn::WriteDebugCapture(job, {}, [] { return false; });
    REQUIRE(outcome.aborted);
    REQUIRE(outcome.error.empty());
    const auto entries = ReadManifest(temp.Path());
    REQUIRE(entries.size() == 2);
    REQUIRE(entries.back()["kind"] == "summary");
    REQUIRE(entries.back()["aborted"] == true);
    REQUIRE_FALSE(std::filesystem::exists(temp.Path() / "present.png"));
}

TEST_CASE("VTX-HLE capture writer finishes captures off the caller's thread",
          "[core][nx2_debug_server]") {
    using namespace VideoCore::Nx2Debug;
    const Tests::TempDir temp{"nvn-capture-writer"};
    const ControlSession session;
    g_active_consumer = NVN;
    const ConsumerScope nvn{NVN};
    Vulkan::Nvn::DebugCaptureWriter writer;

    const Submission done = RequestCapture({.directory = temp.Path() / "done"});
    REQUIRE(TakeCapture(NVN));
    REQUIRE(writer.Enqueue(TestCaptureJob(temp.Path() / "done", done.ticket)));
    const auto result = WaitCapture(done.ticket, 10s);
    REQUIRE(result);
    REQUIRE(result->error.empty());
    REQUIRE(result->consumer == NVN);
    REQUIRE(ReadManifest(temp.Path() / "done").back()["kind"] == "summary");

    const Submission canceled = RequestCapture({.directory = temp.Path() / "canceled"});
    REQUIRE(TakeCapture(NVN));
    CancelCapture(canceled.ticket);
    REQUIRE(writer.Enqueue(TestCaptureJob(temp.Path() / "canceled", canceled.ticket)));
    writer.WaitIdle();
    REQUIRE(ReadManifest(temp.Path() / "canceled").back()["aborted"] == true);
    REQUIRE_FALSE(WaitCapture(canceled.ticket, 1ms));
    REQUIRE(RequestCapture({.directory = temp.Path() / "next"}).error.empty());
}

TEST_CASE("VTX-HLE capture writer refuses jobs past its queue cap", "[core][nx2_debug_server]") {
    const Tests::TempDir temp{"nvn-capture-queue"};
    Vulkan::Nvn::DebugCaptureWriter writer{{}, 0};
    REQUIRE_FALSE(writer.Enqueue(TestCaptureJob(temp.Path(), 1)));
    writer.WaitIdle();
    REQUIRE_FALSE(std::filesystem::exists(temp.Path() / "manifest.jsonl"));
}

TEST_CASE("VTX-HLE capture frame names images, caps readbacks and filters sampled textures",
          "[core][nx2_debug_server]") {
    using Vulkan::Nvn::DebugCaptureFrame;
    using Vulkan::Nvn::DebugCaptureImage;
    using VideoCore::Surface::PixelFormat;
    DebugCaptureFrame frame{{.sampled = true, .sampled_tics = {7, 9}, .max_bytes = 40,
                             .max_images = 3}};
    REQUIRE(frame.WantSampled(7));
    REQUIRE_FALSE(frame.WantSampled(8));
    REQUIRE(DebugCaptureFrame{{.sampled = true}}.WantSampled(8));
    REQUIRE_FALSE(DebugCaptureFrame{}.WantSampled(7));

    int storage = 0;
    REQUIRE(frame.FirstSampledUse(0, &storage, 0, 0));
    REQUIRE_FALSE(frame.FirstSampledUse(0, &storage, 0, 0));
    REQUIRE(frame.FirstSampledUse(1, &storage, 0, 0));
    REQUIRE(frame.FirstSampledUse(0, &storage, 1, 0));

    const auto image = [](u32 width, size_t bytes) {
        return DebugCaptureImage{.format = PixelFormat::A8B8G8R8_UNORM,
                                 .width = width,
                                 .height = 1,
                                 .gpu_addr = 0x1000,
                                 .bytes = bytes};
    };
    const auto first = frame.Reserve("pass000_d0-4_rt0", image(4, 16));
    REQUIRE(first == 0u);
    auto skipped = image(2, 8);
    skipped.skipped = "msaa";
    REQUIRE_FALSE(frame.Reserve("pass000_d0-4_rt1", skipped));
    REQUIRE(frame.Reserve("pass001_d4-9_rt0", image(4, 16)) == 2u);
    REQUIRE_FALSE(frame.Reserve("pass002_d9-9_rt0", image(4, 16)));
    REQUIRE(frame.Truncated());
    REQUIRE(frame.RecordedBytes() == 32);
    REQUIRE_FALSE(frame.Reserve("pass003_d9-9_rt0", image(1, 4)));
    REQUIRE(frame.Sequence() == 5);

    frame.Fill(0, std::vector<u8>(16, 0xab));
    frame.Fill(2, std::vector<u8>(8, 0xcd));
    frame.Fill(99, std::vector<u8>(4, 0));
    const auto images = frame.TakeImages();
    REQUIRE(images.size() == 3);
    REQUIRE(images[0].name == "0000_pass000_d0-4_rt0_A8B8G8R8_UNORM_4x1_1000");
    REQUIRE(images[0].filled);
    REQUIRE(images[0].data == std::vector<u8>(16, 0xab));
    REQUIRE(images[1].name == "0001_pass000_d0-4_rt1_A8B8G8R8_UNORM_2x1_1000");
    REQUIRE(images[1].skipped == "msaa");
    REQUIRE(images[2].name == "0002_pass001_d4-9_rt0_A8B8G8R8_UNORM_4x1_1000");
    REQUIRE_FALSE(images[2].filled);
    REQUIRE(frame.TakeImages().empty());

    DebugCaptureFrame failing{};
    const auto index = failing.Reserve("dispatch0000_00000000000000aa_img0", image(1, 4));
    REQUIRE(index);
    failing.Fill(*index, std::vector<u8>(4, 1));
    failing.FailReadback(*index);
    REQUIRE_FALSE(failing.TakeImages().front().filled);

    std::array<u64, 2> hashes{0xaa, 0x1234567890abcdefULL};
    REQUIRE(Vulkan::Nvn::DebugCaptureShaderList(hashes) ==
            R"("shaders":["00000000000000aa","1234567890abcdef"])");
    std::array<u64, 2> keys{0, 0xfeedULL};
    REQUIRE(Vulkan::Nvn::DebugCaptureShaderList(hashes, keys) ==
            R"("shaders":["00000000000000aa","1234567890abcdef"],"keys":["","000000000000feed"])");
}

TEST_CASE("VTX-HLE capture frame reserves buffers under the caps and deduplicates bindings",
          "[core][nx2_debug_server]") {
    using Vulkan::Nvn::DebugCaptureEntry;
    using Vulkan::Nvn::DebugCaptureFrame;
    DebugCaptureFrame frame{{.buffers = true, .max_bytes = 24, .max_buffers = 2}};
    const Vulkan::Nvn::DebugBufferKey key{0xaa, 0, 3, 0x1000, 0, 16};
    REQUIRE(frame.FirstBufferUse(key));
    REQUIRE_FALSE(frame.FirstBufferUse(key));
    REQUIRE(frame.FirstPipelineUse(7));
    REQUIRE_FALSE(frame.FirstPipelineUse(7));
    REQUIRE_FALSE(frame.CachedKey(0xaa));
    frame.SetKey(0xaa, 0);
    frame.SetKey(0xaa, 5);
    REQUIRE(frame.CachedKey(0xaa) == 0u);

    frame.NoteRecord(R"({"kind":"draw_args","draw":0})");
    const auto first = frame.ReserveBuffer(R"("kind":"buffer","type":"uniform")", 16);
    REQUIRE(first == 1u);
    frame.NoteSkippedBuffer(R"("kind":"buffer","type":"storage")", "unbound");
    REQUIRE_FALSE(frame.ReserveBuffer(R"("kind":"buffer","type":"vertex")", 16));
    REQUIRE(frame.Truncated());
    REQUIRE(frame.RecordedBytes() == 16);
    REQUIRE(frame.ReserveBuffer(R"("kind":"buffer","type":"index")", 8) == 3u);
    REQUIRE(frame.RecordedBytes() == 24);
    REQUIRE_FALSE(frame.ReserveBuffer(R"("kind":"buffer","type":"index")", 1));
    frame.Fill(*first, std::vector<u8>(16, 0x11));
    const auto entries = frame.TakeImages();
    REQUIRE(entries.size() == 4);
    REQUIRE(entries[0].entry == DebugCaptureEntry::Record);
    REQUIRE(entries[1].entry == DebugCaptureEntry::Buffer);
    REQUIRE(entries[1].filled);
    REQUIRE(entries[2].skipped == "unbound");

    DebugCaptureFrame counted{{.buffers = true, .max_buffers = 1}};
    REQUIRE(counted.ReserveBuffer("\"kind\":\"buffer\"", 4));
    REQUIRE_FALSE(counted.ReserveBuffer("\"kind\":\"buffer\"", 4));
}

TEST_CASE("VTX-HLE capture writes buffer files by content hash and keeps records in order",
          "[core][nx2_debug_server]") {
    using Vulkan::Nvn::DebugCaptureEntry;
    using Vulkan::Nvn::DebugCaptureImage;
    const Tests::TempDir temp{"nvn-capture-buffers"};
    auto job = TestCaptureJob(temp.Path(), 1);
    job.buffers = true;
    job.draws = 1;
    job.dispatches = 1;
    const auto buffer = [](std::string tags, std::vector<u8> data, bool filled) {
        DebugCaptureImage entry{.entry = DebugCaptureEntry::Buffer, .tags = std::move(tags)};
        entry.bytes = data.size();
        entry.data = std::move(data);
        entry.filled = filled;
        return entry;
    };
    job.images.push_back(DebugCaptureImage{
        .entry = DebugCaptureEntry::Record,
        .tags = R"({"kind":"draw_args","pass":0,"draw":0,"shaders":["00000000000000aa"],)"
                R"("keys":["000000000000beef"],"topology":4,"indexed":false})"});
    job.images.push_back(buffer(R"("kind":"buffer","pass":0,"draw":0,"type":"uniform","index":0)",
                                std::vector<u8>(32, 0x5a), true));
    job.images.push_back(buffer(R"("kind":"buffer","pass":0,"draw":0,"type":"vertex","slot":0)",
                                std::vector<u8>(32, 0x5a), true));
    job.images.push_back(buffer(R"("kind":"buffer","pass":0,"draw":0,"type":"index","slot":-1)",
                                std::vector<u8>(8, 0), false));
    job.images.push_back(DebugCaptureImage{
        .entry = DebugCaptureEntry::Record,
        .tags = R"({"kind":"launch","dispatch":0,"after_draws":1,"grid":[1,1,1]})"});
    const auto outcome = Vulkan::Nvn::WriteDebugCapture(job, {}, [] { return true; });
    REQUIRE(outcome.error.empty());
    REQUIRE(outcome.buffers == 2);
    REQUIRE(outcome.buffer_files == 1);
    const auto entries = ReadManifest(temp.Path());
    REQUIRE(entries[1]["kind"] == "draw_args");
    REQUIRE(entries[1]["keys"][0] == "000000000000beef");
    REQUIRE(entries[2]["kind"] == "buffer");
    REQUIRE(entries[2]["hash"] == entries[3]["hash"]);
    const std::string raw = entries[2]["raw"].get<std::string>();
    REQUIRE(raw.starts_with("buffer_"));
    REQUIRE(raw.ends_with(".bin.zst"));
    REQUIRE(std::filesystem::exists(temp.Path() / raw));
    REQUIRE(entries[4]["skipped"] == "readback");
    REQUIRE_FALSE(entries[4].contains("raw"));
    REQUIRE(entries[5]["kind"] == "launch");
    const json& summary = entries.back();
    REQUIRE(summary["buffers"] == 2);
    REQUIRE(summary["buffer_files"] == 1);
    REQUIRE(summary["captured_draws"] == 1);
    REQUIRE(summary["captured_dispatches"] == 1);
}

TEST_CASE("VTX-HLE capture writes pass, depth, sampled and dispatch images before the present",
          "[core][nx2_debug_server]") {
    using Vulkan::Nvn::DebugCaptureImage;
    using Vulkan::Nvn::DebugDepthEncoding;
    using VideoCore::Surface::PixelFormat;
    const Tests::TempDir temp{"nvn-capture-images"};
    auto job = TestCaptureJob(temp.Path(), 1);
    job.passes = 2;
    job.present_sequence = 5;
    job.images.push_back({
        .name = "0000_pass000_d0-9_rt0_A8B8G8R8_UNORM_2x2_8000000",
        .tags = R"("kind":"pass","pass":0,"first_draw":0,"draw_count":9,"slot":0,)"
                R"("shaders":["00000000000000aa"])",
        .format = PixelFormat::A8B8G8R8_UNORM,
        .width = 2,
        .height = 2,
        .gpu_addr = 0x8000000,
        .bytes = 16,
        .data = std::vector<u8>(16, 0x40),
        .filled = true,
    });
    std::vector<u8> depth(16);
    const float one = 1.0f;
    std::memcpy(depth.data() + 12, &one, sizeof(one));
    job.images.push_back({
        .name = "0001_pass000_d0-9_rt8_D32_FLOAT_2x2_9000000",
        .tags = R"("kind":"pass","pass":0,"first_draw":0,"draw_count":9,"slot":8,"shaders":[])",
        .format = PixelFormat::D32_FLOAT,
        .width = 2,
        .height = 2,
        .gpu_addr = 0x9000000,
        .depth_encoding = DebugDepthEncoding::Float32,
        .bytes = 16,
        .data = depth,
        .filled = true,
    });
    std::vector<u8> block(8);
    block[0] = 0xff;
    block[1] = 0xff;
    job.images.push_back({
        .name = "0002_pass000_tex00_s1_tic7_ASTC_2D_4X4_UNORM_4x4_a000000",
        .tags = R"("kind":"sampled","pass":0,"draw":3,"stage":1,"tic":7,"index":0)",
        .format = PixelFormat::ASTC_2D_4X4_UNORM,
        .host_blocks = PixelFormat::BC1_RGBA_UNORM,
        .width = 4,
        .height = 4,
        .gpu_addr = 0xa000000,
        .bytes = 8,
        .data = block,
        .filled = true,
    });
    job.images.push_back({
        .name = "0003_dispatch0000_00000000000000bb_img0_R32_FLOAT_2x1_b000000",
        .tags = R"("kind":"dispatch","dispatch":0,"after_draws":9,"slot":0,)"
                R"("shaders":["00000000000000bb"])",
        .format = PixelFormat::R32_FLOAT,
        .width = 2,
        .height = 1,
        .gpu_addr = 0xb000000,
        .bytes = 8,
    });
    job.images.push_back({
        .name = "0004_pass001_tex00_s1_tic9_A8B8G8R8_UNORM_64x64_c000000",
        .tags = R"("kind":"sampled","pass":1,"draw":5,"stage":1,"tic":9,"index":0)",
        .format = PixelFormat::A8B8G8R8_UNORM,
        .width = 64,
        .height = 64,
        .gpu_addr = 0xc000000,
        .skipped = "size",
    });
    job.collect_truncated = true;

    const auto outcome = Vulkan::Nvn::WriteDebugCapture(job, {}, [] { return true; });
    REQUIRE(outcome.error.empty());
    REQUIRE(outcome.images == 4);
    const auto entries = ReadManifest(temp.Path());
    REQUIRE(entries.size() == 9);
    REQUIRE(entries[0]["kind"] == "frame");

    const json& color = entries[1];
    REQUIRE(color["kind"] == "pass");
    REQUIRE(color["slot"] == 0);
    REQUIRE(color["draw_count"] == 9);
    REQUIRE(color["shaders"] == json::array({"00000000000000aa"}));
    REQUIRE(color["format"] == "A8B8G8R8_UNORM");
    REQUIRE(color["gpu_addr"] == "0x8000000");
    REQUIRE(color["depth_encoding"] == 0);
    REQUIRE(color["raw"] == color["name"].get<std::string>() + ".raw.zst");
    REQUIRE(color["png"] == color["name"].get<std::string>() + ".png");
    REQUIRE(color.contains("mean"));
    std::ifstream raw_file{temp.Path() / color["raw"].get<std::string>(), std::ios::binary};
    const std::vector<u8> compressed{std::istreambuf_iterator<char>{raw_file}, {}};
    REQUIRE(Common::Compression::DecompressDataZSTD(compressed) == std::vector<u8>(16, 0x40));

    const json& depth_entry = entries[2];
    REQUIRE(depth_entry["slot"] == 8);
    REQUIRE(depth_entry["depth_encoding"] == 3);
    REQUIRE(depth_entry["min"] == json::array({0.0}));
    REQUIRE(depth_entry["max"] == json::array({1.0}));
    REQUIRE(depth_entry["png"].is_string());

    const json& sampled = entries[3];
    REQUIRE(sampled["kind"] == "sampled");
    REQUIRE(sampled["tic"] == 7);
    REQUIRE(sampled["format"] == "ASTC_2D_4X4_UNORM");
    REQUIRE(sampled["host_format"] == "BC1_RGBA_UNORM");
    REQUIRE(sampled["preview"] == "decoded");
    REQUIRE(sampled["png"].is_string());

    const json& dispatch = entries[4];
    REQUIRE(dispatch["kind"] == "dispatch");
    REQUIRE(dispatch["skipped"] == "readback");
    REQUIRE_FALSE(dispatch.contains("raw"));
    REQUIRE_FALSE(std::filesystem::exists(temp.Path() /
                                          (dispatch["name"].get<std::string>() + ".raw.zst")));

    REQUIRE(entries[5]["skipped"] == "size");
    REQUIRE(entries[5]["width"] == 64);

    const json& present = entries[6];
    REQUIRE(present["kind"] == "present");
    REQUIRE(present["name"] == "0005_present_A8B8G8R8_UNORM_2x2_8000000");
    REQUIRE(entries[7]["kind"] == "pipeline");

    const json& summary = entries[8];
    REQUIRE(summary["images"] == 4);
    REQUIRE(summary["passes"] == 2);
    REQUIRE(summary["truncated"] == true);
    REQUIRE(summary["bytes"] == outcome.bytes);
}

TEST_CASE("VTX-HLE capture stops writing images when the capture is canceled midway",
          "[core][nx2_debug_server]") {
    const Tests::TempDir temp{"nvn-capture-images-cancel"};
    auto job = TestCaptureJob(temp.Path(), 1);
    job.passes = 1;
    for (u32 i = 0; i < 3; ++i) {
        job.images.push_back({
            .name = fmt::format("{:04}_pass000_d0-1_rt{}_A8B8G8R8_UNORM_1x1_0", i, i),
            .tags = R"("kind":"pass","pass":0,"first_draw":0,"draw_count":1,"slot":0)",
            .format = VideoCore::Surface::PixelFormat::A8B8G8R8_UNORM,
            .width = 1,
            .height = 1,
            .bytes = 4,
            .data = std::vector<u8>(4, 0xff),
            .filled = true,
        });
    }
    int calls = 0;
    const auto outcome =
        Vulkan::Nvn::WriteDebugCapture(job, {}, [&calls] { return ++calls <= 2; });
    REQUIRE(outcome.aborted);
    REQUIRE(outcome.images == 1);
    const auto entries = ReadManifest(temp.Path());
    REQUIRE(entries.size() == 3);
    REQUIRE(entries[1]["kind"] == "pass");
    REQUIRE(entries.back()["aborted"] == true);
    REQUIRE(entries.back()["passes"] == 1);
    REQUIRE_FALSE(std::filesystem::exists(temp.Path() / "present.png"));
}

TEST_CASE("capture_frame results share keys on both paths and honour VTX-HLE buffers",
          "[core][nx2_debug_server]") {
    const Tests::TempDir temp{"capture-result"};
    const std::array emulated{
        json{{"kind", "frame"}, {"frame", 61}, {"seconds", 12.5}},
        json{{"name", "0000_present"}, {"kind", "present"}, {"after_draws", 4}},
        json{{"kind", "buffer"}, {"hash", "00"}},
        json{{"kind", "summary"}, {"images", 1}, {"passes", 0}, {"truncated", false}},
    };
    WriteManifest(temp.Path(), emulated);
    const json plain = Core::Nx2Debug::CaptureFrameResult(
        temp.Path(), false, {.sampled = true, .buffers = true}, 1);
    REQUIRE(plain["sampled"] == true);
    REQUIRE(plain["buffers"] == true);
    REQUIRE(plain["entries_total"] == 2);
    REQUIRE(plain["entries"].size() == 1);
    REQUIRE(plain["kinds"]["present"] == 1);
    REQUIRE(plain["frame"]["seconds"] == 12.5);
    REQUIRE(plain["index_command"].get<std::string>().find("frame_dump_index.py") !=
            std::string::npos);
    REQUIRE_FALSE(plain.contains("vtx_hle"));
    REQUIRE_FALSE(plain.contains("ignored"));

    const auto job = TestCaptureJob(temp.Path(), 1);
    REQUIRE(Vulkan::Nvn::WriteDebugCapture(job, {}, [] { return true; }).error.empty());
    const json hle = Core::Nx2Debug::CaptureFrameResult(
        temp.Path(), true,
        {.sampled = true, .buffers = true, .sampled_max_mib = 4, .sampled_tics = true}, 200);
    for (const char* key :
         {"directory", "frame", "summary", "kinds", "entries_total", "entries", "index_command",
          "sampled", "buffers"}) {
        INFO(key);
        REQUIRE(hle.contains(key));
    }
    REQUIRE(hle["vtx_hle"] == true);
    REQUIRE(hle["sampled"] == true);
    REQUIRE(hle["buffers"] == true);
    REQUIRE(hle["ignored"].empty());
    REQUIRE(hle["note"].get<std::string>().find("Ignored here") == std::string::npos);
    REQUIRE(hle["note"].get<std::string>().find("draw_args") != std::string::npos);
    REQUIRE(hle["present"]["kind"] == "present");
    REQUIRE(hle["kinds"]["pipeline"] == 1);
    REQUIRE(hle["summary"]["passes"].is_null());
    REQUIRE(hle["image"].get<std::string>().ends_with("present.png"));

    const json quiet = Core::Nx2Debug::CaptureFrameResult(temp.Path(), true, {}, 200);
    REQUIRE(quiet["ignored"].empty());
    REQUIRE(quiet["note"].get<std::string>().find("Ignored here") == std::string::npos);
}

namespace {

struct FakePool {
    struct Run {
        u64 size;
        u64 physical_serial;
        u64 physical_offset;
    };
    u64 serial{};
    u64 address{};
    u64 size{};
    bool is_virtual{};
    std::map<u64, Run> virtual_runs;
};

struct FakePools {
    void Add(FakePool pool) {
        auto shared = std::make_shared<FakePool>(std::move(pool));
        by_serial[shared->serial] = shared;
        by_address[shared->address] = shared;
    }
    Vulkan::Nvn::DebugReadPlan Plan(u64 address, u64 size) const {
        return Vulkan::Nvn::PlanDebugRead(
            by_address, by_serial, [](const FakePool& pool) { return pool.is_virtual; }, address,
            size);
    }
    std::map<u64, std::shared_ptr<FakePool>> by_address;
    std::unordered_map<u64, std::shared_ptr<FakePool>> by_serial;
};

}

TEST_CASE("VTX-HLE GPU reads split at pool and virtual mapping boundaries",
          "[core][nx2_debug_server]") {
    FakePools pools;
    pools.Add({.serial = 1, .address = 0x10000, .size = 0x4000});
    pools.Add({.serial = 2, .address = 0x14000, .size = 0x2000});
    pools.Add({.serial = 3, .address = 0x40000, .size = 0x8000});
    pools.Add({.serial = 9,
               .address = 0x100000,
               .size = 0x10000,
               .is_virtual = true,
               .virtual_runs = {{0x0, {0x1000, 3, 0x6000}},
                                {0x1000, {0x800, 1, 0x200}},
                                {0x1800, {0x800, 3, 0x0}},
                                {0x4000, {0x1000, 77, 0x0}},
                                {0x6000, {0x1000, 2, 0x1800}}}});

    const auto physical = pools.Plan(0x13ff0, 0x20);
    REQUIRE(physical.error.empty());
    REQUIRE(physical.segments.size() == 2);
    REQUIRE(physical.segments[0].pool_serial == 1);
    REQUIRE(physical.segments[0].pool_offset == 0x3ff0);
    REQUIRE(physical.segments[0].size == 0x10);
    REQUIRE(physical.segments[1].pool_serial == 2);
    REQUIRE(physical.segments[1].pool_offset == 0);
    REQUIRE_FALSE(physical.segments[1].through_virtual);

    const auto scattered = pools.Plan(0x100f00, 0xa00);
    REQUIRE(scattered.error.empty());
    REQUIRE(scattered.segments.size() == 3);
    REQUIRE(scattered.segments[0].pool_serial == 3);
    REQUIRE(scattered.segments[0].pool_offset == 0x6f00);
    REQUIRE(scattered.segments[0].size == 0x100);
    REQUIRE(scattered.segments[1].pool_serial == 1);
    REQUIRE(scattered.segments[1].pool_offset == 0x200);
    REQUIRE(scattered.segments[1].size == 0x800);
    REQUIRE(scattered.segments[2].pool_serial == 3);
    REQUIRE(scattered.segments[2].pool_offset == 0);
    REQUIRE(scattered.segments[2].size == 0x100);
    REQUIRE(scattered.segments[2].gpu_address == 0x101800);
    for (const auto& segment : scattered.segments) {
        REQUIRE(segment.through_virtual);
        REQUIRE(segment.virtual_serial == 9);
    }

    const auto gap = pools.Plan(0x101ff0, 0x20);
    REQUIRE(gap.error.find("unmapped page of virtual pool 9") != std::string::npos);
    REQUIRE(gap.error.find("0x102000") != std::string::npos);
    REQUIRE(gap.error.find("next mapping starts at offset 0x4000") != std::string::npos);

    const auto tail = pools.Plan(0x107000, 4);
    REQUIRE(tail.error.find("nothing is mapped after it") != std::string::npos);

    const auto outside = pools.Plan(0x16000, 4);
    REQUIRE(outside.error.find("not inside an NVN memory pool") != std::string::npos);
    REQUIRE(outside.error.find("ends at 0x16000") != std::string::npos);
    REQUIRE(pools.Plan(0x100, 4).error.find("not inside an NVN memory pool") !=
            std::string::npos);

    const auto gone = pools.Plan(0x104000, 4);
    REQUIRE(gone.error.find("to pool 77, which no longer exists") != std::string::npos);

    const auto past = pools.Plan(0x106000, 0x1000);
    REQUIRE(past.error.find("past the end of pool 2") != std::string::npos);
}

TEST_CASE("Screenshot requests can be withdrawn only before a renderer claims them",
          "[core][nx2_debug_server]") {
    VideoCore::RendererSettings settings;
    REQUIRE(settings.CancelScreenshot());

    std::string failure;
    int completed = 0;
    settings.screenshot_complete_callback = [&](bool) { ++completed; };
    settings.screenshot_failed_callback = [&](std::string error) { failure = std::move(error); };
    settings.screenshot_requested = true;
    REQUIRE(settings.CancelScreenshot());
    REQUIRE_FALSE(settings.screenshot_requested.load());
    REQUIRE_FALSE(settings.ClaimScreenshot());

    settings.screenshot_requested = true;
    REQUIRE(settings.ClaimScreenshot());
    REQUIRE_FALSE(settings.CancelScreenshot());
    REQUIRE(settings.screenshot_requested.load());
    settings.FailScreenshot("readback failed");
    REQUIRE(failure == "readback failed");
    REQUIRE(completed == 0);
    REQUIRE_FALSE(settings.screenshot_requested.load());
    REQUIRE_FALSE(settings.screenshot_claimed.load());

    settings.screenshot_failed_callback = {};
    settings.screenshot_requested = true;
    REQUIRE(settings.ClaimScreenshot());
    settings.FailScreenshot("no failure callback");
    REQUIRE(completed == 1);
    REQUIRE_FALSE(settings.screenshot_requested.load());

    settings.screenshot_requested = true;
    REQUIRE(settings.ClaimScreenshot());
    settings.ReleaseScreenshotClaim();
    REQUIRE(settings.CancelScreenshot());
    REQUIRE_FALSE(settings.screenshot_requested.load());
}

TEST_CASE("Debug server nvn_draw_skip get reads, set resets the mode, add keeps it",
          "[core][nx2_debug_server]") {
    namespace Probe = VideoCommon::NvnDrawProbe;
    Probe::Reset();
    SCOPE_EXIT {
        Probe::Reset();
    };
    using Core::Nx2Debug::ApplyNvnDrawSkip;
    REQUIRE(ApplyNvnDrawSkip(json::object())["mode"] == "skip");
    REQUIRE_THROWS_WITH(ApplyNvnDrawSkip({{"action", "get"}, {"mode", "only"}}),
                        Catch::Matchers::ContainsSubstring("get does not take 'mode'"));
    REQUIRE_THROWS_WITH(ApplyNvnDrawSkip({{"action", "clear"}, {"mode", "only"}}),
                        Catch::Matchers::ContainsSubstring("clear does not take 'mode'"));
    REQUIRE_THROWS_WITH(ApplyNvnDrawSkip({{"action", "bogus"}}),
                        Catch::Matchers::ContainsSubstring("want get, set"));

    json state = ApplyNvnDrawSkip({{"action", "set"}, {"hashes", {"a1"}}, {"mode", "only"}});
    REQUIRE(state["mode"] == "only");
    REQUIRE(state["hashes"] == json{"00000000000000a1"});
    REQUIRE(ApplyNvnDrawSkip(json::object())["mode"] == "only");

    state = ApplyNvnDrawSkip({{"action", "add"}, {"hashes", {"b2"}}});
    REQUIRE(state["mode"] == "only");
    REQUIRE(state["hashes"].size() == 2);

    state = ApplyNvnDrawSkip({{"action", "remove"}, {"hashes", {"a1"}}});
    REQUIRE(state["mode"] == "only");
    REQUIRE(state["hashes"] == json{"00000000000000b2"});

    state = ApplyNvnDrawSkip({{"action", "set"}, {"hashes", {"c3"}}, {"first", 2}, {"count", 3}});
    REQUIRE(state["mode"] == "skip");
    REQUIRE(state["first"] == 2);
    REQUIRE(state["count"] == 3);

    state = ApplyNvnDrawSkip({{"action", "clear"}});
    REQUIRE(state["mode"] == "skip");
    REQUIRE(state["hashes"].empty());
    REQUIRE(state["count"].is_null());
}

TEST_CASE("Debug server astc_fusion answers have one shape", "[core][nx2_debug_server]") {
    using Core::Nx2Debug::AstcFusionOutcome;
    using Core::Nx2Debug::AstcFusionReply;
    const std::vector<json> replies{
        AstcFusionReply(AstcFusionOutcome::NotVulkan, true, {}),
        AstcFusionReply(AstcFusionOutcome::VtxHle, std::nullopt, {}),
        AstcFusionReply(AstcFusionOutcome::Queued, false, {}),
        AstcFusionReply(AstcFusionOutcome::Done, false,
                        Core::Nx2Debug::AstcFusionState{
                            .supported = true, .enabled = false, .marked_for_refresh = 4}),
        AstcFusionReply(AstcFusionOutcome::Done, std::nullopt,
                        Core::Nx2Debug::AstcFusionState{.supported = false}),
    };
    for (const json& reply : replies) {
        INFO(reply.dump());
        for (const char* key : {"supported", "enabled", "requested", "applied", "queued",
                                "marked_for_refresh", "graphics_path"}) {
            REQUIRE(reply.contains(key));
        }
    }
    REQUIRE(replies[0]["requested"] == true);
    REQUIRE(replies[0]["enabled"].is_null());
    REQUIRE(replies[0]["note"].get<std::string>().find("Vulkan") != std::string::npos);
    REQUIRE(replies[1]["graphics_path"] == "vtx_hle");
    REQUIRE(replies[1]["requested"].is_null());
    REQUIRE(replies[1]["applied"] == false);
    REQUIRE(replies[2]["queued"] == true);
    REQUIRE(replies[2]["applied"] == false);
    REQUIRE(replies[3]["applied"] == true);
    REQUIRE(replies[3]["enabled"] == false);
    REQUIRE(replies[3]["marked_for_refresh"] == 4);
    REQUIRE_FALSE(replies[3].contains("note"));
    REQUIRE(replies[4]["applied"] == false);
    REQUIRE(replies[4].contains("note"));
}

TEST_CASE("Debug control reports which renderers are registered", "[core][nx2_debug_server]") {
    using namespace VideoCore::Nx2Debug;
    REQUIRE_FALSE(ConsumerRegistered(NVN));
    {
        const ConsumerScope nvn{NVN};
        REQUIRE(ConsumerRegistered(NVN));
        REQUIRE_FALSE(ConsumerRegistered(EMULATED));
    }
    REQUIRE_FALSE(ConsumerRegistered(NVN));
}
