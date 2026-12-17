// SPDX-FileCopyrightText: Copyright 2027 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <cstdio>
#include <cstdlib>
#include <boost/throw_exception.hpp>

namespace boost {

BOOST_NORETURN void throw_exception(const std::exception& error) {
    std::fprintf(stderr, "Fatal Boost error: %s\n", error.what());
    std::abort();
}

BOOST_NORETURN void throw_exception(const std::exception& error, const source_location& location) {
    std::fprintf(stderr, "%s:%lu: ", location.file_name(),
                 static_cast<unsigned long>(location.line()));
    throw_exception(error);
}

}
