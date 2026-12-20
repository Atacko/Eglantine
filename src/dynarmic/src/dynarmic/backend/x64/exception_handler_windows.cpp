// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

/* This file is part of the dynarmic project.
 * Copyright (c) 2016 MerryMage
 * SPDX-License-Identifier: 0BSD
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <cstring>
#include <vector>

#include "common/assert.h"
#include <bit>
#include "common/common_types.h"

#include "dynarmic/backend/exception_handler.h"
#include "dynarmic/backend/x64/block_of_code.h"
#include "dynarmic/common/safe_ops.h"

using UBYTE = u8;

enum UNWIND_REGISTER_CODES {
    UWRC_RAX,
    UWRC_RCX,
    UWRC_RDX,
    UWRC_RBX,
    UWRC_RSP,
    UWRC_RBP,
    UWRC_RSI,
    UWRC_RDI,
    UWRC_R8,
    UWRC_R9,
    UWRC_R10,
    UWRC_R11,
    UWRC_R12,
    UWRC_R13,
    UWRC_R14,
    UWRC_R15,
};

enum UNWIND_OPCODE {
    UWOP_PUSH_NONVOL = 0,
    UWOP_ALLOC_LARGE = 1,
    UWOP_ALLOC_SMALL = 2,
    UWOP_SET_FPREG = 3,
    UWOP_SAVE_NONVOL = 4,
    UWOP_SAVE_NONVOL_FAR = 5,
    UWOP_SAVE_XMM128 = 8,
    UWOP_SAVE_XMM128_FAR = 9,
    UWOP_PUSH_MACHFRAME = 10,
};

union UNWIND_CODE {
    struct {
        UBYTE CodeOffset;
        UBYTE UnwindOp : 4;
        UBYTE OpInfo : 4;
    } code;
    USHORT FrameOffset;
};

struct UNWIND_INFO {
    UBYTE Version : 3;
    UBYTE Flags : 5;
    UBYTE SizeOfProlog;
    UBYTE CountOfCodes;
    UBYTE FrameRegister : 4;
    UBYTE FrameOffset : 4;
};

struct UNW_EXCEPTION_INFO {
    ULONG ExceptionHandler;
};

namespace Dynarmic::Backend {

using namespace Dynarmic::Backend::X64;

struct PrologueInformation {
    std::vector<UNWIND_CODE> unwind_code;
    size_t number_of_unwind_code_entries;
    u8 prolog_size;
};

static PrologueInformation GetPrologueInformation() {
    PrologueInformation ret;

    const auto next_entry = [&]() -> UNWIND_CODE& {
        ret.unwind_code.emplace_back();
        return ret.unwind_code.back();
    };
    const auto push_nonvol = [&](u8 offset, UNWIND_REGISTER_CODES reg) {
        auto& entry = next_entry();
        entry.code.CodeOffset = offset;
        entry.code.UnwindOp = UWOP_PUSH_NONVOL;
        entry.code.OpInfo = reg;
    };
    const auto alloc_large = [&](u8 offset, size_t size) {
        ASSERT(size % 8 == 0);
        size /= 8;

        auto& entry = next_entry();
        entry.code.CodeOffset = offset;
        entry.code.UnwindOp = UWOP_ALLOC_LARGE;
        if (size <= 0xFFFF) {
            entry.code.OpInfo = 0;
            auto& size_entry = next_entry();
            size_entry.FrameOffset = static_cast<USHORT>(size);
        } else {
            entry.code.OpInfo = 1;
            auto& size_entry_1 = next_entry();
            size_entry_1.FrameOffset = static_cast<USHORT>(size);
            auto& size_entry_2 = next_entry();
            size_entry_2.FrameOffset = static_cast<USHORT>(size >> 16);
        }
    };
    const auto save_xmm128 = [&](u8 offset, u8 reg, size_t frame_offset) {
        ASSERT(frame_offset % 16 == 0);

        auto& entry = next_entry();
        entry.code.CodeOffset = offset;
        entry.code.UnwindOp = UWOP_SAVE_XMM128;
        entry.code.OpInfo = reg;
        auto& offset_entry = next_entry();
        offset_entry.FrameOffset = static_cast<USHORT>(frame_offset / 16);
    };

    ret.prolog_size = 89;
    save_xmm128(89, 15, 0xB0);
    save_xmm128(80, 14, 0xA0);
    save_xmm128(71, 13, 0x90);
    save_xmm128(62, 12, 0x80);
    save_xmm128(53, 11, 0x70);
    save_xmm128(47, 10, 0x60);
    save_xmm128(41, 9, 0x50);
    save_xmm128(35, 8, 0x40);
    save_xmm128(29, 7, 0x30);
    save_xmm128(24, 6, 0x20);
    alloc_large(19, 0xC8);
    push_nonvol(12, UWRC_R15);
    push_nonvol(10, UWRC_R14);
    push_nonvol(8, UWRC_R13);
    push_nonvol(6, UWRC_R12);
    push_nonvol(4, UWRC_RBP);
    push_nonvol(3, UWRC_RDI);
    push_nonvol(2, UWRC_RSI);
    push_nonvol(1, UWRC_RBX);

    ret.number_of_unwind_code_entries = ret.unwind_code.size();

    if (ret.unwind_code.size() % 2 == 1) {
        auto& last_entry = next_entry();
        last_entry.FrameOffset = 0;
    }
    ASSERT(ret.unwind_code.size() % 2 == 0);

    return ret;
}

struct ExceptionHandler::Impl final {
    Impl(BlockOfCode& code) {
        const auto prolog_info = GetPrologueInformation();

        code.align(16);
        const u8* exception_handler_without_cb = code.getCurr<u8*>();
        code.mov(code.eax, u32(ExceptionContinueSearch));
        code.ret();

        code.align(16);
        const u8* exception_handler_with_cb = code.getCurr<u8*>();

        code.mov(code.rax, Safe::Negate(std::bit_cast<u64>(code.getCode())));
        code.add(code.rax, code.qword[code.ABI_PARAM3 + Xbyak::RegExp(offsetof(CONTEXT, Rip))]);
        code.cmp(code.rax, static_cast<u32>(code.GetTotalCodeSize()));
        code.ja(exception_handler_without_cb);

        code.lea(code.rsp, code.ptr[code.rsp - 8]);
        code.mov(code.ABI_PARAM1, std::bit_cast<u64>(&cb));
        code.mov(code.ABI_PARAM2, code.ABI_PARAM3);
        code.CallLambda([](const std::function<FakeCall(u64)>& cb_, PCONTEXT ctx) {
            FakeCall fc = cb_(ctx->Rip);
            ctx->Rsp -= sizeof(u64);
            *std::bit_cast<u64*>(ctx->Rsp) = fc.ret_rip;
            ctx->Rip = fc.call_rip;
        });
        code.add(code.rsp, 8);
        code.mov(code.eax, u32(ExceptionContinueExecution));
        code.ret();

        exception_handler_without_cb_offset = ULONG(exception_handler_without_cb - code.getCode<u8*>());
        exception_handler_with_cb_offset = ULONG(exception_handler_with_cb - code.getCode<u8*>());

        code.align(16);
        UNWIND_INFO* unwind_info = static_cast<UNWIND_INFO*>(code.AllocateFromCodeSpace(sizeof(UNWIND_INFO)));
        unwind_info->Version = 1;
        unwind_info->Flags = UNW_FLAG_EHANDLER;
        unwind_info->SizeOfProlog = prolog_info.prolog_size;
        unwind_info->CountOfCodes = static_cast<UBYTE>(prolog_info.number_of_unwind_code_entries);
        unwind_info->FrameRegister = 0;
        unwind_info->FrameOffset = 0;
        const size_t size_of_unwind_code = sizeof(UNWIND_CODE) * prolog_info.unwind_code.size();
        UNWIND_CODE* unwind_code = static_cast<UNWIND_CODE*>(code.AllocateFromCodeSpace(size_of_unwind_code));
        memcpy(unwind_code, prolog_info.unwind_code.data(), size_of_unwind_code);
        except_info = static_cast<UNW_EXCEPTION_INFO*>(code.AllocateFromCodeSpace(sizeof(UNW_EXCEPTION_INFO)));
        except_info->ExceptionHandler = exception_handler_without_cb_offset;

        code.align(16);
        rfuncs = static_cast<RUNTIME_FUNCTION*>(code.AllocateFromCodeSpace(sizeof(RUNTIME_FUNCTION)));
        rfuncs->BeginAddress = static_cast<DWORD>(0);
        rfuncs->EndAddress = static_cast<DWORD>(code.GetTotalCodeSize());
        rfuncs->UnwindData = static_cast<DWORD>(reinterpret_cast<u8*>(unwind_info) - code.getCode());

        RtlAddFunctionTable(rfuncs, 1, reinterpret_cast<DWORD64>(code.getCode()));
    }

    void SetCallback(std::function<FakeCall(u64)> new_cb) {
        cb = new_cb;
        except_info->ExceptionHandler = cb ? exception_handler_with_cb_offset : exception_handler_without_cb_offset;
    }

    ~Impl() {
        RtlDeleteFunctionTable(rfuncs);
    }

private:
    RUNTIME_FUNCTION* rfuncs;
    std::function<FakeCall(u64)> cb;
    UNW_EXCEPTION_INFO* except_info;
    ULONG exception_handler_without_cb_offset;
    ULONG exception_handler_with_cb_offset;
};

ExceptionHandler::ExceptionHandler() = default;
ExceptionHandler::~ExceptionHandler() = default;

void ExceptionHandler::Register(BlockOfCode& code) {
    impl = std::make_unique<Impl>(code);
}

bool ExceptionHandler::SupportsFastmem() const noexcept {
    return static_cast<bool>(impl);
}

void ExceptionHandler::SetFastmemCallback(std::function<FakeCall(u64)> cb) {
    impl->SetCallback(cb);
}

}
