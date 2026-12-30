/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* Host volumes own the bytes. Locks, assignments, comments, protection
 * flags and additional names belong to this AmigaDOS session. Keep guest
 * names volume-relative until the host adapter resolves an actual access. */
#define DOS_HANDLER 0x19800u
#define DOS_VOLUME 0x19840u
#define DOS_PATH 512
#define DOS_TRUE UINT32_MAX

typedef struct dos_node {
    struct dos_node *next, *hard;
    uint32_t key, protection;
    char name[DOS_PATH], soft[DOS_PATH], comment[80];
} dos_node;

typedef struct dos_lock {
    struct dos_lock *next;
    dos_node *node;
    uint32_t id, cursor;
    int exclusive;
    char assign[32];
} dos_lock;

static uint32_t dos_error(xxemul_amigaos *p, uint32_t error)
{
    p->ioerr = error;
    return 0;
}

static int dos_equal(const char *a, const char *b, size_t n)
{
    for (size_t i = 0; i < n; ++i) {
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return 0;
        if (!a[i]) return 1;
    }
    return 1;
}

static dos_lock *dos_get_lock(const xxemul_amigaos *p, uint32_t id)
{
    dos_lock *lock;
    for (lock = p->locks; lock; lock = lock->next)
        if (lock->id == id) return lock;
    return NULL;
}

static dos_lock *dos_get_assign(const xxemul_amigaos *p, const char *name, size_t n)
{
    dos_lock *lock;
    if (n) {
        for (lock = p->locks; lock; lock = lock->next)
            if (strlen(lock->assign) == n && dos_equal(lock->assign, name, n)) return lock;
    }
    return NULL;
}

static const char *dos_cwd(const xxemul_amigaos *p)
{
    const dos_lock *cwd = dos_get_lock(p, p->cwd);
    return cwd ? cwd->node->name : "SYS:";
}

static const char *dos_leaf(const char *name)
{
    const char *slash = strrchr(name, '/');
    if (!slash) slash = strchr(name, ':');
    return slash ? slash + 1 : name;
}

static int dos_parent(char *name)
{
    char *slash = strrchr(name, '/');
    if (!slash) {
        slash = strchr(name, ':');
        if (!slash || !slash[1]) return 0;
        ++slash;
    }
    *slash = 0;
    return 1;
}

static int dos_path(xxemul_amigaos *p, const char *base, const char *name, char path[DOS_PATH])
{
    const char *colon = strchr(name, ':');
    if (strchr(name, '\\')) return dos_error(p, 205);
    if (colon) {
        const size_t n = (size_t)(colon - name);
        const dos_lock *assign = dos_get_assign(p, name, n);
        if (n >= 32 || strchr(colon + 1, ':')) return dos_error(p, 205);
        if (assign) strcpy(path, assign->node->name);
        else if (n) {
            memcpy(path, name, n + 1);
            path[n + 1] = 0;
        } else {
            const size_t length = strcspn(base, ":") + 1;
            memcpy(path, base, length);
            path[length] = 0;
        }
        name = colon + 1;
    } else strcpy(path, base);
    while (*name) {
        const size_t n = strcspn(name, "/");
        if (!n) {
            if (!dos_parent(path)) return dos_error(p, 205);
        } else {
            size_t length = strlen(path);
            if (length + n + 2 > DOS_PATH || n > 107) return dos_error(p, 120);
            if (path[length - 1] != ':') path[length++] = '/';
            memcpy(path + length, name, n);
            path[length + n] = 0;
        }
        name += n;
        if (*name) ++name;
    }
    return 1;
}

static const char *dos_volume(xxemul_amigaos *p, const char *name, const char **relative)
{
    const char *root = xxemul_host_mounts_volume(&p->mounts, name, relative);
    if (!root && dos_equal(name, "SYS:", 4)) {
        *relative = name + 4;
        root = p->root;
    }
    return root;
}

static int dos_host(xxemul_amigaos *p, const char *name, char host[2048], int create)
{
    const char *relative, *root = dos_volume(p, name, &relative);
    uint16_t error;
    if (!root) return dos_error(p, 218);
    error = xxemul_host_resolve_dos(root, relative, host, 2048, !*relative ? 2 : XXEMUL_HOST_RESOLVE_ENTRY);
    if (error == 2 && create) error = xxemul_host_resolve_dos(root, relative, host, 2048, 1);
    if (error) return dos_error(p, error == 5 ? 214 : 205);
    return 1;
}

static dos_node *dos_lookup(xxemul_amigaos *p, const char *raw, int follow, int create)
{
    char path[DOS_PATH], host[2048];
    dos_node *node;
    unsigned depth = 0;
    if (!dos_path(p, dos_cwd(p), raw, path)) return NULL;
    for (;;) {
        for (node = p->nodes; node; node = node->next) {
            const size_t n = strlen(node->name);
            char expanded[DOS_PATH], folder[DOS_PATH];
            if (!n || !dos_equal(path, node->name, n) || (path[n] && path[n] != '/')) continue;
            if (!path[n] && (!follow || (!node->hard && !node->soft[0]))) return node;
            if (!node->hard && !node->soft[0]) continue;
            if (++depth > 32) { p->ioerr = 217; return NULL; }
            strcpy(folder, node->name);
            dos_parent(folder);
            if (snprintf(expanded, sizeof(expanded), "%s%s", node->hard ? node->hard->name : node->soft, path + n) >= DOS_PATH) {
                p->ioerr = 120;
                return NULL;
            }
            if (!dos_path(p, folder, expanded, path)) return NULL;
            break;
        }
        if (!node) break;
    }
    if (!dos_host(p, path, host, create)) return NULL;
    node = calloc(1, sizeof(*node));
    if (!node) { p->ioerr = 103; return NULL; }
    strcpy(node->name, path);
    node->key = ++p->next_key;
    node->next = p->nodes;
    p->nodes = node;
    return node;
}

static dos_node *dos_named(xxemul_amigaos *p, uint32_t address, int follow, int create)
{
    char name[DOS_PATH] = {0};
    if (address && !guest_string(p, address, name, sizeof(name))) return NULL;
    return dos_lookup(p, name, follow, create);
}

static int dos_kind(xxemul_amigaos *p, const dos_node *node)
{
    char host[2048];
    if (!node || !node->name[0]) return 0;
    if (node->soft[0] || node->hard) return 1;
    return dos_host(p, node->name, host, 0) ? xxemul_host_path_kind(host) : 0;
}

static int dos_in_use(const xxemul_amigaos *p, const dos_node *node, int exclusive)
{
    const dos_lock *lock;
    for (lock = p->locks; lock; lock = lock->next)
        if (lock->node == node && (exclusive || lock->exclusive)) return 1;
    if (exclusive) {
        for (unsigned i = 2; i < FILE_COUNT; ++i)
            if (p->file_nodes[i] == node) return 1;
    }
    return 0;
}

static uint32_t dos_lock_node(xxemul_amigaos *p, dos_node *node, int exclusive)
{
    dos_lock *lock;
    uint32_t at;
    if (!dos_kind(p, node)) return 0;
    if (dos_in_use(p, node, exclusive)) return dos_error(p, 202);
    lock = calloc(1, sizeof(*lock));
    if (!lock) return dos_error(p, 103);
    at = allocate(p, 20, 0x10001u);
    if (!at) { free(lock); return dos_error(p, 103); }
    lock->node = node;
    lock->id = at >> 2;
    lock->exclusive = exclusive;
    lock->next = p->locks;
    p->locks = lock;
    store_number(p, at + 4, node->key);
    store_number(p, at + 8, exclusive ? UINT32_MAX : UINT32_MAX - 1);
    store_number(p, at + 12, DOS_HANDLER);
    store_number(p, at + 16, DOS_VOLUME >> 2);
    p->ioerr = 0;
    return lock->id;
}

static void dos_unlock(xxemul_amigaos *p, uint32_t id)
{
    dos_lock **slot = &p->locks;
    while (*slot && (*slot)->id != id) slot = &(*slot)->next;
    if (*slot) {
        dos_lock *lock = *slot;
        *slot = lock->next;
        release(p, id << 2);
        free(lock);
    }
}

static dos_node *dos_locked(xxemul_amigaos *p, uint32_t id, int file)
{
    if (file) {
        int i = file_index(p, id);
        if (i >= 0 && p->file_nodes[i]) return p->file_nodes[i];
    } else {
        dos_lock *lock = dos_get_lock(p, id);
        if (!id) return dos_lookup(p, "SYS:", 1, 0);
        if (lock) return lock->node;
    }
    p->ioerr = 211;
    return NULL;
}

static uint32_t dos_examine(xxemul_amigaos *p, dos_node *node, uint32_t output)
{
    uint8_t fib[260] = {0};
    char host[2048];
    uint64_t ns = 0, seconds = 0;
    uint32_t size = 0, type;
    const char *name;
    dos_node *object;
    if (!node || !output) return 0;
    name = dos_leaf(node->name);
    object = node->hard ? node->hard : node;
    if (object->soft[0]) type = 3; /* ST_SOFTLINK */
    else {
        if (!dos_host(p, object->name, host, 0)) return 0;
        if (xxemul_host_path_kind(host) == 2) type = !*name ? 1u : node->hard ? 4u : 2u;
        else {
            xx_io_device *file;
            for (unsigned i = 2; i < FILE_COUNT; ++i)
                if (p->file_nodes[i] == object) fflush(p->files[i]);
            type = node->hard ? (uint32_t)-4 : (uint32_t)-3;
            file = xxemul_host_file_open(host, "rb");
            if (file) {
                int64_t bytes = xx_io_total_size(file);
                if (bytes > 0) size = bytes > INT32_MAX ? INT32_MAX : (uint32_t)bytes;
                xx_io_close(file);
            }
        }
        if (xxemul_host_file_modified(host, &ns, 0) && ns / 1000000000u > 252460800u)
            seconds = ns / 1000000000u - 252460800u;
    }
    put32(fib, node->key);
    put32(fib + 4, type);
    if (*name) memcpy(fib + 8, name, strlen(name));
    else memcpy(fib + 8, node->name, strlen(node->name) - 1);
    put32(fib + 116, object->protection);
    put32(fib + 120, type);
    put32(fib + 124, size);
    put32(fib + 128, (size + 511u) / 512u);
    put32(fib + 132, (uint32_t)(seconds / 86400u));
    put32(fib + 136, (uint32_t)(seconds / 60u % 1440u));
    put32(fib + 140, (uint32_t)(seconds % 60u * 50u + ns % 1000000000u / 20000000u));
    memcpy(fib + 144, object->comment, sizeof(object->comment));
    return write_guest(p, output, fib, sizeof(fib)) ? DOS_TRUE : 0;
}

typedef struct dos_listing {
    uint32_t skip;
    char name[108];
} dos_listing;

static void dos_list_entry(void *context, const char *name, int directory)
{
    dos_listing *list = context;
    (void)directory;
    if (list->name[0] || !strcmp(name, ".") || !strcmp(name, "..") || strlen(name) >= sizeof(list->name)) return;
    if (list->skip) --list->skip;
    else strcpy(list->name, name);
}

static dos_node *dos_child(xxemul_amigaos *p, dos_node *folder, uint32_t index)
{
    char host[2048], path[DOS_PATH];
    dos_listing listing = {0};
    dos_node *node;
    if (!folder || !dos_host(p, folder->name, host, 0)) return NULL;
    listing.skip = index;
    if (!xxemul_host_directory_list(host, dos_list_entry, &listing)) { p->ioerr = 212; return NULL; }
    if (listing.name[0]) {
        if (!dos_path(p, folder->name, listing.name, path)) return NULL;
        return dos_lookup(p, path, 0, 0);
    }
    for (node = p->nodes; node; node = node->next) {
        if ((!node->hard && !node->soft[0]) || !node->name[0]) continue;
        strcpy(path, node->name);
        if (dos_parent(path) && dos_equal(path, folder->name, DOS_PATH) && !listing.skip--) return node;
    }
    p->ioerr = 232; /* ERROR_NO_MORE_ENTRIES */
    return NULL;
}

static uint32_t dos_info(xxemul_amigaos *p, dos_node *node, uint32_t address)
{
    uint16_t available, total;
    uint8_t data[36] = {0};
    const char *relative, *root;
    if (!node || !address) return 0;
    root = dos_volume(p, node->name, &relative);
    if (!root || !xxemul_host_dos_drive_space(root, &available, &total)) return dos_error(p, 218);
    put32(data + 8, 82); /* ID_VALIDATED */
    put32(data + 12, (uint32_t)total * 8);
    put32(data + 16, (uint32_t)(total - available) * 8);
    put32(data + 20, 512);
    put32(data + 24, 0x444f5301u);
    put32(data + 28, DOS_VOLUME >> 2);
    put32(data + 32, DOS_TRUE);
    return write_guest(p, address, data, sizeof(data)) ? DOS_TRUE : 0;
}

static uint32_t dos_resize(xxemul_amigaos *p, uint32_t fh, int32_t offset, int32_t mode)
{
    char host[2048];
    const int i = file_index(p, fh);
    long old;
    int64_t end;
    xx_io_device *io;
    if (i < 0 || !p->file_nodes[i] || mode < -1 || mode > 1 || (p->file_nodes[i]->protection & 4u) ||
        fflush(p->files[i]) || (old = ftell(p->files[i])) < 0 || !dos_host(p, p->file_nodes[i]->name, host, 0)) goto failed;
    io = xxemul_host_file_open(host, "r+b");
    if (!io) goto failed;
    end = offset + (mode == 1 ? xx_io_total_size(io) : mode == 0 ? old : 0);
    if (end < 0 || end > INT32_MAX) { xx_io_close(io); goto failed; }
    for (int j = 2; j < (int)FILE_COUNT; ++j) {
        if (j != i && p->file_nodes[j] == p->file_nodes[i]) {
            long position = ftell(p->files[j]);
            if (position > end) end = position;
        }
    }
    if (xx_io_resize(io, end)) { xx_io_close(io); goto failed; }
    xx_io_close(io);
    if (fseek(p->files[i], old > end ? (long)end : old, SEEK_SET)) goto failed;
    return (uint32_t)end;
failed:
    p->ioerr = 219;
    return UINT32_MAX;
}

static uint32_t dos_new_object(xxemul_amigaos *p, uint32_t type, uint32_t tags)
{
    /* DOS_FILEHANDLE, DOS_EXALLCONTROL, DOS_FIB, DOS_STDPKT, DOS_CLI, DOS_RDARGS */
    static const uint32_t sizes[] = {48, 24, 260, 68, 64, 32};
    static const uint8_t fields[] = {4, 16, 36, 24};
    uint32_t lengths[] = {256, 256, 256, 256};
    uint32_t size, result, mode = 1004;
    if (type >= sizeof(sizes) / sizeof(*sizes)) return dos_error(p, 115);
    size = sizes[type];
    for (unsigned i = 0; tags && i < 256; ++i) {
        const uint32_t tag = get_number(p, tags, 4), value = get_number(p, tags + 4, 4);
        if (!tag) break;
        tags += 8;
        if (tag == 2) tags = value;
        else if (tag == 3) tags += value * 8;
        else if (tag == 0x800007d1u) mode = value;
        else if (tag >= 0x800007d2u && tag <= 0x800007d5u) {
            if (value > TEXT_LIMIT) return dos_error(p, 103);
            lengths[tag - 0x800007d2u] = (value + 3u) & ~3u;
        }
    }
    if (type == 4) {
        for (unsigned i = 0; i < 4; ++i) size += lengths[i];
    }
    result = allocate(p, size, 0x10001u);
    if (!result) return dos_error(p, 103);
    if (type == 0) store_number(p, result + 16, mode == 1006 ? UINT32_MAX : 0);
    if (type == 3) {
        store_number(p, result + 10, result + 20);
        store_number(p, result + 20, result);
        result += 20;
    }
    if (type == 4) {
        uint32_t buffer = result + 64;
        store_number(p, result + 20, 10);
        store_number(p, result + 44, DOS_TRUE);
        for (unsigned i = 0; i < 4; ++i) {
            if (lengths[i]) store_number(p, result + fields[i], buffer >> 2);
            buffer += lengths[i];
        }
    }
    return result;
}

static uint32_t dos_assign(xxemul_amigaos *p, uint32_t name, uint32_t id)
{
    char key[32], volume[34];
    dos_lock *old, *lock = dos_get_lock(p, id);
    const char *relative;
    if (!name || !guest_string(p, name, key, sizeof(key)) || !key[0] || strchr(key, ':') || strchr(key, '/')) return dos_error(p, 210);
    snprintf(volume, sizeof(volume), "%s:", key);
    if (dos_volume(p, volume, &relative)) return dos_error(p, 203);
    old = dos_get_assign(p, key, strlen(key));
    if (id && (!lock || dos_kind(p, lock->node) != 2)) return dos_error(p, 212);
    if (old && old != lock) dos_unlock(p, old->id);
    if (lock) strcpy(lock->assign, key);
    return DOS_TRUE;
}

static uint32_t dos_move(xxemul_amigaos *p, dos_node *node, dos_node *target)
{
    char from[2048], to[2048], old[DOS_PATH], name[DOS_PATH];
    size_t n, m;
    dos_node *child;
    if (!node || !target) return 0;
    if (node == target) return DOS_TRUE;
    if (!*dos_leaf(node->name) || !*dos_leaf(target->name)) return dos_error(p, 202);
    strcpy(old, node->name);
    strcpy(name, target->name);
    n = strlen(old);
    m = strlen(name);
    if (!dos_equal(old, name, strcspn(old, ":") + 1)) return dos_error(p, 215);
    for (child = p->nodes; child; child = child->next)
        if (dos_equal(child->name, old, n) && child->name[n] == '/' && m + strlen(child->name + n) >= DOS_PATH)
            return dos_error(p, 120);
    if (!node->soft[0] && !node->hard) {
        if (!dos_host(p, old, from, 0) || !dos_host(p, name, to, 1)) return 0;
        if (xxemul_host_file_rename(from, to)) return dos_error(p, 202);
    }
    target->name[0] = 0;
    for (child = p->nodes; child; child = child->next) {
        if (child != node && (!dos_equal(child->name, old, n) || child->name[n] != '/')) continue;
        memmove(child->name + m, child->name + n, strlen(child->name + n) + 1);
        memcpy(child->name, name, m);
    }
    return DOS_TRUE;
}

static uint32_t dos_delete(xxemul_amigaos *p, dos_node *node)
{
    char host[2048];
    dos_node *entry;
    if (!node || !*dos_leaf(node->name)) return dos_error(p, 205);
    if (node->protection & 1u) return dos_error(p, 222);
    if (dos_in_use(p, node, 1)) return dos_error(p, 202);
    if (!node->soft[0] && !node->hard) {
        const size_t n = strlen(node->name);
        for (entry = p->nodes; entry; entry = entry->next) {
            if (entry->hard == node && entry->name[0]) return dos_move(p, node, entry);
            if ((entry->hard || entry->soft[0]) && dos_equal(node->name, entry->name, n) && entry->name[n] == '/')
                return dos_error(p, 216);
        }
        if (!dos_host(p, node->name, host, 0)) return 0;
        if (xxemul_host_path_kind(host) == 2) {
            if (xxemul_host_directory_remove(host)) return dos_error(p, 216);
        } else if (xxemul_host_file_remove(host)) return dos_error(p, 222);
    }
    node->name[0] = 0;
    return DOS_TRUE;
}

static uint32_t dos_file_call(xxemul_amigaos *p, unsigned lvo, uint32_t d1, uint32_t d2, uint32_t d3)
{
    char name[DOS_PATH], host[2048];
    dos_node *node, *other;
    dos_lock *lock;
    p->ioerr = 0;
    switch (lvo) {
        case 72: return dos_delete(p, dos_named(p, d1, 0, 0));
        case 78: /* Rename */
            node = dos_named(p, d1, 0, 0);
            if (!node) return 0;
            other = dos_named(p, d2, 0, 1);
            if (!other) return 0;
            if (node != other && dos_kind(p, other)) return dos_error(p, 203);
            p->ioerr = 0;
            return dos_move(p, node, other);
        case 84: /* Lock */
            if (d2 != (uint32_t)-2 && d2 != UINT32_MAX) return dos_error(p, 209);
            return dos_lock_node(p, dos_named(p, d1, 1, 0), d2 == UINT32_MAX);
        case 90: dos_unlock(p, d1); return 0;
        case 96: case 372: return dos_lock_node(p, dos_locked(p, d1, lvo == 372), 0);
        case 102: case 390:
            lock = dos_get_lock(p, d1);
            if (lvo == 102 && lock) lock->cursor = 0;
            return dos_examine(p, dos_locked(p, d1, lvo == 390), d2);
        case 108:
            lock = dos_get_lock(p, d1);
            if (!lock) return dos_error(p, 211);
            node = dos_child(p, lock->node, lock->cursor);
            if (!node || !dos_examine(p, node, d2)) return 0;
            ++lock->cursor;
            return DOS_TRUE;
        case 114: return dos_info(p, dos_locked(p, d1, 0), d2);
        case 120:
            node = dos_named(p, d1, 0, 1);
            if (!node) return 0;
            if (dos_kind(p, node)) return dos_error(p, 203);
            if (!dos_host(p, node->name, host, 1) || xxemul_host_directory_create(host)) return dos_error(p, 214);
            return dos_lock_node(p, node, 1);
        case 126: {
            const uint32_t previous = p->cwd;
            if (d1 && !dos_get_lock(p, d1)) return dos_error(p, 211);
            p->cwd = d1;
            store_number(p, exec_task(p) + 152, d1);
            return previous;
        }
        case 174: { /* DeviceProc */
            const char *relative, *colon;
            char path[DOS_PATH];
            if (!d1 || !guest_string(p, d1, name, sizeof(name)) || !dos_path(p, dos_cwd(p), name, path)) return 0;
            if (!dos_volume(p, path, &relative)) return dos_error(p, 218);
            colon = strchr(name, ':');
            if (colon && (lock = dos_get_assign(p, name, (size_t)(colon - name))) != NULL) p->ioerr = lock->id;
            return DOS_HANDLER;
        }
        case 180: case 186:
            node = dos_named(p, d1, 1, 0);
            if (!dos_kind(p, node)) return 0;
            if (lvo == 186) node->protection = d2;
            else {
                if (!d2 || !guest_string(p, d2, name, sizeof(name))) return 0;
                if (strlen(name) >= sizeof(node->comment)) return dos_error(p, 220);
                strcpy(node->comment, name);
            }
            return DOS_TRUE;
        case 210: case 384:
            node = dos_locked(p, d1, lvo == 384);
            if (!node) return 0;
            strcpy(name, node->name);
            if (!dos_parent(name)) return 0;
            return dos_lock_node(p, dos_lookup(p, name, 1, 0), 0);
        case 228: return dos_new_object(p, d1, d2);
        case 234: if (d2) release(p, d1 == 3 ? d2 - 20 : d2); return 0;
        case 402: case 408:
            node = dos_locked(p, d1, lvo == 408);
            if (!node || !d2) return 0;
            if (strlen(node->name) >= d3) return dos_error(p, 120);
            return write_guest(p, d2, node->name, strlen(node->name) + 1) ? DOS_TRUE : 0;
        case 420:
            node = dos_locked(p, d1, 0);
            other = dos_locked(p, d2, 0);
            if (!node || !other) return UINT32_MAX;
            if (node == other) return 0;
            return dos_equal(node->name, other->name, strcspn(node->name, ":") + 1) ? 1 : UINT32_MAX;
        case 444:
            node = dos_named(p, d1, 0, 1);
            if (!node) return 0;
            if (dos_kind(p, node)) return dos_error(p, 203);
            p->ioerr = 0;
            if (d3) {
                if (!d2 || !guest_string(p, d2, name, sizeof(name)) || !name[0]) return dos_error(p, 205);
                strcpy(node->soft, name);
            } else {
                other = dos_locked(p, d2, 0);
                if (!other || other == node || !d2) return dos_error(p, 211);
                if (!dos_equal(other->name, node->name, strcspn(other->name, ":") + 1)) return dos_error(p, 215);
                node->hard = other;
            }
            return DOS_TRUE;
        case 456: return dos_resize(p, d1, (int32_t)d2, (int32_t)d3);
        case 612: return dos_assign(p, d1, d2);
        default: return dos_error(p, 209);
    }
}

static void dos_files_destroy(xxemul_amigaos *p)
{
    while (p->locks) dos_unlock(p, p->locks->id);
    while (p->nodes) {
        dos_node *node = p->nodes;
        p->nodes = node->next;
        free(node);
    }
}
