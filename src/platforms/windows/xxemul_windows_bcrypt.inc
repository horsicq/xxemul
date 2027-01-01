/* CNG hashing. The guest sees opaque object IDs, never host handles. */
#define WIN_CNG_INVALID_HANDLE UINT32_C(0xc0000008)
#define WIN_CNG_INVALID_PARAMETER UINT32_C(0xc000000d)
#define WIN_CNG_NO_MEMORY UINT32_C(0xc0000017)
#define WIN_CNG_SMALL_BUFFER UINT32_C(0xc0000023)
#define WIN_CNG_NOT_SUPPORTED UINT32_C(0xc00000bb)
#define WIN_CNG_NOT_FOUND UINT32_C(0xc0000225)
#define WIN_CNG_REUSABLE 0x20u

enum { WIN_CNG_MD5, WIN_CNG_SHA1, WIN_CNG_SHA256, WIN_CNG_SHA384, WIN_CNG_SHA512, WIN_CNG_RNG, WIN_CNG_COUNT };
static const struct {
    const char *name;
    uint32_t size;
} win_cng_algorithms[WIN_CNG_COUNT] = {
    {"MD5", XX_MD5_DIGEST_SIZE}, {"SHA1", XX_SHA1_DIGEST_SIZE}, {"SHA256", XX_SHA256_DIGEST_SIZE},
    {"SHA384", XX_SHA384_DIGEST_SIZE}, {"SHA512", XX_SHA512_DIGEST_SIZE}, {"RNG", 0u}
};

static int win_cng_init(win_bcrypt_object *hash)
{
    switch (hash->algorithm) {
    case WIN_CNG_MD5: return xx_md5_init(&hash->state.md5);
    case WIN_CNG_SHA1: return xx_sha1_init(&hash->state.sha1);
    case WIN_CNG_SHA256: return xx_sha256_init(&hash->state.sha256);
    case WIN_CNG_SHA384: return xx_sha384_init(&hash->state.sha512);
    case WIN_CNG_SHA512: return xx_sha512_init(&hash->state.sha512);
    default: return 0;
    }
}

static uint32_t win_cng_update(xxemul_windows *process, win_bcrypt_object *hash, uint64_t address, uint32_t size)
{
    uint8_t bytes[4096];
    while (size) {
        const size_t count = size < sizeof(bytes) ? size : sizeof(bytes);
        if (!address || !win_read(process, address, bytes, count)) return WIN_CNG_INVALID_PARAMETER;
        switch (hash->algorithm) {
        case WIN_CNG_MD5: xx_md5_update(&hash->state.md5, bytes, count); break;
        case WIN_CNG_SHA1: xx_sha1_update(&hash->state.sha1, bytes, count); break;
        case WIN_CNG_SHA256: xx_sha256_update(&hash->state.sha256, bytes, count); break;
        case WIN_CNG_SHA384: if (!xx_sha384_update(&hash->state.sha512, bytes, count)) return WIN_CNG_INVALID_PARAMETER; break;
        case WIN_CNG_SHA512: if (!xx_sha512_update(&hash->state.sha512, bytes, count)) return WIN_CNG_INVALID_PARAMETER; break;
        default: return WIN_CNG_NOT_SUPPORTED;
        }
        address += count;
        size -= (uint32_t)count;
    }
    return 0u;
}

static uint32_t win_cng_finish(xxemul_windows *process, win_bcrypt_object *hash, uint64_t address, uint32_t size)
{
    uint8_t bytes[XX_SHA512_DIGEST_SIZE];
    int ok;
    if (!address || size != win_cng_algorithms[hash->algorithm].size) return WIN_CNG_INVALID_PARAMETER;
    switch (hash->algorithm) {
    case WIN_CNG_MD5: ok = xx_md5_final(&hash->state.md5, bytes, size); break;
    case WIN_CNG_SHA1: ok = xx_sha1_final(&hash->state.sha1, bytes, size); break;
    case WIN_CNG_SHA256: ok = xx_sha256_final(&hash->state.sha256, bytes, size); break;
    case WIN_CNG_SHA384: ok = xx_sha384_final(&hash->state.sha512, bytes, size); break;
    case WIN_CNG_SHA512: ok = xx_sha512_final(&hash->state.sha512, bytes, size); break;
    default: return WIN_CNG_NOT_SUPPORTED;
    }
    if (!ok || !win_write(process, address, bytes, size)) return WIN_CNG_INVALID_PARAMETER;
    hash->finished = 1u;
    if (hash->reusable && win_cng_init(hash)) hash->finished = 0u;
    return 0u;
}

static uint32_t win_cng_publish(xxemul_windows *process, win_bcrypt_object object, uint64_t out)
{
    for (size_t i = 0u; i < sizeof(process->bcrypt) / sizeof(process->bcrypt[0]); ++i) {
        if (process->bcrypt[i].handle) continue;
        object.handle = UINT32_C(0x43000000) | ((++process->bcrypt_serial & 0x3ffffu) << 6u) | (uint32_t)i;
        if (!out || !win_store(process, out, win_word_size(process->emulator), object.handle)) return WIN_CNG_INVALID_PARAMETER;
        process->bcrypt[i] = object;
        return 0u;
    }
    return WIN_CNG_NO_MEMORY;
}

/* Returns 1 on success, 0 without a random source and -1 for a bad address. */
static int win_random_fill(xxemul_windows *process, uint64_t address, uint64_t size)
{
    uint8_t bytes[256];
    for (uint64_t done = 0u; done < size;) {
        const size_t count = (size_t)(size - done > sizeof(bytes) ? sizeof(bytes) : size - done);
#if defined(_WIN32)
        if (BCryptGenRandom(NULL, bytes, (ULONG)count, BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0) return 0;
#else
        for (size_t i = 0u; i < count; ++i) {
            process->random_state = process->random_state * UINT32_C(1664525) + UINT32_C(1013904223);
            bytes[i] = (uint8_t)(process->random_state >> 24u);
        }
#endif
        if (!win_write(process, address + done, bytes, count)) return -1;
        done += count;
    }
    return 1;
}

static uint32_t win_cng_random(xxemul_windows *process, const uint64_t *a)
{
    const uint32_t size = (uint32_t)a[2], flags = (uint32_t)a[3];
    if (!(flags & 2u)) { /* BCRYPT_USE_SYSTEM_PREFERRED_RNG needs no provider */
        const win_bcrypt_object *slot = &process->bcrypt[a[0] & 63u];
        const int pseudo = a[0] == 0x81u; /* BCRYPT_RNG_ALG_HANDLE */
        if (!pseudo && (!a[0] || slot->handle != a[0] || !slot->provider || slot->algorithm != WIN_CNG_RNG)) return WIN_CNG_INVALID_HANDLE;
    } else if (a[0]) return WIN_CNG_INVALID_PARAMETER;
    if (!a[1] || (flags & ~3u)) return WIN_CNG_INVALID_PARAMETER;
    const int filled = win_random_fill(process, a[1], size);
    return filled > 0 ? 0u : filled ? WIN_CNG_INVALID_PARAMETER : UINT32_C(0xc0000001);
}

static uint32_t win_bcrypt_call(xxemul_windows *process, const char *name, const uint64_t *a)
{
    char text[96];
    win_bcrypt_object object = {0};
    if (win_equal(name, "BCryptOpenAlgorithmProvider")) {
        if (!a[0] || !a[1] || !win_guest_string(process, a[1], text, sizeof(text), 1)) return WIN_CNG_INVALID_PARAMETER;
        for (object.algorithm = 0u; object.algorithm < WIN_CNG_COUNT; ++object.algorithm)
            if (win_equal(text, win_cng_algorithms[object.algorithm].name)) break;
        if (object.algorithm == WIN_CNG_COUNT) return WIN_CNG_NOT_FOUND;
        if (a[2] && (!win_guest_string(process, a[2], text, sizeof(text), 1) ||
                     !win_equal(text, "Microsoft Primitive Provider"))) return WIN_CNG_NOT_FOUND;
        if ((uint32_t)a[3] & ~WIN_CNG_REUSABLE) return WIN_CNG_NOT_SUPPORTED;
        object.provider = 1u;
        object.reusable = (a[3] & WIN_CNG_REUSABLE) != 0u;
        return win_cng_publish(process, object, a[0]);
    }

    if (win_equal(name, "BCryptGenRandom")) return win_cng_random(process, a);
    if (!win_equal(name, "BCryptCloseAlgorithmProvider") && !win_equal(name, "BCryptDestroyHash") &&
        !win_equal(name, "BCryptGetProperty") && !win_equal(name, "BCryptCreateHash") &&
        !win_equal(name, "BCryptHash") && !win_equal(name, "BCryptDuplicateHash") &&
        !win_equal(name, "BCryptHashData") && !win_equal(name, "BCryptFinishHash")) return WIN_CNG_NOT_SUPPORTED;
    win_bcrypt_object *slot = &process->bcrypt[a[0] & 63u];
    if (!a[0] || slot->handle != a[0] || slot->algorithm >= WIN_CNG_COUNT) return WIN_CNG_INVALID_HANDLE;
    if (win_equal(name, "BCryptCloseAlgorithmProvider") || win_equal(name, "BCryptDestroyHash")) {
        if (slot->provider != win_equal(name, "BCryptCloseAlgorithmProvider")) return WIN_CNG_INVALID_HANDLE;
        if (slot->provider && (uint32_t)a[1]) return WIN_CNG_INVALID_PARAMETER;
        memset(slot, 0, sizeof(*slot));
        return 0u;
    }
    if (win_equal(name, "BCryptGetProperty")) {
        uint32_t value;
        if (slot->algorithm == WIN_CNG_RNG) return WIN_CNG_NOT_SUPPORTED;
        if (!a[4] || (uint32_t)a[5] || !win_guest_string(process, a[1], text, sizeof(text), 1)) return WIN_CNG_INVALID_PARAMETER;
        if (win_equal(text, "HashDigestLength")) value = win_cng_algorithms[slot->algorithm].size;
        else if (win_equal(text, "ObjectLength")) value = (uint32_t)sizeof(object);
        else if (win_equal(text, "HashBlockLength")) value = slot->algorithm >= WIN_CNG_SHA384 ? 128u : 64u;
        else return WIN_CNG_NOT_SUPPORTED;
        if (!win_store(process, a[4], 4u, 4u)) return WIN_CNG_INVALID_PARAMETER;
        if (!a[2]) return 0u;
        if ((uint32_t)a[3] < 4u) return WIN_CNG_SMALL_BUFFER;
        return win_store(process, a[2], 4u, value) ? 0u : WIN_CNG_INVALID_PARAMETER;
    }
    if (win_equal(name, "BCryptCreateHash") || win_equal(name, "BCryptHash")) {
        if (!slot->provider) return WIN_CNG_INVALID_HANDLE;
        object.algorithm = slot->algorithm;
        if (!win_cng_init(&object)) return WIN_CNG_NOT_SUPPORTED;
        if (win_equal(name, "BCryptHash")) {
            if ((uint32_t)a[2]) return WIN_CNG_NOT_SUPPORTED;
            const uint32_t status = win_cng_update(process, &object, a[3], (uint32_t)a[4]);
            return status ? status : win_cng_finish(process, &object, a[5], (uint32_t)a[6]);
        }
        if ((uint32_t)a[5] || ((uint32_t)a[6] & ~WIN_CNG_REUSABLE)) return WIN_CNG_NOT_SUPPORTED;
        if (a[2] && (uint32_t)a[3] < sizeof(object)) return WIN_CNG_SMALL_BUFFER;
        object.reusable = slot->reusable || (a[6] & WIN_CNG_REUSABLE);
        return win_cng_publish(process, object, a[1]);
    }
    if (slot->provider || slot->finished) return WIN_CNG_INVALID_HANDLE;
    if (win_equal(name, "BCryptDuplicateHash")) {
        if ((uint32_t)a[4]) return WIN_CNG_INVALID_PARAMETER;
        if (a[2] && (uint32_t)a[3] < sizeof(object)) return WIN_CNG_SMALL_BUFFER;
        return win_cng_publish(process, *slot, a[1]);
    }

    /* Commit only after the entire guest transfer succeeded. */
    object = *slot;
    uint32_t status;
    if ((uint32_t)a[3]) return WIN_CNG_INVALID_PARAMETER;
    if (win_equal(name, "BCryptHashData")) status = win_cng_update(process, &object, a[1], (uint32_t)a[2]);
    else if (win_equal(name, "BCryptFinishHash")) status = win_cng_finish(process, &object, a[1], (uint32_t)a[2]);
    else return WIN_CNG_NOT_SUPPORTED;
    if (!status) *slot = object;
    return status;
}
