// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "core/hle/kernel/k_page_buffer.h"
#include "core/hle/kernel/k_session_request.h"

namespace Kernel {

Result KSessionRequest::SessionMappings::PushMap(KProcessAddress client, KProcessAddress server,
                                                 size_t size, KMemoryState state, size_t index) {
    ASSERT(index < ((1ul << 4) - 1) * 3);

    Mapping* mapping;
    if (index < NumStaticMappings) {
        mapping = std::addressof(m_static_mappings[index]);
    } else {
        if (m_mappings == nullptr) {
            KPageBuffer* page_buffer = KPageBuffer::Allocate(kernel);
            R_UNLESS(page_buffer != nullptr, ResultOutOfMemory);

            m_mappings = reinterpret_cast<Mapping*>(page_buffer);
        }

        mapping = std::addressof(m_mappings[index - NumStaticMappings]);
    }

    mapping->Set(client, server, size, state);

    R_SUCCEED();
}

Result KSessionRequest::SessionMappings::PushSend(KProcessAddress client, KProcessAddress server,
                                                  size_t size, KMemoryState state) {
    ASSERT(m_num_recv == 0);
    ASSERT(m_num_exch == 0);
    R_RETURN(this->PushMap(client, server, size, state, m_num_send++));
}

Result KSessionRequest::SessionMappings::PushReceive(KProcessAddress client, KProcessAddress server,
                                                     size_t size, KMemoryState state) {
    ASSERT(m_num_exch == 0);
    R_RETURN(this->PushMap(client, server, size, state, m_num_send + m_num_recv++));
}

Result KSessionRequest::SessionMappings::PushExchange(KProcessAddress client,
                                                      KProcessAddress server, size_t size,
                                                      KMemoryState state) {
    R_RETURN(this->PushMap(client, server, size, state, m_num_send + m_num_recv + m_num_exch++));
}

void KSessionRequest::SessionMappings::Finalize() {
    if (m_mappings) {
        KPageBuffer::Free(kernel, reinterpret_cast<KPageBuffer*>(m_mappings));
        m_mappings = nullptr;
    }
}

}
