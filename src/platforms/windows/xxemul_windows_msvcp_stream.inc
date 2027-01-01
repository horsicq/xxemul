/* MSVC xiosbase, ios, __msvc_ostream.hpp and streambuf layouts. Offsets
 * here describe guest objects and are independent of host C layout. */
typedef struct win_stream_layout {
    uint8_t state, exceptions, flags, precision, width, locale;
    uint8_t buffer, tie, fill, virtual_ios;
    uint8_t read_base, write_base, read_next, write_next, read_count, write_count;
    uint8_t indirect_read_base, indirect_write_base, indirect_read_next, indirect_write_next;
    uint8_t indirect_read_count, indirect_write_count, buffer_locale;
} win_stream_layout;

static const win_stream_layout win_stream_layout32 = {
    12u, 16u, 20u, 24u, 32u, 48u, 56u, 60u, 64u, 8u,
    4u, 8u, 20u, 24u, 36u, 40u, 12u, 16u, 28u, 32u, 44u, 48u, 52u
};
static const win_stream_layout win_stream_layout64 = {
    16u, 20u, 24u, 32u, 40u, 64u, 72u, 80u, 88u, 16u,
    8u, 16u, 40u, 48u, 72u, 76u, 24u, 32u, 56u, 64u, 80u, 88u, 96u
};

enum {
    WIN_IOS_EOF = 1u, WIN_IOS_FAIL = 2u, WIN_IOS_BAD = 4u, WIN_IOS_STATE_MASK = 0x17u,
    WIN_IOS_SKIPWS = 0x0001u, WIN_IOS_UNITBUF = 0x0002u, WIN_IOS_UPPERCASE = 0x0004u,
    WIN_IOS_SHOWBASE = 0x0008u, WIN_IOS_SHOWPOINT = 0x0010u, WIN_IOS_SHOWPOS = 0x0020u,
    WIN_IOS_LEFT = 0x0040u, WIN_IOS_INTERNAL = 0x0100u, WIN_IOS_ADJUSTFIELD = 0x01c0u,
    WIN_IOS_DEC = 0x0200u, WIN_IOS_OCT = 0x0400u, WIN_IOS_HEX = 0x0800u, WIN_IOS_BASEFIELD = 0x0e00u,
    WIN_IOS_SCIENTIFIC = 0x1000u, WIN_IOS_FIXED = 0x2000u, WIN_IOS_FLOATFIELD = 0x3000u,
    WIN_IOS_BOOLALPHA = 0x4000u, WIN_IOS_FMT_MASK = 0xffffu,
    WIN_STREAMBUF_LOCK_SLOT = 1u, WIN_STREAMBUF_UNLOCK_SLOT = 2u, WIN_STREAMBUF_OVERFLOW_SLOT = 3u,
    WIN_STREAMBUF_UNDERFLOW_SLOT = 6u, WIN_STREAMBUF_UFLOW_SLOT = 7u,
    WIN_STREAMBUF_XSGETN_SLOT = 8u, WIN_STREAMBUF_XSPUTN_SLOT = 9u, WIN_STREAMBUF_SEEKOFF_SLOT = 10u,
    WIN_STREAMBUF_SEEKPOS_SLOT = 11u, WIN_STREAMBUF_SYNC_SLOT = 13u,
    WIN_STREAMBUF_IMBUE_SLOT = 14u,
    WIN_STREAM_ISTREAM_CHCOUNT = 8u, WIN_STREAM_ISTREAM_VBASE = 24u, WIN_STREAM_IOSTREAM_OBASE = 16u
};

static const win_stream_layout *win_stream_layout_for(uint8_t word)
{
    return word == 8u ? &win_stream_layout64 : &win_stream_layout32;
}

static int win_stream_reset_buffer(xxemul_windows *process, uint8_t word, uint64_t buffer)
{
    const win_stream_layout *layout = win_stream_layout_for(word);
    return win_store(process, buffer + layout->indirect_read_base, word, buffer + layout->read_base) &&
           win_store(process, buffer + layout->indirect_write_base, word, buffer + layout->write_base) &&
           win_store(process, buffer + layout->indirect_read_next, word, buffer + layout->read_next) &&
           win_store(process, buffer + layout->indirect_write_next, word, buffer + layout->write_next) &&
           win_store(process, buffer + layout->indirect_read_count, word, buffer + layout->read_count) &&
           win_store(process, buffer + layout->indirect_write_count, word, buffer + layout->write_count) &&
           win_store(process, buffer + layout->read_base, word, 0u) &&
           win_store(process, buffer + layout->write_base, word, 0u) &&
           win_store(process, buffer + layout->read_next, word, 0u) &&
           win_store(process, buffer + layout->write_next, word, 0u) &&
           win_store(process, buffer + layout->read_count, 4u, 0u) &&
           win_store(process, buffer + layout->write_count, 4u, 0u);
}

static int win_stream_init_buffer(xxemul_windows *process, uint8_t word, uint64_t buffer,
                                  uint64_t table, uint64_t locale)
{
    const win_stream_layout *layout = win_stream_layout_for(word);
    return win_store(process, buffer, word, table) &&
           win_store(process, buffer + layout->buffer_locale, word, locale) &&
           win_stream_reset_buffer(process, word, buffer);
}

static int win_stream_init_output(xxemul_windows *process, uint8_t word, uint64_t address, uint64_t base,
                                  uint64_t buffer, uint64_t tie)
{
    const win_stream_layout *layout = win_stream_layout_for(word);
    const uint64_t ios = address + layout->virtual_ios;
    const unsigned flags = WIN_IOS_SKIPWS | WIN_IOS_DEC | (tie ? WIN_IOS_UNITBUF : 0u);
    return win_store(process, address, word, base + WIN_STREAM_VBTABLE_OFFSET) &&
           win_store(process, ios, word, base + WIN_STREAM_OSTREAM_VFTABLE_OFFSET) &&
           win_store(process, ios + layout->flags, 4u, flags) &&
           win_store(process, ios + layout->precision, 8u, 6u) &&
           win_store(process, ios + layout->locale, word, base + WIN_STREAM_LOCALE_OFFSET) &&
           win_store(process, ios + layout->buffer, word, buffer) &&
           win_store(process, ios + layout->tie, word, tie) &&
           win_store(process, ios + layout->fill, 1u, ' ');
}

static int win_stream_init_input(xxemul_windows *process, uint8_t word, uint64_t base)
{
    const win_stream_layout *layout = win_stream_layout_for(word);
    const uint64_t address = base + WIN_STREAM_CIN_OFFSET;
    const uint64_t ios = address + WIN_STREAM_ISTREAM_VBASE;
    return win_store(process, address, word, base + WIN_STREAM_ISTREAM_VBTABLE_OFFSET) &&
           win_store(process, address + WIN_STREAM_ISTREAM_CHCOUNT, 8u, 0u) &&
           win_store(process, ios, word, base + WIN_STREAM_OSTREAM_VFTABLE_OFFSET) &&
           win_store(process, ios + layout->flags, 4u, WIN_IOS_SKIPWS | WIN_IOS_DEC) &&
           win_store(process, ios + layout->precision, 8u, 6u) &&
           win_store(process, ios + layout->locale, word, base + WIN_STREAM_LOCALE_OFFSET) &&
           win_store(process, ios + layout->buffer, word, base + WIN_STREAM_IN_BUFFER_OFFSET) &&
           win_store(process, ios + layout->tie, word, base + WIN_STREAM_COUT_OFFSET) &&
           win_store(process, ios + layout->fill, 1u, ' ');
}

static int win_stream_init(xxemul_windows *process, const win_module *module)
{
    const uint8_t word = win_word_size(process->emulator);
    const uint64_t base = module->base + WIN_STREAM_DATA_BASE;
    const uint64_t output = base + WIN_STREAM_OUT_BUFFER_OFFSET;
    const uint64_t error = base + WIN_STREAM_ERR_BUFFER_OFFSET;
    const uint64_t input = base + WIN_STREAM_IN_BUFFER_OFFSET;
    const uint64_t log = base + WIN_STREAM_LOG_BUFFER_OFFSET;
    const uint64_t woutput = base + WIN_STREAM_WOUT_BUFFER_OFFSET;
    const uint64_t werror = base + WIN_STREAM_WERR_BUFFER_OFFSET;
    const uint64_t wlog = base + WIN_STREAM_WLOG_BUFFER_OFFSET;
    const uint64_t table = base + WIN_STREAM_BUFFER_VFTABLE_OFFSET;
    const uint64_t base_table = base + WIN_STREAM_BASE_BUFFER_VFTABLE_OFFSET;
    const uint64_t locale = base + WIN_STREAM_LOCALE_OFFSET;
    static const struct { const char *x86, *x64, *standard; } slots[] = {
        {"__xxemul_StreamBufferDelete", NULL, NULL},
        {"?_Lock@?$basic_streambuf@DU?$char_traits@D@std@@@std@@UAEXXZ", "?_Lock@?$basic_streambuf@DU?$char_traits@D@std@@@std@@UEAAXXZ", NULL},
        {"?_Unlock@?$basic_streambuf@DU?$char_traits@D@std@@@std@@UAEXXZ", "?_Unlock@?$basic_streambuf@DU?$char_traits@D@std@@@std@@UEAAXXZ", NULL},
        {"?overflow@?$basic_streambuf@DU?$char_traits@D@std@@@std@@MAEHH@Z", "?overflow@?$basic_streambuf@DU?$char_traits@D@std@@@std@@MEAAHH@Z", "__xxemul_StreamStdOverflow"},
        {"?pbackfail@?$basic_streambuf@DU?$char_traits@D@std@@@std@@MAEHH@Z", "?pbackfail@?$basic_streambuf@DU?$char_traits@D@std@@@std@@MEAAHH@Z", NULL},
        {"?showmanyc@?$basic_streambuf@DU?$char_traits@D@std@@@std@@MAE_JXZ", "?showmanyc@?$basic_streambuf@DU?$char_traits@D@std@@@std@@MEAA_JXZ", NULL},
        {"?underflow@?$basic_streambuf@DU?$char_traits@D@std@@@std@@MAEHXZ", "?underflow@?$basic_streambuf@DU?$char_traits@D@std@@@std@@MEAAHXZ", NULL},
        {"?uflow@?$basic_streambuf@DU?$char_traits@D@std@@@std@@MAEHXZ", "?uflow@?$basic_streambuf@DU?$char_traits@D@std@@@std@@MEAAHXZ", NULL},
        {"?xsgetn@?$basic_streambuf@DU?$char_traits@D@std@@@std@@MAE_JPAD_J@Z", "?xsgetn@?$basic_streambuf@DU?$char_traits@D@std@@@std@@MEAA_JPEAD_J@Z", NULL},
        {"?xsputn@?$basic_streambuf@DU?$char_traits@D@std@@@std@@MAE_JPBD_J@Z", "?xsputn@?$basic_streambuf@DU?$char_traits@D@std@@@std@@MEAA_JPEBD_J@Z", "__xxemul_StreamStdWrite"},
        {"__xxemul_StreamBufferSeekoff", NULL, NULL},
        {"__xxemul_StreamBufferSeekpos", NULL, NULL},
        {"?setbuf@?$basic_streambuf@DU?$char_traits@D@std@@@std@@MAEPAV12@PAD_J@Z", "?setbuf@?$basic_streambuf@DU?$char_traits@D@std@@@std@@MEAAPEAV12@PEAD_J@Z", NULL},
        {"?sync@?$basic_streambuf@DU?$char_traits@D@std@@@std@@MAEHXZ", "?sync@?$basic_streambuf@DU?$char_traits@D@std@@@std@@MEAAHXZ", "__xxemul_StreamStdSync"},
        {"?imbue@?$basic_streambuf@DU?$char_traits@D@std@@@std@@MAEXABVlocale@2@@Z", "?imbue@?$basic_streambuf@DU?$char_traits@D@std@@@std@@MEAAXAEBVlocale@2@@Z", NULL}
    };
    static const char *const wide_transfer[][2] = {
        {"?uflow@?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@MAEGXZ", "?uflow@?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@MEAAGXZ"},
        {"?xsgetn@?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@MAE_JPA_W_J@Z", "?xsgetn@?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@MEAA_JPEA_W_J@Z"},
        {"?xsputn@?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@MAE_JPB_W_J@Z", "?xsputn@?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@MEAA_JPEB_W_J@Z"}
    };
    uint64_t initialized, locimp, destroy;
    if (!win_load(process, base + WIN_STREAM_INIT_OFFSET, 1u, &initialized)) return 0;
    if (initialized) return 1;

    locimp = win_locale_classic(process, module->name);
    destroy = win_resolve(process, module->name, "__xxemul_StreamOstreamDelete");
    if (!locimp || !destroy || !win_store(process, locale + word, word, locimp) ||
        !win_store(process, base + WIN_STREAM_VBTABLE_OFFSET + 4u, 4u, win_stream_layout_for(word)->virtual_ios) ||
        !win_store(process, base + WIN_STREAM_ISTREAM_VBTABLE_OFFSET + 4u, 4u, WIN_STREAM_ISTREAM_VBASE) ||
        !win_store(process, base + WIN_STREAM_IOSTREAM_IBASE_VBTABLE_OFFSET + 4u, 4u, WIN_STREAM_ISTREAM_VBASE) ||
        !win_store(process, base + WIN_STREAM_IOSTREAM_OBASE_VBTABLE_OFFSET, 4u, (uint32_t)(0u - WIN_STREAM_IOSTREAM_OBASE)) ||
        !win_store(process, base + WIN_STREAM_IOSTREAM_OBASE_VBTABLE_OFFSET + 4u, 4u, WIN_STREAM_ISTREAM_VBASE - WIN_STREAM_IOSTREAM_OBASE) ||
        !win_store(process, base + WIN_STREAM_OSTREAM_VFTABLE_OFFSET, word, destroy)) return 0;

    for (unsigned slot = 0u; slot < sizeof(slots) / sizeof(*slots); ++slot) {
        const char *name = word == 8u && slots[slot].x64 ? slots[slot].x64 : slots[slot].x86;
        const uint64_t entry = win_resolve(process, module->name, name);
        const uint64_t standard = slots[slot].standard ? win_resolve(process, module->name, slots[slot].standard) : entry;
        const uint64_t wide = slot >= WIN_STREAMBUF_UFLOW_SLOT && slot <= WIN_STREAMBUF_XSPUTN_SLOT ?
            win_resolve(process, module->name, wide_transfer[slot - WIN_STREAMBUF_UFLOW_SLOT][word == 8u]) : entry;
        const char *wide_name = slot == WIN_STREAMBUF_OVERFLOW_SLOT ? "__xxemul_StreamWStdOverflow" :
            slot == WIN_STREAMBUF_XSPUTN_SLOT ? "__xxemul_StreamWStdWrite" :
            slot == WIN_STREAMBUF_SYNC_SLOT ? "__xxemul_StreamWStdSync" : NULL;
        const uint64_t wide_standard = wide_name ? win_resolve(process, module->name, wide_name) : wide;
        const char *input_name = slot == 4u ? "__xxemul_StreamStdInputPback" :
            slot == WIN_STREAMBUF_UNDERFLOW_SLOT ? "__xxemul_StreamStdInputPeek" :
            slot == WIN_STREAMBUF_UFLOW_SLOT ? "__xxemul_StreamStdInputGet" : NULL;
        const uint64_t input_entry = input_name ? win_resolve(process, module->name, input_name) : entry;
        if (!entry || !standard || !win_store(process, table + word * slot, word, standard) ||
            !win_store(process, base_table + word * slot, word, entry) || !wide || !wide_standard ||
            !win_store(process, base + WIN_STREAM_WBUFFER_VFTABLE_OFFSET + word * slot, word, wide_standard) ||
            !win_store(process, base + WIN_STREAM_WBASE_BUFFER_VFTABLE_OFFSET + word * slot, word, wide) ||
            !input_entry || !win_store(process, base + WIN_STREAM_IN_BUFFER_VFTABLE_OFFSET + word * slot, word, input_entry)) return 0;
    }

    return win_stream_init_buffer(process, word, output, table, locale) &&
           win_stream_init_buffer(process, word, error, table, locale) &&
           win_stream_init_buffer(process, word, log, table, locale) &&
           win_stream_init_buffer(process, word, input, base + WIN_STREAM_IN_BUFFER_VFTABLE_OFFSET, locale) &&
           win_stream_init_input(process, word, base) &&
           win_stream_init_buffer(process, word, woutput, base + WIN_STREAM_WBUFFER_VFTABLE_OFFSET, locale) &&
           win_stream_init_buffer(process, word, werror, base + WIN_STREAM_WBUFFER_VFTABLE_OFFSET, locale) &&
           win_stream_init_buffer(process, word, wlog, base + WIN_STREAM_WBUFFER_VFTABLE_OFFSET, locale) &&
           win_stream_init_output(process, word, base + WIN_STREAM_COUT_OFFSET, base, output, 0u) &&
           win_stream_init_output(process, word, base + WIN_STREAM_CERR_OFFSET, base, error,
                                  base + WIN_STREAM_COUT_OFFSET) &&
           win_stream_init_output(process, word, base + WIN_STREAM_CLOG_OFFSET, base, log, 0u) &&
           win_stream_init_output(process, word, base + WIN_STREAM_WCOUT_OFFSET, base, woutput, 0u) &&
           win_stream_init_output(process, word, base + WIN_STREAM_WCERR_OFFSET, base, werror,
                                  base + WIN_STREAM_WCOUT_OFFSET) &&
           win_stream_init_output(process, word, base + WIN_STREAM_WCLOG_OFFSET, base, wlog, 0u) &&
           win_store(process, base + WIN_STREAM_SYNC_STDIO_OFFSET, 1u, 1u) &&
           win_store(process, base + WIN_STREAM_INIT_OFFSET, 1u, 1u);
}

static uint64_t win_stream_argument64(uint8_t word, const uint64_t *arg)
{
    return word == 8u ? arg[0] : (uint32_t)arg[0] | (uint64_t)(uint32_t)arg[1] << 32u;
}

static void win_stream_result64(xxemul_windows *process, uint8_t word, uint64_t number, uint64_t *result)
{
    if (word == 4u) process->emulator->x86.gpr[XXEMUL_X86_RDX] = (uint32_t)(number >> 32u);
    *result = number;
}

static int win_stream_ios_base(xxemul_windows *process, uint8_t word, uint64_t stream, uint64_t *ios)
{
    uint64_t vbtable, offset;
    if (!win_load(process, stream, word, &vbtable) || !vbtable ||
        !win_load(process, vbtable + 4u, 4u, &offset)) return 0;
    /* A derived stream may use a different virtual-base displacement. */
    *ios = stream + (uint64_t)(int64_t)(int32_t)offset;
    return 1;
}

static uint64_t win_stream_module_data(xxemul_windows *process, const char *name)
{
    const win_module *module = win_find_module(process, name, 0);
    return module ? module->base + WIN_MSVCP_DATA_RVA : 0u;
}

static int win_stream_new_locale(xxemul_windows *process, uint8_t word, uint64_t imp, uint64_t *locale)
{
    uint64_t refs;
    *locale = win_heap_alloc(process, 2u * word);
    if (!*locale) return 0;
    if (win_store(process, *locale, word, 0u) && win_store(process, *locale + word, word, imp) &&
        win_locale_ref(process, imp, 1, &refs)) return 1;
    win_locale_free(process, *locale);
    return 0;
}

static xxemul_status win_stream_drop_locale(xxemul_windows *process, const win_api *api, uint64_t field)
{
    const uint8_t word = api->abi_word_size;
    uint64_t locale, impl, refs;
    if (!win_load(process, field, word, &locale)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (!locale) return XXEMUL_STATUS_OK;
    if (!win_load(process, locale + word, word, &impl)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (!win_find_allocation(process, locale))
        return win_store(process, field, word, 0u) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
    if (!win_load(process, impl + word, 4u, &refs)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (refs <= 1u && impl != win_locale_classic(process, api->module)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!win_locale_ref(process, impl, -1, &refs) || !win_store(process, field, word, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    win_locale_free(process, locale);
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_stream_set_locale(xxemul_windows *process, uint8_t word, uint64_t field,
                                          uint64_t replacement, uint64_t *unused)
{
    uint64_t locale, previous, refs;
    *unused = 0u;
    if (!win_load(process, field, word, &locale) ||
        !win_load(process, locale + word, word, &previous)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (previous == replacement) return XXEMUL_STATUS_OK;
    if (!win_find_allocation(process, locale)) {
        if (!win_stream_new_locale(process, word, replacement, &locale)) return XXEMUL_STATUS_OUT_OF_MEMORY;
        if (win_store(process, field, word, locale)) return XXEMUL_STATUS_OK;
        (void)win_locale_ref(process, replacement, -1, &refs);
        win_locale_free(process, locale);
        return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    if (!win_locale_ref(process, replacement, 1, &refs)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (!win_store(process, locale + word, word, replacement)) {
        (void)win_locale_ref(process, replacement, -1, &refs);
        return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    if (!win_locale_ref(process, previous, -1, &refs)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (!refs) *unused = previous;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_stream_ios_initialize(xxemul_windows *process, const win_api *api,
                                               uint64_t ios, uint64_t buffer, int wide)
{
    const uint8_t word = api->abi_word_size;
    const win_stream_layout *layout = win_stream_layout_for(word);
    uint64_t locale, impl;
    if (!win_load(process, win_stream_module_data(process, api->module) + WIN_LOC_GLOBAL_IMP, word, &impl) ||
        !win_stream_new_locale(process, word, impl, &locale))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    if (win_store(process, ios + layout->locale, word, locale) &&
        win_store(process, ios + layout->state, 4u, buffer ? 0u : WIN_IOS_BAD) &&
        win_store(process, ios + layout->flags, 4u, WIN_IOS_SKIPWS | WIN_IOS_DEC) &&
        win_store(process, ios + layout->precision, 8u, 6u) &&
        win_store(process, ios + layout->buffer, word, buffer) &&
        win_store(process, ios + layout->fill, wide ? 2u : 1u, ' ')) return XXEMUL_STATUS_OK;
    (void)win_stream_drop_locale(process, api, ios + layout->locale);
    return XXEMUL_STATUS_ADDRESS_FAULT;
}

static xxemul_status win_stream_ios_default(xxemul_windows *process, const win_api *api, uint64_t ios)
{
    const uint8_t word = api->abi_word_size;
    const uint64_t data = win_stream_module_data(process, api->module);
    const uint8_t zero[96] = {0};
    if (!data || !win_write(process, ios, zero, word == 8u ? sizeof(zero) : 72u) ||
        !win_store(process, ios, word, data + WIN_STREAM_OSTREAM_VFTABLE_OFFSET)) return XXEMUL_STATUS_ADDRESS_FAULT;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_stream_copy_locale(xxemul_windows *process, uint8_t word, uint64_t source, uint64_t destination)
{
    uint64_t impl, refs;
    if (!win_load(process, source + word, word, &impl) || !win_store(process, destination, word, 0u) ||
        !win_store(process, destination + word, word, impl) || !win_locale_ref(process, impl, 1, &refs))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    return XXEMUL_STATUS_OK;
}

static int win_stream_channel(xxemul_windows *process, const char *name, uint64_t buffer)
{
    const win_module *module = win_find_module(process, name, 0);
    if (module) {
        const uint64_t base = module->base + WIN_STREAM_DATA_BASE;
        if (buffer == base + WIN_STREAM_OUT_BUFFER_OFFSET || buffer == base + WIN_STREAM_WOUT_BUFFER_OFFSET) return 1;
        if (buffer == base + WIN_STREAM_ERR_BUFFER_OFFSET || buffer == base + WIN_STREAM_LOG_BUFFER_OFFSET ||
            buffer == base + WIN_STREAM_WERR_BUFFER_OFFSET || buffer == base + WIN_STREAM_WLOG_BUFFER_OFFSET) return 2;
    }
    return 0;
}

static int win_stream_units(const xxemul_windows *process, int fd, uint8_t element)
{
    return element == 2u && process->crt_file_state[fd].binary;
}

/* The standard streams share the descriptors of the C runtime, so a text
 * descriptor expands their line feeds as well. */
static size_t win_stream_emit(xxemul_windows *process, int fd, uint8_t element, const uint8_t *bytes, size_t count)
{
    if (!count) return 0u;
    if (win_stream_units(process, fd, element)) {
        /* A binary descriptor receives the UTF-16 units of a wide stream. */
        size_t done = 0u;
        while (done < count) {
            uint8_t units[512];
            const size_t chunk = count - done < sizeof(units) / 2u ? count - done : sizeof(units) / 2u;
            for (size_t i = 0u; i < chunk; ++i) win_put16(units + 2u * i, bytes[done + i]);
            const size_t written = win_stream_emit(process, fd, 1u, units, 2u * chunk) / 2u;
            done += written;
            if (written != chunk) break;
        }
        return done;
    }
    const int64_t written = win_crt_stream_write(process, (size_t)fd, bytes, count, 0);
    /* Sentries and flush() synchronize stdout explicitly. Let the host
     * buffer ordinary writes when there is no frontend. */
    if (win_crt_console_channel(process, (size_t)fd) == 2 && !process->emulator->output_callback && fflush(stderr) != 0) return 0u;
    return written > 0 ? (size_t)written : 0u;
}

static xxemul_status win_stream_emit_unit(xxemul_windows *process, int fd, uint8_t element, uint16_t value, int *written)
{
    uint8_t bytes[2];
    win_put16(bytes, value);
    const size_t size = win_stream_units(process, fd, element) ? 2u : 1u;
    if (element == 2u && size == 1u && value > 0x7fu) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    *written = win_stream_emit(process, fd, 1u, bytes, size) == size;
    return XXEMUL_STATUS_OK;
}

static int win_stream_flush_channel(xxemul_windows *process, int fd)
{
    const int channel = win_crt_console_channel(process, (size_t)fd);
    if (fd >= 0 && !win_crt_out_flush(process, (size_t)fd)) return -1;
    if (channel && !process->emulator->output_callback) return fflush(channel == 1 ? stdout : stderr);
    return win_crt_handle(process, (uint64_t)fd) ? 0 : -1;
}

static xxemul_status win_stream_emit_guest(xxemul_windows *process, int fd, uint8_t element, uint64_t data,
                                           uint64_t count, uint64_t *written)
{
    uint8_t bytes[1024];
    *written = 0u;
    if (count > (UINT64_C(256) << 20u)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    while (*written < count) {
        const uint64_t remaining = count - *written;
        const size_t capacity = sizeof(bytes) / element;
        const size_t chunk = remaining < capacity ? (size_t)remaining : capacity;
        if (!win_read(process, data + *written * element, bytes, chunk * element)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (win_stream_units(process, fd, element)) {
            const size_t done = win_stream_emit(process, fd, 1u, bytes, chunk * 2u) / 2u;
            *written += done;
            if (done != chunk) break;
            continue;
        }
        if (element == 2u) {
            for (size_t i = 0u; i < chunk; ++i) {
                const uint16_t value = win_le16(bytes + i * 2u);
                if (value > 0x7fu) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                bytes[i] = (uint8_t)value;
            }
        }
        const size_t done = win_stream_emit(process, fd, 1u, bytes, chunk);
        *written += done;
        if (done != chunk) break;
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_stream_standard_input(xxemul_windows *process, const win_api *api, unsigned operation,
                                               uint64_t buffer, const uint64_t *arg, uint64_t *result)
{
    const uint64_t data = win_stream_module_data(process, api->module);
    const uint64_t previous = data + WIN_STREAM_LAST_INPUT_OFFSET;
    uint64_t pushed = 0u;
    *result = UINT32_MAX;
    if (!data || buffer != data + WIN_STREAM_IN_BUFFER_OFFSET) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (operation == WIN_STREAM_STD_INPUT_PBACK) {
        if (process->crt_fd_pushback[0]) return XXEMUL_STATUS_OK;
        if ((uint32_t)arg[0] == UINT32_MAX) {
            if (!win_load(process, previous, 2u, &pushed)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (!pushed) return XXEMUL_STATUS_OK;
        } else pushed = (uint8_t)arg[0] + 1u;
        if (!win_store(process, previous, 2u, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = pushed - 1u;
    } else {
        uint8_t character = 0u;
        size_t count = 0u;
        const xxemul_status status = win_crt_read_bytes(process, 0u, &character, 1u, &count);
        if (status != XXEMUL_STATUS_OK || !count) return status;
        *result = character;
        if (operation == WIN_STREAM_STD_INPUT_GET)
            return win_store(process, previous, 2u, (unsigned)character + 1u) ?
                   XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
        pushed = (unsigned)character + 1u;
    }
    /* Peeking through cin leaves the same character for a synchronized C
     * stdio operation on stdin. */
    process->crt_fd_pushback[0] = (uint16_t)pushed;
    process->crt_fd_eof[0] = 0u;
    return XXEMUL_STATUS_OK;
}

static int win_stream_emit_padding(xxemul_windows *process, int fd, uint8_t element, uint8_t fill, uint64_t count)
{
    uint8_t bytes[128];
    memset(bytes, fill, sizeof(bytes));
    while (count) {
        const size_t chunk = count < sizeof(bytes) ? (size_t)count : sizeof(bytes);
        if (win_stream_emit(process, fd, element, bytes, chunk) != chunk) return 0;
        count -= chunk;
    }
    return 1;
}

static xxemul_status win_stream_state_set(xxemul_windows *process, const win_stream_layout *layout,
                                          uint64_t ios, uint64_t state)
{
    uint64_t exceptions;
    state &= WIN_IOS_STATE_MASK;
    if (!win_load(process, ios + layout->exceptions, 4u, &exceptions) ||
        !win_store(process, ios + layout->state, 4u, state)) return XXEMUL_STATUS_ADDRESS_FAULT;
    /* The failure class has additional std::system_error base state. */
    if (state & exceptions) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    return XXEMUL_STATUS_OK;
}

static int win_stream_area(xxemul_windows *process, uint8_t word, uint64_t buffer, int put,
                           uint64_t *next_at, uint64_t *count_at, uint64_t *next, uint64_t *count)
{
    const win_stream_layout *layout = win_stream_layout_for(word);
    return win_load(process, buffer + (put ? layout->indirect_write_next : layout->indirect_read_next), word, next_at) &&
           win_load(process, buffer + (put ? layout->indirect_write_count : layout->indirect_read_count), word, count_at) &&
           win_load(process, *next_at, word, next) && win_load(process, *count_at, 4u, count);
}

static int win_stream_step_area_units(xxemul_windows *process, uint8_t word, uint8_t element, uint64_t next_at, uint64_t count_at,
                                uint64_t next, uint64_t count, int64_t change)
{
    return win_store(process, next_at, word, next + (uint64_t)change * element) &&
           win_store(process, count_at, 4u, count - (uint64_t)change);
}

static uint64_t win_stream_method(xxemul_windows *process, uint8_t word, uint64_t buffer, unsigned slot)
{
    uint64_t table, method;
    return win_load(process, buffer, word, &table) && table &&
           win_load(process, table + word * slot, word, &method) ? method : 0u;
}

static xxemul_status win_stream_finish_frame(xxemul_windows *process, win_variant_reference_frame *frame,
                                              uint64_t result, xxemul_status status, xxemul_step_info *info)
{
    win_thread_context *thread = &process->threads[process->thread_current];
    if (frame == &thread->variant_references[thread->variant_reference_depth]) ++thread->variant_reference_depth;
    return win_variant_reference_finish(process, frame, result, status, info);
}

static xxemul_status win_stream_callback_member(xxemul_windows *process, win_variant_reference_frame *frame,
                                                 uint64_t receiver, unsigned slot, const uint64_t *args, unsigned count,
                                                 xxemul_step_info *info)
{
    const uint64_t method = win_stream_method(process, win_word_size(process->emulator), receiver, slot);
    const xxemul_status status = win_guest_member_invoke(process, frame, method, receiver, args, count, info);
    return status == XXEMUL_STATUS_OK ? status : win_stream_finish_frame(process, frame, 0u, status, info);
}

static xxemul_status win_stream_imbue_next(xxemul_windows *process, win_variant_reference_frame *frame,
                                           xxemul_step_info *info)
{
    const uint8_t word = win_word_size(process->emulator);
    const win_stream_layout *layout = win_stream_layout_for(word);
    const uint64_t ios = win_le64(frame->bytes + 12u);
    if (frame->bytes[3] == 2u) {
        uint64_t new_imp, unused;
        if (!win_load(process, frame->retain_method + word, word, &new_imp)) goto fault;
        const xxemul_status status = win_stream_set_locale(process, word, frame->destination + layout->buffer_locale,
                                                            new_imp, &unused);
        if (status != XXEMUL_STATUS_OK) return win_stream_finish_frame(process, frame, 0u, status, info);
        if (unused) return win_locale_destroy_imp(process, frame, unused, frame->source, info);
        return win_stream_finish_frame(process, frame, frame->source, XXEMUL_STATUS_OK, info);
    }
    if (frame->retain) {
        uint64_t next, index, function;
        if (!win_load(process, frame->retain, word, &next) ||
            !win_load(process, frame->retain + word, 4u, &index) ||
            !win_load(process, frame->retain + 2u * word, word, &function)) goto fault;
        frame->retain = next;
        const uint64_t arguments[] = {1u, ios, index};
        const xxemul_status status = win_guest_member_invoke(process, frame, function, 1u,
            word == 4u ? arguments : arguments + 1u, word == 4u ? 3u : 2u, info);
        if (status != XXEMUL_STATUS_OK) return win_stream_finish_frame(process, frame, 0u, status, info);
        if (word == 4u) frame->bytes[0] = 0u; /* event_callback uses cdecl */
        return status;
    }
    if (frame->bytes[2] == WIN_STREAM_IMBUE &&
        !win_load(process, ios + layout->buffer, word, &frame->destination)) goto fault;
    if (frame->destination) {
        frame->bytes[3] = 2u;
        return win_stream_callback_member(process, frame, frame->destination, WIN_STREAMBUF_IMBUE_SLOT,
                                          &frame->retain_method, 1u, info);
    }
    return win_stream_finish_frame(process, frame, frame->source, XXEMUL_STATUS_OK, info);

fault:
    return win_stream_finish_frame(process, frame, 0u, XXEMUL_STATUS_ADDRESS_FAULT, info);
}

static xxemul_status win_stream_imbue_start(xxemul_windows *process, const win_api *api, unsigned operation,
                                            uint64_t object, const uint64_t *arguments, xxemul_step_info *info)
{
    const uint8_t word = api->abi_word_size;
    const win_stream_layout *layout = win_stream_layout_for(word);
    const int buffer = operation == WIN_STREAM_BUFFER_PUBIMBUE;
    const uint64_t field = object + (buffer ? layout->buffer_locale : layout->locale);
    uint64_t old_locale, callbacks = 0u, replacement;
    if (!win_load(process, field, word, &old_locale) ||
        !win_load(process, arguments[1] + word, word, &replacement) ||
        (!buffer && !win_load(process, field - word, word, &callbacks))) return XXEMUL_STATUS_ADDRESS_FAULT;
    xxemul_status status;
    win_variant_reference_frame *frame = win_guest_member_frame(process, WIN_REFERENCE_STREAMBUF,
                                                                api->argument_count, 0u, &status);
    if (!frame) return status;
    status = win_stream_copy_locale(process, word, old_locale, arguments[0]);
    if (status != XXEMUL_STATUS_OK) return status;
    if (!buffer) {
        uint64_t unused;
        status = win_stream_set_locale(process, word, field, replacement, &unused);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    frame->bytes[2] = (uint8_t)operation;
    win_put64(frame->bytes + 12u, object);
    frame->source = arguments[0];
    frame->retain = callbacks;
    frame->retain_method = arguments[1];
    frame->destination = buffer ? object : 0u;
    return win_stream_imbue_next(process, frame, info);
}

static int win_stream_drop_locale_callback(xxemul_windows *process, const win_api *api, uint64_t field,
                                           xxemul_step_info *info, xxemul_status *status)
{
    const uint8_t word = api->abi_word_size;
    uint64_t locale, imp, refs;
    if (!win_load(process, field, word, &locale)) goto fault;
    if (!locale || !win_find_allocation(process, locale)) return 0;
    if (!win_load(process, locale + word, word, &imp) || !win_load(process, imp + word, 4u, &refs)) goto fault;
    if (refs != 1u || imp == win_locale_classic(process, api->module)) return 0;
    win_variant_reference_frame *frame = win_guest_member_frame(process, WIN_REFERENCE_LOCALE,
                                                                api->argument_count, 0u, status);
    if (!frame) return 1;
    if (!win_locale_ref(process, imp, -1, &refs) || !win_store(process, field, word, 0u)) goto fault;
    win_locale_free(process, locale);
    *status = win_locale_destroy_imp(process, frame, imp, 0u, info);
    return 1;

fault:
    *status = XXEMUL_STATUS_ADDRESS_FAULT;
    return 1;
}

enum { WIN_STREAM_OUTPUT_SUFFIX = 4u, WIN_STREAM_OUTPUT_SUFFIX_DONE };

static xxemul_status win_stream_transfer_finish(xxemul_windows *process, win_variant_reference_frame *frame,
                                                uint64_t count, xxemul_step_info *info)
{
    if (frame->mode != WIN_REFERENCE_OSTREAM)
        return win_stream_finish_frame(process, frame, count, XXEMUL_STATUS_OK, info);
    const uint64_t ios = win_le64(frame->bytes + 12u);
    const win_stream_layout *layout = win_stream_layout_for(win_word_size(process->emulator));
    if (count == frame->retain && frame->bytes[3] < 3u) {
        uint64_t flags, state;
        if (!win_load(process, ios + layout->flags, 4u, &flags) ||
            !win_load(process, ios + layout->state, 4u, &state))
            return win_stream_finish_frame(process, frame, 0u, XXEMUL_STATUS_ADDRESS_FAULT, info);
        if (!state && (flags & WIN_IOS_UNITBUF)) {
            frame->retain_method = count;
            frame->bytes[3] = WIN_STREAM_OUTPUT_SUFFIX;
            return win_stream_callback_member(process, frame, frame->destination, WIN_STREAMBUF_SYNC_SLOT, NULL, 0u, info);
        }
    }
    if (frame->bytes[20] && frame->bytes[3] != 3u) {
        frame->retain_method = count;
        frame->bytes[3] = 3u;
        return win_stream_callback_member(process, frame, frame->destination, WIN_STREAMBUF_UNLOCK_SLOT, NULL, 0u, info);
    }
    const xxemul_status status = count == frame->retain ? XXEMUL_STATUS_OK : win_stream_state_set(process, layout, ios, WIN_IOS_BAD);
    return win_stream_finish_frame(process, frame, win_le64(frame->bytes + 4u), status, info);
}

static xxemul_status win_stream_buffer_transfer(xxemul_windows *process, win_variant_reference_frame *frame,
                                                 xxemul_step_info *info)
{
    const uint8_t word = win_word_size(process->emulator);
    const uint8_t element = frame->bytes[21] == 2u ? 2u : 1u;
    const int put = frame->bytes[2] == WIN_STREAM_BUFFER_XSPUTN;
    while (frame->retain_method < frame->retain) {
        uint64_t next_at, count_at, next, count, character;
        if (!win_stream_area(process, word, frame->destination, put, &next_at, &count_at, &next, &count))
            return win_stream_finish_frame(process, frame, 0u, XXEMUL_STATUS_ADDRESS_FAULT, info);
        const uint64_t data = frame->source + frame->retain_method * element;
        if (!next || (int32_t)count <= 0) {
            if (put && !win_load(process, data, element, &character))
                return win_stream_finish_frame(process, frame, 0u, XXEMUL_STATUS_ADDRESS_FAULT, info);
            return win_stream_callback_member(process, frame, frame->destination,
                                               put ? WIN_STREAMBUF_OVERFLOW_SLOT : WIN_STREAMBUF_UFLOW_SLOT,
                                               put ? &character : NULL, put ? 1u : 0u, info);
        }
        const uint64_t remaining = frame->retain - frame->retain_method;
        const size_t chunk = (size_t)(count < remaining ? count : remaining);
        if (!(put ? win_guest_move(process, next, data, chunk * element) : win_guest_move(process, data, next, chunk * element)) ||
            !win_stream_step_area_units(process, word, element, next_at, count_at, next, count, (int64_t)chunk))
            return win_stream_finish_frame(process, frame, 0u, XXEMUL_STATUS_ADDRESS_FAULT, info);
        frame->retain_method += chunk;
    }
    return win_stream_transfer_finish(process, frame, frame->retain_method, info);
}

static xxemul_status win_stream_punct_resume(xxemul_windows *, win_variant_reference_frame *, uint64_t, xxemul_step_info *);

static xxemul_status win_stream_resume(xxemul_windows *process, win_variant_reference_frame *frame,
                                       uint64_t result, xxemul_step_info *info)
{
    const uint8_t word = win_word_size(process->emulator);
    const uint8_t element = frame->bytes[21] == 2u ? 2u : 1u;
    const int eof = element == 2u ? (uint16_t)result == UINT16_MAX : (uint32_t)result == UINT32_MAX;
    if (frame->mode == WIN_REFERENCE_OSTREAM && frame->bytes[3] == WIN_STREAM_OUTPUT_SUFFIX) {
        if ((uint32_t)result == UINT32_MAX) {
            /* The sentry's suffix cannot throw even with a badbit mask. */
            const win_stream_layout *layout = win_stream_layout_for(word);
            const uint64_t state_address = win_le64(frame->bytes + 12u) + layout->state;
            uint64_t state;
            if (!win_load(process, state_address, 4u, &state) ||
                !win_store(process, state_address, 4u, state | WIN_IOS_BAD))
                return win_stream_finish_frame(process, frame, 0u, XXEMUL_STATUS_ADDRESS_FAULT, info);
        }
        if (frame->bytes[2] == WIN_STREAM_OSFX)
            return win_stream_finish_frame(process, frame, 0u, XXEMUL_STATUS_OK, info);
        frame->bytes[3] = WIN_STREAM_OUTPUT_SUFFIX_DONE;
        return win_stream_transfer_finish(process, frame, frame->retain_method, info);
    }
    if (frame->mode == WIN_REFERENCE_OSTREAM && frame->bytes[20]) {
        const unsigned operation = frame->bytes[2];
        if (frame->bytes[3] == 3u) return win_stream_transfer_finish(process, frame, frame->retain_method, info);
        if (operation == WIN_STREAM_BUFFER_XSPUTN) {
            if (frame->bytes[3] == 1u) frame->bytes[3] = 2u;
            else if (eof) return win_stream_transfer_finish(process, frame, frame->retain_method, info);
            else ++frame->retain_method;
            return win_stream_buffer_transfer(process, frame, info);
        }
        if (frame->bytes[3] == 1u) {
            frame->bytes[3] = 2u;
            if (operation == WIN_STREAM_WRITE && frame->retain) {
                const uint64_t args[] = {frame->source, word == 8u ? frame->retain : (uint32_t)frame->retain, frame->retain >> 32u};
                return win_stream_callback_member(process, frame, frame->destination, WIN_STREAMBUF_XSPUTN_SLOT,
                                                   args, word == 8u ? 2u : 3u, info);
            }
            if (operation == WIN_STREAM_WRITE) result = 0u;
            if (operation == WIN_STREAM_FLUSH)
                return win_stream_callback_member(process, frame, frame->destination, WIN_STREAMBUF_SYNC_SLOT, NULL, 0u, info);
            if (operation == WIN_STREAM_PUT) {
                uint64_t next_at, count_at, next, count;
                if (!win_stream_area(process, word, frame->destination, 1, &next_at, &count_at, &next, &count))
                    return win_stream_finish_frame(process, frame, 0u, XXEMUL_STATUS_ADDRESS_FAULT, info);
                if (!next || (int32_t)count <= 0)
                    return win_stream_callback_member(process, frame, frame->destination, WIN_STREAMBUF_OVERFLOW_SLOT,
                                                       &frame->source, 1u, info);
                if (!win_store(process, next, element, frame->source) ||
                    !win_stream_step_area_units(process, word, element, next_at, count_at, next, count, 1))
                    return win_stream_finish_frame(process, frame, 0u, XXEMUL_STATUS_ADDRESS_FAULT, info);
                result = frame->source;
            }
        }
        const uint64_t count = operation == WIN_STREAM_WRITE ? result : operation == WIN_STREAM_PUT ? !eof : (uint32_t)result != UINT32_MAX;
        return win_stream_transfer_finish(process, frame, count, info);
    }
    switch (frame->bytes[2]) {
        case WIN_STREAM_TELLP:
            return win_stream_finish_frame(process, frame, frame->source, XXEMUL_STATUS_OK, info);
        case WIN_STREAM_SEEKP_OFFSET: case WIN_STREAM_SEEKP_POSITION: {
            const uint64_t ios = win_le64(frame->bytes + 12u);
            const win_stream_layout *layout = win_stream_layout_for(word);
            uint64_t offset, position, state;
            if (!win_load(process, frame->source, 8u, &offset) || !win_load(process, frame->source + 8u, 8u, &position) ||
                !win_load(process, ios + layout->state, 4u, &state))
                return win_stream_finish_frame(process, frame, 0u, XXEMUL_STATUS_ADDRESS_FAULT, info);
            const xxemul_status status = offset + position == UINT64_MAX ?
                win_stream_state_set(process, layout, ios, state | WIN_IOS_FAIL) : XXEMUL_STATUS_OK;
            return win_stream_finish_frame(process, frame, win_le64(frame->bytes + 4u), status, info);
        }
        case WIN_STREAM_WRITE:
            return win_stream_transfer_finish(process, frame, result, info);
        case WIN_STREAM_FLUSH:
            return win_stream_transfer_finish(process, frame, (uint32_t)result == UINT32_MAX ? 0u : 1u, info);
        case WIN_STREAM_IMBUE: case WIN_STREAM_BASE_IMBUE: case WIN_STREAM_BUFFER_PUBIMBUE:
            return win_stream_imbue_next(process, frame, info);
        case WIN_STREAM_INSERT_BOOL: case WIN_STREAM_INSERT_I16: case WIN_STREAM_INSERT_U16:
        case WIN_STREAM_INSERT_I32: case WIN_STREAM_INSERT_U32: case WIN_STREAM_INSERT_I64:
        case WIN_STREAM_INSERT_U64: case WIN_STREAM_INSERT_FLOAT: case WIN_STREAM_INSERT_DOUBLE:
            return win_stream_punct_resume(process, frame, result, info);
        case WIN_STREAM_BUFFER_XSPUTN:
        case WIN_STREAM_BUFFER_XSGETN:
            if (eof) return win_stream_transfer_finish(process, frame, frame->retain_method, info);
            if (frame->bytes[2] == WIN_STREAM_BUFFER_XSGETN &&
                !win_store(process, frame->source + frame->retain_method * element, element, result))
                return win_stream_finish_frame(process, frame, 0u, XXEMUL_STATUS_ADDRESS_FAULT, info);
            ++frame->retain_method;
            return win_stream_buffer_transfer(process, frame, info);
        case WIN_STREAM_BUFFER_UFLOW:
        case WIN_STREAM_BUFFER_SNEXTC: {
            if (eof || frame->bytes[3])
                return win_stream_finish_frame(process, frame, (uint32_t)result, XXEMUL_STATUS_OK, info);
            uint64_t next_at, count_at, next, count, character;
            if (!win_stream_area(process, word, frame->destination, 0, &next_at, &count_at, &next, &count))
                return win_stream_finish_frame(process, frame, 0u, XXEMUL_STATUS_ADDRESS_FAULT, info);
            if (frame->bytes[2] == WIN_STREAM_BUFFER_SNEXTC && (!next || (int32_t)count <= 0)) {
                frame->bytes[3] = 1u;
                return win_stream_callback_member(process, frame, frame->destination, WIN_STREAMBUF_UNDERFLOW_SLOT, NULL, 0u, info);
            }
            if (!win_load(process, next, element, &character) ||
                (frame->bytes[2] == WIN_STREAM_BUFFER_UFLOW &&
                 !win_stream_step_area_units(process, word, element, next_at, count_at, next, count, 1)))
                return win_stream_finish_frame(process, frame, 0u, XXEMUL_STATUS_ADDRESS_FAULT, info);
            return win_stream_finish_frame(process, frame, character, XXEMUL_STATUS_OK, info);
        }
        default:
            return win_stream_finish_frame(process, frame, 0u, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, info);
    }
}

static int win_stream_object_callback(xxemul_windows *, const win_api *, unsigned, const uint64_t *,
                                       xxemul_step_info *, xxemul_status *);

enum { WIN_STREAM_OTHER_BUFFER, WIN_STREAM_STRINGBUF, WIN_STREAM_FILEBUF };

static int win_stream_buffer_kind(xxemul_windows *, uint8_t, uint8_t, uint64_t);

static size_t win_stream_file_descriptor(xxemul_windows *process, uint8_t word, uint64_t buffer,
                                         uint64_t next_at, uint64_t count_at)
{
    const size_t fd = win_crt_stream_fd(process, next_at);
    /* A narrow filebuf without a conversion facet uses the FILE's get area. */
    if (fd < 3u || fd == WIN_MAX_CRT_FDS || count_at != next_at + 2u * word ||
        win_stream_buffer_kind(process, word, 1u, buffer) != WIN_STREAM_FILEBUF) return WIN_MAX_CRT_FDS;
    return fd;
}

static int win_stream_file_get(xxemul_windows *process, const win_api *api, unsigned operation,
                               uint64_t buffer, uint64_t next_at, uint64_t count_at,
                               xxemul_step_info *info, xxemul_status *status)
{
    const uint8_t word = api->abi_word_size;
    const size_t fd = win_stream_file_descriptor(process, word, buffer, next_at, count_at);
    if (fd == WIN_MAX_CRT_FDS) return 0;
    xxemul *emulator = process->emulator;
    const uint64_t pc = emulator->x86.ip, sp = emulator->x86.gpr[XXEMUL_X86_RSP];
    uint64_t return_ip;
    if (!win_load(process, sp, word, &return_ip)) {
        *status = XXEMUL_STATUS_ADDRESS_FAULT;
        return 1;
    }
    uint8_t bytes[2];
    size_t read;
    const size_t count = operation == WIN_STREAM_BUFFER_SNEXTC ? 2u : 1u;
    *status = win_crt_read_bytes(process, fd, bytes, count, &read);
    if (*status != XXEMUL_STATUS_OK) return 1;
    uint32_t character = UINT32_MAX;
    if (read == count) {
        character = bytes[count - 1u];
        if (operation != WIN_STREAM_BUFFER_SBUMPC) {
            process->crt_fd_pushback[fd] = (uint16_t)(character + 1u);
            process->crt_fd_eof[fd] = 0u;
        }
    }
    emulator->x86.ip = return_ip;
    emulator->x86.gpr[XXEMUL_X86_RSP] += word;
    emulator->x86.gpr[XXEMUL_X86_RAX] = character;
    win_seh_step_info(process, info, pc);
    return 1;
}

static int win_stream_callback(xxemul_windows *process, const win_api *api, unsigned operation,
                                const uint64_t *arg, xxemul_step_info *info, xxemul_status *status)
{
    const uint8_t word = api->abi_word_size;
    const uint8_t element = operation & WIN_STREAM_WIDE ? 2u : 1u;
    const uint64_t buffer = word == 4u ? (uint32_t)process->emulator->x86.gpr[XXEMUL_X86_RCX] : arg[0];
    const uint64_t pc = process->emulator->x86.ip;
    unsigned slot;
    operation &= ~(unsigned)WIN_STREAM_WIDE;
    switch (operation) {
        case WIN_STREAM_APPLY_OSTREAM_MANIPULATOR:
        case WIN_STREAM_APPLY_IOS_MANIPULATOR: {
            uint64_t target = buffer;
            const uint64_t callback = arg[word == 4u ? 0u : 1u];
            if (operation == WIN_STREAM_APPLY_IOS_MANIPULATOR && !win_stream_ios_base(process, word, buffer, &target)) {
                *status = XXEMUL_STATUS_ADDRESS_FAULT;
                return 1;
            }
            *status = win_guest_reference_call(process, callback, target,
                                               operation == WIN_STREAM_APPLY_IOS_MANIPULATOR ? buffer : 0u, info);
            return 1;
        }
        case WIN_STREAM_IMBUE: case WIN_STREAM_BASE_IMBUE: case WIN_STREAM_BUFFER_PUBIMBUE:
            *status = win_stream_imbue_start(process, api, operation, buffer, word == 8u ? arg + 1u : arg, info);
            return 1;
        case WIN_STREAM_WIDEN: {
            const win_stream_layout *layout = win_stream_layout_for(word);
            uint64_t locale, locimp, facet;
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            if (!win_load(process, buffer + layout->locale, word, &locale) ||
                !win_load(process, locale + word, word, &locimp)) return 1;
            const uint64_t classic = win_locale_classic(process, api->module);
            if (locimp == classic) return 0;
            const uint64_t data = classic - WIN_LOC_CLASSIC_IMP;
            if (!win_locale_lookup_facet(process, data, locimp, element == 2u ? WIN_LOC_ID_WCTYPE : WIN_LOC_ID_CTYPE,
                                         &facet)) return 1;
            if (!facet) facet = data + (element == 2u ? WIN_LOC_CLASSIC_WCHAR : WIN_LOC_CLASSIC_CHAR);
            if (win_msvcp_vcall(process, facet, element == 2u ? 12u : 8u)) {
                win_seh_step_info(process, info, pc);
                *status = XXEMUL_STATUS_OK;
            }
            return 1;
        }
        case WIN_STREAM_IOS_DTOR: case WIN_STREAM_COMPLETE_DTOR: case WIN_STREAM_BUFFER_DTOR: {
            const win_stream_layout *layout = win_stream_layout_for(word);
            uint64_t object = buffer;
            if (operation == WIN_STREAM_COMPLETE_DTOR && !win_stream_ios_base(process, word, buffer, &object)) {
                *status = XXEMUL_STATUS_ADDRESS_FAULT;
                return 1;
            }
            const uint64_t field = object + (operation == WIN_STREAM_BUFFER_DTOR ? layout->buffer_locale : layout->locale);
            return win_stream_drop_locale_callback(process, api, field, info, status);
        }
        case WIN_STREAM_PUT_BLOCK: slot = WIN_STREAMBUF_XSPUTN_SLOT; break;
        case WIN_STREAM_PUBSYNC: slot = WIN_STREAMBUF_SYNC_SLOT; break;
        case WIN_STREAM_BUFFER_XSPUTN:
        case WIN_STREAM_BUFFER_XSGETN:
        case WIN_STREAM_BUFFER_UFLOW:
        case WIN_STREAM_BUFFER_SNEXTC: {
            if (operation == WIN_STREAM_BUFFER_SNEXTC) {
                uint64_t next_at, count_at, next, count;
                if (!win_stream_area(process, word, buffer, 0, &next_at, &count_at, &next, &count)) {
                    *status = XXEMUL_STATUS_ADDRESS_FAULT;
                    return 1;
                }
                if (element == 1u && (!next || (int32_t)count <= 0) &&
                    win_stream_file_get(process, api, operation, buffer, next_at, count_at, info, status)) return 1;
                if (next && (int32_t)count > 1) return 0;
                if (next && (int32_t)count == 1) {
                    if (!win_stream_step_area_units(process, word, element, next_at, count_at, next, count, 1)) {
                        *status = XXEMUL_STATUS_ADDRESS_FAULT;
                        return 1;
                    }
                    slot = WIN_STREAMBUF_UNDERFLOW_SLOT;
                    break;
                }
            }
            win_variant_reference_frame *frame = win_guest_member_frame(process, WIN_REFERENCE_STREAMBUF,
                                                                       api->argument_count, 0u, status);
            if (!frame) return 1;
            frame->destination = buffer;
            frame->bytes[2] = (uint8_t)operation;
            frame->bytes[21] = element;
            if (operation == WIN_STREAM_BUFFER_XSPUTN || operation == WIN_STREAM_BUFFER_XSGETN) {
                const uint64_t *explicit_args = word == 8u ? arg + 1u : arg;
                frame->source = explicit_args[0];
                const uint64_t count = win_stream_argument64(word, explicit_args + 1u);
                frame->retain = (int64_t)count > 0 ? count : 0u;
                *status = win_stream_buffer_transfer(process, frame, info);
            } else {
                *status = win_stream_callback_member(process, frame, buffer,
                    operation == WIN_STREAM_BUFFER_UFLOW ? WIN_STREAMBUF_UNDERFLOW_SLOT : WIN_STREAMBUF_UFLOW_SLOT,
                    NULL, 0u, info);
            }
            return 1;
        }
        case WIN_STREAM_BUFFER_SGETC:
        case WIN_STREAM_BUFFER_SBUMPC: {
            uint64_t next_at, count_at, next, count;
            if (!win_stream_area(process, word, buffer, 0, &next_at, &count_at, &next, &count)) {
                *status = XXEMUL_STATUS_ADDRESS_FAULT;
                return 1;
            }
            if (next && (int32_t)count > 0) return 0;
            if (element == 1u && win_stream_file_get(process, api, operation, buffer, next_at, count_at, info, status)) return 1;
            slot = operation == WIN_STREAM_BUFFER_SGETC ? WIN_STREAMBUF_UNDERFLOW_SLOT : WIN_STREAMBUF_UFLOW_SLOT;
            break;
        }
        case WIN_STREAM_PUT_CHAR: {
            uint64_t next_at, count_at, next, count;
            if (!win_stream_area(process, word, buffer, 1, &next_at, &count_at, &next, &count)) {
                *status = XXEMUL_STATUS_ADDRESS_FAULT;
                return 1;
            }
            if (next && (int32_t)count > 0) return 0;
            const uint64_t character = arg[word == 8u ? 1u : 0u] & (element == 2u ? UINT16_MAX : UINT8_MAX);
            if (word == 8u) process->emulator->x86.gpr[XXEMUL_X86_RDX] = character;
            else if (!win_store(process, process->emulator->x86.gpr[XXEMUL_X86_RSP] + 4u, 4u, character)) {
                *status = XXEMUL_STATUS_ADDRESS_FAULT;
                return 1;
            }
            slot = WIN_STREAMBUF_OVERFLOW_SLOT;
            break;
        }
        default: return win_stream_object_callback(process, api, operation | (element == 2u ? WIN_STREAM_WIDE : 0u), arg, info, status);
    }
    /* These wrappers return the virtual result unchanged. Keep their guest
     * return address in place so exceptions reach the same caller. */
    *status = win_msvcp_vcall(process, buffer, slot) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
    win_seh_step_info(process, info, pc);
    return 1;
}

static size_t win_stream_integer(char *text, uint64_t value, unsigned bits, int is_signed, unsigned flags)
{
    const unsigned basefield = flags & WIN_IOS_BASEFIELD;
    const unsigned base = basefield == WIN_IOS_OCT ? 8u : basefield == WIN_IOS_HEX ? 16u : 10u;
    const char *digits = flags & WIN_IOS_UPPERCASE ? "0123456789ABCDEF" : "0123456789abcdef";
    const uint64_t mask = UINT64_MAX >> (64u - bits);
    size_t count = 0u, digit_count = 0u;
    char reversed[24];
    value &= mask;
    if (base == 10u && is_signed) {
        if (value & (UINT64_C(1) << (bits - 1u))) {
            text[count++] = '-';
            value = (0u - value) & mask;
        } else if (flags & WIN_IOS_SHOWPOS) text[count++] = '+';
    } else if (base != 10u && value && (flags & WIN_IOS_SHOWBASE)) {
        text[count++] = '0';
        if (base == 16u) text[count++] = flags & WIN_IOS_UPPERCASE ? 'X' : 'x';
    }
    do {
        reversed[digit_count++] = digits[value % base];
        value /= base;
    } while (value);
    while (digit_count) text[count++] = reversed[--digit_count];
    return count;
}

static int win_stream_float(xxemul_windows *process, uint8_t word, unsigned operation, const uint64_t *arg,
                            unsigned flags, int64_t precision, const xxemul_x86_state *state, char *text, size_t size)
{
    char spec[32];
    size_t length = 0u;
    uint64_t encoded;
    double value;
    if (word == 4u) encoded = operation == WIN_STREAM_INSERT_FLOAT ? arg[0] : win_stream_argument64(word, arg);
    else {
        const uint8_t *xmm = state->xmm[1];
        encoded = 0u;
        for (unsigned i = 0u; i < 8u; ++i) encoded |= (uint64_t)xmm[i] << (8u * i);
    }
    if (operation == WIN_STREAM_INSERT_FLOAT) {
        const uint32_t bits = (uint32_t)encoded;
        float single;
        memcpy(&single, &bits, sizeof(single));
        value = single;
    } else memcpy(&value, &encoded, sizeof(value));

    spec[length++] = '%';
    if (flags & WIN_IOS_SHOWPOS) spec[length++] = '+';
    if ((flags & WIN_IOS_SHOWPOINT) && value - value == 0.0) spec[length++] = '#'; /* not inf or nan */
    const unsigned floatfield = flags & WIN_IOS_FLOATFIELD;
    if (floatfield != WIN_IOS_FLOATFIELD) {
        if (precision < 0) precision = 6;
        if (precision > 1024) return -1;
        const int chars = snprintf(spec + length, sizeof(spec) - length, ".%d", (int)precision);
        if (chars < 0 || (size_t)chars >= sizeof(spec) - length - 1u) return -1;
        length += (size_t)chars;
    }
    char format = floatfield == WIN_IOS_FIXED ? 'f' : floatfield == WIN_IOS_SCIENTIFIC ? 'e' :
                  floatfield == WIN_IOS_FLOATFIELD ? 'a' : 'g';
    if (flags & WIN_IOS_UPPERCASE) format = (char)(format - 'a' + 'A');
    spec[length++] = format;
    spec[length] = '\0';
    return win_crt_print_fp(process, WIN_FORMAT_UCRT | UINT64_C(0x20), text, size, spec, value);
}

typedef struct win_stream_field {
    char text[1440];
    size_t length, prefix;
    uint64_t padding;
    unsigned adjust;
    uint16_t fill;
} win_stream_field;

static xxemul_status win_stream_format(xxemul_windows *process, const win_stream_layout *layout, uint8_t word,
                                       uint8_t element, uint64_t ios, unsigned operation, const uint64_t *arg, uint64_t flags,
                                       const xxemul_x86_state *state, win_stream_field *field)
{
    char *text = field->text;
    size_t length, prefix = 0u;
    uint64_t width, precision, fill;
    if (!win_load(process, ios + layout->width, 8u, &width) ||
        !win_load(process, ios + layout->precision, 8u, &precision) ||
        !win_load(process, ios + layout->fill, element, &fill)) return XXEMUL_STATUS_ADDRESS_FAULT;

    if (operation == WIN_STREAM_INSERT_FLOAT || operation == WIN_STREAM_INSERT_DOUBLE) {
        const int count = win_stream_float(process, word, operation, arg, (unsigned)flags,
                                           (int64_t)precision, state, text, sizeof(field->text));
        if (count < 0 || (size_t)count >= sizeof(field->text)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        length = (size_t)count;
    } else if (operation == WIN_STREAM_INSERT_POINTER) {
        const int count = snprintf(text, sizeof(field->text), "%0*llX", word * 2, (unsigned long long)arg[0]);
        if (count < 0 || (size_t)count >= sizeof(field->text)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        length = (size_t)count;
    } else if (operation == WIN_STREAM_INSERT_BOOL && (flags & WIN_IOS_BOOLALPHA)) {
        const char *word_text = (uint8_t)arg[0] ? "true" : "false";
        length = strlen(word_text);
        memcpy(text, word_text, length);
        if ((flags & WIN_IOS_ADJUSTFIELD) == WIN_IOS_INTERNAL) flags &= ~(uint64_t)WIN_IOS_ADJUSTFIELD;
    } else {
        const unsigned integer_bits = operation == WIN_STREAM_INSERT_I16 || operation == WIN_STREAM_INSERT_U16 ? 16u :
                                      operation == WIN_STREAM_INSERT_I64 || operation == WIN_STREAM_INSERT_U64 ? 64u : 32u;
        const int signed_integer = operation == WIN_STREAM_INSERT_I16 || operation == WIN_STREAM_INSERT_I32 ||
                                   operation == WIN_STREAM_INSERT_I64 || operation == WIN_STREAM_INSERT_BOOL;
        const uint64_t value = integer_bits == 64u ? win_stream_argument64(word, arg) :
                               operation == WIN_STREAM_INSERT_BOOL ? (uint8_t)arg[0] != 0u : arg[0];
        length = win_stream_integer(text, value, integer_bits, signed_integer, (unsigned)flags);
    }

    if ((int64_t)width > (int64_t)WIN_MAX_IO) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    field->padding = (int64_t)width > (int64_t)length ? width - length : 0u;
    if (!win_store(process, ios + layout->width, 8u, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    field->adjust = (unsigned)flags & WIN_IOS_ADJUSTFIELD;
    if (field->adjust == WIN_IOS_INTERNAL) {
        if (length && (text[0] == '+' || text[0] == '-')) prefix = 1u;
        if (length >= prefix + 2u && text[prefix] == '0' &&
            (text[prefix + 1u] == 'x' || text[prefix + 1u] == 'X')) prefix += 2u;
    }
    field->length = length;
    field->prefix = prefix;
    field->fill = (uint16_t)fill;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_stream_render(xxemul_windows *process, const win_stream_layout *layout, uint8_t word,
                                       uint8_t element, uint64_t ios, int fd, unsigned operation, const uint64_t *arg, uint64_t flags)
{
    win_stream_field field;
    const xxemul_status status = win_stream_format(process, layout, word, element, ios, operation, arg, flags,
                                                   &process->emulator->x86, &field);
    if (status != XXEMUL_STATUS_OK) return status;
    if (element == 2u && field.padding && field.fill > 0x7fu) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    const uint8_t *text = (const uint8_t *)field.text;
    uint8_t padded[256];
    if (!field.padding)
        return win_stream_emit(process, fd, element, text, field.length) == field.length ? XXEMUL_STATUS_OK :
            win_stream_state_set(process, layout, ios, WIN_IOS_BAD);
    if (field.length <= sizeof(padded) && field.padding <= sizeof(padded) - field.length) {
        const size_t padding = (size_t)field.padding;
        const size_t offset = field.adjust == WIN_IOS_LEFT ? field.length : field.prefix;
        const size_t length = field.length + padding;
        memcpy(padded, text, offset);
        memset(padded + offset, (uint8_t)field.fill, padding);
        memcpy(padded + offset + padding, text + offset, field.length - offset);
        return win_stream_emit(process, fd, element, padded, length) == length ? XXEMUL_STATUS_OK :
            win_stream_state_set(process, layout, ios, WIN_IOS_BAD);
    }
    if (win_stream_emit(process, fd, element, text, field.prefix) != field.prefix ||
        (field.adjust != WIN_IOS_LEFT && !win_stream_emit_padding(process, fd, element, (uint8_t)field.fill, field.padding)) ||
        win_stream_emit(process, fd, element, text + field.prefix, field.length - field.prefix) != field.length - field.prefix ||
        (field.adjust == WIN_IOS_LEFT && !win_stream_emit_padding(process, fd, element, (uint8_t)field.fill, field.padding)))
        return win_stream_state_set(process, layout, ios, WIN_IOS_BAD);
    return XXEMUL_STATUS_OK;
}

static int win_stream_buffer_kind(xxemul_windows *process, uint8_t word, uint8_t element, uint64_t buffer)
{
    static const char string_tag[] = ".?AV?$basic_stringbuf@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@";
    static const char wide_string_tag[] = ".?AV?$basic_stringbuf@_WU?$char_traits@_W@std@@V?$allocator@_W@2@@std@@";
    static const char file_tag[] = ".?AV?$basic_filebuf@DU?$char_traits@D@std@@@std@@";
    static const char wide_file_tag[] = ".?AV?$basic_filebuf@_WU?$char_traits@_W@std@@@std@@";
    uint64_t table, locator, descriptor;
    char name[sizeof(wide_string_tag) + 1u];
    if (!win_load(process, buffer, word, &table) || table < word ||
        !xxemul_windows_memory_access(process, table - word, word, 0u, 1) ||
        !win_load(process, table - word, word, &locator) || !locator) return 0;
    if (word == 8u) {
        uint64_t signature, self_rva, type_rva;
        if (!xxemul_windows_memory_access(process, locator, 24u, 0u, 1) ||
            !win_load(process, locator, 4u, &signature) || signature != 1u ||
            !win_load(process, locator + 12u, 4u, &type_rva) || !win_load(process, locator + 20u, 4u, &self_rva)) return 0;
        descriptor = locator - self_rva + type_rva;
    } else if (!xxemul_windows_memory_access(process, locator, 16u, 0u, 1) ||
               !win_load(process, locator + 12u, 4u, &descriptor)) return 0;
    const size_t file_size = element == 2u ? sizeof(wide_file_tag) : sizeof(file_tag);
    const size_t string_size = element == 2u ? sizeof(wide_string_tag) : sizeof(string_tag);
    const uint64_t tag = descriptor + 2u * word;
    if (!descriptor) return WIN_STREAM_OTHER_BUFFER;
    if (win_read(process, tag, name, file_size) && !memcmp(name, element == 2u ? wide_file_tag : file_tag, file_size))
        return WIN_STREAM_FILEBUF;
    if (win_read(process, tag, name, string_size) && !memcmp(name, element == 2u ? wide_string_tag : string_tag, string_size))
        return WIN_STREAM_STRINGBUF;
    return WIN_STREAM_OTHER_BUFFER;
}

#include "xxemul_windows_msvcp_numpunct.inc"

static int win_stream_object_callback(xxemul_windows *process, const win_api *api, unsigned operation,
                                       const uint64_t *arguments, xxemul_step_info *info, xxemul_status *status)
{
    const uint8_t element = operation & WIN_STREAM_WIDE ? 2u : 1u;
    operation &= ~(unsigned)WIN_STREAM_WIDE;
    const int formatted = operation >= WIN_STREAM_INSERT_BOOL && operation <= WIN_STREAM_INSERT_POINTER;
    const int seek = operation == WIN_STREAM_TELLP || operation == WIN_STREAM_SEEKP_OFFSET || operation == WIN_STREAM_SEEKP_POSITION;
    const int suffix = operation == WIN_STREAM_OSFX;
    if (!formatted && !seek && !suffix && operation != WIN_STREAM_PUT &&
        operation != WIN_STREAM_WRITE && operation != WIN_STREAM_FLUSH) return 0;
    const uint8_t word = api->abi_word_size;
    const win_stream_layout *layout = win_stream_layout_for(word);
    const uint64_t stream = word == 4u ? (uint32_t)process->emulator->x86.gpr[XXEMUL_X86_RCX] : arguments[0];
    const uint64_t *arg = word == 4u ? arguments : arguments + 1u;
    uint64_t ios, state, flags, buffer, tie;
    if (!win_stream_ios_base(process, word, stream, &ios) || !win_load(process, ios + layout->state, 4u, &state) ||
        !win_load(process, ios + layout->buffer, word, &buffer) || !win_load(process, ios + layout->flags, 4u, &flags) ||
        !win_load(process, ios + layout->tie, word, &tie)) {
        *status = XXEMUL_STATUS_ADDRESS_FAULT;
        return 1;
    }
    if (seek && (state & (WIN_IOS_FAIL | WIN_IOS_BAD))) return 0;
    if ((!seek && state) || !buffer || (!suffix && tie && tie != stream) || (suffix && !(flags & WIN_IOS_UNITBUF))) return 0;
    const int fd = win_stream_channel(process, api->module, buffer);
    if (formatted && win_stream_punct_start(process, api, operation, element, stream, ios, buffer, fd,
                                            flags, arg, info, status)) return 1;
    if (fd) return 0;
    const int kind = win_stream_buffer_kind(process, word, element, buffer);
    const int custom = !seek && kind != WIN_STREAM_STRINGBUF;

    /* A stringbuf has the standard put-area behavior. Its virtual overflow
     * still executes in the guest, including allocation and pointer updates. */
    uint8_t bytes[4096];
    size_t scratch = seek ? 24u : 0u;
    if (formatted) {
        win_stream_field field;
        *status = win_stream_format(process, layout, word, element, ios, operation, arg, flags,
                                    &process->emulator->x86, &field);
        if (*status != XXEMUL_STATUS_OK) return 1;
        if (field.padding > sizeof(bytes) / element - field.length) {
            *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            return 1;
        }
        const size_t padding = (size_t)field.padding;
        scratch = field.length + padding;
        const size_t pad_at = field.adjust == WIN_IOS_LEFT ? field.length : field.prefix;
        for (size_t i = 0u; i < scratch; ++i) {
            const uint16_t value = i >= pad_at && i < pad_at + padding ? field.fill :
                (uint8_t)field.text[i < pad_at ? i : i - padding];
            if (element == 2u) win_put16(bytes + i * 2u, value);
            else bytes[i] = (uint8_t)value;
        }
    } else if (operation == WIN_STREAM_PUT && !custom) {
        if (element == 2u) win_put16(bytes, (uint16_t)arg[0]);
        else bytes[0] = (uint8_t)arg[0];
        scratch = 1u;
    }
    win_variant_reference_frame *frame = win_guest_member_frame(process, WIN_REFERENCE_OSTREAM, api->argument_count,
                                                               seek ? scratch : scratch * element, status);
    if (!frame) return 1;
    frame->destination = buffer;
    frame->bytes[21] = element;
    win_put64(frame->bytes + 4u, stream);
    win_put64(frame->bytes + 12u, ios);
    if (suffix) {
        frame->bytes[2] = WIN_STREAM_OSFX;
        frame->bytes[3] = WIN_STREAM_OUTPUT_SUFFIX;
        *status = win_stream_callback_member(process, frame, buffer, WIN_STREAMBUF_SYNC_SLOT, NULL, 0u, info);
    } else if (custom) {
        frame->bytes[2] = (uint8_t)(formatted ? WIN_STREAM_BUFFER_XSPUTN : operation);
        frame->bytes[3] = 1u;
        frame->bytes[20] = 1u;
        frame->source = operation == WIN_STREAM_PUT ? arg[0] & (element == 2u ? UINT16_MAX : UINT8_MAX) :
                        operation == WIN_STREAM_WRITE ? arg[0] : 0u;
        frame->retain = 1u;
        if (formatted) {
            frame->source = frame->call_sp + 64u;
            frame->retain = scratch;
            if (!win_write(process, frame->source, bytes, scratch * element)) {
                *status = XXEMUL_STATUS_ADDRESS_FAULT;
                return 1;
            }
        } else if (operation == WIN_STREAM_WRITE) {
            const uint64_t length = win_stream_argument64(word, arg + 1u);
            frame->retain = (int64_t)length > 0 ? length : 0u;
        }
        *status = win_stream_callback_member(process, frame, buffer, WIN_STREAMBUF_LOCK_SLOT, NULL, 0u, info);
    } else if (seek) {
        const int position = operation == WIN_STREAM_SEEKP_POSITION;
        uint64_t forwarded[8] = {0};
        unsigned count;
        frame->bytes[2] = (uint8_t)operation;
        frame->source = operation == WIN_STREAM_TELLP ? arg[0] : frame->call_sp + 64u;
        forwarded[0] = frame->source;
        if (operation == WIN_STREAM_TELLP) {
            forwarded[word == 8u ? 2u : 3u] = 1u; /* cur */
            count = word == 8u ? 4u : 5u;
        } else {
            count = position ? word == 8u ? 3u : 8u : word == 8u ? 4u : 5u;
            for (unsigned i = 1u; i + 1u < count; ++i) forwarded[i] = arg[i - 1u];
        }
        forwarded[count - 1u] = 2u; /* out */
        *status = win_stream_callback_member(process, frame, buffer,
            position ? WIN_STREAMBUF_SEEKPOS_SLOT : WIN_STREAMBUF_SEEKOFF_SLOT, forwarded, count, info);
    } else if (operation == WIN_STREAM_WRITE) {
        const uint64_t size = win_stream_argument64(word, arg + 1u);
        frame->bytes[2] = WIN_STREAM_WRITE;
        if ((int64_t)size <= 0) *status = win_stream_finish_frame(process, frame, stream, XXEMUL_STATUS_OK, info);
        else {
            frame->retain = size;
            *status = win_stream_callback_member(process, frame, buffer, WIN_STREAMBUF_XSPUTN_SLOT, arg, word == 8u ? 2u : 3u, info);
        }
    } else if (operation == WIN_STREAM_FLUSH) {
        frame->bytes[2] = WIN_STREAM_FLUSH;
        frame->retain = 1u;
        *status = win_stream_callback_member(process, frame, buffer, WIN_STREAMBUF_SYNC_SLOT, NULL, 0u, info);
    } else {
        frame->bytes[2] = WIN_STREAM_BUFFER_XSPUTN;
        frame->source = frame->call_sp + 64u;
        frame->retain = scratch;
        if (!win_write(process, frame->source, bytes, scratch * element)) *status = XXEMUL_STATUS_ADDRESS_FAULT;
        else *status = win_stream_buffer_transfer(process, frame, info);
    }
    return 1;
}

static xxemul_status win_stream_ostream(xxemul_windows *process, const win_api *api, unsigned operation,
                                        uint8_t element, uint64_t stream, const uint64_t *arg, uint64_t *result)
{
    const uint8_t word = api->abi_word_size;
    const win_stream_layout *layout = win_stream_layout_for(word);
    uint64_t ios, state, flags, buffer, tie;
    *result = operation == WIN_STREAM_OSFX ? 0u : stream;
    if (!win_stream_ios_base(process, word, stream, &ios) ||
        !win_load(process, ios + layout->state, 4u, &state) ||
        !win_load(process, ios + layout->flags, 4u, &flags)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (state) {
        if (operation == WIN_STREAM_PUT || operation == WIN_STREAM_WRITE)
            return win_stream_state_set(process, layout, ios, state | WIN_IOS_BAD);
        if (operation != WIN_STREAM_FLUSH && operation != WIN_STREAM_OSFX)
            return win_stream_state_set(process, layout, ios, state);
        return XXEMUL_STATUS_OK;
    }
    if (operation == WIN_STREAM_OSFX && !(flags & WIN_IOS_UNITBUF)) return XXEMUL_STATUS_OK;
    if (!win_load(process, ios + layout->buffer, word, &buffer) ||
        !win_load(process, ios + layout->tie, word, &tie)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (!buffer && operation == WIN_STREAM_FLUSH) return XXEMUL_STATUS_OK;
    const int fd = win_stream_channel(process, api->module, buffer);
    if (!fd) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (tie && tie != stream && operation != WIN_STREAM_OSFX) {
        uint64_t tied_ios, tied_buffer, tied_state, tied_tie;
        if (!win_stream_ios_base(process, word, tie, &tied_ios) ||
            !win_load(process, tied_ios + layout->buffer, word, &tied_buffer) ||
            !win_load(process, tied_ios + layout->state, 4u, &tied_state) ||
            !win_load(process, tied_ios + layout->tie, word, &tied_tie)) return XXEMUL_STATUS_ADDRESS_FAULT;
        const int tied_fd = win_stream_channel(process, api->module, tied_buffer);
        if (tied_tie && tied_tie != tie) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (!tied_state && tied_buffer) {
            if (!tied_fd) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (win_stream_flush_channel(process, tied_fd) != 0) {
                xxemul_status status = win_stream_state_set(process, layout, tied_ios, WIN_IOS_BAD);
                if (status != XXEMUL_STATUS_OK) return status;
            }
        }
    }

    int success = 1;
    if (operation == WIN_STREAM_FLUSH || operation == WIN_STREAM_OSFX) {
        success = win_stream_flush_channel(process, fd) == 0;
    } else if (operation == WIN_STREAM_PUT) {
        success = 0;
        const xxemul_status status = win_stream_emit_unit(process, fd, element, (uint16_t)arg[0], &success);
        if (status != XXEMUL_STATUS_OK) return status;
    } else if (operation == WIN_STREAM_WRITE) {
        const uint64_t size = win_stream_argument64(word, arg + 1u);
        const uint64_t count = (int64_t)size > 0 ? size : 0u;
        uint64_t written;
        const xxemul_status status = win_stream_emit_guest(process, fd, element, arg[0], count, &written);
        if (status != XXEMUL_STATUS_OK) return status;
        success = written == count;
    } else {
        const xxemul_status status = win_stream_render(process, layout, word, element, ios, fd, operation, arg, flags);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    if (success && operation != WIN_STREAM_OSFX && (flags & WIN_IOS_UNITBUF))
        success = win_stream_flush_channel(process, fd) == 0;
    if (!success) return win_stream_state_set(process, layout, ios, WIN_IOS_BAD);
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_stream_call(xxemul_windows *process, const win_api *api, unsigned operation,
                                      const uint64_t *arg, uint64_t *result)
{
    const uint8_t word = api->abi_word_size;
    const uint8_t element = operation & WIN_STREAM_WIDE ? 2u : 1u;
    const win_stream_layout *layout = win_stream_layout_for(word);
    uint64_t old, number, buffer, state, address;
    *result = 0u;
    operation &= ~(unsigned)WIN_STREAM_WIDE;
    if (operation == WIN_STREAM_SYNC_STDIO) {
        /* MSVC preserves the flag without replacing its standard filebufs. */
        const uint64_t data = win_stream_module_data(process, api->module);
        const uint64_t cell = data + WIN_STREAM_SYNC_STDIO_OFFSET;
        return data && win_load(process, cell, 1u, result) && win_store(process, cell, 1u, (uint8_t)arg[0] != 0u) ?
            XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
    }
    if (operation == WIN_STREAM_MAKE_WIDTH || operation == WIN_STREAM_MAKE_PRECISION || operation == WIN_STREAM_MAKE_BASE) {
        /* These _Smanip objects are returned in caller-provided storage.
         * Their inlined inserters invoke this callback with the ios_base. */
        const char *name = operation == WIN_STREAM_MAKE_WIDTH ? "__xxemul_StreamApplyWidth" :
                           operation == WIN_STREAM_MAKE_PRECISION ? "__xxemul_StreamApplyPrecision" : "__xxemul_StreamApplyBase";
        const uint64_t apply = win_resolve(process, api->module, name);
        const int base = operation == WIN_STREAM_MAKE_BASE;
        if (!apply || !win_store(process, arg[0], word, apply) ||
            !win_store(process, arg[0] + (base ? word : 8u), base ? 4u : 8u,
                       base ? arg[1] : win_stream_argument64(word, arg + 1u)))
            return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = arg[0];
        return XXEMUL_STATUS_OK;
    }
    if (operation == WIN_STREAM_APPLY_WIDTH || operation == WIN_STREAM_APPLY_PRECISION) {
        address = arg[0] + (operation == WIN_STREAM_APPLY_WIDTH ? layout->width : layout->precision);
        return win_store(process, address, 8u, win_stream_argument64(word, arg + 1u)) ?
               XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
    }
    if (operation == WIN_STREAM_APPLY_BASE) {
        const unsigned base = (uint32_t)arg[1];
        const unsigned flags = base == 8u ? WIN_IOS_OCT : base == 10u ? WIN_IOS_DEC : base == 16u ? WIN_IOS_HEX : 0u;
        address = arg[0] + layout->flags;
        return win_load(process, address, 4u, &old) &&
               win_store(process, address, 4u, (old & ~(uint64_t)WIN_IOS_BASEFIELD) | flags) ?
            XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
    }
    const uint64_t self = word == 4u ? (uint32_t)process->emulator->x86.gpr[XXEMUL_X86_RCX] : *arg++;
    switch (operation) {
        case WIN_STREAM_IOS_CTOR:
            *result = self;
            return win_stream_ios_default(process, api, self);
        case WIN_STREAM_IOS_DTOR:
            return win_stream_drop_locale(process, api, self + layout->locale);
        case WIN_STREAM_COMPLETE_DTOR:
            if (!win_stream_ios_base(process, word, self, &address)) return XXEMUL_STATUS_ADDRESS_FAULT;
            return win_stream_drop_locale(process, api, address + layout->locale);
        case WIN_STREAM_OSTREAM_CTOR: case WIN_STREAM_ISTREAM_CTOR: case WIN_STREAM_IOSTREAM_CTOR: {
            const uint64_t data = win_stream_module_data(process, api->module);
            const int combined = operation == WIN_STREAM_IOSTREAM_CTOR;
            const int input = operation != WIN_STREAM_OSTREAM_CTOR;
            const unsigned vbase = input ? WIN_STREAM_ISTREAM_VBASE : layout->virtual_ios;
            const unsigned vbtable = combined ? WIN_STREAM_IOSTREAM_IBASE_VBTABLE_OFFSET :
                                     input ? WIN_STREAM_ISTREAM_VBTABLE_OFFSET : WIN_STREAM_VBTABLE_OFFSET;
            uint64_t ios;
            if (!combined && arg[1]) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (arg[combined ? 1u : 2u]) {
                if (!data || !win_store(process, self, word, data + vbtable) ||
                    (combined && !win_store(process, self + WIN_STREAM_IOSTREAM_OBASE, word, data + WIN_STREAM_IOSTREAM_OBASE_VBTABLE_OFFSET)) ||
                    !win_store(process, self + vbase - 4u, 4u, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
                const xxemul_status status = win_stream_ios_default(process, api, self + vbase);
                if (status != XXEMUL_STATUS_OK) return status;
            }
            if (!win_stream_ios_base(process, word, self, &ios) ||
                (input && !win_store(process, self + WIN_STREAM_ISTREAM_CHCOUNT, 8u, 0u))) return XXEMUL_STATUS_ADDRESS_FAULT;
            *result = self;
            return win_stream_ios_initialize(process, api, ios, arg[0], element == 2u);
        }
        case WIN_STREAM_BUFFER_CTOR: {
            const uint8_t zero[104] = {0};
            const uint64_t data = win_stream_module_data(process, api->module);
            uint64_t locale, impl;
            if (!data || !win_write(process, self, zero, word == 8u ? sizeof(zero) : 56u) ||
                !win_load(process, data + WIN_LOC_GLOBAL_IMP, word, &impl) ||
                !win_stream_new_locale(process, word, impl, &locale))
                return XXEMUL_STATUS_ADDRESS_FAULT;
            const uint64_t table = data + (element == 2u ? WIN_STREAM_WBASE_BUFFER_VFTABLE_OFFSET : WIN_STREAM_BASE_BUFFER_VFTABLE_OFFSET);
            if (!win_stream_init_buffer(process, word, self, table, locale)) {
                (void)win_stream_drop_locale(process, api, self + layout->buffer_locale);
                return XXEMUL_STATUS_ADDRESS_FAULT;
            }
            *result = self;
            return XXEMUL_STATUS_OK;
        }
        case WIN_STREAM_BUFFER_DTOR:
            return win_stream_drop_locale(process, api, self + layout->buffer_locale);
        case WIN_STREAM_BUFFER_RESET:
            return win_stream_reset_buffer(process, word, self) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
        case WIN_STREAM_BUFFER_INDIRECT:
            return win_store(process, self + layout->indirect_read_base, word, arg[0]) &&
                   win_store(process, self + layout->indirect_read_next, word, arg[1]) &&
                   win_store(process, self + layout->indirect_read_count, word, arg[2]) &&
                   win_store(process, self + layout->indirect_write_base, word, arg[3]) &&
                   win_store(process, self + layout->indirect_write_next, word, arg[4]) &&
                   win_store(process, self + layout->indirect_write_count, word, arg[5]) ?
                XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
        case WIN_STREAM_GETLOC: case WIN_STREAM_BUFFER_GETLOC: {
            const uint8_t offset = operation == WIN_STREAM_BUFFER_GETLOC ? layout->buffer_locale : layout->locale;
            uint64_t locale;
            if (!win_load(process, self + offset, word, &locale)) return XXEMUL_STATUS_ADDRESS_FAULT;
            *result = arg[0];
            return win_stream_copy_locale(process, word, locale, *result);
        }
        case WIN_STREAM_FLAGS: case WIN_STREAM_SET_FLAGS: case WIN_STREAM_SET_FLAG:
        case WIN_STREAM_MASK_FLAGS: case WIN_STREAM_UNSET_FLAGS:
            address = self + layout->flags;
            if (!win_load(process, address, 4u, &old)) return XXEMUL_STATUS_ADDRESS_FAULT;
            *result = old;
            if (operation == WIN_STREAM_FLAGS) return XXEMUL_STATUS_OK;
            if (operation == WIN_STREAM_SET_FLAGS) number = arg[0] & WIN_IOS_FMT_MASK;
            else if (operation == WIN_STREAM_SET_FLAG) number = old | (arg[0] & WIN_IOS_FMT_MASK);
            else if (operation == WIN_STREAM_MASK_FLAGS) number = (old & ~arg[1]) | (arg[0] & arg[1] & WIN_IOS_FMT_MASK);
            else number = old & ~arg[0];
            return win_store(process, address, 4u, number) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
        case WIN_STREAM_WIDTH: case WIN_STREAM_SET_WIDTH: case WIN_STREAM_PRECISION: case WIN_STREAM_SET_PRECISION:
            address = self + (operation == WIN_STREAM_WIDTH || operation == WIN_STREAM_SET_WIDTH ? layout->width : layout->precision);
            if (!win_load(process, address, 8u, &old)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if ((operation == WIN_STREAM_SET_WIDTH || operation == WIN_STREAM_SET_PRECISION) &&
                !win_store(process, address, 8u, win_stream_argument64(word, arg))) return XXEMUL_STATUS_ADDRESS_FAULT;
            win_stream_result64(process, word, old, result);
            return XXEMUL_STATUS_OK;
        case WIN_STREAM_STATE: case WIN_STREAM_GOOD: case WIN_STREAM_FAIL: case WIN_STREAM_BAD:
        case WIN_STREAM_EOF: case WIN_STREAM_BOOL: case WIN_STREAM_EXCEPTIONS:
            address = self + (operation == WIN_STREAM_EXCEPTIONS ? layout->exceptions : layout->state);
            if (!win_load(process, address, 4u, &state)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (operation == WIN_STREAM_GOOD) *result = state == 0u;
            else if (operation == WIN_STREAM_FAIL) *result = (state & (WIN_IOS_FAIL | WIN_IOS_BAD)) != 0u;
            else if (operation == WIN_STREAM_BOOL) *result = (state & (WIN_IOS_FAIL | WIN_IOS_BAD)) == 0u;
            else if (operation == WIN_STREAM_BAD) *result = (state & WIN_IOS_BAD) != 0u;
            else if (operation == WIN_STREAM_EOF) *result = (state & WIN_IOS_EOF) != 0u;
            else *result = state;
            return XXEMUL_STATUS_OK;
        case WIN_STREAM_BASE_CLEAR: case WIN_STREAM_BASE_SETSTATE: case WIN_STREAM_SET_EXCEPTIONS:
        case WIN_STREAM_CLEAR: case WIN_STREAM_SETSTATE:
            if (!win_load(process, self + layout->state, 4u, &state)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (operation == WIN_STREAM_SET_EXCEPTIONS) {
                if (!win_store(process, self + layout->exceptions, 4u, arg[0] & WIN_IOS_STATE_MASK))
                    return XXEMUL_STATUS_ADDRESS_FAULT;
            } else if (operation == WIN_STREAM_CLEAR || operation == WIN_STREAM_BASE_CLEAR) state = arg[0];
            else state |= arg[0];
            if (operation == WIN_STREAM_CLEAR || operation == WIN_STREAM_SETSTATE) {
                if (!win_load(process, self + layout->buffer, word, &buffer)) return XXEMUL_STATUS_ADDRESS_FAULT;
                if (!buffer) state |= WIN_IOS_BAD;
            }
            return win_stream_state_set(process, layout, self, state);
        case WIN_STREAM_GET_BUFFER: case WIN_STREAM_GET_TIE: case WIN_STREAM_GET_FILL:
        case WIN_STREAM_SET_BUFFER: case WIN_STREAM_SET_TIE: case WIN_STREAM_SET_FILL: {
            const int fill = operation == WIN_STREAM_GET_FILL || operation == WIN_STREAM_SET_FILL;
            const uint8_t size = fill ? element : word;
            address = self + (fill ? layout->fill : operation == WIN_STREAM_GET_TIE ||
                              operation == WIN_STREAM_SET_TIE ? layout->tie : layout->buffer);
            if (!win_load(process, address, size, result)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (operation == WIN_STREAM_GET_BUFFER || operation == WIN_STREAM_GET_TIE || operation == WIN_STREAM_GET_FILL)
                return XXEMUL_STATUS_OK;
            if (!win_store(process, address, size, arg[0])) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (operation == WIN_STREAM_SET_BUFFER) return win_stream_state_set(process, layout, self, arg[0] ? 0u : WIN_IOS_BAD);
            return XXEMUL_STATUS_OK;
        }
        case WIN_STREAM_WIDEN: {
            uint64_t locale, locimp;
            if (!win_load(process, self + layout->locale, word, &locale) ||
                !win_load(process, locale + word, word, &locimp)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (locimp != win_locale_classic(process, api->module)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (element == 2u && (uint8_t)arg[0] > 0x7fu) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            *result = (uint8_t)arg[0];
            return XXEMUL_STATUS_OK;
        }
        case WIN_STREAM_PUT: case WIN_STREAM_WRITE: case WIN_STREAM_FLUSH: case WIN_STREAM_OSFX:
        case WIN_STREAM_INSERT_BOOL: case WIN_STREAM_INSERT_I16: case WIN_STREAM_INSERT_U16:
        case WIN_STREAM_INSERT_I32: case WIN_STREAM_INSERT_U32: case WIN_STREAM_INSERT_I64: case WIN_STREAM_INSERT_U64:
        case WIN_STREAM_INSERT_FLOAT: case WIN_STREAM_INSERT_DOUBLE: case WIN_STREAM_INSERT_POINTER:
            return win_stream_ostream(process, api, operation, element, self, arg, result);
        case WIN_STREAM_BUFFER_SETG: case WIN_STREAM_BUFFER_SETP: case WIN_STREAM_BUFFER_SETP3: {
            const int put = operation != WIN_STREAM_BUFFER_SETG;
            const uint64_t next = operation == WIN_STREAM_BUFFER_SETP ? arg[0] : arg[1];
            const uint64_t end = operation == WIN_STREAM_BUFFER_SETP ? arg[1] : arg[2];
            uint64_t base_at, next_at, count_at;
            if (!win_load(process, self + (put ? layout->indirect_write_base : layout->indirect_read_base), word, &base_at) ||
                !win_load(process, self + (put ? layout->indirect_write_next : layout->indirect_read_next), word, &next_at) ||
                !win_load(process, self + (put ? layout->indirect_write_count : layout->indirect_read_count), word, &count_at) ||
                !win_store(process, base_at, word, arg[0]) || !win_store(process, next_at, word, next) ||
                !win_store(process, count_at, 4u, (end - next) / element)) return XXEMUL_STATUS_ADDRESS_FAULT;
            return XXEMUL_STATUS_OK;
        }
        case WIN_STREAM_BUFFER_EBACK: case WIN_STREAM_BUFFER_PBASE: {
            const uint8_t offset = operation == WIN_STREAM_BUFFER_PBASE ? layout->indirect_write_base : layout->indirect_read_base;
            return win_load(process, self + offset, word, &address) && win_load(process, address, word, result) ?
                XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
        }
        case WIN_STREAM_BUFFER_GPTR: case WIN_STREAM_BUFFER_EGPTR: case WIN_STREAM_BUFFER_PPTR: case WIN_STREAM_BUFFER_EPPTR:
        case WIN_STREAM_BUFFER_GAVAIL: case WIN_STREAM_BUFFER_PAVAIL:
        case WIN_STREAM_BUFFER_GBUMP: case WIN_STREAM_BUFFER_PBUMP:
        case WIN_STREAM_BUFFER_SGETC: case WIN_STREAM_BUFFER_SBUMPC: case WIN_STREAM_BUFFER_SNEXTC:
        case WIN_STREAM_PUT_CHAR: case WIN_STREAM_PUT_NEXT: {
            uint64_t next_at, count_at, next, count;
            const int put = operation == WIN_STREAM_PUT_CHAR || operation == WIN_STREAM_PUT_NEXT ||
                            operation == WIN_STREAM_BUFFER_PPTR || operation == WIN_STREAM_BUFFER_EPPTR ||
                            operation == WIN_STREAM_BUFFER_PAVAIL || operation == WIN_STREAM_BUFFER_PBUMP;
            if (!win_stream_area(process, word, self, put, &next_at, &count_at, &next, &count))
                return XXEMUL_STATUS_ADDRESS_FAULT;
            if (operation == WIN_STREAM_BUFFER_GAVAIL || operation == WIN_STREAM_BUFFER_PAVAIL) {
                win_stream_result64(process, word, next ? (uint64_t)(int64_t)(int32_t)count : 0u, result);
                return XXEMUL_STATUS_OK;
            }
            if (operation == WIN_STREAM_BUFFER_GPTR || operation == WIN_STREAM_BUFFER_PPTR) {
                *result = next;
                return XXEMUL_STATUS_OK;
            }
            if (operation == WIN_STREAM_BUFFER_EGPTR || operation == WIN_STREAM_BUFFER_EPPTR) {
                *result = next + (uint64_t)(int64_t)(int32_t)count * element;
                return XXEMUL_STATUS_OK;
            }
            if (operation == WIN_STREAM_BUFFER_GBUMP || operation == WIN_STREAM_BUFFER_PBUMP)
                return win_stream_step_area_units(process, word, element, next_at, count_at, next, count, (int32_t)arg[0]) ?
                    XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
            if (!next || (int32_t)count <= 0) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (operation != WIN_STREAM_BUFFER_SGETC && !win_stream_step_area_units(process, word, element, next_at, count_at, next, count, 1))
                return XXEMUL_STATUS_ADDRESS_FAULT;
            if (operation == WIN_STREAM_PUT_NEXT) *result = next;
            else if (operation == WIN_STREAM_PUT_CHAR) {
                *result = arg[0] & (element == 2u ? UINT16_MAX : UINT8_MAX);
                if (!win_store(process, next, element, *result)) return XXEMUL_STATUS_ADDRESS_FAULT;
            } else if (!win_load(process, next + (operation == WIN_STREAM_BUFFER_SNEXTC ? element : 0u), element, result))
                return XXEMUL_STATUS_ADDRESS_FAULT;
            return XXEMUL_STATUS_OK;
        }
        case WIN_STREAM_STD_OVERFLOW: case WIN_STREAM_STD_SYNC: case WIN_STREAM_STD_WRITE: {
            const int fd = win_stream_channel(process, api->module, self);
            if (!fd) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (operation == WIN_STREAM_STD_SYNC) *result = (uint32_t)win_stream_flush_channel(process, fd);
            else if (operation == WIN_STREAM_STD_OVERFLOW) {
                const uint32_t eof = element == 2u ? UINT16_MAX : UINT32_MAX;
                const uint32_t value = element == 2u ? (uint16_t)arg[0] : (uint32_t)arg[0];
                int written = 0;
                if (value != eof) {
                    const xxemul_status status = win_stream_emit_unit(process, fd, element, (uint16_t)value, &written);
                    if (status != XXEMUL_STATUS_OK) return status;
                }
                *result = value == eof ? 0u : written ? element == 2u ? value : (uint8_t)value : eof;
            } else {
                const xxemul_status status = win_stream_emit_guest(process, fd, element, arg[0], win_stream_argument64(word, arg + 1u), &number);
                if (status != XXEMUL_STATUS_OK) return status;
                win_stream_result64(process, word, number, result);
            }
            return XXEMUL_STATUS_OK;
        }
        case WIN_STREAM_STD_INPUT_PEEK: case WIN_STREAM_STD_INPUT_GET: case WIN_STREAM_STD_INPUT_PBACK:
            return win_stream_standard_input(process, api, operation, self, arg, result);
        case WIN_STREAM_BUFFER_EOF: *result = element == 2u ? UINT16_MAX : UINT32_MAX; return XXEMUL_STATUS_OK;
        case WIN_STREAM_BUFFER_SHOWMANYC: win_stream_result64(process, word, 0u, result); return XXEMUL_STATUS_OK;
        case WIN_STREAM_BUFFER_SETBUF: *result = self; return XXEMUL_STATUS_OK;
        case WIN_STREAM_SEEKP_OFFSET: case WIN_STREAM_SEEKP_POSITION: case WIN_STREAM_TELLP: {
            uint64_t ios;
            if (!win_stream_ios_base(process, word, self, &ios) || !win_load(process, ios + layout->state, 4u, &state))
                return XXEMUL_STATUS_ADDRESS_FAULT;
            if (!(state & (WIN_IOS_FAIL | WIN_IOS_BAD))) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (operation == WIN_STREAM_TELLP) {
                uint8_t absent[24] = {0};
                win_put64(absent, UINT64_MAX);
                if (!win_write(process, arg[0], absent, sizeof(absent))) return XXEMUL_STATUS_ADDRESS_FAULT;
            }
            *result = operation == WIN_STREAM_TELLP ? arg[0] : self;
            return XXEMUL_STATUS_OK;
        }
        case WIN_STREAM_OSTREAM_DTOR: case WIN_STREAM_ISTREAM_DTOR: case WIN_STREAM_IOSTREAM_DTOR:
        case WIN_STREAM_BUFFER_IMBUE:
        case WIN_STREAM_BASE_LOCK: case WIN_STREAM_BASE_SYNC:
            return XXEMUL_STATUS_OK;
        default:
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
}
