// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2023 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <cstring>

#include "core/hle/kernel/k_object_name.h"

namespace Kernel {

KObjectNameGlobalData::KObjectNameGlobalData(KernelCore& kernel) : m_object_list_lock{kernel} {}
KObjectNameGlobalData::~KObjectNameGlobalData() = default;

void KObjectName::Initialize(KernelCore& kernel, KAutoObject* obj, const char* name) {
    m_object = obj;
    std::strncpy(m_name.data(), name, sizeof(m_name) - 1);
    m_name[sizeof(m_name) - 1] = '\x00';

    m_object->Open(kernel);
}

bool KObjectName::MatchesName(const char* name) const {
    return std::strncmp(m_name.data(), name, sizeof(m_name)) == 0;
}

Result KObjectName::NewFromName(KernelCore& kernel, KAutoObject* obj, const char* name) {
    KObjectName* new_name = KObjectName::Allocate(kernel);
    R_UNLESS(new_name != nullptr, ResultOutOfResource);

    new_name->Initialize(kernel, obj, name);

    {
        KObjectNameGlobalData& gd{kernel.ObjectNameGlobalData()};

        KScopedLightLock lk{gd.GetObjectListLock()};

        KScopedAutoObject existing_object = FindImpl(kernel, name);
        if (existing_object.IsNull()) {
            gd.GetObjectList().push_back(*new_name);
            R_SUCCEED();
        }
    }

    obj->Close(kernel);
    KObjectName::Free(kernel, new_name);
    R_THROW(ResultInvalidState);
}

Result KObjectName::Delete(KernelCore& kernel, KAutoObject* obj, const char* compare_name) {
    KObjectNameGlobalData& gd{kernel.ObjectNameGlobalData()};

    KScopedLightLock lk{gd.GetObjectListLock()};

    for (auto& name : gd.GetObjectList()) {
        if (name.MatchesName(compare_name) && obj == name.GetObject()) {
            obj->Close(kernel);
            gd.GetObjectList().erase(gd.GetObjectList().iterator_to(name));
            KObjectName::Free(kernel, std::addressof(name));
            R_SUCCEED();
        }
    }

    R_THROW(ResultNotFound);
}

KScopedAutoObject<KAutoObject> KObjectName::Find(KernelCore& kernel, const char* name) {
    KObjectNameGlobalData& gd{kernel.ObjectNameGlobalData()};

    KScopedLightLock lk{gd.GetObjectListLock()};

    return FindImpl(kernel, name);
}

KScopedAutoObject<KAutoObject> KObjectName::FindImpl(KernelCore& kernel, const char* compare_name) {
    KObjectNameGlobalData& gd{kernel.ObjectNameGlobalData()};

    for (const auto& name : gd.GetObjectList())
        if (name.MatchesName(compare_name))
            return {kernel, name.GetObject()};

    return {kernel, nullptr};
}

std::optional<std::string> KObjectName::FindName(KernelCore& kernel, const KAutoObject* obj) {
    if (obj == nullptr) {
        return std::nullopt;
    }
    KObjectNameGlobalData& gd{kernel.ObjectNameGlobalData()};
    KScopedLightLock lk{gd.GetObjectListLock()};
    for (const auto& entry : gd.GetObjectList()) {
        if (entry.GetObject() == obj) {
            const auto* nul =
                static_cast<const char*>(std::memchr(entry.m_name.data(), '\0', entry.m_name.size()));
            const size_t len = nul != nullptr ? static_cast<size_t>(nul - entry.m_name.data())
                                              : entry.m_name.size();
            return std::string{entry.m_name.data(), len};
        }
    }
    return std::nullopt;
}

}
