// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
#include <nlohmann/json_fwd.hpp>
#include "common/common_types.h"

namespace Common::Net {

struct Asset {
    std::string name;
    std::string url;
    std::string path;
    std::string filename;
    std::string sha256;
    u64 size{};
};

struct AssetInfo {
    std::string sha256;
    u64 size{};
};

enum class LinuxPackage { Any, AppImage, Archive };

LinuxPackage CurrentLinuxPackage();

struct Release {
    std::string title;
    std::string body;
    std::string tag;
    std::string base_download_url;
    std::string html_url;
    std::string host;
    std::string target_commit;

    std::vector<std::string> assets;
    std::unordered_map<std::string, AssetInfo> asset_info;

    std::string commit;

    u64 id;
    u64 published;
    bool prerelease;

    std::vector<Asset> GetPlatformAssets() const;
    std::vector<Asset> GetPlatformAssets(std::string_view platform,
                                         LinuxPackage package = LinuxPackage::Any) const;

    static std::optional<Release> FromJson(const nlohmann::json& json, const std::string &host, const std::string& repo);
    static std::optional<Release> FromJson(const std::string_view& json, const std::string &host, const std::string& repo);
    static std::vector<Release> ListFromJson(const nlohmann::json &json, const std::string &host, const std::string &repo);
    static std::vector<Release> ListFromJson(const std::string_view &json, const std::string &host, const std::string &repo);
};

std::optional<Release> FindReleaseForCommit(const std::vector<Release>& releases,
                                            std::string_view commit, std::string_view platform,
                                            LinuxPackage package = LinuxPackage::Any);

struct RequestResult {
    std::optional<std::string> body;
    int status{};
};

RequestResult Fetch(const std::string &url, const std::string &path);

std::optional<std::string> MakeRequest(const std::string &url, const std::string &path);

struct Tag {
    std::string name;
    std::string commit;
};

struct TagList {
    std::vector<Tag> tags;
    bool ok{};
    int status{};
};

TagList GetTags(std::string_view prefix);

struct ReleaseResult {
    std::optional<Release> release;
    bool ok{};
    int status{};
};

ReleaseResult GetRelease(std::string_view tag);

struct ReleaseList {
    std::vector<Release> releases;
    bool ok{};
    int status{};
};

ReleaseList GetReleases();

std::optional<std::string> GetReleasesBody();

struct RemoteHead {
    std::string sha;
    std::string title;
    std::string author;
    bool open{true};
    bool merged{};

    static std::optional<RemoteHead> FromBranchJson(const std::string_view& json);
    static std::optional<RemoteHead> FromPullJson(const std::string_view& json);
};

struct RemoteHeadResult {
    std::optional<RemoteHead> head;
    int status{};
};

RemoteHeadResult GetBranchHead(const std::string& branch);
RemoteHeadResult GetPullRequestHead(u64 number);

std::vector<std::string> BranchNamesFromJson(const std::string_view& json);

std::vector<std::string> RecentBranchesFromActivityJson(const std::string_view& json,
                                                        std::size_t limit);

struct BranchList {
    std::vector<std::string> names;
    bool ok{};
    int status{};
};

BranchList GetBranches();

BranchList GetAllBranches(std::size_t max_pages = 20);

struct Commit {
    std::string sha;
    std::string message;
    std::string author;
    u64 time{};
};

std::vector<Commit> CommitsFromJson(const std::string_view& json);

struct CommitList {
    std::vector<Commit> commits;
    bool ok{};
    int status{};
};

CommitList GetBranchCommits(const std::string& branch, std::size_t limit);
CommitList GetPullRequestCommits(u64 number);

}
