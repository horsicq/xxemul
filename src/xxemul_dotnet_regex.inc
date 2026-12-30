/* SPDX-License-Identifier: MIT */

enum { RX_GROUP_LIMIT = 12, RX_OPCODE_LIMIT = 192, RX_SET_LIMIT = 16, RX_BRANCH_LIMIT = 1024 };
enum { RX_IGNORE_CASE = 1, RX_MULTILINE = 2, RX_SINGLELINE = 16 };
enum { RX_PROGRAM, RX_MATCH, RX_MATCHES, RX_GROUPS, RX_GROUP };
typedef enum rx_opcode {
    RX_STOP, RX_LITERAL, RX_ANY, RX_SET, RX_BEGIN, RX_END, RX_PAIR, RX_ALTERNATE,
    RX_GROUP_NODE, RX_STAR, RX_PLUS, RX_OPTIONAL, RX_SAVE, RX_BRANCH
} rx_opcode;
typedef struct rx_instruction {
    rx_opcode opcode;
    unsigned first, second, argument;
} rx_instruction;
typedef struct rx_code {
    rx_instruction instructions[RX_OPCODE_LIMIT];
    uint8_t sets[RX_SET_LIMIT][16];
    char names[RX_GROUP_LIMIT][32];
    unsigned count, set_count, groups, start, options;
    int ascii;
} rx_code;
typedef struct rx_parser {
    rx_code *code;
    const uint16_t *text;
    size_t at, length;
    rx_instruction nodes[RX_OPCODE_LIMIT];
    unsigned used, groups, group_map[RX_GROUP_LIMIT];
    char names[RX_GROUP_LIMIT][32];
    int failed;
} rx_parser;
typedef struct rx_match {
    size_t slots[RX_GROUP_LIMIT * 2];
} rx_match;
typedef struct rx_branch {
    rx_match match;
    size_t at;
    unsigned pc;
} rx_branch;

static unsigned rx_node(rx_parser *p, rx_opcode op, unsigned first, unsigned second, unsigned arg)
{
    unsigned index;
    if (p->used == RX_OPCODE_LIMIT) {
        p->failed = 1;
        return 0;
    }
    index = p->used++;
    p->nodes[index] = (rx_instruction){op, first, second, arg};
    return index;
}

static void rx_set_bit(uint8_t set[16], unsigned ch, unsigned options)
{
    set[ch / 8] |= (uint8_t)(1u << (ch % 8));
    if (options & RX_IGNORE_CASE) {
        if (ch >= 'A' && ch <= 'Z') ch += 'a' - 'A';
        else if (ch >= 'a' && ch <= 'z') ch -= 'a' - 'A';
        set[ch / 8] |= (uint8_t)(1u << (ch % 8));
    }
}

/* Character class shortcuts share the same ASCII table as explicit ranges. */
static int rx_escape(rx_parser *p, unsigned *character, uint8_t set[16])
{
    unsigned ch, test, i;
    if (p->at == p->length) return 0;
    ch = p->text[p->at++];
    if (ch == 'n') *character = '\n';
    else if (ch == 'r') *character = '\r';
    else if (ch == 't') *character = '\t';
    else if (ch && ch < 128 && strchr("\\.^$|?*+()[]{}-", (int)ch)) *character = ch;
    else if (ch && ch < 128 && strchr("dDsSwW", (int)ch)) {
        p->code->ascii = 1;
        for (i = 0; i < 128; ++i) {
            unsigned family = ch | 32;
            if (family == 's') test = (unsigned)everyday_space((uint16_t)i);
            else {
                test = i >= '0' && i <= '9';
                if (family == 'w') test |= i == '_' || (i >= 'A' && i <= 'Z') || (i >= 'a' && i <= 'z');
            }
            if (test != (unsigned)(ch < 'a')) rx_set_bit(set, i, 0);
        }
        return 2;
    } else return 0;
    return 1;
}

static unsigned rx_character_set(rx_parser *p)
{
    uint8_t set[16] = {0};
    unsigned negate = p->at < p->length && p->text[p->at] == '^';
    unsigned first = 1, index;
    p->at += negate;
    p->code->ascii = 1;
    while (p->at < p->length) {
        unsigned ch = p->text[p->at++], last;
        int escaped = 1;
        if (ch == ']' && !first) {
            size_t i;
            if (p->code->set_count == RX_SET_LIMIT) break;
            if (negate) for (i = 0; i < sizeof(set); ++i) set[i] = (uint8_t)~set[i];
            index = p->code->set_count++;
            memcpy(p->code->sets[index], set, sizeof(set));
            return rx_node(p, RX_SET, 0, 0, index);
        }
        first = 0;
        if (ch == '\\') escaped = rx_escape(p, &ch, set);
        if (!escaped || ch >= 128) break;
        if (escaped == 2) continue;
        last = ch;
        if (p->length - p->at >= 2 && p->text[p->at] == '-' && p->text[p->at + 1] != ']') {
            ++p->at;
            last = p->text[p->at++];
            if (last == '\\' && rx_escape(p, &last, set) != 1) break;
        }
        if (last < ch || last >= 128) break;
        for (; ch <= last; ++ch) rx_set_bit(set, ch, p->code->options);
    }
    p->failed = 1;
    return 0;
}

static unsigned rx_expression(rx_parser *p, unsigned depth);

static unsigned rx_atom(rx_parser *p, unsigned depth)
{
    unsigned ch = p->text[p->at++], node = 0;
    if (ch == '(') {
        unsigned group = 0;
        char name[32] = {0};
        int capture = 1;
        if (p->at < p->length && p->text[p->at] == '?') {
            unsigned marker = ++p->at < p->length ? p->text[p->at++] : 0;
            if (marker == ':') capture = 0;
            else if (marker == '<') {
                size_t used = 0;
                while (p->at < p->length && p->text[p->at] != '>') {
                    unsigned letter = p->text[p->at++];
                    if (used == sizeof(name) - 1 || !((letter >= 'A' && letter <= 'Z') || (letter >= 'a' && letter <= 'z') ||
                        letter == '_' || (used && letter >= '0' && letter <= '9'))) goto invalid;
                    name[used++] = (char)letter;
                }
                if (!used || p->at == p->length) goto invalid;
                ++p->at;
            } else goto invalid;
        }
        if (capture) {
            if (p->groups == RX_GROUP_LIMIT) goto invalid;
            group = p->groups++;
            memcpy(p->names[group], name, sizeof(name));
        }
        if (depth == 32) goto invalid;
        node = rx_expression(p, depth + 1);
        if (p->at == p->length || p->text[p->at++] != ')') goto invalid;
        if (group) node = rx_node(p, RX_GROUP_NODE, node, 0, group);
    } else if (ch == '[') node = rx_character_set(p);
    else if (ch == '.') node = rx_node(p, RX_ANY, 0, 0, 0);
    else if (ch == '^') node = rx_node(p, RX_BEGIN, 0, 0, 0);
    else if (ch == '$') node = rx_node(p, RX_END, 0, 0, 0);
    else if (ch == '\\') {
        uint8_t set[16] = {0};
        int escape = rx_escape(p, &ch, set);
        if (!escape) goto invalid;
        if (escape == 1) node = rx_node(p, RX_LITERAL, 0, 0, ch);
        else {
            unsigned index = p->code->set_count;
            if (index == RX_SET_LIMIT) goto invalid;
            ++p->code->set_count;
            memcpy(p->code->sets[index], set, sizeof(set));
            node = rx_node(p, RX_SET, 0, 0, index);
        }
    } else if (ch && ch < 128 && strchr("*+?{}", (int)ch)) goto invalid;
    else node = rx_node(p, RX_LITERAL, 0, 0, ch);
    if (p->at < p->length) {
        unsigned mark = p->text[p->at];
        if (mark == '*' || mark == '+' || mark == '?') {
            int lazy = ++p->at < p->length && p->text[p->at] == '?';
            p->at += (unsigned)lazy;
            node = rx_node(p, mark == '*' ? RX_STAR : mark == '+' ? RX_PLUS : RX_OPTIONAL, node, 0, (unsigned)lazy);
        }
    }
    return node;
invalid:
    p->failed = 1;
    return 0;
}

static unsigned rx_expression(rx_parser *p, unsigned depth)
{
    unsigned branch = 0, sequence = 0;
    int alternative = 0;
    while (p->at < p->length && p->text[p->at] != ')' && !p->failed) {
        unsigned atom;
        if (p->text[p->at] == '|') {
            ++p->at;
            branch = alternative ? rx_node(p, RX_ALTERNATE, branch, sequence, 0) : sequence;
            sequence = 0;
            alternative = 1;
            continue;
        }
        atom = rx_atom(p, depth);
        sequence = sequence ? rx_node(p, RX_PAIR, sequence, atom, 0) : atom;
    }
    return alternative ? rx_node(p, RX_ALTERNATE, branch, sequence, 0) : sequence;
}

static unsigned rx_instruction_add(rx_parser *p, rx_opcode op, unsigned first, unsigned second, unsigned argument)
{
    unsigned at = p->code->count;
    if (at == RX_OPCODE_LIMIT) {
        p->failed = 1;
        return 0;
    }
    p->code->instructions[at] = (rx_instruction){op, first, second, argument};
    ++p->code->count;
    return at;
}

static int rx_nullable(const rx_parser *p, unsigned node)
{
    const rx_instruction *item = p->nodes + node;
    if (!node || item->opcode == RX_BEGIN || item->opcode == RX_END ||
        item->opcode == RX_STAR || item->opcode == RX_OPTIONAL) return 1;
    if (item->opcode == RX_GROUP_NODE || item->opcode == RX_PLUS) return rx_nullable(p, item->first);
    if (item->opcode == RX_ALTERNATE) return rx_nullable(p, item->first) || rx_nullable(p, item->second);
    if (item->opcode == RX_PAIR) return rx_nullable(p, item->first) && rx_nullable(p, item->second);
    return 0;
}

static unsigned rx_compile_node(rx_parser *p, unsigned index, unsigned next)
{
    const rx_instruction *node = p->nodes + index;
    unsigned first, second, branch;
    if (!index || p->failed) return next;
    switch (node->opcode) {
        case RX_PAIR:
            return rx_compile_node(p, node->first, rx_compile_node(p, node->second, next));
        case RX_ALTERNATE:
            first = rx_compile_node(p, node->first, next);
            second = rx_compile_node(p, node->second, next);
            return rx_instruction_add(p, RX_BRANCH, first, second, 0);
        case RX_GROUP_NODE:
            branch = p->group_map[node->argument] * 2;
            first = rx_instruction_add(p, RX_SAVE, next, 0, branch + 1);
            second = rx_compile_node(p, node->first, first);
            return rx_instruction_add(p, RX_SAVE, second, 0, branch);
        case RX_STAR: case RX_PLUS:
            if (rx_nullable(p, node->first)) {
                p->failed = 1;
                return next;
            }
            branch = rx_instruction_add(p, RX_BRANCH, 0, 0, 0);
            first = rx_compile_node(p, node->first, branch);
            p->code->instructions[branch].first = node->argument ? next : first;
            p->code->instructions[branch].second = node->argument ? first : next;
            return node->opcode == RX_PLUS ? first : branch;
        case RX_OPTIONAL:
            first = rx_compile_node(p, node->first, next);
            return rx_instruction_add(p, RX_BRANCH, node->argument ? next : first, node->argument ? first : next, 0);
        default: return rx_instruction_add(p, node->opcode, next, 0, node->argument);
    }
}

static int rx_compile(rx_code *code, const everyday_text *pattern, unsigned options)
{
    rx_parser p = {.code = code, .text = pattern->units, .length = pattern->length, .used = 1, .groups = 1};
    unsigned tree, i, group;
    if (options & ~(unsigned)(RX_MULTILINE | RX_IGNORE_CASE | RX_SINGLELINE | 512)) return 0;
    memset(code, 0, sizeof(*code));
    code->options = options;
    code->ascii = (options & RX_IGNORE_CASE) != 0;
    tree = rx_expression(&p, 0);
    if (p.failed || p.at != p.length) return 0;
    for (group = 1, i = 1; i < p.groups; ++i)
        if (!p.names[i][0]) p.group_map[i] = group++;
    for (i = 1; i < p.groups; ++i) {
        if (p.names[i][0]) {
            unsigned j;
            for (j = 1; j < i; ++j) if (!strcmp(p.names[i], p.names[j])) return 0;
            memcpy(code->names[group], p.names[i], sizeof(code->names[group]));
            p.group_map[i] = group++;
        }
    }
    code->groups = group;
    (void)rx_instruction_add(&p, RX_STOP, 0, 0, 0);
    code->start = rx_compile_node(&p, tree, 0);
    return !p.failed;
}

static int rx_find(const rx_code *code, const everyday_text *text, size_t start, rx_branch *branches, size_t *budget, rx_match *out)
{
    size_t first, slot;
    for (first = start; first <= text->length; ++first) {
        rx_branch state = {.pc = code->start, .at = first};
        size_t used = 0;
        for (slot = 0; slot < sizeof(state.match.slots) / sizeof(*state.match.slots); ++slot) state.match.slots[slot] = SIZE_MAX;
        state.match.slots[0] = first;
        for (;;) {
            const rx_instruction *op = code->instructions + state.pc;
            unsigned ch = state.at < text->length ? text->units[state.at] : 0;
            int match = 1, advance = 0;
            if (!*budget) return -1;
            --*budget;
            switch (op->opcode) {
                case RX_STOP:
                    state.match.slots[1] = state.at;
                    *out = state.match;
                    return 1;
                case RX_SAVE: state.match.slots[op->argument] = state.at; break;
                case RX_BRANCH:
                    if (used == RX_BRANCH_LIMIT) return -1;
                    branches[used] = state;
                    branches[used++].pc = op->second;
                    break;
                case RX_BEGIN:
                    match = !state.at || ((code->options & RX_MULTILINE) && text->units[state.at - 1] == '\n');
                    break;
                case RX_END:
                    match = state.at == text->length || (ch == '\n' && ((code->options & RX_MULTILINE) || state.at + 1 == text->length));
                    break;
                case RX_ANY: match = ch != '\n' || (code->options & RX_SINGLELINE); advance = 1; break;
                case RX_SET:
                    match = ch < 128 && (code->sets[op->argument][ch / 8] & (1u << (ch % 8)));
                    advance = 1;
                    break;
                case RX_LITERAL:
                    match = ch == op->argument || ((code->options & RX_IGNORE_CASE) &&
                        everyday_upper((uint16_t)ch) == everyday_upper((uint16_t)op->argument));
                    advance = 1;
                    break;
                default: return -1;
            }
            if (match && (!advance || state.at < text->length)) {
                state.at += (unsigned)advance;
                state.pc = op->first;
            } else if (used) state = branches[--used];
            else break;
        }
    }
    return 0;
}

static xxemul_status rx_new_program(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, uint32_t reference,
                                    xxemul_dotnet_value pattern, unsigned options, bcl_object **out)
{
    everyday_text text;
    bcl_object *record;
    xxemul_status status;
    if (!pattern.bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "pattern");
    status = everyday_read_text(h, vm, pattern, &text);
    if (status != XXEMUL_STATUS_OK) return status;
    if (reference) {
        record = attach(h, vm, reference, BCL_REGEX);
        if (!record) status = XXEMUL_STATUS_LIMIT_REACHED;
    } else status = new_host_object(h, vm, "System.Text.RegularExpressions.Regex", BCL_REGEX, &record);
    if (status == XXEMUL_STATUS_OK) {
        record->bytes = host_alloc(h, sizeof(rx_code));
        if (!record->bytes) status = XXEMUL_STATUS_LIMIT_REACHED;
        else {
            record->capacity = sizeof(rx_code);
            record->channel = RX_PROGRAM;
            if (!rx_compile((rx_code *)record->bytes, &text, options))
                status = host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unsupported pattern or options in System.Text.RegularExpressions.Regex");
            else *out = record;
        }
    }
    host_free(h, text.units, text.bytes);
    return status;
}

static unsigned rx_named_slot(const rx_code *code, const uint16_t *name, size_t length)
{
    unsigned group;
    for (group = 1; group < code->groups; ++group) {
        size_t i;
        if (strlen(code->names[group]) != length) continue;
        for (i = 0; i < length && (unsigned char)code->names[group][i] == name[i]; ++i) {}
        if (i == length && i) return group;
    }
    return RX_GROUP_LIMIT;
}

static xxemul_status rx_new_match(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const bcl_object *program,
                                 uint32_t input, const rx_match *match, xxemul_dotnet_value *out)
{
    bcl_object *record;
    xxemul_status status = new_host_object(h, vm, "System.Text.RegularExpressions.Match", BCL_REGEX, &record);
    if (status != XXEMUL_STATUS_OK) return status;
    record->channel = RX_MATCH;
    record->source = input;
    record->target = object_value(program->reference);
    if (match) {
        record->bytes = host_alloc(h, sizeof(*match));
        if (!record->bytes) return XXEMUL_STATUS_LIMIT_REACHED;
        record->capacity = sizeof(*match);
        memcpy(record->bytes, match, sizeof(*match));
    }
    *out = object_value(record->reference);
    return XXEMUL_STATUS_OK;
}

static xxemul_status rx_append(xxemul_dotnet_bcl_host *h, bcl_object *buffer, const uint16_t *units, size_t count)
{
    xxemul_status status;
    if (count > (SIZE_MAX - buffer->length) / sizeof(*units)) return XXEMUL_STATUS_LIMIT_REACHED;
    status = buffer_reserve(h, buffer, buffer->length + count * sizeof(*units));
    if (status != XXEMUL_STATUS_OK) return status;
    if (count) memcpy(buffer->bytes + buffer->length, units, count * sizeof(*units));
    buffer->length += count * sizeof(*units);
    return XXEMUL_STATUS_OK;
}

static xxemul_status rx_replace_match(xxemul_dotnet_bcl_host *h, const rx_code *code,
                                     const everyday_text *input, const everyday_text *replacement,
                                     const rx_match *match, bcl_object *buffer)
{
    size_t i = 0, begin = 0;
    xxemul_status status;
    while (i + 1 < replacement->length) {
        size_t next, first = SIZE_MAX, end = 0;
        unsigned group = RX_GROUP_LIMIT;
        uint16_t ch;
        if (replacement->units[i] != '$') {
            ++i;
            continue;
        }
        ch = replacement->units[i + 1];
        next = i + 2;
        if (ch == '{') {
            while (next < replacement->length && replacement->units[next] != '}') ++next;
            if (next == replacement->length) { ++i; continue; }
            group = rx_named_slot(code, replacement->units + i + 2, next - i - 2);
            ++next;
            if (group == RX_GROUP_LIMIT) { ++i; continue; }
        } else if (ch >= '0' && ch <= '9') {
            group = ch - '0';
            while (next < replacement->length && replacement->units[next] >= '0' && replacement->units[next] <= '9') {
                if (group < RX_GROUP_LIMIT) group = group * 10 + replacement->units[next] - '0';
                ++next;
            }
            if (group >= code->groups) { ++i; continue; }
        } else if (ch == '&') group = 0;
        else if (ch == '\'') { first = match->slots[1]; end = input->length; }
        else if (ch == 0x60) { first = 0; end = match->slots[0]; }
        else if (ch == '_') { first = 0; end = input->length; }
        else if (ch != '$') { ++i; continue; }
        status = rx_append(h, buffer, replacement->units + begin, i - begin);
        if (status != XXEMUL_STATUS_OK) return status;
        if (ch == '$') status = rx_append(h, buffer, replacement->units + i, 1);
        else {
            if (group < code->groups) {
                first = match->slots[group * 2];
                end = match->slots[group * 2 + 1];
            }
            if (first != SIZE_MAX && end != SIZE_MAX) status = rx_append(h, buffer, input->units + first, end - first);
        }
        if (status != XXEMUL_STATUS_OK) return status;
        begin = i = next;
    }
    return rx_append(h, buffer, replacement->units + begin, replacement->length - begin);
}

static xxemul_status rx_split_result(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const rx_code *code,
                                     const everyday_text *text, const rx_match *matches, size_t length, xxemul_dotnet_value *out)
{
    size_t i, count = length + 1, start = 0, index = 0;
    unsigned group;
    uint32_t array;
    xxemul_dotnet_root root;
    xxemul_status status;
    for (i = 0; i < length; ++i)
        for (group = 1; group < code->groups; ++group)
            if (matches[i].slots[group * 2] != SIZE_MAX) ++count;
    status = xxemul_dotnet_vm_new_array(vm, "System.String", count, &array);
    if (status != XXEMUL_STATUS_OK) return status;
    xxemul_dotnet_vm_push_root(vm, &root, object_value(array));
    for (i = 0; status == XXEMUL_STATUS_OK && i <= length; ++i) {
        size_t end = i == length ? text->length : matches[i].slots[0];
        xxemul_dotnet_value part;
        status = units_to_text(h, vm, text->units + start, end - start, &part);
        if (status == XXEMUL_STATUS_OK) status = xxemul_dotnet_vm_array_set(vm, array, index++, part);
        if (i == length || status != XXEMUL_STATUS_OK) break;
        start = matches[i].slots[1];
        for (group = 1; status == XXEMUL_STATUS_OK && group < code->groups; ++group) {
            size_t first = matches[i].slots[group * 2];
            if (first == SIZE_MAX) continue;
            status = units_to_text(h, vm, text->units + first, matches[i].slots[group * 2 + 1] - first, &part);
            if (status == XXEMUL_STATUS_OK) status = xxemul_dotnet_vm_array_set(vm, array, index++, part);
        }
    }
    if (status == XXEMUL_STATUS_OK) *out = object_value(array);
    xxemul_dotnet_vm_pop_root(vm, &root);
    return status;
}

static xxemul_status rx_execute(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_object *program,
                                xxemul_dotnet_value input, xxemul_dotnet_value replacement, const char *name,
                                size_t start, xxemul_dotnet_value *out)
{
    everyday_text text, substitution = {0};
    const rx_code *code = (const rx_code *)program->bytes;
    int replace = !strcmp(name, "Replace"), split = !strcmp(name, "Split"), all = !strcmp(name, "Matches");
    bcl_object storage = {0}, *record = &storage;
    xxemul_dotnet_root root;
    rx_branch *branches = NULL;
    rx_match match;
    size_t i, budget = 1000000, last = 0;
    xxemul_status status;
    int found;
    if (!input.bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "input");
    status = everyday_read_text(h, vm, input, &text);
    if (status != XXEMUL_STATUS_OK) return status;
    xxemul_dotnet_vm_push_root(vm, &root, object_value(program->reference));
    if (code->ascii)
        for (i = 0; i < text.length; ++i) if (text.units[i] >= 128) {
            status = host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "non-ASCII character classes or IgnoreCase in System.Text.RegularExpressions.Regex");
            goto done;
        }
    branches = host_alloc(h, RX_BRANCH_LIMIT * sizeof(*branches));
    if (!branches) { status = XXEMUL_STATUS_LIMIT_REACHED; goto done; }
    if (all) {
        status = new_host_object(h, vm, "System.Text.RegularExpressions.MatchCollection", BCL_REGEX, &record);
        if (status != XXEMUL_STATUS_OK) goto done;
        record->channel = RX_MATCHES;
        record->source = (uint32_t)input.bits;
        record->target = object_value(program->reference);
    }
    if (replace) {
        if (!replacement.bits) {
            status = xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "replacement");
            goto done;
        }
        status = everyday_read_text(h, vm, replacement, &substitution);
        if (status != XXEMUL_STATUS_OK) goto done;
    }
    while ((found = rx_find(code, &text, start, branches, &budget, &match)) > 0) {
        if (replace) {
            status = rx_append(h, record, text.units + last, match.slots[0] - last);
            if (status == XXEMUL_STATUS_OK) status = rx_replace_match(h, code, &text, &substitution, &match, record);
            last = match.slots[1];
        } else if (all || split) {
            status = buffer_reserve(h, record, record->length + sizeof(match));
            if (status == XXEMUL_STATUS_OK) {
                memcpy(record->bytes + record->length, &match, sizeof(match));
                record->length += sizeof(match);
            }
        } else break;
        if (status != XXEMUL_STATUS_OK) goto done;
        start = match.slots[1] + (match.slots[0] == match.slots[1]);
    }
    if (found < 0) status = host_fail(h, XXEMUL_STATUS_LIMIT_REACHED, "matching budget exceeded in System.Text.RegularExpressions.Regex");
    else if (all) *out = object_value(record->reference);
    else if (split) status = rx_split_result(h, vm, code, &text, (const rx_match *)record->bytes, record->length / sizeof(rx_match), out);
    else if (replace) {
        status = rx_append(h, record, text.units + last, text.length - last);
        if (status == XXEMUL_STATUS_OK) status = units_to_text(h, vm, (uint16_t *)record->bytes, record->length / sizeof(uint16_t), out);
    } else if (!strcmp(name, "IsMatch")) *out = value(XXEMUL_DOTNET_VALUE_I4, found != 0);
    else status = rx_new_match(h, vm, program, (uint32_t)input.bits, found ? &match : NULL, out);
done:
    xxemul_dotnet_vm_pop_root(vm, &root);
    host_free(h, text.units, text.bytes);
    host_free(h, substitution.units, substitution.bytes);
    host_free(h, storage.bytes, storage.capacity);
    host_free(h, branches, RX_BRANCH_LIMIT * sizeof(*branches));
    return status;
}

static xxemul_status bcl_regex_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                    const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out)
{
    const char *name = m->name;
    bcl_object *record, *program;
    xxemul_status status;
    int replace = !strcmp(name, "Replace");
    if (!count) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!strcmp(m->type_name, "System.Text.RegularExpressions.Regex")) {
        if (!strcmp(name, ".ctor") && m->has_this && (count == 2 || count == 3))
            return rx_new_program(h, vm, (uint32_t)a[0].bits, a[1], count == 3 ? (unsigned)a[2].bits : 0, &program);
        if (strcmp(name, "Match") && strcmp(name, "Matches") && strcmp(name, "IsMatch") && strcmp(name, "Split") && !replace)
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (m->has_this) {
            program = lookup(h, vm, (uint32_t)a[0].bits);
            if (!program || program->kind != BCL_REGEX || program->channel != RX_PROGRAM || count != (replace ? 3u : 2u))
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        } else {
            unsigned required = replace ? 3u : 2u;
            if ((count != required && count != required + 1) || a[1].kind != XXEMUL_DOTNET_VALUE_OBJECT)
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            status = rx_new_program(h, vm, 0, a[1], count > required ? (unsigned)a[required].bits : 0, &program);
            if (status != XXEMUL_STATUS_OK) return status;
        }
        return rx_execute(h, vm, program, a[m->has_this], replace ? a[2] : object_value(0), name, 0, out);
    }
    if (!m->has_this) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    record = lookup(h, vm, (uint32_t)a[0].bits);
    if (!record || record->kind != BCL_REGEX) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (record->channel == RX_MATCHES) {
        size_t length = record->length / sizeof(rx_match);
        if (count == 1 && !strcmp(name, "get_Count")) {
            *out = value(XXEMUL_DOTNET_VALUE_I4, length);
            return XXEMUL_STATUS_OK;
        }
        if (count == 2 && !strcmp(name, "get_Item")) {
            size_t index = (uint32_t)a[1].bits;
            if (index >= length) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
            program = lookup(h, vm, (uint32_t)record->target.bits);
            if (!program) return XXEMUL_STATUS_INVALID_IMAGE;
            return rx_new_match(h, vm, program, record->source, (const rx_match *)record->bytes + index, out);
        }
    } else if (record->channel == RX_MATCH || record->channel == RX_GROUP || record->channel == RX_GROUPS) {
        bcl_object *match = record->channel == RX_MATCH ? record : lookup(h, vm, record->source);
        const rx_match *result;
        const rx_code *code;
        size_t group = record->index, first, end;
        if (!match) return XXEMUL_STATUS_INVALID_IMAGE;
        program = lookup(h, vm, (uint32_t)match->target.bits);
        if (!program || !program->bytes) return XXEMUL_STATUS_INVALID_IMAGE;
        code = (const rx_code *)program->bytes;
        result = (const rx_match *)match->bytes;
        if (record->channel == RX_GROUPS && count == 1 && !strcmp(name, "get_Count")) {
            *out = value(XXEMUL_DOTNET_VALUE_I4, result ? code->groups : 1);
            return XXEMUL_STATUS_OK;
        }
        if ((record->channel == RX_MATCH && count == 1 && !strcmp(name, "get_Groups")) ||
            (record->channel == RX_GROUPS && count == 2 && !strcmp(name, "get_Item"))) {
            bcl_object *child;
            int catalog = count == 1;
            if (!catalog && a[1].kind == XXEMUL_DOTNET_VALUE_OBJECT) {
                everyday_text label;
                status = everyday_read_text(h, vm, a[1], &label);
                if (status != XXEMUL_STATUS_OK) return status;
                group = rx_named_slot(code, label.units, label.length);
                host_free(h, label.units, label.bytes);
            } else if (!catalog) group = (uint32_t)a[1].bits;
            status = new_host_object(h, vm, catalog ? "System.Text.RegularExpressions.GroupCollection" :
                "System.Text.RegularExpressions.Group", BCL_REGEX, &child);
            if (status != XXEMUL_STATUS_OK) return status;
            child->source = match->reference;
            child->channel = catalog ? RX_GROUPS : RX_GROUP;
            child->index = group;
            *out = object_value(child->reference);
            return XXEMUL_STATUS_OK;
        }
        if (count != 1 || record->channel == RX_GROUPS) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        first = result && group < code->groups ? result->slots[group * 2] : SIZE_MAX;
        end = result && group < code->groups ? result->slots[group * 2 + 1] : SIZE_MAX;
        if (!strcmp(name, "get_Success")) *out = value(XXEMUL_DOTNET_VALUE_I4, first != SIZE_MAX);
        else if (!strcmp(name, "get_Index")) *out = value(XXEMUL_DOTNET_VALUE_I4, first == SIZE_MAX ? 0 : first);
        else if (!strcmp(name, "get_Length")) *out = value(XXEMUL_DOTNET_VALUE_I4, first == SIZE_MAX ? 0 : end - first);
        else if (!strcmp(name, "get_Value") || !strcmp(name, "ToString")) {
            everyday_text text;
            if (first == SIZE_MAX) return text_result(vm, "", 0, out);
            status = everyday_read_text(h, vm, object_value(match->source), &text);
            if (status != XXEMUL_STATUS_OK) return status;
            status = units_to_text(h, vm, text.units + first, end - first, out);
            host_free(h, text.units, text.bytes);
            return status;
        } else if (!strcmp(name, "NextMatch") && record->channel == RX_MATCH) {
            if (first == SIZE_MAX) *out = a[0];
            else return rx_execute(h, vm, program, object_value(match->source), object_value(0), "Match", end + (end == first), out);
        } else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        return XXEMUL_STATUS_OK;
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}
