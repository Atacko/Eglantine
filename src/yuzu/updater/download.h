// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <functional>
#include <string>
#include "common/common_types.h"

class QSaveFile;

namespace UpdateDownload {

struct Request {
    std::string url;
    std::string path;
    std::string sha256;
    u64 size{};
};

struct Callbacks {
    std::function<bool(u64 processed, u64 total)> progress;
    std::function<bool(int attempt, int attempts)> retry;
};

enum class Status { Ok, Canceled, WriteFailed, Network, HttpError, BadChecksum };

struct Outcome {
    Status status{Status::Ok};
    int http_status{};
    std::string error;
};

Outcome Download(const Request& request, QSaveFile& file, const Callbacks& callbacks);

}
