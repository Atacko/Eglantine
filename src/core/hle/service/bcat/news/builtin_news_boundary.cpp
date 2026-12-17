// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/hle/service/bcat/news/builtin_news_boundary.h"

#include <exception>
#include <thread>

#include <boost/algorithm/string/replace.hpp>
#include <boost/regex.hpp>
#include <boost/regex/v5/regex_replace.hpp>

#include "common/logging.h"
#include "common/scm_rev.h"

namespace Service::News {

std::string SanitizeMarkdown(std::string_view markdown) try {
    std::string text{markdown};
    if (auto pos = text.find("# Packages"); pos != std::string::npos) {
        text = text.substr(0, pos);
    }

    boost::replace_all(text, "\r", "");

    boost::replace_all(text, "`", "");

    static const boost::regex newlines(R"(\n\n\n+)");
    text = boost::regex_replace(text, newlines, "\n\n");

    static const boost::regex headers(R"(^#+ )");
    text = boost::regex_replace(text, headers, "");

    static const boost::regex list1(R"(^- )");
    text = boost::regex_replace(text, list1, "• ");

    static const boost::regex list2(R"(^  \* )");
    text = boost::regex_replace(text, list2, "  • ");

    static const boost::regex list2_dash(R"(^ - )");
    text = boost::regex_replace(text, list2_dash, "  • ");

    static const boost::regex bold(R"(\*\*(.*?)\*\*)");
    text = boost::regex_replace(text, bold, "$1");

    static const boost::regex italic(R"(\*(.*?)\*)");
    text = boost::regex_replace(text, italic, "$1");

    static const boost::regex link(R"(\[([^\]]+)\]\([^)]*\))");
    text = boost::regex_replace(text, link, "$1");

    while (!text.empty() && (text.back() == '\n' || text.back() == ' ')) {
        text.pop_back();
    }

    return text;
} catch (const std::exception& error) {
    LOG_WARNING(Service_BCAT, "Could not format release notes: {}", error.what());
    return std::string{markdown};
}

std::vector<Common::Net::Release> ParseNewsReleases(std::string_view body) try {
    return Common::Net::Release::ListFromJson(body, Common::g_build_auto_update_api,
                                             Common::g_build_auto_update_repo);
} catch (const std::exception& error) {
    LOG_WARNING(Service_BCAT, "Could not parse release notes: {}", error.what());
    return {};
}

std::optional<std::string> FetchNewsReleases() try {
    return Common::Net::GetReleasesBody();
} catch (const std::exception& error) {
    LOG_WARNING(Service_BCAT, "Could not fetch release notes: {}", error.what());
    return std::nullopt;
}

void StartNewsRefresh(void (*refresh)()) try {
    std::jthread worker{refresh};
    worker.detach();
} catch (const std::exception& error) {
    LOG_WARNING(Service_BCAT, "Could not start the news refresh: {}", error.what());
}

}
