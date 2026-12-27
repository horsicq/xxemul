/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* A64 loads and stores that are exclusive, ordered or atomic, included by
 * xxemul_arm.c. Guest threads only change between instructions, so ordering
 * needs nothing. A store-exclusive succeeds if its address is the one reserved
 * last and the memory still holds what the load-exclusive read. */
static uint64_t xxemul_arm64_atomic_register(const xxemul *emulator, unsigned index) { return index == 31u ? UINT64_C(0) : emulator->arm.gpr[index]; }

static xxemul_status xxemul_arm64_atomic_load(xxemul *emulator, uint64_t address, unsigned size, unsigned count, uint64_t *value)
{
    uint8_t bytes[16];
    xxemul_status status = xxemul_read_memory(emulator, address, bytes, (size_t)size * count);
    unsigned i;

    value[0] = value[1] = 0u;
    if (status != XXEMUL_STATUS_OK) return status;
    for (i = 0u; i < size * count; ++i) value[i / size] |= (uint64_t)bytes[i] << (i % size * 8u);
    return status;
}

static xxemul_status xxemul_arm64_atomic_store(xxemul *emulator, uint64_t address, unsigned size, unsigned count, const uint64_t *value)
{
    uint8_t bytes[16];
    unsigned i;

    for (i = 0u; i < size * count; ++i) bytes[i] = (uint8_t)(value[i / size] >> (i % size * 8u));
    return xxemul_write_memory(emulator, address, bytes, (size_t)size * count);
}

static int64_t xxemul_arm64_atomic_signed(uint64_t value, unsigned size) { return (int64_t)xxemul_sign_extend(value, (uint8_t)size); }

/* 1 if the word is one of these instructions; its outcome is in *status. */
static int xxemul_arm64_atomic(xxemul *emulator, uint32_t word, xxemul_status *status)
{
    const unsigned t = word & 31u, n = (word >> 5u) & 31u, t2 = (word >> 10u) & 31u, s = (word >> 16u) & 31u;
    const unsigned load = (word >> 22u) & 1u, o0 = (word >> 15u) & 1u;
    unsigned size = 1u << (word >> 30u), count = 1u;
    uint64_t address, value[2], old[2];

    if (word == UINT32_C(0xd503305f) || (word & UINT32_C(0xfffff0ff)) == UINT32_C(0xd503305f)) { /* CLREX */
        emulator->arm_exclusive_size = 0u;
        *status = XXEMUL_STATUS_OK;
        return 1;
    }
    address = n == 31u ? emulator->arm.sp : emulator->arm.gpr[n];
    if ((word & UINT32_C(0x3f000000)) == UINT32_C(0x08000000)) {
        switch ((word >> 21u) & 5u) { /* o2 and o1 */
            case 1u:
                if (size < 4u) { /* CASP */
                    if (t2 != 31u || (s & 1u) || (t & 1u)) return 0;
                    size *= 4u;
                    count = 2u;
                    goto compare_and_swap;
                }
                count = 2u;
                /* fall through */
            case 0u:
                if (address % ((uint64_t)size * count) != 0u) {
                    *status = XXEMUL_STATUS_ADDRESS_FAULT;
                    return 1;
                }
                if (load) {
                    if (count == 2u && t == t2) return 0;
                    *status = xxemul_arm64_atomic_load(emulator, address, size, count, value);
                    if (*status != XXEMUL_STATUS_OK) return 1;
                    if (t != 31u) emulator->arm.gpr[t] = value[0];
                    if (count == 2u && t2 != 31u) emulator->arm.gpr[t2] = value[1];
                    emulator->arm_exclusive_address = address;
                    emulator->arm_exclusive_value[0] = value[0];
                    emulator->arm_exclusive_value[1] = value[1];
                    emulator->arm_exclusive_size = size * count;
                    return 1;
                }
                if (s != 31u && (s == t || s == n || (count == 2u && s == t2))) return 0;
                {
                    int stored = 0;
                    if (emulator->arm_exclusive_size == size * count && emulator->arm_exclusive_address == address) {
                        *status = xxemul_arm64_atomic_load(emulator, address, size, count, old);
                        if (*status != XXEMUL_STATUS_OK) return 1;
                        if (old[0] == emulator->arm_exclusive_value[0] && old[1] == emulator->arm_exclusive_value[1]) {
                            value[0] = xxemul_arm64_atomic_register(emulator, t);
                            value[1] = xxemul_arm64_atomic_register(emulator, t2);
                            *status = xxemul_arm64_atomic_store(emulator, address, size, count, value);
                            if (*status != XXEMUL_STATUS_OK) return 1;
                            stored = 1;
                        }
                    }
                    emulator->arm_exclusive_size = 0u;
                    if (s != 31u) emulator->arm.gpr[s] = !stored;
                    *status = XXEMUL_STATUS_OK;
                    return 1;
                }
            case 4u: /* LDAR, STLR, LDLAR, STLLR */
                (void)o0;
                if (load) {
                    *status = xxemul_arm64_atomic_load(emulator, address, size, 1u, value);
                    if (*status == XXEMUL_STATUS_OK && t != 31u) emulator->arm.gpr[t] = value[0];
                } else {
                    value[0] = xxemul_arm64_atomic_register(emulator, t);
                    *status = xxemul_arm64_atomic_store(emulator, address, size, 1u, value);
                }
                return 1;
            default: /* CAS */
                if (t2 != 31u) return 0;
            compare_and_swap: {
                const uint64_t mask = xxemul_mask_for_size((uint8_t)size);
                *status = xxemul_arm64_atomic_load(emulator, address, size, count, old);
                if (*status != XXEMUL_STATUS_OK) return 1;
                if (old[0] == (xxemul_arm64_atomic_register(emulator, s) & mask) &&
                    (count == 1u || old[1] == (xxemul_arm64_atomic_register(emulator, s + 1u) & mask))) {
                    value[0] = xxemul_arm64_atomic_register(emulator, t);
                    value[1] = count == 2u ? xxemul_arm64_atomic_register(emulator, t + 1u) : 0u;
                    *status = xxemul_arm64_atomic_store(emulator, address, size, count, value);
                    if (*status != XXEMUL_STATUS_OK) return 1;
                }
                if (s != 31u) emulator->arm.gpr[s] = old[0];
                if (count == 2u && s + 1u != 31u) emulator->arm.gpr[s + 1u] = old[1];
                return 1;
            }
        }
    }
    if ((word & UINT32_C(0x3f200c00)) == UINT32_C(0x38200000)) {
        const unsigned operation = (word >> 12u) & 7u;
        const uint64_t right = xxemul_arm64_atomic_register(emulator, s) & xxemul_mask_for_size((uint8_t)size);

        if (o0) {
            if (operation == 4u && s == 31u && ((word >> 22u) & 3u) == 2u) { /* LDAPR */
                *status = xxemul_arm64_atomic_load(emulator, address, size, 1u, value);
                if (*status == XXEMUL_STATUS_OK && t != 31u) emulator->arm.gpr[t] = value[0];
                return 1;
            }
            if (operation != 0u) return 0;
        }
        *status = xxemul_arm64_atomic_load(emulator, address, size, 1u, old);
        if (*status != XXEMUL_STATUS_OK) return 1;
        value[1] = 0u;
        if (o0) value[0] = right; /* SWP */
        else switch (operation) {
            case 0u: value[0] = old[0] + right; break;
            case 1u: value[0] = old[0] & ~right; break;
            case 2u: value[0] = old[0] ^ right; break;
            case 3u: value[0] = old[0] | right; break;
            case 4u: value[0] = xxemul_arm64_atomic_signed(old[0], size) >= xxemul_arm64_atomic_signed(right, size) ? old[0] : right; break;
            case 5u: value[0] = xxemul_arm64_atomic_signed(old[0], size) <= xxemul_arm64_atomic_signed(right, size) ? old[0] : right; break;
            case 6u: value[0] = old[0] >= right ? old[0] : right; break;
            default: value[0] = old[0] <= right ? old[0] : right; break;
        }
        *status = xxemul_arm64_atomic_store(emulator, address, size, 1u, value);
        if (*status == XXEMUL_STATUS_OK && t != 31u) emulator->arm.gpr[t] = old[0];
        return 1;
    }
    return 0;
}
