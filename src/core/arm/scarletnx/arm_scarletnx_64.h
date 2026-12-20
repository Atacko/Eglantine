// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <atomic>
#include <memory>

#include <boost/context/detail/fcontext.hpp>

#include "core/arm/arm_interface.h"
#include "core/arm/scarletnx/scarletnx_api.h"
#include "core/arm/scarletnx/scarletnx_process.h"

namespace Core {

class ArmScarletNx64 final : public ArmInterface {
public:
    explicit ArmScarletNx64(std::shared_ptr<ScarletNxProcess> process);
    ~ArmScarletNx64() override;

    Architecture GetArchitecture() const override {
        return Architecture::AArch64;
    }

    HaltReason RunThread(Kernel::KThread* thread) override;
    HaltReason StepThread(Kernel::KThread* thread) override;
    void ResolveCodeCacheMiss() override;
    void ReportMemoryFault() override;

    void GetContext(Kernel::Svc::ThreadContext& ctx) const override;
    void SetContext(const Kernel::Svc::ThreadContext& ctx) override;
    void SetTpidrroEl0(u64 value) override;

    void GetSvcArguments(std::span<uint64_t, 8> args) const override;
    void SetSvcArguments(std::span<const uint64_t, 8> args) override;
    u32 GetSvcNumber() const override;

    void SignalInterrupt(Kernel::KThread* thread) override;
    void ClearInstructionCache() override;
    void InvalidateCacheRange(u64 addr, std::size_t size) override;
    void InvalidateCacheOnExecuteRevocation(u64 addr, std::size_t size) override;

protected:
    const Kernel::DebugWatchpoint* HaltedWatchpoint() const override {
        return nullptr;
    }

    void RewindBreakpointInstruction() override {}

private:
    static ArmScarletNx64& From(CPU* cpu) {
        return *static_cast<ArmScarletNx64*>(cpu->thread);
    }
    static const RtAPI* Runtime();

    static void Svc(CPU* cpu, u32 imm);
    bool TryScalarSvc(u32 svc);
    static void Undefined(CPU* cpu, u64 pc, u32 word);
    static void Breakpoint(CPU* cpu, u64 pc, u32 imm);
    static void Poll(CPU* cpu);
    static void Miss(CPU* cpu, u64 pc);
    static void CodeChanged(CPU* cpu, u64 addr);

    static void Entry(boost::context::detail::transfer_t transfer);
    [[noreturn]] void Execute();
    void YieldToHost(HaltReason reason, bool resumable, bool in_svc);
    void ResetGuest();
    void LoadCpu();
    void SaveCpu();

    std::shared_ptr<ScarletNxProcess> m_process;
    std::unique_ptr<ScarletNxDispatchCache> m_dispatch_cache;
    const ScarletNxSharedDispatch* m_nvn_dispatch{};

    Kernel::Svc::ThreadContext m_ctx{};
    u64 m_tpidrro{};
    CPU m_cpu{};

    HaltReason m_halt{};
    u32 m_svc{};
    std::atomic<bool> m_interrupt{};
    Kernel::KThread* m_scalar_thread{};

    boost::context::detail::fcontext_t m_guest{};
    boost::context::detail::fcontext_t m_host{};
    u8* m_stack{};
    bool m_resumable{};
    bool m_suspended_in_svc{};
    u64 m_suspended_thread_id{};
    u64 m_suspended_generation{};
    Kernel::Svc::ThreadContext m_suspended_ctx{};

    ScarletNxFaultScope m_fault_scope{};
};

}
