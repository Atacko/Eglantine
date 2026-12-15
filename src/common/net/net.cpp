// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <cstdlib>
#include <iterator>
#include <fmt/format.h>

#include "common/logging.h"
#include "common/net/net.h"
#include "common/scm_rev.h"

namespace Common::Net {

LinuxPackage CurrentLinuxPackage() {
#ifdef __linux__
    const char* appimage = std::getenv("APPIMAGE");
    return appimage && *appimage ? LinuxPackage::AppImage : LinuxPackage::Archive;
#else
    return LinuxPackage::Any;
#endif
}

std::vector<Asset> Release::GetPlatformAssets() const {
    return GetPlatformAssets(Common::g_build_release_platform, CurrentLinuxPackage());
}

namespace {
// Whether `url` is this release's asset for one platform variant. Current releases put the tag in
// the name (eglantine_v1.0.1_windows-x86_64.zip); older ones had none
// (eglantine-windows-x86_64.zip). Both match, so an installed build can see newer releases.
bool IsPlatformAsset(std::string_view url, std::string_view base_download_url,
                     std::string_view platform, std::string_view variant,
                     std::string_view extension) {
    const auto slash = url.rfind('/');
    if (slash == std::string_view::npos || !url.substr(0, slash).ends_with(base_download_url)) {
        return false;
    }
    const auto filename = url.substr(slash + 1);
    if (filename == fmt::format("eglantine-{}{}{}", platform, variant, extension)) {
        return true;
    }
    return filename.starts_with("eglantine_") &&
           filename.ends_with(fmt::format("_{}{}{}", platform, variant, extension));
}
} // namespace

std::vector<Asset> Release::GetPlatformAssets(std::string_view platform,
                                              LinuxPackage package) const {
    const bool pgo = platform.ends_with("-pgo");
    if (pgo) {
        platform.remove_suffix(4);
    }

    std::vector<std::string_view> extensions;
    if (platform == "linux-x86_64" || platform == "linux-aarch64") {
        if (package != LinuxPackage::Archive) {
            extensions.push_back(".AppImage");
        }
        if (package != LinuxPackage::AppImage) {
            extensions.push_back(".tar.gz");
        }
    } else if (platform == "windows-x86_64") {
        extensions = {".zip"};
    } else if (platform == "macos-arm64") {
        extensions = {".dmg", ".zip"};
    } else {
        return {};
    }

    for (const std::string_view variant : pgo ? std::vector<std::string_view>{"-pgo", ""}
                                              : std::vector<std::string_view>{""}) {
        for (const auto extension : extensions) {
            const auto it = std::ranges::find_if(
                assets, [&](const std::string& url) {
                    return IsPlatformAsset(url, base_download_url, platform, variant, extension);
                });
            if (it == assets.end()) {
                continue;
            }

            // Split the download URL into the host and path an httplib client expects.
            const auto filename = it->substr(it->rfind('/') + 1);
            const auto scheme_end = it->find("://");
            const auto path_start =
                it->find('/', scheme_end == std::string::npos ? 0 : scheme_end + 3);
            Asset asset{.name = variant.empty() ? "Standard" : "PGO",
                        .url = it->substr(0, path_start),
                        .path = it->substr(path_start),
                        .filename = filename};
            if (const auto info = asset_info.find(*it); info != asset_info.end()) {
                asset.sha256 = info->second.sha256;
                asset.size = info->second.size;
            }
            return {std::move(asset)};
        }
    }
    return {};
}

std::optional<std::string> MakeRequest(const std::string& url, const std::string& path) {
    return Fetch(url, path).body;
}

static bool IsUnreserved(unsigned char ch) {
    return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') ||
           ch == '-' || ch == '_' || ch == '.' || ch == '~';
}

// Percent-encode a branch name for a URL path, keeping the slashes between its segments.
static std::string EncodeBranch(const std::string& branch) {
    std::string encoded;
    for (const auto ch : branch) {
        const auto uch = static_cast<unsigned char>(ch);
        if (IsUnreserved(uch) || ch == '/') {
            encoded.push_back(ch);
        } else {
            encoded += fmt::format("%{:02X}", uch);
        }
    }
    return encoded;
}

RemoteHeadResult GetBranchHead(const std::string& branch) {
    const auto url = fmt::format("https://{}", Common::g_build_auto_update_api);
    const auto path = fmt::format("/repos/{}/branches/{}", Common::g_build_auto_update_repo,
                                  EncodeBranch(branch));
    const auto response = Fetch(url, path);

    if (!response.body) {
        return {.status = response.status};
    }

    return {.head = RemoteHead::FromBranchJson(std::string_view{*response.body}),
            .status = response.status};
}

RemoteHeadResult GetPullRequestHead(u64 number) {
    const auto url = fmt::format("https://{}", Common::g_build_auto_update_api);
    const auto path =
        fmt::format("/repos/{}/pulls/{}", Common::g_build_auto_update_repo, number);
    const auto response = Fetch(url, path);

    if (!response.body) {
        return {.status = response.status};
    }

    return {.head = RemoteHead::FromPullJson(std::string_view{*response.body}),
            .status = response.status};
}

BranchList GetBranches() {
    constexpr std::size_t RecentBranchCount = 15;
    const auto url = fmt::format("https://{}", Common::g_build_auto_update_api);
    const auto activity = Fetch(
        url, fmt::format("/repos/{}/activity?per_page=100", Common::g_build_auto_update_repo));
    if (activity.body) {
        auto names = RecentBranchesFromActivityJson(*activity.body, RecentBranchCount);
        if (!names.empty()) {
            return {.names = std::move(names), .ok = true, .status = activity.status};
        }
    }

    const auto path =
        fmt::format("/repos/{}/branches?per_page=100", Common::g_build_auto_update_repo);
    const auto response = Fetch(url, path);

    if (!response.body) {
        LOG_WARNING(Common, "Failed to get branches");
        return {.status = response.status};
    }

    return {.names = BranchNamesFromJson(std::string_view{*response.body}),
            .ok = true,
            .status = response.status};
}

BranchList GetAllBranches(std::size_t max_pages) {
    const auto url = fmt::format("https://{}", Common::g_build_auto_update_api);
    BranchList list;
    for (std::size_t page = 1; page <= max_pages; ++page) {
        const auto response = Fetch(url, fmt::format("/repos/{}/branches?per_page=100&page={}",
                                                     Common::g_build_auto_update_repo, page));
        list.status = response.status;
        if (!response.body) {
            // A later page failing still leaves the names read so far.
            list.ok = page > 1;
            return list;
        }
        auto names = BranchNamesFromJson(std::string_view{*response.body});
        const bool last = names.size() < 100;
        list.names.insert(list.names.end(), std::make_move_iterator(names.begin()),
                          std::make_move_iterator(names.end()));
        if (last)
            break;
    }
    list.ok = true;
    return list;
}

CommitList GetBranchCommits(const std::string& branch, std::size_t limit) {
    const auto url = fmt::format("https://{}", Common::g_build_auto_update_api);
    const auto path = fmt::format("/repos/{}/commits?sha={}&per_page={}",
                                  Common::g_build_auto_update_repo, EncodeBranch(branch),
                                  std::clamp<std::size_t>(limit, 1, 100));
    const auto response = Fetch(url, path);
    if (!response.body)
        return {.status = response.status};

    return {.commits = CommitsFromJson(std::string_view{*response.body}),
            .ok = true,
            .status = response.status};
}

CommitList GetPullRequestCommits(u64 number) {
    const auto url = fmt::format("https://{}", Common::g_build_auto_update_api);
    const auto path = fmt::format("/repos/{}/pulls/{}/commits?per_page=100",
                                  Common::g_build_auto_update_repo, number);
    const auto response = Fetch(url, path);
    if (!response.body)
        return {.status = response.status};

    // Listed oldest first.
    auto commits = CommitsFromJson(std::string_view{*response.body});
    std::ranges::reverse(commits);
    return {.commits = std::move(commits), .ok = true, .status = response.status};
}

} // namespace Common::Net
