// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <fmt/format.h>

#include "common/fs/path_util.h"
#include "common/httplib.h"
#include "common/logging.h"
#include "common/net/ca_store.h"
#include "common/net/net.h"

namespace Common::Net {

#ifdef YUZU_BUNDLED_OPENSSL
std::string BundledCaFile() {
    namespace fs = std::filesystem;
    try {
        const std::string_view contents{kCert, sizeof(kCert) - 1};
        const auto matches = [&contents](const fs::path& file) {
            std::ifstream stream{file, std::ios::binary};
            const std::string on_disk{std::istreambuf_iterator<char>{stream}, {}};
            return stream && on_disk == contents;
        };

        const auto dir = Common::FS::GetEdenPath(Common::FS::EdenPath::CacheDir);
        const auto path = dir / "ca-bundle.pem";
        if (matches(path)) {
            return Common::FS::PathToUTF8String(path);
        }

        std::error_code ec;
        fs::create_directories(dir, ec);
        const auto temp = fs::path{path}.concat(
            fmt::format(".{}", std::chrono::steady_clock::now().time_since_epoch().count()));
        {
            std::ofstream stream{temp, std::ios::binary | std::ios::trunc};
            stream.write(contents.data(), static_cast<std::streamsize>(contents.size()));
            if (!stream) {
                fs::remove(temp, ec);
                return {};
            }
        }
        fs::rename(temp, path, ec);
        if (ec) {
            fs::remove(temp, ec);
        }
        return matches(path) ? Common::FS::PathToUTF8String(path) : std::string{};
    } catch (const std::exception& e) {
        LOG_WARNING(Common, "Could not write the built-in CA bundle: {}", e.what());
        return {};
    }
}
#endif

RequestResult Fetch(const std::string& url, const std::string& path) {
    try {
        constexpr std::size_t timeout_seconds = 15;

        auto client = std::make_unique<httplib::Client>(url);
        if (!client->is_valid()) {
            LOG_ERROR(Common, "Invalid URL {}{}", url, path);
            return {};
        }
        client->set_connection_timeout(timeout_seconds);
        client->set_read_timeout(timeout_seconds);
        client->set_write_timeout(timeout_seconds);

        Common::Net::ConfigureCaStore(*client);

        httplib::Request request{
            .method = "GET",
            .path = path,
            .headers = {{"Accept", "application/vnd.github+json"}, {"User-Agent", "Eglantine"}},
        };

        client->set_follow_location(true);
        httplib::Result result = client->send(request);

        if (!result) {
            LOG_ERROR(Common, "GET to {}{} returned null", url, path);
            return {};
        }

        const auto& response = result.value();
        if (response.status >= 400) {
            LOG_ERROR(Common, "GET to {}{} returned error status code: {}", url, path,
                      response.status);
            return {.status = response.status};
        }
        if (!response.has_header("content-type")) {
            LOG_ERROR(Common, "GET to {}{} returned no content", url, path);
            return {.status = response.status};
        }

        return {.body = response.body, .status = response.status};
    } catch (std::exception& e) {
        LOG_ERROR(Common, "GET to {}{} failed during update check: {}", url, path, e.what());
        return {};
    }
}

}
