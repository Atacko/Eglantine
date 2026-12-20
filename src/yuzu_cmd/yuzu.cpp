// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: 2014 Citra Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <iterator>
#include <fstream>
#include <vector>
#include <cstdlib>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <csignal>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <regex>
#include <string>
#include <string_view>
#include "common/fs/fs_util.h"
#include "common/settings_enums.h"
#include "core/launch_params.h"
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif
#define SDL_MAIN_USE_CALLBACKS 1
#include <SDL3/SDL_main.h>

#include <fmt/ostream.h>

#include "common/driver_shader_cache.h"
#include "common/fs/fs_util.h"
#include "common/fs/path_util.h"
#include "common/logging.h"
#include "common/nx2_sampler.h"
#include "common/scm_rev.h"
#include "common/settings.h"
#include "common/string_util.h"
#include "core/core.h"
#include "core/core_timing.h"
#include "core/cpu_manager.h"
#include "core/crypto/key_manager.h"
#include "core/file_sys/common_funcs.h"
#include "core/file_sys/nup_writer.h"
#include "core/file_sys/registered_cache.h"
#include "core/file_sys/vfs/vfs_real.h"
#include "core/hle/service/am/applet_manager.h"
#include "core/hle/service/filesystem/filesystem.h"
#include "core/loader/loader.h"
#include "core/savestate/kernel_state.h"
#include "core/savestate/savestate.h"
#include "frontend_common/config.h"
#include "input_common/drivers/keyboard.h"
#include "input_common/main.h"
#include "network/network.h"
#include "sdl_config.h"
#include "video_core/gpu.h"
#include "video_core/rasterizer_interface.h"
#include "video_core/renderer_base.h"
#include "video_core/shader_warm/shader_warm_builder.h"
#include "yuzu_cmd/emu_window/emu_window_sdl3.h"
#ifdef HAS_OPENGL
#include "yuzu_cmd/emu_window/emu_window_sdl3_gl.h"
#endif
#include "yuzu_cmd/emu_window/emu_window_sdl3_null.h"
#include "yuzu_cmd/emu_window/emu_window_sdl3_vk.h"
#ifdef YUZU_ENABLE_MCP
#include "mcp/server.h"
#include "yuzu_cmd/mcp_host_cli.h"
#endif

#if defined(__unix__) || defined(__APPLE__)
#include <sys/resource.h>
#endif

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#include "common/windows/timer_resolution.h"
#endif

#ifdef _WIN32
extern "C" {
__declspec(dllexport) unsigned long NvOptimusEnablement = 0x00000001;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
}

static void PrintCodeAddress(const char* label, const void* address) {
    HMODULE module{};
    char name[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           static_cast<LPCSTR>(address), &module)) {
        GetModuleFileNameA(module, name, sizeof(name));
    }
    const char* base_name = std::strrchr(name, '\\');
    std::fprintf(stderr, "  %s %p %s+%#llx\n", label, address, base_name ? base_name + 1 : name,
                 static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(address) -
                                                 reinterpret_cast<uintptr_t>(module)));
}

static LONG WINAPI WriteCrashDump(EXCEPTION_POINTERS* exception) {
    static std::atomic<bool> written{};
    const char* directory = std::getenv("EDEN_NX2_CRASH_DUMP");
    if (directory == nullptr || written.exchange(true)) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    const EXCEPTION_RECORD& record = *exception->ExceptionRecord;
    std::fprintf(stderr, "Unhandled exception %#lx on thread %lu, info %#llx %#llx\n",
                 record.ExceptionCode, GetCurrentThreadId(),
                 static_cast<unsigned long long>(record.NumberParameters > 0 ? record.ExceptionInformation[0] : 0),
                 static_cast<unsigned long long>(record.NumberParameters > 1 ? record.ExceptionInformation[1] : 0));
    PrintCodeAddress("at", record.ExceptionAddress);
    void* frames[48];
    const USHORT count = RtlCaptureStackBackTrace(0, 48, frames, nullptr);
    for (USHORT i = 0; i < count; ++i) {
        PrintCodeAddress("frame", frames[i]);
    }
    std::fflush(stderr);
    struct ExceptionInformation {
        DWORD thread_id;
        EXCEPTION_POINTERS* exception_pointers;
        BOOL client_pointers;
    };
    using MiniDumpWriteDumpFn = BOOL(WINAPI*)(HANDLE, DWORD, HANDLE, int, const ExceptionInformation*,
                                              const void*, const void*);
    const HMODULE dbghelp = LoadLibraryA("dbghelp.dll");
    const auto write = dbghelp ? reinterpret_cast<MiniDumpWriteDumpFn>(
                                     GetProcAddress(dbghelp, "MiniDumpWriteDump"))
                               : nullptr;
    if (write == nullptr) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    char path[MAX_PATH];
    std::snprintf(path, sizeof(path), "%s\\eden-crash-%lu.dmp", directory, GetCurrentProcessId());
    const HANDLE file = CreateFileA(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        const ExceptionInformation information{GetCurrentThreadId(), exception, FALSE};
        const BOOL ok = write(GetCurrentProcess(), GetCurrentProcessId(), file, 0x1000,
                              &information, nullptr, nullptr);
        const DWORD error = ok ? 0 : GetLastError();
        CloseHandle(file);
        std::fprintf(stderr, ok ? "Crash dump written to %s\n" : "Crash dump to %s failed (%#lx)\n",
                     path, error);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
#endif

static void OnStateChanged(const Network::RoomMember::State& state) {
    switch (state) {
    case Network::RoomMember::State::Idle:
        LOG_DEBUG(Network, "Network is idle");
        break;
    case Network::RoomMember::State::Joining:
        LOG_DEBUG(Network, "Connection sequence to room started");
        break;
    case Network::RoomMember::State::Joined:
        LOG_DEBUG(Network, "Successfully joined to the room");
        break;
    case Network::RoomMember::State::Moderator:
        LOG_DEBUG(Network, "Successfully joined the room as a moderator");
        break;
    default:
        break;
    }
}

static void OnNetworkError(const Network::RoomMember::Error& error) {
    switch (error) {
    case Network::RoomMember::Error::LostConnection:
        LOG_DEBUG(Network, "Lost connection to the room");
        break;
    case Network::RoomMember::Error::CouldNotConnect:
        LOG_ERROR(Network, "Error: Could not connect");
        exit(1);
        break;
    case Network::RoomMember::Error::NameCollision:
        LOG_ERROR(
            Network,
            "You tried to use the same nickname as another user that is connected to the Room");
        exit(1);
        break;
    case Network::RoomMember::Error::IpCollision:
        LOG_ERROR(Network, "You tried to use the same fake IP-Address as another user that is "
                           "connected to the Room");
        exit(1);
        break;
    case Network::RoomMember::Error::WrongPassword:
        LOG_ERROR(Network, "Room replied with: Wrong password");
        exit(1);
        break;
    case Network::RoomMember::Error::WrongVersion:
        LOG_ERROR(Network,
                  "You are using a different version than the room you are trying to connect to");
        exit(1);
        break;
    case Network::RoomMember::Error::RoomIsFull:
        LOG_ERROR(Network, "The room is full");
        exit(1);
        break;
    case Network::RoomMember::Error::HostKicked:
        LOG_ERROR(Network, "You have been kicked by the host");
        break;
    case Network::RoomMember::Error::HostBanned:
        LOG_ERROR(Network, "You have been banned by the host");
        break;
    case Network::RoomMember::Error::UnknownError:
        LOG_ERROR(Network, "UnknownError");
        break;
    case Network::RoomMember::Error::PermissionDenied:
        LOG_ERROR(Network, "PermissionDenied");
        break;
    case Network::RoomMember::Error::NoSuchUser:
        LOG_ERROR(Network, "NoSuchUser");
        break;
    }
}

static void OnMessageReceived(const Network::ChatEntry& msg) {
    std::cout << std::endl << msg.nickname << ": " << msg.message << std::endl << std::endl;
}

static void OnStatusMessageReceived(const Network::StatusMessageEntry& msg) {
    std::string message = [&]() {
        switch (msg.type) {
        case Network::IdMemberJoin:
            return fmt::format("{} has joined", msg.nickname);
        case Network::IdMemberLeave:
            return fmt::format("{} has left", msg.nickname);
        case Network::IdMemberKicked:
            return fmt::format("{} has been kicked", msg.nickname);
        case Network::IdMemberBanned:
            return fmt::format("{} has been banned", msg.nickname);
        case Network::IdAddressUnbanned:
            return fmt::format("{} has been unbanned", msg.nickname);
        default:
            return std::string{};
        }
    }();
    if (!message.empty())
        std::cout << std::endl << "* " << message << std::endl << std::endl;
}

struct SdlState {
    Core::System system{};
    InputCommon::InputSubsystem input_subsystem{};
    std::unique_ptr<EmuWindow_SDL3> emu_window;
    bool network_initialized{};
#ifdef YUZU_ENABLE_MCP
    std::unique_ptr<CliMcpHost> mcp_host;
    std::unique_ptr<Mcp::Server> mcp_server;
#endif
};

constexpr int kRestartExitCode = 75;
static std::atomic_bool restart_requested{false};
static std::atomic_bool savestate_apply_failed{false};

struct RestartHandoff {
    u64 program_id{};
    s32 program_index{};
    s32 previous_program_index{-1};
    std::vector<std::vector<u8>> user_channel;
};

static std::filesystem::path RestartHandoffPath() {
    return Common::FS::GetEdenPath(Common::FS::EdenPath::EdenDir) / "restart-handoff.bin";
}

template <typename T>
static void PutRaw(std::ostream& out, const T& value) {
    out.write(reinterpret_cast<const char*>(&value), sizeof(value));
}

template <typename T>
static void GetRaw(std::istream& in, T& value) {
    in.read(reinterpret_cast<char*>(&value), sizeof(value));
}

constexpr u32 kHandoffMaxEntries = 256;
constexpr u64 kHandoffMaxTotalSize = 64u << 20;

static bool WriteRestartHandoff(const RestartHandoff& handoff) {
    u64 total = 0;
    for (const auto& entry : handoff.user_channel) {
        total += entry.size();
    }
    if (handoff.user_channel.size() > kHandoffMaxEntries || total > kHandoffMaxTotalSize) {
        return false;
    }
    std::ofstream out{RestartHandoffPath(), std::ios::binary | std::ios::trunc};
    PutRaw(out, handoff.program_id);
    PutRaw(out, handoff.program_index);
    PutRaw(out, handoff.previous_program_index);
    PutRaw(out, static_cast<u32>(handoff.user_channel.size()));
    for (const auto& entry : handoff.user_channel) {
        PutRaw(out, static_cast<u32>(entry.size()));
        out.write(reinterpret_cast<const char*>(entry.data()), std::streamsize(entry.size()));
    }
    out.close();
    return !out.fail();
}

static std::optional<RestartHandoff> ReadRestartHandoff() {
    std::ifstream in{RestartHandoffPath(), std::ios::binary};
    RestartHandoff handoff;
    u32 count{};
    GetRaw(in, handoff.program_id);
    GetRaw(in, handoff.program_index);
    GetRaw(in, handoff.previous_program_index);
    GetRaw(in, count);
    if (in.fail() || count > kHandoffMaxEntries) {
        return std::nullopt;
    }
    u64 total = 0;
    for (u32 i = 0; i < count; ++i) {
        u32 size{};
        GetRaw(in, size);
        total += size;
        if (in.fail() || total > kHandoffMaxTotalSize) {
            return std::nullopt;
        }
        auto& entry = handoff.user_channel.emplace_back(size);
        in.read(reinterpret_cast<char*>(entry.data()), std::streamsize(size));
        if (in.fail()) {
            return std::nullopt;
        }
    }
    return handoff;
}

static void FollowMovedLegacyPaths(SdlConfig& config) {
    namespace fs = std::filesystem;
    using Common::FS::EdenPath;
    using Common::FS::EmuPath;

    static constexpr std::array legacy_roots{EmuPath::CitronDir, EmuPath::SudachiDir,
                                             EmuPath::SuyuDir, EmuPath::YuzuDir,
                                             EmuPath::LegacyEdenDir};
    static constexpr std::array paths{EdenPath::NANDDir,  EdenPath::SDMCDir, EdenPath::SaveDir,
                                      EdenPath::LoadDir,  EdenPath::DumpDir, EdenPath::TASDir,
                                      EdenPath::ScreenshotsDir};
    const auto has_files = [](const fs::path& dir) {
        std::error_code ec;
        return fs::is_directory(dir, ec) && !fs::is_empty(dir, ec) && !ec;
    };

    const fs::path eden_dir = Common::FS::GetEdenPath(EdenPath::EdenDir);
    bool changed = false;
    for (const EmuPath root : legacy_roots) {
        const fs::path legacy_dir = Common::FS::GetLegacyPath(root).lexically_normal();
        std::error_code ec;
        if (!fs::is_directory(legacy_dir, ec) || fs::equivalent(legacy_dir, eden_dir, ec)) {
            continue;
        }
        for (const EdenPath path : paths) {
            const fs::path current = Common::FS::GetEdenPath(path).lexically_normal();
            const fs::path relative = current.lexically_relative(legacy_dir);
            if (relative.empty() || relative == "." || *relative.begin() == "..") {
                continue;
            }
            const fs::path target = (eden_dir / relative).lexically_normal();
            if (!has_files(target) && has_files(current)) {
                LOG_WARNING(Frontend,
                            "{} is inside another emulator's folder and {} holds no copy of it; "
                            "keeping it. Open Eglantine once to copy it over.",
                            Common::FS::PathToUTF8String(current),
                            Common::FS::PathToUTF8String(target));
                continue;
            }
            LOG_INFO(Frontend, "Using {} instead of {}", Common::FS::PathToUTF8String(target),
                     Common::FS::PathToUTF8String(current));
            Common::FS::SetEdenPath(path, target);
            changed = true;
        }
    }
    if (changed) {
        config.SaveAllValues();
    }
}

static std::atomic_bool pack_nup_cancel{false};
static std::atomic_bool unpack_nup_cancel{false};
static std::atomic_bool edit_nup_cancel{false};

static bool PackNup(const std::string& source, const std::string& output) {
    const auto to_path = [](const std::string& utf8) {
        return std::filesystem::path{std::u8string{utf8.begin(), utf8.end()}};
    };
    const auto dump_root = to_path(source);
    const auto archive =
        output.empty() ? FileSys::Nup::DefaultArchivePath(dump_root) : to_path(output);
    std::signal(SIGINT, [](int) { pack_nup_cancel = true; });

    const auto start = std::chrono::steady_clock::now();
    auto last_report = start;
    std::string error;
    const auto result = FileSys::Nup::PackDump(
        dump_root, archive, {},
        [&](const FileSys::Nup::PackProgress& p) {
            const auto now = std::chrono::steady_clock::now();
            if (now - last_report < std::chrono::seconds(1) && p.files_done != p.files_total) {
                return;
            }
            last_report = now;
            fmt::print(stderr, "\r{} / {} MiB, {} / {} files", p.bytes_done >> 20,
                       p.bytes_total >> 20, p.files_done, p.files_total);
        },
        &pack_nup_cancel, &error);
    const auto seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    fmt::print(stderr, "\n");
    switch (result) {
    case FileSys::Nup::PackResult::Success:
        fmt::print(stderr, "Wrote {} in {:.1f} s\n", Common::FS::PathToUTF8String(archive), seconds);
        return true;
    case FileSys::Nup::PackResult::Cancelled:
        fmt::print(stderr, "Cancelled\n");
        return false;
    default:
        fmt::print(stderr, "Packing failed: {}\n", error);
        return false;
    }
}

static bool UnpackNup(const std::string& source, const std::string& output) {
    const auto to_path = [](const std::string& utf8) {
        return std::filesystem::path{std::u8string{utf8.begin(), utf8.end()}};
    };
    const auto archive = to_path(source);
    const auto out_dir =
        output.empty() ? FileSys::Nup::DefaultExtractPath(archive) : to_path(output);
    std::signal(SIGINT, [](int) { unpack_nup_cancel = true; });

    const auto start = std::chrono::steady_clock::now();
    auto last_report = start;
    std::string error;
    const auto result = FileSys::Nup::ExtractNup(
        archive, out_dir,
        [&](const FileSys::Nup::PackProgress& p) {
            const auto now = std::chrono::steady_clock::now();
            if (now - last_report < std::chrono::seconds(1) && p.files_done != p.files_total) {
                return;
            }
            last_report = now;
            fmt::print(stderr, "\r{} / {} MiB, {} / {} files", p.bytes_done >> 20,
                       p.bytes_total >> 20, p.files_done, p.files_total);
        },
        &unpack_nup_cancel, &error);
    const auto seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    fmt::print(stderr, "\n");
    switch (result) {
    case FileSys::Nup::ExtractResult::Success:
        fmt::print(stderr, "Extracted to {} in {:.1f} s\n", Common::FS::PathToUTF8String(out_dir),
                   seconds);
        return true;
    case FileSys::Nup::ExtractResult::Cancelled:
        fmt::print(stderr, "Cancelled\n");
        return false;
    default:
        fmt::print(stderr, "Extraction failed: {}\n", error);
        return false;
    }
}

static bool EditNup(const Core::LaunchParams& lp) {
    const auto to_path = [](const std::string& utf8) {
        return std::filesystem::path{std::u8string{utf8.begin(), utf8.end()}};
    };
    const auto archive = to_path(*lp.edit_nup_source);
    FileSys::Nup::MetadataEdit edit;
    if (lp.edit_nup_name) {
        edit.title_name = *lp.edit_nup_name;
    }
    if (lp.edit_nup_publisher) {
        edit.publisher = *lp.edit_nup_publisher;
    }
    if (lp.edit_nup_version) {
        edit.display_version = *lp.edit_nup_version;
    }
    if (lp.edit_nup_icon) {
        if (lp.edit_nup_icon->empty()) {
            edit.icon = std::vector<u8>{};
        } else {
            const auto icon_path = to_path(*lp.edit_nup_icon);
            std::ifstream in(icon_path, std::ios::binary);
            if (!in) {
                fmt::print(stderr, "Cannot read icon {}\n", icon_path.string());
                return false;
            }
            edit.icon = std::vector<u8>((std::istreambuf_iterator<char>(in)), {});
            if (edit.icon->empty()) {
                fmt::print(stderr, "Icon file is empty\n");
                return false;
            }
        }
    }
    if (!edit.title_name && !edit.icon && !edit.display_version && !edit.publisher) {
        fmt::print(stderr, "Nothing to edit: pass --nup-name, --nup-icon, --nup-version or "
                           "--nup-publisher (or a --clear-* flag)\n");
        return false;
    }
    std::signal(SIGINT, [](int) { edit_nup_cancel = true; });
    std::string error;
    switch (FileSys::Nup::EditNupMetadata(archive, edit, &error, &edit_nup_cancel)) {
    case FileSys::Nup::EditResult::Success:
        fmt::print(stderr, "Updated {}\n", Common::FS::PathToUTF8String(archive));
        return true;
    case FileSys::Nup::EditResult::NoChange:
        fmt::print(stderr, "No changes to apply\n");
        return true;
    case FileSys::Nup::EditResult::Cancelled:
        fmt::print(stderr, "Cancelled\n");
        return false;
    default:
        fmt::print(stderr, "Edit failed: {}\n", error);
        return false;
    }
}

static bool BuildWarm(Core::System& system, int argc, char** argv) {
    namespace ShaderWarm = VideoCommon::ShaderWarm;
    if (argc < 5) {
        fmt::print(stderr, "usage: --build-warm <game> <title id> <output dir>\n");
        return false;
    }
    system.SetContentProvider(std::make_unique<FileSys::ContentProviderUnion>());
    system.SetFilesystem(std::make_shared<FileSys::RealVfsFilesystem>());
    const u64 title_id = std::strtoull(argv[3], nullptr, 16);
    ShaderWarm::BuildOptions options;
    options.output_dir = Common::FS::ToU8String(argv[4]);
    std::string last_stage;
    auto last_print = std::chrono::steady_clock::now();
    const auto begin = last_print;
    const auto on_progress = [&](const ShaderWarm::Progress& progress) {
        const auto now = std::chrono::steady_clock::now();
        if (progress.stage == last_stage && now - last_print < std::chrono::seconds{5}) {
            return;
        }
        last_stage = progress.stage;
        last_print = now;
        fmt::print("{:7.1f} s  {}: {} / {}\n",
                   std::chrono::duration<double>(now - begin).count(), progress.stage,
                   progress.done, progress.total);
        std::fflush(stdout);
    };
    const auto result = ShaderWarm::BuildWarmFilesWith(
        system, Common::FS::ToU8String(argv[2]), title_id, options, on_progress, {});
    std::string error;
    for (const char c : result.error) {
        switch (c) {
        case '"':
            error += "\\\"";
            break;
        case '\\':
            error += "\\\\";
            break;
        case '\n':
            error += "\\n";
            break;
        case '\r':
            error += "\\r";
            break;
        case '\t':
            error += "\\t";
            break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                error += fmt::format("\\u{:04x}", static_cast<unsigned>(c));
            } else {
                error += c;
            }
            break;
        }
    }
    fmt::print("{{\"ok\": {}, \"error\": \"{}\", \"archives\": {}, \"compute\": {}, "
               "\"skipped\": {}, \"seconds\": {:.1f}}}\n",
               result.ok, error, result.archives, result.compute_programs, result.skipped,
               std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count());
    std::fflush(stdout);
    return result.ok;
}

extern "C" SDL_AppResult SDL_AppInit(void **appstate, int argc, char **argv) {
#ifdef _WIN32
    SetUnhandledExceptionFilter(WriteCrashDump);
#endif
    Nx2Sampler::StartFromEnvironment();
    SDL_SetHint(SDL_HINT_MAIN_CALLBACK_RATE, "240");
    SdlState* state = new SdlState();
    *appstate = state;

#ifdef _WIN32
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        freopen("CONOUT$", "wb", stdout);
        freopen("CONOUT$", "wb", stderr);
    }
    _setmaxstdio(8192);
#elif defined(__unix__) || defined(__APPLE__)
    if (struct rlimit rl; getrlimit(RLIMIT_NOFILE, &rl) == 0) {
        rl.rlim_cur = std::min<rlim_t>(8192, rl.rlim_max);
        setrlimit(RLIMIT_NOFILE, &rl);
    }
#endif

    Common::Log::Initialize();
    Common::Log::SetColorConsoleBackendEnabled(true);
    Common::Log::Start();

    if (argc > 1 && std::string_view{argv[1]} == "--build-warm") {
        return BuildWarm(state->system, argc, argv) ? SDL_APP_SUCCESS : SDL_APP_FAILURE;
    }

    int option_index = 0;
#ifdef _WIN32
    int argc_w;
    auto argv_w = CommandLineToArgvW(GetCommandLineW(), &argc_w);
    if (argv_w == nullptr) {
        LOG_CRITICAL(Frontend, "Failed to get command line arguments");
        return SDL_APP_FAILURE;
    }
#else
    wchar_t **argv_w = nullptr;
#endif
    Core::LaunchParams lp = Core::ParseLaunchParams(state->system, argc, argv, argv_w);
#ifdef _WIN32
    LocalFree(argv_w);
#endif
    SdlConfig config{lp.config_path};
    FollowMovedLegacyPaths(config);
    Common::ConfigureDriverShaderCache(Settings::values.private_driver_shader_cache.GetValue(),
                                       Settings::values.driver_shader_cache_size.GetValue());
    Common::CreateDriverShaderCacheFolder();

    Core::ApplyLaunchParams(lp);

    if (lp.print_help || lp.print_version) {
        return SDL_APP_SUCCESS;
    }

    if (lp.pack_nup_source) {
        return PackNup(*lp.pack_nup_source, lp.filepath) ? SDL_APP_SUCCESS : SDL_APP_FAILURE;
    }

    if (lp.unpack_nup_source) {
        return UnpackNup(*lp.unpack_nup_source, lp.filepath) ? SDL_APP_SUCCESS : SDL_APP_FAILURE;
    }

    if (lp.edit_nup_source) {
        return EditNup(lp) ? SDL_APP_SUCCESS : SDL_APP_FAILURE;
    }

    if (lp.filepath.empty()) {
        LOG_CRITICAL(Frontend, "Failed to load ROM: No ROM specified");
        return SDL_APP_FAILURE;
    }

    state->network_initialized = Network::Init();
    if (!state->network_initialized) {
        LOG_CRITICAL(Network, "Failed to initialize room networking");
        return SDL_APP_FAILURE;
    }

    state->system.Initialize();


    state->system.ApplySettings();

    switch (Settings::values.renderer_backend.GetValue()) {
#ifdef HAS_OPENGL
    case Settings::RendererBackend::OpenGL_GLSL:
    case Settings::RendererBackend::OpenGL_GLASM:
    case Settings::RendererBackend::OpenGL_SPIRV:
        state->emu_window = std::make_unique<EmuWindow_SDL3_GL>(&state->input_subsystem, state->system, lp.fullscreen);
        break;
#endif
    case Settings::RendererBackend::Vulkan:
        state->emu_window = std::make_unique<EmuWindow_SDL3_VK>(&state->input_subsystem, state->system, lp.fullscreen);
        break;
    case Settings::RendererBackend::Null:
        state->emu_window = std::make_unique<EmuWindow_SDL3_Null>(&state->input_subsystem, state->system, lp.fullscreen);
        break;
    default:
        LOG_CRITICAL(Frontend, "Invalid renderer backend");
        return SDL_APP_FAILURE;
    }

#ifdef _WIN32
    Common::Windows::SetCurrentTimerResolutionToMaximum();
    state->system.CoreTiming().SetTimerResolutionNs(Common::Windows::GetCurrentTimerResolution());
#endif

    state->system.SetContentProvider(std::make_unique<FileSys::ContentProviderUnion>());
    state->system.SetFilesystem(std::make_shared<FileSys::RealVfsFilesystem>());
    state->system.GetFileSystemController().CreateFactories(*state->system.GetFilesystem());
    state->system.GetUserChannel().clear();

    Service::AM::FrontendAppletParameters load_parameters{
        .applet_id = Service::AM::AppletId::Application,
    };
    const char* const handoff_env = std::getenv("EDEN_CLI_RESTART_HANDOFF");
    const bool restarted = handoff_env != nullptr && handoff_env[0] != '\0';
    if (restarted) {
        auto handoff = ReadRestartHandoff();
        if (!handoff) {
            LOG_CRITICAL(Frontend, "Restart handoff {} is missing or damaged, not booting",
                         Common::FS::PathToUTF8String(RestartHandoffPath()));
            return SDL_APP_FAILURE;
        }
        state->system.GetUserChannel() = std::move(handoff->user_channel);
        load_parameters.program_id = handoff->program_id;
        load_parameters.launch_type = Service::AM::LaunchType::ApplicationInitiated;
        load_parameters.program_index = handoff->program_index;
        load_parameters.previous_program_index = handoff->previous_program_index;
        LOG_INFO(Frontend, "Restarted by the game: program index {}, {} user channel entries",
                 handoff->program_index, state->system.GetUserChannel().size());
    }
    if (const char* load_state = std::getenv("EDEN_NX2_SAVESTATE_LOAD"); restarted &&
        load_state != nullptr && load_state[0] != '\0') {
        LOG_INFO(Frontend, "Restarted by the game: EDEN_NX2_SAVESTATE_LOAD applied to the first "
                           "launch only and is ignored");
    } else if (load_state != nullptr && load_state[0] != '\0') {
        Core::SaveState::PrepareFreshBootLoad(state->system, std::filesystem::path{load_state});
        state->system.RegisterFreshProcessHook(
            [path = std::filesystem::path{load_state}](Core::System& system) {
                const auto result = Core::SaveState::LoadIntoFreshProcess(system, path);
                using HookResult = Core::System::FreshProcessHookResult;
                if (result != Core::SaveState::Result::Success) {
                    LOG_CRITICAL(Frontend, "Save state fresh-boot load {}: {}; stopping emulation",
                                 path.string(), Core::SaveState::ResultToString(result));
                    savestate_apply_failed = true;
                    return HookResult::Failed;
                }
                LOG_INFO(Frontend, "Save state fresh-boot load {}: {}", path.string(),
                         Core::SaveState::ResultToString(result));
                return HookResult::Applied;
            });
    }
    const Core::SystemResultStatus load_result = state->system.Load(*state->emu_window, lp.filepath, load_parameters);
    switch (load_result) {
    case Core::SystemResultStatus::Success:
        if (restarted) {
            std::error_code ec;
            std::filesystem::remove(RestartHandoffPath(), ec);
        }
        break;
    case Core::SystemResultStatus::ErrorGetLoader:
        LOG_CRITICAL(Frontend, "Failed to obtain loader for {}!", lp.filepath);
        return SDL_APP_FAILURE;
    case Core::SystemResultStatus::ErrorLoader:
        LOG_CRITICAL(Frontend, "Failed to load ROM!");
        return SDL_APP_FAILURE;
    case Core::SystemResultStatus::ErrorNotInitialized:
        LOG_CRITICAL(Frontend, "CPUCore not initialized");
        return SDL_APP_FAILURE;
    case Core::SystemResultStatus::ErrorVideoCore:
        LOG_CRITICAL(Frontend, "Failed to initialize VideoCore!");
        return SDL_APP_FAILURE;
    default:
        const u16 loader_id = u16(Core::SystemResultStatus::ErrorLoader);
        const u16 error_id = u16(load_result) - loader_id;
        LOG_CRITICAL(Frontend,
            "While attempting to load the ROM requested, an error occurred. Please "
            "refer to the Eglantine wiki for more information or the Eglantine discord for "
            "additional help.\n\nError Code: {:04X}-{:04X}\nError Description: {}",
            loader_id, error_id, Loader::ResultStatus(error_id));
        return SDL_APP_FAILURE;
    }

    if (lp.use_multiplayer) {
        if (auto member = Network::GetRoomMember().lock()) {
            member->BindOnChatMessageReceived(OnMessageReceived);
            member->BindOnStatusMessageReceived(OnStatusMessageReceived);
            member->BindOnStateChanged(OnStateChanged);
            member->BindOnError(OnNetworkError);
            LOG_DEBUG(Network, "Start connection to {}:{} with nickname {}", lp.address, lp.port, lp.nickname);
            member->Join(lp.nickname, lp.address.c_str(), lp.port, 0, Network::NoPreferredIP, lp.password);
        } else {
            LOG_ERROR(Network, "Could not access RoomMember");
            return SDL_APP_FAILURE;
        }
    }

    state->system.GPU().Start();
    state->system.GetCpuManager().OnGpuReady();

    if (Settings::values.use_disk_shader_cache.GetValue()) {
        VideoCommon::ShaderWarm::RefreshWarmFiles(
            state->system, state->system.GetApplicationProcessProgramID(), {});
        state->system.Renderer().ReadRasterizer()->LoadDiskResources(
            state->system.GetApplicationProcessProgramID(), std::stop_token{},
            [](VideoCore::LoadCallbackStage, size_t value, size_t total) {});
    }

    state->system.RegisterExitCallback([] {});

    state->system.RegisterExecuteProgramCallback([system = &state->system](std::size_t program_index) {
        RestartHandoff handoff{
            .program_index = static_cast<s32>(program_index),
            .user_channel = system->GetUserChannel(),
        };
        const u64 previous_program_id = system->GetApplicationProcessProgramID();
        if (previous_program_id > static_cast<u64>(Service::AM::AppletProgramId::MaxProgramId)) {
            handoff.previous_program_index =
                static_cast<s32>(previous_program_id - FileSys::GetBaseTitleID(previous_program_id));
            handoff.program_id = previous_program_id;
        }
        if (!WriteRestartHandoff(handoff)) {
            LOG_CRITICAL(Frontend, "ExecuteProgram: could not write {}, not restarting",
                         Common::FS::PathToUTF8String(RestartHandoffPath()));
            return;
        }
        LOG_INFO(Frontend, "ExecuteProgram: program index {}, exiting with code {} to restart",
                 program_index, kRestartExitCode);
        restart_requested = true;
    });

    static std::mutex shader_cache_reload_mutex;
    state->system.RegisterApplicationChangedCallback([&state](u64 changed_program_id) {
        if (!Settings::values.use_disk_shader_cache.GetValue()) {
            return;
        }

        std::scoped_lock lk{shader_cache_reload_mutex};

        LOG_INFO(Frontend, "Reloading disk shader cache for {:016X}", changed_program_id);

        state->system.Pause();
        state->system.GPU().WaitForIdle();
        state->system.GPU().ObtainContext();

        state->system.Renderer().ReadRasterizer()->LoadDiskResources(
            changed_program_id, std::stop_token{},
            [](VideoCore::LoadCallbackStage, size_t, size_t) {});

        state->system.GPU().ReleaseContext();
        state->system.Run();
    });

    void(state->system.Run());
    if (state->system.DebuggerEnabled())
        state->system.InitializeDebugger();

#ifdef YUZU_ENABLE_MCP
    if (lp.mcp_enable) {
        Mcp::ServerConfig mcp_config;
        mcp_config.port = lp.mcp_port.value_or(Settings::values.mcp_port.GetValue());
        mcp_config.allow_writes = lp.mcp_allow_writes || Settings::values.mcp_allow_writes.GetValue();
        mcp_config.bearer_token = Settings::values.mcp_token.GetValue();
        state->mcp_host = std::make_unique<CliMcpHost>(state->system, state->input_subsystem);
        state->mcp_server =
            std::make_unique<Mcp::Server>(state->system, *state->mcp_host, std::move(mcp_config));
        if (const std::string error = state->mcp_server->Start(); !error.empty()) {
            LOG_ERROR(Frontend, "MCP server: {}", error);
            state->mcp_server.reset();
        }
    }
#endif
    return SDL_APP_CONTINUE;
}
double Nx2KeyClockSeconds();

static void RunLiveKeys(InputCommon::InputSubsystem& input_subsystem, Core::System& system) {
    static const std::filesystem::path file = [] {
        const char* dir = std::getenv("EDEN_NX2_DIAG_DIR");
        return dir && *dir ? std::filesystem::path{dir} / "keys.txt" : std::filesystem::path{};
    }();
    if (file.empty()) {
        return;
    }
    static std::vector<std::pair<double, int>> releases;
    static double last_check = 0.0;
    const double now = Nx2KeyClockSeconds();
    std::erase_if(releases, [&](const std::pair<double, int>& release) {
        if (release.first > now) {
            return false;
        }
        input_subsystem.GetKeyboard()->ReleaseKey(static_cast<std::size_t>(release.second));
        return true;
    });
    if (now - last_check < 0.05) {
        return;
    }
    last_check = now;
    const auto taken = std::filesystem::path{file}.replace_extension(".taken");
    std::error_code error;
    std::filesystem::rename(file, taken, error);
    if (error) {
        return;
    }
    std::ifstream in{taken};
    std::string line;
    while (std::getline(in, line)) {
        if (line.starts_with("gpu ")) {
            const bool high = line.substr(4) == "high";
            Settings::values.gpu_accuracy.SetValue(high ? Settings::GpuAccuracy::High
                                                        : Settings::GpuAccuracy::Low);
            system.ApplySettings();
            LOG_INFO(Frontend, "Live keys: GPU accuracy {}", high ? "high" : "low");
            continue;
        }
        int code = 0, milliseconds = -1;
        if (std::sscanf(line.c_str(), "%d %d", &code, &milliseconds) < 1 || code == 0) {
            continue;
        }
        LOG_INFO(Frontend, "Live keys: {} {}{}", code < 0 ? "release" : "press", code < 0 ? -code : code,
                 milliseconds >= 0 ? fmt::format(" for {} ms", milliseconds) : "");
        if (code < 0) {
            input_subsystem.GetKeyboard()->ReleaseKey(static_cast<std::size_t>(-code));
            continue;
        }
        input_subsystem.GetKeyboard()->PressKey(static_cast<std::size_t>(code));
        if (milliseconds >= 0) {
            releases.emplace_back(now + milliseconds / 1000.0, code);
        }
    }
    in.close();
    std::filesystem::remove(taken, error);
}

static void RunKeyScript(InputCommon::InputSubsystem& input_subsystem, Core::System& system) {
    struct KeyEvent {
        double seconds;
        u64 frame;
        int code;
    };
    static const std::vector<KeyEvent> script = [] {
        std::vector<KeyEvent> events;
        const auto parse_event = [](const std::string& when,
                                    const std::string& key) -> std::optional<KeyEvent> {
            long code{};
            constexpr int max_code = (std::numeric_limits<int>::max)();
            if (Common::ParseNumberPrefix(key.c_str(), code, std::strtol, 10) != std::errc{} ||
                code < -max_code || code > max_code) {
                return std::nullopt;
            }

            KeyEvent event{.seconds = 0.0, .frame = 0, .code = static_cast<int>(code)};
            if (when.starts_with('f')) {
                const auto digits = when.find_first_not_of(" \t\r\n\v\f", 1);
                if (digits == std::string::npos || when[digits] == '-' ||
                    Common::ParseNumberPrefix(when.c_str() + digits, event.frame, std::strtoull,
                                              10) != std::errc{}) {
                    return std::nullopt;
                }
            } else if (Common::ParseNumberPrefix(when.c_str(), event.seconds, std::strtod) !=
                           std::errc{} ||
                       !std::isfinite(event.seconds)) {
                return std::nullopt;
            }
            return event;
        };
        if (const char* text = std::getenv("EDEN_NX2_KEY_SCRIPT")) {
            std::string list{text};
            if (!list.empty() && list[0] == '@') {
                std::ifstream file{list.substr(1)};
                list.assign(std::istreambuf_iterator<char>{file}, {});
            }
            size_t start = 0;
            while (start < list.size()) {
                const size_t end = (std::min)(list.find(',', start), list.size());
                const std::string item = list.substr(start, end - start);
                const size_t colon = item.find(':');
                const auto event = colon == std::string::npos
                                       ? std::nullopt
                                       : parse_event(item.substr(0, colon), item.substr(colon + 1));
                if (event) {
                    events.push_back(*event);
                } else {
                    LOG_WARNING(Frontend, "Ignoring invalid key script entry: {}", item);
                }
                start = end + 1;
            }
        }
        return events;
    }();
    static size_t next = 0;
    const double elapsed = Nx2KeyClockSeconds();
    const u64 frame = Core::g_nx2_present_count.load();
    while (next < script.size() && (script[next].frame != 0 ? script[next].frame <= frame
                                                            : script[next].seconds <= elapsed)) {
        const int code = script[next].code;
        LOG_INFO(Frontend, "Key script: {} key {} at {:.1f} s (frame {})",
                 code < 0 ? "release" : "press", code < 0 ? -code : code, elapsed, frame);
        if (code < 0) {
            input_subsystem.GetKeyboard()->ReleaseKey(static_cast<std::size_t>(-code));
        } else {
            input_subsystem.GetKeyboard()->PressKey(static_cast<std::size_t>(code));
        }
        ++next;
    }
    RunLiveKeys(input_subsystem, system);
}

static bool ParseSaveStatePresent(std::string_view field, u64& value) {
    if (field.empty()) {
        return false;
    }
    const auto [ptr, ec] = std::from_chars(field.data(), field.data() + field.size(), value, 10);
    return ec == std::errc{} && ptr == field.data() + field.size();
}

struct SaveStateRewindPlan {
    u64 save_at;
    u64 load_at;
    std::string file;
};

static const std::optional<SaveStateRewindPlan>& GetSaveStateRewindPlan() {
    static const auto plan = []() -> std::optional<SaveStateRewindPlan> {
        const char* value = std::getenv("EDEN_NX2_SAVESTATE_REWIND");
        if (value == nullptr || value[0] == '\0') {
            return std::nullopt;
        }
        const std::string_view text{value};
        const size_t a = text.find(':');
        const size_t b = a == std::string_view::npos ? a : text.find(':', a + 1);
        if (b == std::string_view::npos || b + 1 >= text.size()) {
            LOG_ERROR(Frontend, "Ignoring invalid EDEN_NX2_SAVESTATE_REWIND: {}", text);
            return std::nullopt;
        }
        u64 save_target = 0;
        u64 load_target = 0;
        if (!ParseSaveStatePresent(text.substr(0, a), save_target) ||
            !ParseSaveStatePresent(text.substr(a + 1, b - a - 1), load_target)) {
            LOG_ERROR(Frontend, "Ignoring invalid EDEN_NX2_SAVESTATE_REWIND: {}", text);
            return std::nullopt;
        }
        return SaveStateRewindPlan{save_target, load_target, std::string{text.substr(b + 1)}};
    }();
    return plan;
}

static u64 GetSaveStateRetryEvery() {
    static const u64 retry_every = []() -> u64 {
        const char* value = std::getenv("EDEN_NX2_SAVESTATE_RETRY");
        if (value == nullptr || value[0] == '\0') {
            return 0;
        }
        u64 parsed = 0;
        if (!ParseSaveStatePresent(value, parsed)) {
            LOG_ERROR(Frontend, "Ignoring invalid EDEN_NX2_SAVESTATE_RETRY: {}", value);
            return 0;
        }
        return parsed;
    }();
    return retry_every;
}

static bool SameSaveStateFile(const std::filesystem::path& a, const std::filesystem::path& b) {
    std::error_code ec_a;
    std::error_code ec_b;
    const auto abs_a = std::filesystem::weakly_canonical(std::filesystem::absolute(a, ec_a), ec_a);
    const auto abs_b = std::filesystem::weakly_canonical(std::filesystem::absolute(b, ec_b), ec_b);
    if (ec_a || ec_b) {
        return a.lexically_normal() == b.lexically_normal();
    }
    return abs_a == abs_b;
}

static void RunSaveStateRewind(Core::System& system) {
    static int step = 0;
    const auto& plan = GetSaveStateRewindPlan();
    const u64 retry_every = GetSaveStateRetryEvery();
    if (!plan || step >= 2) {
        return;
    }
    static u64 save_at = plan ? plan->save_at : 0;
    static u64 load_at = plan ? plan->load_at : 0;
    static int retries = 0;
    const u64 present = Core::g_nx2_present_count.load();
    if (present < (step == 0 ? save_at : load_at)) {
        return;
    }
    const bool was_running = !system.IsPaused();
    system.Pause();
    const auto result = step == 0 ? system.WriteSaveState(plan->file) : system.ReadSaveState(plan->file);
    LOG_INFO(Frontend, "Save state rewind: {} at present {}: {}", step == 0 ? "save" : "load", present,
             Core::SaveState::ResultToString(result));
    if (step == 1 && result == Core::SaveState::Result::ApplyFailed) {
        step = 2;
        savestate_apply_failed = true;
        LOG_CRITICAL(Frontend, "Save state rewind: apply failed; stopping emulation");
        return;
    }
    if (step == 0) {
        if (result == Core::SaveState::Result::Success) {
            step = 1;
        } else if (result == Core::SaveState::Result::Unsupported && retry_every != 0 &&
                   retries < 30) {
            ++retries;
            const u64 after = Core::g_nx2_present_count.load();
            const u64 max_u64 = (std::numeric_limits<u64>::max)();
            save_at = after > max_u64 - retry_every ? max_u64 : after + retry_every;
            const u64 delay = save_at - plan->save_at;
            load_at = plan->load_at > max_u64 - delay ? max_u64 : plan->load_at + delay;
            LOG_INFO(Frontend, "Save state rewind: trying the save again at present {}", save_at);
        } else {
            step = 2;
        }
    } else {
        step = 2;
    }
    if (was_running) {
        system.Run();
    }
}

static void RunThreadDump(Core::System& system) {
    static const auto start = std::chrono::steady_clock::now();
    static std::vector<double> times = [] {
        std::vector<double> out;
        if (const char* value = std::getenv("EDEN_NX2_SS_THREAD_DUMP")) {
            std::string text{value};
            size_t pos = 0;
            while (pos < text.size()) {
                const char* begin = text.c_str() + pos;
                char* parsed_end = nullptr;
                const double parsed = std::strtod(begin, &parsed_end);
                const size_t comma = text.find(',', pos);
                const char* field_end =
                    comma == std::string::npos ? text.c_str() + text.size() : text.c_str() + comma;
                if (parsed_end == begin || parsed_end != field_end || !std::isfinite(parsed)) {
                    LOG_ERROR(Frontend, "Ignoring invalid EDEN_NX2_SS_THREAD_DUMP: {}", text);
                    out.clear();
                    break;
                }
                out.push_back(parsed);
                if (comma == std::string::npos) {
                    break;
                }
                pos = comma + 1;
                if (pos == text.size()) {
                    LOG_ERROR(Frontend, "Ignoring invalid EDEN_NX2_SS_THREAD_DUMP: {}", text);
                    out.clear();
                    break;
                }
            }
        }
        std::sort(out.begin(), out.end(), std::greater<>{});
        return out;
    }();
    if (times.empty() || system.ApplicationProcess() == nullptr) {
        return;
    }
    const double now =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    if (now < times.back()) {
        return;
    }
    times.pop_back();
    const bool was_running = !system.IsPaused();
    system.Pause();
    LOG_INFO(Frontend, "Thread dump at {:.1f} s, present {}", now, Core::g_nx2_present_count.load());
    Core::SaveState::KernelState::LogGuestThreads(system);
    if (was_running) {
        system.Run();
    }
}

static void RunSaveStateTest(Core::System& system) {
    if (savestate_apply_failed || restart_requested) {
        return;
    }
    RunSaveStateRewind(system);
    if (savestate_apply_failed || restart_requested) {
        return;
    }
    RunThreadDump(system);
    if (savestate_apply_failed || restart_requested) {
        return;
    }
    static bool done = false;
    static const auto request = []() -> std::optional<std::pair<u64, std::string>> {
        const char* value = std::getenv("EDEN_NX2_SAVESTATE_TEST");
        if (value == nullptr || value[0] == '\0') {
            return std::nullopt;
        }
        const std::string_view text{value};
        const size_t colon = text.find(':');
        u64 present = 0;
        if (colon == std::string_view::npos ||
            !ParseSaveStatePresent(text.substr(0, colon), present) || colon + 1 >= text.size()) {
            LOG_ERROR(Frontend, "Ignoring invalid EDEN_NX2_SAVESTATE_TEST: {}", text);
            return std::nullopt;
        }
        std::string file{text.substr(colon + 1)};
        if (const auto& rewind = GetSaveStateRewindPlan(); rewind) {
            if (SameSaveStateFile(rewind->file, file)) {
                LOG_ERROR(Frontend,
                          "Ignoring EDEN_NX2_SAVESTATE_TEST: it shares its file with "
                          "EDEN_NX2_SAVESTATE_REWIND: {}",
                          file);
                return std::nullopt;
            }
        }
        return std::pair{present, std::move(file)};
    }();
    if (done || !request || Core::g_nx2_present_count.load() < request->first) {
        return;
    }
    done = true;
    const bool was_running = !system.IsPaused();
    system.Pause();
    const auto start = std::chrono::steady_clock::now();
    const auto saved = system.WriteSaveState(request->second);
    const auto mid = std::chrono::steady_clock::now();
    const bool load_ran = saved == Core::SaveState::Result::Success;
    const auto loaded = load_ran ? system.ReadSaveState(request->second) : saved;
    const auto end = std::chrono::steady_clock::now();
    std::error_code error;
    const bool written = load_ran || saved == Core::SaveState::Result::SyncFailed;
    const auto size = written ? std::filesystem::file_size(request->second, error) : 0;
    LOG_INFO(Frontend, "Save state test at present {}: save {} ({} ms, {} bytes), load {} ({} ms)",
             Core::g_nx2_present_count.load(), Core::SaveState::ResultToString(saved),
             std::chrono::duration_cast<std::chrono::milliseconds>(mid - start).count(),
             error ? 0 : size,
             load_ran ? Core::SaveState::ResultToString(loaded) : std::string_view{"skipped"},
             std::chrono::duration_cast<std::chrono::milliseconds>(end - mid).count());
    if (loaded == Core::SaveState::Result::ApplyFailed) {
        savestate_apply_failed = true;
        LOG_CRITICAL(Frontend, "Save state test: apply failed; stopping emulation");
        return;
    }
    if (was_running) {
        system.Run();
    }
}

extern "C" SDL_AppResult SDL_AppIterate(void *appstate) {
    SdlState *state = (SdlState *)appstate;
    if (savestate_apply_failed) {
        return SDL_APP_FAILURE;
    }
    RunKeyScript(state->input_subsystem, state->system);
    if (savestate_apply_failed) {
        return SDL_APP_FAILURE;
    }
    if (!restart_requested) {
        RunSaveStateTest(state->system);
    }
    if (savestate_apply_failed) {
        return SDL_APP_FAILURE;
    }
#ifdef YUZU_ENABLE_MCP
    if (state->mcp_host) {
        state->mcp_host->DrainMainThread();
        if (state->mcp_host->QuitRequested()) {
            return savestate_apply_failed ? SDL_APP_FAILURE : SDL_APP_SUCCESS;
        }
    }
#endif
    if (state->emu_window) {
        state->emu_window->ApplyPendingTitle();
    }
    if (savestate_apply_failed) {
        return SDL_APP_FAILURE;
    }
    if (restart_requested) {
        return SDL_APP_SUCCESS;
    }
    return state->emu_window && state->emu_window->IsOpen() ? SDL_APP_CONTINUE : SDL_APP_SUCCESS;
}
extern "C" SDL_AppResult SDL_AppEvent(void *appstate, SDL_Event *event) {
    SdlState *state = (SdlState *)appstate;
    if (state->emu_window)
        state->emu_window->OnEvent(*event);
    return SDL_APP_CONTINUE;
}
extern "C" void SDL_AppQuit(void *appstate, SDL_AppResult result) {
    SdlState *state = (SdlState *)appstate;
    if (!state) {
        return;
    }
#ifdef YUZU_ENABLE_MCP
    state->mcp_server.reset();
    state->mcp_host.reset();
#endif
    state->system.DetachDebugger();
    if (state->system.IsPoweredOn()) {
        void(state->system.Pause());
        state->system.ShutdownMainProcess();
    }
    const bool network_initialized = state->network_initialized;
    delete state;
    if (network_initialized) {
        Network::Shutdown();
    }
    if (restart_requested && result == SDL_APP_SUCCESS && !savestate_apply_failed) {
        SDL_Quit();
        std::exit(kRestartExitCode);
    }
}

#define VMA_IMPLEMENTATION
#include "video_core/vulkan_common/vma.h"
