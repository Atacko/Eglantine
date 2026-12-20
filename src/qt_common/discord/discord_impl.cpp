// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: 2018 Citra Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <cctype>
#include <chrono>
#include <optional>
#include <string>

#include <boost/algorithm/string/replace.hpp>

#include <fmt/format.h>

#include "common/common_types.h"
#include "common/httplib.h"
#include "common/scm_rev.h"
#include "common/string_util.h"
#include "core/core.h"
#include "core/file_sys/control_metadata.h"
#include "core/file_sys/patch_manager.h"
#include "core/loader/loader.h"

#include "discord_impl.h"

#include "common/net/ca_store.h"

namespace DiscordRPC {

namespace {

constexpr char APPLICATION_ID[] = "1566479696022081606";

constexpr char COVERS_HOST[] = "raw.githubusercontent.com";
constexpr char COVERS_PATH[] = "/mushymeow/eglantine-covers/main/";

constexpr char BOXART_HOST[] = "raw.githubusercontent.com";
constexpr char BOXART_PATH[] = "/eden-emulator/boxart/refs/heads/master/img/";

constexpr char DEFAULT_DISCORD_TEXT[] = "Eglantine is an emulator for the Nintendo Switch";
constexpr char DEFAULT_DISCORD_IMAGE[] =
    "https://raw.githubusercontent.com/Djihads80/Eglantine/refs/heads/nx2/dist/Eglantine.png";

constexpr char DOWNLOAD_BUTTON_TEXT[] = "Download Eglantine";
constexpr char DOWNLOAD_BUTTON_URL[] = "https://eglantine-emu.org";

std::optional<std::string> FetchFromCovers(const std::string& file_name, bool want_body) {
    httplib::SSLClient client(COVERS_HOST);
    client.set_connection_timeout(3);
    client.set_read_timeout(3);
    client.set_follow_location(true);

    Common::Net::ConfigureCaStore(client);

    const std::string path = std::string{COVERS_PATH} + file_name;
    const auto res = want_body ? client.Get(path) : client.Head(path);
    if (!res || res->status != 200) {
        return std::nullopt;
    }
    return res->body;
}

bool RemoteImageExists(const std::string& host, const std::string& path) {
    httplib::SSLClient client(host);
    client.set_connection_timeout(3);
    client.set_read_timeout(3);
    client.set_follow_location(true);

    Common::Net::ConfigureCaStore(client);

    const auto res = client.Head(path);
    return res && res->status == 200;
}

std::string EmulatorVersionText() {
    return Common::g_build_version[0] == '\0'
               ? std::string{"Eglantine"}
               : fmt::format("Eglantine {}", Common::g_build_version);
}

}

DiscordImpl::DiscordImpl(Core::System& system_) : system{system_}, ipc{APPLICATION_ID} {}

DiscordImpl::~DiscordImpl() = default;

void DiscordImpl::Pause() {
    ipc.ClearActivity();
}

std::string DiscordImpl::GetGameString(const std::string& title) {
    std::string icon_name = Common::ToLower(title);

    std::replace(icon_name.begin(), icon_name.end(), ' ', '-');
    boost::replace_all(icon_name, "é", "e");

    std::erase_if(icon_name, [](char c) { return !std::isalnum(c) && c != '-'; });

    icon_name.erase(icon_name.begin(), std::find_if(icon_name.begin(), icon_name.end(),
                                                    [](int ch) { return ch != '-'; }));
    icon_name.erase(
        std::find_if(icon_name.rbegin(), icon_name.rend(), [](int ch) { return ch != '-'; }).base(),
        icon_name.end());

    icon_name.erase(std::unique(icon_name.begin(), icon_name.end(),
                                [](char a, char b) { return a == '-' && b == '-'; }),
                    icon_name.end());

    return icon_name;
}

void DiscordImpl::UpdateGameStatus(std::string_view game_url, bool has_boxart) {
    const std::string url = std::string{has_boxart ? game_url : DEFAULT_DISCORD_IMAGE};
    const std::string emulator = EmulatorVersionText();
    const s64 start_time = std::chrono::duration_cast<std::chrono::seconds>(
                               std::chrono::system_clock::now().time_since_epoch())
                               .count();
    Ipc::Activity activity;
    activity.state = game_title;
    activity.details = game_version.empty()
                           ? fmt::format("Currently in game | {}", emulator)
                           : fmt::format("Version {} | {}", game_version, emulator);
    activity.large_image = url;
    activity.large_text = game_title;
    activity.small_image = DEFAULT_DISCORD_IMAGE;
    activity.small_text = emulator;
    activity.start_timestamp = start_time;
    activity.status_display_type = Ipc::StatusDisplayType::State;
    activity.buttons.push_back({DOWNLOAD_BUTTON_TEXT, DOWNLOAD_BUTTON_URL});
    ipc.SetActivity(activity);
}

void DiscordImpl::Update() {
    if (system.IsPoweredOn()) {
        game_title.clear();
        system.GetAppLoader().ReadTitle(game_title);

        const FileSys::PatchManager pm(system.GetApplicationProcessProgramID(),
                                       system.GetFileSystemController(),
                                       system.GetContentProvider());
        const auto metadata = pm.GetControlMetadata();
        game_version = metadata.first != nullptr ? metadata.first->GetVersionString() : "";
        if (game_version.empty()) {
            system.GetAppLoader().ReadDisplayVersion(game_version);
        }

        const auto title_id = fmt::format("{:016X}", system.GetApplicationProcessProgramID());
        if (const auto name = FetchFromCovers(title_id + ".txt", true)) {
            if (auto stripped = Common::StripSpaces(*name); !stripped.empty()) {
                game_title = std::move(stripped);
            }
        }
        if (FetchFromCovers(title_id + ".png", false)) {
            UpdateGameStatus(fmt::format("https://{}{}{}.png", COVERS_HOST, COVERS_PATH, title_id),
                             true);
            return;
        }

        const std::string icon_name = GetGameString(game_title);
        const std::string boxart_path = fmt::format("{}{}.png", BOXART_PATH, icon_name);
        UpdateGameStatus(fmt::format("https://{}{}", BOXART_HOST, boxart_path),
                         RemoteImageExists(BOXART_HOST, boxart_path));
        return;
    }

    const std::string emulator = EmulatorVersionText();
    const s64 start_time = std::chrono::duration_cast<std::chrono::seconds>(
                               std::chrono::system_clock::now().time_since_epoch())
                               .count();
    Ipc::Activity activity;
    activity.details = fmt::format("Currently not in game | {}", emulator);
    activity.large_image = DEFAULT_DISCORD_IMAGE;
    activity.large_text = DEFAULT_DISCORD_TEXT;
    activity.small_image = DEFAULT_DISCORD_IMAGE;
    activity.small_text = emulator;
    activity.start_timestamp = start_time;
    activity.status_display_type = Ipc::StatusDisplayType::Name;
    activity.buttons.push_back({DOWNLOAD_BUTTON_TEXT, DOWNLOAD_BUTTON_URL});
    ipc.SetActivity(activity);
}
}
