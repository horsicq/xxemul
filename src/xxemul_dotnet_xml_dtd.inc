/* SPDX-License-Identifier: MIT */

/* Read the prolog in memory. An external identifier is syntax only. No
 * resolver, file or network service is used. Keep declarations separate
 * from the shared manifest cursor, which never expands DTD entities. */
static const char *xml_dtd_literal(const char *p)
{
    const char *end;
    if (*p != '\'' && *p != '"') return NULL;
    end = strchr(p + 1, *p);
    return end ? end + 1 : NULL;
}

static const char *xml_dtd_external(const char *p)
{
    int public_id = !strncmp(p, "PUBLIC", 6);
    if (!public_id && strncmp(p, "SYSTEM", 6)) return NULL;
    p += 6;
    if (p == xml_skip_space(p)) return NULL;
    if (public_id) {
        const char *start = xml_skip_space(p);
        p = xml_dtd_literal(start);
        if (!p || xml_skip_space(p) == p) return NULL;
        if (strspn(start + 1, " \r\nabcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-'()+,./:=?;!*#@$_%")
            < (size_t)(p - start - 2)) return NULL;
    }
    return xml_dtd_literal(xml_skip_space(p));
}

typedef struct xml_entity {
    const char *name, *value;
    size_t length, size, allocation;
    int unparsed;
    enum { XML_SCALAR_OK, XML_SCALAR_INVALID, XML_TRAILING_HIGH } invalid_scalar;
} xml_entity;

typedef struct xml_dtd {
    xxemul_dotnet_bcl_host *host;
    bcl_object entities;
    bcl_object *output;
    size_t remaining;
    int linq;
    xxemul_status status;
} xml_dtd;

/* Parse the digits following &# and return the terminating semicolon. */
static const char *xml_reference_number(const char *p, const char *end, uint32_t *value)
{
    const char *name;
    int hex = p < end && *p == 'x';
    uint32_t code = 0, base = hex ? 16 : 10;
    if (hex) ++p;
    name = p;
    while (p < end && *p != ';') {
        unsigned digit;
        if (*p >= '0' && *p <= '9') digit = *p - '0';
        else if (hex && *p >= 'a' && *p <= 'f') digit = *p - 'a' + 10;
        else if (hex && *p >= 'A' && *p <= 'F') digit = *p - 'A' + 10;
        else return NULL;
        /* The Framework checks the addition before subtracting
         * the character offset, including for hex digits. */
        if (code > (INT32_MAX - (unsigned char)*p) / base) return NULL;
        code = code * base + digit;
        ++p;
    }
    if (p == name || p == end) return NULL;
    /* The Framework converts supplementary values to two 16-bit
     * units before validating the pair. Keep the low 16 bits of
     * the high unit and the ten bits supplied by the low unit. */
    if (code > 0x10ffff) code = 0x10000 + ((code - 0x10000) & ((1u << 26) - 1));
    *value = code;
    return p;
}

static int xml_reference_scalar(uint32_t code)
{
    return (code >= 32 || code == 9 || code == 10 || code == 13) &&
           (code < 0xd800 || code > 0xdfff) && code != 0xfffe && code != 0xffff && code <= 0x10ffff;
}

/* Numeric references form replacement text at declaration time. Named
 * references remain intact until the replacement text is parsed. UTF-8
 * never takes more room than the numeric reference it replaces. */
static int xml_entity_literal(xml_dtd *dtd, xml_entity *item)
{
    const char *p = item->value, *end = p + item->size, *start = p;
    const char *pair = NULL;
    uint32_t high = 0;
    char *text = NULL;
    size_t used = 0;
    for (; p < end; ++p) {
        const char *name;
        if (*p == '%') return 0;
        if (*p != '&') continue;
        name = ++p;
        if (p < end && *p == '#') {
            const char *amp = p - 1;
            uint32_t code;
            p = xml_reference_number(p + 1, end, &code);
            if (!p) return 0;
            if (item->invalid_scalar) continue;
            if (pair) {
                if (code < 0xdc00 || code > 0xdfff) { item->invalid_scalar = XML_SCALAR_INVALID; continue; }
                code = 0x10000 + ((high - 0xd800) << 10) + (code - 0xdc00);
                amp = pair;
                pair = NULL;
            } else if (!dtd->linq && code >= 0xd800 && code <= 0xdbff &&
                       end - p >= 3 && p[1] == '&' && p[2] == '#') {
                /* Adjacent numeric references can supply the two units. */
                pair = amp;
                high = code;
                continue;
            }
            if (!xml_reference_scalar(code)) {
                /* XmlDocument checks the character on expansion. Continue
                 * checking reference syntax even in an unused declaration. */
                if (dtd->linq) return 0;
                /* The Framework DOM tolerates an isolated high surrogate
                 * at the end of replacement text only in a DTD default. */
                item->invalid_scalar = code >= 0xd800 && code <= 0xdbff && p + 1 == end ?
                                       XML_TRAILING_HIGH : XML_SCALAR_INVALID;
                continue;
            }
            if (!text) {
                text = host_alloc(dtd->host, item->size + 1);
                if (!text) { dtd->status = XXEMUL_STATUS_LIMIT_REACHED; return 0; }
                item->value = text;
                item->allocation = item->size + 1;
            }
            memcpy(text + used, start, (size_t)(amp - start));
            used += (size_t)(amp - start);
            used += utf8_write(text + used, code);
            start = p + 1;
        } else {
            while (p < end && *p != ';') ++p;
            if (!xml_ncname(name, (size_t)(p - name))) return 0;
        }
        if (p == end || *p != ';') return 0;
    }
    if (text) {
        memcpy(text + used, start, (size_t)(end - start));
        item->size = used + (size_t)(end - start);
    }
    return 1;
}

static int xml_expand(xml_dtd *dtd, const char *p, const char *end, unsigned level, char attribute);

static const char *xml_dtd_declaration(xml_dtd *dtd, const char *p)
{
    const char *kind = p, *name;
    size_t length;
    int entity = !strncmp(p, "ENTITY", 6), element = !strncmp(p, "ELEMENT", 7), parameter = 0;
    if (entity) p += 6;
    else if (element || !strncmp(p, "ATTLIST", 7)) p += 7;
    else if (!strncmp(p, "NOTATION", 8)) p += 8;
    else return NULL;
    name = xml_skip_space(p);
    if (name == p) return NULL;
    if (entity && *name == '%') {
        parameter = 1;
        p = name + 1;
        name = xml_skip_space(p);
        if (name == p) return NULL;
    }
    length = strcspn(name, " \t\r\n>");
    if (!xml_qname(name, length)) return NULL;
    p = xml_skip_space(name + length);
    if (entity) {
        xml_entity item = {name, "", length, 0, 0, 0, XML_SCALAR_OK};
        xml_entity *stored;
        if (*p == '\'' || *p == '"') {
            item.value = p + 1;
            p = xml_dtd_literal(p);
            if (!p) return NULL;
            item.size = (size_t)(p - 1 - item.value);
        } else {
            const char *suffix;
            if (!(p = xml_dtd_external(p))) return NULL;
            suffix = xml_skip_space(p);
            if (suffix != p && !parameter && !strncmp(suffix, "NDATA", 5)) {
                const char *notation = xml_skip_space(suffix + 5);
                size_t n = strcspn(notation, " \t\r\n>");
                if (notation == suffix + 5 || !xml_qname(notation, n)) return NULL;
                item.unparsed = 1;
                p = notation + n;
            }
        }
        p = xml_skip_space(p);
        dtd->status = buffer_reserve(dtd->host, &dtd->entities, dtd->entities.length + sizeof(item));
        if (dtd->status != XXEMUL_STATUS_OK) return NULL;
        stored = (xml_entity *)(dtd->entities.bytes + dtd->entities.length);
        *stored = item;
        dtd->entities.length += sizeof(item);
        if (!xml_entity_literal(dtd, stored)) return NULL;
        /* Parameter declarations are scoped to the DTD. Validate the
         * literal but never expose it to general &name; expansion. */
        if (parameter) {
            if (stored->allocation) host_free(dtd->host, (void *)stored->value, stored->allocation);
            dtd->entities.length -= sizeof(item);
        }
    } else if (element) {
        if (!strncmp(p, "EMPTY", 5)) p += 5;
        else if (!strncmp(p, "ANY", 3)) p += 3;
        else if (*p == '(') {
            unsigned groups = 0;
            do {
                if (*p == '(') {
                    if (*xml_skip_space(p + 1) == ')') return NULL;
                    ++groups;
                } else if (*p == ')') --groups;
                else if (!*p || *p == '<' || *p == '>') return NULL;
                ++p;
            } while (groups);
            if (*p == '?' || *p == '*' || *p == '+') ++p;
        } else return NULL;
        p = xml_skip_space(p);
    } else {
        /* Defaults expand references at declaration time, even if the
         * attribute is supplied explicitly or its element never occurs.
         * A NOTATION identifier, in contrast, is literal. */
        if (*kind == 'N' && *p == '>') return NULL;
        while (*p && *p != '>') {
            if (*p == '<') return NULL;
            if (*p == '\'' || *p == '"') {
                const char *literal = p;
                p = xml_dtd_literal(p);
                if (!p || (*kind == 'A' && !xml_expand(dtd, literal + 1, p - 1, 0, *literal))) return NULL;
            } else ++p;
        }
    }
    return *p == '>' ? p + 1 : NULL;
}

static const char *xml_doctype(xml_dtd *dtd, const char *p)
{
    const char *name = xml_skip_space(p);
    size_t length = strcspn(name, " \t\r\n[>");
    if (name == p || !length) return NULL;
    if (*name == ':') {
        if (length > 1 && !xml_ncname(name + 1, length - 1)) return NULL;
    } else if (!xml_qname(name, length)) return NULL;
    p = xml_skip_space(name + length);
    if (*p != '[' && *p != '>') {
        p = xml_dtd_external(p);
        if (!p) return NULL;
        p = xml_skip_space(p);
    }
    if (*p == '[') {
        p = xml_skip_space(p + 1);
        while (*p != ']') {
            if (!strncmp(p, "<!--", 4)) {
                p = strstr(p + 4, "--");
                if (!p || p[2] != '>') return NULL;
                p += 3;
            } else if (!strncmp(p, "<?", 2)) {
                const char *target = p + 2;
                length = strcspn(target, " \t\r\n?");
                if (!xml_ncname(target, length) || (length == 3 && !memcmp(target, "xml", 3))) return NULL;
                p = strstr(target + length, "?>");
                if (!p) return NULL;
                p += 2;
            } else if (!strncmp(p, "<!", 2)) {
                p = xml_dtd_declaration(dtd, p + 2);
                if (!p) return NULL;
            } else return NULL;
            p = xml_skip_space(p);
        }
        p = xml_skip_space(p + 1);
    }
    return *p == '>' ? p + 1 : NULL;
}

static int xml_dtd_write(xml_dtd *dtd, const char *p, size_t length)
{
    bcl_object *out = dtd->output;
    if (!length || !out) return 1;
    if (length > dtd->host->config.max_image_bytes - out->length) return 0;
    dtd->status = buffer_reserve(dtd->host, out, out->length + length);
    if (dtd->status != XXEMUL_STATUS_OK) return 0;
    memcpy(out->bytes + out->length, p, length);
    out->length += length;
    return 1;
}

/* Expand only general entity references in character data and attributes.
 * Leave built-ins and document numeric references to the cursor. Bound nesting
 * and total work, including repeated references with an empty result. */
static int xml_expand(xml_dtd *dtd, const char *p, const char *end, unsigned level, char attribute)
{
    const char *start = p;
    char quote = attribute;
    int tag = 0, depth = 0;
    if (level > 64) return 0;
    while (p < end) {
        if (*p == '<') {
            const char *stop = NULL;
            if (quote || tag) return 0;
            if (!strncmp(p, "<!--", 4)) stop = "-->";
            else if (!strncmp(p, "<![CDATA[", 9)) stop = "]]>";
            else if (!strncmp(p, "<?", 2)) stop = "?>";
            if (stop) {
                p = strstr(p + 2, stop);
                if (!p || p + strlen(stop) > end) return 0;
                p += strlen(stop);
                continue;
            }
            tag = p[1] == '/' ? -1 : 1;
        } else if (quote && *p == quote) {
            if (attribute) {
                if (!xml_dtd_write(dtd, start, (size_t)(p - start)) ||
                    !xml_dtd_write(dtd, quote == '"' ? "&quot;" : "&apos;", 6)) return 0;
                start = p + 1;
            } else quote = 0;
        } else if (tag && !quote) {
            if (*p == '"' || *p == '\'') quote = *p;
            else if (*p == '>') {
                if (p[-1] != '/') depth += tag;
                if (depth < 0) return 0;
                tag = 0;
            }
        } else if (*p == '&' && end - p < 2) {
            /* The Framework DTD reader tolerates a trailing ampersand in
             * replacement text while checking an attribute default. A raw
             * default or an entity used by the document cursor is stricter. */
            if (!level || !attribute || dtd->output) return 0;
        } else if (!dtd->output && *p == '&' && p[1] == '#') {
            /* A default has no cursor pass. A reference here may have
             * been formed by decoding &#38; in an entity declaration. */
            uint32_t code;
            p = xml_reference_number(p + 2, end, &code);
            if (!p || (dtd->linq && !xml_reference_scalar(code))) return 0;
        } else if (*p == '&' && p[1] != '#') {
            const char *name = p + 1;
            const char *semi = memchr(name, ';', (size_t)(end - name));
            const xml_entity *items = (const xml_entity *)dtd->entities.bytes;
            size_t i, length;
            if (!semi || (!level && !depth && !quote)) return 0;
            length = (size_t)(semi - name);
            if (!xml_ncname(name, length)) return 0;
            if ((length == 2 && (!memcmp(name, "lt", 2) || !memcmp(name, "gt", 2))) ||
                (length == 3 && !memcmp(name, "amp", 3)) ||
                (length == 4 && (!memcmp(name, "quot", 4) || !memcmp(name, "apos", 4)))) {
                p = semi + 1;
                continue;
            }
            for (i = 0; i < dtd->entities.length / sizeof(*items); ++i) {
                const xml_entity *item = items + i;
                /* A DOM entity separates adjacent text nodes, which matters
                 * for whitespace. Empty comments create those boundaries
                 * without adding nodes to the result. */
                int separate = !dtd->linq && !quote;
                if (!dtd->remaining) return 0;
                --dtd->remaining;
                if (item->length != length || memcmp(item->name, name, length)) continue;
                /* NDATA names an external, non-XML resource. Its declaration
                 * is legal but it cannot supply parsed replacement text. */
                if (item->unparsed || item->invalid_scalar == XML_SCALAR_INVALID ||
                    (item->invalid_scalar == XML_TRAILING_HIGH && dtd->output)) return 0;
                if (item->size > dtd->remaining) return 0;
                dtd->remaining -= item->size;
                if (!xml_dtd_write(dtd, start, (size_t)(p - start)) ||
                    (separate && !xml_dtd_write(dtd, "<!---->", 7)) ||
                    !xml_expand(dtd, item->value, item->value + item->size, level + 1, quote) ||
                    (separate && !xml_dtd_write(dtd, "<!---->", 7))) return 0;
                start = semi + 1;
                break;
            }
            /* The document cursor checks unresolved names in ordinary text.
             * Defaults have no such second pass. */
            if (!dtd->output && i == dtd->entities.length / sizeof(*items)) return 0;
            p = semi + 1;
            continue;
        }
        ++p;
    }
    return !tag && !depth && xml_dtd_write(dtd, start, (size_t)(end - start));
}

static xxemul_status xml_read_doctype(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, xx_xml *cursor,
                                      int linq, bcl_object *expanded)
{
    /* Check defaults without emitting text, sharing the expansion budget. */
    xml_dtd dtd = {h, {0}, NULL, h->config.max_image_bytes, linq, XXEMUL_STATUS_OK};
    const char *data = (const char *)cursor->data;
    const char *end = xml_doctype(&dtd, data + cursor->position + 9);
    int valid = end != NULL;
    if (valid) cursor->position = (size_t)(end - data);
    if (valid && dtd.entities.length) {
        dtd.output = expanded;
        valid = xml_dtd_write(&dtd, data, cursor->position) && xml_expand(&dtd, end, data + cursor->size, 0, 0);
        if (valid) {
            cursor->data = expanded->bytes;
            cursor->size = expanded->length;
            cursor->max_depth = (int)(cursor->size / 3);
        }
    }
    for (size_t i = 0; i < dtd.entities.length / sizeof(xml_entity); ++i) {
        xml_entity *item = (xml_entity *)dtd.entities.bytes + i;
        if (item->allocation) host_free(h, (void *)item->value, item->allocation);
    }
    host_free(h, dtd.entities.bytes, dtd.entities.capacity);
    if (dtd.status != XXEMUL_STATUS_OK) return dtd.status;
    return valid ? XXEMUL_STATUS_OK : xml_invalid(vm);
}
