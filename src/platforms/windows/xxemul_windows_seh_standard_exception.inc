/* For an emulated MSVCP throw helper, produce the same ThrowInfo format that
 * a guest throw uses. This lets ordinary guest personalities match the type
 * and lets them call what() and copy or destroy the object normally. */
enum { WIN_CXX_STD_CATCH_ARRAY = 16u, WIN_CXX_STD_CATCH_TYPES = 32u, WIN_CXX_STD_DESCRIPTORS = 128u,
       WIN_CXX_STD_DESCRIPTOR_SIZE = 64u, WIN_CXX_STD_VTABLE = 336u, WIN_CXX_STD_MESSAGE = 368u,
       WIN_CXX_IO_CATCH_TYPES = 48u, WIN_CXX_IO_DESCRIPTORS = 192u, WIN_CXX_IO_VTABLE = 560u,
       WIN_CXX_STD_RTTI_SIZE = 264u };

static uint64_t win_cxx_standard_type(xxemul_windows *process, unsigned kind, uint64_t base)
{
    static const char *const names[WIN_CXX_STANDARD_TYPES][5] = {
        {".?AVout_of_range@std@@", ".?AVlogic_error@std@@", ".?AVexception@std@@"},
        {".?AVbad_alloc@std@@", ".?AVexception@std@@", NULL},
        {".?AVbad_exception@std@@", ".?AVexception@std@@", NULL},
        {".?AVbad_cast@std@@", ".?AVexception@std@@", NULL},
        {".?AVbad_function_call@std@@", ".?AVexception@std@@", NULL},
        {".?AVinvalid_argument@std@@", ".?AVlogic_error@std@@", ".?AVexception@std@@"},
        {".?AVlength_error@std@@", ".?AVlogic_error@std@@", ".?AVexception@std@@"},
        {".?AVruntime_error@std@@", ".?AVexception@std@@", NULL},
        {".?AVoverflow_error@std@@", ".?AVruntime_error@std@@", ".?AVexception@std@@"},
        {".?AVregex_error@std@@", ".?AVruntime_error@std@@", ".?AVexception@std@@"},
        {".?AVbad_typeid@std@@", ".?AVexception@std@@", NULL},
        {".?AVfailure@ios_base@std@@", ".?AVsystem_error@std@@", ".?AV_System_error@std@@",
         ".?AVruntime_error@std@@", ".?AVexception@std@@"}
    };
    static const char *const messages[WIN_CXX_STANDARD_TYPES] = {
        [WIN_CXX_OUT_OF_RANGE] = "invalid string position", [WIN_CXX_BAD_ALLOC] = "bad allocation",
        [WIN_CXX_BAD_EXCEPTION] = "bad exception", [WIN_CXX_BAD_CAST] = "Bad dynamic_cast!",
        [WIN_CXX_BAD_FUNCTION_CALL] = "bad function call",
        [WIN_CXX_BAD_TYPEID] = "Attempted a typeid of nullptr pointer!"
    };
    const uint8_t width = win_word_size(process->emulator);
    uint8_t bytes[592 + WIN_CXX_STD_RTTI_SIZE] = {0};
    const int io_failure = kind == WIN_CXX_IO_FAILURE;
    const unsigned size = io_failure ? 592u + WIN_CXX_STD_RTTI_SIZE : 416u + WIN_CXX_STD_RTTI_SIZE;
    const unsigned vtable = io_failure ? WIN_CXX_IO_VTABLE : WIN_CXX_STD_VTABLE;
    const unsigned descriptors = io_failure ? WIN_CXX_IO_DESCRIPTORS : WIN_CXX_STD_DESCRIPTORS;
    const unsigned types = io_failure ? WIN_CXX_IO_CATCH_TYPES : WIN_CXX_STD_CATCH_TYPES;
    uint64_t address = process->cxx_standard_types[kind];
    if (address) return address;
    const uint64_t copy = win_resolve(process, "msvcp140.dll", "__xxemul_CxxExceptionCopy");
    const uint64_t destroy = win_resolve(process, "msvcp140.dll", "__xxemul_CxxExceptionDestroy");
    const uint64_t deleting = win_resolve(process, "msvcp140.dll", "__xxemul_CxxExceptionDelete");
    const uint64_t what = win_resolve(process, "msvcp140.dll", "__xxemul_CxxExceptionWhat");
    const uint64_t derived_copy = io_failure ? win_resolve(process, "msvcp140.dll", "__xxemul_CxxExceptionCopyIoFailure") :
        kind == WIN_CXX_REGEX_ERROR ? win_resolve(process, "msvcp140.dll", "__xxemul_CxxExceptionCopyRegex") : copy;
    if (!copy || !destroy || !deleting || !what || copy < base || destroy < base || copy - base > UINT32_MAX || destroy - base > UINT32_MAX)
        return 0u;
    if (!derived_copy || derived_copy < base || derived_copy - base > UINT32_MAX) return 0u;
    address = win_heap_alloc(process, size);
    if (!address) return 0u;
    if (address < base || address - base > UINT32_MAX - size) {
        win_cxx_ptr_free(process, address);
        return 0u;
    }
    const uint32_t first = (uint32_t)(address - base);
    const uint32_t count = io_failure ? 5u : names[kind][2] ? 3u : 2u;
    win_put32(bytes + 4u, (uint32_t)(destroy - base));
    win_put32(bytes + 12u, first + WIN_CXX_STD_CATCH_ARRAY);
    win_put32(bytes + WIN_CXX_STD_CATCH_ARRAY, count);
    for (uint32_t i = 0u; i < count; ++i) {
        const uint32_t descriptor = descriptors + i * WIN_CXX_STD_DESCRIPTOR_SIZE;
        const uint32_t catchable = types + i * 28u;
        const int extended = io_failure && i < 3u;
        win_put32(bytes + WIN_CXX_STD_CATCH_ARRAY + 4u + i * 4u, first + catchable);
        win_put32(bytes + catchable + 4u, first + descriptor);
        win_put32(bytes + catchable + 12u, UINT32_MAX);
        win_put32(bytes + catchable + 20u, (extended ? 5u : i == 0u && kind == WIN_CXX_REGEX_ERROR ? 4u : 3u) * width);
        win_put32(bytes + catchable + 24u, (uint32_t)((i == 0u || extended ? derived_copy : copy) - base));
        memcpy(bytes + descriptor + 2u * width, names[kind][i], strlen(names[kind][i]) + 1u);
    }
    /* The locator in front of the vtable, for typeid and dynamic_cast. Every
     * class has one base, so the hierarchy of a base is a tail of the array.
     * 64-bit records hold offsets from the image, the others addresses. */
    const uint32_t rtti = size - WIN_CXX_STD_RTTI_SIZE, reference = width == 8u ? first : (uint32_t)address;
    win_put32(bytes + rtti, width == 8u);
    win_put32(bytes + rtti + 12u, reference + descriptors);
    win_put32(bytes + rtti + 16u, reference + rtti + 24u);
    if (width == 8u) win_put32(bytes + rtti + 20u, reference + rtti);
    for (uint32_t i = 0u; i < count; ++i) {
        const uint32_t hierarchy = rtti + 24u + i * 16u, array = rtti + 104u + i * 4u, record = rtti + 124u + i * 28u;
        win_put32(bytes + hierarchy + 8u, count - i);
        win_put32(bytes + hierarchy + 12u, reference + array);
        win_put32(bytes + array, reference + record);
        win_put32(bytes + record, reference + descriptors + i * WIN_CXX_STD_DESCRIPTOR_SIZE);
        win_put32(bytes + record + 4u, count - i - 1u);
        win_put32(bytes + record + 12u, UINT32_MAX);
        win_put32(bytes + record + 20u, 0x40u);
        win_put32(bytes + record + 24u, reference + hierarchy);
    }
    if (width == 8u) win_put64(bytes + vtable - width, address + rtti);
    else win_put32(bytes + vtable - width, (uint32_t)address + rtti);
    if (width == 8u) {
        win_put64(bytes + vtable, deleting);
        win_put64(bytes + vtable + width, what);
    } else {
        win_put32(bytes + vtable, (uint32_t)deleting);
        win_put32(bytes + vtable + width, (uint32_t)what);
    }
    if (messages[kind]) memcpy(bytes + WIN_CXX_STD_MESSAGE, messages[kind], strlen(messages[kind]) + 1u);
    if (!win_write(process, address, bytes, size)) {
        win_cxx_ptr_free(process, address);
        return 0u;
    }
    process->cxx_standard_types[kind] = address;
    return address;
}

static const char *win_cxx_regex_message(uint32_t code)
{
    static const char *const messages[] = {
        "regex_error(error_collate): The expression contained an invalid collating element name.",
        "regex_error(error_ctype): The expression contained an invalid character class name.",
        "regex_error(error_escape): The expression contained an invalid escaped character, or a trailing escape.",
        "regex_error(error_backref): The expression contained an invalid back reference.",
        "regex_error(error_brack): The expression contained mismatched [ and ].",
        "regex_error(error_paren): The expression contained mismatched ( and ).",
        "regex_error(error_brace): The expression contained mismatched { and }.",
        "regex_error(error_badbrace): The expression contained an invalid range in a {} expression.",
        "regex_error(error_range): The expression contained an invalid character range, such as [b-a] in most encodings.",
        "regex_error(error_space): There was insufficient memory to convert the expression into a finite state machine.",
        "regex_error(error_badrepeat): One of *?+{ was not preceded by a valid regular expression.",
        "regex_error(error_complexity): The complexity of an attempted match against a regular expression exceeded a pre-set level.",
        "regex_error(error_stack): There was insufficient memory to determine whether the regular expression could match the specified character sequence.",
        "regex_error(error_parse)", "regex_error(error_syntax)"
    };
    return code < sizeof(messages) / sizeof(messages[0]) ? messages[code] : "regex_error";
}

static xxemul_status win_cxx_standard_throw(xxemul_windows *process, unsigned kind, uint64_t message,
                                            const xxemul_x86_state *caller, const xxemul_arm_state *arm)
{
    const int is_arm = process->emulator->arch == XXEMUL_ARCH_ARM;
    const uint8_t width = win_word_size(process->emulator);
    const int relative = is_arm || width == 8u;
    /* The guest heap is below the runtime thunk region. Both are above the
     * main image base, so the synthetic record can address both with RVAs. */
    const uint64_t base = relative ? process->image_base : 0u;
    const uint64_t address = win_cxx_standard_type(process, kind, base);
    const uint64_t object_size = (kind == WIN_CXX_IO_FAILURE ? 5u : kind == WIN_CXX_REGEX_ERROR ? 4u : 3u) * width;
    uint64_t sp = is_arm ? arm->sp : caller->gpr[XXEMUL_X86_RSP];
    uint64_t owned = 0u;
    xxemul_status status;
    if (!address) return XXEMUL_STATUS_INVALID_IMAGE;
    if (sp < object_size) return XXEMUL_STATUS_ADDRESS_FAULT;
    sp = (sp - object_size) & ~UINT64_C(15);
    if (kind == WIN_CXX_IO_FAILURE) {
        const uint64_t state = message & 7u;
        const char *text = state & WIN_IOS_BAD ? "ios_base::badbit set: iostream stream error" :
            state & WIN_IOS_FAIL ? "ios_base::failbit set: iostream stream error" : "ios_base::eofbit set: iostream stream error";
        const size_t length = strlen(text) + 1u;
        owned = win_heap_alloc(process, length);
        if (!owned) return XXEMUL_STATUS_OUT_OF_MEMORY;
        if (!win_write(process, owned, text, length) || !win_store(process, sp + 3u * width, width, 1u) ||
            !win_store(process, sp + 4u * width, width, message & ~UINT64_C(7))) {
            status = XXEMUL_STATUS_ADDRESS_FAULT;
            goto failed;
        }
    } else if (kind == WIN_CXX_REGEX_ERROR) {
        const char *text = win_cxx_regex_message((uint32_t)message);
        size_t length = strlen(text) + 1u;
        owned = win_heap_alloc(process, length);
        if (!owned) return XXEMUL_STATUS_LIMIT_REACHED;
        if (!win_write(process, owned, text, length) || !win_store(process, sp + 3u * width, 4u, message)) {
            status = XXEMUL_STATUS_ADDRESS_FAULT;
            goto failed;
        }
    } else if (message) {
        uint64_t length;
        status = win_crt_string_length(process, message, 1u, &length);
        if (status != XXEMUL_STATUS_OK) return status;
        owned = win_heap_alloc(process, length + 1u);
        if (!owned) return XXEMUL_STATUS_LIMIT_REACHED;
        status = win_crt_copy(process, owned, message, length + 1u);
        if (status != XXEMUL_STATUS_OK) goto failed;
    }
    if (!win_store(process, sp, width, address + (kind == WIN_CXX_IO_FAILURE ? WIN_CXX_IO_VTABLE : WIN_CXX_STD_VTABLE)) ||
        !win_store(process, sp + width, width, owned ? owned : address + WIN_CXX_STD_MESSAGE) ||
        !win_store(process, sp + 2u * width, 1u, owned != 0u)) {
        status = XXEMUL_STATUS_ADDRESS_FAULT;
        goto failed;
    }
    win_seh_frame *frame = win_cxx_ptr_frame(process, caller, arm, sp, &status);
    if (!frame) goto failed;
    frame->code = 0xe06d7363u;
    frame->flags = 1u;
    frame->parameter_count = relative ? 4u : 3u;
    frame->information[0] = 0x19930520u;
    frame->information[1] = sp;
    frame->information[2] = address;
    frame->information[3] = base;
    return win_cxx_ptr_raise(process, frame);
failed:
    if (owned) win_cxx_ptr_free(process, owned);
    return status;
}
