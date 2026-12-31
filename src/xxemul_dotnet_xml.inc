/* SPDX-License-Identifier: MIT */

#include "xxfclib/xml/xx_xml.h"
#include "xxemul_dotnet_xml_names.inc"

/* A document holds its root, and each element holds its first child in
 * source. The target field links siblings. Both are traced by the BCL heap.
 * Keep text nodes in document order so mixed content survives nesting. */
enum { XML_DOCUMENT, XML_ELEMENT, XML_TEXT };

static xxemul_status xml_invalid(xxemul_dotnet_vm *vm)
{
    return xxemul_dotnet_vm_raise_detail(vm, "System.Xml.XmlException", "Invalid XML document.", NULL);
}

/* Add one digit of a numeric reference. .NET Framework adds the character
 * code, and 10 for a hex letter, before it subtracts the offset. The checked
 * sum can therefore overflow before the value reaches INT32_MAX. */
static int xml_reference_digit(uint32_t *number, char digit, int hex)
{
    unsigned base = hex ? 16u : 10u, sum = (unsigned char)digit, offset;
    if (digit >= '0' && digit <= '9') offset = '0';
    else if (hex && digit >= 'a' && digit <= 'f') { offset = 'a'; sum += 10u; }
    else if (hex && digit >= 'A' && digit <= 'F') { offset = 'A'; sum += 10u; }
    else return 0;
    if (*number > (INT32_MAX - sum) / base) return 0;
    *number = base * *number + sum - offset;
    return 1;
}

/* The cursor has already checked the digits and terminator. LoadXml
 * treats a decimal reference as significant text even if it decodes to
 * whitespace. */
static int xml_references(const char *data, size_t start, size_t end, int linq, int *decimal)
{
    size_t i;
    for (i = start; i + 2 < end; ++i) {
        uint32_t number = 0;
        int hex;
        if (data[i] != '&' || data[i + 1] != '#') continue;
        i += 2;
        if (data[i] == 'X') return 0;
        if (linq) continue;
        hex = data[i] == 'x';
        if (hex) ++i;
        else *decimal = 1;
        while (i < end && data[i] != ';')
            if (!xml_reference_digit(&number, data[i++], hex)) return 0;
    }
    return 1;
}

static const char *xml_skip_space(const char *p)
{
    return p + strspn(p, " \t\r\n");
}

/* The cursor exposes the entire processing instruction between <? and ?>.
 * Only the initial lowercase xml target can introduce a declaration. */
static int xml_instruction(const char *text, size_t offset)
{
    const char *space = " \t\r\n";
    size_t i = 0;
    int stage = 0;
    i = strcspn(text, space);
    if (!xml_ncname(text, i)) return 0;
    if (i != 3 || (text[0] != 'x' && text[0] != 'X') || (text[1] != 'm' && text[1] != 'M') ||
        (text[2] != 'l' && text[2] != 'L')) return 1;
    if (offset || memcmp(text, "xml", 3)) return 0;
    text += i;
    while (*text) {
        char quote;
        const char *end;
        size_t n = strspn(text, space);
        if (!n) return 0;
        text += n;
        if (!*text) break;
        if (!stage && !strncmp(text, "version", 7)) { stage = 1; text += 7; }
        else if (stage == 1 && !strncmp(text, "encoding", 8)) { stage = 2; text += 8; }
        else if ((stage == 1 || stage == 2) && !strncmp(text, "standalone", 10)) { stage = 3; text += 10; }
        else return 0;
        text += strspn(text, space);
        if (*text++ != '=') return 0;
        text += strspn(text, space);
        quote = *text++;
        if (quote != '\'' && quote != '"') return 0;
        end = strchr(text, quote);
        if (!end) return 0;
        n = (size_t)(end - text);
        /* The reader is already operating on a string. It checks the
         * declaration characters without resolving an encoding by name. */
        if (strcspn(text, "\t\r\n<>&\"'") != n) return 0;
        /* Declaration values use individual UTF-16 characters. Surrogates
         * are rejected here, including both halves of a valid pair. */
        for (i = 0; i < n; ++i) {
            unsigned char c = (unsigned char)text[i];
            if (c >= 0xf0 || (c == 0xed && i + 1 < n && (unsigned char)text[i + 1] >= 0xa0)) return 0;
        }
        if (stage == 1 && (n != 3 || memcmp(text, "1.0", 3))) return 0;
        if (stage == 3 && !(n == 3 && !memcmp(text, "yes", 3)) && !(n == 2 && !memcmp(text, "no", 2))) return 0;
        text = end + 1;
    }
    return stage != 0;
}

/* XmlDocument's legacy reader converts numeric references to UTF-16
 * units. XElement keeps the XML 1.0 character checks in the normal reader. */
static size_t xml_dom_reference(uint32_t code, bool attribute, char bytes[6])
{
    if (code > INT32_MAX) return 0;
    /* An embedded NUL must not truncate a namespace or xml:space value
     * to a recognized prefix. */
    if (!code && attribute) return utf8_write(bytes, 0xfffd);
    if (code <= 0x10ffff) return utf8_write(bytes, code);
    code -= 0x10000u;
    size_t n = utf8_write(bytes, (uint16_t)(0xd800u + (code >> 10)));
    return n + utf8_write(bytes + n, 0xdc00u + (code & 1023u));
}

/* Prefix declarations apply to the entire start tag and its descendants.
 * Keep copies only for the open scopes, since the cursor owns its strings. */
typedef struct xml_binding {
    struct xml_binding *previous;
    size_t size, length;
    char prefix[]; /* followed by the NUL-terminated URI */
} xml_binding;

typedef struct xml_frame {
    bcl_object *parent, *last;
    xml_binding *saved;
    int preserve;
} xml_frame;

static void xml_restore(xxemul_dotnet_bcl_host *h, xml_binding **bindings, xml_binding *saved)
{
    while (*bindings != saved) {
        xml_binding *binding = *bindings;
        *bindings = binding->previous;
        host_free(h, binding, binding->size);
    }
}

static const char xml_uri[] = "http://www.w3.org/XML/1998/namespace";
static const char xmlns_uri[] = "http://www.w3.org/2000/xmlns/";

static const char *xml_namespace(const xml_binding *binding, const char *name)
{
    const char *colon = strchr(name, ':');
    size_t length;
    if (!colon) return "";
    length = (size_t)(colon - name);
    if (length == 3 && !memcmp(name, "xml", 3)) return xml_uri;
    if (length == 5 && !memcmp(name, "xmlns", 5)) return xmlns_uri;
    for (; binding; binding = binding->previous)
        if (binding->length == length && !memcmp(binding->prefix, name, length)) return binding->prefix + length;
    return NULL;
}

typedef struct xml_expanded {
    const char *local, *uri;
} xml_expanded;

static int xml_compare_attributes(const void *a, const void *b)
{
    const xml_expanded *x = a, *y = b;
    int order = strcmp(x->local, y->local);
    return order ? order : strcmp(x->uri, y->uri);
}

static xxemul_status xml_namespaces(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xx_xml *cursor,
                                    int linq, xml_binding **bindings, bcl_object *scratch)
{
    size_t i;
    xml_expanded *names;
    xxemul_status status;
    if (!xml_qname(cursor->name, strlen(cursor->name))) return xml_invalid(vm);
    for (i = 0; i < cursor->attribute_count; ++i) {
        const char *name = cursor->attributes[i].name, *uri = cursor->attributes[i].value, *prefix;
        xml_binding *binding;
        size_t length, size;
        if (!xml_qname(name, strlen(name))) return xml_invalid(vm);
        if (!strcmp(name, "xmlns")) prefix = "";
        else if (!strncmp(name, "xmlns:", 6)) prefix = name + 6;
        else continue;
        if (!strcmp(prefix, "xmlns") || !strcmp(uri, xmlns_uri) || (*prefix && !*uri)) return xml_invalid(vm);
        if (!strcmp(prefix, "xml")) {
            if (strcmp(uri, xml_uri)) return xml_invalid(vm);
            continue;
        }
        /* Only the legacy XmlDocument reader permits another binding
         * for the xml URI. Default namespaces never qualify attributes. */
        if (linq && !strcmp(uri, xml_uri)) return xml_invalid(vm);
        if (!*prefix) continue;
        length = strlen(prefix);
        size = sizeof(*binding) + length + strlen(uri) + 1;
        binding = host_alloc(h, size);
        if (!binding) return XXEMUL_STATUS_LIMIT_REACHED;
        binding->size = size;
        binding->length = length;
        memcpy(binding->prefix, prefix, length);
        memcpy(binding->prefix + length, uri, size - sizeof(*binding) - length);
        binding->previous = *bindings;
        *bindings = binding;
    }
    if (!xml_namespace(*bindings, cursor->name)) return xml_invalid(vm);
    status = buffer_reserve(h, scratch, cursor->attribute_count * sizeof(*names));
    if (status != XXEMUL_STATUS_OK) return status;
    names = (xml_expanded *)scratch->bytes;
    for (i = 0; i < cursor->attribute_count; ++i) {
        const char *name = cursor->attributes[i].name, *colon = strchr(name, ':');
        names[i].local = colon ? colon + 1 : name;
        names[i].uri = xml_namespace(*bindings, name);
        if (!names[i].uri) return xml_invalid(vm);
    }
    if (cursor->attribute_count > 1) qsort(names, cursor->attribute_count, sizeof(*names), xml_compare_attributes);
    for (i = 1; i < cursor->attribute_count; ++i)
        if (!xml_compare_attributes(names + i - 1, names + i)) return xml_invalid(vm);
    return XXEMUL_STATUS_OK;
}

/* Literal XML characters must be well-formed UTF-16. Numeric references
 * follow the individual readers' rules when they are decoded later. */
static int xml_characters(const char *text, size_t length)
{
    utf16_reader reader = {(const unsigned char *)text, 0, length, 0};
    uint16_t c;
    int step;
    while ((step = utf16_next(&reader, &c)) > 0) {
        if ((c < 32 && c != '\t' && c != '\r' && c != '\n') || c >= 0xfffe) return 0;
        if (c >= 0xd800 && c <= 0xdfff) {
            if (c > 0xdbff || utf16_next(&reader, &c) != 1 || c < 0xdc00 || c > 0xdfff) return 0;
        }
    }
    return step == 0;
}

#include "xxemul_dotnet_xml_dtd.inc"

static xxemul_status xml_parse(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, xxemul_dotnet_value input,
                               int linq, xxemul_dotnet_value *out)
{
    xx_xml cursor;
    xxemul_dotnet_root root;
    bcl_object stack = {0}, scratch = {0}, expanded = {0};
    xml_frame *frames = NULL;
    xml_binding *bindings = NULL;
    size_t size, depth = 0, i, j, start;
    int doctype = 0;
    char *normalized = NULL;
    size_t allocated = 0;
    const char *data = get_string(vm, input, &size);
    xxemul_status status = XXEMUL_STATUS_OK;
    if (!data) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", linq ? "text" : "xml");
    if (size > h->config.max_image_bytes) return XXEMUL_STATUS_LIMIT_REACHED;
    if (!xml_characters(data, size)) return xml_invalid(vm);
    /* LINQ to XML normalizes physical line endings before decoding entities.
     * XmlDocument.LoadXml retains them. */
    if (linq && memchr(data, '\r', size)) {
        allocated = size + 1;
        normalized = host_alloc(h, allocated);
        if (!normalized) return XXEMUL_STATUS_LIMIT_REACHED;
        for (i = j = 0; i < size; ++i) {
            normalized[j++] = data[i] == '\r' ? '\n' : data[i];
            if (data[i] == '\r' && i + 1 < size && data[i + 1] == '\n') ++i;
        }
        size = j;
        data = normalized;
    }
    xx_xml_init(&cursor, data, size);
    /* Each open tag takes at least three input bytes. The VM bounds the
     * input size, live nodes and dynamically grown frame stack. */
    cursor.max_depth = (int)(size / 3);
    xxemul_dotnet_vm_push_root(vm, &root, object_value(0));
    for (;;) {
        bcl_object *node;
        const char *text, *type;
        xml_binding *saved = bindings;
        int element, decimal = 0, preserve = depth && frames[depth - 1].preserve;
        size_t text_size;
        start = cursor.position;
        if (size - start >= 9 && !memcmp(data + start, "<!DOCTYPE", 9)) {
            if (doctype || root.value.bits) goto invalid;
            doctype = 1;
            status = xml_read_doctype(h, vm, &cursor, linq, &expanded);
            if (status != XXEMUL_STATUS_OK) goto done;
            data = (const char *)cursor.data;
            size = cursor.size;
            continue;
        }
        if (!xx_xml_next_with_references(&cursor, linq ? NULL : xml_dom_reference, &text_size)) break;
        if (cursor.type == XX_XML_END) {
            if (!depth) goto invalid;
            xml_restore(h, &bindings, frames[--depth].saved);
            continue;
        }
        if (cursor.type == XX_XML_PI) {
            if (!xml_instruction(cursor.text, start)) goto invalid;
            continue;
        }
        if (cursor.type == XX_XML_COMMENT) {
            if (strstr(cursor.text, "--") || (cursor.text[0] && data[cursor.position - 4] == '-')) goto invalid;
            continue;
        }
        element = cursor.type == XX_XML_START;
        if ((element || (cursor.type == XX_XML_TEXT && data[start] != '<')) &&
            !xml_references(data, start, cursor.position, linq, &decimal)) goto invalid;
        if (element) {
            const char *space = xx_xml_attribute_value(&cursor, "xml:space");
            if (!depth && root.value.bits) goto invalid;
            status = xml_namespaces(h, vm, &cursor, linq, &bindings, &scratch);
            if (status != XXEMUL_STATUS_OK) goto done;
            if (space) {
                size_t length;
                space = xml_skip_space(space);
                length = strcspn(space, " \t\r\n");
                if (*xml_skip_space(space + length)) goto invalid;
                if (length == 8 && !memcmp(space, "preserve", 8)) preserve = 1;
                else if (length == 7 && !memcmp(space, "default", 7)) preserve = 0;
                else goto invalid;
            }
            text = cursor.name;
            type = linq ? "System.Xml.Linq.XElement" : "System.Xml.XmlElement";
        } else {
            if (cursor.type != XX_XML_TEXT || !cursor.text) goto invalid;
            text = cursor.text;
            if (data[start] != '<') {
                for (i = start; i + 2 < cursor.position; ++i)
                    if (data[i] == ']' && data[i + 1] == ']' && data[i + 2] == '>') goto invalid;
                if (!depth && memchr(data + start, '&', cursor.position - start)) goto invalid;
                if (!preserve && !decimal && strspn(text, " \t\r\n") == text_size) continue;
            }
            if (!depth) goto invalid;
            type = linq ? "System.Xml.Linq.XText" : "System.Xml.XmlText";
        }
        status = new_host_object(h, vm, type, BCL_XML, &node);
        if (status != XXEMUL_STATUS_OK) goto done;
        node->channel = element ? XML_ELEMENT : XML_TEXT;
        if (element) {
            node->name = host_string(h, text, strlen(text));
            if (!node->name) { status = XXEMUL_STATUS_LIMIT_REACHED; goto done; }
        } else if (text_size) {
            node->bytes = host_alloc(h, text_size);
            if (!node->bytes) { status = XXEMUL_STATUS_LIMIT_REACHED; goto done; }
            node->capacity = node->length = text_size;
            memcpy(node->bytes, text, text_size);
        }
        if (!depth) root.value = object_value(node->reference);
        else {
            xml_frame *frame = frames + depth - 1;
            if (frame->last) frame->last->target = object_value(node->reference);
            else frame->parent->source = node->reference;
            frame->last = node;
        }
        if (element && !cursor.self_closing) {
            status = buffer_reserve(h, &stack, (depth + 1) * sizeof(*frames));
            if (status != XXEMUL_STATUS_OK) goto done;
            frames = (xml_frame *)stack.bytes;
            frames[depth].parent = node;
            frames[depth].last = NULL;
            frames[depth].saved = saved;
            frames[depth++].preserve = preserve;
        } else if (element) xml_restore(h, &bindings, saved);
    }
    if (xx_xml_failed(&cursor) || depth || !root.value.bits) goto invalid;
    *out = root.value;
    goto done;
invalid:
    status = xml_invalid(vm);
done:
    xxemul_dotnet_vm_pop_root(vm, &root);
    xx_xml_cleanup(&cursor);
    xml_restore(h, &bindings, NULL);
    host_free(h, expanded.bytes, expanded.capacity);
    host_free(h, scratch.bytes, scratch.capacity);
    host_free(h, stack.bytes, stack.capacity);
    host_free(h, normalized, allocated);
    return status;
}

/* Visit children in document order without recursing on the native stack.
 * A pending sibling only needs saving when its predecessor has children. */
static xxemul_status xml_append_text(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const bcl_object *node,
                                     bcl_object *buffer)
{
    bcl_object pending = {0};
    xxemul_status status = XXEMUL_STATUS_OK;
    uint32_t next = 0;
    for (;;) {
        if (node->channel == XML_TEXT && node->length) {
            if (node->length > SIZE_MAX - buffer->length) { status = XXEMUL_STATUS_LIMIT_REACHED; break; }
            status = buffer_reserve(h, buffer, buffer->length + node->length);
            if (status != XXEMUL_STATUS_OK) break;
            memcpy(buffer->bytes + buffer->length, node->bytes, node->length);
            buffer->length += node->length;
        }
        if (node->source) {
            if (next) {
                status = buffer_reserve(h, &pending, pending.length + sizeof(next));
                if (status != XXEMUL_STATUS_OK) break;
                memcpy(pending.bytes + pending.length, &next, sizeof(next));
                pending.length += sizeof(next);
            }
            next = node->source;
        } else if (!next) {
            if (!pending.length) break;
            pending.length -= sizeof(next);
            memcpy(&next, pending.bytes + pending.length, sizeof(next));
        }
        node = lookup(h, vm, next);
        if (!node || node->kind != BCL_XML) { status = XXEMUL_STATUS_DECODE_ERROR; break; }
        next = (uint32_t)node->target.bits;
    }
    host_free(h, pending.bytes, pending.capacity);
    return status;
}

static xxemul_status bcl_xml_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                  const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out)
{
    const char *name = m->name, *sig = m->signature;
    int doc = !strcmp(m->type_name, "System.Xml.XmlDocument");
    int dom = doc || !strcmp(m->type_name, "System.Xml.XmlNode") || !strcmp(m->type_name, "System.Xml.XmlElement");
    int linq = !strcmp(m->type_name, "System.Xml.Linq.XElement");
    bcl_object *node;
    if (!count) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!m->has_this && linq && count == 1 && !strcmp(name, "Parse") &&
        !strcmp(sig, "(System.String)System.Xml.Linq.XElement")) return xml_parse(h, vm, a[0], 1, out);
    if (!m->has_this || (!dom && !linq)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (doc && count == 1 && !strcmp(name, ".ctor") && !strcmp(sig, "()System.Void"))
        return attach(h, vm, (uint32_t)a[0].bits, BCL_XML) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_LIMIT_REACHED;
    node = lookup(h, vm, (uint32_t)a[0].bits);
    if (!node || node->kind != BCL_XML) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (doc && count == 2 && !strcmp(name, "LoadXml") && !strcmp(sig, "(System.String)System.Void")) {
        xxemul_dotnet_value element;
        xxemul_status status;
        node->source = 0;
        status = xml_parse(h, vm, a[1], 0, &element);
        if (status == XXEMUL_STATUS_OK) node->source = (uint32_t)element.bits;
        return status;
    }
    if (count != 1) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (doc && !strcmp(name, "get_DocumentElement") && !strcmp(sig, "()System.Xml.XmlElement")) {
        *out = object_value(node->source);
        return XXEMUL_STATUS_OK;
    }
    if (dom && (!strcmp(name, "get_FirstChild") || !strcmp(name, "get_NextSibling")) && !strcmp(sig, "()System.Xml.XmlNode")) {
        *out = object_value(!strcmp(name, "get_FirstChild") ? node->source : (uint32_t)node->target.bits);
        return XXEMUL_STATUS_OK;
    }
    if (dom && !strcmp(name, "get_Name") && !strcmp(sig, "()System.String")) {
        const char *s = node->channel == XML_DOCUMENT ? "#document" : node->channel == XML_TEXT ? "#text" : node->name;
        return text_result(vm, s, strlen(s), out);
    }
    if (((dom && !strcmp(name, "get_InnerText")) || (linq && !strcmp(name, "get_Value"))) && !strcmp(sig, "()System.String")) {
        bcl_object buffer = {0};
        xxemul_status status = xml_append_text(h, vm, node, &buffer);
        if (status == XXEMUL_STATUS_OK && dom && buffer.length && memchr(buffer.bytes, 0xed, buffer.length)) {
            /* Join adjacent high/low surrogate references before string
             * comparison. Pairing never increases the byte count. */
            utf16_reader reader = {buffer.bytes, 0, buffer.length, 0}, scan = reader;
            size_t count = 0;
            uint16_t unit;
            while (utf16_next(&scan, &unit) > 0) ++count;
            buffer.length = utf16_slice(reader, 0, count, (char *)buffer.bytes);
        }
        if (status == XXEMUL_STATUS_OK)
            status = text_result(vm, buffer.length ? (const char *)buffer.bytes : "", buffer.length, out);
        host_free(h, buffer.bytes, buffer.capacity);
        return status;
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}
