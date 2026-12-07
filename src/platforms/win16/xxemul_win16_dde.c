/* SPDX-License-Identifier: MIT */
#include "xxemul_win16_dialogs.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    DDE_INITIALIZE = 2, DDE_UNINITIALIZE = 3, DDE_CONNECT = 7, DDE_DISCONNECT = 8,
    DDE_CLIENT_TRANSACTION = 11, DDE_GET_LAST_ERROR = 20,
    DDE_CREATE_STRING = 21, DDE_FREE_STRING = 22, DDE_QUERY_STRING = 23, DDE_NAME_SERVICE = 27,
    DMLERR_DLL_USAGE = 0x4004, DMLERR_INVALIDPARAMETER = 0x4006, DMLERR_MEMORY_ERROR = 0x4008,
    DMLERR_NO_CONV_ESTABLISHED = 0x400a,
    APPCMD_CLIENTONLY = 0x10, APPCMD_FILTERINITS = 0x20, APPCLASS_MASK = 0x0f,
    CBF_FAIL_SELFCONNECTIONS = 0x1000, CBF_FAIL_CONNECTIONS = 0x2000,
    DNS_REGISTER = 1, DNS_UNREGISTER = 2, DNS_FILTERON = 4, DNS_FILTEROFF = 8,
    CP_WINANSI = 1004
};

struct dde_string {
    char name[256];
    uint32_t handle, references;
    uint8_t registered;
};

struct dde_instance {
    struct dde_string strings[32];
    uint32_t id, callback, flags;
    uint16_t error;
};

struct win16_dde {
    struct dde_instance instances[8];
    uint32_t next_instance, next_string;
};

static int names_equal(const char *left, const char *right)
{
    while (*left && tolower((unsigned char)*left) == tolower((unsigned char)*right)) { ++left; ++right; }
    return *left == *right;
}

static struct dde_instance *find_instance(const xxemul_win16 *process, uint32_t id)
{
    if (!id || !process->dde) return NULL;
    for (unsigned i = 0; i < sizeof(process->dde->instances) / sizeof(process->dde->instances[0]); ++i)
        if (process->dde->instances[i].id == id) return &process->dde->instances[i];
    return NULL;
}

static struct dde_string *find_string(struct dde_instance *instance, uint32_t handle)
{
    if (!handle) return NULL;
    for (unsigned i = 0; i < sizeof(instance->strings) / sizeof(instance->strings[0]); ++i)
        if (instance->strings[i].handle == handle) return &instance->strings[i];
    return NULL;
}

static uint16_t dde_initialize(xxemul_win16 *process, const uint8_t *args)
{
    uint8_t *out = win16_guest_pointer(process, win16_u32(args + 12u), 4u, 1);
    uint32_t callback = win16_u32(args + 8u), flags = win16_u32(args + 4u);
    if (!out || !win16_guest_code(process, callback) || win16_u32(args)) return DMLERR_INVALIDPARAMETER;
    if (flags & APPCLASS_MASK) return DMLERR_DLL_USAGE;
    uint32_t id = win16_u32(out);
    if (id) {
        struct dde_instance *instance = find_instance(process, id);
        if (!instance || instance->callback != callback) return DMLERR_INVALIDPARAMETER;
        instance->flags = flags;
        return 0u;
    }

    if (!process->dde) process->dde = calloc(1u, sizeof(*process->dde));
    if (!process->dde) return DMLERR_MEMORY_ERROR;
    for (unsigned i = 0; i < sizeof(process->dde->instances) / sizeof(process->dde->instances[0]); ++i) {
        struct dde_instance *instance = &process->dde->instances[i];
        if (instance->id) continue;
        instance->id = ++process->dde->next_instance;
        instance->callback = callback;
        instance->flags = flags | APPCMD_FILTERINITS;
        win16_put32(out, instance->id);
        return 0u;
    }
    return DMLERR_MEMORY_ERROR;
}

static uint32_t dde_create_string(xxemul_win16 *process, struct dde_instance *instance, const uint8_t *args)
{
    uint16_t codepage = win16_u16(args);
    size_t length;
    const char *name = win16_guest_string(process, win16_u32(args + 2u), &length);
    if ((codepage && codepage != CP_WINANSI) || !name || !length || length >= sizeof(instance->strings[0].name)) {
        instance->error = DMLERR_INVALIDPARAMETER;
        return 0u;
    }
    struct dde_string *free_slot = NULL;
    for (unsigned i = 0; i < sizeof(instance->strings) / sizeof(instance->strings[0]); ++i) {
        struct dde_string *entry = &instance->strings[i];
        if (entry->handle) {
            if (names_equal(name, entry->name)) {
                if (entry->references < UINT32_MAX) ++entry->references;
                return entry->handle;
            }
        } else if (!free_slot) free_slot = entry;
    }
    if (!free_slot) { instance->error = DMLERR_MEMORY_ERROR; return 0u; }
    memcpy(free_slot->name, name, length + 1u);
    free_slot->handle = ++process->dde->next_string;
    free_slot->references = 1u;
    return free_slot->handle;
}

static uint32_t dde_name_service(struct dde_instance *instance, struct dde_string *entry, const uint8_t *args)
{
    uint16_t flags = win16_u16(args);
    const unsigned known = DNS_REGISTER | DNS_UNREGISTER | DNS_FILTERON | DNS_FILTEROFF;
    if (!flags || (flags & ~known) || win16_u32(args + 2u) ||
        ((flags & (DNS_REGISTER | DNS_UNREGISTER)) == (DNS_REGISTER | DNS_UNREGISTER)) ||
        ((flags & (DNS_FILTERON | DNS_FILTEROFF)) == (DNS_FILTERON | DNS_FILTEROFF)) ||
        ((flags & DNS_REGISTER) && (!entry || (instance->flags & APPCMD_CLIENTONLY)))) {
        instance->error = DMLERR_INVALIDPARAMETER;
        return 0u;
    }
    if (flags & DNS_REGISTER) entry->registered = 1u;
    if (flags & DNS_UNREGISTER) {
        for (unsigned i = 0; i < sizeof(instance->strings) / sizeof(instance->strings[0]); ++i) {
            struct dde_string *service = &instance->strings[i];
            if (entry && entry != service) continue;
            service->registered = 0u;
            if (!service->references) service->handle = 0u;
        }
    }
    if (flags & DNS_FILTERON) instance->flags |= APPCMD_FILTERINITS;
    if (flags & DNS_FILTEROFF) instance->flags &= ~APPCMD_FILTERINITS;
    return 1u;
}

static xxemul_status dde_connect(xxemul_win16 *process, struct dde_instance *instance,
                                 const struct dde_string *service)
{
    for (const xxemul_win16 *task = win16_first_task(process); task; task = task->child ? task->child->win16 : NULL) {
        if (!task->dde) continue;
        for (unsigned i = 0; i < sizeof(task->dde->instances) / sizeof(task->dde->instances[0]); ++i) {
            const struct dde_instance *peer = &task->dde->instances[i];
            if (!peer->id || (peer->flags & (APPCMD_CLIENTONLY | CBF_FAIL_CONNECTIONS)) ||
                (peer == instance && (peer->flags & CBF_FAIL_SELFCONNECTIONS))) continue;
            for (unsigned j = 0; j < sizeof(peer->strings) / sizeof(peer->strings[0]); ++j) {
                const struct dde_string *name = &peer->strings[j];
                if (name->registered && (!service || names_equal(service->name, name->name))) {
                    snprintf(process->error, sizeof(process->error), "Win16 DDE conversation with service %.100s is unsupported", name->name);
                    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                }
            }
        }
    }
    instance->error = DMLERR_NO_CONV_ESTABLISHED;
    return XXEMUL_STATUS_OK;
}

xxemul_status win16_dde_api(xxemul_win16 *process, unsigned ordinal, const uint8_t *args, uint32_t *result)
{
    if (ordinal == DDE_INITIALIZE) {
        *result = dde_initialize(process, args);
        return XXEMUL_STATUS_OK;
    }
    if (ordinal == DDE_DISCONNECT || ordinal == DDE_CLIENT_TRANSACTION) {
        /* No conversation handles are issued until local DDE servers can participate. */
        *result = 0u;
        return XXEMUL_STATUS_OK;
    }
    unsigned instance_offset = ordinal == DDE_CREATE_STRING ? 6u : ordinal == DDE_NAME_SERVICE ? 10u :
                               ordinal == DDE_CONNECT ? 12u : ordinal == DDE_QUERY_STRING ? 14u :
                               ordinal == DDE_FREE_STRING ? 4u : 0u;
    struct dde_instance *instance = find_instance(process, win16_u32(args + instance_offset));
    if (!instance) {
        if (ordinal == DDE_GET_LAST_ERROR) *result = DMLERR_INVALIDPARAMETER;
        return XXEMUL_STATUS_OK;
    }
    if (ordinal == DDE_GET_LAST_ERROR) {
        *result = instance->error;
        instance->error = 0u;
        return XXEMUL_STATUS_OK;
    }
    if (ordinal == DDE_UNINITIALIZE) {
        *instance = (struct dde_instance){0};
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (ordinal == DDE_CREATE_STRING) {
        *result = dde_create_string(process, instance, args);
        return XXEMUL_STATUS_OK;
    }

    unsigned string_offset = ordinal == DDE_NAME_SERVICE ? 6u : ordinal == DDE_QUERY_STRING ? 10u :
                             ordinal == DDE_CONNECT ? 8u : 0u;
    uint32_t handle = win16_u32(args + string_offset);
    struct dde_string *entry = find_string(instance, handle);
    if (handle && !entry) { instance->error = DMLERR_INVALIDPARAMETER; return XXEMUL_STATUS_OK; }
    if (ordinal == DDE_NAME_SERVICE) *result = dde_name_service(instance, entry, args);
    else if (ordinal == DDE_CONNECT) {
        uint32_t topic = win16_u32(args + 4u);
        if (!topic || find_string(instance, topic)) return dde_connect(process, instance, entry);
        instance->error = DMLERR_INVALIDPARAMETER;
    } else if (!entry || !entry->references) instance->error = DMLERR_INVALIDPARAMETER;
    else if (ordinal == DDE_FREE_STRING) {
        if (!--entry->references && !entry->registered) entry->handle = 0u;
        *result = 1u;
    } else if (ordinal == DDE_QUERY_STRING) {
        uint16_t codepage = win16_u16(args);
        if (codepage && codepage != CP_WINANSI) { instance->error = DMLERR_INVALIDPARAMETER; return XXEMUL_STATUS_OK; }
        size_t length = strlen(entry->name);
        uint32_t address = win16_u32(args + 6u), capacity = win16_u32(args + 2u);
        if (address) {
            if (!capacity) return XXEMUL_STATUS_OK;
            if (length >= capacity) length = capacity - 1u;
            uint8_t *out = win16_guest_pointer(process, address, length + 1u, 1);
            if (!out) { instance->error = DMLERR_INVALIDPARAMETER; return XXEMUL_STATUS_OK; }
            memcpy(out, entry->name, length);
            out[length] = 0u;
        }
        *result = (uint32_t)length;
    }
    return XXEMUL_STATUS_OK;
}
