/* SPDX-License-Identifier: MIT */

#include "xxfclib/xml/xx_xml.h"

/* A document holds its root, and each element holds its first child in
 * source. The target field links siblings. Both are traced by the BCL heap.
 * Keep text nodes in document order so mixed content survives nesting. */
enum { XML_DOCUMENT, XML_ELEMENT, XML_TEXT };

static xxemul_status xml_invalid(xxemul_dotnet_vm *vm)
{
    return xxemul_dotnet_vm_raise_detail(vm, "System.Xml.XmlException", "Invalid XML document.", NULL);
}

/* The cursor has already checked the digits and terminator. LoadXml
 * treats a decimal reference as significant text even if it decodes to
 * whitespace. Its checked decimal accumulator adds the character code
 * before subtracting '0', so overflow can occur before INT32_MAX. */
static int xml_references(const char *data, size_t start, size_t end, int linq, int *decimal)
{
    size_t i;
    for (i = start; i + 2 < end; ++i) {
        uint32_t number = 0;
        if (data[i] != '&' || data[i + 1] != '#') continue;
        i += 2;
        if (data[i] == 'X') return 0;
        if (linq || data[i] == 'x') continue;
        *decimal = 1;
        while (i < end && data[i] >= '0' && data[i] <= '9') {
            unsigned c = (unsigned char)data[i++];
            if (number > (INT32_MAX - c) / 10u) return 0;
            number = 10u * number + c - '0';
        }
    }
    return 1;
}

/* The cursor exposes the entire processing instruction between <? and ?>.
 * Only the initial lowercase xml target can introduce a declaration. */
static int xml_instruction(const char *text, size_t offset)
{
    const char *space = " \t\r\n";
    size_t i = 0;
    int stage = 0, invalid_version = 0;
    for (; text[i] && !strchr(space, text[i]); ++i) {
        unsigned char c = (unsigned char)text[i];
        if (c >= 128 || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_') continue;
        if (!i || !((c >= '0' && c <= '9') || c == '-' || c == '.')) return 0;
    }
    if (!i) return 0;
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
        if (stage == 1) {
            if (n < 3 || memcmp(text, "1.0", 3)) return 0;
            invalid_version = strspn(text + 3, "0123456789") != n - 3;
        }
        if (stage == 3 && !(n == 3 && !memcmp(text, "yes", 3)) && !(n == 2 && !memcmp(text, "no", 2))) return 0;
        text = end + 1;
    }
    return invalid_version ? -1 : stage != 0;
}

/* XmlDocument's legacy reader converts numeric references to UTF-16
 * units. XElement keeps the XML 1.0 character checks in the normal reader. */
static size_t xml_dom_reference(uint32_t code, bool attribute, char bytes[6])
{
    if (code > INT32_MAX) return 0;
    /* Attributes are only used to recognize xml:space. An embedded NUL
     * must not truncate an invalid value to a recognized prefix. */
    if (!code && attribute) return utf8_write(bytes, 0xfffd);
    if (code <= 0x10ffff) return utf8_write(bytes, code);
    code -= 0x10000u;
    size_t n = utf8_write(bytes, (uint16_t)(0xd800u + (code >> 10)));
    return n + utf8_write(bytes + n, 0xdc00u + (code & 1023u));
}

static xxemul_status xml_parse(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, xxemul_dotnet_value input,
                               int linq, xxemul_dotnet_value *out)
{
    xx_xml cursor;
    xxemul_dotnet_root root;
    bcl_object *parents[XX_XML_MAX_DEPTH], *last[XX_XML_MAX_DEPTH];
    size_t size, depth = 0, i, j, start;
    int preserve[XX_XML_MAX_DEPTH + 1] = {0};
    char *normalized = NULL;
    size_t allocated = 0;
    const char *data = get_string(vm, input, &size);
    xxemul_status status = XXEMUL_STATUS_OK;
    if (!data) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", linq ? "text" : "xml");
    if (size > h->config.max_image_bytes) return XXEMUL_STATUS_LIMIT_REACHED;
    for (i = 0; i < size; ++i) {
        if (i + 2 < size && (unsigned char)data[i] == 0xef && (unsigned char)data[i + 1] == 0xbf &&
            (unsigned char)data[i + 2] >= 0xbe) return xml_invalid(vm);
        if ((unsigned char)data[i] < 32 && data[i] != '\t' && data[i] != '\n' && data[i] != '\r') return xml_invalid(vm);
    }
    /* LINQ to XML normalizes physical line endings before decoding entities.
     * XmlDocument.LoadXml retains them. */
    if (linq && memchr(data, '\r', size)) {
        allocated = size;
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
    xxemul_dotnet_vm_push_root(vm, &root, object_value(0));
    for (;;) {
        bcl_object *node;
        const char *text, *type;
        int element, decimal = 0;
        size_t text_size;
        start = cursor.position;
        if (!xx_xml_next_with_references(&cursor, linq ? NULL : xml_dom_reference, &text_size)) break;
        if (cursor.type == XX_XML_END) {
            if (!depth) goto invalid;
            --depth;
            continue;
        }
        if (cursor.type == XX_XML_PI) {
            int instruction = xml_instruction(cursor.text, start);
            if (!instruction) goto invalid;
            if (instruction < 0 && !linq) {
                status = xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", "Wrong XML version information.", NULL);
                goto done;
            }
            continue;
        }
        if (cursor.type == XX_XML_COMMENT) {
            if (strstr(cursor.text, "--") || (cursor.text[0] && data[cursor.position - 4] == '-')) goto invalid;
            continue;
        }
        if (cursor.type == XX_XML_DOCTYPE) goto invalid;
        element = cursor.type == XX_XML_START;
        if ((element || (cursor.type == XX_XML_TEXT && data[start] != '<')) &&
            !xml_references(data, start, cursor.position, linq, &decimal)) goto invalid;
        if (element) {
            const char *space = xx_xml_attribute_value(&cursor, "xml:space");
            if (!depth && root.value.bits) goto invalid;
            if (space && strcmp(space, "preserve") && strcmp(space, "default")) goto invalid;
            if (!cursor.self_closing && depth < XX_XML_MAX_DEPTH)
                preserve[depth + 1] = space ? !strcmp(space, "preserve") : preserve[depth];
            for (i = 0; i < cursor.attribute_count; ++i)
                for (j = 0; j < i; ++j)
                    if (!strcmp(cursor.attributes[i].name, cursor.attributes[j].name)) goto invalid;
            text = cursor.name;
            type = linq ? "System.Xml.Linq.XElement" : "System.Xml.XmlElement";
        } else {
            if (cursor.type != XX_XML_TEXT || !cursor.text) goto invalid;
            text = cursor.text;
            if (data[start] != '<') {
                for (i = start; i + 2 < cursor.position; ++i)
                    if (data[i] == ']' && data[i + 1] == ']' && data[i + 2] == '>') goto invalid;
                if (!depth && memchr(data + start, '&', cursor.position - start)) goto invalid;
                if (!preserve[depth] && !decimal && strspn(text, " \t\r\n") == text_size) continue;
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
            if (last[depth - 1]) last[depth - 1]->target = object_value(node->reference);
            else parents[depth - 1]->source = node->reference;
            last[depth - 1] = node;
        }
        if (element && !cursor.self_closing) {
            if (depth == XX_XML_MAX_DEPTH) goto invalid;
            parents[depth] = node;
            last[depth++] = NULL;
        }
    }
    if (xx_xml_failed(&cursor) || depth || !root.value.bits) goto invalid;
    *out = root.value;
    goto done;
invalid:
    status = xml_invalid(vm);
done:
    xxemul_dotnet_vm_pop_root(vm, &root);
    xx_xml_cleanup(&cursor);
    host_free(h, normalized, allocated);
    return status;
}

static xxemul_status xml_append_text(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const bcl_object *node,
                                     bcl_object *buffer)
{
    uint32_t child = node->source;
    if (node->channel == XML_TEXT) {
        size_t length = node->length;
        xxemul_status status;
        if (length > SIZE_MAX - buffer->length) return XXEMUL_STATUS_LIMIT_REACHED;
        status = buffer_reserve(h, buffer, buffer->length + length);
        if (status != XXEMUL_STATUS_OK) return status;
        if (length) memcpy(buffer->bytes + buffer->length, node->bytes, length);
        buffer->length += length;
    }
    while (child) {
        bcl_object *part = lookup(h, vm, child);
        xxemul_status status;
        if (!part || part->kind != BCL_XML) return XXEMUL_STATUS_DECODE_ERROR;
        status = xml_append_text(h, vm, part, buffer);
        if (status != XXEMUL_STATUS_OK) return status;
        child = (uint32_t)part->target.bits;
    }
    return XXEMUL_STATUS_OK;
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
