// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2023 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <algorithm>
#include <cstdlib>
#include <limits>
#include <optional>
#include <string>
#include <type_traits>
#include <fmt/ranges.h>
#include "common/common_types.h"
#include "common/settings_common.h"
#include "common/settings_enums.h"
#include "common/string_util.h"

namespace Settings {

template <typename Type, bool ranged = false>
class Setting : public BasicSetting {
protected:
    Setting() = default;

public:
    explicit Setting(Linkage& linkage, const Type& default_val, const std::string& name,
                     Category category_, u32 specialization_ = Specialization::Default,
                     bool save_ = true, bool runtime_modifiable_ = false,
                     BasicSetting* other_setting_ = nullptr,
                     std::optional<RestartRequirement> restart_ = std::nullopt)
        requires(!ranged)
        : BasicSetting(linkage, name, category_, save_, runtime_modifiable_, specialization_,
                       other_setting_,
                       restart_.value_or(runtime_modifiable_ ? RestartRequirement::None
                                                             : linkage.default_restart)),
          value{default_val}, default_value{default_val} {}
    virtual ~Setting() = default;

    explicit Setting(Linkage& linkage, const Type& default_val, const Type& min_val,
                     const Type& max_val, const std::string& name, Category category_,
                     u32 specialization_ = Specialization::Default, bool save_ = true,
                     bool runtime_modifiable_ = false, BasicSetting* other_setting_ = nullptr,
                     std::optional<RestartRequirement> restart_ = std::nullopt)
        requires(ranged)
        : BasicSetting(linkage, name, category_, save_, runtime_modifiable_, specialization_,
                       other_setting_,
                       restart_.value_or(runtime_modifiable_ ? RestartRequirement::None
                                                             : linkage.default_restart)),
          value{default_val}, default_value{default_val}, maximum{max_val}, minimum{min_val} {}

    explicit Setting(Linkage& linkage, const Type& default_val,
                     const std::string& name, Category category_,
                     u32 specialization_ = Specialization::Default, bool save_ = true,
                     bool runtime_modifiable_ = false, BasicSetting* other_setting_ = nullptr,
                     std::optional<RestartRequirement> restart_ = std::nullopt)
        requires(ranged && std::is_enum_v<Type>)
        : BasicSetting(linkage, name, category_, save_, runtime_modifiable_, specialization_,
                       other_setting_,
                       restart_.value_or(runtime_modifiable_ ? RestartRequirement::None
                                                             : linkage.default_restart)),
          value{default_val}, default_value{default_val}, maximum{EnumMetadata<Type>::GetLast()}, minimum{EnumMetadata<Type>::GetFirst()} {}

    [[nodiscard]] virtual const Type& GetValue() const {
        return value;
    }
    [[nodiscard]] virtual const Type& GetValue(bool need_global) const {
        return value;
    }

    virtual void SetValue(const Type& val) {
        Type temp{};
        if constexpr (std::is_enum_v<Type>) {
            auto const r_min = std::underlying_type_t<Type>(0);
            auto const r_max = std::underlying_type_t<Type>(EnumMetadata<Type>::GetLast());
            temp = Type(std::clamp(std::underlying_type_t<Type>(val), r_min, r_max));
        } else {
            temp = ranged ? std::clamp(val, this->minimum, this->maximum) : val;
        }
        std::swap(value, temp);
    }

    [[nodiscard]] const Type& GetDefault() const {
        return default_value;
    }

    [[nodiscard]] constexpr bool IsEnum() const override {
        return std::is_enum_v<Type>;
    }

protected:
    [[nodiscard]] std::string ToString(const Type& value_) const {
        if constexpr (std::is_same_v<Type, std::string>) {
            return value_;
        } else if constexpr (std::is_same_v<Type, std::optional<u32>>) {
            return value_.has_value() ? std::to_string(*value_) : "none";
        } else if constexpr (std::is_same_v<Type, bool>) {
            return value_ ? "true" : "false";
        } else if constexpr (std::is_floating_point_v<Type>) {
            return fmt::format("{:f}", value_);
        } else if constexpr (std::is_enum_v<Type>) {
            return std::to_string(std::underlying_type_t<Type>(value_));
        } else {
            return std::to_string(value_);
        }
    }

public:
    [[nodiscard]] std::string ToString() const override {
        return ToString(this->GetValue());
    }

    [[nodiscard]] std::string DefaultToString() const override {
        return ToString(default_value);
    }

    virtual const Type& operator=(const Type& val) {
        Type temp{ranged ? std::clamp(val, minimum, maximum) : val};
        std::swap(value, temp);
        return value;
    }

    explicit virtual operator const Type&() const {
        return value;
    }

    void LoadString(const std::string& input) override final {
        if (input.empty()) {
            this->SetValue(this->GetDefault());
            return;
        }
        const auto load_number = [this, &input](auto parsed, auto parse, auto... args) {
            if (Common::ParseNumberPrefix(input.c_str(), parsed, parse, args...) == std::errc{}) {
                if constexpr (std::is_same_v<Type, std::optional<u32>>) {
                    this->SetValue(static_cast<u32>(parsed));
                } else {
                    this->SetValue(static_cast<Type>(parsed));
                }
            } else {
                this->SetValue(this->GetDefault());
            }
        };
        if constexpr (std::is_same_v<Type, std::string>) {
            this->SetValue(input);
        } else if constexpr (std::is_same_v<Type, std::optional<u32>>) {
            load_number(0UL, std::strtoul, 10);
        } else if constexpr (std::is_same_v<Type, bool>) {
            this->SetValue(input == "true");
        } else if constexpr (std::is_same_v<Type, float>) {
            load_number(0.0f, std::strtof);
        } else {
            load_number(0LL, std::strtoll, 10);
        }
    }

    [[nodiscard]] std::string Canonicalize() const override final {
        if constexpr (std::is_enum_v<Type>) {
            return std::string{CanonicalizeEnum(this->GetValue())};
        } else {
            return ToString(this->GetValue());
        }
    }

    [[nodiscard]] std::string_view TypeId() const override final {
        if constexpr (std::is_same_v<Type, std::string>) {
            return "string";
        } else if constexpr (std::is_same_v<Type, bool>) {
            return "bool";
        } else {
            return "other";
        }
    }

    [[nodiscard]] constexpr u32 EnumIndex() const override final {
        if constexpr (std::is_enum_v<Type>) {
            return EnumMetadata<Type>::Index();
        } else {
            return (std::numeric_limits<u32>::max)();
        }
    }

    [[nodiscard]] constexpr bool IsFloatingPoint() const final {
        return std::is_floating_point_v<Type>;
    }

    [[nodiscard]] constexpr bool IsIntegral() const final {
        return std::is_integral_v<Type>;
    }

    [[nodiscard]] std::string MinVal() const override final {
        if constexpr (std::is_arithmetic_v<Type> && !ranged) {
            return this->ToString((std::numeric_limits<Type>::min)());
        } else {
            return this->ToString(minimum);
        }
    }
    [[nodiscard]] std::string MaxVal() const override final {
        if constexpr (std::is_arithmetic_v<Type> && !ranged) {
            return this->ToString((std::numeric_limits<Type>::max)());
        } else {
            return this->ToString(maximum);
        }
    }

    [[nodiscard]] constexpr bool Ranged() const override {
        return ranged;
    }

protected:
    Type value{};
    const Type default_value{};
    const Type maximum{};
    const Type minimum{};
};

template <>
void Setting<CpuBackend, true>::LoadString(const std::string& input);

template <typename Type, bool ranged = false>
class SwitchableSetting : virtual public Setting<Type, ranged> {
public:
    template <typename T = BasicSetting>
    explicit SwitchableSetting(Linkage& linkage, const Type& default_val, const std::string& name, Category category_, u32 specialization_ = Specialization::Default, bool save_ = true, bool runtime_modifiable_ = false, T* other_setting_ = nullptr, std::optional<RestartRequirement> restart_ = std::nullopt) requires(!ranged)
        : Setting<Type, false>{ linkage, default_val, name, category_, specialization_, save_, runtime_modifiable_, other_setting_, restart_} {
        linkage.restore_functions.emplace_back([this]() { this->SetGlobal(true); });
    }
    virtual ~SwitchableSetting() = default;

    template <typename T = BasicSetting>
    explicit SwitchableSetting(Linkage& linkage, const Type& default_val, const Type& min_val, const Type& max_val, const std::string& name, Category category_, u32 specialization_ = Specialization::Default, bool save_ = true, bool runtime_modifiable_ = false, T* other_setting_ = nullptr, std::optional<RestartRequirement> restart_ = std::nullopt) requires(ranged)
        : Setting<Type, true>{linkage, default_val, min_val, max_val, name, category_, specialization_, save_, runtime_modifiable_, other_setting_, restart_} {
        linkage.restore_functions.emplace_back([this]() { this->SetGlobal(true); });
    }

    template <typename T = BasicSetting>
    explicit SwitchableSetting(Linkage& linkage, const Type& default_val, const std::string& name, Category category_, u32 specialization_ = Specialization::Default, bool save_ = true, bool runtime_modifiable_ = false, T* other_setting_ = nullptr, std::optional<RestartRequirement> restart_ = std::nullopt) requires(ranged)
        : Setting<Type, true>{linkage, default_val, EnumMetadata<Type>::GetFirst(), EnumMetadata<Type>::GetLast(), name, category_, specialization_, save_, runtime_modifiable_, other_setting_, restart_} {
        linkage.restore_functions.emplace_back([this]() { this->SetGlobal(true); });
    }

    void SetGlobal(bool to_global) override final {
        use_global = to_global;
    }

    [[nodiscard]] bool UsingGlobal() const override final {
        return use_global;
    }

    [[nodiscard]] const Type& GetValue() const override final {
        if (use_global) {
            return this->value;
        }
        return custom;
    }
    [[nodiscard]] const Type& GetValue(bool need_global) const override final {
        if (use_global || need_global) {
            return this->value;
        }
        return custom;
    }

    void SetValue(const Type& val) override final {
        Type temp{};
        if constexpr (std::is_enum_v<Type>) {
            auto const r_min = std::underlying_type_t<Type>(0);
            auto const r_max = std::underlying_type_t<Type>(EnumMetadata<Type>::GetLast());
            temp = Type(std::clamp(std::underlying_type_t<Type>(val), r_min, r_max));
        } else {
            temp = ranged ? std::clamp(val, this->minimum, this->maximum) : val;
        }
        if (use_global) {
            std::swap(this->value, temp);
        } else {
            std::swap(custom, temp);
        }
    }

    [[nodiscard]] constexpr bool Switchable() const override final {
        return true;
    }

    [[nodiscard]] std::string ToStringGlobal() const override final {
        return this->ToString(this->value);
    }

    const Type& operator=(const Type& val) override final {
        Type temp{ranged ? std::clamp(val, this->minimum, this->maximum) : val};
        if (use_global) {
            std::swap(this->value, temp);
            return this->value;
        }
        std::swap(custom, temp);
        return custom;
    }

    explicit operator const Type&() const override final {
        if (use_global) {
            return this->value;
        }
        return custom;
    }

protected:
    bool use_global{true};
    Type custom{};
};

}
