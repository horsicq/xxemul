/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* FAT12/16/32 volume driver over an xx_io_device image. See xxemul_fat.h. */

#include "xxemul_fat.h"
#include <xxfclib/io/xx_io.h>

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdlib.h>

#define SECTOR_DIRENT 32u
#define ATTR_LFN 0x0Fu

struct xxemul_fat {
    xx_io_device *image;
    int writable;
    xxemul_fat_type type;

    uint32_t bytes_per_sector;
    uint32_t sectors_per_cluster;
    uint32_t bytes_per_cluster;
    uint32_t reserved_sectors;
    uint32_t num_fats;
    uint32_t fat_size_sectors;   /* sectors per single FAT */
    uint32_t root_entry_count;   /* FAT12/16 */
    uint32_t total_sectors;
    uint32_t root_dir_sectors;   /* FAT12/16 root region size in sectors */
    uint32_t first_data_sector;
    uint32_t cluster_count;      /* number of data clusters */
    uint32_t root_cluster;       /* FAT32 */
    uint32_t fat_start_sector;   /* == reserved_sectors */
    uint32_t fsinfo_sector;      /* FAT32, 0 if none */
    uint32_t eoc_value;          /* end-of-chain marker written for this type */
    char label[12];
};

struct xxemul_fat_file {
    xxemul_fat *fat;
    uint32_t first_cluster;
    uint32_t size;
    uint64_t pos;
    unsigned flags;
    int64_t dirent_offset;       /* abs image offset of the 32-byte entry (-1 none) */
    uint16_t date, time;
    uint8_t attr;
    int dirty;                   /* directory entry needs flush */
};

/* Directory location: either the fixed FAT12/16 root region, or a cluster chain. */
typedef struct {
    int fixed_root;
    int64_t fixed_offset;        /* abs byte offset of fixed root region */
    uint32_t fixed_count;        /* entries in fixed root */
    uint32_t start_cluster;      /* chain dirs (and FAT32 root) */
} fat_dir_ctx;

struct xxemul_fat_dir {
    xxemul_fat *fat;
    fat_dir_ctx ctx;
    /* cursor */
    int fixed_root;
    uint32_t fixed_index;
    uint32_t cluster;
    uint32_t off_in_cluster;
    int done;
};

/* ----------------------------------------------------------------- raw I/O */

static int img_read(xxemul_fat *fat, int64_t offset, void *buf, uint32_t n)
{
    if (xx_io_seek64(fat->image, offset, 0) != 0) return -1;
    uint8_t *p = (uint8_t *)buf;
    uint32_t left = n;
    while (left) {
        ssize_t got = xx_io_read(fat->image, p, left);
        if (got <= 0) return -1;
        p += got;
        left -= (uint32_t)got;
    }
    return 0;
}

static int img_write(xxemul_fat *fat, int64_t offset, const void *buf, uint32_t n)
{
    if (!fat->writable) return -1;
    if (xx_io_seek64(fat->image, offset, 0) != 0) return -1;
    const uint8_t *p = (const uint8_t *)buf;
    uint32_t left = n;
    while (left) {
        ssize_t put = xx_io_write(fat->image, p, left);
        if (put <= 0) return -1;
        p += put;
        left -= (uint32_t)put;
    }
    return 0;
}

static int img_zero(xxemul_fat *fat, int64_t offset, uint32_t n)
{
    uint8_t z[512];
    memset(z, 0, sizeof(z));
    while (n) {
        uint32_t chunk = n < sizeof(z) ? n : (uint32_t)sizeof(z);
        if (img_write(fat, offset, z, chunk) != 0) return -1;
        offset += chunk;
        n -= chunk;
    }
    return 0;
}

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

/* --------------------------------------------------------------- geometry */

static int64_t cluster_to_offset(const xxemul_fat *fat, uint32_t cluster)
{
    uint32_t sector = fat->first_data_sector + (cluster - 2u) * fat->sectors_per_cluster;
    return (int64_t)sector * fat->bytes_per_sector;
}

static uint32_t eoc_threshold(const xxemul_fat *fat)
{
    if (fat->type == XXEMUL_FAT_TYPE_FAT12) return 0x0FF8u;
    if (fat->type == XXEMUL_FAT_TYPE_FAT16) return 0xFFF8u;
    return 0x0FFFFFF8u;
}

static int cluster_is_eoc(const xxemul_fat *fat, uint32_t v)
{
    return v >= eoc_threshold(fat);
}

/* ------------------------------------------------------------- FAT access */

static uint32_t fat_get(xxemul_fat *fat, uint32_t cluster)
{
    int64_t base = (int64_t)fat->fat_start_sector * fat->bytes_per_sector;
    if (fat->type == XXEMUL_FAT_TYPE_FAT12) {
        uint32_t fo = cluster + (cluster >> 1); /* cluster * 3 / 2 */
        uint8_t b[2];
        if (img_read(fat, base + fo, b, 2) != 0) return fat->eoc_value;
        uint16_t w = rd16(b);
        return (cluster & 1u) ? (uint32_t)(w >> 4) : (uint32_t)(w & 0x0FFFu);
    }
    if (fat->type == XXEMUL_FAT_TYPE_FAT16) {
        uint8_t b[2];
        if (img_read(fat, base + (int64_t)cluster * 2, b, 2) != 0) return fat->eoc_value;
        return rd16(b);
    }
    uint8_t b[4];
    if (img_read(fat, base + (int64_t)cluster * 4, b, 4) != 0) return fat->eoc_value;
    return rd32(b) & 0x0FFFFFFFu;
}

static int fat_set_one(xxemul_fat *fat, uint32_t fat_index, uint32_t cluster, uint32_t value)
{
    int64_t base = (int64_t)(fat->fat_start_sector + fat_index * fat->fat_size_sectors) * fat->bytes_per_sector;
    if (fat->type == XXEMUL_FAT_TYPE_FAT12) {
        uint32_t fo = cluster + (cluster >> 1);
        uint8_t b[2];
        if (img_read(fat, base + fo, b, 2) != 0) return -1;
        uint16_t w = rd16(b);
        if (cluster & 1u) w = (uint16_t)((w & 0x000Fu) | ((value & 0x0FFFu) << 4));
        else w = (uint16_t)((w & 0xF000u) | (value & 0x0FFFu));
        wr16(b, w);
        return img_write(fat, base + fo, b, 2);
    }
    if (fat->type == XXEMUL_FAT_TYPE_FAT16) {
        uint8_t b[2];
        wr16(b, (uint16_t)value);
        return img_write(fat, base + (int64_t)cluster * 2, b, 2);
    }
    uint8_t b[4];
    if (img_read(fat, base + (int64_t)cluster * 4, b, 4) != 0) return -1;
    uint32_t keep = rd32(b) & 0xF0000000u;
    wr32(b, keep | (value & 0x0FFFFFFFu));
    return img_write(fat, base + (int64_t)cluster * 4, b, 4);
}

static int fat_set(xxemul_fat *fat, uint32_t cluster, uint32_t value)
{
    for (uint32_t i = 0; i < fat->num_fats; ++i)
        if (fat_set_one(fat, i, cluster, value) != 0) return -1;
    return 0;
}

static uint32_t fat_count_free(xxemul_fat *fat)
{
    uint32_t free_count = 0;
    for (uint32_t c = 2; c < fat->cluster_count + 2u; ++c)
        if (fat_get(fat, c) == 0) ++free_count;
    return free_count;
}

/* Allocate a free cluster, mark EOC, optionally zero its data. Returns 0 if none. */
static uint32_t cluster_alloc(xxemul_fat *fat, int zero_data)
{
    for (uint32_t c = 2; c < fat->cluster_count + 2u; ++c) {
        if (fat_get(fat, c) == 0) {
            if (fat_set(fat, c, fat->eoc_value) != 0) return 0;
            if (zero_data && img_zero(fat, cluster_to_offset(fat, c), fat->bytes_per_cluster) != 0) return 0;
            return c;
        }
    }
    return 0;
}

static void fsinfo_update(xxemul_fat *fat)
{
    if (fat->type != XXEMUL_FAT_TYPE_FAT32 || !fat->fsinfo_sector || !fat->writable) return;
    uint8_t s[512];
    int64_t off = (int64_t)fat->fsinfo_sector * fat->bytes_per_sector;
    if (img_read(fat, off, s, 512) != 0) return;
    if (rd32(s) != 0x41615252u || rd32(s + 484) != 0x61417272u) return; /* lead + struct sig */
    wr32(s + 488, fat_count_free(fat)); /* free count */
    wr32(s + 492, 0xFFFFFFFFu);         /* next free hint: unknown */
    img_write(fat, off, s, 512);
}

/* --------------------------------------------------------------- 8.3 names */

/* Convert an 11-byte raw directory name to "NAME.EXT". */
static void name_from_raw(const uint8_t raw[11], char out[13])
{
    char base[9], ext[4];
    int bl = 0, el = 0;
    for (int i = 0; i < 8; ++i)
        if (raw[i] != ' ') { base[bl++] = (char)raw[i]; }
    for (int i = 8; i < 11; ++i)
        if (raw[i] != ' ') { ext[el++] = (char)raw[i]; }
    base[bl] = 0; ext[el] = 0;
    if (bl && (uint8_t)base[0] == 0x05) base[0] = '\xE5'; /* KANJI lead restore */
    int o = 0;
    for (int i = 0; i < bl; ++i) out[o++] = base[i];
    if (el) { out[o++] = '.'; for (int i = 0; i < el; ++i) out[o++] = ext[i]; }
    out[o] = 0;
}

static char upcase(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c; }

/* Convert "NAME.EXT" to 11-byte space-padded raw. Returns 0 on success. */
static int name_to_raw(const char *name, uint8_t raw[11])
{
    memset(raw, ' ', 11);
    int i = 0, n = 0;
    /* base */
    while (name[i] && name[i] != '.') {
        if (n >= 8) return -1;
        raw[n++] = (uint8_t)upcase(name[i++]);
    }
    if (n == 0) return -1;
    if (name[i] == '.') {
        ++i;
        int e = 0;
        while (name[i]) {
            if (e >= 3) return -1;
            raw[8 + e] = (uint8_t)upcase(name[i++]);
            ++e;
        }
    }
    if (raw[0] == 0xE5) raw[0] = 0x05;
    return 0;
}

/* ------------------------------------------------------------ dir iterate */

/* Low-level cursor over a directory's 32-byte slots. Returns:
 *  1  slot read into `entry` (abs offset in *offset)
 *  0  end of directory
 * -1  I/O error
 * Advances the cursor. For chain dirs, `extend` allows allocating a new
 * cluster when the end is reached (used for inserting entries). */
typedef struct {
    xxemul_fat *fat;
    int fixed_root;
    int64_t fixed_offset;
    uint32_t fixed_count;
    uint32_t fixed_index;
    uint32_t cluster;
    uint32_t off_in_cluster;
    int ended;
} dir_cursor;

static void dir_cursor_init(dir_cursor *c, xxemul_fat *fat, const fat_dir_ctx *ctx)
{
    memset(c, 0, sizeof(*c));
    c->fat = fat;
    c->fixed_root = ctx->fixed_root;
    c->fixed_offset = ctx->fixed_offset;
    c->fixed_count = ctx->fixed_count;
    c->cluster = ctx->start_cluster;
    c->off_in_cluster = 0;
    c->fixed_index = 0;
}

static int dir_cursor_next(dir_cursor *c, uint8_t entry[32], int64_t *offset, int extend)
{
    xxemul_fat *fat = c->fat;
    if (c->fixed_root) {
        if (c->fixed_index >= c->fixed_count) return 0;
        int64_t off = c->fixed_offset + (int64_t)c->fixed_index * SECTOR_DIRENT;
        if (img_read(fat, off, entry, 32) != 0) return -1;
        *offset = off;
        c->fixed_index++;
        return 1;
    }
    if (c->ended) return 0;
    if (c->cluster < 2 || cluster_is_eoc(fat, c->cluster)) return 0;
    if (c->off_in_cluster >= fat->bytes_per_cluster) {
        uint32_t next = fat_get(fat, c->cluster);
        if (cluster_is_eoc(fat, next) || next < 2) {
            if (!extend) { c->ended = 1; return 0; }
            uint32_t nc = cluster_alloc(fat, 1);
            if (!nc) { c->ended = 1; return 0; }
            if (fat_set(fat, c->cluster, nc) != 0) return -1;
            next = nc;
        }
        c->cluster = next;
        c->off_in_cluster = 0;
    }
    int64_t off = cluster_to_offset(fat, c->cluster) + c->off_in_cluster;
    if (img_read(fat, off, entry, 32) != 0) return -1;
    *offset = off;
    c->off_in_cluster += SECTOR_DIRENT;
    return 1;
}

static void root_ctx(xxemul_fat *fat, fat_dir_ctx *ctx)
{
    memset(ctx, 0, sizeof(*ctx));
    if (fat->type == XXEMUL_FAT_TYPE_FAT32) {
        ctx->fixed_root = 0;
        ctx->start_cluster = fat->root_cluster;
    } else {
        ctx->fixed_root = 1;
        ctx->fixed_offset = (int64_t)(fat->reserved_sectors + fat->num_fats * fat->fat_size_sectors) * fat->bytes_per_sector;
        ctx->fixed_count = fat->root_entry_count;
    }
}

static void fill_entry(const uint8_t raw[32], int64_t offset, xxemul_fat_entry *out)
{
    (void)offset;
    name_from_raw(raw, out->name);
    out->attributes = raw[11];
    out->dos_time = rd16(raw + 22);
    out->dos_date = rd16(raw + 24);
    out->first_cluster = (uint32_t)rd16(raw + 26) | ((uint32_t)rd16(raw + 20) << 16);
    out->size = rd32(raw + 28);
}

/* Find an entry named `raw11` in a directory. On success returns 1 and fills
 * the 32-byte entry and its absolute offset. 0 = not found, -1 = error. */
static int dir_find(xxemul_fat *fat, const fat_dir_ctx *ctx, const uint8_t raw11[11],
                    uint8_t out_entry[32], int64_t *out_offset)
{
    dir_cursor c;
    dir_cursor_init(&c, fat, ctx);
    uint8_t e[32];
    int64_t off;
    int r;
    while ((r = dir_cursor_next(&c, e, &off, 0)) == 1) {
        if (e[0] == 0x00) return 0;        /* no more entries */
        if (e[0] == 0xE5) continue;        /* deleted */
        if ((e[11] & ATTR_LFN) == ATTR_LFN) continue; /* LFN part */
        if (memcmp(e, raw11, 11) == 0) {
            memcpy(out_entry, e, 32);
            *out_offset = off;
            return 1;
        }
    }
    return r < 0 ? -1 : 0;
}

/* Resolve a path to its entry (and the parent directory it lives in).
 * want_parent_only: resolve up to the last component's parent; *leaf receives
 * the final component name (raw 11). Returns DOS error code. */
static uint16_t split_last(const char *path, char *parent, size_t pcap, char *leaf, size_t lcap)
{
    /* normalize separators into parent/leaf */
    size_t len = strlen(path);
    /* strip trailing separators */
    while (len && (path[len - 1] == '\\' || path[len - 1] == '/')) --len;
    if (len == 0) return XXEMUL_FAT_ERR_PATH_NOT_FOUND;
    size_t cut = len;
    while (cut > 0 && path[cut - 1] != '\\' && path[cut - 1] != '/') --cut;
    size_t leaf_len = len - cut;
    if (leaf_len == 0 || leaf_len >= lcap) return XXEMUL_FAT_ERR_PATH_NOT_FOUND;
    memcpy(leaf, path + cut, leaf_len);
    leaf[leaf_len] = 0;
    size_t parent_len = cut ? cut - 1 : 0;
    if (parent_len >= pcap) return XXEMUL_FAT_ERR_PATH_NOT_FOUND;
    memcpy(parent, path, parent_len);
    parent[parent_len] = 0;
    return XXEMUL_FAT_OK;
}

/* Walk a directory path (no leaf file) and return its ctx. Empty path = root. */
static uint16_t resolve_dir(xxemul_fat *fat, const char *path, fat_dir_ctx *out)
{
    fat_dir_ctx cur;
    root_ctx(fat, &cur);
    const char *p = path;
    while (*p == '\\' || *p == '/') ++p;
    char comp[16];
    while (*p) {
        size_t n = 0;
        while (*p && *p != '\\' && *p != '/') {
            if (n < sizeof(comp) - 1) comp[n] = *p;
            ++n; ++p;
        }
        comp[n < sizeof(comp) ? n : sizeof(comp) - 1] = 0;
        while (*p == '\\' || *p == '/') ++p;
        if (comp[0] == 0) continue;
        uint8_t raw[11];
        if (name_to_raw(comp, raw) != 0) return XXEMUL_FAT_ERR_PATH_NOT_FOUND;
        uint8_t e[32];
        int64_t off;
        int r = dir_find(fat, &cur, raw, e, &off);
        if (r < 0) return XXEMUL_FAT_ERR_PATH_NOT_FOUND;
        if (r == 0) return XXEMUL_FAT_ERR_PATH_NOT_FOUND;
        if (!(e[11] & XXEMUL_FAT_ATTR_DIRECTORY)) return XXEMUL_FAT_ERR_PATH_NOT_FOUND;
        uint32_t fc = (uint32_t)rd16(e + 26) | ((uint32_t)rd16(e + 20) << 16);
        memset(&cur, 0, sizeof(cur));
        cur.fixed_root = 0;
        cur.start_cluster = fc ? fc : fat->root_cluster; /* ".." to root on FAT32 may be 0 */
        if (fc == 0) {
            /* ".." pointing at FAT32 root is stored as 0; treat as root */
            root_ctx(fat, &cur);
        }
    }
    *out = cur;
    return XXEMUL_FAT_OK;
}

/* Resolve a full path to its entry + abs offset + parent ctx. */
static uint16_t resolve_entry(xxemul_fat *fat, const char *path, uint8_t out_entry[32],
                              int64_t *out_offset, fat_dir_ctx *out_parent)
{
    char parent[260], leaf[16];
    uint16_t err = split_last(path, parent, sizeof(parent), leaf, sizeof(leaf));
    if (err) return err;
    fat_dir_ctx pctx;
    err = resolve_dir(fat, parent, &pctx);
    if (err) return err;
    if (out_parent) *out_parent = pctx;   /* valid even when the leaf is absent */
    uint8_t raw[11];
    if (name_to_raw(leaf, raw) != 0) return XXEMUL_FAT_ERR_FILE_NOT_FOUND;
    uint8_t e[32];
    int64_t off;
    int r = dir_find(fat, &pctx, raw, e, &off);
    if (r < 0) return XXEMUL_FAT_ERR_FILE_NOT_FOUND;
    if (r == 0) return XXEMUL_FAT_ERR_FILE_NOT_FOUND;
    memcpy(out_entry, e, 32);
    *out_offset = off;
    return XXEMUL_FAT_OK;
}

/* Find a free directory slot (0x00 or 0xE5), extending a chain dir if needed.
 * Returns abs offset in *slot. DOS error on failure. */
static uint16_t dir_alloc_slot(xxemul_fat *fat, const fat_dir_ctx *ctx, int64_t *slot)
{
    dir_cursor c;
    dir_cursor_init(&c, fat, ctx);
    uint8_t e[32];
    int64_t off;
    int r;
    while ((r = dir_cursor_next(&c, e, &off, 1)) == 1) {
        if (e[0] == 0x00 || e[0] == 0xE5) { *slot = off; return XXEMUL_FAT_OK; }
    }
    if (r < 0) return XXEMUL_FAT_ERR_SECTOR_NOT_FOUND;
    return XXEMUL_FAT_ERR_DISK_FULL; /* fixed root full, or no cluster */
}

/* ---------------------------------------------------------------- opening */

static uint32_t detect_fat_type(uint32_t cluster_count)
{
    if (cluster_count < 4085) return XXEMUL_FAT_TYPE_FAT12;
    if (cluster_count < 65525) return XXEMUL_FAT_TYPE_FAT16;
    return XXEMUL_FAT_TYPE_FAT32;
}

static xxemul_fat *open_volume(struct xx_io_device *image, int writable, int atari)
{
    if (!image) return NULL;
    uint8_t bs[512];
    xxemul_fat tmp;
    memset(&tmp, 0, sizeof(tmp));
    tmp.image = image;
    tmp.writable = 1; /* for img_read; adjusted below */
    if (img_read(&tmp, 0, bs, 512) != 0) return NULL;

    uint32_t bps = rd16(bs + 11);
    uint32_t spc = bs[13];
    uint32_t reserved = rd16(bs + 14);
    uint32_t nfats = bs[16];
    uint32_t root_entries = rd16(bs + 17);
    uint32_t tot16 = rd16(bs + 19);
    uint32_t fatsz16 = rd16(bs + 22);
    uint32_t tot32 = rd32(bs + 32);
    uint32_t fatsz32 = rd32(bs + 36);

    if (bps != 512 && bps != 1024 && bps != 2048 && bps != 4096) return NULL;
    if (spc == 0 || (spc & (spc - 1)) != 0) return NULL;
    if (atari) {
        reserved = 1;
        nfats = 2;
    }
    if (nfats == 0 || reserved == 0) return NULL;

    uint32_t fatsz = fatsz16 ? fatsz16 : fatsz32;
    uint32_t total = tot16 ? tot16 : tot32;
    if (fatsz == 0 || total == 0) return NULL;

    uint32_t root_dir_sectors = ((root_entries * 32u) + (bps - 1u)) / bps;
    uint32_t first_data = reserved + nfats * fatsz + root_dir_sectors;
    if (first_data >= total) return NULL;
    uint32_t data_sectors = total - first_data;
    uint32_t cluster_count = data_sectors / spc;

    xxemul_fat *fat = (xxemul_fat *)calloc(1, sizeof(*fat));
    if (!fat) return NULL;
    fat->image = image;
    fat->writable = writable ? 1 : 0;
    fat->bytes_per_sector = bps;
    fat->sectors_per_cluster = spc;
    fat->bytes_per_cluster = bps * spc;
    fat->reserved_sectors = reserved;
    fat->num_fats = nfats;
    fat->fat_size_sectors = fatsz;
    fat->root_entry_count = root_entries;
    fat->total_sectors = total;
    fat->root_dir_sectors = root_dir_sectors;
    fat->first_data_sector = first_data;
    fat->cluster_count = cluster_count;
    fat->fat_start_sector = reserved;
    fat->type = (xxemul_fat_type)detect_fat_type(cluster_count);

    if (fat->type == XXEMUL_FAT_TYPE_FAT32) {
        fat->root_cluster = rd32(bs + 44);
        fat->fsinfo_sector = rd16(bs + 48);
        if (fat->root_cluster < 2) { free(fat); return NULL; }
    }
    fat->eoc_value = (fat->type == XXEMUL_FAT_TYPE_FAT12) ? 0x0FFFu
                     : (fat->type == XXEMUL_FAT_TYPE_FAT16) ? 0xFFFFu : 0x0FFFFFFFu;

    /* Volume label: BPB field first, then a root volume-label entry. */
    memset(fat->label, 0, sizeof(fat->label));
    const uint8_t *lbl = (fat->type == XXEMUL_FAT_TYPE_FAT32) ? bs + 71 : bs + 43;
    memcpy(fat->label, lbl, 11);
    fat->label[11] = 0;
    {
        fat_dir_ctx rc;
        root_ctx(fat, &rc);
        dir_cursor c;
        dir_cursor_init(&c, fat, &rc);
        uint8_t e[32];
        int64_t off;
        while (dir_cursor_next(&c, e, &off, 0) == 1) {
            if (e[0] == 0x00) break;
            if (e[0] == 0xE5) continue;
            if ((e[11] & ATTR_LFN) == ATTR_LFN) continue;
            if (e[11] & XXEMUL_FAT_ATTR_VOLUME) { memcpy(fat->label, e, 11); fat->label[11] = 0; break; }
        }
    }
    return fat;
}

xxemul_fat *xxemul_fat_open(struct xx_io_device *image, int writable) { return open_volume(image, writable, 0); }

xxemul_fat *xxemul_fat_open_atari(struct xx_io_device *image, int writable) { return open_volume(image, writable, 1); }

void xxemul_fat_close(xxemul_fat *fat)
{
    if (!fat) return;
    if (fat->image) xx_io_close(fat->image);
    free(fat);
}

xxemul_fat_type xxemul_fat_volume_type(const xxemul_fat *fat) { return fat ? fat->type : XXEMUL_FAT_TYPE_UNKNOWN; }
int xxemul_fat_writable(const xxemul_fat *fat) { return fat ? fat->writable : 0; }
void xxemul_fat_volume_label(const xxemul_fat *fat, char label[12])
{
    if (!label) return;
    if (!fat) { label[0] = 0; return; }
    memcpy(label, fat->label, 12);
}

/* ------------------------------------------------------------------- stat */

uint16_t xxemul_fat_stat(xxemul_fat *fat, const char *path, xxemul_fat_entry *out)
{
    if (!fat || !out) return XXEMUL_FAT_ERR_FUNCTION;
    /* root directory */
    const char *p = path ? path : "";
    const char *q = p;
    while (*q == '\\' || *q == '/') ++q;
    if (*q == 0) {
        memset(out, 0, sizeof(*out));
        memcpy(out->name, "\\", 2);
        out->attributes = XXEMUL_FAT_ATTR_DIRECTORY;
        out->first_cluster = (fat->type == XXEMUL_FAT_TYPE_FAT32) ? fat->root_cluster : 0;
        return XXEMUL_FAT_OK;
    }
    uint8_t e[32];
    int64_t off;
    uint16_t err = resolve_entry(fat, p, e, &off, NULL);
    if (err) return err;
    fill_entry(e, off, out);
    return XXEMUL_FAT_OK;
}

uint16_t xxemul_fat_space(xxemul_fat *fat, uint64_t *free_bytes, uint64_t *total_bytes,
                          uint32_t *bytes_per_cluster, uint32_t *free_clusters, uint32_t *total_clusters)
{
    if (!fat) return XXEMUL_FAT_ERR_FUNCTION;
    uint32_t freec = fat_count_free(fat);
    if (free_bytes) *free_bytes = (uint64_t)freec * fat->bytes_per_cluster;
    if (total_bytes) *total_bytes = (uint64_t)fat->cluster_count * fat->bytes_per_cluster;
    if (bytes_per_cluster) *bytes_per_cluster = fat->bytes_per_cluster;
    if (free_clusters) *free_clusters = freec;
    if (total_clusters) *total_clusters = fat->cluster_count;
    return XXEMUL_FAT_OK;
}

/* ------------------------------------------------------------- file write */

/* Return the cluster at logical index within a file's chain, allocating when
 * `grow` is set. Returns 0 on failure/absent. */
static uint32_t file_cluster_at(xxemul_fat *fat, uint32_t *first_cluster, uint32_t index, int grow)
{
    uint32_t cur = *first_cluster;
    if (cur < 2) {
        if (!grow) return 0;
        cur = cluster_alloc(fat, 0);
        if (!cur) return 0;
        *first_cluster = cur;
    }
    for (uint32_t i = 0; i < index; ++i) {
        uint32_t next = fat_get(fat, cur);
        if (cluster_is_eoc(fat, next) || next < 2) {
            if (!grow) return 0;
            next = cluster_alloc(fat, 0);
            if (!next) return 0;
            if (fat_set(fat, cur, next) != 0) return 0;
        }
        cur = next;
    }
    return cur;
}

static void file_flush_dirent(xxemul_fat_file *file)
{
    if (file->dirent_offset < 0 || !file->fat->writable) return;
    uint8_t e[32];
    if (img_read(file->fat, file->dirent_offset, e, 32) != 0) return;
    wr16(e + 26, (uint16_t)(file->first_cluster & 0xFFFFu));
    wr16(e + 20, (uint16_t)(file->first_cluster >> 16));
    wr32(e + 28, file->size);
    wr16(e + 22, file->time);
    wr16(e + 24, file->date);
    e[11] |= XXEMUL_FAT_ATTR_ARCHIVE;
    img_write(file->fat, file->dirent_offset, e, 32);
    file->dirty = 0;
}

uint16_t xxemul_fat_file_open(xxemul_fat *fat, const char *path, unsigned flags, xxemul_fat_file **out)
{
    if (!fat || !out || !path) return XXEMUL_FAT_ERR_FUNCTION;
    *out = NULL;
    int wants_write = (flags & (XXEMUL_FAT_O_WRITE | XXEMUL_FAT_O_CREATE | XXEMUL_FAT_O_TRUNC)) != 0;
    if (wants_write && !fat->writable) return XXEMUL_FAT_ERR_WRITE_PROTECT;

    uint8_t e[32];
    int64_t off;
    fat_dir_ctx pctx;
    uint16_t err = resolve_entry(fat, path, e, &off, &pctx);

    if (err == XXEMUL_FAT_OK) {
        if (flags & XXEMUL_FAT_O_EXCL) return XXEMUL_FAT_ERR_FILE_EXISTS;
        if (e[11] & XXEMUL_FAT_ATTR_DIRECTORY) return XXEMUL_FAT_ERR_ACCESS_DENIED;
        if ((e[11] & XXEMUL_FAT_ATTR_READONLY) && (flags & (XXEMUL_FAT_O_WRITE | XXEMUL_FAT_O_TRUNC)))
            return XXEMUL_FAT_ERR_ACCESS_DENIED;
    } else if (err == XXEMUL_FAT_ERR_FILE_NOT_FOUND && (flags & XXEMUL_FAT_O_CREATE)) {
        /* create a new file in its parent directory */
        char parent[260], leaf[16];
        split_last(path, parent, sizeof(parent), leaf, sizeof(leaf));
        uint8_t raw[11];
        if (name_to_raw(leaf, raw) != 0) return XXEMUL_FAT_ERR_FILE_NOT_FOUND;
        int64_t slot;
        uint16_t se = dir_alloc_slot(fat, &pctx, &slot);
        if (se) return se;
        uint8_t ne[32];
        memset(ne, 0, 32);
        memcpy(ne, raw, 11);
        ne[11] = XXEMUL_FAT_ATTR_ARCHIVE;
        if (img_write(fat, slot, ne, 32) != 0) return XXEMUL_FAT_ERR_SECTOR_NOT_FOUND;
        memcpy(e, ne, 32);
        off = slot;
    } else {
        return err;
    }

    xxemul_fat_file *f = (xxemul_fat_file *)calloc(1, sizeof(*f));
    if (!f) return XXEMUL_FAT_ERR_TOO_MANY_OPEN;
    f->fat = fat;
    f->first_cluster = (uint32_t)rd16(e + 26) | ((uint32_t)rd16(e + 20) << 16);
    f->size = rd32(e + 28);
    f->attr = e[11];
    f->time = rd16(e + 22);
    f->date = rd16(e + 24);
    f->dirent_offset = off;
    f->flags = flags;
    f->pos = 0;

    if (flags & XXEMUL_FAT_O_TRUNC) {
        /* free chain, zero size */
        uint32_t c = f->first_cluster;
        while (c >= 2 && !cluster_is_eoc(fat, c)) {
            uint32_t next = fat_get(fat, c);
            fat_set(fat, c, 0);
            c = next;
        }
        f->first_cluster = 0;
        f->size = 0;
        f->dirty = 1;
        file_flush_dirent(f);
        fsinfo_update(fat);
    }
    *out = f;
    return XXEMUL_FAT_OK;
}

uint16_t xxemul_fat_file_read(xxemul_fat_file *file, void *buffer, uint32_t count, uint32_t *got)
{
    if (!file || !buffer) return XXEMUL_FAT_ERR_FUNCTION;
    if (got) *got = 0;
    if (!(file->flags & XXEMUL_FAT_O_READ)) return XXEMUL_FAT_ERR_ACCESS_DENIED;
    xxemul_fat *fat = file->fat;
    uint8_t *dst = (uint8_t *)buffer;
    uint32_t done = 0;
    while (done < count && file->pos < file->size) {
        uint32_t remaining_file = file->size - (uint32_t)file->pos;
        uint32_t want = count - done;
        if (want > remaining_file) want = remaining_file;
        uint32_t cluster_index = (uint32_t)(file->pos / fat->bytes_per_cluster);
        uint32_t in_cluster = (uint32_t)(file->pos % fat->bytes_per_cluster);
        uint32_t chunk = fat->bytes_per_cluster - in_cluster;
        if (chunk > want) chunk = want;
        uint32_t cl = file_cluster_at(fat, &file->first_cluster, cluster_index, 0);
        if (cl < 2) break;
        if (img_read(fat, cluster_to_offset(fat, cl) + in_cluster, dst + done, chunk) != 0)
            return XXEMUL_FAT_ERR_SECTOR_NOT_FOUND;
        done += chunk;
        file->pos += chunk;
    }
    if (got) *got = done;
    return XXEMUL_FAT_OK;
}

uint16_t xxemul_fat_file_write(xxemul_fat_file *file, const void *buffer, uint32_t count, uint32_t *put)
{
    if (!file) return XXEMUL_FAT_ERR_FUNCTION;
    if (put) *put = 0;
    xxemul_fat *fat = file->fat;
    if (!fat->writable) return XXEMUL_FAT_ERR_WRITE_PROTECT;
    if (!(file->flags & XXEMUL_FAT_O_WRITE)) return XXEMUL_FAT_ERR_ACCESS_DENIED;

    if (count == 0) {
        /* truncate/extend to current position (DOS AH=40h CX=0) */
        uint32_t newsize = (uint32_t)file->pos;
        if (newsize < file->size) {
            /* free clusters beyond newsize */
            uint32_t keep = (newsize + fat->bytes_per_cluster - 1) / fat->bytes_per_cluster;
            if (keep == 0) {
                uint32_t c = file->first_cluster;
                while (c >= 2 && !cluster_is_eoc(fat, c)) { uint32_t n = fat_get(fat, c); fat_set(fat, c, 0); c = n; }
                file->first_cluster = 0;
            } else {
                uint32_t last = file_cluster_at(fat, &file->first_cluster, keep - 1, 0);
                if (last >= 2) {
                    uint32_t c = fat_get(fat, last);
                    fat_set(fat, last, fat->eoc_value);
                    while (c >= 2 && !cluster_is_eoc(fat, c)) { uint32_t n = fat_get(fat, c); fat_set(fat, c, 0); c = n; }
                }
            }
        }
        file->size = newsize;
        file->dirty = 1;
        file_flush_dirent(file);
        fsinfo_update(fat);
        return XXEMUL_FAT_OK;
    }

    /* zero-fill a gap if pos is past EOF */
    if (file->pos > file->size) {
        uint64_t gap_from = file->size;
        uint64_t gap_to = file->pos;
        while (gap_from < gap_to) {
            uint32_t ci = (uint32_t)(gap_from / fat->bytes_per_cluster);
            uint32_t ic = (uint32_t)(gap_from % fat->bytes_per_cluster);
            uint32_t chunk = fat->bytes_per_cluster - ic;
            if (chunk > gap_to - gap_from) chunk = (uint32_t)(gap_to - gap_from);
            uint32_t cl = file_cluster_at(fat, &file->first_cluster, ci, 1);
            if (cl < 2) return XXEMUL_FAT_ERR_DISK_FULL;
            if (img_zero(fat, cluster_to_offset(fat, cl) + ic, chunk) != 0) return XXEMUL_FAT_ERR_SECTOR_NOT_FOUND;
            gap_from += chunk;
        }
        if ((uint32_t)file->pos > file->size) file->size = (uint32_t)file->pos;
    }

    const uint8_t *src = (const uint8_t *)buffer;
    uint32_t done = 0;
    while (done < count) {
        uint32_t ci = (uint32_t)(file->pos / fat->bytes_per_cluster);
        uint32_t ic = (uint32_t)(file->pos % fat->bytes_per_cluster);
        uint32_t chunk = fat->bytes_per_cluster - ic;
        if (chunk > count - done) chunk = count - done;
        uint32_t cl = file_cluster_at(fat, &file->first_cluster, ci, 1);
        if (cl < 2) { if (put) *put = done; return XXEMUL_FAT_ERR_DISK_FULL; }
        if (img_write(fat, cluster_to_offset(fat, cl) + ic, src + done, chunk) != 0)
            return XXEMUL_FAT_ERR_SECTOR_NOT_FOUND;
        done += chunk;
        file->pos += chunk;
        if ((uint64_t)file->pos > file->size) file->size = (uint32_t)file->pos;
    }
    if (put) *put = done;
    file->dirty = 1;
    file_flush_dirent(file);
    fsinfo_update(fat);
    return XXEMUL_FAT_OK;
}

uint16_t xxemul_fat_file_seek(xxemul_fat_file *file, int64_t offset, int whence, uint64_t *new_position)
{
    if (!file) return XXEMUL_FAT_ERR_FUNCTION;
    int64_t base = (whence == 1) ? (int64_t)file->pos : (whence == 2) ? (int64_t)file->size : 0;
    int64_t np = base + offset;
    if (np < 0) return XXEMUL_FAT_ERR_FUNCTION;
    file->pos = (uint64_t)np;
    if (new_position) *new_position = file->pos;
    return XXEMUL_FAT_OK;
}

uint64_t xxemul_fat_file_size(const xxemul_fat_file *file) { return file ? file->size : 0; }

uint16_t xxemul_fat_file_set_time(xxemul_fat_file *file, uint16_t dos_date, uint16_t dos_time)
{
    if (!file) return XXEMUL_FAT_ERR_FUNCTION;
    if (!file->fat->writable) return XXEMUL_FAT_ERR_WRITE_PROTECT;
    file->date = dos_date;
    file->time = dos_time;
    file->dirty = 1;
    return XXEMUL_FAT_OK;
}

uint16_t xxemul_fat_file_get_time(xxemul_fat_file *file, uint16_t *dos_date, uint16_t *dos_time)
{
    if (!file) return XXEMUL_FAT_ERR_FUNCTION;
    if (dos_date) *dos_date = file->date;
    if (dos_time) *dos_time = file->time;
    return XXEMUL_FAT_OK;
}

uint16_t xxemul_fat_file_close(xxemul_fat_file *file)
{
    if (!file) return XXEMUL_FAT_ERR_FUNCTION;
    if (file->dirty) file_flush_dirent(file);
    free(file);
    return XXEMUL_FAT_OK;
}

/* ------------------------------------------------------------- directories */

uint16_t xxemul_fat_opendir(xxemul_fat *fat, const char *path, xxemul_fat_dir **out)
{
    if (!fat || !out) return XXEMUL_FAT_ERR_FUNCTION;
    *out = NULL;
    fat_dir_ctx ctx;
    uint16_t err = resolve_dir(fat, path ? path : "", &ctx);
    if (err) return err;
    xxemul_fat_dir *d = (xxemul_fat_dir *)calloc(1, sizeof(*d));
    if (!d) return XXEMUL_FAT_ERR_TOO_MANY_OPEN;
    d->fat = fat;
    d->ctx = ctx;
    d->fixed_root = ctx.fixed_root;
    d->fixed_index = 0;
    d->cluster = ctx.start_cluster;
    d->off_in_cluster = 0;
    d->done = 0;
    *out = d;
    return XXEMUL_FAT_OK;
}

uint16_t xxemul_fat_readdir(xxemul_fat_dir *dir, xxemul_fat_entry *out)
{
    if (!dir || !out) return XXEMUL_FAT_ERR_FUNCTION;
    if (dir->done) return XXEMUL_FAT_ERR_NO_MORE_FILES;
    dir_cursor c;
    dir_cursor_init(&c, dir->fat, &dir->ctx);
    /* restore cursor */
    c.fixed_index = dir->fixed_index;
    c.cluster = dir->cluster;
    c.off_in_cluster = dir->off_in_cluster;
    uint8_t e[32];
    int64_t off;
    int r;
    while ((r = dir_cursor_next(&c, e, &off, 0)) == 1) {
        /* save cursor after advancing */
        dir->fixed_index = c.fixed_index;
        dir->cluster = c.cluster;
        dir->off_in_cluster = c.off_in_cluster;
        if (e[0] == 0x00) { dir->done = 1; return XXEMUL_FAT_ERR_NO_MORE_FILES; }
        if (e[0] == 0xE5) continue;
        if ((e[11] & ATTR_LFN) == ATTR_LFN) continue;
        if (e[11] & XXEMUL_FAT_ATTR_VOLUME) continue; /* skip volume label */
        fill_entry(e, off, out);
        return XXEMUL_FAT_OK;
    }
    dir->done = 1;
    return r < 0 ? XXEMUL_FAT_ERR_SECTOR_NOT_FOUND : XXEMUL_FAT_ERR_NO_MORE_FILES;
}

void xxemul_fat_closedir(xxemul_fat_dir *dir) { free(dir); }

/* ------------------------------------------------------------- mutation */

static uint16_t dir_is_empty(xxemul_fat *fat, uint32_t start_cluster, int *empty)
{
    fat_dir_ctx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.fixed_root = 0;
    ctx.start_cluster = start_cluster;
    dir_cursor c;
    dir_cursor_init(&c, fat, &ctx);
    uint8_t e[32];
    int64_t off;
    int r;
    *empty = 1;
    while ((r = dir_cursor_next(&c, e, &off, 0)) == 1) {
        if (e[0] == 0x00) break;
        if (e[0] == 0xE5) continue;
        if ((e[11] & ATTR_LFN) == ATTR_LFN) continue;
        char nm[13];
        name_from_raw(e, nm);
        if (strcmp(nm, ".") == 0 || strcmp(nm, "..") == 0) continue;
        *empty = 0;
        break;
    }
    return r < 0 ? XXEMUL_FAT_ERR_SECTOR_NOT_FOUND : XXEMUL_FAT_OK;
}

uint16_t xxemul_fat_mkdir(xxemul_fat *fat, const char *path)
{
    if (!fat) return XXEMUL_FAT_ERR_FUNCTION;
    if (!fat->writable) return XXEMUL_FAT_ERR_WRITE_PROTECT;
    uint8_t e[32];
    int64_t off;
    fat_dir_ctx pctx;
    uint16_t err = resolve_entry(fat, path, e, &off, &pctx);
    if (err == XXEMUL_FAT_OK) return XXEMUL_FAT_ERR_FILE_EXISTS;
    if (err != XXEMUL_FAT_ERR_FILE_NOT_FOUND) return err;

    char parent[260], leaf[16];
    split_last(path, parent, sizeof(parent), leaf, sizeof(leaf));
    uint8_t raw[11];
    if (name_to_raw(leaf, raw) != 0) return XXEMUL_FAT_ERR_PATH_NOT_FOUND;

    /* the parent's first cluster (for "..") */
    uint32_t parent_cluster = pctx.fixed_root ? 0 : pctx.start_cluster;
    if (pctx.fixed_root) parent_cluster = 0; /* root */

    uint32_t nc = cluster_alloc(fat, 1);
    if (!nc) return XXEMUL_FAT_ERR_DISK_FULL;

    int64_t slot;
    uint16_t se = dir_alloc_slot(fat, &pctx, &slot);
    if (se) { fat_set(fat, nc, 0); return se; }

    uint8_t de[32];
    memset(de, 0, 32);
    memcpy(de, raw, 11);
    de[11] = XXEMUL_FAT_ATTR_DIRECTORY;
    wr16(de + 26, (uint16_t)(nc & 0xFFFF));
    wr16(de + 20, (uint16_t)(nc >> 16));
    if (img_write(fat, slot, de, 32) != 0) return XXEMUL_FAT_ERR_SECTOR_NOT_FOUND;

    /* "." and ".." in the new cluster */
    uint8_t dot[32], dotdot[32];
    memset(dot, 0, 32); memset(dotdot, 0, 32);
    memset(dot, ' ', 11); dot[0] = '.'; dot[11] = XXEMUL_FAT_ATTR_DIRECTORY;
    wr16(dot + 26, (uint16_t)(nc & 0xFFFF)); wr16(dot + 20, (uint16_t)(nc >> 16));
    memset(dotdot, ' ', 11); dotdot[0] = '.'; dotdot[1] = '.'; dotdot[11] = XXEMUL_FAT_ATTR_DIRECTORY;
    uint32_t ddc = parent_cluster;
    if (fat->type == XXEMUL_FAT_TYPE_FAT32 && parent_cluster == fat->root_cluster) ddc = parent_cluster;
    wr16(dotdot + 26, (uint16_t)(ddc & 0xFFFF)); wr16(dotdot + 20, (uint16_t)(ddc >> 16));
    int64_t base = cluster_to_offset(fat, nc);
    if (img_write(fat, base, dot, 32) != 0) return XXEMUL_FAT_ERR_SECTOR_NOT_FOUND;
    if (img_write(fat, base + 32, dotdot, 32) != 0) return XXEMUL_FAT_ERR_SECTOR_NOT_FOUND;
    fsinfo_update(fat);
    return XXEMUL_FAT_OK;
}

uint16_t xxemul_fat_rmdir(xxemul_fat *fat, const char *path)
{
    if (!fat) return XXEMUL_FAT_ERR_FUNCTION;
    if (!fat->writable) return XXEMUL_FAT_ERR_WRITE_PROTECT;
    uint8_t e[32];
    int64_t off;
    uint16_t err = resolve_entry(fat, path, e, &off, NULL);
    if (err) return err;
    if (!(e[11] & XXEMUL_FAT_ATTR_DIRECTORY)) return XXEMUL_FAT_ERR_ACCESS_DENIED;
    uint32_t fc = (uint32_t)rd16(e + 26) | ((uint32_t)rd16(e + 20) << 16);
    int empty = 1;
    err = dir_is_empty(fat, fc, &empty);
    if (err) return err;
    if (!empty) return XXEMUL_FAT_ERR_ACCESS_DENIED;
    /* free chain */
    uint32_t c = fc;
    while (c >= 2 && !cluster_is_eoc(fat, c)) { uint32_t n = fat_get(fat, c); fat_set(fat, c, 0); c = n; }
    e[0] = 0xE5;
    if (img_write(fat, off, e, 32) != 0) return XXEMUL_FAT_ERR_SECTOR_NOT_FOUND;
    fsinfo_update(fat);
    return XXEMUL_FAT_OK;
}

uint16_t xxemul_fat_unlink(xxemul_fat *fat, const char *path)
{
    if (!fat) return XXEMUL_FAT_ERR_FUNCTION;
    if (!fat->writable) return XXEMUL_FAT_ERR_WRITE_PROTECT;
    uint8_t e[32];
    int64_t off;
    uint16_t err = resolve_entry(fat, path, e, &off, NULL);
    if (err) return err;
    if (e[11] & XXEMUL_FAT_ATTR_DIRECTORY) return XXEMUL_FAT_ERR_ACCESS_DENIED;
    if (e[11] & XXEMUL_FAT_ATTR_READONLY) return XXEMUL_FAT_ERR_ACCESS_DENIED;
    uint32_t fc = (uint32_t)rd16(e + 26) | ((uint32_t)rd16(e + 20) << 16);
    uint32_t c = fc;
    while (c >= 2 && !cluster_is_eoc(fat, c)) { uint32_t n = fat_get(fat, c); fat_set(fat, c, 0); c = n; }
    e[0] = 0xE5;
    if (img_write(fat, off, e, 32) != 0) return XXEMUL_FAT_ERR_SECTOR_NOT_FOUND;
    fsinfo_update(fat);
    return XXEMUL_FAT_OK;
}

uint16_t xxemul_fat_rename(xxemul_fat *fat, const char *from, const char *to)
{
    if (!fat) return XXEMUL_FAT_ERR_FUNCTION;
    if (!fat->writable) return XXEMUL_FAT_ERR_WRITE_PROTECT;
    uint8_t se[32];
    int64_t soff;
    uint16_t err = resolve_entry(fat, from, se, &soff, NULL);
    if (err) return err;
    /* destination must not exist */
    uint8_t de[32];
    int64_t doff;
    fat_dir_ctx dpar;
    uint16_t derr = resolve_entry(fat, to, de, &doff, &dpar);
    if (derr == XXEMUL_FAT_OK) return XXEMUL_FAT_ERR_FILE_EXISTS;
    if (derr != XXEMUL_FAT_ERR_FILE_NOT_FOUND) return derr;
    char parent[260], leaf[16];
    split_last(to, parent, sizeof(parent), leaf, sizeof(leaf));
    uint8_t raw[11];
    if (name_to_raw(leaf, raw) != 0) return XXEMUL_FAT_ERR_PATH_NOT_FOUND;
    int64_t slot;
    uint16_t slerr = dir_alloc_slot(fat, &dpar, &slot);
    if (slerr) return slerr;
    uint8_t ne[32];
    memcpy(ne, se, 32);
    memcpy(ne, raw, 11);
    if (img_write(fat, slot, ne, 32) != 0) return XXEMUL_FAT_ERR_SECTOR_NOT_FOUND;
    /* remove old entry (re-read in case the slot write moved within same cluster) */
    se[0] = 0xE5;
    if (img_write(fat, soff, se, 32) != 0) return XXEMUL_FAT_ERR_SECTOR_NOT_FOUND;
    return XXEMUL_FAT_OK;
}

uint16_t xxemul_fat_get_attributes(xxemul_fat *fat, const char *path, uint16_t *attributes)
{
    if (!fat || !attributes) return XXEMUL_FAT_ERR_FUNCTION;
    uint8_t e[32];
    int64_t off;
    uint16_t err = resolve_entry(fat, path, e, &off, NULL);
    if (err) return err;
    *attributes = e[11];
    return XXEMUL_FAT_OK;
}

uint16_t xxemul_fat_set_attributes(xxemul_fat *fat, const char *path, uint16_t attributes)
{
    if (!fat) return XXEMUL_FAT_ERR_FUNCTION;
    if (!fat->writable) return XXEMUL_FAT_ERR_WRITE_PROTECT;
    uint8_t e[32];
    int64_t off;
    uint16_t err = resolve_entry(fat, path, e, &off, NULL);
    if (err) return err;
    /* preserve DIRECTORY/VOLUME; only R/H/S/A are user-settable */
    uint8_t keep = e[11] & (uint8_t)(XXEMUL_FAT_ATTR_DIRECTORY | XXEMUL_FAT_ATTR_VOLUME);
    uint8_t set = (uint8_t)(attributes & (XXEMUL_FAT_ATTR_READONLY | XXEMUL_FAT_ATTR_HIDDEN |
                                          XXEMUL_FAT_ATTR_SYSTEM | XXEMUL_FAT_ATTR_ARCHIVE));
    e[11] = keep | set;
    if (img_write(fat, off, e, 32) != 0) return XXEMUL_FAT_ERR_SECTOR_NOT_FOUND;
    return XXEMUL_FAT_OK;
}
