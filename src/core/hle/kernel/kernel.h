// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2021 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <functional>
#include <list>
#include <memory>
#include <string>
#include "common/container/unordered_map.h"
#include <vector>

#include "common/polyfill_thread.h"
#include "core/hardware_properties.h"
#include "core/hle/kernel/k_auto_object.h"
#include "core/hle/kernel/k_slab_heap.h"
#include "core/hle/kernel/k_typed_address.h"
#include "core/hle/kernel/svc_common.h"

namespace Core {
class ExclusiveMonitor;
class System;
}

namespace Core::Timing {
class CoreTiming;
struct EventType;
}

namespace Service {
struct CreationNode;
class ServerManager;
class SessionRequestManager;
}

namespace Service::SM {
class ServiceManager;
}

namespace Kernel {

class KClientPort;
class GlobalSchedulerContext;
class KAutoObjectWithListContainer;
class KClientSession;
class KDebug;
class KDeviceAddressSpace;
class KDynamicPageManager;
class KEvent;
class KEventInfo;
class KHandleTable;
class KHardwareTimer;
class KMemoryLayout;
class KMemoryManager;
class KObjectName;
class KObjectNameGlobalData;
class KPageBuffer;
class KPageBufferSlabHeap;
class KPort;
class KProcess;
class KResourceLimit;
class KScheduler;
class KServerPort;
class KServerSession;
class KSession;
class KSessionRequest;
class KSharedMemory;
class KSharedMemoryInfo;
class KSecureSystemResource;
class KThread;
class KThreadLocalPage;
class KTransferMemory;
class KWorkerTaskManager;
class KCodeMemory;
class PhysicalCore;

namespace Init {
struct KSlabResourceCounts;
}

template <typename T>
class KSlabHeap;

class KernelCore {
public:
    explicit KernelCore(Core::System& system);
    ~KernelCore();

    KernelCore(const KernelCore&) = delete;
    KernelCore& operator=(const KernelCore&) = delete;

    KernelCore(KernelCore&&) = delete;
    KernelCore& operator=(KernelCore&&) = delete;

    void SetMulticore(bool is_multicore);

    void Initialize();

    void Shutdown();

    void CloseServices();

    const KResourceLimit* GetSystemResourceLimit() const;

    KResourceLimit* GetSystemResourceLimit();

    void AppendNewProcess(KProcess* process);
    void RemoveProcess(KProcess* process);

    void SetApplicationProcess(KProcess* process);

    KProcess* ApplicationProcess();

    const KProcess* ApplicationProcess() const;

    KScopedAutoObject<KProcess> GetProcessByProcessId(u64 process_id);

    std::list<KScopedAutoObject<KProcess>> GetProcessList();

    Kernel::GlobalSchedulerContext& GlobalSchedulerContext();

    const Kernel::GlobalSchedulerContext& GlobalSchedulerContext() const;

    Kernel::KScheduler& Scheduler(std::size_t id);

    const Kernel::KScheduler& Scheduler(std::size_t id) const;

    Kernel::PhysicalCore& PhysicalCore(std::size_t id);

    const Kernel::PhysicalCore& PhysicalCore(std::size_t id) const;

    std::size_t CurrentPhysicalCoreIndex() const;

    Kernel::KScheduler* CurrentScheduler();

    Kernel::PhysicalCore& CurrentPhysicalCore();

    const Kernel::PhysicalCore& CurrentPhysicalCore() const;

    Kernel::KHardwareTimer& HardwareTimer();

    void PrepareReschedule(std::size_t id);

    KAutoObjectWithListContainer& ObjectListContainer();

    const KAutoObjectWithListContainer& ObjectListContainer() const;

    void RegisterKernelObject(KAutoObject* object);

    void UnregisterKernelObject(KAutoObject* object);

    void RegisterInUseObject(KAutoObject* object);

    void UnregisterInUseObject(KAutoObject* object);

    void RunServer(std::unique_ptr<Service::ServerManager>&& server_manager);
    void RegisterServerManager(Service::ServerManager* server_manager);
    void UnregisterServerManager(Service::ServerManager* server_manager);
    [[nodiscard]] Service::ServerManager* FindServerManagerForPort(
        const KServerPort* server_port) const;

    [[nodiscard]] std::shared_ptr<Service::SessionRequestManager> FindSessionRequestManager(
        const KServerSession* server_session) const;

    void SetObjectCreationNode(const KAutoObject* object,
                               std::shared_ptr<const Service::CreationNode> node,
                               bool overwrite = false);
    [[nodiscard]] std::shared_ptr<const Service::CreationNode> FindObjectCreationNode(
        const KAutoObject* object) const;
    void EraseObjectCreationNode(const KAutoObject* object);

    KThread* GetCurrentEmuThread() const;

    void SetCurrentEmuThread(KThread* thread);

    u32 GetCurrentHostThreadID() const;

    void RegisterCoreThread(std::size_t core_id);

    void RegisterHostThread(KThread* existing_thread = nullptr);

    void RunOnGuestCoreProcess(std::string&& process_name, std::function<void()> func);

    std::jthread RunOnHostCoreProcess(std::string&& process_name, std::function<void()> func);

    std::jthread RunOnHostCoreThread(std::string&& thread_name, std::function<void()> func);
    std::jthread RunOnHostCoreThread(std::string&& thread_name, std::function<void()> func,
                                     KProcess* process);

    void RunOnGuestCoreThread(std::function<void()> func);

    KObjectNameGlobalData& ObjectNameGlobalData();

    KMemoryManager& MemoryManager();

    const KMemoryManager& MemoryManager() const;

    KSystemResource& GetAppSystemResource();

    const KSystemResource& GetAppSystemResource() const;

    KSystemResource& GetSystemSystemResource();

    const KSystemResource& GetSystemSystemResource() const;

    Kernel::KSharedMemory& GetFontSharedMem();

    const Kernel::KSharedMemory& GetFontSharedMem() const;

    Kernel::KSharedMemory& GetIrsSharedMem();

    const Kernel::KSharedMemory& GetIrsSharedMem() const;

    Kernel::KSharedMemory& GetTimeSharedMem();

    const Kernel::KSharedMemory& GetTimeSharedMem() const;

    Kernel::KSharedMemory& GetHidBusSharedMem();

    const Kernel::KSharedMemory& GetHidBusSharedMem() const;

    void SuspendEmulation(bool suspend);

    void ExceptionalExitApplication();

    void ShutdownCores();

    bool IsMulticore() const;

    bool IsShuttingDown() const;

    bool IsPhantomModeForSingleCore() const;
    void SetIsPhantomModeForSingleCore(bool value);

    Core::System& System();
    const Core::System& System() const;

    template <typename T>
    KSlabHeap<T>& SlabHeap();

    Init::KSlabResourceCounts& SlabResourceCounts();

    const Init::KSlabResourceCounts& SlabResourceCounts() const;

    KWorkerTaskManager& WorkerTaskManager();

    const KWorkerTaskManager& WorkerTaskManager() const;

    const KMemoryLayout& MemoryLayout() const;

private:
    friend class KProcess;
    friend class KThread;

    u32 CreateNewObjectID();

    u64 CreateNewKernelProcessID();

    u64 CreateNewUserProcessID();

    u64 CreateNewThreadID();

    void AdvanceThreadIDPast(u64 thread_id);

    KHandleTable& GlobalHandleTable();

    const KHandleTable& GlobalHandleTable() const;

    struct Impl;
    std::unique_ptr<Impl> impl;

    bool exception_exited{};

private:
    struct SlabHeapContainer;

    std::unique_ptr<SlabHeapContainer> slab_heap_container;
};

}
