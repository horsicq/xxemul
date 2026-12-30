/* SPDX-License-Identifier: MIT */

/* Read reflective metadata on the host. The server and every interface
 * pointer are guest objects, and the execution plan runs on the guest CPU. */
static HRESULT win_typeinfo_find_function(ITypeInfo *type, MEMBERID id, USHORT flags, unsigned depth,
                                           ITypeInfo **owner, FUNCDESC **function)
{
    if (depth == 16u) return DISP_E_MEMBERNOTFOUND;
    TYPEATTR *attributes = NULL;
    HRESULT status = ITypeInfo_GetTypeAttr(type, &attributes);
    if (FAILED(status)) return status;
    const TYPEKIND kind = attributes->typekind;
    const UINT count = attributes->cFuncs, bases = attributes->cImplTypes;
    const WORD type_flags = attributes->wTypeFlags;
    ITypeInfo_ReleaseTypeAttr(type, attributes);
    if (kind == TKIND_DISPATCH && (type_flags & TYPEFLAG_FDUAL)) {
        HREFTYPE ref;
        ITypeInfo *vtable = NULL;
        status = ITypeInfo_GetRefTypeOfImplType(type, (UINT)-1, &ref);
        if (SUCCEEDED(status)) status = ITypeInfo_GetRefTypeInfo(type, ref, &vtable);
        if (FAILED(status)) return status;
        status = win_typeinfo_find_function(vtable, id, flags, depth + 1u, owner, function);
        ITypeInfo_Release(vtable);
        return status;
    }
    if (kind != TKIND_INTERFACE) return DISP_E_MEMBERNOTFOUND;
    for (UINT i = 0u; i < count; ++i) {
        FUNCDESC *candidate = NULL;
        status = ITypeInfo_GetFuncDesc(type, i, &candidate);
        if (FAILED(status)) return status;
        if (candidate->memid == id && (candidate->invkind & flags)) {
            *owner = type;
            *function = candidate;
            ITypeInfo_AddRef(type);
            return S_OK;
        }
        ITypeInfo_ReleaseFuncDesc(type, candidate);
    }
    for (UINT i = 0u; i < bases; ++i) {
        HREFTYPE ref;
        ITypeInfo *base = NULL;
        status = ITypeInfo_GetRefTypeOfImplType(type, i, &ref);
        if (SUCCEEDED(status)) status = ITypeInfo_GetRefTypeInfo(type, ref, &base);
        if (FAILED(status)) continue;
        status = win_typeinfo_find_function(base, id, flags, depth + 1u, owner, function);
        ITypeInfo_Release(base);
        if (status != DISP_E_MEMBERNOTFOUND) return status;
    }
    return DISP_E_MEMBERNOTFOUND;
}

static VARTYPE win_typeinfo_value_type(ITypeInfo *type, const TYPEDESC *desc, unsigned depth)
{
    if (depth == 8u) return VT_ILLEGAL;
    if (desc->vt == VT_PTR && desc->lptdesc) {
        VARTYPE below = win_typeinfo_value_type(type, desc->lptdesc, depth + 1u);
        return below == VT_ILLEGAL || (below & VT_BYREF) ? VT_ILLEGAL : below | VT_BYREF;
    }
    if (desc->vt != VT_USERDEFINED) return desc->vt;
    ITypeInfo *reference = NULL;
    if (FAILED(ITypeInfo_GetRefTypeInfo(type, desc->hreftype, &reference))) return VT_ILLEGAL;
    TYPEATTR *attributes = NULL;
    VARTYPE value = VT_ILLEGAL;
    if (SUCCEEDED(ITypeInfo_GetTypeAttr(reference, &attributes))) {
        if (attributes->typekind == TKIND_ENUM) value = VT_I4;
        else if (attributes->typekind == TKIND_ALIAS) value = win_typeinfo_value_type(reference, &attributes->tdescAlias, depth + 1u);
        ITypeInfo_ReleaseTypeAttr(reference, attributes);
    }
    ITypeInfo_Release(reference);
    return value;
}

static unsigned win_typeinfo_scalar_size(VARTYPE type)
{
    switch (type) {
        case VT_I1: case VT_UI1: return 1u;
        case VT_I2: case VT_UI2: case VT_BOOL: return 2u;
        case VT_I4: case VT_UI4: case VT_INT: case VT_UINT: case VT_R4: case VT_ERROR: return 4u;
        case VT_I8: case VT_UI8: case VT_R8: case VT_CY: case VT_DATE: return 8u;
        default: return 0u;
    }
}

static HRESULT win_typeinfo_coerce_scalar(VARTYPE src_type, uint64_t src_value, VARTYPE target, uint64_t *value)
{
    if (!win_typeinfo_scalar_size(src_type) || !win_typeinfo_scalar_size(target)) return DISP_E_TYPEMISMATCH;
    if (src_type == target) {
        *value = src_value;
        return S_OK;
    }
    VARIANT source = {0}, converted = {0};
    V_VT(&source) = src_type;
    memcpy(&V_I8(&source), &src_value, sizeof(src_value));
    HRESULT status = VariantChangeType(&converted, &source, 0u, target);
    if (SUCCEEDED(status)) memcpy(value, &V_I8(&converted), sizeof(*value));
    return status;
}

static HRESULT win_typeinfo_append_value(xxemul_windows *process, win_typeinfo_plan *plan, VARTYPE target,
                                          VARTYPE input, uint64_t value)
{
    const uint8_t width = win_word_size(process->emulator);
    const unsigned scalar_size = win_typeinfo_scalar_size(target & VT_TYPEMASK);
    if (target & VT_BYREF) {
        unsigned required = scalar_size;
        if ((target & VT_TYPEMASK) == VT_BSTR) required = width;
        if ((target & VT_TYPEMASK) == VT_VARIANT) required = width == 8u ? 24u : 16u;
        if (!required || target != input || !win_memory_span(process, value, required)) return DISP_E_TYPEMISMATCH;
    } else {
        if (input & VT_BYREF) {
            input &= VT_TYPEMASK;
            unsigned size = input == VT_BSTR ? width : win_typeinfo_scalar_size(input);
            if (!size || !win_load(process, value, (uint8_t)size, &value)) return DISP_E_TYPEMISMATCH;
        }
        if (target == VT_BSTR) {
            if (input != VT_BSTR) return DISP_E_TYPEMISMATCH;
        } else {
            HRESULT status = win_typeinfo_coerce_scalar(input, value, target, &value);
            if (FAILED(status)) return status;
        }
    }
    const unsigned words = width == 4u && !(target & VT_BYREF) && scalar_size == 8u ? 2u : 1u;
    if (plan->count + words > sizeof(plan->args) / sizeof(*plan->args)) return E_NOTIMPL;
    if (width == 8u && (target == VT_R4 || target == VT_R8)) plan->float_mask |= (uint16_t)(1u << plan->count);
    plan->args[plan->count++] = width == 4u ? (uint32_t)value : value;
    if (words == 2u) plan->args[plan->count++] = (uint32_t)(value >> 32u);
    return S_OK;
}

static HRESULT win_typeinfo_bind_arguments(xxemul_windows *process, const uint64_t *args, unsigned count,
                                            uint64_t *variants, int *bindings)
{
    if (!args[4]) return E_POINTER;
    const uint8_t width = win_word_size(process->emulator);
    uint8_t header[24];
    if (!win_read(process, args[4], header, 2u * width + 8u)) return E_POINTER;
    const unsigned supplied = win_le32(header + 2u * width), named = win_le32(header + 2u * width + 4u);
    const uint64_t ids = width == 8u ? win_le64(header + width) : win_le32(header + width);
    *variants = width == 8u ? win_le64(header) : win_le32(header);
    if (supplied > count || named > supplied) return DISP_E_BADPARAMCOUNT;
    if ((supplied && !*variants) || (named && !ids)) return E_POINTER;
    for (unsigned i = 0u; i < count; ++i) bindings[i] = -1;
    for (unsigned i = 0u; i < named; ++i) {
        uint64_t id;
        if (!win_rpc_guest_field(process, ids, i * 4u, 4u, &id)) return E_POINTER;
        unsigned parameter = (unsigned)id;
        if ((int32_t)id == DISPID_PROPERTYPUT && ((uint16_t)args[3] & (DISPATCH_PROPERTYPUT | DISPATCH_PROPERTYPUTREF)) && count)
            parameter = count - 1u;
        if (parameter >= count || bindings[parameter] >= 0) return DISP_E_PARAMNOTFOUND;
        bindings[parameter] = (int)i;
    }
    unsigned positions[16], position_count = 0u;
    for (unsigned i = 0u; i < count && position_count < supplied - named; ++i) {
        if (bindings[i] < 0) positions[position_count++] = i;
    }
    if (position_count != supplied - named) return DISP_E_BADPARAMCOUNT;
    for (unsigned i = named; i < supplied; ++i) bindings[positions[--position_count]] = (int)i;
    return S_OK;
}

static HRESULT win_typeinfo_decode_parameters(xxemul_windows *process, ITypeInfo *type, const FUNCDESC *function,
                                               const uint64_t *args, win_typeinfo_plan *plan)
{
    const uint8_t width = win_word_size(process->emulator);
    if (!args[1] || !args[4]) return E_POINTER;
    if (function->cParams < 0 || (unsigned)function->cParams >= sizeof(plan->args) / sizeof(*plan->args) ||
        function->funckind != FUNC_PUREVIRTUAL || function->callconv != CC_STDCALL ||
        function->elemdescFunc.tdesc.vt != VT_HRESULT || function->oVft < 0 ||
        (unsigned)function->oVft % sizeof(void *) || (unsigned)function->oVft / sizeof(void *) > UINT8_MAX)
        return E_NOTIMPL;
    /* OleAut normalizes reflected vtable offsets to the loader's host width. */
    plan->slot = (uint8_t)((unsigned)function->oVft / sizeof(void *));
    plan->count = 1u;
    plan->args[0] = args[1];
    unsigned count = 0u;
    for (int i = 0; i < function->cParams; ++i) {
        if (!(function->lprgelemdescParam[i].paramdesc.wParamFlags & (PARAMFLAG_FRETVAL | PARAMFLAG_FLCID))) ++count;
    }
    uint64_t variants;
    int bindings[16];
    HRESULT status = win_typeinfo_bind_arguments(process, args, count, &variants, bindings);
    if (FAILED(status)) return status;
    unsigned argument = 0u, retval_slot = 0u;
    for (int i = 0; i < function->cParams; ++i) {
        const ELEMDESC *param = &function->lprgelemdescParam[i];
        const USHORT flags = param->paramdesc.wParamFlags;
        const VARTYPE target = win_typeinfo_value_type(type, &param->tdesc, 0u);
        if (target == VT_ILLEGAL) return E_NOTIMPL;
        if (flags & PARAMFLAG_FRETVAL) {
            if (retval_slot || !(target & VT_BYREF) || plan->count == sizeof(plan->args) / sizeof(*plan->args)) return E_NOTIMPL;
            plan->retval_type = target & VT_TYPEMASK;
            if (plan->retval_type != VT_BSTR && plan->retval_type != VT_VARIANT && !win_typeinfo_scalar_size(plan->retval_type)) return E_NOTIMPL;
            retval_slot = plan->count++;
            continue;
        }
        if (flags & PARAMFLAG_FLCID) {
            status = win_typeinfo_append_value(process, plan, target, VT_UI4, WIN_DEFAULT_LANGID);
            if (FAILED(status)) return status;
            continue;
        }
        int binding = bindings[argument++];
        uint8_t bytes[24];
        const size_t size = width == 8u ? 24u : 16u;
        VARTYPE input = VT_EMPTY;
        uint64_t value = 0u;
        if (binding >= 0) {
            if (variants > UINT64_MAX - (unsigned)binding * size || !win_read(process, variants + (unsigned)binding * size, bytes, size)) return E_POINTER;
            input = win_le16(bytes);
            value = win_le64(bytes + 8u);
            if (input == VT_ERROR && (uint32_t)value == (uint32_t)DISP_E_PARAMNOTFOUND && (flags & PARAMFLAG_FOPT)) binding = -1;
        }
        if (binding < 0) {
            const PARAMDESCEX *default_value = param->paramdesc.pparamdescex;
            if (!(flags & PARAMFLAG_FHASDEFAULT) || !default_value) return DISP_E_PARAMNOTOPTIONAL;
            const VARIANT *native = &default_value->varDefaultValue;
            input = V_VT(native);
            if (!win_typeinfo_scalar_size(input)) return E_NOTIMPL;
            memcpy(&value, &V_I8(native), sizeof(value));
        }
        if (target == VT_VARIANT && binding >= 0 && width == 4u) {
            if (plan->count + 4u > sizeof(plan->args) / sizeof(*plan->args)) return E_NOTIMPL;
            for (unsigned j = 0u; j < 4u; ++j) plan->args[plan->count++] = win_le32(bytes + j * 4u);
        } else {
            status = win_typeinfo_append_value(process, plan, target, input, value);
            if (FAILED(status)) {
                if (args[7] && binding >= 0 && !win_store(process, args[7], 4u, (unsigned)binding)) return E_POINTER;
                return status;
            }
        }
    }
    if (retval_slot) {
        plan->retval = win_heap_alloc(process, 24u);
        if (!plan->retval) return E_OUTOFMEMORY;
        const uint8_t zero[24] = {0};
        if (!win_write(process, plan->retval, zero, sizeof(zero))) {
            win_allocation *entry = win_find_allocation(process, plan->retval);
            if (entry) win_allocation_release(process, entry);
            plan->retval = 0u;
            return E_POINTER;
        }
        plan->args[retval_slot] = plan->retval;
    }
    return S_OK;
}

static HRESULT win_typeinfo_decode_invoke(xxemul_windows *process, ITypeInfo *type, const uint64_t *args, win_typeinfo_plan *plan)
{
    memset(plan, 0, sizeof(*plan));
    ITypeInfo *owner = NULL;
    FUNCDESC *function = NULL;
    HRESULT status = win_typeinfo_find_function(type, (MEMBERID)(uint32_t)args[2], (USHORT)args[3], 0u, &owner, &function);
    if (FAILED(status)) return status;
    status = win_typeinfo_decode_parameters(process, owner, function, args, plan);
    ITypeInfo_ReleaseFuncDesc(owner, function);
    ITypeInfo_Release(owner);
    return status;
}
