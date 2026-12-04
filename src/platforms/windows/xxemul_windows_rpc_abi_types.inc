/* SPDX-License-Identifier: MIT */

#define WIN_RPC_GUEST_METHODS 48u
#define WIN_RPC_GUEST_ARGUMENTS 16u
#define WIN_RPC_GUEST_INTERFACE_ARGUMENTS 8u
#define WIN_RPC_GUEST_INTERFACE_IN 1u
#define WIN_RPC_GUEST_INTERFACE_OUT 2u
#define WIN_RPC_GUEST_VARIANT 4u
#define WIN_RPC_GUEST_OPTIONAL 8u
#define WIN_RPC_GUEST_DISPATCH_INVOKE 1u
#define WIN_RPC_GUEST_STATIC_IID 0xffu

typedef struct win_rpc_guest_interface {
    uint8_t x86_word;
    uint8_t x64_index;
    uint8_t flags;
    /* A constant IID or the index of the argument holding a REFIID. */
    uint8_t iid_argument;
    uint8_t iid[16];
} win_rpc_guest_interface;

typedef struct win_rpc_guest_method {
    uint8_t x86_words;
    uint8_t x64_args;
    uint8_t interface_count;
    uint8_t flags;
    win_rpc_guest_interface interfaces[WIN_RPC_GUEST_INTERFACE_ARGUMENTS];
} win_rpc_guest_method;

typedef struct win_rpc_guest_abi {
    uint8_t method_count;
    win_rpc_guest_method methods[WIN_RPC_GUEST_METHODS];
} win_rpc_guest_abi;
