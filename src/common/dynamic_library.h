// SPDX-FileCopyrightText: 2019 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <string>

namespace Common {

class DynamicLibrary final {
public:
    explicit DynamicLibrary();

    explicit DynamicLibrary(const char* filename);

    explicit DynamicLibrary(void* handle_);

    DynamicLibrary(DynamicLibrary&&) noexcept;
    DynamicLibrary& operator=(DynamicLibrary&&) noexcept;

    DynamicLibrary(const DynamicLibrary&) = delete;
    DynamicLibrary& operator=(const DynamicLibrary&) = delete;

    ~DynamicLibrary();

    [[nodiscard]] static std::string GetUnprefixedFilename(const char* filename);

    [[nodiscard]] static std::string GetVersionedFilename(const char* libname, int major = -1,
                                                          int minor = -1);

    [[nodiscard]] bool IsOpen() const {
        return handle != nullptr;
    }

    [[nodiscard]] bool Open(const char* filename);

    void Close();

    [[nodiscard]] void* GetSymbolAddress(const char* name) const;

    template <typename T>
    [[nodiscard]] bool GetSymbol(const char* name, T* ptr) const {
        *ptr = reinterpret_cast<T>(GetSymbolAddress(name));
        return *ptr != nullptr;
    }

private:
    void* handle = nullptr;
};

}
