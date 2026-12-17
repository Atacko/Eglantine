// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: 2017 Citra Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <catch2/catch_test_macros.hpp>
#include <math.h>
#include "common/logging.h"
#include "common/param_package.h"

namespace Common {

TEST_CASE("ParamPackage", "[common]") {
    ParamPackage original{
        {"abc", "xyz"},
        {"def", "42"},
        {"jkl", "$$:1:$2$,3"},
    };
    original.Set("ghi", 3.14f);
    ParamPackage copy(original.Serialize());
    REQUIRE(copy.Get("abc", "") == "xyz");
    REQUIRE(copy.Get("def", 0) == 42);
    REQUIRE(std::abs(copy.Get("ghi", 0.0f) - 3.14f) < 0.01f);
    REQUIRE(copy.Get("jkl", "") == "$$:1:$2$,3");
    REQUIRE(copy.Get("mno", "uvw") == "uvw");
    REQUIRE(copy.Get("abc", 42) == 42);
    REQUIRE(copy.Get("abc", 1.0f) == 1.0f);

    copy.Set("int_overflow", "999999999999999999999");
    copy.Set("float_overflow", "1e999");
    copy.Set("numeric_prefix", " +12suffix");
    REQUIRE(copy.Get("int_overflow", 42) == 42);
    REQUIRE(copy.Get("float_overflow", 1.0f) == 1.0f);
    REQUIRE(copy.Get("numeric_prefix", 0) == 12);
}

}
