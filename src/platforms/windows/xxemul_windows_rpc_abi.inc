/* SPDX-License-Identifier: MIT */

/* The process-local apartment proxy uses the guest's registered Oi2 procedure
 * descriptors to preserve the calling convention and identify COM references. */
static const uint8_t win_rpc_guest_idispatch[16] = {0, 4, 2, 0, 0, 0, 0, 0, 0xc0, 0, 0, 0, 0, 0, 0, 0x46};
static const uint8_t win_rpc_guest_itypeinfo[16] = {1, 4, 2, 0, 0, 0, 0, 0, 0xc0, 0, 0, 0, 0, 0, 0, 0x46};
static const uint8_t win_rpc_guest_iserviceprovider[16] = {0xc1, 0x40, 0x51, 0x6d, 0x36, 0x74, 0xce, 0x11, 0x80, 0x34, 0, 0xaa, 0, 0x60, 9, 0xfa};

static int win_rpc_guest_field(xxemul_windows *process, uint64_t base, uint64_t offset, uint8_t size, uint64_t *value)
{
    return base && base <= UINT64_MAX - offset && win_load(process, base + offset, size, value);
}

static int win_rpc_guest_relative(uint64_t field, int64_t difference, uint64_t *address)
{
    if (difference < 0 && field < (uint64_t)-difference) return 0;
    if (difference >= 0 && field > UINT64_MAX - (uint64_t)difference) return 0;
    *address = field + (uint64_t)difference;
    return 1;
}

static void win_rpc_guest_interface_argument(win_rpc_guest_method *method, uint8_t index, uint8_t flags, const uint8_t *iid, uint8_t iid_argument)
{
    win_rpc_guest_interface *argument = &method->interfaces[method->interface_count++];
    *argument = (win_rpc_guest_interface){.x86_word = index, .x64_index = index, .flags = flags, .iid_argument = iid_argument};
    if (iid) memcpy(argument->iid, iid, sizeof(argument->iid));
}

static void win_rpc_guest_idispatch_methods(win_rpc_guest_method *methods)
{
    methods[3].x86_words = methods[3].x64_args = 2u; /* GetTypeInfoCount */
    methods[4].x86_words = methods[4].x64_args = 4u; /* GetTypeInfo */
    win_rpc_guest_interface_argument(&methods[4], 3u, WIN_RPC_GUEST_INTERFACE_OUT, win_rpc_guest_itypeinfo, WIN_RPC_GUEST_STATIC_IID);
    methods[5].x86_words = methods[5].x64_args = 6u; /* GetIDsOfNames */
    methods[6].x86_words = methods[6].x64_args = 9u; /* Invoke */
    methods[6].flags = WIN_RPC_GUEST_DISPATCH_INVOKE;
    win_rpc_guest_interface_argument(&methods[6], 6u, WIN_RPC_GUEST_INTERFACE_OUT | WIN_RPC_GUEST_VARIANT | WIN_RPC_GUEST_OPTIONAL,
                                     NULL, WIN_RPC_GUEST_STATIC_IID);
}

static int win_rpc_guest_base_type(uint16_t type)
{
    return (type >= 1u && type <= 0x0eu) || type == 0x10u || type == 0xb8u || type == 0xb9u;
}

static const char *win_rpc_guest_user_marshal(xxemul_windows *process, uint64_t stub_desc, uint16_t index)
{
    const uint8_t width = win_word_size(process->emulator);
    uint64_t routines, address;
    if (!win_rpc_guest_field(process, stub_desc, (width == 8u ? 13u : 14u) * width, width, &routines) ||
        !win_rpc_guest_field(process, routines, (uint64_t)index * 4u * width, width, &address)) return NULL;
    size_t entry = win_api_index(process, address);
    if (entry == SIZE_MAX) {
        /* The generated import helper is a JMP [IAT] on both x86 and x64. */
        uint8_t code[6];
        uint64_t operand;
        if (!win_read(process, address, code, sizeof(code)) || code[0] != 0xffu || code[1] != 0x25u) return NULL;
        operand = win_le32(code + 2u);
        if (width == 8u && (address > UINT64_MAX - sizeof(code) ||
                           !win_rpc_guest_relative(address + sizeof(code), (int32_t)operand, &operand))) return NULL;
        if (!win_load(process, operand, width, &address)) return NULL;
        entry = win_api_index(process, address);
    }
    if (entry == SIZE_MAX || !win_equal(process->apis[entry].module, "oleaut32.dll")) return NULL;
    return process->apis[entry].name;
}

static int win_rpc_guest_complex_argument(xxemul_windows *process, uint64_t stub_desc, uint64_t type,
                                          uint8_t index, uint8_t direction, unsigned words, win_rpc_guest_method *method)
{
    enum {
        FC_RP = 0x11, FC_UP = 0x12, FC_OP = 0x13, FC_STRUCT = 0x15, FC_IP = 0x2f,
        FC_CONSTANT_IID = 0x5a, FC_PAD = 0x5c, FC_USER_MARSHAL = 0xb4, FC_SIMPLE_POINTER = 8, FC_POINTER_DEREF = 16,
    };
    const uint8_t width = win_word_size(process->emulator);
    uint8_t format[8];
    unsigned pointer_derefs = 0u;
    for (unsigned depth = 0u; depth < 4u; ++depth) {
        if (!type || !win_read(process, type, format, 4u)) return 0;
        switch (format[0]) {
            case FC_RP:
            case FC_UP:
            case FC_OP:
                if (format[1] & FC_SIMPLE_POINTER) return win_rpc_guest_base_type(format[2]) || (format[2] >= 0x22u && format[2] <= 0x29u);
                if (format[1] & FC_POINTER_DEREF) ++pointer_derefs;
                if (type > UINT64_MAX - 2u || !win_rpc_guest_relative(type + 2u, (int16_t)win_le16(format + 2u), &type)) return 0;
                break;
            case FC_STRUCT: /* Fixed, pointer-free structure. */
                return pointer_derefs == 0u && win_le16(format + 2u) != 0u;
            case FC_IP: {
                uint8_t iid[16];
                if (method->interface_count == WIN_RPC_GUEST_INTERFACE_ARGUMENTS || pointer_derefs != ((direction & WIN_RPC_GUEST_INTERFACE_OUT) ? 1u : 0u)) return 0;
                if (format[1] == FC_CONSTANT_IID) {
                    if (type > UINT64_MAX - 2u || !win_read(process, type + 2u, iid, sizeof(iid))) return 0;
                    win_rpc_guest_interface_argument(method, index, direction, iid, WIN_RPC_GUEST_STATIC_IID);
                    return 1;
                }
                /* A top-level iid_is reference without an expression callback. */
                if (format[1] != FC_PAD || !win_read(process, type, format, 6u) || format[2] != 0x28u || format[3] != 0u) return 0;
                unsigned offset = win_le16(format + 4u);
                if (!offset || offset % width || offset / width >= words || offset / width == index) return 0;
                win_rpc_guest_interface_argument(method, index, direction, NULL, (uint8_t)(offset / width));
                return 1;
            }
            case FC_USER_MARSHAL: {
                if (pointer_derefs || !win_read(process, type, format, sizeof(format))) return 0;
                const char *marshal = win_rpc_guest_user_marshal(process, stub_desc, win_le16(format + 2u));
                if (!marshal) return 0;
                unsigned size = win_le16(format + 4u);
                if (win_equal(marshal, "BSTR_UserSize")) return size == width;
                if (!win_equal(marshal, "VARIANT_UserSize") || size != (width == 8u ? 24u : 16u) || direction != WIN_RPC_GUEST_INTERFACE_OUT ||
                    method->interface_count == WIN_RPC_GUEST_INTERFACE_ARGUMENTS) return 0;
                win_rpc_guest_interface_argument(method, index, direction | WIN_RPC_GUEST_VARIANT, NULL, WIN_RPC_GUEST_STATIC_IID);
                return 1;
            }
            default:
                return pointer_derefs == 0u && format[0] >= 0x22u && format[0] <= 0x29u;
        }
    }
    return 0;
}

static int win_rpc_guest_read_method(xxemul_windows *process, uint64_t stub_desc, uint64_t format_types, uint64_t format,
                                     unsigned slot, win_rpc_guest_method *method)
{
    enum { OI_OBJECT = 4, OI_RPC_FLAGS = 8, OI_V2 = 32, OIF_HAS_PIPES = 8, OIF_EXTENSIONS = 64,
           PARAM_IN = 8, PARAM_OUT = 16, PARAM_RETURN = 32, PARAM_BASE = 64 };
    const uint8_t width = win_word_size(process->emulator);
    uint8_t header[16];
    if (!win_read(process, format, header, 2u) || header[0] != 0x33u || (header[1] & (OI_OBJECT | OI_V2)) != (OI_OBJECT | OI_V2)) return 0;
    unsigned offset = (header[1] & OI_RPC_FLAGS) ? 6u : 2u;
    if (!win_read(process, format, header, offset + 10u) || win_le16(header + offset) != slot) return 0;
    unsigned stack = win_le16(header + offset + 2u), flags = header[offset + 8u], parameters = header[offset + 9u];
    if (stack < 2u * width || stack % width || (flags & OIF_HAS_PIPES) || !parameters || parameters > WIN_RPC_GUEST_ARGUMENTS) return 0;
    unsigned words = stack / width - 1u;
    if (words > WIN_RPC_GUEST_ARGUMENTS) return 0;
    offset += 10u;
    if (flags & OIF_EXTENSIONS) {
        uint64_t length;
        if (!win_rpc_guest_field(process, format, offset, 1u, &length) || length < 8u || length > 32u) return 0;
        offset += (unsigned)length;
    }
    unsigned previous = 0u;
    for (unsigned p = 0u; p < parameters; ++p, offset += 6u) {
        uint8_t param[6];
        if (format > UINT64_MAX - offset || !win_read(process, format + offset, param, sizeof(param))) return 0;
        const unsigned attributes = win_le16(param), location = win_le16(param + 2u), type = win_le16(param + 4u);
        if (location <= previous || location % width) return 0;
        previous = location;
        unsigned index = location / width;
        if (attributes & PARAM_RETURN) {
            if (p + 1u != parameters || index != words || !(attributes & PARAM_BASE) || (type != 8u && type != 9u)) return 0;
            if (width == 4u) method->x86_words = (uint8_t)words;
            else method->x64_args = (uint8_t)words;
            return 1;
        }
        if (index >= words) return 0;
        if (attributes & PARAM_BASE) {
            if (!win_rpc_guest_base_type((uint16_t)type)) return 0;
        } else {
            uint8_t direction = (uint8_t)(((attributes & PARAM_IN) ? WIN_RPC_GUEST_INTERFACE_IN : 0u) |
                                          ((attributes & PARAM_OUT) ? WIN_RPC_GUEST_INTERFACE_OUT : 0u));
            if (!direction || format_types > UINT64_MAX - type ||
                !win_rpc_guest_complex_argument(process, stub_desc, format_types + type, (uint8_t)index, direction, words, method)) return 0;
        }
    }
    return 0;
}

static int win_rpc_guest_profile(xxemul_windows *process, const uint8_t iid[16], win_rpc_guest_abi *profile)
{
    const uint8_t width = win_word_size(process->emulator);
    memset(profile, 0, sizeof(*profile));
    profile->methods[0].x86_words = profile->methods[0].x64_args = 3u;
    for (unsigned i = 1u; i < 3u; ++i) profile->methods[i].x86_words = profile->methods[i].x64_args = 1u;
    profile->method_count = 3u;
    if (!memcmp(iid, win_rpc_iunknown, 16u) || !memcmp(iid, win_rpc_guest_itypeinfo, 16u)) return 1;
    if (!memcmp(iid, win_rpc_guest_idispatch, 16u)) {
        profile->method_count = 7u;
        win_rpc_guest_idispatch_methods(profile->methods);
        return 1;
    }
    if (!memcmp(iid, win_rpc_guest_iserviceprovider, 16u)) {
        profile->method_count = 4u;
        profile->methods[3].x86_words = profile->methods[3].x64_args = 4u;
        win_rpc_guest_interface_argument(&profile->methods[3], 3u, WIN_RPC_GUEST_INTERFACE_OUT, NULL, 2u);
        return 1;
    }
    const uint8_t *clsid = NULL;
    for (size_t i = 0u; i < process->com_proxy_count; ++i) {
        if (!memcmp(iid, process->com_proxy_ids[i].iid, 16u)) {
            clsid = process->com_proxy_ids[i].clsid;
            break;
        }
    }
    if (!clsid) return 0;
    uint64_t stub = 0u, base_iid = 0u;
    for (size_t i = 0u; i < process->com_class_count && !stub; ++i) {
        const win_com_class *entry = &process->com_classes[i];
        if (!entry->cookie || memcmp(entry->clsid, clsid, 16u)) continue;
        const win_rpc_proxy_factory *factory = win_rpc_proxy_at(process, entry->factory);
        if (factory && win_rpc_find_stub(process, factory->list, iid, &stub, &base_iid) != XXEMUL_STATUS_OK) return 0;
    }
    uint64_t server, count, stub_desc, format_types, format, offsets;
    if (!win_rpc_guest_field(process, stub, width, width, &server) || !win_rpc_guest_field(process, stub, 2u * width, 4u, &count) ||
        count < 3u || count > WIN_RPC_GUEST_METHODS || !win_rpc_guest_field(process, server, 0u, width, &stub_desc) ||
        !win_rpc_guest_field(process, server, 2u * width, width, &format) || !win_rpc_guest_field(process, server, 3u * width, width, &offsets) ||
        !win_rpc_guest_field(process, stub_desc, 8u * width, width, &format_types) || !format || !format_types) return 0;
    profile->method_count = (uint8_t)count;
    uint8_t delegated[16];
    int inherits_dispatch = base_iid && win_read(process, base_iid, delegated, sizeof(delegated)) &&
                            !memcmp(delegated, win_rpc_guest_idispatch, sizeof(delegated));
    if (inherits_dispatch) win_rpc_guest_idispatch_methods(profile->methods);
    for (unsigned i = 3u; i < count; ++i) {
        uint64_t offset;
        if (!win_rpc_guest_field(process, offsets, i * 2u, 2u, &offset)) return 0;
        if (offset == UINT16_MAX) continue; /* Delegated to a base interface. */
        win_rpc_guest_method method = {0};
        if (format <= UINT64_MAX - offset) (void)win_rpc_guest_read_method(process, stub_desc, format_types, format + offset, i, &method);
        profile->methods[i] = method;
    }
    return 1;
}
