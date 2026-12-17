// SPDX-FileCopyrightText: 2017 Citra Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <string>

namespace WebService {

bool VerifyLogin(const std::string& host, const std::string& username, const std::string& token);

}
