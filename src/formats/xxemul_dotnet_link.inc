/* Copyright (c) 2026 hors<horsicq@gmail.com> */
/* Adds the library assembly of the emulator to a program. The result is an image as if the program had defined the
 * library types itself: the rows of the program stay first, so its tokens keep their values, except that references
 * to a type of the library become its definition. "Xx.System_Char" of the library holds methods that the emulator
 * lacks in System.Char. An instance method is a static method there, with the object as the first parameter.
 * "ctor" makes an object for newobj, "init" is the constructor for a value in place.
 *
 * The streams, readers, writers, files and encodings of the library belong together: a program gets all of them or none.
 * It gets them if it uses a member that the emulator lacks. "Xs.System_Console" holds the methods of other types that
 * take or return one of them. */

typedef struct dn_buffer {
    uint8_t *data;
    size_t size, capacity;
    int failed;
} dn_buffer;
typedef struct dn_linker {
    dn_loader a, b;
    uint32_t rows[64], base[64];
    dn_buffer strings, blobs, user_strings;
    size_t string_base, user_string_base;
    uint32_t code_rva, code_base;
    uint32_t *definitions; /* TypeRef of the program -> TypeDef of the library. */
    /* MemberRef -> definition in the library, for the program and for the library itself; constructors: for newobj. */
    uint32_t *methods[2], *constructors[2], *fields[2];
    int failed;
} dn_linker;

static void dn_put(dn_buffer *buffer, const void *data, size_t size)
{
    if (buffer->failed) return;
    if (size > DN_IMAGE_LIMIT || buffer->size > DN_IMAGE_LIMIT - size) {
        buffer->failed = 1;
        return;
    }
    if (buffer->capacity - buffer->size < size) {
        size_t capacity = buffer->capacity ? buffer->capacity : 4096;
        uint8_t *grown;
        while (capacity - buffer->size < size) capacity *= 2;
        grown = (uint8_t *)realloc(buffer->data, capacity);
        if (!grown) {
            buffer->failed = 1;
            return;
        }
        buffer->data = grown;
        buffer->capacity = capacity;
    }
    if (size) memcpy(buffer->data + buffer->size, data, size);
    buffer->size += size;
}
static void dn_put_number(dn_buffer *buffer, uint64_t value, unsigned width)
{
    uint8_t bytes[8];
    unsigned i;
    for (i = 0; i < width; ++i) bytes[i] = (uint8_t)(value >> (8 * i));
    dn_put(buffer, bytes, width);
}
static void dn_put_zeros(dn_buffer *buffer, size_t count)
{
    while (count--) dn_put_number(buffer, 0, 1);
}
static void dn_put_compressed(dn_buffer *buffer, uint32_t value)
{
    if (value < 0x80) dn_put_number(buffer, value, 1);
    else if (value < 0x4000) {
        dn_put_number(buffer, 0x80 | (value >> 8), 1);
        dn_put_number(buffer, value & 0xff, 1);
    } else {
        dn_put_number(buffer, 0xc0 | (value >> 24), 1);
        dn_put_number(buffer, (value >> 16) & 0xff, 1);
        dn_put_number(buffer, (value >> 8) & 0xff, 1);
        dn_put_number(buffer, value & 0xff, 1);
    }
}
static void dn_patch(uint8_t *at, uint32_t value)
{
    at[0] = (uint8_t)value;
    at[1] = (uint8_t)(value >> 8);
    at[2] = (uint8_t)(value >> 16);
    at[3] = (uint8_t)(value >> 24);
}

static uint32_t dn_link_token(const dn_linker *linker, int library, uint32_t token)
{
    uint32_t table = token >> 24, rid = token & 0xffffff;
    if (!rid) return token;
    if (!library) return table == 1 && linker->definitions[rid - 1] ? DN_TOKEN(2, linker->base[2] + linker->definitions[rid - 1]) : token;
    if (table == 0x70) return token + (uint32_t)linker->user_string_base;
    return table < 64 ? token + linker->base[table] : token;
}

/* Copies a signature with the numbers of its types in the new image. */
typedef struct dn_signature_copy {
    dn_linker *linker;
    int library;
    const uint8_t *data;
    size_t size, position;
    dn_buffer *out;
} dn_signature_copy;
static uint32_t dn_copy_number(dn_signature_copy *copy)
{
    uint32_t value = 0;
    if (!dn_compressed(copy->data, copy->size, &copy->position, &value)) copy->linker->failed = 1;
    else dn_put_compressed(copy->out, value);
    return value;
}
static uint8_t dn_copy_byte(dn_signature_copy *copy)
{
    if (copy->position >= copy->size) {
        copy->linker->failed = 1;
        return 0;
    }
    dn_put(copy->out, copy->data + copy->position, 1);
    return copy->data[copy->position++];
}
static void dn_copy_type_token(dn_signature_copy *copy)
{
    uint32_t value = 0, token;
    static const uint8_t tables[] = {2, 1, 27};
    if (!dn_compressed(copy->data, copy->size, &copy->position, &value) || (value & 3) == 3) {
        copy->linker->failed = 1;
        return;
    }
    token = dn_link_token(copy->linker, copy->library, DN_TOKEN(tables[value & 3], value >> 2));
    dn_put_compressed(copy->out, (token & 0xffffff) << 2 | ((token >> 24) == 2 ? 0 : (token >> 24) == 1 ? 1 : 2));
}
static void dn_copy_method_signature(dn_signature_copy *copy, unsigned depth);
static void dn_copy_type(dn_signature_copy *copy, unsigned depth)
{
    uint8_t kind = dn_copy_byte(copy);
    uint32_t count;
    if (copy->linker->failed || depth > DN_DEPTH_LIMIT) {
        copy->linker->failed = 1;
        return;
    }
    switch (kind) {
        case 0x0f: case 0x10: case 0x1d: case 0x45: case 0x41: dn_copy_type(copy, depth + 1); break;
        case 0x1f: case 0x20:
            dn_copy_type_token(copy);
            dn_copy_type(copy, depth + 1);
            break;
        case 0x11: case 0x12: dn_copy_type_token(copy); break;
        case 0x13: case 0x1e: dn_copy_number(copy); break;
        case 0x14:
            dn_copy_type(copy, depth + 1);
            dn_copy_number(copy);
            for (count = dn_copy_number(copy); count && !copy->linker->failed; --count) dn_copy_number(copy);
            for (count = dn_copy_number(copy); count && !copy->linker->failed; --count) dn_copy_number(copy);
            break;
        case 0x15:
            dn_copy_byte(copy);
            dn_copy_type_token(copy);
            for (count = dn_copy_number(copy); count && !copy->linker->failed; --count) dn_copy_type(copy, depth + 1);
            break;
        case 0x1b: dn_copy_method_signature(copy, depth + 1); break;
        default: break;
    }
}
static void dn_copy_method_signature(dn_signature_copy *copy, unsigned depth)
{
    uint8_t flags = dn_copy_byte(copy);
    uint32_t count;
    if (flags & 0x10) dn_copy_number(copy);
    count = dn_copy_number(copy);
    for (++count; count && !copy->linker->failed; --count) dn_copy_type(copy, depth + 1);
}
static uint32_t dn_link_blob(dn_linker *linker, int library, unsigned table, uint32_t index)
{
    dn_buffer out = {0};
    dn_signature_copy copy = {0};
    uint32_t result = (uint32_t)linker->blobs.size, count;
    if (!index) return 0;
    if (!dn_blob(library ? &linker->b : &linker->a, index, &copy.data, &copy.size)) {
        linker->failed = 1;
        return 0;
    }
    copy.linker = linker;
    copy.library = library;
    copy.out = &out;
    switch (copy.size ? table : 0) {
        case 6: dn_copy_method_signature(&copy, 0); break;
        case 10:
            if (copy.data[0] != 6) {
                dn_copy_method_signature(&copy, 0);
                break;
            }
            /* Fall through. */
        case 4:
            dn_copy_byte(&copy);
            dn_copy_type(&copy, 0);
            break;
        case 17:
            if (copy.data[0] != 7) {
                dn_copy_method_signature(&copy, 0);
                break;
            }
            /* Fall through. */
        case 43:
            dn_copy_byte(&copy);
            for (count = dn_copy_number(&copy); count && !linker->failed; --count) dn_copy_type(&copy, 0);
            break;
        case 23: dn_copy_method_signature(&copy, 0); break;
        case 27: dn_copy_type(&copy, 0); break;
        default: dn_put(&out, copy.data, copy.size); break;
    }
    if (out.failed) linker->failed = 1;
    if (!library && !linker->failed && out.size == copy.size && !memcmp(out.data, copy.data, copy.size)) result = index;
    else if (!linker->failed) {
        dn_put_compressed(&linker->blobs, (uint32_t)out.size);
        dn_put(&linker->blobs, out.data, out.size);
    }
    free(out.data);
    return result;
}

static void dn_link_token_at(const dn_linker *linker, int library, uint8_t *at)
{
    dn_patch(at, dn_link_token(linker, library, xxemul_dotnet_u32(at)));
}
/* The size of the operand of an opcode, 4 | 0x10 for a token, 0x20 for a switch. */
static unsigned dn_operand_size(unsigned opcode)
{
    if (opcode >= 0xfe00) {
        opcode &= 0xff;
        if (opcode == 6 || opcode == 7 || opcode == 0x15 || opcode == 0x16 || opcode == 0x1c) return 0x14;
        if (opcode >= 9 && opcode <= 14) return 2;
        return opcode == 0x12 || opcode == 0x19 ? 1 : 0;
    }
    if ((opcode >= 0x0e && opcode <= 0x13) || opcode == 0x1f || (opcode >= 0x2b && opcode <= 0x37) || opcode == 0xde) return 1;
    if (opcode == 0x20 || opcode == 0x22 || (opcode >= 0x38 && opcode <= 0x44) || opcode == 0xdd) return 4;
    if (opcode == 0x21 || opcode == 0x23) return 8;
    if (opcode == 0x45) return 0x20;
    if ((opcode >= 0x27 && opcode <= 0x29) || (opcode >= 0x6f && opcode <= 0x75) || opcode == 0x79 ||
        (opcode >= 0x7b && opcode <= 0x81) || opcode == 0x8c || opcode == 0x8d || opcode == 0x8f ||
        (opcode >= 0xa3 && opcode <= 0xa5) || opcode == 0xc2 || opcode == 0xc6 || opcode == 0xd0) return 0x14;
    return 0;
}
/* code is a method header in the new image. */
static int dn_link_body(const dn_linker *linker, int library, uint32_t self, uint8_t *code, size_t available)
{
    size_t position, end, size;
    int more = 0, constrained = 0;
    if (!available) return 0;
    if ((code[0] & 3) == 2) {
        position = 1;
        size = code[0] >> 2;
    } else {
        if (available < 12) return 0;
        position = (size_t)(code[1] >> 4) * 4;
        size = xxemul_dotnet_u32(code + 4);
        more = (code[0] & 8) != 0;
        if (xxemul_dotnet_u32(code + 8)) dn_link_token_at(linker, library, code + 8);
    }
    if (!dn_range(available, position, size)) return 0;
    end = position + size;
    while (position < end) {
        unsigned opcode = code[position++], operand;
        if (opcode == 0xfe && position < end) opcode = 0xfe00 | code[position++];
        operand = dn_operand_size(opcode);
        if (operand == 0x20) {
            if (!dn_range(end, position, 4)) return 0;
            size = xxemul_dotnet_u32(code + position);
            if (size > (end - position - 4) / 4) return 0;
            position += 4 + size * 4;
            continue;
        }
        if (!dn_range(end, position, operand & 15)) return 0;
        if ((operand & 0x10) && code[position + 3] == 10) {
            uint32_t rid = xxemul_dotnet_u32(code + position) & 0xffffff, target = 0;
            if (rid && (opcode == 0x28 || opcode == 0x6f || opcode == 0x73 || opcode == 0xfe06)) {
                target = (opcode == 0x73 ? linker->constructors : linker->methods)[library][rid - 1];
                /* A method of the library can use the one that it stands for. */
                if (target && !constrained && target != self) {
                    dn_patch(code + position, DN_TOKEN(6, linker->base[6] + target));
                    if (opcode != 0xfe06) code[position - 1] = 0x28;
                    position += 4;
                    constrained = 0;
                    continue;
                }
            } else if (rid && (opcode == 0x7e || opcode == 0x7f) && (target = linker->fields[library][rid - 1]) != 0) {
                dn_patch(code + position, DN_TOKEN(4, linker->base[4] + target));
                position += 4;
                continue;
            }
        }
        constrained = opcode == 0xfe16;
        if (operand & 0x10) dn_link_token_at(linker, library, code + position);
        position += operand & 15;
    }
    while (more) {
        size_t width, i;
        position = (position + 3) & ~(size_t)3;
        if (!dn_range(available, position, 4)) return 0;
        more = (code[position] & 0x80) != 0;
        width = code[position] & 0x40 ? 24 : 12;
        size = width == 24 ? (size_t)code[position + 1] | (size_t)code[position + 2] << 8 | (size_t)code[position + 3] << 16 : code[position + 1];
        if (size < 4 || !dn_range(available, position, size)) return 0;
        for (i = position + 4; i + width <= position + size; i += width)
            if (!(code[i] & 7)) dn_link_token_at(linker, library, code + i + width - 4);
        position += size;
    }
    return 1;
}

static uint32_t dn_link_coded(const dn_linker *linker, int library, unsigned kind, uint32_t value)
{
    unsigned bits = dn_coded_bits[kind], tag;
    int table = dn_coded_tables[kind][value & ((1u << bits) - 1)];
    uint32_t token;
    if (!(value >> bits) || table < 0 || (!library && kind != 1 && kind != 2)) return value;
    token = dn_link_token(linker, library, DN_TOKEN(table, value >> bits));
    for (tag = 0; dn_coded_tables[kind][tag] != (int)(token >> 24); ++tag) {
    }
    return (token & 0xffffff) << bits | tag;
}
static unsigned dn_link_coded_width(const dn_linker *linker, unsigned kind)
{
    xx_dotnet_inspect_cli cli;
    memcpy(cli.pRows, linker->rows, sizeof(cli.pRows) < sizeof(linker->rows) ? sizeof(cli.pRows) : sizeof(linker->rows));
    return dn_coded_width(&cli, kind);
}
static int dn_has_types(unsigned table)
{
    return table == 4 || table == 6 || table == 10 || table == 17 || table == 23 || table == 27 || table == 43;
}
static void dn_link_rows(dn_linker *linker, dn_buffer *out, unsigned table, int library)
{
    dn_loader *loader = library ? &linker->b : &linker->a;
    const xx_dotnet_inspect_cli *cli = loader->cli;
    uint32_t rid, rows = cli->pRows[table];
    unsigned string_width = linker->strings.size > 0xffff ? 4 : 2;
    unsigned widths[13], i;
    for (i = 0; i < 13; ++i) widths[i] = dn_link_coded_width(linker, i);
    for (rid = 1; rid <= rows && !linker->failed; ++rid) {
        const uint8_t *row = dn_row(loader, table, rid);
        unsigned column;
        if (!row) {
            linker->failed = 1;
            return;
        }
        for (column = 0; column < dn_schemas[table].count; ++column) {
            unsigned spec = dn_schemas[table].columns[column], kind = spec & 0xff;
            uint32_t value;
            if (spec == DN_U2) {
                dn_put(out, row, 2);
                row += 2;
            } else if (spec == DN_U4) {
                value = xxemul_dotnet_u32(row);
                if (library && value && column == 0 && (table == 6 || table == 29)) value = value - linker->code_base + linker->code_rva;
                dn_put_number(out, value, 4);
                row += 4;
            } else if (spec == DN_STRING) {
                value = dn_index(&row, cli->nStringIndexSize);
                if (library && value) value += (uint32_t)linker->string_base;
                dn_put_number(out, value, string_width);
            } else if (spec == DN_GUID) {
                value = dn_index(&row, cli->nGuidIndexSize);
                dn_put_number(out, library ? 0 : value, (unsigned)linker->a.cli->nGuidIndexSize);
            } else if (spec == DN_BLOB) {
                value = dn_index(&row, cli->nBlobIndexSize);
                if (library || dn_has_types(table)) value = dn_link_blob(linker, library, table, value);
                dn_put_number(out, value, 4);
            } else if ((spec & 0xf00) == 0x200) {
                value = dn_index(&row, (int)dn_coded_width(cli, kind));
                value = dn_link_coded(linker, library, kind, value);
                if (table == 43 && (value & 1) && linker->methods[library][(value >> 1) - 1 - (library ? linker->base[10] : 0)])
                    value = (linker->base[6] + linker->methods[library][(value >> 1) - 1 - (library ? linker->base[10] : 0)]) << 1;
                dn_put_number(out, value, widths[kind]);
            } else {
                value = dn_index(&row, cli->pIndexSize[kind]);
                if (library && value) value += linker->base[kind];
                dn_put_number(out, value, linker->rows[kind] > 0xffff ? 4 : 2);
            }
        }
    }
}

static int dn_link_open(dn_loader *loader, xxemul_dotnet_program *view, const uint8_t *data, size_t size, xx_io_device **device)
{
    memset(view, 0, sizeof(*view));
    memset(loader, 0, sizeof(*loader));
    view->data = (uint8_t *)data;
    view->size = size;
    loader->program = view;
    loader->cli = &loader->inspection.cli;
    loader->work = DN_WORK_LIMIT;
    *device = xx_io_mem_open_ro(data, size);
    return *device && xx_dotnet_inspect_analyze_from_device(&loader->inspection, *device, 0, NULL) && dn_validate_image(loader);
}

typedef struct dn_link_name {
    const char *name;
    uint32_t rid;
} dn_link_name;
static int dn_name_order(const void *left, const void *right)
{
    return strcmp(((const dn_link_name *)left)->name, ((const dn_link_name *)right)->name);
}
static uint32_t dn_find_name(const dn_link_name *list, size_t count, const char *text)
{
    dn_link_name key = {text, 0};
    const dn_link_name *found = (const dn_link_name *)bsearch(&key, list, count, sizeof(*list), dn_name_order);
    return found ? found->rid : 0;
}
/* The library method for a method that the emulator may lack; kind 0: the method itself, 1: the same of a value type,
 * 2: a constructor for newobj. */
static uint32_t dn_library_method(const dn_link_name *list, size_t count, const xxemul_dotnet_method *method, int kind, const char *space)
{
    const char *signature = method->info.signature, *type = method->info.type_name;
    int constructor = !strcmp(method->info.name, ".ctor"), length;
    char name[1024], *at;
    if (kind == 2) {
        const char *end = strrchr(signature, ')');
        if (!constructor || !end) return 0;
        length = snprintf(name, sizeof(name), "%s.%s::ctor%.*s%s", space, type, (int)(end + 1 - signature), signature, type);
    } else if (method->signature.has_this) {
        /* A value has its address first: the static Char.ToString(char) is another method. */
        uint8_t primitive = kind ? 0 : xxemul_dotnet_primitive_type(type);
        if (primitive >= 2 && primitive <= 13) return 0;
        length = snprintf(name, sizeof(name), "%s.%s::%s(%s%s%s%s", space, type, constructor ? "init" : method->info.name, type, kind ? "&" : "",
                          signature[1] == ')' ? "" : ",", signature + 1);
    } else length = snprintf(name, sizeof(name), "%s.%s", space, method->info.selector);
    if (length <= 0 || (size_t)length >= sizeof(name)) return 0;
    /* C# has no methods that differ in the result only: op_Explicit_Int32. */
    if (!strcmp(method->info.name, "op_Explicit") || !strcmp(method->info.name, "op_Implicit")) {
        const char *target = strrchr(signature, ')') + 1, *last = strrchr(target, '.');
        size_t part = strcspn(last ? last + 1 : target, "*<`[");
        length = snprintf(name, sizeof(name), "%s.%s::%s_%.*s%s%s", space, type, method->info.name, (int)part, last ? last + 1 : target,
                          strchr(target, '*') ? "Pointer" : "", signature);
        if (length <= 0 || (size_t)length >= sizeof(name)) return 0;
    }
    for (at = name + 3; *at && *at != ':'; ++at)
        if (*at == '.' || *at == '+') *at = '_';
    return dn_find_name(list, count, name);
}

static const struct {
    const char *member;
    int files;
} dn_host_members[] = {
#include "xxemul_dotnet_link_host.inc"
};
static int dn_host_has(const char *member, int files)
{
    size_t low = 0, high = sizeof(dn_host_members) / sizeof(*dn_host_members);
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        int order = strcmp(member, dn_host_members[middle].member);
        if (!order) return !files || !dn_host_members[middle].files;
        if (order < 0) high = middle;
        else low = middle + 1;
    }
    return 0;
}
static int dn_stream_type(const char *name)
{
    return !strncmp(name, "System.IO.", 10) || !strncmp(name, "System.Text.", 12);
}
/* Whether a signature has one of the stream types of the library. */
static int dn_mentions_stream(const dn_link_name *types, size_t count, const char *signature)
{
    while (*signature) {
        size_t length = strspn(signature, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._+`");
        char name[128];
        if (!length) {
            ++signature;
            continue;
        }
        if (length < sizeof(name)) {
            memcpy(name, signature, length);
            name[length] = 0;
            if (dn_stream_type(name) && dn_find_name(types, count, name)) return 1;
        }
        signature += length;
    }
    return 0;
}
static void dn_find_members(dn_linker *linker, int from_library, const xxemul_dotnet_program *from, const xxemul_dotnet_program *library,
                            const dn_link_name *methods, int streams, size_t *used)
{
    /* The output of the emulator goes on past the writers of the library until the program sets one of its own. */
    int console = 0;
    size_t i, j;
    for (i = 0; streams && i < from->memberref_count; ++i)
        if (from->memberref_map[i] != SIZE_MAX && !strncmp(from->methods[from->memberref_map[i]].info.selector, "System.Console::Set", 19)) console = 1;
    for (i = 0; i < from->memberref_count; ++i) {
        size_t index = from->memberref_map[i];
        const xxemul_dotnet_method *method;
        uint32_t *at = linker->methods[from_library] + i;
        if (index == SIZE_MAX) {
            const xxemul_dotnet_field *field;
            size_t length;
            char name[256];
            if (!from->fieldref_map || (index = from->fieldref_map[i]) == SIZE_MAX) continue;
            field = &from->field_refs[index];
            if ((field->owner_token >> 24) != 1) continue;
            /* A field of a type of the library or of the class for that type. */
            j = !from_library && linker->definitions[(field->owner_token & 0xffffff) - 1] ? 0 : 3;
            length = (size_t)snprintf(name, sizeof(name), "%s%s", j ? "Xx." : "", field->info.type_name);
            if (length >= sizeof(name)) continue;
            for (; j && j < length; ++j)
                if (name[j] == '.' || name[j] == '+') name[j] = '_';
            for (j = 0; j < library->field_count; ++j)
                if (!strcmp(library->fields[j].name, field->name) && !strcmp(library->fields[j].info.type_name, name)) break;
            if (j == library->field_count) continue;
            linker->fields[from_library][i] = (uint32_t)j + 1;
            ++*used;
            continue;
        }
        method = &from->methods[index];
        if ((method->owner_token >> 24) != 1) continue;
        /* An interface of the library can have a class for the objects of the emulator as well. */
        j = !from_library && linker->definitions[(method->owner_token & 0xffffff) - 1];
        if (streams && !j && (console || strncmp(method->info.selector, "System.Console::", 16) || strstr(method->info.selector, "System.IO.") ||
                        strstr(method->info.selector, "System.Text."))) {
            *at = dn_library_method(methods, library->method_def_count, method, 0, "Xs");
            if (!*at) linker->constructors[from_library][i] = dn_library_method(methods, library->method_def_count, method, 2, "Xs");
        }
        if (!*at) *at = dn_library_method(methods, library->method_def_count, method, 0, "Xx");
        if (!*at) *at = dn_library_method(methods, library->method_def_count, method, 1, "Xx");
        if (!linker->constructors[from_library][i])
            linker->constructors[from_library][i] = dn_library_method(methods, library->method_def_count, method, 2, "Xx");
        if (*at || linker->constructors[from_library][i]) ++*used;
    }
}
/* A member that works with a real file, which needs the functions of Windows. */
static int dn_opens_file(const xxemul_dotnet_method_info *method)
{
    static const char *const types[] = {"File", "Directory", "FileStream", "FileInfo", "DirectoryInfo", "FileSystemInfo", "DriveInfo"};
    const char *type = method->type_name;
    size_t i;
    if (strncmp(type, "System.IO.", 10)) return 0;
    type += 10;
    for (i = 0; i < sizeof(types) / sizeof(*types); ++i)
        if (!strcmp(type, types[i])) return 1;
    if (!strcmp(type, "Path")) return !strcmp(method->name, "GetFullPath") || !strncmp(method->name, "GetTemp", 7);
    return (!strcmp(type, "StreamReader") || !strcmp(type, "StreamWriter")) && !strncmp(method->signature, "(System.String", 14);
}
/* Whether the program gets the streams of the library. */
static int dn_needs_streams(const xxemul_dotnet_program *program, int files, const xxemul_dotnet_program *library, const dn_link_name *types,
                            const dn_link_name *methods)
{
    size_t i;
    int needed = 0;
    for (i = 0; i < program->type_def_count; ++i) {
        uint32_t base = program->types[i].extends_token;
        const char *name;
        if ((base >> 24) != 1) continue;
        name = program->types[program->type_def_count + (base & 0xffffff) - 1].name;
        if (dn_stream_type(name) && dn_find_name(types, library->type_def_count, name)) needed = 1;
    }
    for (i = 0; i < program->memberref_count; ++i) {
        size_t index = program->memberref_map[i];
        const xxemul_dotnet_method *method;
        if (index == SIZE_MAX) {
            const xxemul_dotnet_field *field;
            if (!program->fieldref_map || (index = program->fieldref_map[i]) == SIZE_MAX) continue;
            field = &program->field_refs[index];
            if ((field->owner_token >> 24) == 1 && dn_stream_type(field->info.type_name) &&
                dn_find_name(types, library->type_def_count, field->info.type_name)) needed = 1;
            continue;
        }
        method = &program->methods[index];
        if ((method->owner_token >> 24) != 1) continue;
        if (!files && dn_opens_file(&method->info) && dn_host_has(method->info.selector, files)) return 0;
        if (dn_stream_type(method->info.type_name) && dn_find_name(types, library->type_def_count, method->info.type_name)) {
            if (!dn_host_has(method->info.selector, files)) needed = 1;
        } else if (dn_mentions_stream(types, library->type_def_count, method->info.signature)) {
            int replaced = dn_library_method(methods, library->method_def_count, method, 0, "Xs") != 0 ||
                           dn_library_method(methods, library->method_def_count, method, 2, "Xs") != 0;
            /* The emulator cannot use a stream of the library. */
            if (!replaced && dn_host_has(method->info.selector, files)) return 0;
            if (replaced && !dn_host_has(method->info.selector, files)) needed = 1;
        }
    }
    return needed;
}

/* Reflection and dynamic can call any member. */
static int dn_calls_by_name(const xxemul_dotnet_program *program)
{
    size_t i;
    for (i = 0; i < program->type_ref_count; ++i) {
        const char *name = program->types[program->type_def_count + i].name;
        if (!strcmp(name, "System.Reflection.MethodBase") || !strcmp(name, "System.Reflection.PropertyInfo") ||
            !strcmp(name, "System.Runtime.CompilerServices.CallSite")) return 1;
    }
    return 0;
}

/* NULL with XXEMUL_STATUS_OK if the program needs nothing of the library or has a form that is not handled. */
xxemul_dotnet_program *xxemul_dotnet_link(const xxemul_dotnet_program *program, int files, const uint8_t *library_data, size_t library_size, xxemul_status *status)
{
    /* Attributes too: nothing looks at those of the library. */
    static const uint8_t left_out[] = {0, 12, 13, 14, 30, 31, 32, 33, 34, 36, 37, 38, 39, 40};
    dn_linker *linker = (dn_linker *)calloc(1, sizeof(*linker));
    xxemul_dotnet_program view_a, view_b, *library = NULL, *result = NULL;
    xx_io_device *device_a = NULL, *device_b = NULL;
    dn_link_name *types = NULL, *methods = NULL;
    size_t i, j, used = 0, header, at;
    dn_buffer tables = {0}, root = {0}, image = {0};
    uint8_t *text, *seen = NULL;
    const xx_pe_inspect_section *section = NULL, *last = NULL;
    uint64_t valid = 0;
    int streams;
    unsigned t;
    *status = XXEMUL_STATUS_OK;
    if (!linker) goto memory;
    library = xxemul_dotnet_create(library_data, library_size, status);
    if (!library) goto done;
    types = (dn_link_name *)malloc(library->type_def_count * sizeof(*types));
    methods = (dn_link_name *)malloc((library->method_def_count + 1) * sizeof(*methods));
    linker->definitions = (uint32_t *)calloc(program->type_ref_count + 1, sizeof(uint32_t));
    for (i = 0; i < 2; ++i) {
        size_t count = (i ? library : program)->memberref_count + 1;
        linker->methods[i] = (uint32_t *)calloc(count, sizeof(uint32_t));
        linker->constructors[i] = (uint32_t *)calloc(count, sizeof(uint32_t));
        linker->fields[i] = (uint32_t *)calloc(count, sizeof(uint32_t));
        if (!linker->methods[i] || !linker->constructors[i] || !linker->fields[i]) goto memory;
    }
    if (!types || !methods || !linker->definitions) goto memory;
    for (i = 0; i < library->type_def_count; ++i) {
        types[i].name = library->types[i].name;
        types[i].rid = (uint32_t)i + 1;
    }
    for (i = 0; i < library->method_def_count; ++i) {
        methods[i].name = library->methods[i].info.selector;
        methods[i].rid = (uint32_t)i + 1;
    }
    qsort(types, library->type_def_count, sizeof(*types), dn_name_order);
    qsort(methods, library->method_def_count, sizeof(*methods), dn_name_order);
    streams = dn_needs_streams(program, files, library, types, methods);
    for (i = 0; i < program->type_ref_count; ++i) {
        const xxemul_dotnet_class *type = &program->types[program->type_def_count + i];
        uint32_t rid = dn_find_name(types, library->type_def_count, type->name), scope = type->resolution_scope;
        for (j = 0; j < DN_DEPTH_LIMIT && (scope >> 24) == 1; ++j) scope = program->types[program->type_def_count + (scope & 0xffffff) - 1].resolution_scope;
        if (!rid || (scope >> 24) != 35 || (!streams && dn_stream_type(type->name))) continue;
        linker->definitions[i] = rid;
        ++used;
    }
    dn_find_members(linker, 0, program, library, methods, streams, &used);
    if (!used && !dn_calls_by_name(program)) goto done;
    dn_find_members(linker, 1, library, library, methods, 0, &used);
    if (!dn_link_open(&linker->a, &view_a, program->data, program->size, &device_a) ||
        !dn_link_open(&linker->b, &view_b, library_data, library_size, &device_b)) goto done;
    for (t = 0; t < 45; ++t)
        if ((t == 3 || t == 5 || t == 7 || t == 19 || t == 22) && linker->a.cli->pRows[t]) goto done;
    for (t = 0; t < 45; ++t) {
        uint32_t rows = linker->b.cli->pRows[t];
        if (memchr(left_out, (int)t, sizeof(left_out))) rows = 0;
        linker->base[t] = linker->a.cli->pRows[t];
        linker->rows[t] = linker->base[t] + rows;
        if (linker->rows[t]) valid |= UINT64_C(1) << t;
    }
    dn_put(&linker->strings, view_a.data + linker->a.cli->nStringsOffset, (size_t)linker->a.cli->nStringsSize);
    linker->string_base = linker->strings.size;
    dn_put(&linker->strings, view_b.data + linker->b.cli->nStringsOffset, (size_t)linker->b.cli->nStringsSize);
    dn_put(&linker->blobs, view_a.data + linker->a.cli->nBlobOffset, (size_t)linker->a.cli->nBlobSize);
    if (linker->a.cli->nUSSize > 0) dn_put(&linker->user_strings, view_a.data + linker->a.cli->nUSOffset, (size_t)linker->a.cli->nUSSize);
    else dn_put_zeros(&linker->user_strings, 1);
    linker->user_string_base = linker->user_strings.size;
    if (linker->b.cli->nUSSize > 0) dn_put(&linker->user_strings, view_b.data + linker->b.cli->nUSOffset, (size_t)linker->b.cli->nUSSize);
    /* The code of the library and the new metadata go behind a copy of the last section. */
    for (i = 0; i < (size_t)linker->a.inspection.pe.nSectionCount; ++i)
        if (!last || linker->a.inspection.pe.pSections[i].nVirtualAddress > last->nVirtualAddress) last = linker->a.inspection.pe.pSections + i;
    for (i = 0; i < (size_t)linker->b.inspection.pe.nSectionCount; ++i) {
        const xx_pe_inspect_section *candidate = linker->b.inspection.pe.pSections + i;
        if ((uint64_t)linker->b.cli->nCliOffset >= candidate->nPointerToRawData &&
            (uint64_t)linker->b.cli->nCliOffset - candidate->nPointerToRawData < candidate->nSizeOfRawData) section = candidate;
    }
    if (!last || !section) goto done;
    dn_put(&image, view_a.data, view_a.size);
    if (image.failed) goto memory;
    for (i = 0; i < program->method_def_count; ++i) {
        size_t offset, available;
        if (!program->methods[i].code) continue;
        if (!dn_rva(&linker->a, program->methods[i].info.rva, 1, &offset, &available) ||
            !dn_link_body(linker, 0, 0, image.data + offset, available)) goto invalid;
    }
    dn_put_zeros(&image, (size_t)(0 - image.size) & 511);
    header = image.size;
    {
        /* dn_put may move the image: the source must not be inside it. */
        uint8_t *copy = (uint8_t *)malloc((size_t)last->nSizeOfRawData + 1);
        if (!copy) goto memory;
        memcpy(copy, image.data + last->nPointerToRawData, last->nSizeOfRawData);
        dn_put(&image, copy, last->nSizeOfRawData);
        free(copy);
    }
    dn_put_zeros(&image, (size_t)(0 - image.size) & 15);
    at = image.size;
    linker->code_base = section->nVirtualAddress;
    linker->code_rva = last->nVirtualAddress + (uint32_t)(at - header);
    dn_put(&image, view_b.data + section->nPointerToRawData, section->nSizeOfRawData);
    seen = (uint8_t *)calloc((size_t)section->nSizeOfRawData + 1, 1);
    if (image.failed || !seen) goto memory;
    text = image.data + at;
    for (i = 0; i < library->method_def_count; ++i) {
        uint32_t rva = library->methods[i].info.rva;
        if (!rva) continue;
        if (rva < linker->code_base || rva - linker->code_base >= section->nSizeOfRawData) goto invalid;
        rva -= linker->code_base;
        /* The compiler shares equal bodies. */
        if (seen[rva]) continue;
        seen[rva] = 1;
        if (!dn_link_body(linker, 1, (uint32_t)i + 1, text + rva, section->nSizeOfRawData - rva)) goto invalid;
    }
    /* The index of a blob is four bytes wide always: the final size of the heap is not known yet. */
    dn_put_number(&tables, 0, 4);
    dn_put_number(&tables, 2, 2); /* Version 2.0. */
    dn_put_number(&tables, (linker->strings.size > 0xffff ? 1u : 0u) | (linker->a.cli->nGuidIndexSize == 4 ? 2u : 0u) | 4u, 1);
    dn_put_number(&tables, 1, 1);
    dn_put_number(&tables, valid, 8);
    dn_put_number(&tables, 0, 8); /* No table is known to be sorted now. */
    for (t = 0; t < 45; ++t)
        if (linker->rows[t]) dn_put_number(&tables, linker->rows[t], 4);
    for (t = 0; t < 45; ++t) {
        dn_link_rows(linker, &tables, t, 0);
        if (linker->rows[t] != linker->base[t]) dn_link_rows(linker, &tables, t, 1);
    }
    if (linker->failed || tables.failed || linker->blobs.failed || linker->strings.failed || linker->user_strings.failed) goto invalid;
    {
        static const char *const names[] = {"#~", "#Strings", "#US", "#GUID", "#Blob"};
        const uint8_t *old = view_a.data + linker->a.cli->nMetaOffset;
        const size_t version = 16 + ((size_t)(xxemul_dotnet_u32(old + 12) + 3u) & ~(size_t)3u);
        dn_buffer guid = {(uint8_t *)view_a.data + linker->a.cli->nGuidOffset, (size_t)linker->a.cli->nGuidSize, 0, 0};
        const dn_buffer *streams[] = {&tables, &linker->strings, &linker->user_strings, &guid, &linker->blobs};
        size_t offset = version + 4;
        for (i = 0; i < 5; ++i) offset += 8 + ((strlen(names[i]) + 4) & ~(size_t)3);
        dn_put(&root, old, version);
        dn_put_number(&root, 0, 2);
        dn_put_number(&root, 5, 2);
        for (i = 0; i < 5; ++i) {
            size_t length = strlen(names[i]);
            dn_put_number(&root, offset, 4);
            dn_put_number(&root, i == 3 ? streams[i]->size : (streams[i]->size + 3) & ~(size_t)3, 4);
            dn_put(&root, names[i], length);
            dn_put_zeros(&root, 4 - (length & 3));
            offset += (streams[i]->size + 3) & ~(size_t)3;
        }
        for (i = 0; i < 5; ++i) {
            dn_put(&root, streams[i]->data, streams[i]->size);
            dn_put_zeros(&root, (size_t)(0 - streams[i]->size) & 3);
        }
    }
    dn_put_zeros(&image, (size_t)(0 - image.size) & 15);
    at = image.size;
    dn_put(&image, root.data, root.size);
    dn_put_zeros(&image, (size_t)(0 - image.size) & 511);
    if (image.failed || root.failed) goto memory;
    {
        size_t cor = (size_t)linker->a.cli->nCliOffset, pe = xxemul_dotnet_u32(image.data + 0x3c), row;
        row = pe + 24 + xxemul_dotnet_u16(image.data + pe + 20) + 40 * (size_t)(last - linker->a.inspection.pe.pSections);
        if (!dn_range(image.size, row, 40) || xxemul_dotnet_u32(image.data + row + 12) != last->nVirtualAddress) goto invalid;
        if (cor >= last->nPointerToRawData && cor - last->nPointerToRawData < last->nSizeOfRawData) cor = cor - last->nPointerToRawData + header;
        dn_patch(image.data + cor + 8, last->nVirtualAddress + (uint32_t)(at - header));
        dn_patch(image.data + cor + 12, (uint32_t)root.size);
        dn_patch(image.data + row + 8, (uint32_t)(image.size - header));
        dn_patch(image.data + row + 16, (uint32_t)(image.size - header));
        dn_patch(image.data + row + 20, (uint32_t)header);
        dn_patch(image.data + pe + 80, (last->nVirtualAddress + (uint32_t)(image.size - header) + 0x1fff) & ~UINT32_C(0x1fff));
    }
    result = dn_create(NULL, image.data, image.size, status);
    image.data = NULL;
    if (result) {
        result->library_type_begin = program->type_def_count;
        result->library_method_begin = program->method_def_count;
        /* The objects of the emulator answer the interfaces that the library declares, too. */
        for (i = result->library_method_begin; i < result->method_def_count; ++i) result->methods[i].info.assembly_name = "mscorlib";
        /* Without these classes the emulator has its own streams: they must not be found by name. */
        for (i = result->library_method_begin; !streams && i < result->method_def_count; ++i) {
            char *selector = (char *)(uintptr_t)result->methods[i].info.selector;
            if (dn_stream_type(selector)) selector[0] = '~';
        }
        for (i = result->library_type_begin; !streams && i < result->type_def_count; ++i)
            if (result->types[i].name && dn_stream_type(result->types[i].name)) result->types[i].name[0] = '~';
        if (!streams && result->types_by_name)
            qsort(result->types_by_name, result->type_count, sizeof(*result->types_by_name), dn_class_name_order);
    }
    goto done;
invalid:
    *status = XXEMUL_STATUS_INVALID_IMAGE;
    goto done;
memory:
    *status = XXEMUL_STATUS_OUT_OF_MEMORY;
done:
    if (linker) {
        free(linker->strings.data);
        free(linker->blobs.data);
        free(linker->user_strings.data);
        free(linker->definitions);
        for (i = 0; i < 2; ++i) {
            free(linker->methods[i]);
            free(linker->constructors[i]);
            free(linker->fields[i]);
        }
        xx_dotnet_inspect_free(&linker->a.inspection);
        xx_dotnet_inspect_free(&linker->b.inspection);
    }
    free(linker);
    if (device_a) xx_io_close(device_a);
    if (device_b) xx_io_close(device_b);
    free(image.data);
    free(root.data);
    free(tables.data);
    free(types);
    free(methods);
    free(seen);
    xxemul_dotnet_destroy(library);
    return result;
}
