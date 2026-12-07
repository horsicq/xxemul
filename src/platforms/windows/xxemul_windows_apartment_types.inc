/* SPDX-License-Identifier: MIT */

#include "xxemul_windows_rpc_abi_types.inc"

#define WIN_APARTMENT_CALLS (WIN_MAX_THREADS * 4u)
#define WIN_APARTMENT_WAIT_STATE 5u
#define WIN_APARTMENT_PROXY_THUNK_OFFSET UINT64_C(0x8ba0)
#define WIN_APARTMENT_RETURN_OFFSET UINT64_C(0x8ea0)

typedef struct win_apartment_proxy {
    uint64_t address, object, identity;
    uint32_t owner, client, references;
    uint8_t iid[16];
    win_rpc_guest_abi *profile;
} win_apartment_proxy;

typedef struct win_apartment_packet {
    uint64_t token, object;
    uint32_t owner;
    uint8_t iid[16];
} win_apartment_packet;

typedef struct win_apartment_interface {
    uint64_t value, proxy, output;
    uint8_t index, flags, iid[16];
} win_apartment_interface;

typedef struct win_apartment_call {
    xxemul_x86_state saved;
    uint64_t saved_handles[WIN_MAX_WAIT_HANDLES];
    uint64_t saved_deadline;
    size_t saved_wait_count;
    uint32_t saved_message_mask;
    uint16_t saved_frame, saved_control;
    uint32_t saved_mxcsr;
    uint8_t saved_blocked, saved_wait_all, saved_wait_messages;

    uint64_t args[WIN_RPC_GUEST_ARGUMENTS], callback_args[WIN_RPC_GUEST_ARGUMENTS];
    uint8_t xmm[4][16];
    win_apartment_interface interfaces[WIN_RPC_GUEST_INTERFACE_ARGUMENTS];
    uint64_t scratch, dispatch_copy, call_sp, result, return_ip, output, identity, held_proxy;
    uint32_t caller, owner, callback_owner;
    uint8_t iid[16];
    uint8_t kind, phase, slot, count, callback_slot, callback_count, interface_count, cursor, caller_count;
    uint8_t queued, parked;
} win_apartment_call;

typedef struct win_apartment_state {
    win_apartment_call calls[WIN_APARTMENT_CALLS];
    win_apartment_proxy *proxies;
    size_t proxy_count, proxy_capacity;
    win_apartment_packet *packets;
    size_t packet_count, packet_capacity;
    uint64_t next_token, vtable;
    uint8_t closing;
} win_apartment_state;
