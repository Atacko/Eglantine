// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <cctype>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <utility>
#include <boost/algorithm/string/replace.hpp>
#include <fmt/format.h>
#include <nlohmann/json.hpp>

#include "common/logging.h"
#include "common/net/net.h"
#include "common/scm_rev.h"

namespace Common::Net {

static bool IsCommitSha(std::string_view text) {
    return text.size() == 40 && std::ranges::all_of(text, [](char ch) {
               return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
           });
}

static inline u64 ParseIsoTimestamp(const std::string& iso) {
    if (iso.empty())
        return 0;

    std::string buf = iso;
    if (buf.back() == 'Z')
        buf.pop_back();

    std::tm tm{};
    std::istringstream ss(buf);
    ss >> std::get_time(&tm, "%Y-%m-%dT%H:%M:%S");
    if (ss.fail())
        return 0;

#ifdef _WIN32
    return static_cast<u64>(_mkgmtime(&tm));
#else
    return static_cast<u64>(timegm(&tm));
#endif
}

static std::string LowercaseSha(std::string text) {
    if (text.size() != 40 ||
        !std::ranges::all_of(text, [](unsigned char ch) { return std::isxdigit(ch); })) {
        return {};
    }
    std::ranges::transform(text, text.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return text;
}

static nlohmann::json ParseJson(std::string_view text) {
    auto json = nlohmann::json::parse(text, nullptr, false);
    if (json.is_discarded()) {
        LOG_WARNING(Common, "Invalid JSON in update metadata");
    }
    return json;
}

struct ParsedRelease {
    std::optional<Release> release;
    bool malformed{};
};

static ParsedRelease ParseRelease(const nlohmann::json& json, const std::string& host,
                                  const std::string& repo) {
    Release rel;
    if (!json.is_object())
        return {};

    if (const auto draft = json.find("draft"); draft != json.end()) {
        if (!draft->is_boolean()) {
            return {.malformed = true};
        }
        if (draft->get<bool>()) {
            return {};
        }
    }

    if (json.contains("tag_name") && !json["tag_name"].is_string()) {
        return {.malformed = true};
    }

    rel.tag = json.value("tag_name", std::string{});
    if (rel.tag.empty())
        return {};

    for (const char* key : {"published_at", "target_commitish", "html_url"}) {
        if (json.contains(key) && !json[key].is_string()) {
            return {.malformed = true};
        }
    }
    if ((json.contains("id") && !json["id"].is_number_integer()) ||
        (json.contains("prerelease") && !json["prerelease"].is_boolean())) {
        return {.malformed = true};
    }

    rel.title = json.contains("name") && json["name"].is_string()
                    ? json["name"].get<std::string>()
                    : rel.tag;
    rel.id = json.value("id", std::hash<std::string>{}(rel.title));

    rel.published = ParseIsoTimestamp(json.value("published_at", std::string{}));
    rel.prerelease = json.value("prerelease", false);

    const auto target = json.value("target_commitish", std::string{});
    if (IsCommitSha(target)) {
        rel.commit = target;
    }

    auto body = json.contains("body") && json["body"].is_string()
                    ? json["body"].get<std::string>()
                    : rel.title;
    boost::replace_all(body, "\\r", "");
    boost::replace_all(body, "\\n", "\n");
    rel.body = body;

    rel.host = host;
    rel.target_commit = LowercaseSha(target);

    const auto release_base =
        fmt::format("{}/{}/releases", Common::g_build_auto_update_website, repo);
    const auto fallback_html = fmt::format("{}/tag/{}", release_base, rel.tag);
    rel.html_url = json.value("html_url", fallback_html);

    rel.base_download_url = fmt::format("/{}/releases/download/{}", repo, rel.tag);

    const auto assets = json.value("assets", nlohmann::json::array());
    if (!assets.is_array()) {
        return {.malformed = true};
    }
    for (const auto& asset : assets) {
        if (!asset.is_object() || (asset.contains("browser_download_url") &&
                                   !asset["browser_download_url"].is_string())) {
            return {.malformed = true};
        }
        const auto url = asset.value("browser_download_url", std::string{});
        rel.assets.emplace_back(url);

        AssetInfo info;
        if (asset.contains("size") && asset["size"].is_number_unsigned()) {
            info.size = asset["size"].get<u64>();
        }
        constexpr std::string_view digest_prefix = "sha256:";
        if (asset.contains("digest") && asset["digest"].is_string()) {
            const auto digest = asset["digest"].get<std::string>();
            const std::string_view hex = digest.starts_with(digest_prefix)
                                             ? std::string_view{digest}.substr(digest_prefix.size())
                                             : std::string_view{};
            if (hex.size() == 64 &&
                std::ranges::all_of(hex, [](unsigned char ch) { return std::isxdigit(ch); })) {
                info.sha256 = std::string{hex};
                std::ranges::transform(info.sha256, info.sha256.begin(), [](unsigned char ch) {
                    return static_cast<char>(std::tolower(ch));
                });
            }
        }
        rel.asset_info.emplace(url, std::move(info));
    }

    return {.release = std::move(rel)};
}

std::optional<Release> Release::FromJson(const nlohmann::json& json, const std::string& host,
                                         const std::string& repo) {
    return ParseRelease(json, host, repo).release;
}

std::optional<Release> Release::FromJson(const std::string_view& json, const std::string& host,
                                         const std::string& repo) {
    return FromJson(ParseJson(json), host, repo);
}

static std::optional<std::vector<Release>> ParseReleaseList(const nlohmann::json& json,
                                                             const std::string& host,
                                                             const std::string& repo) {
    if (!json.is_array()) {
        return std::nullopt;
    }

    std::vector<Release> releases;
    for (const auto& obj : json) {
        auto [release, malformed] = ParseRelease(obj, host, repo);
        if (malformed) {
            LOG_WARNING(Common, "Invalid release in update metadata");
            return std::nullopt;
        }
        if (release) {
            releases.emplace_back(std::move(*release));
        }
    }
    return releases;
}

std::vector<Release> Release::ListFromJson(const nlohmann::json& json, const std::string& host,
                                           const std::string& repo) {
    return ParseReleaseList(json, host, repo).value_or(std::vector<Release>{});
}

std::vector<Release> Release::ListFromJson(const std::string_view& json, const std::string& host,
                                           const std::string& repo) {
    return ListFromJson(ParseJson(json), host, repo);
}

std::optional<Release> FindReleaseForCommit(const std::vector<Release>& releases,
                                            std::string_view commit, std::string_view platform,
                                            LinuxPackage package) {
    if (commit.size() != 40) {
        return std::nullopt;
    }
    const auto wanted = LowercaseSha(std::string{commit});
    if (wanted.empty()) {
        return std::nullopt;
    }
    std::optional<Release> best;
    for (const auto& release : releases) {
        if (release.target_commit != wanted || release.GetPlatformAssets(platform, package).empty()) {
            continue;
        }
        if (!best || release.published > best->published) {
            best = release;
        }
    }
    return best;
}


namespace {

struct ReleasesJson {
    nlohmann::json releases = nlohmann::json::array();
    bool ok{};
    int status{};
};

ReleasesJson FetchReleasesJson() {
    constexpr int per_page = 100;
    constexpr int max_pages = 10;
    const auto url = fmt::format("https://{}", Common::g_build_auto_update_api);

    ReleasesJson result;
    for (int page = 1; page <= max_pages; ++page) {
        const auto response =
            Fetch(url, fmt::format("/repos/{}/releases?per_page={}&page={}",
                                   Common::g_build_auto_update_repo, per_page, page));
        result.status = response.status;
        if (!response.body) {
            LOG_WARNING(Common, "Failed to get page {} of the releases", page);
            return {.status = response.status};
        }
        auto json = nlohmann::json::parse(*response.body, nullptr, false);
        if (!json.is_array()) {
            LOG_WARNING(Common, "Releases response is not a JSON array");
            return {.status = response.status};
        }
        const auto count = json.size();
        for (auto& release : json) {
            result.releases.push_back(std::move(release));
        }
        if (count < static_cast<std::size_t>(per_page)) {
            result.ok = true;
            return result;
        }
    }
    LOG_WARNING(Common, "More than {} pages of releases, reading only those", max_pages);
    result.ok = true;
    return result;
}

}

TagList GetTags(std::string_view prefix) {
    const auto url = fmt::format("https://{}", Common::g_build_auto_update_api);
    const auto response = Fetch(url, fmt::format("/repos/{}/git/matching-refs/tags/{}",
                                                 Common::g_build_auto_update_repo, prefix));
    if (!response.body) {
        return {.status = response.status};
    }
    const auto json = nlohmann::json::parse(*response.body, nullptr, false);
    if (!json.is_array()) {
        LOG_WARNING(Common, "Tags response is not a JSON array");
        return {.status = response.status};
    }

    constexpr std::string_view ref_prefix = "refs/tags/";
    TagList result{.ok = true, .status = response.status};
    for (const auto& ref : json) {
        if (!ref.is_object() || !ref.contains("ref") || !ref["ref"].is_string()) {
            continue;
        }
        const auto name = ref["ref"].get<std::string>();
        if (!name.starts_with(ref_prefix)) {
            continue;
        }
        Tag tag{.name = name.substr(ref_prefix.size())};
        const auto object = ref.find("object");
        if (object != ref.end() && object->is_object() && object->contains("type") &&
            (*object)["type"] == "commit" && object->contains("sha") &&
            (*object)["sha"].is_string()) {
            const auto sha = (*object)["sha"].get<std::string>();
            if (IsCommitSha(sha)) {
                tag.commit = sha;
            }
        }
        result.tags.push_back(std::move(tag));
    }
    return result;
}

ReleaseResult GetRelease(std::string_view tag) {
    const auto url = fmt::format("https://{}", Common::g_build_auto_update_api);
    const auto response = Fetch(
        url, fmt::format("/repos/{}/releases/tags/{}", Common::g_build_auto_update_repo, tag));
    if (!response.body) {
        return {.status = response.status};
    }
    const auto json = nlohmann::json::parse(*response.body, nullptr, false);
    if (!json.is_object()) {
        LOG_WARNING(Common, "Release response is not a JSON object");
        return {.status = response.status};
    }
    auto [release, malformed] = ParseRelease(json, url, Common::g_build_auto_update_repo);
    if (malformed) {
        LOG_WARNING(Common, "Invalid release metadata for {}", tag);
        return {.status = response.status};
    }
    return {.release = std::move(release), .ok = true, .status = response.status};
}

ReleaseList GetReleases() {
    const auto json = FetchReleasesJson();
    if (!json.ok) {
        return {.status = json.status};
    }
    const auto url = fmt::format("https://{}", Common::g_build_auto_update_api);
    auto releases = ParseReleaseList(json.releases, url, Common::g_build_auto_update_repo);
    if (!releases) {
        return {.status = json.status};
    }
    return {.releases = std::move(*releases), .ok = true, .status = json.status};
}

std::optional<std::string> GetReleasesBody() {
    const auto json = FetchReleasesJson();
    if (!json.ok) {
        return std::nullopt;
    }
    return json.releases.dump();
}

static std::string StringAt(const nlohmann::json& json, const char* key) {
    return json.contains(key) && json[key].is_string() ? json[key].get<std::string>()
                                                       : std::string{};
}

static std::optional<std::string> CommitSha(const nlohmann::json& commit) {
    if (!commit.contains("sha") || !commit["sha"].is_string())
        return std::nullopt;

    auto sha = commit["sha"].get<std::string>();
    if (sha.size() != 40 ||
        !std::ranges::all_of(sha, [](unsigned char ch) { return std::isxdigit(ch); })) {
        return std::nullopt;
    }
    std::ranges::transform(sha, sha.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return sha;
}

std::optional<RemoteHead> RemoteHead::FromBranchJson(const std::string_view& json) {
    const auto parsed = ParseJson(json);
    if (!parsed.contains("commit"))
        return std::nullopt;

    const auto sha = CommitSha(parsed["commit"]);
    if (!sha)
        return std::nullopt;

    return RemoteHead{.sha = *sha};
}

std::optional<RemoteHead> RemoteHead::FromPullJson(const std::string_view& json) {
    const auto parsed = ParseJson(json);
    if (!parsed.contains("head"))
        return std::nullopt;

    const auto sha = CommitSha(parsed["head"]);
    if (!sha)
        return std::nullopt;

    RemoteHead head{.sha = *sha};
    head.title = StringAt(parsed, "title");
    head.author = parsed.contains("user") ? StringAt(parsed["user"], "login") : std::string{};
    head.open = StringAt(parsed, "state") == "open";
    head.merged = parsed.contains("merged") && parsed["merged"].is_boolean() &&
                  parsed["merged"].get<bool>();
    return head;
}

std::vector<std::string> BranchNamesFromJson(const std::string_view& json) {
    std::vector<std::string> names;
    const auto parsed = ParseJson(json);
    if (!parsed.is_array())
        return {};

    for (const auto& branch : parsed) {
        if (branch.contains("name") && branch["name"].is_string()) {
            names.push_back(branch["name"].get<std::string>());
        }
    }

    return names;
}

std::vector<std::string> RecentBranchesFromActivityJson(const std::string_view& json,
                                                        std::size_t limit) {
    constexpr std::string_view prefix = "refs/heads/";
    std::vector<std::string> names;
    std::vector<std::string> seen;
    const auto parsed = ParseJson(json);
    if (!parsed.is_array())
        return {};

    for (const auto& activity : parsed) {
        if (names.size() >= limit)
            break;
        if (!activity.contains("ref") || !activity["ref"].is_string())
            continue;
        const auto ref = activity["ref"].get<std::string>();
        if (!ref.starts_with(prefix))
            continue;
        auto name = ref.substr(prefix.size());
        if (std::find(seen.begin(), seen.end(), name) != seen.end())
            continue;
        seen.push_back(name);
        const bool deleted = activity.contains("activity_type") &&
                             activity["activity_type"] == "branch_deletion";
        if (!deleted)
            names.push_back(std::move(name));
    }

    return names;
}

std::vector<Commit> CommitsFromJson(const std::string_view& json) {
    std::vector<Commit> commits;
    const auto parsed = ParseJson(json);
    if (!parsed.is_array())
        return {};

    for (const auto& entry : parsed) {
        if (!entry.is_object())
            continue;
        const auto sha = CommitSha(entry);
        if (!sha || !entry.contains("commit") || !entry["commit"].is_object())
            continue;
        const auto& commit = entry["commit"];
        Commit result{.sha = *sha, .message = StringAt(commit, "message")};
        if (commit.contains("author") && commit["author"].is_object())
            result.author = StringAt(commit["author"], "name");
        if (commit.contains("committer") && commit["committer"].is_object())
            result.time = ParseIsoTimestamp(StringAt(commit["committer"], "date"));
        commits.push_back(std::move(result));
    }

    return commits;
}

}
