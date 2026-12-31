#define WIN_LOCALE_RANGE (UINT64_C(256) << 20u)
/* MSVC xlocale stores the facet vptr and a 32-bit reference count first.
 * _Locimp then stores its vector, count, category mask, transparent flag
 * and _Yarn (a pointer followed by the inline empty terminator). */
static unsigned win_locale_name_offset(unsigned width)
{
    return 4u * width + 8u;
}

static uint64_t win_locale_classic(xxemul_windows *process, const char *module)
{
    const win_module *mapped = win_find_module(process, module, 0);
    return mapped ? mapped->base + WIN_MSVCP_DATA_RVA + WIN_LOC_CLASSIC_IMP : 0u;
}

static int win_locale_lookup_facet(xxemul_windows *process, uint64_t data, uint64_t impl, unsigned id_offset,
                                   uint64_t *facet)
{
    const uint8_t word = win_word_size(process->emulator);
    uint64_t id, vector, count;
    *facet = 0u;
    if (!win_load(process, data + id_offset, word, &id) ||
        !win_load(process, impl + 2u * word, word, &vector) ||
        !win_load(process, impl + 3u * word, word, &count)) return 0;
    return id >= count || win_load(process, vector + id * word, word, facet);
}

static int win_locale_facet(xxemul_windows *process, uint64_t object, uint64_t vtable, uint64_t refs)
{
    const uint8_t width = win_word_size(process->emulator);
    return win_store(process, object, width, vtable) && win_store(process, object + width, 4u, refs);
}

static int win_locale_ref(xxemul_windows *process, uint64_t object, int change, uint64_t *refs)
{
    const uint64_t address = object + win_word_size(process->emulator);
    if (!win_load(process, address, 4u, refs)) return 0;
    *refs = (uint32_t)(*refs + (uint32_t)change);
    return win_store(process, address, 4u, *refs);
}

static int win_locale_imp(xxemul_windows *process, uint64_t data, uint64_t object,
                          uint64_t vector, uint64_t count, unsigned category, int transparent)
{
    const uint8_t width = win_word_size(process->emulator);
    const unsigned name = win_locale_name_offset(width);
    uint8_t bytes[56] = {0};
    return win_write(process, object, bytes, name + 2u * width) &&
           win_locale_facet(process, object, data + WIN_LOC_IMP_VTABLE, 1u) &&
           win_store(process, object + 2u * width, width, vector) &&
           win_store(process, object + 3u * width, width, count) &&
           win_store(process, object + 4u * width, 4u, category) &&
           win_store(process, object + 4u * width + 4u, 1u, (unsigned)transparent);
}

static int win_locale_ctype(xxemul_windows *process, uint64_t data, uint64_t object,
                            int wide, uint64_t refs, uint64_t table, uint32_t delete_table)
{
    const uint8_t width = win_word_size(process->emulator);
    const uint64_t vector = object + 2u * width;
    const uint64_t conversion = vector + 4u * width;
    uint8_t zero[76] = {0};
    if (!win_write(process, vector, zero, 4u * width + (wide ? 44u : 0u)) ||
        !win_locale_facet(process, object, data + (wide ? WIN_LOC_WCHAR_VTABLE : WIN_LOC_CHAR_VTABLE), refs) ||
        !win_store(process, vector, 4u, 1252u) ||
        !win_store(process, vector + width, width, table) ||
        !win_store(process, vector + 2u * width, 4u, delete_table)) return 0;
    return !wide || (win_store(process, conversion + 4u, 4u, 1u) &&
                     win_store(process, conversion + 8u, 4u, 1u));
}

static int win_locale_vtable(xxemul_windows *process, const win_module *module,
                             uint64_t vtable, const char *const *names, size_t count)
{
    const uint8_t width = win_word_size(process->emulator);
    for (size_t i = 0u; i < count; ++i) {
        const uint64_t target = win_resolve(process, module->name, names[i]);
        if (!target || !win_store(process, vtable + i * width, width, target)) return 0;
    }
    return 1;
}

static int win_locale_numpunct(xxemul_windows *process, uint64_t data, unsigned offset, int wide,
                               uint16_t decimal, uint16_t thousands)
{
    const uint8_t width = win_word_size(process->emulator), unit = wide ? 2u : 1u;
    const uint64_t object = data + offset;
    const uint64_t group_ptr = thousands ? object + 6u * width : data + WIN_LOC_CNAME + 1u;
    if (thousands && (!win_store(process, object + 6u * width, 1u, 3u) || !win_store(process, object + 6u * width + 1u, 1u, 0u)))
        return 0;
    return win_locale_facet(process, object, data + (wide ? WIN_LOC_WNUM_TABLE : WIN_LOC_NUM_TABLE), 1u) &&
           win_store(process, object + 2u * width, width, group_ptr) &&
           win_store(process, object + 3u * width, unit, decimal) &&
           win_store(process, object + 3u * width + unit, unit, thousands) &&
           win_store(process, object + 4u * width, width, data + (wide ? WIN_LOC_WFALSE : WIN_LOC_FALSE_TEXT)) &&
           win_store(process, object + 5u * width, width, data + (wide ? WIN_LOC_WTRUE : WIN_LOC_TRUE_TEXT));
}

static int win_locale_init(xxemul_windows *process, const win_module *module)
{
    /* MSVC puts the range overload ahead of the scalar in each virtual pair. */
    static const char *const narrow[] = {
        "__xxemul_CtypeLowerRange", "__xxemul_CtypeLower", "__xxemul_CtypeUpperRange", "__xxemul_CtypeUpper",
        "__xxemul_CtypeWidenRange", "__xxemul_CtypeWiden", "__xxemul_CtypeNarrowRange", "__xxemul_CtypeNarrow"
    };
    static const char *const wide[] = {
        "__xxemul_CtypeWIsRange", "__xxemul_CtypeWIs", "__xxemul_CtypeWScanIs", "__xxemul_CtypeWScanNot",
        "__xxemul_CtypeWLowerRange", "__xxemul_CtypeWLower", "__xxemul_CtypeWUpperRange", "__xxemul_CtypeWUpper",
        "__xxemul_CtypeWWidenRange", "__xxemul_CtypeWWiden", "__xxemul_CtypeWNarrowRange", "__xxemul_CtypeWNarrow"
    };
    static const char *const collate[] = {"__xxemul_CollateCompare", "__xxemul_CollateTransform", "__xxemul_CollateHash"};
    static const char *const wcollate[] = {"__xxemul_CollateWCompare", "__xxemul_CollateWTransform", "__xxemul_CollateWHash"};
    static const char *const punct[] = {"__xxemul_NumpunctDecimal", "__xxemul_NumpunctThousands", "__xxemul_NumpunctGrouping",
        "__xxemul_NumpunctFalse", "__xxemul_NumpunctTrue"};
    static const char *const wpunct[] = {"__xxemul_NumpunctWDecimal", "__xxemul_NumpunctWThousands", "__xxemul_NumpunctGrouping",
        "__xxemul_NumpunctWFalse", "__xxemul_NumpunctWTrue"};
    static const char *const category[] = {"__xxemul_FacetDelete", "__xxemul_IostreamCategoryName", "__xxemul_IostreamCategoryMessage",
        "__xxemul_IostreamCategoryCondition", "__xxemul_IostreamCategoryEquivalent", "__xxemul_IostreamCategoryEquivalentCode"};
    static const char *const codecvt[] = {"__xxemul_CodecvtAlways", "__xxemul_CodecvtMax", "__xxemul_CodecvtEncoding",
        "__xxemul_CodecvtIn", "__xxemul_CodecvtOut", "__xxemul_CodecvtUnshift", "__xxemul_CodecvtLength"};
    static const char *const wcodecvt[] = {"__xxemul_WCodecvtAlways", "__xxemul_WCodecvtMax", "__xxemul_CodecvtEncoding",
        "__xxemul_WCodecvtIn", "__xxemul_WCodecvtOut", "__xxemul_CodecvtUnshift", "__xxemul_WCodecvtLength"};
    static const struct { unsigned cell, id, debug_id, object; } facets[] = {
        {WIN_LOC_ID_CTYPE, 1u, 4u, WIN_LOC_CLASSIC_CHAR}, {WIN_LOC_ID_WCTYPE, 3u, 5u, WIN_LOC_CLASSIC_WCHAR},
        {WIN_LOC_ID_COLLATE, 4u, 6u, WIN_LOC_CLASSIC_COLLATE}, {WIN_LOC_ID_WCOLLATE, 5u, 7u, WIN_LOC_CLASSIC_WCOLLATE},
        {WIN_LOC_ID_WNUMPUNCT, 6u, 8u, WIN_LOC_WNUM_PUNCT}, {WIN_LOC_ID_NUMPUNCT, 7u, 9u, WIN_LOC_NUM_PUNCT},
        {WIN_LOC_ID_CODECVT, 8u, 10u, WIN_LOC_CODECVT_OBJECT},
        {WIN_LOC_ID_TIME_PUT, 11u, 11u, WIN_LOC_TIME_PUT_FACET},
        {WIN_LOC_ID_WTIME_PUT, 12u, 12u, WIN_LOC_WTIME_PUT_FACET},
        {WIN_LOC_ID_TIME_GET, 13u, 13u, WIN_LOC_TIME_GET_FACET},
        {WIN_LOC_ID_WTIME_GET, 14u, 14u, WIN_LOC_WTIME_GET_FACET},
        {WIN_LOC_ID_WCODECVT, 15u, 15u, WIN_LOC_WCODECVT_OBJECT}
    };
    static const struct { unsigned offset; const char *destroy; } tables[] = {
        {WIN_LOC_FACET_VTABLE, "__xxemul_FacetDelete"}, {WIN_LOC_IMP_VTABLE, "__xxemul_LocimpDelete"},
        {WIN_LOC_CHAR_VTABLE, "__xxemul_CtypeDelete"}, {WIN_LOC_WCHAR_VTABLE, "__xxemul_CtypeWDelete"},
        {WIN_LOC_COLLATE_VTABLE, "__xxemul_FacetDelete"}, {WIN_LOC_WCOLLATE_VTABLE, "__xxemul_FacetDelete"},
        {WIN_LOC_NUM_TABLE, "__xxemul_FacetDelete"}, {WIN_LOC_WNUM_TABLE, "__xxemul_FacetDelete"},
        {WIN_LOC_CODECVT_TABLE, "__xxemul_FacetDelete"}, {WIN_LOC_WCODECVT_TABLE, "__xxemul_FacetDelete"}
    };
    const uint8_t width = win_word_size(process->emulator);
    const int is64 = width == 8u;
    const int debug = win_equal(module->name, "msvcp140d.dll");
    const uint64_t data = module->base + WIN_MSVCP_DATA_RVA;
    const uint64_t impl = data + WIN_LOC_CLASSIC_IMP, vector = data + WIN_LOC_CLASSIC_VECTOR;
    const uint64_t ctype_table = data + 0x600u;
    uint64_t refs;
    uint8_t masks[512];
    for (unsigned i = 0u; i < 256u; ++i)
        win_put16(masks + i * 2u, (uint16_t)(win_crt_ctype_flags((int)i, 0) & 0x00ffu));
    if (!win_write(process, data + WIN_LOC_CNAME, "C\0*\0true\0false", 15u) ||
        !win_crt_time_write_names(process, data + WIN_LOC_DAYS_TEXT, win_crt_time_days, sizeof(win_crt_time_days), 1u) ||
        !win_crt_time_write_names(process, data + WIN_LOC_MONTHS_TEXT, win_crt_time_months, sizeof(win_crt_time_months), 1u) ||
        !win_crt_time_write_names(process, data + WIN_LOC_WDAYS_TEXT, win_crt_time_days, sizeof(win_crt_time_days), 2u) ||
        !win_crt_time_write_names(process, data + WIN_LOC_WMONTHS_TEXT, win_crt_time_months, sizeof(win_crt_time_months), 2u) ||
        !win_write(process, data + WIN_LOC_WFALSE, "f\0a\0l\0s\0e\0\0", 12u) ||
        !win_write(process, data + WIN_LOC_WTRUE, "t\0r\0u\0e\0\0", 10u) ||
        !win_write(process, ctype_table, masks, sizeof(masks)) ||
        !win_store(process, data + WIN_LOC_ID_COUNT, 4u, WIN_LOC_FACET_COUNT - 1u)) return 0;
    for (size_t i = 0u; i < sizeof(facets) / sizeof(*facets); ++i) {
        const unsigned id = debug ? facets[i].debug_id : facets[i].id;
        const int narrow_punct = facets[i].cell == WIN_LOC_ID_NUMPUNCT;
        const int wide_punct = facets[i].cell == WIN_LOC_ID_WNUMPUNCT;
        const unsigned us = narrow_punct ? WIN_LOC_US_NUM_PUNCT : wide_punct ? WIN_LOC_US_WNUM_PUNCT : facets[i].object;
        const unsigned de = narrow_punct ? WIN_LOC_DE_NUM_PUNCT : wide_punct ? WIN_LOC_DE_WNUM_PUNCT : facets[i].object;
        if (!win_store(process, data + facets[i].cell, width, id) ||
            !win_store(process, vector + id * width, width, data + facets[i].object) ||
            !win_store(process, data + WIN_LOC_US_VECTOR + id * width, width, data + us) ||
            !win_store(process, data + WIN_LOC_DE_VECTOR + id * width, width, data + de)) return 0;
    }
    for (size_t i = 0u; i < sizeof(tables) / sizeof(*tables); ++i) {
        const char *const names[] = {tables[i].destroy,
            is64 ? "?_Incref@facet@locale@std@@UEAAXXZ" : "?_Incref@facet@locale@std@@UAEXXZ",
            is64 ? "?_Decref@facet@locale@std@@UEAAPEAV_Facet_base@3@XZ" : "?_Decref@facet@locale@std@@UAEPAV_Facet_base@3@XZ"};
        if (!win_locale_vtable(process, module, data + tables[i].offset, names, 3u)) return 0;
    }
    return win_locale_vtable(process, module, data + WIN_LOC_CHAR_VTABLE + 3u * width, narrow, 8u) &&
           win_locale_vtable(process, module, data + WIN_LOC_WCHAR_VTABLE + 3u * width, wide, 12u) &&
           win_locale_vtable(process, module, data + WIN_LOC_COLLATE_VTABLE + 3u * width, collate, 3u) &&
           win_locale_vtable(process, module, data + WIN_LOC_WCOLLATE_VTABLE + 3u * width, wcollate, 3u) &&
           win_locale_vtable(process, module, data + WIN_LOC_NUM_TABLE + 3u * width, punct, 5u) &&
           win_locale_vtable(process, module, data + WIN_LOC_WNUM_TABLE + 3u * width, wpunct, 5u) &&
           win_locale_vtable(process, module, data + WIN_LOC_CODECVT_TABLE + 3u * width, codecvt, 7u) &&
           win_locale_vtable(process, module, data + WIN_LOC_WCODECVT_TABLE + 3u * width, wcodecvt, 7u) &&
           win_locale_facet(process, data + WIN_LOC_CODECVT_OBJECT, data + WIN_LOC_CODECVT_TABLE, 1u) &&
           win_locale_facet(process, data + WIN_LOC_WCODECVT_OBJECT, data + WIN_LOC_WCODECVT_TABLE, 1u) &&
           win_locale_facet(process, data + WIN_LOC_TIME_PUT_FACET, data + WIN_LOC_FACET_VTABLE, 1u) &&
           win_locale_facet(process, data + WIN_LOC_WTIME_PUT_FACET, data + WIN_LOC_FACET_VTABLE, 1u) &&
           win_locale_facet(process, data + WIN_LOC_TIME_GET_FACET, data + WIN_LOC_FACET_VTABLE, 1u) &&
           win_locale_facet(process, data + WIN_LOC_WTIME_GET_FACET, data + WIN_LOC_FACET_VTABLE, 1u) &&
           win_locale_numpunct(process, data, WIN_LOC_NUM_PUNCT, 0, '.', 0u) &&
           win_locale_numpunct(process, data, WIN_LOC_WNUM_PUNCT, 1, '.', 0u) &&
           win_locale_numpunct(process, data, WIN_LOC_US_NUM_PUNCT, 0, '.', ',') &&
           win_locale_numpunct(process, data, WIN_LOC_US_WNUM_PUNCT, 1, '.', ',') &&
           win_locale_numpunct(process, data, WIN_LOC_DE_NUM_PUNCT, 0, ',', '.') &&
           win_locale_numpunct(process, data, WIN_LOC_DE_WNUM_PUNCT, 1, ',', '.') &&
           win_locale_vtable(process, module, data + WIN_LOC_IO_CATEGORY_TABLE, category, 6u) &&
           win_store(process, data + WIN_LOC_IO_CATEGORY, width, data + WIN_LOC_IO_CATEGORY_TABLE) &&
           win_store(process, data + WIN_LOC_IO_CATEGORY + width, width, 5u) &&
           win_write(process, data + WIN_LOC_IO_NAME_TEXT, "iostream", sizeof("iostream")) &&
           win_write(process, data + WIN_LOC_IO_ERROR_TEXT, "iostream stream error", sizeof("iostream stream error")) &&
           win_locale_ctype(process, data, data + WIN_LOC_CLASSIC_CHAR, 0, 1u, ctype_table, 0u) &&
           win_locale_ctype(process, data, data + WIN_LOC_CLASSIC_WCHAR, 1, 1u, ctype_table, 0u) &&
           win_locale_facet(process, data + WIN_LOC_CLASSIC_COLLATE, data + WIN_LOC_COLLATE_VTABLE, 1u) &&
           win_locale_facet(process, data + WIN_LOC_CLASSIC_WCOLLATE, data + WIN_LOC_WCOLLATE_VTABLE, 1u) &&
           win_locale_imp(process, data, impl, vector, WIN_LOC_FACET_COUNT, 63u, 0) &&
           win_store(process, impl + win_locale_name_offset(width), width, data + WIN_LOC_CNAME) &&
           win_store(process, data + WIN_LOC_CLASSIC_OBJECT + width, width, impl) &&
           win_locale_ref(process, impl, 1, &refs) &&
           win_store(process, data + WIN_LOC_GLOBAL_IMP, width, impl);
}

static int win_locale_mask(xxemul_windows *process, uint64_t facet, int wide, uint64_t ch, uint64_t *mask)
{
    const uint8_t width = win_word_size(process->emulator);
    uint64_t table;
    if (wide) {
        *mask = win_character_type(1u, (uint16_t)ch, 1);
        return 1;
    }
    return win_load(process, facet + 3u * width, width, &table) &&
           win_load(process, table + 2u * (uint8_t)ch, 2u, mask);
}

static uint64_t win_locale_convert(unsigned op, uint64_t ch, uint64_t fallback)
{
    switch (op) {
        case WIN_LOC_LOWER: return ch >= 'A' && ch <= 'Z' ? ch + ('a' - 'A') : ch;
        case WIN_LOC_UPPER: return ch >= 'a' && ch <= 'z' ? ch - ('a' - 'A') : ch;
        case WIN_LOC_NARROW: return ch <= 255u ? ch : (uint8_t)fallback;
        default: return ch;
    }
}

static xxemul_status win_locale_ctype_call(xxemul_windows *process, uint64_t facet, unsigned op,
                                          int wide, const uint64_t *arg, uint64_t *result)
{
    const uint8_t unit = wide ? 2u : 1u;
    uint64_t value;
    if (op == WIN_LOC_IS) {
        if (!win_locale_mask(process, facet, wide, arg[1], &value)) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = !!(value & (uint16_t)arg[0]);
        return XXEMUL_STATUS_OK;
    }
    if (op == WIN_LOC_LOWER || op == WIN_LOC_UPPER || op == WIN_LOC_WIDEN || op == WIN_LOC_NARROW) {
        *result = win_locale_convert(op, wide && op != WIN_LOC_WIDEN ? (uint16_t)arg[0] : (uint8_t)arg[0],
                                     op == WIN_LOC_NARROW ? arg[1] : 0u);
        return XXEMUL_STATUS_OK;
    }
    if (op == WIN_LOC_SCAN_IS || op == WIN_LOC_SCAN_NOT) {
        if (arg[2] < arg[1] || arg[2] - arg[1] > WIN_LOCALE_RANGE || (arg[2] - arg[1]) % unit)
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        for (*result = arg[1]; *result < arg[2]; *result += unit) {
            uint64_t ch;
            if (!win_load(process, *result, unit, &ch) || !win_locale_mask(process, facet, wide, ch, &value))
                return XXEMUL_STATUS_ADDRESS_FAULT;
            if (!!(value & (uint16_t)arg[0]) == (op == WIN_LOC_SCAN_IS)) break;
        }
        return XXEMUL_STATUS_OK;
    }
    const uint8_t input = op == WIN_LOC_WIDEN_RANGE ? 1u : unit;
    const uint8_t output = op == WIN_LOC_NARROW_RANGE ? 1u : op == WIN_LOC_IS_RANGE ? 2u : unit;
    uint64_t destination = arg[0], fallback = 0u;
    if (op == WIN_LOC_IS_RANGE || op == WIN_LOC_WIDEN_RANGE) destination = arg[2];
    if (op == WIN_LOC_NARROW_RANGE) { fallback = arg[2]; destination = arg[3]; }
    if (arg[1] < arg[0] || arg[1] - arg[0] > WIN_LOCALE_RANGE || (arg[1] - arg[0]) % input)
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    for (uint64_t cursor = arg[0]; cursor < arg[1]; cursor += input, destination += output) {
        if (!win_load(process, cursor, input, &value)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (op == WIN_LOC_IS_RANGE) {
            if (!win_locale_mask(process, facet, wide, value, &value)) return XXEMUL_STATUS_ADDRESS_FAULT;
        } else value = win_locale_convert(op - 1u, value, fallback);
        if (!win_store(process, destination, output, value)) return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    *result = arg[1];
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_locale_compare(xxemul_windows *process, const uint64_t *range,
                                       uint8_t unit, uint64_t *result)
{
    uint64_t left = range[0], right = range[2];
    if (range[1] < left || range[3] < right || range[1] - left > WIN_LOCALE_RANGE || range[3] - right > WIN_LOCALE_RANGE ||
        (range[1] - left) % unit || (range[3] - right) % unit) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    while (left < range[1] && right < range[3]) {
        uint64_t a, b;
        if (!win_load(process, left, unit, &a) || !win_load(process, right, unit, &b)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (a != b) {
            *result = a < b ? UINT32_MAX : 1u;
            return XXEMUL_STATUS_OK;
        }
        left += unit;
        right += unit;
    }
    *result = left < range[1] ? 1u : right < range[3] ? UINT32_MAX : 0u;
    return XXEMUL_STATUS_OK;
}

static void win_locale_free(xxemul_windows *process, uint64_t address)
{
    win_allocation *entry = win_find_allocation(process, address);
    if (entry) win_allocation_release(process, entry);
}

static xxemul_status win_locale_string(xxemul_windows *process, int debug, uint8_t unit,
                                      uint64_t object, uint64_t first, uint64_t last)
{
    const uint8_t width = win_word_size(process->emulator);
    const uint64_t inline_capacity = 16u / unit - 1u;
    uint64_t storage = object, proxy = 0u, allocation = 0u, block = 0u, capacity = inline_capacity;
    if (last < first || last - first > WIN_MAX_IO || (last - first) % unit) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    const uint64_t size = (last - first) / unit;
    if (debug) {
        proxy = win_heap_alloc(process, 2u * width);
        if (!proxy) return XXEMUL_STATUS_OUT_OF_MEMORY;
        storage += width;
    }
    uint64_t destination = storage;
    if (size > inline_capacity) {
        capacity = size | inline_capacity;
        const uint64_t bytes = (capacity + 1u) * unit;
        /* std::allocator aligns blocks of 4096 bytes or more to 32 and keeps
         * the real block address (and a debug marker) in front of them. */
        const uint64_t front = bytes >= 4096u ? (debug ? 2u : 1u) * width + 31u : 0u;
        block = win_heap_alloc(process, bytes + front);
        if (!block) { win_locale_free(process, proxy); return XXEMUL_STATUS_OUT_OF_MEMORY; }
        allocation = front ? (block + front) & ~UINT64_C(31) : block;
        if (front && (!win_store(process, allocation - width, width, block) ||
                      (debug && !win_store(process, allocation - 2u * width, width, UINT64_C(0xFAFAFAFAFAFAFAFA))))) {
            win_locale_free(process, block); win_locale_free(process, proxy); return XXEMUL_STATUS_ADDRESS_FAULT;
        }
        destination = allocation;
    }
    const xxemul_status copy = win_crt_copy(process, destination, first, last - first);
    if (copy == XXEMUL_STATUS_OK && win_store(process, destination + last - first, unit, 0u) &&
        win_store(process, storage + 16u, width, size) && win_store(process, storage + 16u + width, width, capacity) &&
        (!allocation || win_store(process, storage, width, allocation)) &&
        (!debug || (win_store(process, proxy, width, object) && win_store(process, proxy + width, width, 0u) &&
                    win_store(process, object, width, proxy)))) return XXEMUL_STATUS_OK;
    win_locale_free(process, block);
    win_locale_free(process, proxy);
    return copy == XXEMUL_STATUS_OK ? XXEMUL_STATUS_ADDRESS_FAULT : copy;
}

static xxemul_status win_msvcp_locinfo(xxemul_windows *process, unsigned op, uint64_t data,
                                    uint64_t object, const uint64_t *arg, uint64_t *result)
{
    const uint8_t width = win_word_size(process->emulator);
    switch (op) {
        case WIN_LOC_INFO:
        case WIN_LOC_INFO_CAT: {
            char name[128];
            uint8_t bytes[96] = {0};
            const uint64_t address = arg[op == WIN_LOC_INFO_CAT];
            uint64_t length;
            xxemul_status status = win_crt_string_length(process, address, 1u, &length);
            if (status != XXEMUL_STATUS_OK) return status;
            int loc_id = -1;
            if (length < sizeof(name)) {
                if (!win_read(process, address, name, (size_t)length + 1u)) return XXEMUL_STATUS_ADDRESS_FAULT;
                loc_id = win_crt_locale_name(name);
            }
            /* MSVC's locale::_Construct checks _Getname() for "*" and
               throws runtime_error after releasing the temporary objects. */
            uint64_t locale_name = data + (loc_id < 0 ? WIN_LOC_STAR : WIN_LOC_CNAME);
            uint64_t lconv_addr = process->runtime_base + WIN_CRT_LOCALE_OFFSET;
            if (loc_id >= 0 && loc_id != WIN_LOCALE_C) {
                lconv_addr = win_heap_alloc(process, 0x340u);
                if (!lconv_addr) return XXEMUL_STATUS_OUT_OF_MEMORY;
                /* _Getname supplies the name copied into the locale's _Yarn. */
                const char *canonical = win_crt_locale_string((uint8_t)loc_id);
                locale_name = lconv_addr + 0x100u;
                if (!win_crt_locale_write_lconv(process, lconv_addr, (uint8_t)loc_id, (uint8_t)loc_id) ||
                    !win_write(process, locale_name, canonical, strlen(canonical) + 1u)) {
                    win_locale_free(process, lconv_addr);
                    return XXEMUL_STATUS_ADDRESS_FAULT;
                }
            }
            if (!win_write(process, object + width, bytes, 12u * width) ||
                !win_store(process, object + 10u * width, width, lconv_addr) ||
                !win_store(process, object + 11u * width, width, locale_name)) {
                if (lconv_addr != process->runtime_base + WIN_CRT_LOCALE_OFFSET) win_locale_free(process, lconv_addr);
                return XXEMUL_STATUS_ADDRESS_FAULT;
            }
            *result = object;
            break;
        }
        case WIN_LOC_INFO_DTOR: {
            uint64_t lconv_addr = 0u;
            if (win_load(process, object + 10u * width, width, &lconv_addr) &&
                lconv_addr && lconv_addr != process->runtime_base + WIN_CRT_LOCALE_OFFSET) {
                win_locale_free(process, lconv_addr);
            }
            break;
        }
        case WIN_LOC_INFO_NAME:
            return win_load(process, object + 11u * width, width, result) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
        case WIN_LOC_INFO_TRUE: *result = data + WIN_LOC_TRUE_TEXT; break;
        case WIN_LOC_INFO_FALSE: *result = data + WIN_LOC_FALSE_TEXT; break;
        case WIN_LOC_INFO_LCONV: {
            uint64_t lconv_addr = 0u;
            if (win_load(process, object + 10u * width, width, &lconv_addr) && lconv_addr) *result = lconv_addr;
            else *result = process->runtime_base + WIN_CRT_LOCALE_OFFSET;
            break;
        }
        case WIN_LOC_INFO_DATEORDER: *result = 2u; break; /* mdy */
        case WIN_LOC_INFO_TIMENAMES: {
            uint64_t names;
            xxemul_status status = win_crt_time_names(process, 0u, 1u, &names);
            if (status != XXEMUL_STATUS_OK) return status;
            if (!win_store(process, arg[0], width, names)) {
                win_locale_free(process, names);
                return XXEMUL_STATUS_ADDRESS_FAULT;
            }
            *result = arg[0];
            break;
        }
        case WIN_LOC_TIMEVEC_CTOR:
            if (!win_store(process, object, width, arg[0])) return XXEMUL_STATUS_ADDRESS_FAULT;
            *result = object;
            break;
        case WIN_LOC_TIMEVEC_COPY: case WIN_LOC_TIMEVEC_ASSIGN: {
            uint64_t names, old = 0u;
            *result = object;
            if (object == arg[0]) break;
            if (!win_load(process, arg[0], width, &names) ||
                (op == WIN_LOC_TIMEVEC_ASSIGN && !win_load(process, object, width, &old)) ||
                !win_store(process, object, width, names) || !win_store(process, arg[0], width, 0u))
                return XXEMUL_STATUS_ADDRESS_FAULT;
            win_locale_free(process, old);
            break;
        }
        case WIN_LOC_TIMEVEC_DTOR: {
            uint64_t names;
            if (!win_load(process, object, width, &names)) return XXEMUL_STATUS_ADDRESS_FAULT;
            win_locale_free(process, names);
            break;
        }
        case WIN_LOC_TIMEVEC_PTR:
            return win_load(process, object, width, result) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
        case WIN_LOC_IO_NAME: *result = data + WIN_LOC_IO_NAME_TEXT; break;
        case WIN_LOC_IO_CONDITION:
            if (!win_store(process, arg[0], 4u, arg[1]) || !win_store(process, arg[0] + width, width, object))
                return XXEMUL_STATUS_ADDRESS_FAULT;
            *result = arg[0];
            break;
        case WIN_LOC_IO_EQUIVALENT:
        case WIN_LOC_IO_EQUIVALENT_CODE: {
            const uint64_t other = arg[op == WIN_LOC_IO_EQUIVALENT ? 1u : 0u];
            const uint32_t expected = (uint32_t)arg[op == WIN_LOC_IO_EQUIVALENT ? 0u : 1u];
            uint64_t code, category, tag;
            if (!win_load(process, other, 4u, &code) || !win_load(process, other + width, width, &category) ||
                !win_load(process, category + width, width, &tag)) return XXEMUL_STATUS_ADDRESS_FAULT;
            *result = code == expected && tag == 5u;
            break;
        }
        case WIN_LOC_INFO_COLL:
        case WIN_LOC_INFO_TYPE:
        case WIN_LOC_INFO_CVT: {
            uint8_t bytes[44] = {0};
            const unsigned size = op == WIN_LOC_INFO_COLL ? 2u * width : op == WIN_LOC_INFO_TYPE ? 4u * width : 44u;
            if (op == WIN_LOC_INFO_CVT) { win_put32(bytes + 4u, 1u); win_put32(bytes + 8u, 1u); }
            if (op == WIN_LOC_INFO_TYPE) {
                if (width == 8u) win_put64(bytes + width, data + 0x600u);
                else win_put32(bytes + width, (uint32_t)(data + 0x600u));
            }
            if (!win_write(process, arg[0], bytes, size)) return XXEMUL_STATUS_ADDRESS_FAULT;
            *result = arg[0];
            break;
        }
        case WIN_LOC_YARN_GET:
            if (!win_load(process, object, width, result)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (!*result) *result = object + width;
            break;
        case WIN_LOC_YARN_SET: {
            char text[1024];
            uint64_t old;
            if (!win_guest_string(process, arg[0], text, sizeof(text), 0) || !win_load(process, object, width, &old))
                return XXEMUL_STATUS_ADDRESS_FAULT;
            const size_t length = strlen(text) + 1u;
            const uint64_t copy = win_heap_alloc(process, length);
            if (!copy) return XXEMUL_STATUS_OUT_OF_MEMORY;
            if (!win_write(process, copy, text, length) || !win_store(process, object, width, copy)) {
                win_locale_free(process, copy);
                return XXEMUL_STATUS_ADDRESS_FAULT;
            }
            win_locale_free(process, old);
            *result = object;
            break;
        }
        default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_locale_chars(xxemul_windows *process, const win_api *api, unsigned op, int wide,
                                     uint64_t data, uint64_t object, const uint64_t *arg, uint64_t *result)
{
    const uint8_t width = win_word_size(process->emulator);
    const uint8_t unit = wide ? 2u : 1u;
    const uint64_t table = data + 0x600u;
    uint64_t value;
    if (op >= WIN_LOC_IS && op <= WIN_LOC_NARROW_RANGE)
        return win_locale_ctype_call(process, object, op, wide, arg, result);
    switch (op) {
        case WIN_LOC_TIME_PUT_CAT: case WIN_LOC_TIME_GET_CAT: {
            const unsigned offset = op == WIN_LOC_TIME_PUT_CAT ? (wide ? WIN_LOC_WTIME_PUT_FACET : WIN_LOC_TIME_PUT_FACET) :
                (wide ? WIN_LOC_WTIME_GET_FACET : WIN_LOC_TIME_GET_FACET);
            if (arg[0]) {
                if (!win_load(process, arg[0], width, &value) ||
                    (!value && !win_store(process, arg[0], width, data + offset))) return XXEMUL_STATUS_ADDRESS_FAULT;
            }
            *result = 5u; /* LC_TIME */
            break;
        }
        case WIN_LOC_INFO_DAYS:
            *result = data + (wide ? WIN_LOC_WDAYS_TEXT : WIN_LOC_DAYS_TEXT);
            break;
        case WIN_LOC_INFO_MONTHS:
            *result = data + (wide ? WIN_LOC_WMONTHS_TEXT : WIN_LOC_MONTHS_TEXT);
            break;
        case WIN_LOC_TABLE:
            return win_load(process, object + 3u * width, width, result) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
        case WIN_LOC_CTYPE_CTOR:
        case WIN_LOC_WCTYPE_CTOR:
        case WIN_LOC_CTYPE_INFO_CTOR:
            value = op == WIN_LOC_CTYPE_CTOR ? arg[2] : op == WIN_LOC_CTYPE_INFO_CTOR ? arg[1] : arg[0];
            if (!win_locale_ctype(process, data, object, wide || op == WIN_LOC_WCTYPE_CTOR, value,
                                  op == WIN_LOC_CTYPE_CTOR && arg[0] ? arg[0] : table,
                                  op == WIN_LOC_CTYPE_CTOR && arg[0] && (uint8_t)arg[1] ? UINT32_MAX : 0u))
                return XXEMUL_STATUS_ADDRESS_FAULT;
            *result = object;
            break;
        case WIN_LOC_GETCAT:
        case WIN_LOC_CODECVT_CAT:
        case WIN_LOC_WCODECVT_CAT:
            if (arg[0]) {
                if (!win_load(process, arg[0], width, &value)) return XXEMUL_STATUS_ADDRESS_FAULT;
                if (!value) {
                    if (op == WIN_LOC_GETCAT) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                    const uint64_t facet = data + (op == WIN_LOC_WCODECVT_CAT ? WIN_LOC_WCODECVT_OBJECT : WIN_LOC_CODECVT_OBJECT);
                    if (!win_store(process, arg[0], width, facet)) return XXEMUL_STATUS_ADDRESS_FAULT;
                }
            }
            *result = 2u; /* LC_CTYPE */
            break;
        case WIN_LOC_CODECVT_ALWAYS:
            *result = object == data + WIN_LOC_WCODECVT_OBJECT ? 0u : 1u;
            break;
        case WIN_LOC_WCODECVT_ALWAYS: *result = 0u; break;
        case WIN_LOC_CODECVT_MAX:
            *result = object == data + WIN_LOC_WCODECVT_OBJECT ? 4u : 1u;
            break;
        case WIN_LOC_WCODECVT_MAX: *result = 4u; break;
        case WIN_LOC_CODECVT_ENCODING:
            *result = object == data + WIN_LOC_WCODECVT_OBJECT ? 0u : 1u;
            break;
        case WIN_LOC_CODECVT_IN:
        case WIN_LOC_CODECVT_OUT:
            if (!win_store(process, arg[3], width, arg[1]) || !win_store(process, arg[6], width, arg[4]))
                return XXEMUL_STATUS_ADDRESS_FAULT;
            *result = 3u; /* noconv */
            break;
        case WIN_LOC_WCODECVT_IN: {
            uint64_t from = arg[1], from_end = arg[2], to = arg[4], to_end = arg[5];
            if (from_end < from || to_end < to) return XXEMUL_STATUS_ADDRESS_FAULT;
            while (from < from_end && to + 2u <= to_end) {
                uint64_t b = 0u;
                if (!win_load(process, from, 1u, &b)) return XXEMUL_STATUS_ADDRESS_FAULT;
                if (!win_store(process, to, 2u, (uint16_t)b)) return XXEMUL_STATUS_ADDRESS_FAULT;
                ++from;
                to += 2u;
            }
            if (!win_store(process, arg[3], width, from) || !win_store(process, arg[6], width, to))
                return XXEMUL_STATUS_ADDRESS_FAULT;
            *result = from < from_end ? 1u : 0u;
            break;
        }
        case WIN_LOC_WCODECVT_OUT: {
            uint64_t from = arg[1], from_end = arg[2], to = arg[4], to_end = arg[5];
            if (from_end < from || to_end < to) return XXEMUL_STATUS_ADDRESS_FAULT;
            while (from + 2u <= from_end && to < to_end) {
                uint64_t wc = 0u;
                if (!win_load(process, from, 2u, &wc)) return XXEMUL_STATUS_ADDRESS_FAULT;
                if (!win_store(process, to, 1u, wc < 0x100u ? (uint8_t)wc : (uint8_t)'?')) return XXEMUL_STATUS_ADDRESS_FAULT;
                from += 2u;
                ++to;
            }
            if (!win_store(process, arg[3], width, from) || !win_store(process, arg[6], width, to))
                return XXEMUL_STATUS_ADDRESS_FAULT;
            *result = from < from_end ? 1u : 0u;
            break;
        }
        case WIN_LOC_WCODECVT_LENGTH: {
            if (arg[2] < arg[1]) return XXEMUL_STATUS_ADDRESS_FAULT;
            value = arg[2] - arg[1];
            if (arg[3] < value) value = arg[3];
            *result = value <= INT32_MAX ? value : INT32_MAX;
            break;
        }
        case WIN_LOC_CODECVT_UNSHIFT:
            if (!win_store(process, arg[3], width, arg[1])) return XXEMUL_STATUS_ADDRESS_FAULT;
            *result = 3u;
            break;
        case WIN_LOC_CODECVT_LENGTH:
            if (arg[2] < arg[1]) return XXEMUL_STATUS_ADDRESS_FAULT;
            value = arg[2] - arg[1];
            if (arg[3] < value) value = arg[3];
            *result = value <= INT32_MAX ? value : INT32_MAX;
            break;
        case WIN_LOC_COMPARE:
        case WIN_LOC_STR_COMPARE: return win_locale_compare(process, arg, unit, result);
        case WIN_LOC_TRANSFORM:
            *result = arg[0];
            return win_locale_string(process, win_equal(api->module, "msvcp140d.dll"), unit,
                                     arg[0], arg[1], arg[2]);
        case WIN_LOC_IO_MESSAGE:
            if ((uint32_t)arg[1] != 1u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            *result = arg[0];
            return win_locale_string(process, win_equal(api->module, "msvcp140d.dll"), 1u, arg[0],
                data + WIN_LOC_IO_ERROR_TEXT, data + WIN_LOC_IO_ERROR_TEXT + sizeof("iostream stream error") - 1u);
        case WIN_LOC_NUM_DECIMAL:
        case WIN_LOC_NUM_THOUSANDS:
            return win_load(process, object + 3u * width + (op == WIN_LOC_NUM_THOUSANDS ? unit : 0u), unit, result) ?
                XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
        case WIN_LOC_NUM_GROUPING:
        case WIN_LOC_NUM_FALSE:
        case WIN_LOC_NUM_TRUE: {
            const uint8_t text_unit = op == WIN_LOC_NUM_GROUPING ? 1u : unit;
            const unsigned offset = op == WIN_LOC_NUM_GROUPING ? 2u : op == WIN_LOC_NUM_FALSE ? 4u : 5u;
            unsigned count = op == WIN_LOC_NUM_GROUPING ? 0u : op == WIN_LOC_NUM_FALSE ? 5u : 4u;
            if (!win_load(process, object + offset * width, width, &value)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (op == WIN_LOC_NUM_GROUPING) {
                uint64_t ch = 0u;
                while (count < 16u && win_load(process, value + count, 1u, &ch) && ch != 0u) ++count;
            }
            *result = arg[0];
            return win_locale_string(process, win_equal(api->module, "msvcp140d.dll"), text_unit,
                                     arg[0], value, value + count * text_unit);
        }
        case WIN_LOC_STR_TRANSFORM:
            if (arg[1] < arg[0] || arg[3] < arg[2] || arg[3] - arg[2] > WIN_MAX_IO)
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            *result = (arg[3] - arg[2]) / unit;
            return arg[1] - arg[0] >= arg[3] - arg[2] ? win_crt_copy(process, arg[0], arg[2], arg[3] - arg[2]) : XXEMUL_STATUS_OK;
        case WIN_LOC_HASH: {
            uint64_t hash = width == 8u ? UINT64_C(14695981039346656037) : UINT32_C(2166136261);
            const uint64_t prime = width == 8u ? UINT64_C(1099511628211) : UINT32_C(16777619);
            if (arg[1] < arg[0] || arg[1] - arg[0] > WIN_LOCALE_RANGE) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            for (uint64_t cursor = arg[0]; cursor < arg[1]; ++cursor) {
                if (!win_load(process, cursor, 1u, &value)) return XXEMUL_STATUS_ADDRESS_FAULT;
                hash = (hash ^ value) * prime;
            }
            *result = (uint32_t)hash;
            break;
        }
        default: return win_msvcp_locinfo(process, op, data, object, arg, result);
    }
    return XXEMUL_STATUS_OK;
}

#include "xxemul_windows_msvcp_error.inc"

static xxemul_status win_locale_call(xxemul_windows *process, const win_api *api, const win_msvcp_export *spec,
                                    const uint64_t *arg, uint64_t *result)
{
    const uint8_t width = win_word_size(process->emulator);
    const int wide = (spec->operation & WIN_LOC_WIDE) != 0u;
    const unsigned op = spec->operation & 0x00ffu;
    const uint64_t classic = win_locale_classic(process, api->module);
    const uint64_t data = classic - WIN_LOC_CLASSIC_IMP;
    const unsigned name_offset = win_locale_name_offset(width);
    uint64_t object = 0u, value;
    if (spec->member) {
        object = width == 4u ? (uint32_t)process->emulator->x86.gpr[XXEMUL_X86_RCX] : *arg++;
    } else if (spec->operation & WIN_LOC_STATIC) object = *arg++;
    switch (op) {
        case WIN_LOC_GENERIC_MESSAGE: return win_msvcp_generic_message(process, data, (uint32_t)arg[0], result);
        case WIN_LOC_GENERIC_ERROR: *result = win_msvcp_generic_error((uint32_t)arg[0]); break;
        case WIN_LOC_CRT_NEW:
            *result = win_heap_alloc(process, arg[0]);
            return *result ? XXEMUL_STATUS_OK : XXEMUL_STATUS_OUT_OF_MEMORY;
        case WIN_LOC_CRT_DELETE: win_locale_free(process, arg[0]); break;
        case WIN_LOC_INIT:
        case WIN_LOC_GLOBAL:
            if (!win_load(process, data + WIN_LOC_GLOBAL_IMP, width, result) ||
                (op == WIN_LOC_INIT && (uint8_t)arg[0] && !win_locale_ref(process, *result, 1, &value)))
                return XXEMUL_STATUS_ADDRESS_FAULT;
            break;
        case WIN_LOC_SET_GLOBAL: {
            /* The hidden result takes over the old global reference. Streams
             * and locale objects already using it retain their own references. */
            uint64_t previous, replacement, name;
            if (!win_load(process, data + WIN_LOC_GLOBAL_IMP, width, &previous) ||
                !win_load(process, arg[1] + width, width, &replacement) ||
                !win_load(process, replacement + name_offset, width, &name) ||
                !win_store(process, arg[0], width, 0u) || !win_store(process, arg[0] + width, width, previous))
                return XXEMUL_STATUS_ADDRESS_FAULT;
            const uint64_t args[] = {WIN_CRT_LC_ALL, name};
            const xxemul_status status = win_crt_setlocale(process, args, &value);
            if (status != XXEMUL_STATUS_OK) return status;
            if (!win_locale_ref(process, replacement, 1, &value) ||
                !win_store(process, data + WIN_LOC_GLOBAL_IMP, width, replacement))
                return XXEMUL_STATUS_ADDRESS_FAULT;
            *result = arg[0];
            break;
        }
        case WIN_LOC_CLASSIC: *result = data + WIN_LOC_CLASSIC_OBJECT; break;
        case WIN_LOC_INC:
        case WIN_LOC_DEC:
            if (!win_locale_ref(process, object, op == WIN_LOC_INC ? 1 : -1, &value)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (!value && op == WIN_LOC_DEC) *result = object;
            break;
        case WIN_LOC_FACET_CTOR:
            if (!win_locale_facet(process, object, data + WIN_LOC_FACET_VTABLE, arg[0])) return XXEMUL_STATUS_ADDRESS_FAULT;
            *result = object;
            break;
        case WIN_LOC_FACET_DTOR: break;
        case WIN_LOC_CTYPE_DTOR:
        case WIN_LOC_CTYPE_DELETE:
            if (!win_load(process, object + 4u * width, 4u, &value)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (value) {
                if (!win_load(process, object + 3u * width, width, &value)) return XXEMUL_STATUS_ADDRESS_FAULT;
                win_locale_free(process, value);
            }
            if (op == WIN_LOC_CTYPE_DTOR) break;
            if (arg[0] & 1u) win_locale_free(process, object);
            *result = object;
            break;
        case WIN_LOC_IMP_DELETE:
            if (!win_load(process, object + name_offset, width, &value)) return XXEMUL_STATUS_ADDRESS_FAULT;
            win_locale_free(process, value);
            /* Named locales share the module's permanent facet vectors. */
            if (arg[0] & 1u) win_locale_free(process, object);
            *result = object;
            break;
        case WIN_LOC_FACET_DELETE:
            if (arg[0] & 1u) win_locale_free(process, object);
            *result = object;
            break;
        case WIN_LOC_ID_CTOR:
            if (!win_store(process, object, width, arg[0])) return XXEMUL_STATUS_ADDRESS_FAULT;
            *result = object;
            break;
        case WIN_LOC_ID_GET:
            if (!win_load(process, object, width, result)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (*result) break;
            if (!win_load(process, data + WIN_LOC_ID_COUNT, 4u, &value) ||
                !win_store(process, data + WIN_LOC_ID_COUNT, 4u, value + 1u) ||
                !win_store(process, object, width, value + 1u)) return XXEMUL_STATUS_ADDRESS_FAULT;
            *result = value + 1u;
            break;
        case WIN_LOC_NEW:
            object = win_heap_alloc(process, name_offset + 2u * width);
            if (!object) return XXEMUL_STATUS_OUT_OF_MEMORY;
            if (!win_locale_imp(process, data, object, 0u, 0u, 0u, (uint8_t)arg[0] != 0u) ||
                !win_store(process, object + name_offset, width, data + WIN_LOC_STAR)) return XXEMUL_STATUS_ADDRESS_FAULT;
            *result = object;
            break;
        case WIN_LOC_MAKE: {
            if (arg[3] || arg[1] != 63u || !arg[2]) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            /* _Locinfo owns a temporary lconv. Choose permanent facets here so
             * constructing another locale cannot change an existing stream. */
            uint64_t lconv, point, decimal;
            unsigned vector = WIN_LOC_CLASSIC_VECTOR;
            if (!win_load(process, arg[0] + 10u * width, width, &lconv)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (lconv != process->runtime_base + WIN_CRT_LOCALE_OFFSET) {
                if (!win_load(process, lconv, width, &point) || !win_load(process, point, 1u, &decimal))
                    return XXEMUL_STATUS_ADDRESS_FAULT;
                vector = decimal == ',' ? WIN_LOC_DE_VECTOR : WIN_LOC_US_VECTOR;
            }
            if (!win_store(process, arg[2] + 2u * width, width, data + vector) ||
                !win_store(process, arg[2] + 3u * width, width, WIN_LOC_FACET_COUNT)) return XXEMUL_STATUS_ADDRESS_FAULT;
            *result = arg[2];
            break;
        }
        default: return win_locale_chars(process, api, op, wide, data, object, arg, result);
    }
    return XXEMUL_STATUS_OK;
}
