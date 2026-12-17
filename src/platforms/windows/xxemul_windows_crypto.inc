/* CryptoAPI forwarding (NTkrnl protection library / Delphi-C++ license
 * runtimes use advapi32 CSP calls during startup). Guest handles are opaque
 * per-process tags; the actual provider/hash/key state lives in the host
 * Windows CSP so algorithm and key-derivation semantics stay exact. */

#define WIN_CRYPTO_PROV_SLOTS 8u
#define WIN_CRYPTO_HASH_SLOTS 64u
#define WIN_CRYPTO_KEY_SLOTS 64u
#define WIN_CRYPTO_PROV_TAG UINT32_C(0x43500000)
#define WIN_CRYPTO_HASH_TAG UINT32_C(0x43510000)
#define WIN_CRYPTO_KEY_TAG UINT32_C(0x43520000)
#define WIN_CRYPTO_MAX_BUFFER (UINT64_C(16) * 1024u * 1024u)

static int win_crypto_read_a(xxemul_windows *process, uint64_t address, char *buffer, size_t capacity)
{
    size_t i;
    if (!address) {
        if (capacity) buffer[0] = '\0';
        return 1;
    }
    for (i = 0u; i + 1u < capacity; ++i) {
        uint64_t ch = 0;
        if (!win_load(process, address + i, 1u, &ch)) return 0;
        if (!ch) {
            buffer[i] = '\0';
            return 1;
        }
        buffer[i] = (char)ch;
    }
    buffer[capacity - 1u] = '\0';
    return 1;
}

static int win_crypto_read_w(xxemul_windows *process, uint64_t address, uint16_t *buffer, size_t capacity)
{
    size_t i;
    if (!address) {
        if (capacity) buffer[0] = 0;
        return 1;
    }
    for (i = 0u; i + 1u < capacity; ++i) {
        uint64_t ch = 0;
        if (!win_load(process, address + i * 2u, 2u, &ch)) return 0;
        buffer[i] = (uint16_t)ch;
        if (!ch) return 1;
    }
    buffer[capacity - 1u] = 0;
    return 1;
}

static int win_crypto_store(uint64_t *table, size_t count, uint32_t tag, uint64_t host, uint32_t *guest)
{
    size_t i;
    if (!host) return 0;
    for (i = 0u; i < count; ++i) {
        if (!table[i]) {
            table[i] = host;
            *guest = tag | (uint32_t)(i + 1u);
            return 1;
        }
    }
    return 0;
}

static uint64_t win_crypto_lookup(const uint64_t *table, size_t count, uint32_t tag, uint64_t guest)
{
    uint32_t value = (uint32_t)guest;
    size_t index;
    if ((value & UINT32_C(0xffff0000)) != tag) return 0;
    index = (size_t)(value & UINT32_C(0xffff));
    if (!index || index > count) return 0;
    return table[index - 1u];
}

static xxemul_status win_crypto_failure(xxemul_windows *process, uint64_t *result, uint32_t error)
{
    *result = 0;
    process->last_error = error;
    return XXEMUL_STATUS_OK;
}

#if defined(_WIN32)
static xxemul_status win_crypto_call_impl(xxemul_windows *process, const char *name, const uint64_t *arg, uint64_t *result)
{
    uint8_t word_size = win_word_size(process->emulator);
    if (win_equal(name, "CryptAcquireContextA") || win_equal(name, "CryptAcquireContextW")) {
        HCRYPTPROV provider = 0;
        BOOL ok;
        uint32_t guest_handle = 0;
        char container_a[256], provider_a[256];
        uint16_t container_w[256], provider_w[256];
        if (!arg[0]) return win_crypto_failure(process, result, 87u);
        if (win_equal(name, "CryptAcquireContextA")) {
            if (!win_crypto_read_a(process, arg[1], container_a, sizeof(container_a)) ||
                !win_crypto_read_a(process, arg[2], provider_a, sizeof(provider_a)))
                return XXEMUL_STATUS_ADDRESS_FAULT;
            ok = CryptAcquireContextA(&provider, arg[1] ? container_a : NULL, arg[2] ? provider_a : NULL,
                                      (DWORD)arg[3], (DWORD)arg[4]);
        } else {
            if (!win_crypto_read_w(process, arg[1], container_w, 256u) ||
                !win_crypto_read_w(process, arg[2], provider_w, 256u))
                return XXEMUL_STATUS_ADDRESS_FAULT;
            ok = CryptAcquireContextW(&provider, arg[1] ? (LPWSTR)container_w : NULL,
                                      arg[2] ? (LPWSTR)provider_w : NULL, (DWORD)arg[3], (DWORD)arg[4]);
        }
        if (!ok) return win_crypto_failure(process, result, (uint32_t)GetLastError());
        if (!win_crypto_store(process->crypto_providers, WIN_CRYPTO_PROV_SLOTS, WIN_CRYPTO_PROV_TAG,
                              (uint64_t)(uintptr_t)provider, &guest_handle)) {
            (void)CryptReleaseContext(provider, 0);
            return win_crypto_failure(process, result, 8u);
        }
        if (!win_store(process, arg[0], word_size, guest_handle)) {
            process->crypto_providers[(guest_handle & 0xffffu) - 1u] = 0;
            (void)CryptReleaseContext(provider, 0);
            return XXEMUL_STATUS_ADDRESS_FAULT;
        }
        *result = 1;
        process->last_error = 0;
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "CryptReleaseContext")) {
        HCRYPTPROV provider = (HCRYPTPROV)(uintptr_t)win_crypto_lookup(process->crypto_providers,
                            WIN_CRYPTO_PROV_SLOTS, WIN_CRYPTO_PROV_TAG, arg[0]);
        BOOL ok;
        if (!provider) return win_crypto_failure(process, result, 6u);
        ok = CryptReleaseContext(provider, (DWORD)arg[1]);
        process->crypto_providers[((uint32_t)arg[0] & 0xffffu) - 1u] = 0;
        if (!ok) return win_crypto_failure(process, result, (uint32_t)GetLastError());
        *result = 1;
        process->last_error = 0;
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "CryptCreateHash")) {
        HCRYPTPROV provider = (HCRYPTPROV)(uintptr_t)win_crypto_lookup(process->crypto_providers,
                            WIN_CRYPTO_PROV_SLOTS, WIN_CRYPTO_PROV_TAG, arg[0]);
        HCRYPTKEY key = 0;
        HCRYPTHASH hash = 0;
        uint32_t guest_handle = 0;
        if (!arg[4]) return win_crypto_failure(process, result, 87u);
        if (!provider) return win_crypto_failure(process, result, 6u);
        if (arg[2]) {
            key = (HCRYPTKEY)(uintptr_t)win_crypto_lookup(process->crypto_keys, WIN_CRYPTO_KEY_SLOTS,
                                                          WIN_CRYPTO_KEY_TAG, arg[2]);
            if (!key) return win_crypto_failure(process, result, 6u);
        }
        if (!CryptCreateHash(provider, (ALG_ID)arg[1], key, (DWORD)arg[3], &hash))
            return win_crypto_failure(process, result, (uint32_t)GetLastError());
        if (!win_crypto_store(process->crypto_hashes, WIN_CRYPTO_HASH_SLOTS, WIN_CRYPTO_HASH_TAG,
                              (uint64_t)(uintptr_t)hash, &guest_handle)) {
            (void)CryptDestroyHash(hash);
            return win_crypto_failure(process, result, 8u);
        }
        if (!win_store(process, arg[4], word_size, guest_handle)) {
            process->crypto_hashes[(guest_handle & 0xffffu) - 1u] = 0;
            (void)CryptDestroyHash(hash);
            return XXEMUL_STATUS_ADDRESS_FAULT;
        }
        *result = 1;
        process->last_error = 0;
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "CryptHashData")) {
        HCRYPTHASH hash = (HCRYPTHASH)(uintptr_t)win_crypto_lookup(process->crypto_hashes,
                            WIN_CRYPTO_HASH_SLOTS, WIN_CRYPTO_HASH_TAG, arg[0]);
        DWORD length = (DWORD)arg[2];
        uint8_t *buffer = NULL;
        BOOL ok;
        if (!hash) return win_crypto_failure(process, result, 6u);
        if (length) {
            if (length > WIN_CRYPTO_MAX_BUFFER) return win_crypto_failure(process, result, 87u);
            buffer = (uint8_t *)malloc(length);
            if (!buffer) return win_crypto_failure(process, result, 8u);
            if (!win_read(process, arg[1], buffer, length)) {
                free(buffer);
                return XXEMUL_STATUS_ADDRESS_FAULT;
            }
        }
        ok = CryptHashData(hash, buffer, length, (DWORD)arg[3]);
        free(buffer);
        if (!ok) return win_crypto_failure(process, result, (uint32_t)GetLastError());
        *result = 1;
        process->last_error = 0;
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "CryptDeriveKey")) {
        HCRYPTPROV provider = (HCRYPTPROV)(uintptr_t)win_crypto_lookup(process->crypto_providers,
                            WIN_CRYPTO_PROV_SLOTS, WIN_CRYPTO_PROV_TAG, arg[0]);
        HCRYPTHASH hash = (HCRYPTHASH)(uintptr_t)win_crypto_lookup(process->crypto_hashes,
                            WIN_CRYPTO_HASH_SLOTS, WIN_CRYPTO_HASH_TAG, arg[2]);
        HCRYPTKEY key = 0;
        uint32_t guest_handle = 0;
        if (!arg[4]) return win_crypto_failure(process, result, 87u);
        if (!provider || !hash) return win_crypto_failure(process, result, 6u);
        if (!CryptDeriveKey(provider, (ALG_ID)arg[1], hash, (DWORD)arg[3], &key))
            return win_crypto_failure(process, result, (uint32_t)GetLastError());
        if (!win_crypto_store(process->crypto_keys, WIN_CRYPTO_KEY_SLOTS, WIN_CRYPTO_KEY_TAG,
                              (uint64_t)(uintptr_t)key, &guest_handle)) {
            (void)CryptDestroyKey(key);
            return win_crypto_failure(process, result, 8u);
        }
        if (!win_store(process, arg[4], word_size, guest_handle)) {
            process->crypto_keys[(guest_handle & 0xffffu) - 1u] = 0;
            (void)CryptDestroyKey(key);
            return XXEMUL_STATUS_ADDRESS_FAULT;
        }
        *result = 1;
        process->last_error = 0;
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "CryptEncrypt") || win_equal(name, "CryptDecrypt")) {
        int encrypt = win_equal(name, "CryptEncrypt");
        HCRYPTKEY key = (HCRYPTKEY)(uintptr_t)win_crypto_lookup(process->crypto_keys,
                        WIN_CRYPTO_KEY_SLOTS, WIN_CRYPTO_KEY_TAG, arg[0]);
        HCRYPTHASH hash = 0;
        uint64_t length_value = 0;
        DWORD length, original_length;
        uint32_t buffer_length = encrypt ? (uint32_t)arg[6] : 0u;
        uint64_t limit;
        uint8_t *buffer;
        BOOL ok;
        if (!key) return win_crypto_failure(process, result, 6u);
        if (arg[1]) {
            hash = (HCRYPTHASH)(uintptr_t)win_crypto_lookup(process->crypto_hashes, WIN_CRYPTO_HASH_SLOTS,
                                                            WIN_CRYPTO_HASH_TAG, arg[1]);
            if (!hash) return win_crypto_failure(process, result, 6u);
        }
        if (!arg[encrypt ? 5 : 5]) return win_crypto_failure(process, result, 87u);
        if (!win_load(process, arg[5], 4u, &length_value)) return XXEMUL_STATUS_ADDRESS_FAULT;
        length = (DWORD)length_value;
        original_length = length;
        if (!arg[4]) {
            ok = encrypt ? CryptEncrypt(key, hash, (BOOL)arg[2], (DWORD)arg[3], NULL, &length, (DWORD)arg[6])
                         : CryptDecrypt(key, hash, (BOOL)arg[2], (DWORD)arg[3], NULL, &length);
            if (!ok) return win_crypto_failure(process, result, (uint32_t)GetLastError());
            if (!win_store(process, arg[5], 4u, length)) return XXEMUL_STATUS_ADDRESS_FAULT;
            *result = 1;
            process->last_error = 0;
            return XXEMUL_STATUS_OK;
        }
        limit = encrypt ? ((uint64_t)buffer_length > (uint64_t)length ? (uint64_t)buffer_length : (uint64_t)length)
                        : (uint64_t)length;
        if (limit > WIN_CRYPTO_MAX_BUFFER) return win_crypto_failure(process, result, 87u);
        buffer = (uint8_t *)malloc((size_t)(limit ? limit : 1u));
        if (!buffer) return win_crypto_failure(process, result, 8u);
        if (!win_read(process, arg[4], buffer, (size_t)(limit ? limit : 0u))) {
            free(buffer);
            return XXEMUL_STATUS_ADDRESS_FAULT;
        }
        if (encrypt) {
            ok = CryptEncrypt(key, hash, (BOOL)arg[2], (DWORD)arg[3], buffer, &length, (DWORD)arg[6]);
        } else {
            length = original_length;
            ok = CryptDecrypt(key, hash, (BOOL)arg[2], (DWORD)arg[3], buffer, &length);
        }
        if (!ok) {
            uint32_t error = (uint32_t)GetLastError();
            free(buffer);
            return win_crypto_failure(process, result, error);
        }
        if (length) {
            size_t write_length = (size_t)length;
            if (write_length > (size_t)limit) write_length = (size_t)limit;
            if (!win_write(process, arg[4], buffer, write_length)) {
                free(buffer);
                return XXEMUL_STATUS_ADDRESS_FAULT;
            }
        }
        free(buffer);
        if (!win_store(process, arg[5], 4u, length)) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = 1;
        process->last_error = 0;
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "CryptDestroyKey")) {
        HCRYPTKEY key = (HCRYPTKEY)(uintptr_t)win_crypto_lookup(process->crypto_keys, WIN_CRYPTO_KEY_SLOTS,
                            WIN_CRYPTO_KEY_TAG, arg[0]);
        uint32_t value = (uint32_t)arg[0];
        if (!key || (value & UINT32_C(0xffff0000)) != WIN_CRYPTO_KEY_TAG) return win_crypto_failure(process, result, 6u);
        if (!CryptDestroyKey(key)) return win_crypto_failure(process, result, (uint32_t)GetLastError());
        process->crypto_keys[(value & 0xffffu) - 1u] = 0;
        *result = 1;
        process->last_error = 0;
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "CryptDestroyHash")) {
        HCRYPTHASH hash = (HCRYPTHASH)(uintptr_t)win_crypto_lookup(process->crypto_hashes,
                            WIN_CRYPTO_HASH_SLOTS, WIN_CRYPTO_HASH_TAG, arg[0]);
        uint32_t value = (uint32_t)arg[0];
        if (!hash || (value & UINT32_C(0xffff0000)) != WIN_CRYPTO_HASH_TAG) return win_crypto_failure(process, result, 6u);
        if (!CryptDestroyHash(hash)) return win_crypto_failure(process, result, (uint32_t)GetLastError());
        process->crypto_hashes[(value & 0xffffu) - 1u] = 0;
        *result = 1;
        process->last_error = 0;
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "CryptGenRandom")) {
        HCRYPTPROV provider = (HCRYPTPROV)(uintptr_t)win_crypto_lookup(process->crypto_providers,
                            WIN_CRYPTO_PROV_SLOTS, WIN_CRYPTO_PROV_TAG, arg[0]);
        DWORD length = (DWORD)arg[1];
        uint8_t *buffer;
        BOOL ok;
        if (!provider) return win_crypto_failure(process, result, 6u);
        if (!length) {
            *result = arg[2] != 0 ? 1u : 0u;
            return XXEMUL_STATUS_OK;
        }
        if (length > WIN_CRYPTO_MAX_BUFFER) return win_crypto_failure(process, result, 87u);
        buffer = (uint8_t *)malloc(length);
        if (!buffer) return win_crypto_failure(process, result, 8u);
        ok = CryptGenRandom(provider, length, buffer);
        if (ok && !win_write(process, arg[2], buffer, length)) {
            free(buffer);
            return XXEMUL_STATUS_ADDRESS_FAULT;
        }
        free(buffer);
        if (!ok) return win_crypto_failure(process, result, (uint32_t)GetLastError());
        *result = 1;
        process->last_error = 0;
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "CryptGetHashParam")) {
        HCRYPTHASH hash = (HCRYPTHASH)(uintptr_t)win_crypto_lookup(process->crypto_hashes,
                            WIN_CRYPTO_HASH_SLOTS, WIN_CRYPTO_HASH_TAG, arg[0]);
        uint64_t length_value = 0;
        DWORD length;
        uint8_t *buffer = NULL;
        BOOL ok;
        if (!hash) return win_crypto_failure(process, result, 6u);
        if (!arg[3]) return win_crypto_failure(process, result, 87u);
        if (!win_load(process, arg[3], 4u, &length_value)) return XXEMUL_STATUS_ADDRESS_FAULT;
        length = (DWORD)length_value;
        if (arg[2] && length) {
            if (length > WIN_CRYPTO_MAX_BUFFER) return win_crypto_failure(process, result, 87u);
            buffer = (uint8_t *)malloc(length);
            if (!buffer) return win_crypto_failure(process, result, 8u);
        }
        ok = CryptGetHashParam(hash, (DWORD)arg[1], buffer, &length, (DWORD)arg[4]);
        if (!ok) {
            free(buffer);
            return win_crypto_failure(process, result, (uint32_t)GetLastError());
        }
        if (length && !win_store(process, arg[3], 4u, length)) {
            free(buffer);
            return XXEMUL_STATUS_ADDRESS_FAULT;
        }
        if (arg[2] && length && buffer && !win_write(process, arg[2], buffer, length)) {
            free(buffer);
            return XXEMUL_STATUS_ADDRESS_FAULT;
        }
        free(buffer);
        *result = 1;
        process->last_error = 0;
        return XXEMUL_STATUS_OK;
    }
    (void)word_size;
    return win_crypto_failure(process, result, 120u);
}
#else
static xxemul_status win_crypto_call_impl(xxemul_windows *process, const char *name, const uint64_t *arg, uint64_t *result)
{
    (void)name;
    (void)arg;
    return win_crypto_failure(process, result, 120u);
}
#endif

static xxemul_status win_crypto_call(xxemul_windows *process, const char *name, const uint64_t *arg, uint64_t *result)
{
    if (getenv("XXEMUL_WIN_CRYPTO_TRACE"))
        fprintf(stderr, "[xxemul crypto] %s arg0=%llx arg1=%llx arg2=%llx arg3=%llx arg4=%llx arg5=%llx arg6=%llx\n",
                name, (unsigned long long)arg[0], (unsigned long long)arg[1], (unsigned long long)arg[2],
                (unsigned long long)arg[3], (unsigned long long)arg[4], (unsigned long long)arg[5],
                (unsigned long long)arg[6]);
    return win_crypto_call_impl(process, name, arg, result);
}
