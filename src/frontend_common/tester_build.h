// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>
#include "common/common_types.h"
#include "common/net/net.h"

namespace TesterBuild {

struct Source {
    enum class Kind { Branch, PullRequest };

    Kind kind{Kind::Branch};
    std::string branch;
    u64 pr{};

    std::string ToString() const;
    std::string DisplayName() const;
    std::string RefSpec() const;
    std::string FetchRef() const;

    bool operator==(const Source&) const = default;
};

std::optional<Source> ParseSource(std::string_view input, std::string_view repo);

struct State {
    std::optional<Source> source;
    std::string built_sha;
    std::string current_install;
    std::string previous_install;
    std::string release_exe;
    s64 built_at{};
    bool pr_warning_shown{};
    std::string auto_source;
    bool start_tester{};
};

std::string PathToUtf8(const std::filesystem::path& path);
std::filesystem::path PathFromUtf8(std::string_view text);

std::filesystem::path StatePath(const std::filesystem::path& config_dir);

void SetSource(State& state, const std::optional<Source>& source);

State LoadState(const std::filesystem::path& file);

bool SaveState(const std::filesystem::path& file, const State& state, std::error_code& ec);

struct Layout {
    std::filesystem::path root, tools, src, build, installs, logs;

    std::filesystem::path InstallDir(std::string_view sha) const;
};

std::filesystem::path DefaultRoot();

Layout MakeLayout(const std::filesystem::path& root);

std::filesystem::path RootSettingPath(const std::filesystem::path& config_dir);
std::filesystem::path LoadRootSetting(const std::filesystem::path& file);
bool SaveRootSetting(const std::filesystem::path& file, const std::filesystem::path& root,
                     std::error_code& ec);

std::filesystem::path ConfiguredRoot(const std::filesystem::path& config_dir);

bool HasContent(const Layout& layout);

bool MoveRoot(const Layout& from, const Layout& to, State& state, std::error_code& ec);

bool IsTesterInstall(const std::filesystem::path& exe, const std::filesystem::path& root);

enum class Platform { Windows, Linux, MacOS };

Platform CurrentPlatform();

const char* PlatformName(Platform platform);
const char* ToolArtifactKey(Platform platform);

struct ToolDownload {
    std::string name, version, url, sha256, bin;
    std::string when_missing;
};

struct WingetPackage {
    std::string provides, id, override_args;
    std::string min_version;
};

enum class PackageManager { None, Apt, Pacman, Dnf };

struct PackageList {
    bool verified{};
    std::vector<std::string> packages;
};

struct Recipe {
    std::vector<ToolDownload> tools;
    std::vector<std::string> configure;
    std::vector<std::string> targets;
    std::vector<WingetPackage> winget;
    std::string vs_bootstrapper;
    std::map<PackageManager, PackageList> linux_packages;
};

std::optional<Recipe> ParseRecipe(std::string_view json, Platform platform);

std::string_view EmbeddedRecipe();

Recipe LoadRecipe(const std::filesystem::path& src_dir, Platform platform, bool trust_packages);

struct Step {
    std::string id;
    std::string label;
    std::filesystem::path program;
    std::vector<std::string> args;
    std::filesystem::path cwd;
    bool elevated{};
    bool capture{};
};

std::filesystem::path FindProgram(std::string_view name, std::string_view path_env);

std::filesystem::path VsWherePath();
Step VsWhereStep(std::string_view min_version = {});
std::filesystem::path ParseVsWhere(std::string_view output);

Step VcVarsStep(const std::filesystem::path& vs_install);
std::filesystem::path VsClangClPath(const std::filesystem::path& vs_install);
inline constexpr std::string_view VsClangComponent = "Microsoft.VisualStudio.Component.VC.Llvm.Clang";
inline constexpr std::uintmax_t VsClangMinFreeBytes = std::uintmax_t{8} << 30;
Step VsAddComponentStep(const std::filesystem::path& vs_install, std::string_view component);
std::vector<std::pair<std::string, std::string>> ParseEnvironment(std::string_view output);

PackageManager ParseOsRelease(std::string_view text);

Step InstalledQueryStep(PackageManager manager, const std::vector<std::string>& packages);
std::vector<std::string> ParseMissing(PackageManager manager, std::string_view output,
                                      const std::vector<std::string>& packages);

Step InstallPackagesStep(PackageManager manager, const std::vector<std::string>& missing);

std::string InstallCommandText(const Step& step);

std::vector<Step> WingetSteps(const Recipe& recipe,
                              const std::vector<std::string>& missing_provides);

struct Toolchain {
    std::filesystem::path git, cmake, ninja, glslang;
    bool compiler{};
};

std::vector<std::string> MissingProvides(const Toolchain& tools);

bool IsVsBootstrapperUrl(std::string_view url);
Step VsBootstrapperStep(const Recipe& recipe, const std::filesystem::path& installer);

struct BuildRequest {
    Layout layout;
    Source source;
    std::string clone_url;
    std::string repo;
    Recipe recipe;
    Toolchain tools;
    std::string platform;
    std::string commit;
    std::filesystem::path system_qt;
    bool fresh{};
    std::filesystem::path c_compiler;
};

std::filesystem::path UsableSystemQt(std::string_view version, std::string_view libs,
                                     int min_major = 6, int min_minor = 11);

std::optional<bool> ConfiguredWithBundledQt(const Layout& layout);
bool SourceBuildsWithClangCl(const Layout& layout);
std::filesystem::path ConfiguredCxxCompiler(const Layout& layout);
bool CompilerChanged(const std::filesystem::path& configured, const std::filesystem::path& wanted);

std::vector<Step> FetchSteps(const BuildRequest& request);
std::optional<std::string> ParseRevParse(std::string_view output);

bool WriteStamp(const Layout& layout, const Source& source, std::string_view sha,
                std::error_code& ec);

std::vector<Step> BuildSteps(const BuildRequest& request);

std::optional<std::pair<u32, u32>> ParseNinjaProgress(std::string_view line);

std::optional<u64> EstimateRemaining(u32 done, u32 total, u64 elapsed_seconds);

std::filesystem::path InstalledExe(const std::filesystem::path& install_dir);

bool Promote(const Layout& layout, std::string_view sha, State& state, std::error_code& ec);

bool PromoteStaged(const Layout& layout, const std::filesystem::path& staged, std::string_view sha,
                   State& state, std::error_code& ec);

void PruneInstalls(const Layout& layout, const State& state);

bool HasInstall(const State& state);

struct InstallInfo {
    std::filesystem::path dir;
    std::string sha;
    std::optional<Source> source;
    s64 built_at{};
    bool version_manager{};
};

bool WriteInstallInfo(const std::filesystem::path& install_dir, const Source& source,
                      std::string_view sha, s64 built_at, bool version_manager,
                      std::error_code& ec);

bool HasVersionManager(const std::filesystem::path& exe);

InstallInfo ReadInstallInfo(const std::filesystem::path& install_dir, const State& state);

std::vector<InstallInfo> ListInstalls(const Layout& layout, const State& state);

void SwitchInstall(State& state, const InstallInfo& install);

bool RemoveInstall(State& state, const InstallInfo& install, std::error_code& ec);

std::filesystem::path SavedSourcesPath(const Layout& layout);
std::vector<Source> LoadSavedSources(const std::filesystem::path& file);
bool SaveSavedSources(const std::filesystem::path& file, const std::vector<Source>& sources,
                      std::error_code& ec);

Step LogStep(const Layout& layout, const std::filesystem::path& git, std::string_view ref,
             int count);
std::vector<Common::Net::Commit> ParseLog(std::string_view output);

std::string ShortSha(std::string_view sha);

struct RemoteInfo {
    std::string sha;
    std::string title;
    std::string author;
    bool pr_open{true};
    bool pr_merged{};
};

enum class LaunchAction {
    RunRelease,
    StartTester,
    OfferFirstBuild,
    OfferUpdate,
    OfferClosedPullRequest,
};

LaunchAction DecideLaunch(const State& state, bool self_is_tester, bool release_flag,
                          bool install_exists, const std::optional<RemoteInfo>& remote,
                          const std::optional<std::string>& self_commit = std::nullopt);

u64 DiskUsage(const std::filesystem::path& dir);

bool RemoveAll(const Layout& layout, std::error_code& ec);

}
