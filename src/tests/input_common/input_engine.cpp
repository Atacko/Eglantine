// SPDX-FileCopyrightText: Copyright 2027 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <catch2/catch_test_macros.hpp>
#include "input_common/input_engine.h"

TEST_CASE("InputEngine ignores input from unregistered controllers", "[input_common]") {
    struct Engine : InputCommon::InputEngine {
        using InputEngine::InputEngine;
        using InputEngine::SetButton;
    };

    Engine engine{"test"};
    const PadIdentifier pad{};
    engine.SetButton(pad, 0, true);

    engine.PreSetController(pad);
    engine.PreSetButton(pad, 0);
    REQUIRE_FALSE(engine.GetButton(pad, 0));
    REQUIRE(engine.GetMotion(pad, 0).delta_timestamp == 0);

    engine.SetButton(pad, 0, true);
    REQUIRE(engine.GetButton(pad, 0));
}

TEST_CASE("Joy-Con sides on the same port keep independent buttons and motion", "[input_common]") {
    struct Engine : InputCommon::InputEngine {
        using InputEngine::InputEngine;
        using InputEngine::SetButton;
        using InputEngine::SetMotion;
    };

    Engine engine{"joycon"};
    const PadIdentifier left{.port = 0, .pad = 1};
    const PadIdentifier right{.port = 0, .pad = 2};
    engine.PreSetController(left);
    engine.PreSetController(right);
    engine.SetButton(right, 0, true);
    engine.SetMotion(right, 1, BasicMotion{.gyro_x = 2.0f});
    int right_updates = 0;
    const auto key = engine.SetCallback(
        {right, EngineInputType::Button, 0, {[&] { ++right_updates; }}});
    for (int i = 0; i < 120; ++i) {
        engine.SetButton(left, 0, i % 2 == 0);
        engine.SetMotion(left, 0, BasicMotion{.gyro_x = static_cast<float>(i)});
    }
    CHECK(right_updates == 0);
    CHECK(engine.GetButton(right, 0));
    CHECK(engine.GetMotion(right, 1).gyro_x == 2.0f);
    engine.SetButton(right, 0, false);
    CHECK(right_updates == 1);
    CHECK_FALSE(engine.GetButton(right, 0));
    engine.DeleteCallback(key);
}
