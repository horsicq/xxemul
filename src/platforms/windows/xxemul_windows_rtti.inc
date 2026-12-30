/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* Type descriptors use the MSVC type encoding, without a symbol or its
 * storage class. Keep parsing and rendering bounded, including the expansion
 * of compressed name and parameter references. */
#define WIN_RTTI_INPUT 4096u
#define WIN_RTTI_TEXT 32768u
#define WIN_RTTI_NODES 512u
#define WIN_RTTI_DEPTH 48u
#define WIN_RTTI_SCOPES 64u
#define WIN_RTTI_REFS 10u

enum win_rtti_kind {
    WIN_RTTI_ATOM, WIN_RTTI_TAG, WIN_RTTI_LITERAL, WIN_RTTI_POINTER,
    WIN_RTTI_ARRAY, WIN_RTTI_FUNCTION
};

enum win_rtti_qualifier {
    WIN_RTTI_CONST = 1u, WIN_RTTI_VOLATILE = 2u, WIN_RTTI_PTR64 = 4u,
    WIN_RTTI_RESTRICT = 8u, WIN_RTTI_UNALIGNED = 16u
};

typedef struct win_rtti_span {
    uint16_t start, size;
} win_rtti_span;

typedef struct win_rtti_type {
    const char *label;
    win_rtti_span name;
    uint16_t child, items;
    uint8_t kind, cv, modifiers, reference, variadic, no_throw;
} win_rtti_type;

typedef struct win_rtti_item {
    uint64_t value;
    uint16_t next;
} win_rtti_item;

typedef struct win_rtti_refs {
    win_rtti_span names[WIN_RTTI_REFS];
    unsigned count;
} win_rtti_refs;

typedef struct win_rtti_parser {
    const char *at;
    char text[WIN_RTTI_TEXT];
    size_t used;
    win_rtti_type types[WIN_RTTI_NODES];
    win_rtti_item items[WIN_RTTI_NODES];
    unsigned type_count, item_count, depth;
    win_rtti_refs refs;
    int failed;
} win_rtti_parser;

static int win_rtti_take(win_rtti_parser *p, char code)
{
    if (*p->at != code) return 0;
    ++p->at;
    return 1;
}

static int win_rtti_prefix(win_rtti_parser *p, const char *prefix)
{
    const size_t size = strlen(prefix);
    if (strncmp(p->at, prefix, size)) return 0;
    p->at += size;
    return 1;
}

static void win_rtti_expect(win_rtti_parser *p, char code)
{
    if (!win_rtti_take(p, code)) p->failed = 1;
}

static void win_rtti_text(win_rtti_parser *p, const char *text, size_t size)
{
    if (size >= sizeof(p->text) - p->used) {
        p->failed = 1;
        return;
    }
    memcpy(p->text + p->used, text, size);
    p->used += size;
}

static void win_rtti_write(win_rtti_parser *p, const char *text)
{
    win_rtti_text(p, text, strlen(text));
}

static void win_rtti_write_span(win_rtti_parser *p, win_rtti_span span)
{
    win_rtti_text(p, p->text + span.start, span.size);
}

static win_rtti_span win_rtti_span_at(const win_rtti_parser *p, size_t start)
{
    win_rtti_span span = {(uint16_t)start, (uint16_t)(p->used - start)};
    return span;
}

static void win_rtti_print_number(win_rtti_parser *p, uint64_t value)
{
    char text[32];
    const int size = snprintf(text, sizeof(text), "%llu", (unsigned long long)value);
    if (size < 0 || (size_t)size >= sizeof(text)) p->failed = 1;
    else win_rtti_text(p, text, (size_t)size);
}

static uint64_t win_rtti_number(win_rtti_parser *p)
{
    uint64_t result = 0u;
    if (*p->at >= '0' && *p->at <= '9') return (uint64_t)(*p->at++ - '0' + 1);
    if (*p->at < 'A' || *p->at > 'P') {
        p->failed = 1;
        return 0u;
    }
    do {
        if (result > UINT64_MAX >> 4) {
            p->failed = 1;
            return 0u;
        }
        result = (result << 4) | (unsigned)(*p->at++ - 'A');
    } while (*p->at >= 'A' && *p->at <= 'P');
    win_rtti_expect(p, '@');
    return result;
}

static uint16_t win_rtti_new_type(win_rtti_parser *p, enum win_rtti_kind kind)
{
    if (p->type_count + 1u >= WIN_RTTI_NODES) {
        p->failed = 1;
        return 0u;
    }
    ++p->type_count;
    p->types[p->type_count].kind = (uint8_t)kind;
    return (uint16_t)p->type_count;
}

static void win_rtti_push_item(win_rtti_parser *p, uint16_t *head, uint16_t *tail, uint64_t value)
{
    if (p->item_count + 1u >= WIN_RTTI_NODES) {
        p->failed = 1;
        return;
    }
    ++p->item_count;
    if (*tail) p->items[*tail].next = (uint16_t)p->item_count;
    else *head = (uint16_t)p->item_count;
    *tail = (uint16_t)p->item_count;
    p->items[*tail].value = value;
}

static void win_rtti_remember_name(win_rtti_parser *p, win_rtti_span name)
{
    if (p->refs.count == WIN_RTTI_REFS) return;
    for (unsigned i = 0u; i < p->refs.count; ++i) {
        const win_rtti_span old = p->refs.names[i];
        if (name.size == old.size && !memcmp(p->text + name.start, p->text + old.start, name.size))
            return;
    }
    p->refs.names[p->refs.count++] = name;
}

static void win_rtti_cv(win_rtti_parser *p, unsigned cv)
{
    if (cv & WIN_RTTI_CONST) win_rtti_write(p, " const");
    if (cv & WIN_RTTI_VOLATILE) win_rtti_write(p, " volatile");
}

static void win_rtti_modifiers(win_rtti_parser *p, unsigned flags)
{
    if (flags & WIN_RTTI_PTR64) win_rtti_write(p, " __ptr64");
    if (flags & WIN_RTTI_RESTRICT) win_rtti_write(p, " __restrict");
}

static void win_rtti_space(win_rtti_parser *p)
{
    if (!p->used) return;
    const char last = p->text[p->used - 1u];
    if (last != ' ' && last != '(')
        win_rtti_write(p, " ");
}

static void win_rtti_pre(win_rtti_parser *p, uint16_t id);
static void win_rtti_post(win_rtti_parser *p, uint16_t id);

static void win_rtti_pre(win_rtti_parser *p, uint16_t id)
{
    if (!id || p->failed) return;
    const win_rtti_type *type = &p->types[id];
    const win_rtti_type *child = &p->types[type->child];
    switch (type->kind) {
    case WIN_RTTI_ATOM:
        win_rtti_write(p, type->label);
        win_rtti_cv(p, type->cv);
        break;
    case WIN_RTTI_TAG:
        win_rtti_write(p, type->label);
        win_rtti_write_span(p, type->name);
        win_rtti_cv(p, type->cv);
        break;
    case WIN_RTTI_LITERAL:
        win_rtti_write_span(p, type->name);
        break;
    case WIN_RTTI_ARRAY:
        win_rtti_pre(p, type->child);
        win_rtti_cv(p, type->cv);
        break;
    case WIN_RTTI_FUNCTION:
        win_rtti_pre(p, type->child);
        if (type->child) win_rtti_write(p, " ");
        win_rtti_write(p, type->label);
        break;
    case WIN_RTTI_POINTER:
        if (child->kind == WIN_RTTI_FUNCTION) {
            const win_rtti_type *result = &p->types[child->child];
            const int nested = result->kind == WIN_RTTI_POINTER &&
                               p->types[result->child].kind == WIN_RTTI_FUNCTION;
            win_rtti_pre(p, child->child);
            win_rtti_write(p, nested ? "(" : " (");
            win_rtti_write(p, child->label);
            if (type->name.size || (type->modifiers & WIN_RTTI_UNALIGNED))
                win_rtti_write(p, " ");
        } else {
            win_rtti_pre(p, type->child);
            win_rtti_space(p);
            if (child->kind == WIN_RTTI_ARRAY) win_rtti_write(p, "(");
        }
        if (type->modifiers & WIN_RTTI_UNALIGNED) win_rtti_write(p, "__unaligned ");
        if (type->name.size) {
            win_rtti_write_span(p, type->name);
            win_rtti_write(p, "::");
        }
        win_rtti_write(p, type->reference == 2u ? "&&" : type->reference ? "&" : "*");
        win_rtti_modifiers(p, type->modifiers);
        win_rtti_cv(p, type->cv);
        break;
    }
}

static void win_rtti_post(win_rtti_parser *p, uint16_t id)
{
    if (!id || p->failed) return;
    const win_rtti_type *type = &p->types[id];
    const win_rtti_type *child = &p->types[type->child];
    switch (type->kind) {
    case WIN_RTTI_POINTER:
        if (child->kind == WIN_RTTI_ARRAY || child->kind == WIN_RTTI_FUNCTION)
            win_rtti_write(p, ")");
        win_rtti_post(p, type->child);
        break;
    case WIN_RTTI_ARRAY:
        if (p->used && p->text[p->used - 1u] != ')') win_rtti_write(p, " ");
        for (uint16_t it = type->items; it; it = p->items[it].next) {
            win_rtti_write(p, "[");
            win_rtti_print_number(p, p->items[it].value);
            win_rtti_write(p, "]");
        }
        win_rtti_post(p, type->child);
        break;
    case WIN_RTTI_FUNCTION:
        win_rtti_write(p, "(");
        if (!type->items && !type->variadic) win_rtti_write(p, "void");
        for (uint16_t it = type->items; it && !p->failed; it = p->items[it].next) {
            const uint16_t parameter = (uint16_t)p->items[it].value;
            win_rtti_pre(p, parameter);
            win_rtti_post(p, parameter);
            if (p->items[it].next) win_rtti_write(p, ",");
        }
        if (type->variadic) win_rtti_write(p, type->items ? ",..." : "...");
        win_rtti_write(p, ")");
        if (type->cv & WIN_RTTI_CONST) win_rtti_write(p, "const");
        if (type->cv & WIN_RTTI_VOLATILE)
            win_rtti_write(p, (type->cv & WIN_RTTI_CONST) ? " volatile" : "volatile");
        win_rtti_modifiers(p, type->modifiers);
        if (type->reference) {
            if (!(type->modifiers & WIN_RTTI_PTR64)) win_rtti_write(p, " ");
            win_rtti_write(p, type->reference == 2u ? "&&" : "&");
        }
        if (type->no_throw) win_rtti_write(p, " noexcept");
        win_rtti_post(p, type->child);
        break;
    default:
        break;
    }
}

static uint16_t win_rtti_parse_type(win_rtti_parser *p);
static win_rtti_span win_rtti_qualified(win_rtti_parser *p);
static uint16_t win_rtti_function(win_rtti_parser *p, int member);
static uint8_t win_rtti_read_cv(win_rtti_parser *p, int *member);
static uint8_t win_rtti_read_modifiers(win_rtti_parser *p);
static win_rtti_span win_rtti_symbol(win_rtti_parser *p, int address);

static win_rtti_span win_rtti_simple_name(win_rtti_parser *p)
{
    const char *begin = p->at;
    const size_t start = p->used;
    while (*p->at && *p->at != '@') ++p->at;
    if (p->at == begin || !*p->at) p->failed = 1;
    else {
        win_rtti_text(p, begin, (size_t)(p->at - begin));
        ++p->at;
    }
    win_rtti_span name = win_rtti_span_at(p, start);
    win_rtti_remember_name(p, name);
    return name;
}

static uint16_t win_rtti_template_value(win_rtti_parser *p)
{
    const uint16_t id = win_rtti_new_type(p, WIN_RTTI_LITERAL);
    if (win_rtti_take(p, 'M')) (void)win_rtti_parse_type(p);
    if (!p->failed && win_rtti_take(p, '0')) {
        const int negative = win_rtti_take(p, '?');
        const uint64_t value = win_rtti_number(p);
        const size_t start = p->used;
        if (negative) win_rtti_write(p, "-");
        win_rtti_print_number(p, value);
        p->types[id].name = win_rtti_span_at(p, start);
    } else if (!p->failed && win_rtti_take(p, '1')) {
        p->types[id].name = win_rtti_symbol(p, 1);
    } else {
        p->failed = 1;
    }
    return id;
}

static win_rtti_span win_rtti_template(win_rtti_parser *p)
{
    win_rtti_refs scope = p->refs;
    p->refs.count = 0u;
    const win_rtti_span base = win_rtti_simple_name(p);
    uint16_t args = 0u, tail = 0u;
    while (!p->failed && !win_rtti_take(p, '@')) {
        uint16_t type;
        if (*p->at == '$' && (p->at[1] == 'M' || p->at[1] == '0' || p->at[1] == '1')) {
            ++p->at;
            type = win_rtti_template_value(p);
        } else if (win_rtti_prefix(p, "$$V") || win_rtti_prefix(p, "$$Z") ||
                   win_rtti_prefix(p, "$S")) {
            continue; /* Empty parameter pack. */
        } else {
            type = win_rtti_parse_type(p);
        }
        if (!p->failed) win_rtti_push_item(p, &args, &tail, type);
    }
    p->refs = scope;

    const size_t start = p->used;
    win_rtti_write_span(p, base);
    win_rtti_write(p, "<");
    for (uint16_t it = args; it && !p->failed; it = p->items[it].next) {
        const uint16_t type = (uint16_t)p->items[it].value;
        win_rtti_pre(p, type);
        win_rtti_post(p, type);
        /* A cv-qualified class, enum or basic type argument ends in a space. */
        if (p->types[type].cv && p->types[type].kind <= WIN_RTTI_TAG) win_rtti_write(p, " ");
        if (p->items[it].next) win_rtti_write(p, ",");
    }
    if (p->text[p->used - 1u] == '>') win_rtti_write(p, " ");
    win_rtti_write(p, ">");
    const win_rtti_span name = win_rtti_span_at(p, start);
    win_rtti_remember_name(p, name);
    return name;
}

static win_rtti_span win_rtti_symbol(win_rtti_parser *p, int address)
{
    win_rtti_expect(p, '?');
    win_rtti_refs scope = p->refs;
    p->refs.count = 0u;
    const win_rtti_span name = win_rtti_qualified(p);
    const char function_class = *p->at;
    const char *access = NULL;
    const char *storage = NULL;
    int member = 0;
    uint16_t symbol_type = 0u;
    if (address && win_rtti_take(p, '3')) {
        /* A global data address encodes its type and trailing qualifiers. */
        symbol_type = win_rtti_parse_type(p);
        win_rtti_type *object = &p->types[symbol_type];
        if (!p->failed && object->kind == WIN_RTTI_POINTER)
            object->modifiers |= win_rtti_read_modifiers(p);
        if (!p->failed) object->cv |= win_rtti_read_cv(p, NULL);
    } else if (function_class == 'Y' || function_class == 'Z') {
        ++p->at;
    } else if (function_class >= 'A' && function_class <= 'X') {
        static const char *const access_labels[] = {"private: ", "protected: ", "public: "};
        const unsigned code = (unsigned)(*p->at++ - 'A');
        const unsigned kind = (code % 8u) / 2u;
        access = access_labels[code / 8u];
        member = kind != 1u;
        if (kind == 1u) storage = "static ";
        if (kind == 2u) storage = "virtual ";
        if (kind == 3u) p->failed = 1; /* Adjustor thunk. */
    } else {
        p->failed = 1;
    }
    if (!p->failed && !symbol_type) symbol_type = win_rtti_function(p, member);
    p->refs = scope;
    const size_t start = p->used;
    if (!p->failed) {
        const win_rtti_type *signature = &p->types[symbol_type];
        if (address) win_rtti_write(p, "&");
        if (access) win_rtti_write(p, access);
        if (storage) win_rtti_write(p, storage);
        win_rtti_pre(p, symbol_type);
        win_rtti_write(p, " ");
        win_rtti_write_span(p, name);
        win_rtti_post(p, symbol_type);
        if (member && signature->cv && !signature->modifiers && !signature->reference && !signature->no_throw)
            win_rtti_write(p, " ");
    }
    return win_rtti_span_at(p, start);
}

static win_rtti_span win_rtti_local(win_rtti_parser *p)
{
    const uint64_t index = win_rtti_number(p);
    win_rtti_expect(p, '?');
    const win_rtti_span symbol = win_rtti_symbol(p, 0);
    const size_t start = p->used;
    win_rtti_write(p, "`");
    win_rtti_write_span(p, symbol);
    win_rtti_write(p, "'::`");
    win_rtti_print_number(p, index);
    win_rtti_write(p, "'");
    return win_rtti_span_at(p, start);
}

static win_rtti_span win_rtti_qualified(win_rtti_parser *p)
{
    win_rtti_span pieces[WIN_RTTI_SCOPES];
    unsigned count = 0u;
    if (++p->depth >= WIN_RTTI_DEPTH) p->failed = 1;
    while (!p->failed && !win_rtti_take(p, '@')) {
        win_rtti_span name;
        if (count == WIN_RTTI_SCOPES) {
            p->failed = 1;
            break;
        }
        if (*p->at >= '0' && *p->at <= '9') {
            const unsigned index = (unsigned)(*p->at++ - '0');
            if (index >= p->refs.count) {
                p->failed = 1;
                break;
            }
            name = p->refs.names[index];
        } else if (win_rtti_prefix(p, "?$")) {
            name = win_rtti_template(p);
        } else if (win_rtti_prefix(p, "?A0x")) {
            while (*p->at && *p->at != '@') ++p->at;
            win_rtti_expect(p, '@');
            const size_t start = p->used;
            win_rtti_write(p, "`anonymous namespace'");
            name = win_rtti_span_at(p, start);
            win_rtti_remember_name(p, name);
        } else if (win_rtti_take(p, '?')) {
            name = win_rtti_local(p);
        } else {
            name = win_rtti_simple_name(p);
        }
        pieces[count++] = name;
    }
    if (!count) p->failed = 1;
    const size_t start = p->used;
    while (count && !p->failed) {
        win_rtti_write_span(p, pieces[--count]);
        if (count) win_rtti_write(p, "::");
    }
    --p->depth;
    return win_rtti_span_at(p, start);
}

static uint8_t win_rtti_read_cv(win_rtti_parser *p, int *member)
{
    if (*p->at >= 'A' && *p->at <= 'D') return (uint8_t)(*p->at++ - 'A');
    if (member && *p->at >= 'Q' && *p->at <= 'T') {
        *member = 1;
        return (uint8_t)(*p->at++ - 'Q');
    }
    p->failed = 1;
    return 0u;
}

static uint8_t win_rtti_read_modifiers(win_rtti_parser *p)
{
    uint8_t modifiers = 0u;
    if (win_rtti_take(p, 'E')) modifiers |= WIN_RTTI_PTR64;
    if (win_rtti_take(p, 'I')) modifiers |= WIN_RTTI_RESTRICT;
    if (win_rtti_take(p, 'F')) modifiers |= WIN_RTTI_UNALIGNED;
    return modifiers;
}

static const char *win_rtti_convention(char code)
{
    switch (code) {
    case 'A': case 'B': return "__cdecl";
    case 'C': case 'D': return "__pascal";
    case 'E': case 'F': return "__thiscall";
    case 'G': case 'H': return "__stdcall";
    case 'I': case 'J': return "__fastcall";
    case 'M': case 'N': return "__clrcall";
    case 'O': case 'P': return "__eabi";
    case 'Q': case 'R': return "__vectorcall";
    default: return NULL;
    }
}

static uint16_t win_rtti_function(win_rtti_parser *p, int member)
{
    const uint16_t id = win_rtti_new_type(p, WIN_RTTI_FUNCTION);
    win_rtti_type *type = &p->types[id];
    if (member) {
        type->modifiers = win_rtti_read_modifiers(p);
        if (win_rtti_take(p, 'G')) type->reference = 1u;
        else if (win_rtti_take(p, 'H')) type->reference = 2u;
        type->cv = win_rtti_read_cv(p, NULL);
    }
    type->label = win_rtti_convention(*p->at);
    if (!type->label) {
        p->failed = 1;
        return id;
    }
    ++p->at;
    if (!win_rtti_take(p, '@')) type->child = win_rtti_parse_type(p);
    if (!win_rtti_take(p, 'X')) {
        uint16_t refs[WIN_RTTI_REFS], tail = 0u;
        unsigned count = 0u;
        while (!p->failed && !win_rtti_take(p, '@')) {
            uint16_t param;
            if (win_rtti_take(p, 'Z')) {
                type->variadic = 1u;
                break;
            }
            if (*p->at >= '0' && *p->at <= '9') {
                const unsigned index = (unsigned)(*p->at++ - '0');
                if (index >= count) {
                    p->failed = 1;
                    break;
                }
                param = refs[index];
            } else {
                const char *start = p->at;
                param = win_rtti_parse_type(p);
                if (count < WIN_RTTI_REFS && p->at - start > 1)
                    refs[count++] = param;
            }
            if (!p->failed) win_rtti_push_item(p, &type->items, &tail, param);
        }
    }
    type->no_throw = (uint8_t)win_rtti_prefix(p, "_E");
    if (!type->no_throw) win_rtti_expect(p, 'Z');
    return id;
}

static uint16_t win_rtti_pointer(win_rtti_parser *p, uint8_t cv, uint8_t reference)
{
    const uint16_t id = win_rtti_new_type(p, WIN_RTTI_POINTER);
    win_rtti_type *type = &p->types[id];
    type->cv = cv;
    type->reference = reference;
    if (win_rtti_take(p, '6')) {
        type->child = win_rtti_function(p, 0);
    } else if (win_rtti_take(p, '8')) {
        type->name = win_rtti_qualified(p);
        if (!p->failed) type->child = win_rtti_function(p, 1);
    } else {
        int member = 0;
        type->modifiers = win_rtti_read_modifiers(p);
        const uint8_t child_cv = win_rtti_read_cv(p, &member);
        if (member) type->name = win_rtti_qualified(p);
        type->child = win_rtti_parse_type(p);
        p->types[type->child].cv |= child_cv;
    }
    return id;
}

static uint16_t win_rtti_array(win_rtti_parser *p)
{
    const uint16_t id = win_rtti_new_type(p, WIN_RTTI_ARRAY);
    win_rtti_type *type = &p->types[id];
    const uint64_t dimensions = win_rtti_number(p);
    uint16_t tail = 0u;
    if (!dimensions || dimensions > WIN_RTTI_SCOPES) p->failed = 1;
    for (uint64_t i = 0u; i < dimensions && !p->failed; ++i) {
        const uint64_t length = win_rtti_number(p);
        if (!p->failed) win_rtti_push_item(p, &type->items, &tail, length);
    }
    type->child = win_rtti_parse_type(p);
    return id;
}

static const char *win_rtti_primitive(char code, int extended)
{
    if (extended) {
        switch (code) {
        case 'D': return "__int8";
        case 'E': return "unsigned __int8";
        case 'F': return "__int16";
        case 'G': return "unsigned __int16";
        case 'H': return "__int32";
        case 'I': return "unsigned __int32";
        case 'J': return "__int64";
        case 'K': return "unsigned __int64";
        case 'L': return "__int128";
        case 'M': return "unsigned __int128";
        case 'N': return "bool";
        case 'Q': return "char8_t";
        case 'S': return "char16_t";
        case 'U': return "char32_t";
        case 'W': return "wchar_t";
        default: return NULL;
        }
    }
    switch (code) {
    case 'C': return "signed char";
    case 'D': return "char";
    case 'E': return "unsigned char";
    case 'F': return "short";
    case 'G': return "unsigned short";
    case 'H': return "int";
    case 'I': return "unsigned int";
    case 'J': return "long";
    case 'K': return "unsigned long";
    case 'M': return "float";
    case 'N': return "double";
    case 'O': return "long double";
    case 'X': return "void";
    default: return NULL;
    }
}

static uint16_t win_rtti_read_type(win_rtti_parser *p)
{
    if (win_rtti_prefix(p, "$$B")) return win_rtti_parse_type(p);
    if (win_rtti_prefix(p, "$$A6")) return win_rtti_function(p, 0);
    if (win_rtti_prefix(p, "$$Q")) return win_rtti_pointer(p, 0u, 2u);
    if (win_rtti_take(p, '?') || win_rtti_prefix(p, "$$C")) {
        const uint8_t cv = win_rtti_read_cv(p, NULL);
        const uint16_t id = win_rtti_parse_type(p);
        p->types[id].cv |= cv;
        return id;
    }
    if (win_rtti_take(p, 'Y')) return win_rtti_array(p);
    if (*p->at >= 'P' && *p->at <= 'S') {
        const uint8_t cv = (uint8_t)(*p->at++ - 'P');
        return win_rtti_pointer(p, cv, 0u);
    }
    if (win_rtti_take(p, 'A')) return win_rtti_pointer(p, 0u, 1u);
    if (win_rtti_take(p, 'B')) return win_rtti_pointer(p, WIN_RTTI_VOLATILE, 1u);
    if (*p->at >= 'T' && *p->at <= 'W') {
        static const char *const labels[] = {"union ", "struct ", "class ", "enum "};
        const char tag = *p->at++;
        const uint16_t id = win_rtti_new_type(p, WIN_RTTI_TAG);
        p->types[id].label = labels[tag - 'T'];
        if (tag == 'W') {
            if (*p->at >= '0' && *p->at <= '7') ++p->at;
            else p->failed = 1;
        }
        p->types[id].name = win_rtti_qualified(p);
        return id;
    }
    const char *label;
    if (win_rtti_prefix(p, "$$T")) {
        label = "std::nullptr_t";
    } else {
        const int extended = win_rtti_take(p, '_');
        label = win_rtti_primitive(*p->at, extended);
        if (label) ++p->at;
    }
    if (!label) {
        p->failed = 1;
        return 0u;
    }
    const uint16_t id = win_rtti_new_type(p, WIN_RTTI_ATOM);
    p->types[id].label = label;
    return id;
}

static uint16_t win_rtti_parse_type(win_rtti_parser *p)
{
    uint16_t id = 0u;
    if (++p->depth >= WIN_RTTI_DEPTH) p->failed = 1;
    if (!p->failed) id = win_rtti_read_type(p);
    --p->depth;
    return id;
}

static const char *win_rtti_demangle(win_rtti_parser *p, const char *decorated)
{
    p->at = decorated + (*decorated == '.');
    const uint16_t type = win_rtti_parse_type(p);
    if (*p->at || p->failed) return decorated + (*decorated == '.');
    const size_t start = p->used;
    win_rtti_pre(p, type);
    win_rtti_post(p, type);
    if (p->failed) return decorated + (*decorated == '.');
    p->text[p->used] = '\0';
    return p->text + start;
}

static xxemul_status win_rtti_name(xxemul_windows *process, uint64_t data, uint64_t root,
                                  int legacy, uint64_t *result)
{
    const uint8_t width = win_word_size(process->emulator);
    /* A legacy type_info has its virtual table before the cache and its
     * decorated bytes. The modern helper receives just that data subobject. */
    const uint64_t cache = data + (legacy ? width : 0u);
    char decorated[WIN_RTTI_INPUT];
    size_t i;
    if (!win_load(process, cache, width, result)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (*result) return XXEMUL_STATUS_OK;
    for (i = 0u; i < sizeof(decorated); ++i) {
        uint64_t byte;
        if (!win_load(process, cache + width + i, 1u, &byte)) return XXEMUL_STATUS_ADDRESS_FAULT;
        decorated[i] = (char)(unsigned char)byte;
        if (!byte) break;
    }
    if (i == sizeof(decorated)) return XXEMUL_STATUS_OK;

    win_rtti_parser *parser = calloc(1u, sizeof(*parser));
    if (!parser) return XXEMUL_STATUS_OK;
    const char *name = win_rtti_demangle(parser, decorated);
    const size_t size = strlen(name) + 1u;
    const unsigned node_size = root || !legacy ? (width == 8u ? 16u : 4u) : 0u;
    const uint64_t allocation = win_heap_alloc(process, size + node_size);
    const uint64_t address = allocation + node_size;
    const int written = allocation && win_write(process, address, name, size);
    free(parser);
    if (!allocation) return XXEMUL_STATUS_OK;

    xxemul_status status = XXEMUL_STATUS_ADDRESS_FAULT;
    if (written && win_store(process, cache, width, address)) {
        uint64_t previous;
        status = node_size ? win_slist_push(process, root, allocation, allocation, 1u, &previous) :
                            XXEMUL_STATUS_OK;
        if (status == XXEMUL_STATUS_OK) {
            *result = address;
            return status;
        }
        /* There are no guest callbacks between publication and linking. */
        (void)win_store(process, cache, width, 0u);
    }
    win_allocation_release(process, win_find_allocation(process, allocation));
    return status;
}

static xxemul_status win_rtti_destroy_list(xxemul_windows *process, uint64_t root)
{
    const uint8_t width = win_word_size(process->emulator);
    uint64_t node;
    const xxemul_status status = win_slist_take(process, root, 1, &node);
    if (status != XXEMUL_STATUS_OK) return status;
    while (node) {
        win_allocation *allocation = win_find_allocation(process, node);
        if (!allocation || !win_load(process, node, width, &node)) return XXEMUL_STATUS_ADDRESS_FAULT;
        win_allocation_release(process, allocation);
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_rtti_compare(xxemul_windows *process, uint64_t left, uint64_t right,
                                     uint64_t *result)
{
    /* Compare the decorated bytes after the leading marker, never the cache. */
    const uint64_t offset = win_word_size(process->emulator) + 1u;
    if (left == right) return XXEMUL_STATUS_OK;
    for (size_t i = 0u; i < WIN_RTTI_INPUT; ++i) {
        uint64_t a, b;
        if (!win_load(process, left + offset + i, 1u, &a) ||
            !win_load(process, right + offset + i, 1u, &b)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (a != b) {
            *result = a < b ? UINT32_MAX : 1u;
            return XXEMUL_STATUS_OK;
        }
        if (!a) return XXEMUL_STATUS_OK;
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

static xxemul_status win_rtti_hash(xxemul_windows *process, uint64_t data, uint64_t *result)
{
    /* VCRuntime uses FNV-1a at the guest's size_t width and folds x64 once. */
    const uint8_t width = win_word_size(process->emulator);
    const uint64_t prime = width == 8u ? UINT64_C(1099511628211) : UINT32_C(16777619);
    const uint64_t mask = width == 8u ? UINT64_MAX : UINT32_MAX;
    uint64_t hash = width == 8u ? UINT64_C(14695981039346656037) : UINT32_C(2166136261);
    for (size_t i = 0u; i < WIN_RTTI_INPUT; ++i) {
        uint64_t ch;
        if (!win_load(process, data + width + 1u + i, 1u, &ch)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (!ch) {
            *result = width == 8u ? hash ^ (hash >> 32) : hash;
            return XXEMUL_STATUS_OK;
        }
        hash = ((hash ^ ch) * prime) & mask;
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}
