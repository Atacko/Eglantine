// SPDX-FileCopyrightText: 2017 Citra Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <memory>
#include <string>

namespace WebService {

struct WebResult;

class Client {
public:
    Client(std::string host, std::string username, std::string token);
    ~Client();

    WebResult PostJson(const std::string& path, const std::string& data, bool allow_anonymous);

    WebResult GetJson(const std::string& path, bool allow_anonymous);

    WebResult DeleteJson(const std::string& path, const std::string& data, bool allow_anonymous);

    WebResult GetPlain(const std::string& path, bool allow_anonymous);

    WebResult GetImage(const std::string& path, bool allow_anonymous);

    WebResult GetExternalJWT(const std::string& audience);

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

}
