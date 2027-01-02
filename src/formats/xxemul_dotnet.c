/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#include "../xxemul_dotnet_internal.h"

#include <xxfclib/formats/executable/dotnet/xx_dotnet_inspect.h>
#include <xxfclib/formats/executable/dotnet/xx_dotnet_reader.h>
#include <xxfclib/io/xx_io.h>
#include <xxfclib/memory/xx_memory.h>
#include <xxbyte/xxbyte_dotnet.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DN_IMAGE_LIMIT ((size_t)256 * 1024 * 1024)
#define DN_METADATA_LIMIT ((size_t)32 * 1024 * 1024)
#define DN_STRING_LIMIT ((size_t)65536)
#define DN_COUNT_LIMIT ((size_t)200000)
#define DN_SIGNATURE_LIMIT ((size_t)65536)
#define DN_ARGUMENT_LIMIT ((size_t)1024)
#define DN_LOCAL_LIMIT ((size_t)65534)
#define DN_NATIVE_ARGUMENT_LIMIT ((size_t)64)
#define DN_DEPTH_LIMIT 100
#define DN_WORK_LIMIT ((size_t)128 * 1024 * 1024)
#define DN_TOKEN(table, rid) (((uint32_t)(table) << 24) | (uint32_t)(rid))

typedef struct dn_loader {
    xxemul_dotnet_program *program;
    xx_dotnet_inspection inspection;
    const xx_dotnet_inspect_cli *cli;
    size_t work;
    xxemul_status status;
    uint8_t *type_visiting;
    uint32_t *field_owners, *method_owners;
} dn_loader;

typedef struct dn_signature_reader {
    dn_loader *loader;
    const uint8_t *data;
    size_t size, position, budget;
} dn_signature_reader;

static int dn_fail(dn_loader *loader, xxemul_status status)
{
    if (loader->status == XXEMUL_STATUS_OK) loader->status = status;
    return 0;
}
static int dn_work(dn_loader *loader, size_t amount)
{
    if (amount > loader->work) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
    loader->work -= amount;
    return 1;
}
static int dn_range(size_t size, size_t offset, size_t amount)
{
    return offset <= size && amount <= size - offset;
}
static char *dn_copy(dn_loader *loader, const char *value, size_t size)
{
    char *copy;
    if (!dn_work(loader, size) || size == SIZE_MAX) return NULL;
    copy = (char *)malloc(size + 1);
    if (!copy) {
        dn_fail(loader, XXEMUL_STATUS_OUT_OF_MEMORY);
        return NULL;
    }
    memcpy(copy, value, size);
    copy[size] = 0;
    return copy;
}
static char *dn_join(dn_loader *loader, const char *a, const char *separator, const char *b)
{
    size_t x = strlen(a), y = strlen(separator), z = strlen(b);
    char *result;
    if (x > DN_SIGNATURE_LIMIT || y > DN_SIGNATURE_LIMIT - x || z > DN_SIGNATURE_LIMIT - x - y) {
        dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        return NULL;
    }
    if (!dn_work(loader, x + y + z)) return NULL;
    result = (char *)malloc(x + y + z + 1);
    if (!result) {
        dn_fail(loader, XXEMUL_STATUS_OUT_OF_MEMORY);
        return NULL;
    }
    memcpy(result, a, x);
    memcpy(result + x, separator, y);
    memcpy(result + x + y, b, z + 1);
    return result;
}

static int dn_compressed(const uint8_t *data, size_t size, size_t *position, uint32_t *value)
{
    uint8_t first;
    uint32_t result;
    size_t pos = *position;
    if (pos >= size) return 0;
    first = data[pos++];
    if (!(first & 0x80)) result = first;
    else if ((first & 0xc0) == 0x80) {
        if (pos >= size) return 0;
        result = ((uint32_t)(first & 0x3f) << 8) | data[pos++];
        if (result < 0x80) return 0;
    } else if ((first & 0xe0) == 0xc0) {
        if (!dn_range(size, pos, 3)) return 0;
        result = ((uint32_t)(first & 0x1f) << 24) | ((uint32_t)data[pos] << 16) | ((uint32_t)data[pos + 1] << 8) | data[pos + 2];
        pos += 3;
        if (result < 0x4000) return 0;
    } else return 0;
    *position = pos;
    *value = result;
    return 1;
}

static uint32_t dn_index(const uint8_t **row, int width)
{
    uint32_t value = width == 4 ? xxemul_dotnet_u32(*row) : xxemul_dotnet_u16(*row);
    *row += width;
    return value;
}
static const uint8_t *dn_row(dn_loader *loader, unsigned table, uint32_t rid)
{
    int64_t offset;
    uint32_t width;
    if (!xx_dotnet_inspect_table_row(&loader->inspection, table, rid, &offset, &width)) {
        dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        return NULL;
    }
    if (offset < 0 || (uint64_t)offset > SIZE_MAX || !dn_range(loader->program->size, (size_t)offset, width) || !dn_work(loader, width)) {
        dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        return NULL;
    }
    return loader->program->data + (size_t)offset;
}
static const char *dn_heap_string_view(dn_loader *loader, uint32_t index, size_t *length)
{
    const xx_dotnet_inspect_cli *cli = loader->cli;
    const uint8_t *data;
    const void *end;
    size_t available;
    if (cli->nStringsOffset < 0 || index >= (uint64_t)cli->nStringsSize) {
        dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        return NULL;
    }
    data = loader->program->data + (size_t)cli->nStringsOffset + index;
    available = (size_t)cli->nStringsSize - index;
    if (available > DN_STRING_LIMIT) available = DN_STRING_LIMIT;
    end = memchr(data, 0, available);
    if (!end) {
        dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        return NULL;
    }
    *length = (size_t)((const uint8_t *)end - data);
    return (const char *)data;
}
static char *dn_heap_string(dn_loader *loader, uint32_t index)
{
    size_t length;
    const char *text = dn_heap_string_view(loader, index, &length);
    return text ? dn_copy(loader, text, length) : NULL;
}
static int dn_blob(dn_loader *loader, uint32_t index, const uint8_t **data, size_t *size)
{
    int64_t offset;
    uint32_t length;
    if (!xx_dotnet_inspect_blob(&loader->inspection, index, &offset, &length) || offset < 0 || (uint64_t)offset > SIZE_MAX ||
        !dn_range(loader->program->size, (size_t)offset, length))
        return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
    *data = loader->program->data + (size_t)offset;
    *size = length;
    return dn_work(loader, 1);
}

static int dn_rva(dn_loader *loader, uint32_t rva, size_t amount, size_t *offset, size_t *available)
{
    const xx_pe_inspection *pe = &loader->inspection.pe;
    size_t i;
    if (rva < pe->nSizeOfHeaders && dn_range(pe->nSizeOfHeaders, rva, amount) && dn_range(loader->program->size, rva, amount)) {
        *offset = rva;
        if (available) *available = pe->nSizeOfHeaders - rva;
        return 1;
    }
    for (i = 0; i < (size_t)pe->nSectionCount; ++i) {
        const xx_pe_inspect_section *section = pe->pSections + i;
        uint64_t delta;
        if (rva < section->nVirtualAddress) continue;
        delta = (uint64_t)rva - section->nVirtualAddress;
        if (delta < section->nSizeOfRawData && amount <= (uint64_t)section->nSizeOfRawData - delta) {
            uint64_t raw = (uint64_t)section->nPointerToRawData + delta;
            if (raw > SIZE_MAX || !dn_range(loader->program->size, (size_t)raw, amount)) break;
            *offset = (size_t)raw;
            if (available) *available = section->nSizeOfRawData - (size_t)delta;
            return 1;
        }
    }
    return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
}

/* Supplement the inspection's metadata view with complete raw-backed PE and
 * stream extents. Virtual zero-fill must never become metadata or IL bytes. */
static int dn_validate_image(dn_loader *loader)
{
    xxemul_dotnet_program *program = loader->program;
    const xx_pe_inspection *pe = &loader->inspection.pe;
    const xx_dotnet_inspect_cli *cli = loader->cli;
    const uint8_t *data = program->data;
    size_t i, j, cor, meta, position, metadata_size;
    uint32_t version_size;
    uint16_t count;
    struct {
        uint32_t offset, size;
        char name[33];
    } streams[32];
    if (!pe->bValid || !cli->bValid || !loader->inspection.bIsNet || pe->nSectionCount < 1 || pe->nSectionCount > 96 || pe->nSizeOfHeaders > program->size ||
        (pe->nMagic != 0x10b && pe->nMagic != 0x20b))
        return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
    program->pointer_size = pe->bIs64 ? 8 : 4;
    for (i = 0; i < (size_t)pe->nSectionCount; ++i) {
        const xx_pe_inspect_section *a = pe->pSections + i;
        if (!dn_range(program->size, a->nPointerToRawData, a->nSizeOfRawData)) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        for (j = 0; j < i; ++j) {
            const xx_pe_inspect_section *b = pe->pSections + j;
            if (a->nSizeOfRawData && b->nSizeOfRawData && (uint64_t)a->nPointerToRawData < (uint64_t)b->nPointerToRawData + b->nSizeOfRawData &&
                (uint64_t)b->nPointerToRawData < (uint64_t)a->nPointerToRawData + a->nSizeOfRawData)
                return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
            if (a->nSizeOfRawData && b->nSizeOfRawData && (uint64_t)a->nVirtualAddress < (uint64_t)b->nVirtualAddress + b->nSizeOfRawData &&
                (uint64_t)b->nVirtualAddress < (uint64_t)a->nVirtualAddress + a->nSizeOfRawData)
                return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        }
    }
    if (pe->pDirSize[14] < 72 || !dn_rva(loader, pe->pDirRVA[14], pe->pDirSize[14], &cor, NULL) || cor != (uint64_t)cli->nCliOffset ||
        xxemul_dotnet_u32(data + cor) < 72 || xxemul_dotnet_u32(data + cor) > pe->pDirSize[14])
        return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
    if (cli->nFlags & 0x10) return dn_fail(loader, XXEMUL_STATUS_UNSUPPORTED_IMAGE);
    /* Pure IL without the 32-bit required or preferred flags is AnyCPU.
     * Keep the PE width for the native bootstrap and P/Invoke bridge. */
    program->managed_pointer_size = program->pointer_size == 4 && (cli->nFlags & 0x20003u) == 1
                                        ? (unsigned)sizeof(void *) : program->pointer_size;
    metadata_size = xxemul_dotnet_u32(data + cor + 12);
    if (metadata_size < 20 || metadata_size > DN_METADATA_LIMIT || !dn_rva(loader, xxemul_dotnet_u32(data + cor + 8), metadata_size, &meta, NULL) ||
        meta != (uint64_t)cli->nMetaOffset || metadata_size != (uint64_t)cli->nMetaSize || xxemul_dotnet_u32(data + meta) != UINT32_C(0x424a5342))
        return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
    version_size = xxemul_dotnet_u32(data + meta + 12);
    if (version_size > 4096 || !dn_range(metadata_size, 16, (size_t)version_size + 4)) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
    position = 16 + ((version_size + 3u) & ~3u);
    if (!dn_range(metadata_size, position, 4)) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
    count = xxemul_dotnet_u16(data + meta + position + 2);
    position += 4;
    if (!count || count > 32) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
    for (i = 0; i < count; ++i) {
        size_t length;
        if (!dn_range(metadata_size, position, 9)) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        streams[i].offset = xxemul_dotnet_u32(data + meta + position);
        streams[i].size = xxemul_dotnet_u32(data + meta + position + 4);
        position += 8;
        for (length = 0; length < 32 && position + length < metadata_size && data[meta + position + length]; ++length) {
        }
        if (!length || length == 32 || position + length >= metadata_size) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        memcpy(streams[i].name, data + meta + position, length);
        streams[i].name[length] = 0;
        position += (length + 4) & ~(size_t)3;
        if (position > metadata_size || !dn_range(metadata_size, streams[i].offset, streams[i].size)) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        for (j = 0; j < i; ++j) {
            if (!strcmp(streams[i].name, streams[j].name) ||
                ((!strcmp(streams[i].name, "#~") || !strcmp(streams[i].name, "#-")) && (!strcmp(streams[j].name, "#~") || !strcmp(streams[j].name, "#-"))))
                return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
            if (streams[i].size && streams[j].size && (uint64_t)streams[i].offset < (uint64_t)streams[j].offset + streams[j].size &&
                (uint64_t)streams[j].offset < (uint64_t)streams[i].offset + streams[i].size)
                return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        }
    }
    for (i = 0; i < count; ++i)
        if (streams[i].size && streams[i].offset < position) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
    if (cli->nTablesOffset < (int64_t)meta || !dn_range(meta + metadata_size, (size_t)cli->nTablesOffset, (size_t)cli->nTablesSize) || cli->nStringsOffset <= 0 ||
        cli->nStringsSize < 1 || cli->nBlobOffset <= 0 || cli->nBlobSize < 1 || data[(size_t)cli->nStringsOffset] || data[(size_t)cli->nBlobOffset] ||
        (cli->nUSSize && data[(size_t)cli->nUSOffset]) || (cli->nGuidSize % 16))
        return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
    program->entry_point_token = cli->nEntryPointToken;
    if (program->entry_point_token &&
        ((program->entry_point_token >> 24) != 6 || !(program->entry_point_token & 0xffffff) || (program->entry_point_token & 0xffffff) > cli->pRows[6]))
        return dn_fail(loader, XXEMUL_STATUS_UNSUPPORTED_IMAGE);
    return 1;
}

/* Table schemas validate every encoded heap/table reference, including rows
 * not otherwise needed by the interpreter. Coded indices use the exact tag
 * sets from ECMA-335 II.24.2.6; reserved tags never alias a real table. */
enum {
    DN_U2 = 1,
    DN_U4,
    DN_STRING,
    DN_GUID,
    DN_BLOB,
    DN_U8
};
#define DT(t) (0x100 + (t))
#define DC(c) (0x200 + (c))
#define DL(t) (0x300 + (t))
typedef struct {
    uint8_t count;
    uint16_t columns[9];
} dn_schema;
static const dn_schema dn_schemas[45] = {{5, {DN_U2, DN_STRING, DN_GUID, DN_GUID, DN_GUID}},
                                         {3, {DC(0), DN_STRING, DN_STRING}},
                                         {6, {DN_U4, DN_STRING, DN_STRING, DC(1), DL(4), DL(6)}},
                                         {1, {DT(4)}},
                                         {3, {DN_U2, DN_STRING, DN_BLOB}},
                                         {1, {DT(6)}},
                                         {6, {DN_U4, DN_U2, DN_U2, DN_STRING, DN_BLOB, DL(8)}},
                                         {1, {DT(8)}},
                                         {3, {DN_U2, DN_U2, DN_STRING}},
                                         {2, {DT(2), DC(1)}},
                                         {3, {DC(2), DN_STRING, DN_BLOB}},
                                         {3, {DN_U2, DC(3), DN_BLOB}},
                                         {3, {DC(4), DC(5), DN_BLOB}},
                                         {2, {DC(6), DN_BLOB}},
                                         {3, {DN_U2, DC(7), DN_BLOB}},
                                         {3, {DN_U2, DN_U4, DT(2)}},
                                         {2, {DN_U4, DT(4)}},
                                         {1, {DN_BLOB}},
                                         {2, {DT(2), DL(20)}},
                                         {1, {DT(20)}},
                                         {3, {DN_U2, DN_STRING, DC(1)}},
                                         {2, {DT(2), DL(23)}},
                                         {1, {DT(23)}},
                                         {3, {DN_U2, DN_STRING, DN_BLOB}},
                                         {3, {DN_U2, DT(6), DC(8)}},
                                         {3, {DT(2), DC(9), DC(9)}},
                                         {1, {DN_STRING}},
                                         {1, {DN_BLOB}},
                                         {4, {DN_U2, DC(10), DN_STRING, DT(26)}},
                                         {2, {DN_U4, DT(4)}},
                                         {2, {DN_U4, DN_U4}},
                                         {1, {DN_U4}},
                                         {9, {DN_U4, DN_U2, DN_U2, DN_U2, DN_U2, DN_U4, DN_BLOB, DN_STRING, DN_STRING}},
                                         {1, {DN_U4}},
                                         {3, {DN_U4, DN_U4, DN_U4}},
                                         {9, {DN_U2, DN_U2, DN_U2, DN_U2, DN_U4, DN_BLOB, DN_STRING, DN_STRING, DN_BLOB}},
                                         {2, {DN_U4, DT(35)}},
                                         {4, {DN_U4, DN_U4, DN_U4, DT(35)}},
                                         {3, {DN_U4, DN_STRING, DN_BLOB}},
                                         {5, {DN_U4, DN_U4, DN_STRING, DN_STRING, DC(11)}},
                                         {4, {DN_U4, DN_U4, DN_STRING, DC(11)}},
                                         {2, {DT(2), DT(2)}},
                                         {4, {DN_U2, DN_U2, DC(12), DN_STRING}},
                                         {2, {DC(9), DN_BLOB}},
                                         {2, {DT(42), DC(1)}}};
static const uint8_t dn_coded_bits[13] = {2, 2, 3, 2, 5, 3, 1, 2, 1, 1, 1, 2, 1};
static const int8_t dn_coded_tables[13][32] = {{0, 26, 35, 1, -1, -1, -1, -1},
                                               {2, 1, 27, -1},
                                               {2, 1, 26, 6, 27, -1, -1, -1},
                                               {4, 8, 23, -1},
                                               {6, 4, 1, 2, 8, 9, 10, 0, 14, 23, 20, 17, 26, 27, 32, 35, 38, 39, 40, 42, 44, 43, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1},
                                               {-1, -1, 6, 10, -1, -1, -1, -1},
                                               {4, 8},
                                               {2, 6, 32, -1},
                                               {20, 23},
                                               {6, 10},
                                               {4, 6},
                                               {38, 35, 39, -1},
                                               {2, 6}};
static unsigned dn_coded_width(const xx_dotnet_inspect_cli *cli, unsigned kind)
{
    unsigned i, tags = 1u << dn_coded_bits[kind];
    for (i = 0; i < tags; ++i) {
        int table = dn_coded_tables[kind][i];
        if (table >= 0 && cli->pRows[table] >= (1u << (16 - dn_coded_bits[kind]))) return 4;
    }
    return 2;
}
static int dn_coded_token(dn_loader *loader, unsigned kind, uint32_t value, uint32_t *token)
{
    unsigned bits = dn_coded_bits[kind], tag = value & ((1u << bits) - 1);
    uint32_t rid = value >> bits;
    int table = dn_coded_tables[kind][tag];
    *token = 0;
    if (!value) return 1;
    if (table < 0 || !rid || rid > loader->cli->pRows[table]) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
    *token = DN_TOKEN(table, rid);
    return 1;
}
static int dn_validate_tables(dn_loader *loader)
{
    const xx_dotnet_inspect_cli *cli = loader->cli;
    int coded_widths[sizeof(dn_coded_bits)] = {0};
    size_t total = 0;
    unsigned table;
    for (table = 0; table < 64; ++table) {
        uint32_t rid;
        if (!cli->pRows[table]) continue;
        if (table >= 45 || cli->pRows[table] > DN_COUNT_LIMIT - total) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        total += cli->pRows[table];
        for (rid = 1; rid <= cli->pRows[table]; ++rid) {
            const uint8_t *row = dn_row(loader, table, rid), *start = row;
            unsigned column;
            if (!row) return 0;
            for (column = 0; column < dn_schemas[table].count; ++column) {
                unsigned spec = dn_schemas[table].columns[column];
                uint32_t value = 0, token;
                if (spec == DN_U2) row += 2;
                else if (spec == DN_U4) row += 4;
                else if (spec == DN_U8) row += 8;
                else if (spec == DN_STRING) {
                    size_t length;
                    value = dn_index(&row, cli->nStringIndexSize);
                    /* Validation needs the bounded view and the same work
                     * charge, but does not keep a copy of the string. */
                    if (!dn_heap_string_view(loader, value, &length) || !dn_work(loader, length)) return 0;
                } else if (spec == DN_GUID) {
                    value = dn_index(&row, cli->nGuidIndexSize);
                    if (value > (uint64_t)cli->nGuidSize / 16) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
                } else if (spec == DN_BLOB) {
                    const uint8_t *blob;
                    size_t size;
                    value = dn_index(&row, cli->nBlobIndexSize);
                    if (!dn_blob(loader, value, &blob, &size)) return 0;
                } else if ((spec & 0xf00) == 0x100 || (spec & 0xf00) == 0x300) {
                    unsigned target = spec & 0xff;
                    if ((spec & 0xf00) == 0x300) {
                        unsigned pointer = target == 4 ? 3 : target == 6 ? 5 : target == 8 ? 7 : target == 20 ? 19 : target == 23 ? 22 : 0;
                        if (pointer && cli->pRows[pointer]) target = pointer;
                    }
                    value = dn_index(&row, cli->pIndexSize[target]);
                    if (value > cli->pRows[target] + ((spec & 0xf00) == 0x300 ? 1u : 0u)) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
                    if ((spec & 0xf00) == 0x300 && !value) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
                } else if ((spec & 0xf00) == 0x200) {
                    unsigned kind = spec & 0xff;
                    if (!coded_widths[kind]) coded_widths[kind] = (int)dn_coded_width(cli, kind);
                    value = dn_index(&row, coded_widths[kind]);
                    if (!dn_coded_token(loader, kind, value, &token)) return 0;
                }
            }
            if ((size_t)(row - start) != (size_t)cli->pElementSize[table]) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        }
    }
    return 1;
}

/* Unoptimized #- lists index Ptr rows, while tokens always identify actual
 * definitions. Each admitted pointer table must be a complete permutation. */
static int dn_validate_pointers(dn_loader *loader)
{
    static const unsigned pointers[] = {3, 5, 7, 19, 22}, targets[] = {4, 6, 8, 20, 23};
    const xx_dotnet_inspect_cli *cli = loader->cli;
    unsigned i;
    for (i = 0; i < sizeof(pointers) / sizeof(pointers[0]); ++i) {
        uint32_t count = cli->pRows[pointers[i]], rid;
        uint8_t *seen;
        if (!count) continue;
        if (count != cli->pRows[targets[i]] || !dn_work(loader, count)) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        seen = (uint8_t *)calloc(count, 1);
        if (!seen) return dn_fail(loader, XXEMUL_STATUS_OUT_OF_MEMORY);
        for (rid = 1; rid <= count; ++rid) {
            const uint8_t *row = dn_row(loader, pointers[i], rid);
            uint32_t target;
            if (!row) {
                free(seen);
                return 0;
            }
            target = dn_index(&row, cli->pIndexSize[targets[i]]);
            if (!target || target > count || seen[target - 1]) {
                free(seen);
                return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
            }
            seen[target - 1] = 1;
        }
        free(seen);
    }
    return 1;
}
#undef DT
#undef DC
#undef DL

static void dn_type_free(xxemul_dotnet_type *type)
{
    size_t i;
    for (i = 0; i < type->argument_count; ++i) dn_type_free(type->arguments + i);
    free(type->arguments);
    free(type->name);
    memset(type, 0, sizeof(*type));
}

static int dn_type_arguments(dn_loader *loader, xxemul_dotnet_type *type, uint32_t count)
{
    if (!dn_work(loader, count * sizeof(*type->arguments))) return 0;
    type->arguments = calloc(count, sizeof(*type->arguments));
    if (!type->arguments) return dn_fail(loader, XXEMUL_STATUS_OUT_OF_MEMORY);
    type->argument_count = (uint16_t)count;
    return 1;
}
static void dn_signature_free(xxemul_dotnet_signature *signature)
{
    size_t i;
    dn_type_free(&signature->return_type);
    if (signature->parameters)
        for (i = 0; i < signature->parameter_count; ++i) dn_type_free(signature->parameters + i);
    free(signature->parameters);
    memset(signature, 0, sizeof(*signature));
}
static int dn_sig_byte(dn_signature_reader *reader, uint8_t *value)
{
    if (!reader->budget || reader->position >= reader->size) return dn_fail(reader->loader, XXEMUL_STATUS_INVALID_IMAGE);
    --reader->budget;
    *value = reader->data[reader->position++];
    return 1;
}
static int dn_sig_uint(dn_signature_reader *reader, uint32_t *value)
{
    if (!reader->budget || !dn_compressed(reader->data, reader->size, &reader->position, value)) return dn_fail(reader->loader, XXEMUL_STATUS_INVALID_IMAGE);
    --reader->budget;
    return 1;
}
static int dn_sig_signed(dn_signature_reader *reader)
{
    uint8_t first;
    uint32_t encoded, bits;
    int32_t value;
    if (!dn_sig_byte(reader, &first)) return 0;
    if (!(first & 0x80)) {
        encoded = first;
        bits = 7;
    } else if ((first & 0xc0) == 0x80) {
        uint8_t last;
        if (!dn_sig_byte(reader, &last)) return 0;
        encoded = ((uint32_t)(first & 0x3f) << 8) | last;
        bits = 14;
    } else if ((first & 0xe0) == 0xc0) {
        uint8_t a, b, c;
        if (!dn_sig_byte(reader, &a) || !dn_sig_byte(reader, &b) || !dn_sig_byte(reader, &c)) return 0;
        encoded = ((uint32_t)(first & 31) << 24) | ((uint32_t)a << 16) | ((uint32_t)b << 8) | c;
        bits = 29;
    } else return dn_fail(reader->loader, XXEMUL_STATUS_INVALID_IMAGE);
    value = (int32_t)(encoded >> 1);
    if (encoded & 1) value -= (int32_t)(UINT32_C(1) << (bits - 1));
    if ((bits == 14 && value >= -64 && value <= 63) || (bits == 29 && value >= -8192 && value <= 8191)) return dn_fail(reader->loader, XXEMUL_STATUS_INVALID_IMAGE);
    return 1;
}
static const char *dn_resolve_type_name(dn_loader *loader, uint32_t token, unsigned depth);
static int dn_parse_type(dn_signature_reader *reader, xxemul_dotnet_type *type, unsigned depth, int allow_void);
static int dn_parse_signature(dn_signature_reader *reader, xxemul_dotnet_signature *signature, unsigned depth);

static const char *dn_primitive_name(uint8_t kind)
{
    switch (kind) {
        case 0x01: return "System.Void";
        case 0x02: return "System.Boolean";
        case 0x03: return "System.Char";
        case 0x04: return "System.SByte";
        case 0x05: return "System.Byte";
        case 0x06: return "System.Int16";
        case 0x07: return "System.UInt16";
        case 0x08: return "System.Int32";
        case 0x09: return "System.UInt32";
        case 0x0a: return "System.Int64";
        case 0x0b: return "System.UInt64";
        case 0x0c: return "System.Single";
        case 0x0d: return "System.Double";
        case 0x0e: return "System.String";
        case 0x16: return "System.TypedReference";
        case 0x18: return "System.IntPtr";
        case 0x19: return "System.UIntPtr";
        case 0x1c: return "System.Object";
        default: return NULL;
    }
}

/* These BCL enums and runtime handles have defined scalar representations.
 * Do not turn arbitrary value types into executable scalar signatures. */
static uint8_t dn_framework_scalar(dn_loader *loader, uint32_t token, const char *name)
{
    static const char *const handles[] = {"System.RuntimeTypeHandle", "System.RuntimeFieldHandle", "System.RuntimeMethodHandle"};
    xxemul_dotnet_program *program = loader->program;
    uint32_t scope = token;
    size_t depth, i, assembly_size;
    const uint8_t *row;
    const char *assembly;
    int trusted;
    if ((token >> 24) != 1) return 0;
    for (depth = 0; depth <= DN_DEPTH_LIMIT && (scope >> 24) == 1; ++depth) {
        uint32_t rid = scope & 0xffffff;
        if (!rid || rid > program->type_ref_count) return 0;
        scope = program->types[program->type_def_count + rid - 1].resolution_scope;
    }
    if ((scope >> 24) != 35) return 0;
    row = dn_row(loader, 35, scope & 0xffffff);
    if (!row) return 0;
    row += 12 + loader->cli->nBlobIndexSize;
    assembly = dn_heap_string_view(loader, dn_index(&row, loader->cli->nStringIndexSize), &assembly_size);
    if (!assembly || !dn_work(loader, assembly_size)) return 0;
    if (!strcmp(name, "System.Numerics.BigInteger") &&
        (!strcmp(assembly, "System.Numerics") || !strcmp(assembly, "System.Runtime.Numerics"))) return 17;
    if (!strcmp(assembly, "Microsoft.CSharp") &&
        (!strcmp(name, "Microsoft.CSharp.RuntimeBinder.CSharpArgumentInfoFlags") ||
         !strcmp(name, "Microsoft.CSharp.RuntimeBinder.CSharpBinderFlags"))) return 8;
    /* The facades of other framework versions name the same enumerations. */
    if (!strncmp(assembly, "System", 6) || !strcmp(assembly, "mscorlib") || !strcmp(assembly, "netstandard")) {
        const xxemul_dotnet_class *enumeration = xxemul_dotnet_library_enum(name);
        if (enumeration) return enumeration->enum_kind;
    }
    trusted = !strcmp(assembly, "mscorlib") || !strcmp(assembly, "System") || !strcmp(assembly, "System.Private.CoreLib") || !strcmp(assembly, "System.Runtime") ||
              !strcmp(assembly, "netstandard") || !strcmp(assembly, "System.IO") || !strcmp(assembly, "System.IO.Compression") ||
              !strcmp(assembly, "System.Reflection") || !strcmp(assembly, "System.Text.RegularExpressions");
    if (!trusted) return 0;
    for (i = 0; i < sizeof(handles) / sizeof(handles[0]); ++i)
        if (!strcmp(name, handles[i])) return 24;
    if (xxemul_dotnet_is_core_assembly(assembly) && xxemul_dotnet_framework_struct(name)) return 17;
    return 0;
}

static unsigned dn_reference_arity(const char *name)
{
    unsigned arity = 0;
    for (; *name; ++name) {
        const char *end;
        unsigned count = 0;
        if (*name != '`') continue;
        for (end = name + 1; *end >= '0' && *end <= '9'; ++end) {
            if (count > DN_ARGUMENT_LIMIT) return (unsigned)DN_ARGUMENT_LIMIT + 1;
            count = count * 10 + (unsigned)(*end - '0');
        }
        /* Nested TypeRefs carry the parameters of their enclosing types. */
        if (!*end || *end == '+') arity += count;
        if (arity > DN_ARGUMENT_LIMIT) return (unsigned)DN_ARGUMENT_LIMIT + 1;
    }
    return arity;
}

static int dn_parse_type(dn_signature_reader *reader, xxemul_dotnet_type *type, unsigned depth, int allow_void)
{
    dn_loader *loader = reader->loader;
    uint8_t kind;
    uint32_t value, token;
    const char *primitive;
    xxemul_dotnet_type child;
    memset(type, 0, sizeof(*type));
    memset(&child, 0, sizeof(child));
    if (depth > DN_DEPTH_LIMIT || !dn_sig_byte(reader, &kind)) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
    type->element_type = kind;
    type->supported = 1;
    primitive = dn_primitive_name(kind);
    if (primitive) {
        if (kind == 1 && !allow_void) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        if (kind == 0x16) type->supported = 0;
        type->name = dn_copy(loader, primitive, strlen(primitive));
    } else if (kind == 0x11 || kind == 0x12) {
        const char *name;
        if (!dn_sig_uint(reader, &value) || !dn_coded_token(loader, 1, value, &token) || !token) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        name = dn_resolve_type_name(loader, token, depth + 1);
        if (!name) return 0;
        type->token = token;
        type->supported = kind == 0x12;
        if ((token >> 24) == 27) {
            const xxemul_dotnet_type *spec = &loader->program->type_specs[(token & 0x00ffffff) - 1];
            type->open = spec->open;
            type->supported = spec->supported;
        }
        if (kind == 0x11) {
            uint8_t scalar = (token >> 24) == 2 ? loader->program->types[(token & 0x00ffffff) - 1].enum_kind
                                                : dn_framework_scalar(loader, token, name);
            if (scalar) {
                type->element_type = scalar;
                type->supported = 1;
            }
            if ((token >> 24) == 2) {
                const xxemul_dotnet_class *defined = &loader->program->types[(token & 0x00ffffff) - 1];
                if (defined->is_value_type && !defined->is_generic && (defined->flags & 0x18) != 0x10)
                    type->supported = 1;
            }
            if (loader->status != XXEMUL_STATUS_OK) return 0;
        }
        type->name = dn_copy(loader, name, strlen(name));
    } else if (kind == 0x0f || kind == 0x10 || kind == 0x1d || kind == 0x45 || kind == 0x1f || kind == 0x20) {
        const char *suffix = kind == 0x0f ? "*" : kind == 0x10 ? "&" : kind == 0x1d ? "[]" : "";
        const char *modifier = NULL;
        if (kind == 0x1f || kind == 0x20) {
            if (!dn_sig_uint(reader, &value) || !dn_coded_token(loader, 1, value, &token) || !token) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
            modifier = dn_resolve_type_name(loader, token, depth + 1);
            if (!modifier) return 0;
        }
        if (!dn_parse_type(reader, &child, depth + 1, kind == 0x0f ? 1 : kind == 0x1d || kind == 0x10 || kind == 0x45 ? 0 : allow_void))
            goto invalid_child;
        /* Managed objects do not move. A converted pointer also keeps
         * its backing object live until the declaring frame returns. */
        if (kind == 0x45) {
            *type = child;
            return 1;
        }
        if (modifier && (!strcmp(modifier, "System.Runtime.CompilerServices.IsVolatile") ||
            (child.element_type == 0x10 && (!strcmp(modifier, "System.Runtime.InteropServices.InAttribute") ||
             !strcmp(modifier, "System.Runtime.CompilerServices.IsReadOnlyAttribute"))))) {
            *type = child;
            return 1;
        }
        type->token = child.token;
        type->array_element_type = child.element_type;
        /* SZARRAY (0x1d) and BYREF (0x10, a managed pointer the VM supports via
         * ldloca/ldarga + ldind/stind) of a supported, non-void element. */
        type->supported = (kind == 0x1d || kind == 0x10) && child.supported && child.element_type != 1;
        if (kind == 0x0f && child.supported && (child.element_type <= 13 || child.element_type == 15 ||
            child.element_type == 24 || child.element_type == 25)) type->supported = 1;
        type->name = dn_join(loader, child.name, suffix, "");
        type->open = child.open;
        if (type->supported) {
            if (!dn_type_arguments(loader, type, 1)) goto invalid_child;
            *type->arguments = child;
        } else dn_type_free(&child);
    } else if (kind == 0x13 || kind == 0x1e) {
        char name[32];
        if (!dn_sig_uint(reader, &value) || value >= DN_ARGUMENT_LIMIT)
            return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        snprintf(name, sizeof(name), kind == 0x13 ? "!%u" : "!!%u", value);
        type->name = dn_copy(loader, name, strlen(name));
        type->token = value;
        type->open = 1;
    } else if (kind == 0x14) {
        uint32_t rank, count, i;
        char shape[35];
        if (!dn_parse_type(reader, &child, depth + 1, 0) || !dn_sig_uint(reader, &rank) || !rank || rank > 32 || !dn_sig_uint(reader, &count) || count > rank)
            goto invalid_child;
        for (i = 0; i < count; ++i)
            if (!dn_sig_uint(reader, &value)) goto invalid_child;
        if (!dn_sig_uint(reader, &count) || count > rank) goto invalid_child;
        for (i = 0; i < count; ++i)
            if (!dn_sig_signed(reader)) goto invalid_child;
        shape[0] = '[';
        if (rank == 1) {
            shape[1] = '*';
            shape[2] = ']';
            shape[3] = 0;
        } else {
            for (i = 1; i < rank; ++i) shape[i] = ',';
            shape[rank] = ']';
            shape[rank + 1] = 0;
        }
        type->name = dn_join(loader, child.name, shape, "");
        type->supported = child.supported && child.element_type != 1;
        type->array_element_type = child.element_type;
        type->token = child.token;
        type->open = child.open;
        if (!dn_type_arguments(loader, type, 1)) goto invalid_child;
        *type->arguments = child;
    } else if (kind == 0x15) {
        uint8_t base_kind;
        uint32_t count, i;
        const char *name;
        char *rendered;
        if (!dn_sig_byte(reader, &base_kind) || (base_kind != 0x11 && base_kind != 0x12) || !dn_sig_uint(reader, &value) || !dn_coded_token(loader, 1, value, &token) ||
            !token || (token >> 24) == 27 || !dn_sig_uint(reader, &count) || !count || count > DN_ARGUMENT_LIMIT)
            return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        if ((token >> 24) == 2 && loader->program->types[(token & 0x00ffffff) - 1].is_generic != count)
            return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        name = dn_resolve_type_name(loader, token, depth + 1);
        if (!name) return 0;
        if ((token >> 24) == 1) {
            unsigned arity = dn_reference_arity(name);
            if (arity && arity != count) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        }
        if (!dn_type_arguments(loader, type, count)) return 0;
        rendered = dn_join(loader, name, "<", "");
        if (!rendered) return 0;
        for (i = 0; i < count; ++i) {
            xxemul_dotnet_type *argument = type->arguments + i;
            char *next;
            if (!dn_parse_type(reader, argument, depth + 1, 0)) {
                free(rendered);
                return 0;
            }
            if (!argument->supported || argument->element_type == 0x10) type->supported = 0;
            if (argument->open) type->open = 1;
            next = dn_join(loader, rendered, i ? "," : "", argument->name);
            free(rendered);
            rendered = next;
            if (!rendered) return 0;
        }
        type->name = dn_join(loader, rendered, ">", "");
        free(rendered);
        type->token = token;
        type->element_type = base_kind;
    } else if (kind == 0x1b) {
        xxemul_dotnet_signature signature;
        memset(&signature, 0, sizeof(signature));
        if (!dn_parse_signature(reader, &signature, depth + 1)) {
            dn_signature_free(&signature);
            return 0;
        }
        dn_signature_free(&signature);
        type->name = dn_copy(loader, "methodptr", 9);
        type->supported = 0;
    } else return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
    return type->name != NULL;
invalid_child:
    dn_type_free(&child);
    return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
}

static int dn_signature_slot_supported(const xxemul_dotnet_type *type)
{
    /* Framework structs have zero-initialized storage for boxing. They do
     * not yet provide the value representation required at call boundaries. */
    return type->supported && (type->element_type != 17 || (type->token >> 24) != 1 ||
                               (type->argument_count && xxemul_dotnet_framework_generic_struct(type->name)) ||
                               !strcmp(type->name, "System.DateTime") || !strcmp(type->name, "System.TimeSpan") ||
                               !strcmp(type->name, "System.ValueTuple") || !strcmp(type->name, "System.Decimal") ||
                               !strcmp(type->name, "System.Guid") || !strcmp(type->name, "System.Numerics.BigInteger") ||
                               !strcmp(type->name, "System.Runtime.CompilerServices.TaskAwaiter") ||
                               !strcmp(type->name, "System.Runtime.CompilerServices.AsyncTaskMethodBuilder") ||
                               !strcmp(type->name, "System.Threading.Tasks.ParallelLoopResult"));
}

static int dn_check_variables(dn_loader *loader, const xxemul_dotnet_type *type, size_t type_arity, size_t method_arity, unsigned depth)
{
    size_t i;
    if (!type->open) return 1;
    if (depth > DN_DEPTH_LIMIT || !dn_work(loader, 1)) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
    if (type->element_type == 0x13 || type->element_type == 0x1e) {
        size_t arity = type->element_type == 0x13 ? type_arity : method_arity;
        return type->token < arity || dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
    }
    if (!type->argument_count && (type->element_type == 17 || type->element_type == 18) && (type->token >> 24) == 27)
        return dn_check_variables(loader, &loader->program->type_specs[(type->token & 0x00ffffff) - 1], type_arity, method_arity, depth + 1);
    for (i = 0; i < type->argument_count; ++i)
        if (!dn_check_variables(loader, type->arguments + i, type_arity, method_arity, depth + 1)) return 0;
    return 1;
}

static int dn_parse_signature(dn_signature_reader *reader, xxemul_dotnet_signature *signature, unsigned depth)
{
    dn_loader *loader = reader->loader;
    uint8_t flags;
    uint32_t count, generic_count = 0;
    size_t i;
    if (depth > DN_DEPTH_LIMIT || !dn_sig_byte(reader, &flags)) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
    if ((flags & 0x80) || ((flags & 0x0f) > 5 && (flags & 0x0f) != 9 && (flags & 0x0f) != 11) || ((flags & 0x40) && !(flags & 0x20)))
        return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
    signature->has_this = (flags & 0x20) != 0;
    signature->explicit_this = (flags & 0x40) != 0;
    signature->generic = (flags & 0x10) != 0;
    signature->vararg = (flags & 0x0f) == 5;
    signature->supported = !(flags & 0x4f);
    if (signature->generic && (!dn_sig_uint(reader, &generic_count) || !generic_count || generic_count > DN_ARGUMENT_LIMIT))
        return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
    signature->generic = (int)generic_count;
    if (!dn_sig_uint(reader, &count) || count > DN_ARGUMENT_LIMIT) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
    signature->parameter_count = count;
    if (count) {
        signature->parameters = (xxemul_dotnet_type *)calloc(count, sizeof(*signature->parameters));
        if (!signature->parameters) return dn_fail(loader, XXEMUL_STATUS_OUT_OF_MEMORY);
    }
    if (!dn_parse_type(reader, &signature->return_type, depth + 1, 1)) return 0;
    if (!dn_signature_slot_supported(&signature->return_type)) signature->supported = 0;
    for (i = 0; i < count; ++i) {
        if (reader->position < reader->size && reader->data[reader->position] == 0x41) {
            if (!signature->vararg) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
            ++reader->position;
            signature->supported = 0;
        }
        if (!dn_parse_type(reader, signature->parameters + i, depth + 1, 0)) return 0;
        if (!dn_signature_slot_supported(signature->parameters + i)) signature->supported = 0;
    }
    return 1;
}

static size_t dn_type_index(const xxemul_dotnet_program *program, uint32_t token)
{
    uint32_t rid = token & 0xffffff;
    if (!rid) return SIZE_MAX;
    switch (token >> 24) {
        case 2: return rid <= program->type_def_count ? rid - 1 : SIZE_MAX;
        case 1: return rid <= program->type_ref_count ? program->type_def_count + rid - 1 : SIZE_MAX;
        case 27: return rid <= program->type_spec_count ? program->type_def_count + program->type_ref_count + rid - 1 : SIZE_MAX;
        default: return SIZE_MAX;
    }
}

static const char *dn_resolve_type_name(dn_loader *loader, uint32_t token, unsigned depth)
{
    xxemul_dotnet_program *program = loader->program;
    size_t index = dn_type_index(program, token);
    xxemul_dotnet_class *type;
    if (index == SIZE_MAX || depth > DN_DEPTH_LIMIT) {
        dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        return NULL;
    }
    type = program->types + index;
    if (type->name) return type->name;
    if (loader->type_visiting[index]) {
        dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        return NULL;
    }
    loader->type_visiting[index] = 1;
    if ((token >> 24) == 27) {
        const uint8_t *row = dn_row(loader, 27, token & 0xffffff), *blob;
        size_t size;
        uint32_t blob_index;
        dn_signature_reader reader;
        xxemul_dotnet_type *signature_type = &program->type_specs[(token & 0x00ffffff) - 1];
        if (!row) return NULL;
        blob_index = dn_index(&row, loader->cli->nBlobIndexSize);
        if (!dn_blob(loader, blob_index, &blob, &size) || !size || size > DN_SIGNATURE_LIMIT) return NULL;
        reader.loader = loader;
        reader.data = blob;
        reader.size = size;
        reader.position = 0;
        reader.budget = DN_SIGNATURE_LIMIT;
        if (!dn_parse_type(&reader, signature_type, depth + 1, 0) || reader.position != size) {
            dn_type_free(signature_type);
            dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
            return NULL;
        }
        type->name = signature_type->name;
    } else {
        unsigned table = token >> 24;
        const uint8_t *row = dn_row(loader, table, token & 0xffffff);
        uint32_t name_index, namespace_index;
        char *name, *ns;
        if (!row) return NULL;
        row += table == 2 ? 4 : loader->cli->nResolutionScopeSize;
        name_index = dn_index(&row, loader->cli->nStringIndexSize);
        namespace_index = dn_index(&row, loader->cli->nStringIndexSize);
        name = dn_heap_string(loader, name_index);
        ns = dn_heap_string(loader, namespace_index);
        if (!name || !ns || !*name) {
            free(name);
            free(ns);
            dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
            return NULL;
        }
        if (type->resolution_scope && (type->resolution_scope >> 24) == 1) {
            const char *outer = dn_resolve_type_name(loader, type->resolution_scope, depth + 1);
            if (outer) type->name = dn_join(loader, outer, "+", name);
        } else if (table == 2 && type->resolution_scope) {
            const char *outer = dn_resolve_type_name(loader, type->resolution_scope, depth + 1);
            if (outer) type->name = dn_join(loader, outer, "+", name);
        } else type->name = dn_join(loader, ns, *ns ? "." : "", name);
        free(name);
        free(ns);
    }
    loader->type_visiting[index] = 0;
    return type->name;
}

static int dn_load_types(dn_loader *loader)
{
    xxemul_dotnet_program *program = loader->program;
    const xx_dotnet_inspect_cli *cli = loader->cli;
    uint32_t rid;
    size_t i;
    program->type_def_count = cli->pRows[2];
    program->type_ref_count = cli->pRows[1];
    program->type_spec_count = cli->pRows[27];
    program->type_count = program->type_def_count + program->type_ref_count + program->type_spec_count;
    if (!program->type_def_count || program->type_count > DN_COUNT_LIMIT) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
    program->types = (xxemul_dotnet_class *)calloc(program->type_count, sizeof(*program->types));
    if (program->type_spec_count) {
        program->type_specs = calloc(program->type_spec_count, sizeof(*program->type_specs));
        if (!program->type_specs) return dn_fail(loader, XXEMUL_STATUS_OUT_OF_MEMORY);
    }
    loader->type_visiting = (uint8_t *)calloc(program->type_count, 1);
    if (!program->types || !loader->type_visiting) return dn_fail(loader, XXEMUL_STATUS_OUT_OF_MEMORY);
    for (rid = 1; rid <= program->type_def_count; ++rid) {
        xxemul_dotnet_class *type = program->types + rid - 1;
        const uint8_t *row = dn_row(loader, 2, rid);
        uint32_t extends;
        if (!row) return 0;
        type->token = DN_TOKEN(2, rid);
        type->flags = xxemul_dotnet_u32(row);
        row += 4 + 2 * cli->nStringIndexSize;
        extends = dn_index(&row, cli->nTypeDefOrRefSize);
        if (!dn_coded_token(loader, 1, extends, &type->extends_token)) return 0;
        type->field_begin = dn_index(&row, cli->nFieldListSize);
        type->method_begin = dn_index(&row, cli->nMethodListSize);
        if (rid > 1) {
            xxemul_dotnet_class *previous = type - 1;
            if (type->field_begin < previous->field_begin || type->method_begin < previous->method_begin) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
            previous->field_end = type->field_begin;
            previous->method_end = type->method_begin;
        } else if (type->field_begin != 1 || type->method_begin != 1) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
    }
    program->types[program->type_def_count - 1].field_end = cli->pRows[cli->pRows[3] ? 3 : 4] + 1;
    program->types[program->type_def_count - 1].method_end = cli->pRows[cli->pRows[5] ? 5 : 6] + 1;
    for (rid = 1; rid <= program->type_ref_count; ++rid) {
        xxemul_dotnet_class *type = program->types + program->type_def_count + rid - 1;
        const uint8_t *row = dn_row(loader, 1, rid);
        if (!row) return 0;
        type->token = DN_TOKEN(1, rid);
        if (!dn_coded_token(loader, 0, dn_index(&row, cli->nResolutionScopeSize), &type->resolution_scope)) return 0;
    }
    for (rid = 1; rid <= program->type_spec_count; ++rid) program->types[program->type_def_count + program->type_ref_count + rid - 1].token = DN_TOKEN(27, rid);
    for (rid = 1; rid <= cli->pRows[41]; ++rid) {
        const uint8_t *row = dn_row(loader, 41, rid);
        uint32_t nested, outer;
        if (!row) return 0;
        nested = dn_index(&row, cli->pIndexSize[2]);
        outer = dn_index(&row, cli->pIndexSize[2]);
        if (!nested || !outer || nested == outer || program->types[nested - 1].resolution_scope) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        program->types[nested - 1].resolution_scope = DN_TOKEN(2, outer);
    }
    for (rid = 1; rid <= cli->pRows[42]; ++rid) {
        const uint8_t *row = dn_row(loader, 42, rid);
        uint32_t owner;
        if (!row) return 0;
        row += 4;
        if (!dn_coded_token(loader, 12, dn_index(&row, (int)dn_coded_width(cli, 12)), &owner) || !owner) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        if ((owner >> 24) == 2 && ++program->types[(owner & 0xffffff) - 1].is_generic > DN_ARGUMENT_LIMIT)
            return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
    }
    if (cli->pRows[9] > DN_COUNT_LIMIT || cli->pRows[25] > DN_COUNT_LIMIT)
        return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
    if (cli->pRows[9]) {
        program->interfaces = calloc(cli->pRows[9], sizeof(*program->interfaces));
        if (!program->interfaces) return dn_fail(loader, XXEMUL_STATUS_OUT_OF_MEMORY);
    }
    if (cli->pRows[25]) {
        program->method_impls = calloc(cli->pRows[25], sizeof(*program->method_impls));
        if (!program->method_impls) return dn_fail(loader, XXEMUL_STATUS_OUT_OF_MEMORY);
    }
    for (rid = cli->pRows[9]; rid; --rid) {
        const uint8_t *row = dn_row(loader, 9, rid);
        xxemul_dotnet_interface_impl *edge = &program->interfaces[rid - 1];
        uint32_t owner;
        if (!row) return 0;
        owner = dn_index(&row, cli->pIndexSize[2]);
        if (!owner || owner > program->type_def_count ||
            !dn_coded_token(loader, 1, dn_index(&row, cli->nTypeDefOrRefSize), &edge->interface_token) || !edge->interface_token)
            return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        edge->next = program->types[owner - 1].first_interface;
        program->types[owner - 1].first_interface = rid;
    }
    for (rid = cli->pRows[25]; rid; --rid) {
        const uint8_t *row = dn_row(loader, 25, rid);
        xxemul_dotnet_method_impl *impl = &program->method_impls[rid - 1];
        uint32_t owner;
        if (!row) return 0;
        owner = dn_index(&row, cli->pIndexSize[2]);
        if (!owner || owner > program->type_def_count ||
            !dn_coded_token(loader, 9, dn_index(&row, cli->nMethodDefOrRefSize), &impl->body_token) || !impl->body_token ||
            !dn_coded_token(loader, 9, dn_index(&row, cli->nMethodDefOrRefSize), &impl->declaration_token) || !impl->declaration_token)
            return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        impl->next = program->types[owner - 1].first_method_impl;
        program->types[owner - 1].first_method_impl = rid;
    }
    for (i = 0; i < program->type_def_count + program->type_ref_count; ++i)
        if (!dn_resolve_type_name(loader, program->types[i].token, 0)) return 0;
    for (i = 0; i < program->type_def_count; ++i) {
        const char *parent = xxemul_dotnet_type_name(program, program->types[i].extends_token);
        program->types[i].is_value_type = (uint8_t)(parent && !strcmp(parent, "System.ValueType"));
    }
    return 1;
}

static size_t dn_base_definition(dn_loader *loader, size_t index)
{
    const xxemul_dotnet_program *program = loader->program;
    uint32_t token = program->types[index].extends_token;
    unsigned depth = 0;
    while ((token >> 24) == 27) {
        const xxemul_dotnet_type *type = &program->type_specs[(token & 0x00ffffff) - 1];
        if (++depth > DN_DEPTH_LIMIT || (type->element_type != 0x11 && type->element_type != 0x12)) {
            dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
            return SIZE_MAX;
        }
        token = type->token;
    }
    return (token >> 24) == 2 ? (token & 0x00ffffff) - 1 : SIZE_MAX;
}

static int dn_load_type_specs(dn_loader *loader)
{
    const xxemul_dotnet_program *program = loader->program;
    uint32_t rid;
    size_t i;
    /* A signature can contain a user enum or struct whose storage kind is
     * only known after the definitions and their field ownership are read. */
    for (rid = 1; rid <= program->type_spec_count; ++rid)
        if (!dn_resolve_type_name(loader, DN_TOKEN(27, rid), 0)) return 0;
    /* A local cycle can pass through instantiations such as A<T> : B<T>.
     * Follow definitions so changing type arguments cannot mask the cycle. */
    memset(loader->type_visiting, 0, program->type_count);
    for (i = 0; i < program->type_def_count; ++i) {
        size_t current = i;
        uint32_t base = program->types[i].extends_token;
        if ((base >> 24) == 27 &&
            !dn_check_variables(loader, &program->type_specs[(base & 0x00ffffff) - 1], program->types[i].is_generic, 0, 0)) return 0;
        while (current != SIZE_MAX && !loader->type_visiting[current]) {
            loader->type_visiting[current] = 1;
            current = dn_base_definition(loader, current);
        }
        if (current != SIZE_MAX && loader->type_visiting[current] == 1) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        current = i;
        while (current != SIZE_MAX && loader->type_visiting[current] == 1) {
            loader->type_visiting[current] = 2;
            current = dn_base_definition(loader, current);
        }
    }
    return loader->status == XXEMUL_STATUS_OK;
}

static int dn_class_name_order(const void *left, const void *right)
{
    const xxemul_dotnet_class *a = *(const xxemul_dotnet_class *const *)left;
    const xxemul_dotnet_class *b = *(const xxemul_dotnet_class *const *)right;
    int order = strcmp(a->name, b->name);
    /* With duplicate names the earlier metadata row wins. */
    return order ? order : a < b ? -1 : a != b;
}

static void dn_index_class_names(xxemul_dotnet_program *program)
{
    size_t i;
    program->types_by_name = malloc(program->type_count * sizeof(*program->types_by_name));
    if (!program->types_by_name) return;
    for (i = 0; i < program->type_count; ++i) program->types_by_name[i] = &program->types[i];
    qsort(program->types_by_name, program->type_count, sizeof(*program->types_by_name), dn_class_name_order);
}

static int dn_load_member_owners(dn_loader *loader)
{
    const xx_dotnet_inspect_cli *cli = loader->cli;
    xxemul_dotnet_program *program = loader->program;
    unsigned kind;
    program->indirect_member_lists = cli->pRows[3] || cli->pRows[5];
    if (!dn_work(loader, ((size_t)cli->pRows[4] + cli->pRows[6]) * sizeof(uint32_t))) return 0;
    loader->field_owners = (uint32_t *)calloc(cli->pRows[4] ? cli->pRows[4] : 1, sizeof(uint32_t));
    loader->method_owners = (uint32_t *)calloc(cli->pRows[6] ? cli->pRows[6] : 1, sizeof(uint32_t));
    if (!loader->field_owners || !loader->method_owners) return dn_fail(loader, XXEMUL_STATUS_OUT_OF_MEMORY);
    for (kind = 0; kind < 2; ++kind) {
        unsigned target = kind ? 6 : 4, pointer = kind ? 5 : 3;
        size_t owner;
        uint32_t count = cli->pRows[cli->pRows[pointer] ? pointer : target], *owners = kind ? loader->method_owners : loader->field_owners;
        for (owner = 0; owner < program->type_def_count; ++owner) {
            const xxemul_dotnet_class *type = program->types + owner;
            uint32_t first = kind ? type->method_begin : type->field_begin, end = kind ? type->method_end : type->field_end, index;
            if (!first || first > end || end > count + 1) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
            for (index = first; index < end; ++index) {
                uint32_t actual = index;
                if (cli->pRows[pointer]) {
                    const uint8_t *row = dn_row(loader, pointer, index);
                    if (!row) return 0;
                    actual = dn_index(&row, cli->pIndexSize[target]);
                }
                if (!actual || actual > cli->pRows[target] || owners[actual - 1]) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
                owners[actual - 1] = type->token;
            }
        }
    }
    return 1;
}

static int dn_load_enum_kinds(dn_loader *loader)
{
    xxemul_dotnet_program *program = loader->program;
    const xx_dotnet_inspect_cli *cli = loader->cli;
    uint32_t rid;
    for (rid = 1; rid <= cli->pRows[4]; ++rid) {
        uint32_t owner = loader->field_owners[rid - 1] & 0x00ffffff;
        xxemul_dotnet_class *type;
        const char *parent, *name;
        const uint8_t *row, *blob;
        size_t size;
        if (!owner || owner > program->type_def_count) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        type = &program->types[owner - 1];
        parent = xxemul_dotnet_type_name(program, type->extends_token);
        if (!parent || strcmp(parent, "System.Enum")) continue;
        row = dn_row(loader, 4, rid);
        if (!row) return 0;
        if (xxemul_dotnet_u16(row) & 0x10) continue;
        row += 2;
        name = dn_heap_string_view(loader, dn_index(&row, cli->nStringIndexSize), &size);
        if (!name || !dn_blob(loader, dn_index(&row, cli->nBlobIndexSize), &blob, &size)) return 0;
        if (strcmp(name, "value__") || size != 2 || blob[0] != 6 || blob[1] < 4 || blob[1] > 11 || type->enum_kind)
            return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        type->enum_kind = blob[1];
    }
    return 1;
}

static int dn_load_fields(dn_loader *loader)
{
    xxemul_dotnet_program *program = loader->program;
    const xx_dotnet_inspect_cli *cli = loader->cli;
    size_t owner = 0;
    uint32_t rid;
    program->field_count = cli->pRows[4];
    if (!program->field_count) return 1;
    program->fields = (xxemul_dotnet_field *)calloc(program->field_count, sizeof(*program->fields));
    if (!program->fields) return dn_fail(loader, XXEMUL_STATUS_OUT_OF_MEMORY);
    for (rid = 1; rid <= program->field_count; ++rid) {
        xxemul_dotnet_field *field = program->fields + rid - 1;
        const uint8_t *row = dn_row(loader, 4, rid), *blob;
        uint32_t name_index, blob_index;
        size_t size;
        dn_signature_reader reader;
        if (!row) return 0;
        owner = (loader->field_owners[rid - 1] & 0xffffff) - 1;
        field->token = DN_TOKEN(4, rid);
        field->owner_token = program->types[owner].token;
        field->flags = xxemul_dotnet_u16(row);
        row += 2;
        name_index = dn_index(&row, cli->nStringIndexSize);
        blob_index = dn_index(&row, cli->nBlobIndexSize);
        field->name = dn_heap_string(loader, name_index);
        if (!field->name || !dn_blob(loader, blob_index, &blob, &size) || size < 2 || size > DN_SIGNATURE_LIMIT || blob[0] != 6)
            return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        reader.loader = loader;
        reader.data = blob;
        reader.size = size;
        reader.position = 1;
        reader.budget = DN_SIGNATURE_LIMIT;
        if (!dn_parse_type(&reader, &field->type, 0, 0) || reader.position != size ||
            !dn_check_variables(loader, &field->type, program->types[owner].is_generic, 0, 0)) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        field->info.token = field->token;
        field->info.owner_token = field->owner_token;
        field->info.flags = field->flags;
        field->info.is_defined = 1;
        field->info.type_name = program->types[owner].name;
        field->info.name = field->name;
        field->info.signature = field->type.name;
    }
    return 1;
}

static unsigned dn_value_type_depth(dn_loader *loader, uint32_t owner, unsigned nesting)
{
    xxemul_dotnet_program *program = loader->program;
    const xxemul_dotnet_class *type = &program->types[owner];
    uint8_t *height = &loader->type_visiting[owner];
    unsigned depth = 1;
    uint32_t i;
    if (*height == UINT8_MAX || nesting > DN_DEPTH_LIMIT) {
        dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        return 0;
    }
    if (*height) return *height;
    *height = UINT8_MAX;
    for (i = type->field_begin; i < type->field_end; ++i) {
        uint32_t rid = i;
        const xxemul_dotnet_field *field;
        if (loader->cli->pRows[3]) {
            const uint8_t *row = dn_row(loader, 3, i);
            if (!row) return 0;
            rid = dn_index(&row, loader->cli->pIndexSize[4]);
        }
        field = &program->fields[rid - 1];
        if (!(field->flags & 0x10) && field->type.supported && field->type.element_type == 17 && (field->type.token >> 24) == 2) {
            unsigned child = dn_value_type_depth(loader, (field->type.token & 0x00ffffff) - 1, nesting + 1);
            if (!child) return 0;
            if (child >= DN_DEPTH_LIMIT) {
                dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
                return 0;
            }
            if (child + 1 > depth) depth = child + 1;
        }
    }
    *height = (uint8_t)depth;
    return depth;
}

static int dn_validate_value_types(dn_loader *loader)
{
    size_t i;
    memset(loader->type_visiting, 0, loader->program->type_def_count);
    for (i = 0; i < loader->program->type_def_count; ++i)
        if (loader->program->types[i].is_value_type && !dn_value_type_depth(loader, (uint32_t)i, 1)) return 0;
    return 1;
}

static size_t dn_field_scalar_size(const xxemul_dotnet_program *program, const xxemul_dotnet_type *type)
{
    switch (type->element_type) {
        case 2:
        case 4:
        case 5: return 1;
        case 3:
        case 6:
        case 7: return 2;
        case 8:
        case 9:
        case 12: return 4;
        case 10:
        case 11:
        case 13: return 8;
        case 24:
        case 25: return program->pointer_size;
        default: return 0;
    }
}
static int dn_load_field_data(dn_loader *loader)
{
    xxemul_dotnet_program *program = loader->program;
    const xx_dotnet_inspect_cli *cli = loader->cli;
    uint32_t *sizes = NULL;
    uint8_t *seen = NULL;
    uint32_t rid;
    int okay = 0;
    if (!cli->pRows[29]) return 1;
    sizes = (uint32_t *)calloc(program->type_def_count, sizeof(*sizes));
    seen = (uint8_t *)calloc(program->field_count, 1);
    if (!sizes || !seen) {
        dn_fail(loader, XXEMUL_STATUS_OUT_OF_MEMORY);
        goto done;
    }
    for (rid = 1; rid <= cli->pRows[15]; ++rid) {
        const uint8_t *row = dn_row(loader, 15, rid);
        uint32_t size, owner;
        if (!row) goto done;
        size = xxemul_dotnet_u32(row + 2);
        row += 6;
        owner = dn_index(&row, cli->pIndexSize[2]);
        if (!owner || owner > program->type_def_count || size > DN_IMAGE_LIMIT || sizes[owner - 1]) {
            dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
            goto done;
        }
        sizes[owner - 1] = size;
    }
    for (rid = 1; rid <= cli->pRows[29]; ++rid) {
        const uint8_t *row = dn_row(loader, 29, rid);
        xxemul_dotnet_field *field;
        uint32_t field_rid, rva;
        size_t size, offset;
        if (!row) goto done;
        rva = xxemul_dotnet_u32(row);
        row += 4;
        field_rid = dn_index(&row, cli->pIndexSize[4]);
        if (!field_rid || field_rid > program->field_count || seen[field_rid - 1]) {
            dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
            goto done;
        }
        seen[field_rid - 1] = 1;
        field = program->fields + field_rid - 1;
        if ((field->flags & 0x110u) != 0x110u || !rva) {
            dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
            goto done;
        }
        field->initial_data_rva = rva;
        size = dn_field_scalar_size(program, &field->type);
        if (!size && field->type.element_type == 0x11 && (field->type.token >> 24) == 2 && (field->type.token & 0xffffff))
            size = sizes[(field->type.token & 0xffffff) - 1];
        if (!dn_rva(loader, rva, size ? size : 1, &offset, NULL)) goto done;
        if (size) {
            field->initial_data = program->data + offset;
            field->initial_data_size = size;
        }
    }
    okay = 1;
done:
    free(sizes);
    free(seen);
    return okay;
}

static int dn_load_assembly_info(dn_loader *loader, unsigned table, uint32_t rid, xxemul_dotnet_assembly_info *identity)
{
    const uint8_t *row = dn_row(loader, table, rid), *key;
    size_t key_size;
    uint32_t key_index, name_index, culture_index;
    if (!row || (table != 32 && table != 35)) return 0;
    identity->token = DN_TOKEN(table, rid);
    if (table == 32) {
        identity->hash_algorithm = xxemul_dotnet_u32(row);
        row += 4;
    }
    identity->major = xxemul_dotnet_u16(row);
    identity->minor = xxemul_dotnet_u16(row + 2);
    identity->build = xxemul_dotnet_u16(row + 4);
    identity->revision = xxemul_dotnet_u16(row + 6);
    row += 8;
    identity->flags = xxemul_dotnet_u32(row);
    row += 4;
    key_index = dn_index(&row, loader->cli->nBlobIndexSize);
    name_index = dn_index(&row, loader->cli->nStringIndexSize);
    culture_index = dn_index(&row, loader->cli->nStringIndexSize);
    identity->name = dn_heap_string(loader, name_index);
    identity->culture = dn_heap_string(loader, culture_index);
    if (!identity->name || !*identity->name || !identity->culture || !dn_blob(loader, key_index, &key, &key_size)) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
    identity->public_key_or_token = key;
    identity->public_key_size = key_size;
    return 1;
}
static const char *dn_scope_assembly(const xxemul_dotnet_program *program, uint32_t scope)
{
    size_t depth;
    for (depth = 0; depth <= DN_DEPTH_LIMIT; ++depth) {
        size_t index;
        if ((scope >> 24) == 2 || (scope >> 24) == 0) return program->assembly_name;
        if ((scope >> 24) == 35) {
            uint32_t rid = scope & 0xffffff;
            return rid && rid <= program->assembly_ref_count ? program->assembly_refs[rid - 1].name : NULL;
        }
        index = dn_type_index(program, scope);
        if (index == SIZE_MAX) return NULL;
        if ((scope >> 24) == 1) scope = program->types[index].resolution_scope;
        else if ((scope >> 24) == 27) {
            const xxemul_dotnet_type *type = &program->type_specs[(scope & 0x00ffffff) - 1];
            if (!type->token || type->element_type == 0x13 || type->element_type == 0x1e) return NULL;
            scope = type->token;
        } else return NULL;
    }
    return NULL;
}

int xxemul_dotnet_is_core_assembly(const char *name)
{
    return name && (!strcmp(name, "mscorlib") || !strcmp(name, "System.Private.CoreLib") ||
                    !strcmp(name, "System.Runtime") || !strcmp(name, "netstandard"));
}

static int dn_load_assembly_metadata(dn_loader *loader)
{
    xxemul_dotnet_program *program = loader->program;
    const xx_dotnet_inspect_cli *cli = loader->cli;
    const uint8_t *row;
    size_t i;
    if (cli->pRows[0] != 1 || cli->pRows[32] > 1) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
    row = dn_row(loader, 0, 1);
    if (!row) return 0;
    row += 2;
    program->module_name = dn_heap_string(loader, dn_index(&row, cli->nStringIndexSize));
    if (!program->module_name) return 0;
    if (cli->pRows[32] && !dn_load_assembly_info(loader, 32, 1, &program->assembly_identity)) return 0;
    program->assembly_name = dn_copy(loader, program->assembly_identity.name ? program->assembly_identity.name : "",
                                     program->assembly_identity.name ? strlen(program->assembly_identity.name) : 0);
    if (!program->assembly_name) return 0;
    program->assembly_ref_count = cli->pRows[35];
    if (program->assembly_ref_count) {
        program->assembly_refs = (xxemul_dotnet_assembly_info *)calloc(program->assembly_ref_count, sizeof(*program->assembly_refs));
        if (!program->assembly_refs) return dn_fail(loader, XXEMUL_STATUS_OUT_OF_MEMORY);
        for (i = 0; i < program->assembly_ref_count; ++i)
            if (!dn_load_assembly_info(loader, 35, (uint32_t)i + 1, program->assembly_refs + i)) return 0;
    }
    for (i = 0; i < program->method_count; ++i) {
        xxemul_dotnet_method *method = program->methods + i;
        method->info.assembly_name = dn_scope_assembly(program, method->owner_token);
    }
    for (i = 0; i < program->type_ref_count; ++i) {
        xxemul_dotnet_class *type = &program->types[program->type_def_count + i];
        uint8_t scalar = dn_framework_scalar(loader, type->token, type->name);
        /* TypeRef operands such as box and constrained. have no signature
         * byte from which to recover the enum's underlying type. */
        if (scalar >= 4 && scalar <= 11) {
            const xxemul_dotnet_class *enumeration = xxemul_dotnet_library_enum(type->name);
            type->enum_kind = scalar;
            if (enumeration) {
                /* These belong to the table of the library. */
                type->enum_flags = enumeration->enum_flags;
                type->enum_members = enumeration->enum_members;
                type->enum_member_count = enumeration->enum_member_count;
            }
        }
        if (scalar == 17) type->is_value_type = 1;
    }
    for (i = 0; i < program->field_count; ++i) program->fields[i].info.assembly_name = program->assembly_name;
    for (i = 0; i < program->field_ref_count; ++i) program->field_refs[i].info.assembly_name = dn_scope_assembly(program, program->field_refs[i].owner_token);
    return 1;
}

/* [assembly: TargetFramework(".NETFramework,Version=v4.5")]. A value that
 * cannot be read counts as no attribute. */
static void dn_target_framework(dn_loader *loader, uint32_t constructor, uint32_t value)
{
    static const char prefix[] = ".NETFramework,Version=v";
    xxemul_dotnet_program *program = loader->program;
    size_t reference = (constructor & 0xffffff) - 1, method, size, i = sizeof(prefix) - 1;
    const uint8_t *blob;
    unsigned version[2] = {0, 0}, part = 0;
    int64_t offset;
    uint32_t length;
    if (reference >= program->memberref_count) return;
    method = program->memberref_map[reference];
    if (method >= program->method_count ||
        strcmp(program->methods[method].info.type_name, "System.Runtime.Versioning.TargetFrameworkAttribute") ||
        !xx_dotnet_inspect_blob(&loader->inspection, value, &offset, &length) || offset < 0 || (uint64_t)offset > SIZE_MAX ||
        !dn_range(program->size, (size_t)offset, length) || length < 3)
        return;
    blob = program->data + (size_t)offset;
    size = blob[2];
    if (blob[0] != 1 || blob[1] || size >= 0x80 || size > length - 3) return;
    blob += 3;
    program->target_framework = UINT16_MAX;
    if (size < i || memcmp(blob, prefix, i)) return;
    for (; i < size && part < 2; ++i) {
        if (blob[i] == '.') ++part;
        else if (blob[i] >= '0' && blob[i] <= '9' && version[part] < 99) version[part] = version[part] * 10 + (blob[i] - '0');
        else break;
    }
    program->target_framework = (uint16_t)(version[0] * 100 + (version[1] > 99 ? 99 : version[1]));
}

static int dn_enum_member_order(const void *left, const void *right)
{
    const xxemul_dotnet_enum_member *a = left, *b = right;
    if (a->bits != b->bits) return a->bits < b->bits ? -1 : 1;
    return a->field_rid < b->field_rid ? -1 : a->field_rid != b->field_rid;
}

/* AttributeUsage(AttributeTargets) has a four-byte fixed argument and
 * optional Boolean properties. Unrecognized blobs leave the defaults. */
static uint8_t dn_attribute_usage(const uint8_t *blob, size_t length)
{
    uint8_t usage = 0;
    unsigned count;
    size_t at = 8;
    if (length < at || xxemul_dotnet_u16(blob) != 1) return 0;
    count = xxemul_dotnet_u16(blob + 6);
    while (count--) {
        uint32_t size;
        if (length - at < 2 || blob[at++] != 0x54 || blob[at++] != 2 ||
            !dn_compressed(blob, length, &at, &size) || size >= length - at) return 0;
        if (size == 9 && !memcmp(blob + at, "Inherited", size) && !blob[at + size])
            usage |= XXEMUL_DOTNET_ATTRIBUTE_NO_INHERIT;
        if (size == 13 && !memcmp(blob + at, "AllowMultiple", size) && blob[at + size])
            usage |= XXEMUL_DOTNET_ATTRIBUTE_MULTIPLE;
        at += size + 1;
    }
    return at == length ? usage : 0;
}

/* The method with this row of the Param table. */
static xxemul_dotnet_method *dn_param_method(dn_loader *loader, uint32_t rid)
{
    size_t low = 0, high = loader->program->method_def_count;
    while (low < high) {
        size_t middle = (low + high) / 2;
        if (loader->program->methods[middle].first_param <= rid) low = middle + 1;
        else high = middle;
    }
    return low ? loader->program->methods + low - 1 : NULL;
}

static int dn_load_parameters(dn_loader *loader)
{
    const xx_dotnet_inspect_cli *cli = loader->cli;
    xxemul_dotnet_program *program = loader->program;
    uint32_t rid, rows = cli->pRows[7] ? 0 : cli->pRows[8];
    if (!rows) return 1;
    if (!dn_work(loader, (size_t)rows * sizeof(*program->parameters))) return 0;
    program->parameters = calloc(rows, sizeof(*program->parameters));
    if (!program->parameters) return dn_fail(loader, XXEMUL_STATUS_OUT_OF_MEMORY);
    program->parameter_count = rows;
    for (rid = 1; rid <= rows; ++rid) {
        const uint8_t *row = dn_row(loader, 8, rid);
        xxemul_dotnet_parameter *parameter = program->parameters + rid - 1;
        if (!row) return 0;
        parameter->flags = xxemul_dotnet_u16(row);
        parameter->sequence = xxemul_dotnet_u16(row + 2);
        row += 4;
        if (!(parameter->name = dn_heap_string(loader, dn_index(&row, cli->nStringIndexSize)))) return 0;
    }
    return 1;
}

static int dn_load_enum_names(dn_loader *loader)
{
    const xx_dotnet_inspect_cli *cli = loader->cli;
    xxemul_dotnet_program *program = loader->program;
    size_t i;
    uint32_t rid;
    if (!dn_load_parameters(loader)) return 0;
    for (rid = 1; rid <= cli->pRows[11]; ++rid) {
        const uint8_t *row = dn_row(loader, 11, rid), *blob;
        uint32_t parent;
        unsigned kind, width, byte_index;
        size_t size, capacity;
        const uint8_t *cursor;
        xxemul_dotnet_field *field;
        xxemul_dotnet_class *type;
        xxemul_dotnet_enum_member *member;
        if (!row) return 0;
        kind = xxemul_dotnet_u16(row);
        row += 2;
        if (!dn_coded_token(loader, 3, dn_index(&row, (int)dn_coded_width(cli, 3)), &parent)) return 0;
        if ((parent >> 24) == 8 && (parent & 0xffffff) && (parent & 0xffffff) <= program->parameter_count) {
            xxemul_dotnet_parameter *parameter = program->parameters + (parent & 0xffffff) - 1;
            cursor = row;
            if (!dn_blob(loader, dn_index(&cursor, cli->nBlobIndexSize), &parameter->constant_data, &parameter->constant_size)) return 0;
            parameter->constant = (uint8_t)kind;
        }
        if ((parent >> 24) != 4) continue;
        field = &program->fields[(parent & 0xffffff) - 1];
        type = &program->types[(field->owner_token & 0xffffff) - 1];
        if ((field->flags & 0x50) == 0x50) {
            cursor = row;
            /* The blob stays in the image data of the program. */
            if (dn_blob(loader, dn_index(&cursor, cli->nBlobIndexSize), &field->constant_data, &field->constant_size)) field->constant = (uint8_t)kind;
            else return 0;
        }
        if (!type->enum_kind || (field->flags & 0x50) != 0x50) continue;
        width = 1u << ((type->enum_kind - 4u) / 2u);
        capacity = type->field_end - type->field_begin;
        if (kind != type->enum_kind || !dn_blob(loader, dn_index(&row, cli->nBlobIndexSize), &blob, &size) || size != width ||
            type->enum_member_count >= capacity)
            return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        if (!type->enum_members) {
            if (!dn_work(loader, capacity * sizeof(*type->enum_members))) return 0;
            type->enum_members = malloc(capacity * sizeof(*type->enum_members));
            if (!type->enum_members) return dn_fail(loader, XXEMUL_STATUS_OUT_OF_MEMORY);
        }
        member = &type->enum_members[type->enum_member_count++];
        member->field_rid = parent & 0xffffff;
        member->name = field->name;
        member->bits = 0;
        for (byte_index = 0; byte_index < width; ++byte_index) member->bits |= (uint64_t)blob[byte_index] << (8 * byte_index);
    }
    for (i = 0; i < program->type_def_count; ++i) {
        xxemul_dotnet_class *type = &program->types[i];
        if (type->enum_member_count > 1) qsort(type->enum_members, type->enum_member_count, sizeof(*type->enum_members), dn_enum_member_order);
    }
    /* MethodSemantics associates attribute-bearing Property rows with
     * their accessors. The low bit distinguishes a Property from an Event. */
    for (rid = 1; rid <= cli->pRows[24]; ++rid) {
        const uint8_t *row = dn_row(loader, 24, rid);
        uint32_t method, association;
        if (!row) return 0;
        row += 2;
        method = dn_index(&row, cli->nMethodListSize);
        association = dn_index(&row, cli->nHasSemanticsSize);
        if ((association & 1) && (association >> 1) && (association >> 1) <= cli->pRows[23] &&
            method && method <= program->method_def_count)
            program->methods[method - 1].property_token = DN_TOKEN(23, association >> 1);
    }
    for (rid = 1; !cli->pRows[7] && rid <= cli->pRows[8]; ++rid) {
        const uint8_t *row = dn_row(loader, 8, rid);
        xxemul_dotnet_method *method = dn_param_method(loader, rid);
        if (!row) return 0;
        if (method && (xxemul_dotnet_u16(row) & 0x10)) method->optional = 1;
    }
    for (rid = 1; rid <= cli->pRows[12]; ++rid) {
        const uint8_t *row = dn_row(loader, 12, rid);
        uint32_t parent, constructor;
        size_t method;
        const xxemul_dotnet_method_info *info;
        if (!row || !dn_coded_token(loader, 4, dn_index(&row, cli->nHasCustomAttributeSize), &parent) ||
            !dn_coded_token(loader, 5, dn_index(&row, cli->nCustomAttributeTypeSize), &constructor)) return 0;
        if ((parent >> 24) == 32 && (constructor >> 24) == 10)
            dn_target_framework(loader, constructor, dn_index(&row, cli->nBlobIndexSize));
        if ((parent >> 24) == 8 && (constructor >> 24) == 10 && !cli->pRows[7]) {
            method = program->memberref_map[(constructor & 0xffffff) - 1];
            if (method < program->method_count && !strcmp(program->methods[method].info.type_name, "System.ParamArrayAttribute") &&
                dn_param_method(loader, parent & 0xffffff))
                dn_param_method(loader, parent & 0xffffff)->params_array = 1;
        }
        if ((parent >> 24) != 2 && (parent >> 24) != 4 && (parent >> 24) != 6 && (parent >> 24) != 23) continue;
        if ((constructor >> 24) == 6) {
            const uint8_t *blob;
            size_t length, count = program->local_attribute_count;
            xxemul_dotnet_local_attribute *attributes = program->local_attributes;
            if (!dn_blob(loader, dn_index(&row, cli->nBlobIndexSize), &blob, &length)) return 0;
            if (!count || !(count & (count - 1))) {
                size_t capacity = count ? count * 2 : 1;
                if (capacity > SIZE_MAX / sizeof(*attributes)) return dn_fail(loader, XXEMUL_STATUS_LIMIT_REACHED);
                attributes = realloc(attributes, capacity * sizeof(*attributes));
                if (!attributes) return dn_fail(loader, XXEMUL_STATUS_OUT_OF_MEMORY);
                program->local_attributes = attributes;
            }
            attributes[count] = (xxemul_dotnet_local_attribute){parent, constructor, blob, length};
            program->local_attribute_count = count + 1;
            continue;
        }
        if ((parent >> 24) != 2 || (constructor >> 24) != 10) continue;
        method = program->memberref_map[(constructor & 0xffffff) - 1];
        if (method >= program->method_count) continue;
        info = &program->methods[method].info;
        if (!info->has_this || strcmp(info->name, ".ctor") || !xxemul_dotnet_is_core_assembly(info->assembly_name)) continue;
        if (!strcmp(info->type_name, "System.AttributeUsageAttribute") && !strcmp(info->signature, "(System.AttributeTargets)System.Void")) {
            const uint8_t *blob;
            size_t length;
            if (!dn_blob(loader, dn_index(&row, cli->nBlobIndexSize), &blob, &length)) return 0;
            program->types[(parent & 0xffffff) - 1].attribute_usage = dn_attribute_usage(blob, length);
        } else if (program->types[(parent & 0xffffff) - 1].enum_kind &&
                   !strcmp(info->type_name, "System.FlagsAttribute") && !strcmp(info->signature, "()System.Void"))
            program->types[(parent & 0xffffff) - 1].enum_flags = 1;
    }
    return 1;
}

static int dn_load_resources(dn_loader *loader)
{
    xxemul_dotnet_program *program = loader->program;
    const xx_dotnet_inspect_cli *cli = loader->cli;
    const uint8_t *cor;
    size_t region = 0, i;
    uint32_t region_rva, region_size;
    if (cli->nCliOffset < 0 || !dn_range(program->size, (size_t)cli->nCliOffset, 32)) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
    cor = program->data + cli->nCliOffset;
    region_rva = xxemul_dotnet_u32(cor + 24);
    region_size = xxemul_dotnet_u32(cor + 28);
    if (region_size && !dn_rva(loader, region_rva, region_size, &region, NULL)) return 0;
    program->resource_count = cli->pRows[40];
    if (!program->resource_count) return 1;
    program->resources = (xxemul_dotnet_resource_info *)calloc(program->resource_count, sizeof(*program->resources));
    if (!program->resources) return dn_fail(loader, XXEMUL_STATUS_OUT_OF_MEMORY);
    for (i = 0; i < program->resource_count; ++i) {
        xxemul_dotnet_resource_info *resource = program->resources + i;
        const uint8_t *row = dn_row(loader, 40, (uint32_t)i + 1);
        uint32_t offset, name_index;
        if (!row) return 0;
        resource->token = DN_TOKEN(40, (uint32_t)i + 1);
        offset = xxemul_dotnet_u32(row);
        resource->flags = xxemul_dotnet_u32(row + 4);
        row += 8;
        name_index = dn_index(&row, cli->nStringIndexSize);
        resource->name = dn_heap_string(loader, name_index);
        if (!resource->name || !*resource->name || !dn_coded_token(loader, 11, dn_index(&row, cli->nImplementationSize), &resource->implementation))
            return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        if (!resource->implementation) {
            uint32_t size;
            if (!region_size || offset > region_size || region_size - offset < 4) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
            size = xxemul_dotnet_u32(program->data + region + offset);
            if (size > region_size - offset - 4) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
            resource->data = program->data + region + offset + 4;
            resource->size = size;
        }
    }
    return 1;
}

static int dn_extend_rendered(dn_loader *loader, size_t *length, size_t extra)
{
    if (*length > DN_SIGNATURE_LIMIT || extra > DN_SIGNATURE_LIMIT - *length) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
    *length += extra;
    return dn_work(loader, *length);
}

static int dn_render_method(dn_loader *loader, xxemul_dotnet_method *method)
{
    size_t signature_size = 1, type_size = strlen(method->info.type_name), name_size = strlen(method->info.name);
    size_t return_size = strlen(method->signature.return_type.name), selector_size = type_size, i;
    char *signature, *selector, *out;
    /* Charge each prefix just as a sequence of joins would. Write directly
     * into the final strings once their lengths have been validated. */
    if (!dn_work(loader, signature_size)) return 0;
    for (i = 0; i < method->signature.parameter_count; ++i)
        if (!dn_extend_rendered(loader, &signature_size, (i != 0) + strlen(method->signature.parameters[i].name))) return 0;
    if (!dn_extend_rendered(loader, &signature_size, 1 + return_size) ||
        !dn_extend_rendered(loader, &selector_size, 2 + name_size) || !dn_extend_rendered(loader, &selector_size, signature_size)) return 0;
    signature = malloc(signature_size + 1);
    if (!signature) return dn_fail(loader, XXEMUL_STATUS_OUT_OF_MEMORY);
    method->info.signature = signature;
    out = signature;
    *out++ = '(';
    for (i = 0; i < method->signature.parameter_count; ++i) {
        const char *name = method->signature.parameters[i].name;
        size_t length = strlen(name);
        if (i) *out++ = ',';
        memcpy(out, name, length);
        out += length;
    }
    *out++ = ')';
    memcpy(out, method->signature.return_type.name, return_size + 1);
    selector = malloc(selector_size + 1);
    if (!selector) return dn_fail(loader, XXEMUL_STATUS_OUT_OF_MEMORY);
    method->info.selector = selector;
    memcpy(selector, method->info.type_name, type_size);
    memcpy(selector + type_size, "::", 2);
    memcpy(selector + type_size + 2, method->info.name, name_size);
    memcpy(selector + type_size + 2 + name_size, signature, signature_size + 1);
    return 1;
}

static int dn_load_local_signature(dn_loader *loader, xxemul_dotnet_method *method, uint32_t token)
{
    const uint8_t *row, *blob;
    uint32_t count, index;
    size_t size, i;
    dn_signature_reader reader;
    if (!token) return 1;
    if ((token >> 24) != 17 || !(token & 0xffffff)) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
    row = dn_row(loader, 17, token & 0xffffff);
    if (!row) return 0;
    index = dn_index(&row, loader->cli->nBlobIndexSize);
    /* A LocalVarSig can exceed the ordinary signature budget even when
     * each slot uses one byte (count prefix plus 65,534 locals). */
    if (!dn_blob(loader, index, &blob, &size) || size < 2 || size > DN_METADATA_LIMIT || blob[0] != 7) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
    reader.loader = loader;
    reader.data = blob;
    reader.size = size;
    reader.position = 1;
    reader.budget = size;
    if (!dn_sig_uint(&reader, &count) || count > DN_LOCAL_LIMIT || count > size - reader.position)
        return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
    method->local_count = count;
    if (count) {
        if (!dn_work(loader, count * sizeof(*method->locals))) return 0;
        method->locals = (xxemul_dotnet_type *)calloc(count, sizeof(*method->locals));
        if (!method->locals) return dn_fail(loader, XXEMUL_STATUS_OUT_OF_MEMORY);
    }
    for (i = 0; i < count; ++i) {
        if (!dn_parse_type(&reader, method->locals + i, 0, 0)) return 0;
        if (!method->locals[i].supported) method->info.is_executable = 0;
    }
    if (reader.position != size) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
    return 1;
}

static int dn_load_exception_clauses(dn_loader *loader, xxemul_dotnet_method *method, const xx_dotnet_method_body *body)
{
    const uint8_t *data = loader->program->data;
    size_t start, end, offset, sections = 0;
    int more = (body->flags & 8u) != 0;
    if (!body->has_exception_handlers) return 1;
    if (body->header_offset < 0 || body->code_offset < body->header_offset || (uint64_t)body->header_offset > SIZE_MAX ||
        !dn_range(loader->program->size, (size_t)body->header_offset, body->total_size))
        return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
    start = (size_t)body->header_offset;
    end = start + body->total_size;
    offset = (size_t)body->code_offset + body->code_size;
    while (more) {
        const uint8_t *header;
        xxemul_dotnet_exception_clause *clauses;
        xx_dotnet_method_eh_section section;
        size_t length, width, count, i, old = method->clause_count;
        int fat;
        offset = start + ((offset - start + 3u) & ~(size_t)3u);
        if (++sections > 64 || !dn_range(end, offset, 4)) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        header = data + offset;
        if (old > 4096u || !xx_dotnet_method_eh_section_decode(header, end - offset, XX_DOTNET_METHOD_BODY_ALLOW_LEGACY_EH_SIZE, (uint32_t)old, &section))
            return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        fat = section.fat;
        more = section.more;
        length = section.size;
        width = section.clause_size;
        count = section.clause_count;
        if (count > 4096u - old || !dn_work(loader, count * sizeof(*clauses))) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        if (count) {
            clauses = (xxemul_dotnet_exception_clause *)realloc(method->clauses, (old + count) * sizeof(*clauses));
            if (!clauses) return dn_fail(loader, XXEMUL_STATUS_OUT_OF_MEMORY);
            method->clauses = clauses;
            method->clause_count += count;
            for (i = 0; i < count; ++i) {
                const uint8_t *p = header + 4 + i * width;
                xxemul_dotnet_exception_clause *clause = clauses + old + i;
                if (fat) {
                    clause->flags = xxemul_dotnet_u32(p);
                    clause->try_offset = xxemul_dotnet_u32(p + 4);
                    clause->try_length = xxemul_dotnet_u32(p + 8);
                    clause->handler_offset = xxemul_dotnet_u32(p + 12);
                    clause->handler_length = xxemul_dotnet_u32(p + 16);
                    clause->class_token_or_filter_offset = xxemul_dotnet_u32(p + 20);
                } else {
                    clause->flags = xxemul_dotnet_u16(p);
                    clause->try_offset = xxemul_dotnet_u16(p + 2);
                    clause->try_length = p[4];
                    clause->handler_offset = xxemul_dotnet_u16(p + 5);
                    clause->handler_length = p[7];
                    clause->class_token_or_filter_offset = xxemul_dotnet_u32(p + 8);
                }
                if ((clause->flags != 0 && clause->flags != 1 && clause->flags != 2 && clause->flags != 4) || clause->try_offset > body->code_size ||
                    clause->try_length > body->code_size - clause->try_offset || clause->handler_offset > body->code_size ||
                    clause->handler_length > body->code_size - clause->handler_offset || (clause->flags == 1 && clause->class_token_or_filter_offset >= body->code_size))
                    return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
            }
        }
        offset += length;
    }
    return offset == end ? 1 : dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
}

static int dn_load_body(dn_loader *loader, xxemul_dotnet_method *method)
{
    xx_dotnet_method_body body;
    if (!method->info.rva) return 1;
    /* Native/runtime-provided bodies are retained as inventory, never IL. */
    if ((method->info.impl_flags & 3) != 0 || (method->info.impl_flags & 4)) return 1;
    if (!xx_dotnet_inspect_method_body_ex(&loader->inspection, method->info.rva, XX_DOTNET_METHOD_BODY_ALLOW_LEGACY_EH_SIZE, &body) ||
        body.code_size > 16u * 1024u * 1024u || body.code_offset < 0 || (uint64_t)body.code_offset > SIZE_MAX ||
        !dn_range(loader->program->size, (size_t)body.code_offset, body.code_size))
        return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
    method->code = loader->program->data + (size_t)body.code_offset;
    method->info.code_size = body.code_size;
    method->info.max_stack = body.max_stack;
    method->info.init_locals = body.init_locals;
    method->info.has_exception_handlers = body.has_exception_handlers;
    method->info.is_executable = method->signature.supported && !(method->info.flags & (0x400u | 0x2000u));
    if (!dn_load_local_signature(loader, method, body.local_signature_token) || !dn_load_exception_clauses(loader, method, &body)) return 0;
    if ((method->owner_token >> 24) == 2 && loader->program->types[(method->owner_token & 0xffffff) - 1].is_generic) method->info.is_executable = 0;
    return 1;
}

static int dn_load_methods(dn_loader *loader)
{
    xxemul_dotnet_program *program = loader->program;
    const xx_dotnet_inspect_cli *cli = loader->cli;
    size_t owner = 0, count;
    uint32_t rid, previous_param = 1;
    program->method_def_count = cli->pRows[6];
    program->memberref_count = cli->pRows[10];
    count = program->method_def_count + program->memberref_count;
    if (count > DN_COUNT_LIMIT) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
    program->method_count = count;
    if (count) {
        program->methods = (xxemul_dotnet_method *)calloc(count, sizeof(*program->methods));
        if (!program->methods) return dn_fail(loader, XXEMUL_STATUS_OUT_OF_MEMORY);
    }
    if (program->memberref_count) {
        program->memberref_map = (size_t *)malloc(program->memberref_count * sizeof(*program->memberref_map));
        program->fieldref_map = (size_t *)malloc(program->memberref_count * sizeof(*program->fieldref_map));
        program->field_refs = (xxemul_dotnet_field *)calloc(program->memberref_count, sizeof(*program->field_refs));
        if (!program->memberref_map || !program->fieldref_map || !program->field_refs) return dn_fail(loader, XXEMUL_STATUS_OUT_OF_MEMORY);
        for (count = 0; count < program->memberref_count; ++count) {
            program->memberref_map[count] = SIZE_MAX;
            program->fieldref_map[count] = SIZE_MAX;
        }
    }
    count = 0;
    for (rid = 1; rid <= program->method_def_count + program->memberref_count; ++rid) {
        int defined = rid <= program->method_def_count;
        uint32_t table_rid = defined ? rid : rid - (uint32_t)program->method_def_count;
        unsigned table = defined ? 6 : 10;
        const uint8_t *row = dn_row(loader, table, table_rid), *blob;
        uint32_t name_index, blob_index, parent = 0;
        size_t size;
        dn_signature_reader reader;
        xxemul_dotnet_method *method = program->methods + count;
        if (!row) return 0;
        method->info.token = DN_TOKEN(table, table_rid);
        method->info.is_defined = defined;
        if (defined) {
            uint32_t param;
            owner = (loader->method_owners[table_rid - 1] & 0xffffff) - 1;
            method->owner_token = program->types[owner].token;
            method->info.type_name = program->types[owner].name;
            method->info.rva = xxemul_dotnet_u32(row);
            method->info.impl_flags = xxemul_dotnet_u16(row + 4);
            method->info.flags = xxemul_dotnet_u16(row + 6);
            row += 8;
            name_index = dn_index(&row, cli->nStringIndexSize);
            blob_index = dn_index(&row, cli->nBlobIndexSize);
            param = dn_index(&row, cli->pIndexSize[cli->pRows[7] ? 7 : 8]);
            if (param < previous_param || param > cli->pRows[cli->pRows[7] ? 7 : 8] + 1) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
            previous_param = param;
            method->first_param = param;
        } else {
            if (!dn_coded_token(loader, 2, dn_index(&row, cli->nMemberRefParentSize), &parent) || !parent) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
            name_index = dn_index(&row, cli->nStringIndexSize);
            blob_index = dn_index(&row, cli->nBlobIndexSize);
            if ((parent >> 24) == 6) {
                method->owner_token = program->methods[(parent & 0xffffff) - 1].owner_token;
                method->info.type_name = program->methods[(parent & 0xffffff) - 1].info.type_name;
            } else if ((parent >> 24) == 26) {
                method->owner_token = parent;
                method->info.type_name = "<external-module>";
            } else {
                size_t type_index = dn_type_index(program, parent);
                if (type_index == SIZE_MAX) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
                method->owner_token = parent;
                method->info.type_name = program->types[type_index].name;
                method->local_reference = (parent >> 24) == 2 || ((parent >> 24) == 1 && (program->types[type_index].resolution_scope >> 24) == 0);
            }
        }
        if (!dn_blob(loader, blob_index, &blob, &size) || !size || size > DN_SIGNATURE_LIMIT) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        /* MemberRef also represents fields; those are not callable methods. */
        if (!defined && blob[0] == 6) {
            xxemul_dotnet_field *field = program->field_refs + program->field_ref_count++;
            if ((parent >> 24) == 6) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
            field->token = method->info.token;
            field->owner_token = method->owner_token;
            field->name = dn_heap_string(loader, name_index);
            if (!field->name || !*field->name) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
            reader.loader = loader;
            reader.data = blob;
            reader.size = size;
            reader.position = 1;
            reader.budget = DN_SIGNATURE_LIMIT;
            if (!dn_parse_type(&reader, &field->type, 0, 0) || reader.position != size) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
            field->info.token = field->token;
            field->info.owner_token = field->owner_token;
            field->info.type_name = method->info.type_name;
            field->info.name = field->name;
            field->info.signature = field->type.name;
            program->fieldref_map[table_rid - 1] = program->field_ref_count - 1;
            memset(method, 0, sizeof(*method));
            continue;
        }
        method->info.name = dn_heap_string(loader, name_index);
        if (!method->info.name || !*method->info.name) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        if (defined && !program->types[owner].initializer_rid && !strcmp(method->info.name, ".cctor")) program->types[owner].initializer_rid = table_rid;
        reader.loader = loader;
        reader.data = blob;
        reader.size = size;
        reader.position = 0;
        reader.budget = DN_SIGNATURE_LIMIT;
        if (!dn_parse_signature(&reader, &method->signature, 0) || reader.position != size) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        method->info.has_this = method->signature.has_this;
        if (defined && ((method->info.flags & 0x10) != 0) == method->signature.has_this) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        if (!dn_render_method(loader, method)) return 0;
        if (defined) {
            size_t i, type_arity = program->types[owner].is_generic, method_arity = (size_t)method->signature.generic;
            if (!type_arity && !method_arity && method->signature.has_this && (method->info.flags & 0x40) &&
                !strcmp(method->info.name, "Finalize") && !strcmp(method->info.signature, "()System.Void"))
                program->types[owner].finalizer_rid = table_rid;
            if (!dn_load_body(loader, method) ||
                !dn_check_variables(loader, &method->signature.return_type, type_arity, method_arity, 0)) return 0;
            for (i = 0; i < method->signature.parameter_count; ++i)
                if (!dn_check_variables(loader, method->signature.parameters + i, type_arity, method_arity, 0)) return 0;
            for (i = 0; i < method->local_count; ++i)
                if (!dn_check_variables(loader, method->locals + i, type_arity, method_arity, 0)) return 0;
        }
        if (!defined) program->memberref_map[table_rid - 1] = count;
        ++count;
    }
    program->method_count = count;
    program->initializers_indexed = 1;
    /* A MethodSpec supplies arguments in the caller's context. Its method
     * signature uses the callee's context, which may have a different arity. */
    program->methodspec_count = loader->cli->pRows[43];
    if (program->methodspec_count) {
        unsigned method_width = dn_coded_width(loader->cli, 9); /* MethodDefOrRef */
        if (program->methodspec_count > DN_COUNT_LIMIT) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        program->methodspec_map = (size_t *)malloc(program->methodspec_count * sizeof(*program->methodspec_map));
        program->method_specs = calloc(program->methodspec_count, sizeof(*program->method_specs));
        if (!program->methodspec_map || !program->method_specs) return dn_fail(loader, XXEMUL_STATUS_OUT_OF_MEMORY);
        for (rid = 1; rid <= program->methodspec_count; ++rid) {
            const uint8_t *row = dn_row(loader, 43, rid), *blob;
            xxemul_dotnet_method_spec *spec = &program->method_specs[rid - 1];
            uint32_t method_value, blob_index, method_token = 0, argc, i;
            size_t bsize, idx = SIZE_MAX;
            dn_signature_reader reader;
            if (!row) return 0;
            method_value = dn_index(&row, method_width);
            blob_index = dn_index(&row, loader->cli->nBlobIndexSize);
            if (!dn_coded_token(loader, 9, method_value, &method_token) || !method_token)
                return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
            if ((method_token >> 24) == 6) {
                if ((method_token & 0xffffff) <= program->method_def_count) idx = (method_token & 0xffffff) - 1;
            } else if ((method_token >> 24) == 10) {
                uint32_t mr = method_token & 0xffffff;
                if (mr && mr <= program->memberref_count) idx = program->memberref_map[mr - 1];
            }
            if (idx >= program->method_count || !dn_blob(loader, blob_index, &blob, &bsize) ||
                bsize < 2 || bsize > DN_SIGNATURE_LIMIT || blob[0] != 0x0a)
                return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
            reader = (dn_signature_reader){loader, blob, bsize, 1, DN_SIGNATURE_LIMIT};
            if (!dn_sig_uint(&reader, &argc) || !argc || argc != (uint32_t)program->methods[idx].signature.generic)
                return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
            if (!dn_work(loader, argc * sizeof(*spec->arguments))) return 0;
            spec->arguments = calloc(argc, sizeof(*spec->arguments));
            if (!spec->arguments) return dn_fail(loader, XXEMUL_STATUS_OUT_OF_MEMORY);
            spec->argument_count = argc;
            for (i = 0; i < argc; ++i)
                if (!dn_parse_type(&reader, spec->arguments + i, 0, 0)) return 0;
            if (reader.position != bsize) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
            program->methodspec_map[rid - 1] = idx;
        }
    }
    return 1;
}

static int dn_check_generic_numbers(dn_loader *loader, uint32_t first, size_t count)
{
    uint8_t seen[DN_ARGUMENT_LIMIT] = {0};
    size_t i = 0;
    for (; first; first = loader->program->generic_params[first - 1].next) {
        uint16_t number = loader->program->generic_params[first - 1].number;
        if (number >= count || seen[number]) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        seen[number] = 1;
        ++i;
    }
    return i == count || dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
}

static int dn_load_generic_params(dn_loader *loader)
{
    const xx_dotnet_inspect_cli *cli = loader->cli;
    xxemul_dotnet_program *program = loader->program;
    uint32_t rid;
    size_t i;
    if (cli->pRows[42] > DN_COUNT_LIMIT || cli->pRows[44] > DN_COUNT_LIMIT) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
    if (cli->pRows[42]) {
        program->generic_params = calloc(cli->pRows[42], sizeof(*program->generic_params));
        if (!program->generic_params) return dn_fail(loader, XXEMUL_STATUS_OUT_OF_MEMORY);
        program->generic_param_count = cli->pRows[42];
    }
    if (cli->pRows[44]) {
        program->generic_constraints = calloc(cli->pRows[44], sizeof(*program->generic_constraints));
        if (!program->generic_constraints) return dn_fail(loader, XXEMUL_STATUS_OUT_OF_MEMORY);
    }
    for (rid = 1; rid <= cli->pRows[42]; ++rid) {
        const uint8_t *row = dn_row(loader, 42, rid);
        xxemul_dotnet_generic_param *param = &program->generic_params[rid - 1];
        uint32_t owner, *first;
        if (!row) return 0;
        param->number = xxemul_dotnet_u16(row);
        param->flags = xxemul_dotnet_u16(row + 2);
        row += 4;
        if ((param->flags & 3) == 3 || (param->flags & 0x0c) == 0x0c ||
            !dn_coded_token(loader, 12, dn_index(&row, (int)dn_coded_width(cli, 12)), &owner) || !owner)
            return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        if ((owner >> 24) == 2) first = &program->types[(owner & 0x00ffffff) - 1].first_generic_param;
        else first = &program->methods[(owner & 0x00ffffff) - 1].first_generic_param;
        param->next = *first;
        *first = rid;
        if (!(param->name = dn_heap_string(loader, dn_index(&row, cli->nStringIndexSize)))) return 0;
    }
    for (i = 0; i < program->type_def_count; ++i)
        if (program->types[i].is_generic && !dn_check_generic_numbers(loader, program->types[i].first_generic_param, program->types[i].is_generic))
            return 0;
    for (i = 0; i < program->method_def_count; ++i)
        if ((program->methods[i].first_generic_param || program->methods[i].signature.generic) &&
            !dn_check_generic_numbers(loader, program->methods[i].first_generic_param, (size_t)program->methods[i].signature.generic))
            return 0;
    for (rid = 1; rid <= cli->pRows[44]; ++rid) {
        const uint8_t *row = dn_row(loader, 44, rid);
        xxemul_dotnet_generic_constraint *constraint = &program->generic_constraints[rid - 1];
        uint32_t param;
        if (!row) return 0;
        param = dn_index(&row, cli->pIndexSize[42]);
        if (!param || param > cli->pRows[42] ||
            !dn_coded_token(loader, 1, dn_index(&row, cli->nTypeDefOrRefSize), &constraint->type_token) || !constraint->type_token)
            return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        constraint->next = program->generic_params[param - 1].first_constraint;
        program->generic_params[param - 1].first_constraint = rid;
    }
    return 1;
}

static uint8_t dn_native_type(const xxemul_dotnet_type *type)
{
    /* The managed parser normalizes a few trusted valuetypes to scalars for
     * CIL/BCL execution. Their native layout is not thereby proven. */
    if (type->token && (type->element_type == 0x08u || type->element_type == 0x18u)) return 0x11u;
    return type->element_type;
}
static int dn_native_scalar(const xxemul_dotnet_type *type, int allow_void)
{
    uint8_t kind = dn_native_type(type);
    if (type->token || !type->supported) return 0;
    return (allow_void && kind == 0x01u) || kind == 0x02u || (kind >= 0x04u && kind <= 0x0bu) || kind == 0x18u || kind == 0x19u;
}

/* MarshalAs belongs to Param definition tokens even in unoptimized #- metadata
 * with ParamPtr permutations. Build ownership once rather than scan methods
 * for every FieldMarshal row. No custom native marshalling is guessed. */
static int dn_native_marshal_methods(dn_loader *loader, uint8_t *marshaled)
{
    const xx_dotnet_inspect_cli *cli = loader->cli;
    uint32_t *owners = NULL, rid, previous = 1u, list_table = cli->pRows[7] ? 7u : 8u;
    int ok = 0;
    if (cli->pRows[8]) {
        owners = (uint32_t *)calloc(cli->pRows[8], sizeof(*owners));
        if (!owners) return dn_fail(loader, XXEMUL_STATUS_OUT_OF_MEMORY);
    }
    for (rid = 1u; rid <= loader->program->method_def_count + 1u; ++rid) {
        uint32_t next, slot;
        if (rid <= loader->program->method_def_count) {
            const uint8_t *row = dn_row(loader, 6u, rid);
            if (!row) goto done;
            row += 8u + cli->nStringIndexSize + cli->nBlobIndexSize;
            next = dn_index(&row, cli->pIndexSize[list_table]);
        } else next = cli->pRows[list_table] + 1u;
        if (next < previous || next > cli->pRows[list_table] + 1u || (rid == 1u && next != 1u)) {
            dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
            goto done;
        }
        for (slot = previous; slot < next; ++slot) {
            uint32_t parameter = slot;
            if (list_table == 7u) {
                const uint8_t *row = dn_row(loader, 7u, slot);
                if (!row) goto done;
                parameter = dn_index(&row, cli->pIndexSize[8]);
            }
            if (!parameter || parameter > cli->pRows[8] || owners[parameter - 1u]) {
                dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
                goto done;
            }
            owners[parameter - 1u] = rid - 1u;
        }
        previous = next;
    }
    for (rid = 1u; rid <= cli->pRows[13]; ++rid) {
        const uint8_t *row = dn_row(loader, 13u, rid);
        uint32_t parent;
        if (!row || !dn_coded_token(loader, 6u, dn_index(&row, cli->nHasFieldMarshalSize), &parent)) goto done;
        if (!parent) {
            dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
            goto done;
        }
        if ((parent >> 24) == 8u) {
            uint32_t owner = owners[(parent & 0xffffffu) - 1u];
            if (!owner || owner > loader->program->method_def_count) {
                dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
                goto done;
            }
            marshaled[owner - 1u] = 1u;
        }
    }
    for (rid = 1u; rid <= cli->pRows[8]; ++rid) {
        const uint8_t *row = dn_row(loader, 8u, rid);
        if (!row) goto done;
        /* A dangling HasFieldMarshal flag cannot silently regain default
         * scalar ABI semantics even if its FieldMarshal row is missing. */
        if (xxemul_dotnet_u16(row) & 0x2000u) {
            if (!owners[rid - 1u]) {
                dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
                goto done;
            }
            marshaled[owners[rid - 1u] - 1u] = 1u;
        }
    }
    ok = 1;
done:
    free(owners);
    return ok;
}

static int dn_native_abi_directives(dn_loader *loader, uint8_t *unsupported)
{
    const xx_dotnet_inspect_cli *cli = loader->cli;
    xxemul_dotnet_program *program = loader->program;
    uint32_t rid;
    for (rid = 1u; rid <= cli->pRows[12]; ++rid) {
        const uint8_t *row = dn_row(loader, 12u, rid);
        uint32_t parent, constructor;
        size_t method;
        const char *type;
        if (!row || !dn_coded_token(loader, 4u, dn_index(&row, cli->nHasCustomAttributeSize), &parent) ||
            !dn_coded_token(loader, 5u, dn_index(&row, cli->nCustomAttributeTypeSize), &constructor))
            return 0;
        if ((parent >> 24) != 6u && (parent >> 24) != 32u) continue;
        if ((constructor >> 24) == 6u) method = (constructor & 0xffffffu) - 1u;
        else if ((constructor >> 24) == 10u) method = program->memberref_map[(constructor & 0xffffffu) - 1u];
        else continue;
        if (method >= program->method_count || strcmp(program->methods[method].info.name, ".ctor")) continue;
        type = program->methods[method].info.type_name;
        if (strcmp(type, "System.Runtime.CompilerServices.DisableRuntimeMarshallingAttribute") &&
            strcmp(type, "System.Runtime.InteropServices.LCIDConversionAttribute") && strcmp(type, "System.Runtime.InteropServices.UnmanagedCallConvAttribute") &&
            strcmp(type, "System.Runtime.InteropServices.DefaultDllImportSearchPathsAttribute"))
            continue;
        /* Call-shape/marshalling directives and search scopes need explicit
         * provider support. Retain inventory; never silently assume defaults.
         * Attribute payloads are not interpreted or executed by this loader. */
        if ((parent >> 24) == 32u) {
            if (program->method_def_count) memset(unsupported, 1, program->method_def_count);
        } else unsupported[(parent & 0xffffffu) - 1u] = 1u;
    }
    return 1;
}

static int dn_load_pinvokes(dn_loader *loader)
{
    xxemul_dotnet_program *program = loader->program;
    const xx_dotnet_inspect_cli *cli = loader->cli;
    uint8_t *marshaled = NULL;
    uint32_t rid;
    int ok = 0;
    for (rid = 1u; rid <= cli->pRows[15]; ++rid) {
        const uint8_t *row = dn_row(loader, 15, rid);
        uint32_t owner, size;
        uint16_t pack;
        if (!row) return 0;
        pack = xxemul_dotnet_u16(row);
        size = xxemul_dotnet_u32(row + 2);
        row += 6;
        owner = dn_index(&row, cli->pIndexSize[2]);
        if (!owner || owner > program->type_def_count) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        program->types[owner - 1].layout_pack = pack;
        program->types[owner - 1].layout_size = size;
    }
    for (rid = 1u; rid <= cli->pRows[16]; ++rid) {
        const uint8_t *row = dn_row(loader, 16, rid);
        uint32_t offset, field;
        if (!row) return 0;
        offset = xxemul_dotnet_u32(row);
        row += 4;
        field = dn_index(&row, cli->pIndexSize[4]);
        if (!field || field > cli->pRows[4]) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        program->fields[field - 1].layout_offset = offset;
    }
    if (!cli->pRows[28]) {
        for (rid = 0u; rid < program->method_def_count; ++rid)
            if (program->methods[rid].info.flags & 0x2000u) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        return 1;
    }
    if (program->method_def_count) {
        marshaled = (uint8_t *)calloc(program->method_def_count, 1u);
        if (!marshaled) return dn_fail(loader, XXEMUL_STATUS_OUT_OF_MEMORY);
    }
    if (!dn_native_marshal_methods(loader, marshaled) || !dn_native_abi_directives(loader, marshaled)) goto done;
    for (rid = 1u; rid <= cli->pRows[28]; ++rid) {
        const uint8_t *row = dn_row(loader, 28u, rid), *module;
        uint32_t flags, member, name, scope, convention;
        xxemul_dotnet_method *method;
        size_t i;
        uint8_t *types;
        if (!row) goto done;
        flags = xxemul_dotnet_u16(row);
        row += 2u;
        if (!dn_coded_token(loader, 10u, dn_index(&row, cli->nMemberForwardedSize), &member) || (member >> 24) != 6u) {
            dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
            goto done;
        }
        name = dn_index(&row, cli->nStringIndexSize);
        scope = dn_index(&row, cli->pIndexSize[26]);
        convention = flags & 0x0700u;
        if (!scope || scope > cli->pRows[26] || (flags & ~0x3777u) || (flags & 0x0030u) == 0x0030u || (flags & 0x3000u) == 0x3000u || convention > 0x0500u) {
            dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
            goto done;
        }
        method = program->methods + (member & 0xffffffu) - 1u;
        if (method->info.pinvoke || !(method->info.flags & 0x2000u) || !(method->info.flags & 0x10u) || method->info.rva) {
            dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
            goto done;
        }
        method->info.pinvoke = &method->pinvoke;
        method->pinvoke.flags = flags;
        method->pinvoke.entry_point = dn_heap_string(loader, name);
        module = dn_row(loader, 26u, scope);
        if (!module) goto done;
        method->pinvoke.module_name = dn_heap_string(loader, dn_index(&module, cli->nStringIndexSize));
        if (!method->pinvoke.entry_point || !*method->pinvoke.entry_point || !method->pinvoke.module_name || !*method->pinvoke.module_name) {
            dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
            goto done;
        }
        method->pinvoke.return_type = dn_native_type(&method->signature.return_type);
        method->pinvoke.parameter_count = method->signature.parameter_count;
        types = method->signature.parameter_count ? (uint8_t *)malloc(method->signature.parameter_count) : NULL;
        if (method->signature.parameter_count && !types) {
            dn_fail(loader, XXEMUL_STATUS_OUT_OF_MEMORY);
            goto done;
        }
        method->pinvoke.parameter_types = types;
        method->pinvoke.supported = method->signature.parameter_count <= DN_NATIVE_ARGUMENT_LIMIT && method->signature.supported && !method->signature.has_this &&
                                    !method->signature.generic && !method->signature.vararg && !method->signature.explicit_this &&
                                    !marshaled[(member & 0xffffffu) - 1u] && (method->info.impl_flags & 0x87u) == 0x80u &&
                                    (convention == 0x0100u || convention == 0x0200u || convention == 0x0300u);
        if ((method->owner_token >> 24) == 2u && program->types[(method->owner_token & 0xffffffu) - 1u].is_generic) method->pinvoke.supported = 0;
        /* Keep the public provider contract scalar-only. The Windows
         * provider additionally marshals these default-layout arguments. */
        method->windows_marshalling = method->pinvoke.supported;
        if (!dn_native_scalar(&method->signature.return_type, 1)) {
            method->pinvoke.supported = 0;
            if (method->signature.return_type.element_type != 15 && !method->signature.return_type.token) method->windows_marshalling = 0;
        }
        for (i = 0u; i < method->signature.parameter_count; ++i) {
            const xxemul_dotnet_type *type = method->signature.parameters + i;
            types[i] = dn_native_type(type);
            if (dn_native_scalar(type, 0)) continue;
            method->pinvoke.supported = 0;
            if (type->element_type == 14 ||
                (type->element_type == 18 && (type->token >> 24) == 1 && !strcmp(type->name, "System.Text.StringBuilder"))) continue;
            /* Enumerations, pointers, arrays and references to numbers are checked by the call. */
            if (type->element_type == 15 || type->element_type == 29 || (type->token >> 24) == 1) continue;
            if (type->element_type == 16 && type->argument_count == 1) type = type->arguments;
            if (!type->token || (type->token >> 24) == 1) continue;
            if (type->element_type != 17 || (type->token >> 24) != 2 || cli->pRows[3])
                method->windows_marshalling = 0;
        }
    }
    for (rid = 0u; rid < program->method_def_count; ++rid)
        if ((program->methods[rid].info.flags & 0x2000u) && !program->methods[rid].info.pinvoke) {
            dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
            goto done;
        }
    ok = 1;
done:
    free(marshaled);
    return ok;
}

static int dn_load_user_strings(dn_loader *loader)
{
    xxemul_dotnet_program *program = loader->program;
    const xx_dotnet_inspect_cli *cli = loader->cli;
    const uint8_t *heap;
    size_t position = 1, count = 0, total = 0;
    if (!cli->nUSSize) return 1;
    if (cli->nUSSize < 0 || (uint64_t)cli->nUSSize > DN_METADATA_LIMIT || cli->nUSOffset < 0) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
    heap = program->data + (size_t)cli->nUSOffset;
    while (position < (size_t)cli->nUSSize) {
        uint32_t length;
        if (!dn_compressed(heap, (size_t)cli->nUSSize, &position, &length) || !dn_range((size_t)cli->nUSSize, position, length))
            return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        if (length && (!(length & 1u) || length > 0x100000 || heap[position + length - 1] > 1)) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        if (length && ++count > 100000) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        position += length;
    }
    if (!count) return 1;
    program->user_strings = (xxemul_dotnet_string *)calloc(count, sizeof(*program->user_strings));
    if (!program->user_strings) return dn_fail(loader, XXEMUL_STATUS_OUT_OF_MEMORY);
    position = 1;
    while (position < (size_t)cli->nUSSize) {
        uint32_t length, index = (uint32_t)position;
        size_t units, i, used = 0;
        xxemul_dotnet_string *string;
        if (!dn_compressed(heap, (size_t)cli->nUSSize, &position, &length)) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        if (!length) continue;
        units = (length - 1) / 2;
        string = program->user_strings + program->user_string_count++;
        string->offset = index;
        string->text = (char *)malloc(units * 3 + 1);
        if (!string->text) return dn_fail(loader, XXEMUL_STATUS_OUT_OF_MEMORY);
        for (i = 0; i < units; ++i) {
            uint32_t point = xxemul_dotnet_u16(heap + position + i * 2);
            if (point >= 0xd800 && point <= 0xdbff && i + 1 < units) {
                uint32_t low = xxemul_dotnet_u16(heap + position + (i + 1) * 2);
                if (low >= 0xdc00 && low <= 0xdfff) {
                    point = 0x10000 + ((point - 0xd800) << 10) + low - 0xdc00;
                    ++i;
                }
            }
            /* Unpaired UTF-16 units are preserved in the UTF-8 surrogate
             * extension, avoiding collisions between distinct CLR strings. */
            if (point < 0x80) string->text[used++] = (char)point;
            else if (point < 0x800) {
                string->text[used++] = (char)(0xc0 | (point >> 6));
                string->text[used++] = (char)(0x80 | (point & 63));
            } else if (point < 0x10000) {
                string->text[used++] = (char)(0xe0 | (point >> 12));
                string->text[used++] = (char)(0x80 | ((point >> 6) & 63));
                string->text[used++] = (char)(0x80 | (point & 63));
            } else {
                string->text[used++] = (char)(0xf0 | (point >> 18));
                string->text[used++] = (char)(0x80 | ((point >> 12) & 63));
                string->text[used++] = (char)(0x80 | ((point >> 6) & 63));
                string->text[used++] = (char)(0x80 | (point & 63));
            }
        }
        string->text[used] = 0;
        string->size = used;
        if (used > DN_METADATA_LIMIT - total || !dn_work(loader, used)) return dn_fail(loader, XXEMUL_STATUS_INVALID_IMAGE);
        total += used;
        position += length;
    }
    return 1;
}

void xxemul_dotnet_destroy(xxemul_dotnet_program *program)
{
    size_t i, j;
    if (!program) return;
    if (program->methods)
        for (i = 0; i < program->method_count; ++i) {
            xxemul_dotnet_method *method = program->methods + i;
            free((char *)method->info.name);
            free((char *)method->info.signature);
            free((char *)method->info.selector);
            free((char *)method->pinvoke.module_name);
            free((char *)method->pinvoke.entry_point);
            free((void *)method->pinvoke.parameter_types);
            dn_signature_free(&method->signature);
            if (method->locals)
                for (j = 0; j < method->local_count; ++j) dn_type_free(method->locals + j);
            free(method->locals);
            free(method->clauses);
        }
    if (program->types)
        for (i = 0; i < program->type_count; ++i) {
            if (i < program->type_def_count + program->type_ref_count) free(program->types[i].name);
            if (i < program->type_def_count) free(program->types[i].enum_members);
        }
    if (program->fields)
        for (i = 0; i < program->field_count; ++i) {
            free(program->fields[i].name);
            dn_type_free(&program->fields[i].type);
        }
    if (program->field_refs)
        for (i = 0; i < program->field_ref_count; ++i) {
            free(program->field_refs[i].name);
            dn_type_free(&program->field_refs[i].type);
        }
    if (program->user_strings)
        for (i = 0; i < program->user_string_count; ++i) free(program->user_strings[i].text);
    if (program->resources)
        for (i = 0; i < program->resource_count; ++i) free((char *)program->resources[i].name);
    if (program->assembly_refs)
        for (i = 0; i < program->assembly_ref_count; ++i) {
            free((char *)program->assembly_refs[i].name);
            free((char *)program->assembly_refs[i].culture);
        }
    free(program->methods);
    free(program->local_attributes);
    free(program->memberref_map);
    free(program->methodspec_map);
    if (program->method_specs)
        for (i = 0; i < program->methodspec_count; ++i) {
            for (j = 0; j < program->method_specs[i].argument_count; ++j)
                dn_type_free(program->method_specs[i].arguments + j);
            free(program->method_specs[i].arguments);
        }
    if (program->type_specs)
        for (i = 0; i < program->type_spec_count; ++i) dn_type_free(program->type_specs + i);
    free(program->method_specs);
    for (i = 0; i < program->parameter_count; ++i) free(program->parameters[i].name);
    free(program->parameters);
    if (program->generic_params)
        for (i = 0; i < program->generic_param_count; ++i) free(program->generic_params[i].name);
    free(program->generic_params);
    free(program->generic_constraints);
    free(program->type_specs);
    free(program->types_by_name);
    free(program->types);
    free(program->interfaces);
    free(program->method_impls);
    free(program->fields);
    free(program->field_refs);
    free(program->fieldref_map);
    free(program->user_strings);
    free(program->resources);
    free(program->assembly_refs);
    free((char *)program->assembly_identity.name);
    free((char *)program->assembly_identity.culture);
    free(program->module_name);
    free(program->assembly_name);
    free(program->data);
    free(program);
}

static xxemul_dotnet_program *dn_create(const void *data, uint8_t *owned_data, size_t size, xxemul_status *status)
{
    dn_loader loader;
    xxemul_dotnet_program *program = NULL;
    xx_io_device *device = NULL;
    if (status) *status = XXEMUL_STATUS_INVALID_ARGUMENT;
    if ((!data && !owned_data) || !size) {
        free(owned_data);
        return NULL;
    }
    memset(&loader, 0, sizeof(loader));
    loader.status = XXEMUL_STATUS_OK;
    loader.work = DN_WORK_LIMIT;
    if (size > DN_IMAGE_LIMIT || size < 64) {
        loader.status = XXEMUL_STATUS_INVALID_IMAGE;
        goto done;
    }
    program = (xxemul_dotnet_program *)calloc(1, sizeof(*program));
    if (!program) {
        loader.status = XXEMUL_STATUS_OUT_OF_MEMORY;
        goto done;
    }
    loader.program = program;
    loader.cli = &loader.inspection.cli;
    program->size = size;
    if (owned_data) {
        program->data = owned_data;
        owned_data = NULL;
    } else {
        program->data = (uint8_t *)malloc(size);
        if (!program->data) {
            loader.status = XXEMUL_STATUS_OUT_OF_MEMORY;
            goto done;
        }
        memcpy(program->data, data, size);
    }
    device = xx_io_mem_open_ro(program->data, size);
    if (!device) {
        loader.status = XXEMUL_STATUS_OUT_OF_MEMORY;
        goto done;
    }
    if (!xx_dotnet_inspect_analyze_from_device(&loader.inspection, device, 0, NULL)) {
        loader.status = XXEMUL_STATUS_INVALID_IMAGE;
        goto done;
    }
    if (!dn_validate_image(&loader) || !dn_validate_tables(&loader) || !dn_validate_pointers(&loader) || !dn_load_types(&loader) || !dn_load_member_owners(&loader) ||
        !dn_load_enum_kinds(&loader) || !dn_load_type_specs(&loader) || !dn_load_fields(&loader) || !dn_validate_value_types(&loader) ||
        !dn_load_field_data(&loader) || !dn_load_methods(&loader) ||
        !dn_load_generic_params(&loader) || !dn_load_pinvokes(&loader) || !dn_load_user_strings(&loader) ||
        !dn_load_assembly_metadata(&loader) || !dn_load_enum_names(&loader) || !dn_load_resources(&loader)) {
        if (loader.status == XXEMUL_STATUS_OK) loader.status = XXEMUL_STATUS_INVALID_IMAGE;
        goto done;
    }
    dn_index_class_names(program);
done:
    free(owned_data);
    free(loader.type_visiting);
    free(loader.field_owners);
    free(loader.method_owners);
    xx_dotnet_inspect_free(&loader.inspection);
    if (device) xx_io_close(device);
    if (loader.status != XXEMUL_STATUS_OK) {
        xxemul_dotnet_destroy(program);
        program = NULL;
    }
    if (status) *status = loader.status;
    return program;
}

xxemul_dotnet_program *xxemul_dotnet_create(const void *data, size_t size, xxemul_status *status)
{
    return dn_create(data, NULL, size, status);
}

xxemul_dotnet_program *xxemul_dotnet_create_file(const char *path, xxemul_status *status)
{
    xx_io_device *file;
    int64_t length;
    uint8_t *data;
    if (status) *status = XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!path) return NULL;
    file = xx_io_file_open(path, "rb");
    if (!file) {
        if (status) *status = XXEMUL_STATUS_IO_ERROR;
        return NULL;
    }
    length = xx_io_total_size(file);
    if (length < 0 || (uint64_t)length > DN_IMAGE_LIMIT) {
        xx_io_close(file);
        if (status) *status = XXEMUL_STATUS_IO_ERROR;
        return NULL;
    }
    data = (uint8_t *)malloc(length ? (size_t)length : 1);
    if (!data) {
        xx_io_close(file);
        if (status) *status = XXEMUL_STATUS_OUT_OF_MEMORY;
        return NULL;
    }
    if (!xx_io_read_at(file, 0, data, (size_t)length)) {
        free(data);
        xx_io_close(file);
        if (status) *status = XXEMUL_STATUS_IO_ERROR;
        return NULL;
    }
    xx_io_close(file);
    /* The file buffer is already private and can back parsed IL directly. */
    return dn_create(NULL, data, (size_t)length, status);
}

#include "xxemul_dotnet_link.inc"

static const uint8_t dn_managed_library[] = {
#include "xxemul_dotnet_managed.inc"
};
xxemul_dotnet_program *xxemul_dotnet_with_library(const xxemul_dotnet_program *program, int files, xxemul_status *status)
{
    return xxemul_dotnet_link(program, files, dn_managed_library, sizeof(dn_managed_library), status);
}

const char *xxemul_dotnet_assembly_name(const xxemul_dotnet_program *program)
{
    return program ? program->assembly_name : NULL;
}
const char *xxemul_dotnet_module_name(const xxemul_dotnet_program *program)
{
    return program ? program->module_name : NULL;
}
unsigned xxemul_dotnet_pointer_size(const xxemul_dotnet_program *program)
{
    return program ? program->pointer_size : 0u;
}
const xxemul_dotnet_assembly_info *xxemul_dotnet_assembly_identity(const xxemul_dotnet_program *program)
{
    return program && program->assembly_identity.token ? &program->assembly_identity : NULL;
}
size_t xxemul_dotnet_assembly_ref_count(const xxemul_dotnet_program *program)
{
    return program ? program->assembly_ref_count : 0;
}
const xxemul_dotnet_assembly_info *xxemul_dotnet_assembly_ref_at(const xxemul_dotnet_program *program, size_t index)
{
    return program && index < program->assembly_ref_count ? program->assembly_refs + index : NULL;
}
const uint8_t *xxemul_dotnet_data(const xxemul_dotnet_program *program, size_t *size)
{
    if (size) *size = program ? program->size : 0;
    return program ? program->data : NULL;
}
size_t xxemul_dotnet_resource_count(const xxemul_dotnet_program *program)
{
    return program ? program->resource_count : 0;
}
const xxemul_dotnet_resource_info *xxemul_dotnet_resource_at(const xxemul_dotnet_program *program, size_t index)
{
    return program && index < program->resource_count ? program->resources + index : NULL;
}
const xxemul_dotnet_resource_info *xxemul_dotnet_resource_find(const xxemul_dotnet_program *program, const char *name)
{
    size_t i;
    const xxemul_dotnet_resource_info *found = NULL;
    if (!program || !name) return NULL;
    for (i = 0; i < program->resource_count; ++i)
        if (!strcmp(program->resources[i].name, name)) {
            /* Duplicate resource names are ambiguous rather than silently taking
             * an attacker-controlled earlier/later payload. */
            if (found) return NULL;
            found = program->resources + i;
        }
    return found;
}
const uint8_t *xxemul_dotnet_field_data(const xxemul_dotnet_program *program, uint32_t token, size_t *size)
{
    uint32_t rid = token & 0xffffff;
    const xxemul_dotnet_field *field;
    if (size) *size = 0;
    if (!program || (token >> 24) != 4 || !rid || rid > program->field_count) return NULL;
    field = program->fields + rid - 1;
    if (!field->initial_data) return NULL;
    if (size) *size = field->initial_data_size;
    return field->initial_data;
}
const xxemul_dotnet_field_info *xxemul_dotnet_field_info_token(const xxemul_dotnet_program *program, uint32_t token)
{
    uint32_t rid = token & 0xffffff;
    size_t index;
    if (!program || !rid) return NULL;
    if ((token >> 24) == 4) return rid <= program->field_count ? &program->fields[rid - 1].info : NULL;
    if ((token >> 24) != 10 || rid > program->memberref_count) return NULL;
    index = program->fieldref_map[rid - 1];
    return index < program->field_ref_count ? &program->field_refs[index].info : NULL;
}
uint32_t xxemul_dotnet_entry_point_token(const xxemul_dotnet_program *program)
{
    return program ? program->entry_point_token : 0;
}
size_t xxemul_dotnet_entry_point(const xxemul_dotnet_program *program)
{
    return xxemul_dotnet_resolve_token(program, xxemul_dotnet_entry_point_token(program));
}
size_t xxemul_dotnet_code_offset(const xxemul_dotnet_program *program, size_t method_index)
{
    if (!program || method_index >= program->method_count || !program->methods[method_index].code) return SIZE_MAX;
    return (size_t)(program->methods[method_index].code - program->data);
}

size_t xxemul_dotnet_method_count(const xxemul_dotnet_program *program)
{
    return program ? program->method_count : 0;
}
const xxemul_dotnet_method_info *xxemul_dotnet_method_info_at(const xxemul_dotnet_program *program, size_t index)
{
    return program && index < program->method_count ? &program->methods[index].info : NULL;
}
size_t xxemul_dotnet_exception_clause_count(const xxemul_dotnet_program *program, size_t index)
{
    return program && index < program->method_count ? program->methods[index].clause_count : 0;
}
const xxemul_dotnet_exception_clause *xxemul_dotnet_exception_clause_at(const xxemul_dotnet_program *program, size_t method, size_t index)
{
    return program && method < program->method_count && index < program->methods[method].clause_count ? program->methods[method].clauses + index : NULL;
}
size_t xxemul_dotnet_find_method(const xxemul_dotnet_program *program, const char *selector)
{
    size_t i, fallback = SIZE_MAX;
    if (!program || !selector) return SIZE_MAX;
    for (i = 0; i < program->method_count; ++i)
        if (!strcmp(program->methods[i].info.selector, selector)) {
            if (program->methods[i].info.is_defined) return i;
            if (fallback == SIZE_MAX) fallback = i;
        }
    return fallback;
}
size_t xxemul_dotnet_resolve_token(const xxemul_dotnet_program *program, uint32_t token)
{
    uint32_t rid = token & 0xffffff;
    size_t index;
    if (!program || !rid) return SIZE_MAX;
    if ((token >> 24) == 6) return rid <= program->method_def_count ? rid - 1 : SIZE_MAX;
    if ((token >> 24) == 0x2b) return rid <= program->methodspec_count ? program->methodspec_map[rid - 1] : SIZE_MAX;
    if ((token >> 24) != 10 || rid > program->memberref_count) return SIZE_MAX;
    index = program->memberref_map[rid - 1];
    if (index != SIZE_MAX && program->methods[index].local_reference) {
        size_t local = xxemul_dotnet_find_method(program, program->methods[index].info.selector);
        if (local != SIZE_MAX && program->methods[local].info.is_defined) return local;
    }
    return index;
}
const char *xxemul_dotnet_type_name(const xxemul_dotnet_program *program, uint32_t token)
{
    size_t index;
    if (!program) return NULL;
    index = dn_type_index(program, token);
    return index != SIZE_MAX ? program->types[index].name : NULL;
}
const char *xxemul_dotnet_user_string(const xxemul_dotnet_program *program, uint32_t token, size_t *size)
{
    size_t low = 0, high;
    uint32_t offset = token & 0xffffff;
    if (size) *size = 0;
    if (!program || (token >> 24) != 0x70 || !offset) return NULL;
    high = program->user_string_count;
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        if (program->user_strings[middle].offset < offset) low = middle + 1;
        else high = middle;
    }
    if (low >= program->user_string_count || program->user_strings[low].offset != offset) return NULL;
    if (size) *size = program->user_strings[low].size;
    return program->user_strings[low].text;
}

static size_t dn_disassembly_resolver(void *context, const xxbyte_instruction *instruction, uint32_t operand_index, char *buffer, size_t buffer_size)
{
    const xxemul_dotnet_program *program = (const xxemul_dotnet_program *)context;
    const xxbyte_operand *operand;
    uint32_t token;
    const char *text = NULL;
    size_t index;
    if (operand_index >= instruction->operand_count || !buffer_size) return 0;
    operand = instruction->operands + operand_index;
    if (operand->type != XXBYTE_OPERAND_TOKEN) return 0;
    token = (uint32_t)operand->value;
    if ((token >> 24) == 0x70) {
        size_t size;
        text = xxemul_dotnet_user_string(program, token, &size);
        if (text) {
            int length = snprintf(buffer, buffer_size, "\"%.*s\"", (int)(size > 256 ? 256 : size), text);
            return length > 0 ? (size_t)length : 0;
        }
    } else if ((index = xxemul_dotnet_resolve_token(program, token)) != SIZE_MAX) text = program->methods[index].info.selector;
    else if ((token >> 24) == 4 && (token & 0xffffff) && (token & 0xffffff) <= program->field_count) text = program->fields[(token & 0xffffff) - 1].name;
    else text = xxemul_dotnet_type_name(program, token);
    if (text) {
        int length = snprintf(buffer, buffer_size, "%s", text);
        return length > 0 ? (size_t)length : 0;
    }
    return 0;
}
xxemul_status xxemul_dotnet_disassemble(const xxemul_dotnet_program *program, size_t method_index, uint32_t byte_offset, char *text, size_t text_size,
                                        uint32_t *instruction_size)
{
    const xxemul_dotnet_method *method;
    xxbyte_instruction instruction;
    if (instruction_size) *instruction_size = 0;
    if (text && text_size) text[0] = 0;
    if (!program || method_index >= program->method_count || !text || !text_size || !instruction_size) return XXEMUL_STATUS_INVALID_ARGUMENT;
    method = program->methods + method_index;
    if (!method->code || byte_offset >= method->info.code_size) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (xxbyte_decode(XXBYTE_FAMILY_DOTNET, XXBYTE_DOTNET_MODE_DEFAULT, method->code + byte_offset, method->info.code_size - byte_offset, byte_offset, &instruction) !=
        XXBYTE_STATUS_OK)
        return XXEMUL_STATUS_DECODE_ERROR;
    if (!xxbyte_format_ex(&instruction, XXBYTE_FORMAT_DEFAULT, dn_disassembly_resolver, (void *)program, text, text_size)) return XXEMUL_STATUS_DECODE_ERROR;
    *instruction_size = instruction.size;
    return XXEMUL_STATUS_OK;
}
