/* Microsoft setjmp.h layouts. The compiler supplies the incoming stack
 * pointer in the hidden second argument when it needs a table unwind. */
enum {
    WIN_JUMP_ARM_SP = 36, WIN_JUMP_ARM_PC = 40, WIN_JUMP_ARM_FPSCR = 44, WIN_JUMP_ARM_D = 48, WIN_JUMP_ARM_SIZE = 112,
    WIN_JUMP_ARM64_LR = 104, WIN_JUMP_ARM64_SP = 112, WIN_JUMP_ARM64_FPCR = 120, WIN_JUMP_ARM64_FPSR = 124,
    WIN_JUMP_ARM64_D = 128, WIN_JUMP_ARM64_SIZE = 192
};

static xxemul_status win_arm_setjmp(xxemul_windows *process, const uint64_t *args, uint64_t return_ip)
{
    xxemul *e = process->emulator;
    const uint8_t width = win_word_size(e);
    uint8_t jump[WIN_JUMP_ARM64_SIZE] = {0};
    unsigned d_offset, size;
    if (width == 8u) {
        win_put64(jump, args[1]);
        for (unsigned i = 0u; i < 11u; ++i) win_put64(jump + 16u + i * 8u, e->arm.gpr[19u + i]);
        win_put64(jump + WIN_JUMP_ARM64_LR, return_ip);
        win_put64(jump + WIN_JUMP_ARM64_SP, e->arm.sp);
        win_put32(jump + WIN_JUMP_ARM64_FPCR, e->arm.fpcr);
        win_put32(jump + WIN_JUMP_ARM64_FPSR, e->arm.fpsr);
        d_offset = WIN_JUMP_ARM64_D;
        size = WIN_JUMP_ARM64_SIZE;
    } else {
        win_put32(jump, (uint32_t)args[1]);
        for (unsigned i = 0u; i < 8u; ++i) win_put32(jump + 4u + i * 4u, (uint32_t)e->arm.gpr[4u + i]);
        win_put32(jump + WIN_JUMP_ARM_SP, (uint32_t)e->arm.sp);
        win_put32(jump + WIN_JUMP_ARM_PC, (uint32_t)return_ip);
        win_put32(jump + WIN_JUMP_ARM_FPSCR, e->arm.fpcr | e->arm.fpsr);
        d_offset = WIN_JUMP_ARM_D;
        size = WIN_JUMP_ARM_SIZE;
    }
    for (unsigned i = 0u; i < 8u; ++i) memcpy(jump + d_offset + i * 8u, e->arm.v[8u + i], 8u);
    if (!args[0] || !win_write(process, args[0], jump, size)) return XXEMUL_STATUS_ADDRESS_FAULT;
    e->arm.gpr[0] = 0u;
    win_arm_branch(e, return_ip);
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_arm_jump_read(xxemul_windows *process, uint64_t address, uint8_t *jump, uint64_t *frame, uint64_t *ip, uint64_t *sp)
{
    const uint8_t width = win_word_size(process->emulator);
    const uint64_t teb = win_current_teb(process);
    uint64_t low, high;
    if (!address || !win_read(process, address, jump, width == 8u ? WIN_JUMP_ARM64_SIZE : WIN_JUMP_ARM_SIZE) ||
        !win_load(process, teb + width, width, &high) || !win_load(process, teb + width * 2u, width, &low))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    *frame = width == 8u ? win_le64(jump) : win_le32(jump);
    *ip = width == 8u ? win_le64(jump + WIN_JUMP_ARM64_LR) : win_le32(jump + WIN_JUMP_ARM_PC);
    *sp = width == 8u ? win_le64(jump + WIN_JUMP_ARM64_SP) : win_le32(jump + WIN_JUMP_ARM_SP);
    if (*sp < low || *sp > high || (*frame && (*frame < *sp || *frame > high)) ||
        (*sp & (width * 2u - 1u)) || (*frame & (width * 2u - 1u)) || !win_arm_valid_target(process, *ip))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    return XXEMUL_STATUS_OK;
}

static void win_arm_jump_restore(xxemul_windows *process, const uint8_t *jump, uint64_t ip, uint64_t sp, uint32_t result)
{
    xxemul *e = process->emulator;
    unsigned d_offset;
    if (win_word_size(e) == 8u) {
        for (unsigned i = 0u; i < 11u; ++i) e->arm.gpr[19u + i] = win_le64(jump + 16u + i * 8u);
        e->arm.gpr[30] = ip;
        e->arm.fpcr = win_le32(jump + WIN_JUMP_ARM64_FPCR);
        e->arm.fpsr = win_le32(jump + WIN_JUMP_ARM64_FPSR);
        d_offset = WIN_JUMP_ARM64_D;
    } else {
        for (unsigned i = 0u; i < 8u; ++i) e->arm.gpr[4u + i] = win_le32(jump + 4u + i * 4u);
        e->arm.gpr[14] = ip;
        const uint32_t fpscr = win_le32(jump + WIN_JUMP_ARM_FPSCR);
        e->arm.fpcr = fpscr & UINT32_C(0x07c09f00);
        e->arm.fpsr = fpscr & UINT32_C(0xf80000ff);
        d_offset = WIN_JUMP_ARM_D;
    }
    for (unsigned i = 0u; i < 8u; ++i) memcpy(e->arm.v[8u + i], jump + d_offset + i * 8u, 8u);
    e->arm.sp = sp;
    e->arm.gpr[0] = result ? result : 1u;
    win_arm_branch(e, ip);
    win_seh_abandon(process);
}

static xxemul_status win_arm_jump_finish_unwind(xxemul_windows *process, const win_seh_frame *unwind)
{
    uint8_t jump[WIN_JUMP_ARM64_SIZE];
    uint64_t frame, ip, sp;
    xxemul_status status = win_arm_jump_read(process, unwind->longjmp_buffer, jump, &frame, &ip, &sp);
    if (status != XXEMUL_STATUS_OK) return status;
    if (frame != unwind->target_frame || ip != unwind->target_ip) return XXEMUL_STATUS_INVALID_IMAGE;
    --process->seh_depth;
    win_arm_jump_restore(process, jump, ip, sp, (uint32_t)unwind->return_value);
    return XXEMUL_STATUS_OK;
}
