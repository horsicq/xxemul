/* Win32 _JUMP_BUFFER begins with six register slots and has room for six optional unwind words. */
enum {
    WIN_JUMP_ESP = 16,
    WIN_JUMP_EIP = 20,
    WIN_JUMP_REGISTRATION = 24,
    WIN_JUMP_TRY_LEVEL = 28,
    WIN_JUMP_COOKIE = 32,
    WIN_JUMP_UNWIND = 36,
    WIN_JUMP_DATA = 40,
    WIN_JUMP_SIZE = 64
};
#define WIN_JUMP_MAGIC UINT32_C(0x56433230)

static const unsigned win_jump_registers[] = {
    XXEMUL_X86_RBP, XXEMUL_X86_RBX, XXEMUL_X86_RDI, XXEMUL_X86_RSI, XXEMUL_X86_RSP
};

static xxemul_status win_setjmp3_capture(xxemul_windows *process, const uint64_t *args, uint64_t return_ip)
{
    xxemul *emulator = process->emulator;
    uint8_t jump[WIN_JUMP_SIZE] = {0};
    uint64_t registration, optional, level = UINT32_MAX;
    unsigned recorded = 0u;
    unsigned count = (uint32_t)args[1];
    if (count > 8u) count = 8u;
    if (!args[0] || !win_load(process, win_current_teb(process), 4u, &registration)) return XXEMUL_STATUS_ADDRESS_FAULT;

    for (unsigned index = 0; index < sizeof(win_jump_registers) / sizeof(*win_jump_registers); ++index)
        win_put32(jump + 4u * index, (uint32_t)emulator->x86.gpr[win_jump_registers[index]]);
    win_put32(jump + WIN_JUMP_EIP, (uint32_t)return_ip);
    win_put32(jump + WIN_JUMP_REGISTRATION, (uint32_t)registration);
    win_put32(jump + WIN_JUMP_COOKIE, WIN_JUMP_MAGIC);
    if (registration != UINT32_MAX) {
        if (count) {
            if (!win_get_arg(process, 2u, &optional)) return XXEMUL_STATUS_ADDRESS_FAULT;
            win_put32(jump + WIN_JUMP_UNWIND, (uint32_t)optional);
        }
        if (count > 1u) {
            if (!win_get_arg(process, 3u, &level)) return XXEMUL_STATUS_ADDRESS_FAULT;
            for (recorded = 0; recorded < count - 2u; ++recorded) {
                if (!win_get_arg(process, 4u + recorded, &optional)) return XXEMUL_STATUS_ADDRESS_FAULT;
                win_put32(jump + WIN_JUMP_DATA + recorded * 4u, (uint32_t)optional);
            }
        } else if (!win_load(process, registration + 12u, 4u, &level)) return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    win_put32(jump + WIN_JUMP_TRY_LEVEL, (uint32_t)level);
    if (!win_write(process, args[0], jump, WIN_JUMP_DATA + recorded * 4u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    emulator->x86.ip = return_ip;
    emulator->x86.gpr[XXEMUL_X86_RSP] += 4u;
    emulator->x86.gpr[XXEMUL_X86_RAX] = 0u;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_longjmp_read(xxemul_windows *process, uint64_t address, uint8_t *jump)
{
    uint64_t stack_low, stack_high;
    const uint64_t teb = win_current_teb(process);
    if (!address || !win_read(process, address, jump, WIN_JUMP_DATA) ||
        !win_load(process, teb + 4u, 4u, &stack_high) || !win_load(process, teb + 8u, 4u, &stack_low)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (win_le32(jump + WIN_JUMP_COOKIE) != WIN_JUMP_MAGIC) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    const uint64_t target_sp = win_le32(jump + WIN_JUMP_ESP);
    if (target_sp < stack_low || target_sp + 4u > stack_high ||
        !xxemul_windows_memory_access(process, win_le32(jump + WIN_JUMP_EIP), 1u, 8u, 1)) return XXEMUL_STATUS_ADDRESS_FAULT;
    return XXEMUL_STATUS_OK;
}

static void win_longjmp_restore(xxemul *emulator, const uint8_t *jump, uint32_t result)
{
    for (unsigned index = 0; index < sizeof(win_jump_registers) / sizeof(*win_jump_registers); ++index)
        emulator->x86.gpr[win_jump_registers[index]] = win_le32(jump + 4u * index);
    emulator->x86.gpr[XXEMUL_X86_RSP] += 4u;
    emulator->x86.gpr[XXEMUL_X86_RAX] = result ? result : 1u;
    emulator->x86.ip = win_le32(jump + WIN_JUMP_EIP);
}

static xxemul_status win_longjmp_commit(xxemul_windows *process, win_seh_frame *frame, const uint8_t *jump)
{
    if (frame->invalid_longjmp) return win_seh_terminate(process, 0xc0000029u);
    if (!win_store(process, win_current_teb(process), 4u, win_le32(jump + WIN_JUMP_REGISTRATION))) return XXEMUL_STATUS_ADDRESS_FAULT;
    win_longjmp_restore(process->emulator, jump, (uint32_t)frame->return_value);
    --process->seh_depth;
    win_seh_abandon(process);
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_longjmp_finish_unwind(xxemul_windows *process, win_seh_frame *frame)
{
    uint8_t jump[WIN_JUMP_DATA];
    xxemul *emulator = process->emulator;
    xxemul_status status = win_longjmp_read(process, frame->longjmp_buffer, jump);
    if (status != XXEMUL_STATUS_OK) return status;
    if (frame->call_kind == WIN_SEH_CALL_LONGJMP) {
        if (emulator->x86.gpr[XXEMUL_X86_RSP] != frame->call_sp + 8u) return XXEMUL_STATUS_INVALID_IMAGE;
    } else {
        const uint64_t unwind = win_le32(jump + WIN_JUMP_UNWIND);
        if (!win_store(process, win_current_teb(process), 4u, frame->registration)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (unwind) {
            const uint64_t argument = frame->longjmp_buffer;
            status = win_seh_invoke(process, frame, unwind, WIN_SEH_CALL_LONGJMP, &argument, 1u);
            if (status == XXEMUL_STATUS_OK) emulator->x86.gpr[XXEMUL_X86_RBP] = win_le32(jump);
            return status;
        }
    }
    return win_longjmp_commit(process, frame, jump);
}

enum { WIN_JUMP64_SIZE = 256, WIN_JUMP64_RSP = 16, WIN_JUMP64_RIP = 80 };
static const unsigned win_jump64_registers[] = {
    XXEMUL_X86_RBX, XXEMUL_X86_RSP, XXEMUL_X86_RBP, XXEMUL_X86_RSI, XXEMUL_X86_RDI,
    XXEMUL_X86_R12, XXEMUL_X86_R13, XXEMUL_X86_R14, XXEMUL_X86_R15
};

static xxemul_status win_setjmp64_capture(xxemul_windows *process, const uint64_t *args, const xxemul_x86_state *caller)
{
    xxemul *emulator = process->emulator;
    uint8_t jump[WIN_JUMP64_SIZE] = {0};
    win_put64(jump, args[1]);
    for (unsigned i = 0u; i < sizeof(win_jump64_registers) / sizeof(*win_jump64_registers); ++i)
        win_put64(jump + 8u + i * 8u, caller->gpr[win_jump64_registers[i]]);
    win_put64(jump + WIN_JUMP64_RIP, caller->ip);
    win_put32(jump + 88u, emulator->x86_mxcsr);
    win_put16(jump + 92u, emulator->x87_control);
    memcpy(jump + 96u, caller->xmm[6], 160u);
    if (!args[0] || !win_write(process, args[0], jump, sizeof(jump))) return XXEMUL_STATUS_ADDRESS_FAULT;
    emulator->x86 = *caller;
    emulator->x86.gpr[XXEMUL_X86_RAX] = 0u;
    return XXEMUL_STATUS_OK;
}

static void win_longjmp64_restore(xxemul *emulator, const uint8_t *jump, uint32_t result)
{
    for (unsigned i = 0u; i < sizeof(win_jump64_registers) / sizeof(*win_jump64_registers); ++i)
        emulator->x86.gpr[win_jump64_registers[i]] = win_le64(jump + 8u + i * 8u);
    emulator->x86.ip = win_le64(jump + WIN_JUMP64_RIP);
    emulator->x86.gpr[XXEMUL_X86_RAX] = result ? result : 1u;
    emulator->x86_mxcsr = win_le32(jump + 88u);
    emulator->x87_control = win_le16(jump + 92u);
    memcpy(emulator->x86.xmm[6], jump + 96u, 160u);
}
