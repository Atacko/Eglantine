// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2023 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <functional>
#include <map>
#include <string>
#include <typeindex>
#include "common/common_types.h"

namespace Settings {

enum class Category : u32 {
    Android,
    Audio,
    Core,
    Cpu,
    CpuDebug,
    CpuUnsafe,
    Overlay,
    Renderer,
    RendererAdvanced,
    RendererHacks,
    RendererExtensions,
    RendererDebug,
    System,
    SystemAudio,
    DataStorage,
    Debugging,
    DebuggingGraphics,
    GpuDriver,
    Miscellaneous,
    Network,
    WebService,
    AddOns,
    Controls,
    Ui,
    UiAudio,
    UiGeneral,
    UiLayout,
    UiGameList,
    Screenshots,
    Shortcuts,
    Multiplayer,
    Services,
    Paths,
    LibraryApplet,
    RendererMemory,
    MaxEnum,
};

constexpr u8 SpecializationTypeMask = 0xf;
constexpr u8 SpecializationAttributeMask = 0xf0;
constexpr u8 SpecializationAttributeOffset = 4;

enum class RestartRequirement : u8 {
    None,
    Game,
    Emulator,
};

enum Specialization : u8 {
    Default = 0,
    Time = 1,
    Hex = 2,
    List = 3,
    RuntimeList = 4,
    Scalar = 5,
    Countable = 6,
    Paired = 7,
    Radio = 8,

    Percentage = (1 << SpecializationAttributeOffset),
};

class BasicSetting;

class Linkage {
public:
    explicit Linkage(u32 initial_count = 0,
                     RestartRequirement default_restart = RestartRequirement::Game);
    ~Linkage();
    std::map<Category, std::vector<BasicSetting*>> by_category{};
    std::map<std::string, Settings::BasicSetting*> by_key{};
    std::vector<std::function<void()>> restore_functions{};
    u32 count;
    RestartRequirement default_restart;
};

class BasicSetting {
protected:
    explicit BasicSetting(Linkage& linkage, const std::string& name, Category category_, bool save_,
                          bool runtime_modifiable_, u32 specialization,
                          BasicSetting* other_setting, RestartRequirement restart_);

public:
    virtual ~BasicSetting();


    [[nodiscard]] virtual std::string ToString() const = 0;

    [[nodiscard]] virtual std::string ToStringGlobal() const;

    [[nodiscard]] virtual std::string DefaultToString() const = 0;

    [[nodiscard]] virtual std::string MinVal() const = 0;

    [[nodiscard]] virtual std::string MaxVal() const = 0;

    virtual void LoadString(const std::string& load) = 0;

    [[nodiscard]] virtual std::string Canonicalize() const = 0;


    [[nodiscard]] virtual std::string_view TypeId() const = 0;

    [[nodiscard]] virtual constexpr bool IsEnum() const = 0;

    [[nodiscard]] virtual constexpr bool Switchable() const {
        return false;
    }

    [[nodiscard]] bool Save() const;

    [[nodiscard]] bool RuntimeModifiable() const;

    [[nodiscard]] RestartRequirement Restart() const;

    [[nodiscard]] constexpr u32 Id() const {
        return id;
    }

    [[nodiscard]] Category GetCategory() const;

    [[nodiscard]] u32 Specialization() const;

    [[nodiscard]] BasicSetting* PairedSetting() const;

    [[nodiscard]] const std::string& GetLabel() const;

    [[nodiscard]] virtual constexpr bool Ranged() const = 0;

    [[nodiscard]] virtual constexpr u32 EnumIndex() const = 0;

    [[nodiscard]] virtual constexpr bool IsFloatingPoint() const = 0;

    [[nodiscard]] virtual constexpr bool IsIntegral() const = 0;


    virtual void SetGlobal(bool global);

    [[nodiscard]] virtual bool UsingGlobal() const;

private:
    const std::string label;
    const Category category;
    const u32 id;
    const bool save;
    const bool
        runtime_modifiable;
    const RestartRequirement restart;
    const u32 specialization;
    BasicSetting* const other_setting;
};

}
