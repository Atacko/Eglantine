// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2023 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "core/core.h"
#include "core/hle/kernel/k_process.h"
#include "core/hle/kernel/k_thread.h"
#include "core/hle/kernel/svc.h"
#include "core/hle/kernel/svc_results.h"

namespace Kernel::Svc {

Result SetThreadActivity(Core::System& system, Handle thread_handle,
                         ThreadActivity thread_activity) {
    LOG_DEBUG(Kernel_SVC, "called, handle={:#08x}, activity={:#08x}", thread_handle,
              thread_activity);

    static constexpr auto IsValidThreadActivity = [](ThreadActivity activity) {
        return activity == ThreadActivity::Runnable || activity == ThreadActivity::Paused;
    };
    R_UNLESS(IsValidThreadActivity(thread_activity), ResultInvalidEnumValue);

    KScopedAutoObject thread = GetCurrentProcess(system.Kernel()).GetHandleTable().GetObject<KThread>(system.Kernel(), thread_handle);
    R_UNLESS(thread.IsNotNull(), ResultInvalidHandle);

    R_UNLESS(thread->GetOwnerProcess() == GetCurrentProcessPointer(system.Kernel()), ResultInvalidHandle);
    R_UNLESS(thread.GetPointerUnsafe() != GetCurrentThreadPointer(system.Kernel()), ResultBusy);

    R_TRY(thread->SetActivity(system.Kernel(), thread_activity));

    return ResultSuccess;
}

Result SetProcessActivity(Core::System& system, Handle process_handle,
                          ProcessActivity process_activity) {
    UNIMPLEMENTED();
    R_THROW(ResultNotImplemented);
}

Result SetThreadActivity64(Core::System& system, Handle thread_handle,
                           ThreadActivity thread_activity) {
    return SetThreadActivity(system, thread_handle, thread_activity);
}

Result SetProcessActivity64(Core::System& system, Handle process_handle,
                            ProcessActivity process_activity) {
    return SetProcessActivity(system, process_handle, process_activity);
}

Result SetThreadActivity64From32(Core::System& system, Handle thread_handle,
                                 ThreadActivity thread_activity) {
    return SetThreadActivity(system, thread_handle, thread_activity);
}

Result SetProcessActivity64From32(Core::System& system, Handle process_handle,
                                  ProcessActivity process_activity) {
    return SetProcessActivity(system, process_handle, process_activity);
}

}
