/* Copyright (c) 2026 hors<horsicq@gmail.com> */

enum {
    ARM_STRUCT_LOAD = 1u, ARM_STRUCT_QUAD = 2u, ARM_STRUCT_POST = 4u,
    ARM_STRUCT_LANE = 8u, ARM_STRUCT_REPLICATE = 16u
};

static void xxemul_arm_set_vector(xxemul_arm_block_op *op, const arm_vec_op *vector)
{
    op->immediate = vector->immediate;
    op->d = vector->d;
    op->n = vector->n;
    op->m = vector->m;
    op->aux = vector->aux;
    op->size = vector->size;
    op->flags = vector->flags;
    op->condition = vector->kind;
}

/* The block stores the element width, register layout, lane offset and
 * transfer length. Every access must fit one ordinary mapping before a
 * register or guest byte is changed. */
static void xxemul_arm_set_structure(xxemul_arm_block_op *op, unsigned flags, unsigned size,
                                     unsigned repeats, unsigned elements, unsigned stride, unsigned index)
{
    const unsigned total = flags & ARM_STRUCT_QUAD ? 16u : 8u;
    const unsigned bytes = elements * ((flags & (ARM_STRUCT_LANE | ARM_STRUCT_REPLICATE)) ? size : repeats * total);
    op->flags = (uint8_t)flags;
    op->aux = (uint8_t)bytes;
    op->immediate = size | (uint64_t)repeats << 8u | (uint64_t)elements << 16u |
                    (uint64_t)stride << 24u | (uint64_t)index << 32u;
}

static int xxemul_arm64_decode_structure(xxemul_arm_block_op *op, uint32_t w)
{
    unsigned flags = (w & 0x00400000u ? ARM_STRUCT_LOAD : 0u) |
                     (w & 0x00800000u ? ARM_STRUCT_POST : 0u) |
                     (w & 0x40000000u ? ARM_STRUCT_QUAD : 0u);
    unsigned size = 1u << (w >> 10u & 3u);
    if (!(w & 0x01000000u)) {
        static const uint8_t layout[11][2] = {{1, 4}, {0, 0}, {4, 1}, {0, 0}, {1, 3}, {0, 0},
                                             {3, 1}, {1, 1}, {1, 2}, {0, 0}, {2, 1}};
        const unsigned type = w >> 12u & 15u;
        if (type > 10u || !layout[type][0] || (w & 0x00200000u)) return 0;
        xxemul_arm_set_structure(op, flags, size, layout[type][0], layout[type][1], 1u, 0u);
    } else {
        const unsigned type = w >> 13u & 7u, scale = type >> 1u;
        const unsigned elements = ((type & 1u) << 1u | (w >> 21u & 1u)) + 1u;
        unsigned index = 0u;
        if (scale == 3u) {
            if (!(flags & ARM_STRUCT_LOAD)) return 0;
            flags |= ARM_STRUCT_REPLICATE;
        } else {
            flags |= ARM_STRUCT_LANE;
            size = scale == 2u && (w & 0x400u) ? 8u : 1u << scale;
            index = (((w >> 30u & 1u) << 3u) | (w >> 10u & 7u)) & ~(size - 1u);
        }
        xxemul_arm_set_structure(op, flags, size, 1u, elements, 1u, index);
    }
    return 1;
}

static int xxemul_arm32_decode_structure(xxemul_arm_block_op *op, uint32_t w)
{
    const unsigned rn = w >> 16u & 15u, rm = w & 15u;
    const unsigned vd = (w >> 22u & 1u) * 16u + (w >> 12u & 15u), type = w >> 8u & 15u;
    unsigned flags = (w & 0x00200000u ? ARM_STRUCT_LOAD : 0u) | (rm != 15u ? ARM_STRUCT_POST : 0u);
    if (rn == 15u) return 0;
    if (!(w & 0x00800000u)) {
        static const uint8_t layout[11][3] = {{1, 4, 1}, {1, 4, 2}, {4, 1, 1}, {2, 2, 2}, {1, 3, 1}, {1, 3, 2},
                                              {3, 1, 1}, {1, 1, 1}, {1, 2, 1}, {1, 2, 2}, {2, 1, 1}};
        const unsigned size = 1u << (w >> 6u & 3u);
        if (type > 10u) return 0;
        const unsigned repeats = layout[type][0], elements = layout[type][1], stride = layout[type][2];
        if (vd + repeats + (elements - 1u) * stride > 32u || (size == 8u && elements > 1u)) return 0;
        xxemul_arm_set_structure(op, flags, size, repeats, elements, stride, 0u);
    } else {
        const unsigned scale = w >> 10u & 3u, elements = (type & 3u) + 1u;
        const unsigned size = 1u << (scale == 3u ? (w >> 6u & 3u) : scale);
        const unsigned index = (w >> (5u + scale) & (7u >> scale)) * size;
        const unsigned stride = scale == 3u ? 1u + (w >> 5u & 1u) :
                                scale && (w >> (4u + scale) & 1u) ? 2u : 1u;
        const unsigned repeats = scale == 3u && elements == 1u ? stride : 1u;
        if (size == 8u || (scale == 3u && !(flags & ARM_STRUCT_LOAD)) ||
            vd + repeats + (elements - 1u) * stride > 32u) return 0;
        flags |= scale == 3u ? ARM_STRUCT_REPLICATE : ARM_STRUCT_LANE;
        xxemul_arm_set_structure(op, flags, size, repeats, elements, stride, index);
    }
    op->d = (uint8_t)vd;
    op->n = (uint8_t)rn;
    op->m = (uint8_t)rm;
    return 1;
}

static XXEMUL_ARM_NOINLINE int xxemul_arm_structure(xxemul *e, xxemul_arm64_view *view,
                                                   const xxemul_arm_block_op *op, int a64)
{
    const unsigned flags = op->flags, bytes = op->aux;
    const int load = (flags & ARM_STRUCT_LOAD) != 0u;
    const unsigned total = flags & ARM_STRUCT_QUAD ? 16u : 8u, reg_size = a64 ? 16u : 8u;
    const unsigned sp = a64 ? 31u : 13u;
    const uint64_t base = op->n == sp ? e->arm.sp : e->arm.gpr[op->n];
    const uint64_t address = a64 ? base : (uint32_t)base;
    const unsigned size = (unsigned)op->immediate & 255u;
    const unsigned repeats = (unsigned)(op->immediate >> 8u) & 255u;
    const unsigned elements = (unsigned)(op->immediate >> 16u) & 255u;
    const unsigned stride = (unsigned)(op->immediate >> 24u) & 255u;
    const unsigned index = (unsigned)(op->immediate >> 32u);
    uint8_t *const regs = (uint8_t *)(void *)&e->arm.v;
    uint8_t *data;
    if (address > (a64 ? UINT64_MAX : UINT32_MAX) - (bytes - 1u)) return 0;
    data = xxemul_arm64_data(e, view, address, bytes, !load);
    if (data == NULL) return 0;
    if (flags & ARM_STRUCT_LANE) {
        for (unsigned k = 0; k < elements; ++k) {
            uint8_t *v = regs + ((op->d + k * stride) & 31u) * reg_size + index;
            if (load) memcpy(v, data + k * size, size);
            else memcpy(data + k * size, v, size);
        }
    } else if (flags & ARM_STRUCT_REPLICATE) {
        for (unsigned k = 0; k < elements; ++k) {
            for (unsigned r = 0; r < repeats; ++r) {
                uint8_t *v = regs + ((op->d + r + k * stride) & 31u) * reg_size;
                for (unsigned i = 0; i < total; i += size) memcpy(v + i, data + k * size, size);
                if (total < reg_size) memset(v + total, 0, reg_size - total);
            }
        }
    } else if (elements == 1u && total == reg_size && op->d + repeats <= 32u) {
        uint8_t *v = regs + op->d * reg_size;
        if (load) memcpy(v, data, bytes);
        else memcpy(data, v, bytes);
    } else {
        for (unsigned r = 0; r < repeats; ++r) {
            for (unsigned i = 0; i < total; i += size) {
                for (unsigned k = 0; k < elements; ++k) {
                    uint8_t *v = regs + ((op->d + r + k * stride) & 31u) * reg_size + i;
                    uint8_t *mem = data + r * total * elements + i * elements + k * size;
                    if (load) memcpy(v, mem, size);
                    else memcpy(mem, v, size);
                }
            }
            if (load && total < reg_size)
                for (unsigned k = 0; k < elements; ++k)
                    memset(regs + ((op->d + r + k * stride) & 31u) * reg_size + total, 0, reg_size - total);
        }
    }
    if (flags & ARM_STRUCT_POST) {
        const uint64_t offset = op->m == (a64 ? 31u : 13u) ? bytes : e->arm.gpr[op->m];
        const uint64_t next = base + offset;
        if (op->n == sp) e->arm.sp = a64 ? next : (uint32_t)next;
        else e->arm.gpr[op->n] = a64 ? next : (uint32_t)next;
    }
    if (!load) xxemul_arm_block_written(view, data, bytes);
    return 1;
}
