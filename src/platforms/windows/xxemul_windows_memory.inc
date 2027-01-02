/* Explicit current-backed Windows page profile, independent of host permissions. */
#define WIN_MEMORY_PAGE_SIZE UINT64_C(4096)
/* Protection of an image page before the first write, from the section table. */
static uint32_t win_image_page_protect(const uint8_t *image,uint64_t size,uint64_t rva)
{
    static const uint8_t protection[8]={1u,0x10u,2u,0x20u,8u,0x80u,8u,0x80u}; /* execute 1, read 2, write 4 */
    uint32_t nt,sections,table,i;
    if(size<0x40u||(nt=win_le32(image+0x3cu))>size||size-nt<24u+40u)return 0x80u;
    /* Sections closer than a page share pages: Windows maps such an image as one piece. */
    if(win_le32(image+nt+24u+32u)<4096u)return 0x80u;
    sections=win_le16(image+nt+6u);table=nt+24u+win_le16(image+nt+20u);
    for(i=0u;i<sections&&(uint64_t)table+(i+1u)*40u<=size;++i){
        const uint8_t *section=image+table+i*40u;
        uint64_t start=win_le32(section+12u),length=win_le32(section+8u);
        if(!length)length=win_le32(section+16u);
        if(rva>=start&&rva<start+((length+4095u)&~UINT64_C(4095))){
            const uint32_t flags=win_le32(section+36u);
            /* A writable shared section is not copied on write. */
            return (flags&0x90000000u)==0x90000000u?protection[flags>>29u]>>1u:protection[flags>>29u];
        }
    }
    return 2u;
}
static void win_memory_map_image(xxemul_windows *p,uint64_t base,uint64_t size)
{
    const uint8_t *image=win_host_bytes(p,base,size);
    win_sparse *s=win_sparse_find(p,base);
    size_t i,first,pages=(size_t)((size+4095u)/4096u);
    if(!image)return;
    if(s){
        s->initial_protect=0x80u;
        for(i=0u;i<(size_t)(s->size/4096u);++i)*win_sparse_page(s,i)=(uint16_t)(i<pages?win_image_page_protect(image,size,(uint64_t)i*4096u):0u);
        return;
    }
    if(!p->memory_pages)return;
    first=(size_t)((base-p->emulator->region_address)/4096u);
    for(i=0u;i<pages&&first+i<p->memory_page_count;++i){
        win_memory_page *m=&p->memory_pages[first+i];
        m->allocation=base;m->state=0x1000u;m->type=0x1000000u;m->initial_protect=0x80u;m->copied=0u;
        m->protect=win_image_page_protect(image,size,(uint64_t)i*4096u);
    }
}
/* A file mapped as it is, for reading. */
static void win_memory_map_file(xxemul_windows *p,uint64_t base,uint64_t size)
{
    const size_t pages=(size_t)((size+4095u)/4096u);
    if(!p->memory_pages||win_sparse_find(p,base))return;
    const size_t first=(size_t)((base-p->emulator->region_address)/4096u);
    for(size_t i=0u;i<pages&&first+i<p->memory_page_count;++i){
        win_memory_page *m=&p->memory_pages[first+i];
        m->allocation=base;m->state=0x1000u;m->type=0x40000u;m->protect=m->initial_protect=2u;m->copied=0u;
    }
}
/* What a page gets for a protection that VirtualProtect accepted. */
static uint32_t win_memory_page_protect(uint32_t type,uint32_t initial_protect,int copied,uint32_t protect)
{
    uint32_t base=protect&0xffu;
    if(type==0x20000u){
        /* The cache attribute belongs to the allocation, and a page with one loses PAGE_GUARD. */
        uint32_t cache=initial_protect&0x600u;
        return cache&&base!=1u?base|cache:protect&0x1ffu;
    }
    if(copied&&(base==8u||base==0x80u))return (protect&~0xffu)|base>>1u;
    if(!copied&&type==0x1000000u&&(base==4u||base==0x40u))return (protect&~0xffu)|base<<1u;
    return protect;
}
static void win_memory_set_dep(xxemul_windows *p,uint32_t flags)
{
    p->dep_flags=(uint8_t)(flags|0x30u);p->memory_dep=(flags&3u)==1u;
}
/* Windows applies DEP to every 64-bit program and, by default, to the 32-bit
 * ones that declare NX_COMPAT. Windows 95 and 98 do not have it. */
static void win_memory_apply_dep(xxemul_windows *p)
{
    const unsigned mode=p->emulator->windows_dep,version=p->emulator->windows_version;
    if(mode!=XXEMUL_WINDOWS_DEP_AUTO)p->memory_dep=mode==XXEMUL_WINDOWS_DEP_ON;
    else p->memory_dep=p->memory_dep_image&&version!=XXEMUL_WINDOWS_VERSION_95&&version!=XXEMUL_WINDOWS_VERSION_98;
    /* A 32-bit program without NX_COMPAT may still choose, see SetProcessDEPPolicy. */
    p->dep_flags=p->memory_dep?0x0du:mode==XXEMUL_WINDOWS_DEP_OFF?0x3au:0x32u;
}
void xxemul_windows_apply_dep(xxemul_windows *process)
{
    win_memory_apply_dep(process);
}
/* Only DEP keeps the page at address from running code. */
static int win_memory_dep_blocks(xxemul_windows *p,uint64_t address)
{
    const uint64_t offset=address-p->emulator->region_address;uint32_t protect;
    if(!p->memory_dep||!p->memory_pages)return 0;
    if(offset<p->emulator->region_size){
        const win_memory_page *m=&p->memory_pages[(size_t)(offset/4096u)];
        protect=m->state==0x1000u?m->protect:0u;
    }else{
        win_sparse *s=p->sparse_count?win_sparse_find(p,address):NULL;
        const uint16_t *page=s?win_sparse_page(s,(size_t)((address-s->base)/4096u)):NULL;
        protect=page?*page:0u;
    }
    return !(protect&0x100u)&&(protect&0xeu)!=0u;
}
/* Heap blocks are data. The emulator keeps its own code above them, from runtime_base on. */
static int win_memory_init(xxemul_windows *p,int dep)
{
    size_t i;uint64_t base=p->emulator->region_address,image_end=(p->image_size+4095u)&~UINT64_C(4095);
    p->memory_page_count=(p->emulator->region_size+4095u)/4096u;
    p->memory_pages=(win_memory_page*)calloc(p->memory_page_count,sizeof(*p->memory_pages));if(!p->memory_pages)return 0;
    p->memory_dep_image=(uint8_t)(dep!=0);win_memory_apply_dep(p);
    for(i=0;i<p->memory_page_count;i++){win_memory_page *m=&p->memory_pages[i];m->allocation=i*4096u<image_end?base:base+image_end;m->protect=m->initial_protect=i*4096u<image_end||base+i*4096u>=p->runtime_base?0x40u:4u;m->state=0x1000u;m->type=i*4096u<image_end?0x1000000u:0x20000u;}
    win_memory_map_image(p,base,p->image_size);
    for(i=0;i<p->module_count;i++){
        const win_module *m=&p->modules[i];
        if(!m->live)continue;
        win_module_mark_image(p,m);
        /* The imported DLLs were loaded before the page table existed. */
        if(m->real&&m->base!=base&&m->base-base<p->emulator->region_size)win_memory_map_image(p,m->base,m->image_size);
    }
    return 1;
}
/* Whole pages for the heaps made with HEAP_CREATE_ENABLE_EXECUTE. */
static void win_memory_heap_execute(xxemul_windows *p,uint64_t address,uint64_t size)
{
    size_t i=(size_t)((address-p->emulator->region_address)/4096u);const size_t end=i+(size_t)(size/4096u);
    if(!p->memory_pages)return;
    for(;i<end&&i<p->memory_page_count;i++)if(p->memory_pages[i].protect==4u)p->memory_pages[i].protect=p->memory_pages[i].initial_protect=0x40u;
}
/* Flat region only: for callers that then index region_data themselves. */
static int win_memory_flat_access(xxemul_windows *p,uint64_t address,uint64_t size,unsigned access,int fault)
{
    uint64_t base,span,last,first_bad=address;size_t first,end,i;
    {static int trace_mem=-1;if(trace_mem<0)trace_mem=getenv("XXEMUL_TRACE_MEM")!=NULL;
     if(trace_mem&&p&&access==0u&&p->runtime_base&&address>=p->runtime_base&&address<p->runtime_base+0x20000u)
        fprintf(stderr,"[xxemul memr] %llx+%llu ip=%llx\n",(unsigned long long)address,(unsigned long long)size,(unsigned long long)p->emulator->x86.ip);}
    if(!p||!p->memory_pages||!size)return 1;
    base=p->emulator->region_address;span=p->emulator->region_size;
    if(address<base||size>span||address-base>span-size){if(address>=base&&address-base<span)first_bad=base+span;goto denied;}
    last=address-base+size-1u;first=(size_t)((address-base)/4096u);end=(size_t)(last/4096u);
    if(first==end){
        /* The usual case: one committed page, one allowed protection bit, no guard. The loop decides the rest. */
        const win_memory_page *m=&p->memory_pages[first];const uint32_t base_prot=m->protect&0xffu;
        const uint32_t mask=access==1u?0x44u:access==8u&&p->memory_dep?0xf0u:0xfeu;
        if(m->state==0x1000u&&!(m->protect&0x100u)&&(base_prot&mask)&&!(base_prot&(base_prot-1u)))return 1;
    }
    for(i=first;i<=end;i++){
        win_memory_page *m=&p->memory_pages[i];uint32_t prot=m->protect,base_prot=prot&0xffu;int allowed;
        if(m->state==0x1000u&&(prot&0x100u)&&fault){
            int grown = access == 8u ? -1 : win_stack_guard(p, NULL, m->allocation, base + (uint64_t)i * 4096u);
            if (grown > 0) continue;
            /* PAGE_GUARD is a one-shot exception, cleared when accessed. */
            if (grown < 0) {
                m->protect=prot&~0x100u;
                p->emulator->windows_exception_code=0x80000001u;
            }
            p->emulator->fault_address=base+(uint64_t)i*4096u;
            p->emulator->fault_address_valid=1;
            p->emulator->fault_access=(uint8_t)access;
            return 0;
        }
        if(access==1u)allowed=base_prot==4u||base_prot==8u||base_prot==0x40u||base_prot==0x80u;
        else if(access==8u)allowed=base_prot==0x10u||base_prot==0x20u||base_prot==0x40u||base_prot==0x80u||
            (!p->memory_dep&&(base_prot==2u||base_prot==4u||base_prot==8u));
        else allowed=base_prot==2u||base_prot==4u||base_prot==8u||base_prot==0x10u||base_prot==0x20u||base_prot==0x40u||base_prot==0x80u;
        if(access==1u&&m->state==0x1000u&&(base_prot==8u||base_prot==0x80u)){m->protect=(prot&~0xffu)|base_prot>>1u;m->copied=1u;}
        if(m->state!=0x1000u||!allowed){first_bad=base+(uint64_t)i*4096u;if(first_bad<address)first_bad=address;goto denied;}
    }
    return 1;
 denied:
    if(fault){p->emulator->fault_address=first_bad;p->emulator->fault_address_valid=1;p->emulator->fault_access=(uint8_t)access;}
    return 0;
}
int xxemul_windows_memory_access(xxemul_windows *p,uint64_t address,uint64_t size,unsigned access,int fault)
{
    if(p&&p->sparse_count&&size&&address-p->emulator->region_address>=p->emulator->region_size&&win_sparse_find(p,address))return win_sparse_access(p,address,size,access,fault);
    return win_memory_flat_access(p,address,size,access,fault);
}
/* WriteProcessMemory on the calling process. Windows opens code pages for the
 * copy and puts their protection back. What the first page allows decides:
 * code stops with success at the first page that is not code, data with error
 * 299 at the first page that is not writable. */
static uint32_t win_memory_patch(xxemul_windows *p,uint64_t address,uint64_t source,uint64_t size,uint64_t *done)
{
    const uint64_t region=p->emulator->region_address;
    int code=0;
    *done=0u;
    while(*done<size){
        uint8_t bytes[4096];
        const uint64_t at=address+*done;
        const size_t left=(size_t)(4096u-(at&4095u)),take=size-*done<left?(size_t)(size-*done):left;
        win_sparse *s=at-region<p->emulator->region_size?NULL:win_sparse_find(p,at);
        uint16_t *sparse=s?win_sparse_page(s,(size_t)((at-s->base)/4096u)):NULL;
        win_memory_page *page=!s&&p->memory_pages&&at-region<p->emulator->region_size?&p->memory_pages[(size_t)((at-region)/4096u)]:NULL;
        const uint32_t protect=sparse?*sparse:page&&page->state==0x1000u?page->protect:0u;
        const int executable=(protect&0x1ffu)==0x10u||(protect&0x1ffu)==0x20u;
        int written;
        if(!*done)code=executable;
        if(code!=executable&&!(protect&0xccu))return code?0u:*done?299u:998u;
        if(!win_read(p,source+*done,bytes,take))return 998u;
        if(executable){if(sparse)*sparse=(uint16_t)((protect&~0xffu)|0x40u);else page->protect=0x40u;}
        written=win_write(p,at,bytes,take);
        if(executable){if(sparse)*sparse=(uint16_t)protect;else page->protect=protect;}
        if(!written)return code?0u:*done?299u:998u;
        *done+=take;
    }
    return 0u;
}
/* Protection values accepted by VirtualProtect/VirtualAlloc for a page of the
 * given MEM_* type. A base value cannot be combined with another base, and at
 * most one modifier may be present. PAGE_GUARD cannot accompany PAGE_NOACCESS.
 * PAGE_NOCACHE and PAGE_WRITECOMBINE are private-memory only, and
 * PAGE_WRITECOMBINE only accompanies PAGE_READONLY or PAGE_READWRITE.
 * Copy-on-write bases are unavailable to private memory. A mapped view accepts
 * PAGE_READWRITE only when mapped for writing and execute bases only when
 * mapped for execution. PAGE_WRITECOMBINE memory never becomes executable. */
static int win_memory_protect_valid(uint32_t protect,uint32_t type,uint32_t initial_protect)
{
    uint32_t base=protect&0xffu,extra=protect&~0xffu;
    if(base!=1u&&base!=2u&&base!=4u&&base!=8u&&base!=0x10u&&base!=0x20u&&base!=0x40u&&base!=0x80u)return 0;
    if(extra){
        if(base==1u)return 0;
        if(extra!=0x100u&&extra!=0x200u&&extra!=0x400u)return 0;
        if(extra!=0x100u&&type!=0x20000u)return 0;
        if(extra==0x400u&&base!=2u&&base!=4u)return 0;
    }
    if(type==0x20000u)return base!=8u&&base!=0x80u&&(base<0x10u||!(initial_protect&0x400u));
    if(type==0x40000u){
        uint32_t initial=initial_protect&0xffu;
        if(initial<0x20u&&base>8u)return 0;
        if((base==4u||base==0x40u)&&initial!=4u&&initial!=0x40u)return 0;
    }
    return 1;
}
/* VirtualProtect of pages in the flat region. Returns a Win32 error code. */
static uint32_t win_memory_protect(xxemul_windows *p,uint64_t address,uint64_t size,uint32_t protect,uint32_t *old)
{
    uint64_t base=p->emulator->region_address;size_t first,last,i;win_memory_page *pages=p->memory_pages;
    if(!size||!win_memory_span(p,address,size))return 487u;
    first=(size_t)((address-base)/4096u);last=(size_t)((address-base+size-1u)/4096u);
    if(!win_memory_protect_valid(protect,pages[first].type,pages[first].initial_protect))return 87u;
    for(i=first;i<=last;i++)if(pages[i].state!=0x1000u||pages[i].allocation!=pages[first].allocation)return 487u;
    if(!old){
        for(i=first;i<=last;i++)pages[i].protect=win_memory_page_protect(pages[i].type,pages[i].initial_protect,pages[i].copied,protect);
        win_stack_note_protection(p,pages[first].allocation,base+(uint64_t)(last+1u)*4096u,protect);
    }else *old=pages[first].protect;
    return 0u;
}
static int win_memory_api(xxemul_windows *p,const char *name,const uint64_t *arg,uint64_t *result,xxemul_status *status)
{
    uint64_t base=p->emulator->region_address;uint8_t width=win_word_size(p->emulator);win_sparse *sparse;*status=XXEMUL_STATUS_OK;
    if((win_equal(name,"VirtualFree")||win_equal(name,"VirtualProtect")||win_equal(name,"VirtualLock")||win_equal(name,"VirtualUnlock")||win_equal(name,"VirtualQuery"))&&(sparse=win_sparse_find(p,arg[0]))!=NULL)return win_sparse_api(p,sparse,name,arg,result,status);
    if(win_equal(name,"VirtualAlloc")){
        uint64_t address,rounded;size_t first,last,i;uint32_t protect=(uint32_t)arg[3],flags=(uint32_t)arg[2];win_allocation *entry;
        if(!win_memory_protect_valid(protect,0x20000u,protect)){p->last_error=87u;return 1;}
        flags&=~0x100000u;if(flags!=0x1000u&&flags!=0x2000u&&flags!=0x3000u){p->last_error=50u;return 1;}
        if(!arg[1]||arg[1]>UINT64_MAX-4095u){p->last_error=87u;return 1;}
        if(arg[0]){
            const win_thread_context *thread = &p->threads[p->thread_current];
            uint64_t capacity;
            if((sparse=win_sparse_find(p,arg[0]))!=NULL)return win_sparse_api(p,sparse,name,arg,result,status);
            if(flags!=0x1000u&&arg[0]-base>=p->emulator->region_size){*result=win_sparse_reserve(p,arg[0],arg[1],protect,(flags&0x1000u)!=0u);return 1;}
            if(flags!=0x1000u){p->last_error=50u;return 1;}
            if(!win_memory_span(p,arg[0],arg[1])){p->last_error=487u;return 1;}
            first=(size_t)((arg[0]-base)/4096u);last=(size_t)((arg[0]-base+arg[1]-1u)/4096u)+1u;
            address=p->memory_pages[first].allocation;entry=win_find_allocation(p,address);
            capacity = address == thread->stack_allocation ? thread->stack_base - address :
                       entry && entry->virtual_memory == 1u ? entry->capacity : 0u;
            if(arg[0]<address||arg[1]>capacity||arg[0]-address>capacity-arg[1]){p->last_error=487u;return 1;}
            for(i=first;i<last;i++)if(p->memory_pages[i].allocation!=address||(p->memory_pages[i].state!=0x1000u&&p->memory_pages[i].state!=0x2000u)){p->last_error=487u;return 1;}
            for(i=first;i<last;i++)if(p->memory_pages[i].state==0x2000u){
                memset(p->emulator->region_data+i*4096u,0,4096u);p->memory_pages[i].state=0x1000u;
                p->memory_pages[i].protect=win_memory_page_protect(0x20000u,p->memory_pages[i].initial_protect,0,protect);
            }
            *result=base+(uint64_t)first*4096u;return 1;
        }
        rounded=(arg[1]+4095u)&~UINT64_C(4095);
        address=(p->heap_cursor+65535u)&~UINT64_C(65535);
        if(address<p->heap_cursor||address>p->heap_limit||rounded>p->heap_limit-address){
            /* The bump arena is full. Reuse a released virtual region rather than
             * failing: eXPressor 1.5.e/f/g commit/free scratch blocks hundreds of
             * times and otherwise exhaust the bounded region. Keep fresh bumps
             * first so existing allocation-order policy is unchanged. */
            win_allocation *reuse=NULL;uint64_t old_capacity;size_t ri;
            for(ri=0u;ri<p->allocation_count;++ri){
                win_allocation *candidate=win_allocation_at(p,ri);
                if(candidate->live||candidate->virtual_memory!=2u||candidate->address<base||candidate->capacity<rounded)continue;
                if(candidate->address-base>p->emulator->region_size||candidate->capacity>p->emulator->region_size-(candidate->address-base))continue;
                if(reuse==NULL||candidate->capacity<reuse->capacity)reuse=candidate;
            }
            if(reuse==NULL){*result=win_sparse_reserve(p,0u,arg[1],protect,(flags&0x1000u)!=0u);return 1;}
            address=reuse->address;old_capacity=reuse->capacity;
            first=(size_t)((address-base)/4096u);last=first+(size_t)(rounded/4096u);
            if(flags&0x1000u)memset(p->emulator->region_data+(size_t)(address-base),0,(size_t)rounded);
            reuse->address=address;reuse->size=arg[1];reuse->capacity=rounded;reuse->heap_owner=UINT64_MAX;
            reuse->global_data=0u;reuse->global_handle=0u;reuse->live=1u;reuse->virtual_memory=1u;reuse->global_locks=0u;win_heap_index_drop(p);
            if(old_capacity>rounded){
                win_allocation *tail=win_allocation_append(p);
                if(tail)*tail=(win_allocation){.address=address+rounded,.capacity=old_capacity-rounded,.live=0u,.virtual_memory=2u};
            }
            for(i=first;i<last;i++){win_memory_page*m=&p->memory_pages[i];m->allocation=address;m->initial_protect=(uint16_t)protect;m->copied=0u;m->state=(flags&0x1000u)?0x1000u:0x2000u;m->protect=(flags&0x1000u)?protect:0u;m->type=0x20000u;}
            *result=address;return 1;
        }
        entry=win_allocation_append(p);if(!entry){p->last_error=8u;return 1;}
        first=(size_t)((address-base)/4096u);last=first+(size_t)(rounded/4096u);
        if(flags&0x1000u)memset(p->emulator->region_data+(size_t)(address-base),0,(size_t)rounded);
        entry->address=address;entry->size=arg[1];entry->capacity=rounded;entry->heap_owner=UINT64_MAX;entry->live=1u;entry->virtual_memory=1u;win_heap_index_note(p,p->allocation_count-1u);
        p->heap_cursor=address+rounded;
        for(i=first;i<last;i++){win_memory_page*m=&p->memory_pages[i];m->allocation=address;m->initial_protect=(uint16_t)protect;m->copied=0u;m->state=(flags&0x1000u)?0x1000u:0x2000u;m->protect=(flags&0x1000u)?protect:0u;m->type=0x20000u;}
        *result=address;return 1;
    }
    if(win_equal(name,"VirtualFree")){
        win_allocation *entry;size_t first,last,i;uint32_t flags=(uint32_t)arg[2];uint64_t address,size;
        if(flags!=0x4000u&&flags!=0x8000u){p->last_error=50u;return 1;}
        if(flags==0x8000u){
            if(arg[1]||!(entry=win_find_allocation(p,arg[0]))||entry->virtual_memory!=1u){p->last_error=87u;return 1;}
            first=(size_t)((entry->address-base)/4096u);last=first+(size_t)(entry->capacity/4096u);
            win_stack_forget(p,entry->address);
            for(i=first;i<last;i++){memset(&p->memory_pages[i],0,sizeof(p->memory_pages[i]));p->memory_pages[i].state=0x10000u;}
            /* Keep dropped virtual regions as reusable tombstones; win_heap_alloc
             * skips virtual_memory entries and VirtualAlloc reuses them. */
            entry->size=0u;entry->heap_owner=0u;entry->global_data=0u;entry->global_handle=0u;win_allocation_release(p,entry);entry->virtual_memory=2u;
            *result=1u;return 1;
        }
        if(!win_memory_span(p,arg[0],1u)){p->last_error=487u;return 1;}
        first=(size_t)((arg[0]-base)/4096u);address=p->memory_pages[first].allocation;entry=win_find_allocation(p,address);
        if(!entry||entry->virtual_memory!=1u){p->last_error=487u;return 1;}
        size=arg[1];if(!size){if(arg[0]!=address){p->last_error=87u;return 1;}size=entry->capacity;}
        if(arg[0]<address||size>entry->capacity||arg[0]-address>entry->capacity-size){p->last_error=487u;return 1;}
        last=(size_t)((arg[0]-base+size-1u)/4096u)+1u;
        for(i=first;i<last;i++)if(p->memory_pages[i].allocation!=address){p->last_error=487u;return 1;}
        for(i=first;i<last;i++){p->memory_pages[i].state=0x2000u;p->memory_pages[i].protect=0u;}
        *result=1u;return 1;
    }
    if(win_equal(name,"VirtualProtect")){
        uint32_t old=0u,error;
        /* The result may lie on a changed page, whose first write makes a copy. */
        if(arg[3])(void)xxemul_windows_memory_access(p,arg[3],4u,1u,0);
        error=win_memory_protect(p,arg[0],arg[1],(uint32_t)arg[2],&old);
        if(error){p->last_error=error;return 1;}
        if(!arg[3]||!xxemul_windows_memory_access(p,arg[3],4u,1u,0)||!win_store(p,arg[3],4u,old)){p->last_error=998u;return 1;}
        (void)win_memory_protect(p,arg[0],arg[1],(uint32_t)arg[2],NULL);
        *result=1u;return 1;
    }
    if(win_equal(name,"VirtualLock")||win_equal(name,"VirtualUnlock")){
        size_t first,last,i;uint64_t span=arg[1];
        if(!span||!win_memory_span(p,arg[0],span)){p->last_error=487u;return 1;}
        first=(size_t)((arg[0]-base)/4096u);last=(size_t)((arg[0]-base+span-1u)/4096u);
        for(i=first;i<=last;i++)if(p->memory_pages[i].state!=0x1000u){p->last_error=487u;return 1;}
        if(win_equal(name,"VirtualLock")){win_allocation *entry=win_find_allocation(p,p->memory_pages[first].allocation);if(entry)++entry->global_locks;}
        *result=1u;return 1;
    }
    if(win_equal(name,"VirtualQuery")){
        size_t index,end;uint32_t n=width==8u?48u:28u;uint8_t out[48]={0};win_memory_page *m;
        if(!win_memory_span(p,arg[0],1u)||arg[2]<n){p->last_error=87u;return 1;}
        if(!xxemul_windows_memory_access(p,arg[1],n,1u,0)){p->last_error=998u;return 1;}
        index=(size_t)((arg[0]-base)/4096u);m=&p->memory_pages[index];end=index+1u;
        while(end<p->memory_page_count&&m->allocation==p->memory_pages[end].allocation&&m->protect==p->memory_pages[end].protect&&
              m->initial_protect==p->memory_pages[end].initial_protect&&m->state==p->memory_pages[end].state&&m->type==p->memory_pages[end].type)++end;
        if(width==8u){win_put64(out,base+(uint64_t)index*4096u);win_put64(out+8,m->allocation);win_put32(out+16,m->initial_protect);win_put64(out+24,(uint64_t)(end-index)*4096u);win_put32(out+32,m->state);win_put32(out+36,m->protect);win_put32(out+40,m->type);}
        else{win_put32(out,(uint32_t)(base+(uint64_t)index*4096u));win_put32(out+4,(uint32_t)m->allocation);win_put32(out+8,m->initial_protect);win_put32(out+12,(uint32_t)((end-index)*4096u));win_put32(out+16,m->state);win_put32(out+20,m->protect);win_put32(out+24,m->type);}
        if(!win_write(p,arg[1],out,n)){*status=XXEMUL_STATUS_ADDRESS_FAULT;return 1;}*result=n;return 1;
    }
    if(win_equal(name,"IsBadReadPtr")||win_equal(name,"IsBadWritePtr")){
        uint64_t max=width==8u?UINT64_MAX:UINT32_MAX;unsigned access=win_equal(name,"IsBadWritePtr")?1u:0u;
        *result=arg[1]&&(arg[0]>max||arg[1]-1u>max-arg[0]||!xxemul_windows_memory_access(p,arg[0],arg[1],access,0));return 1;
    }
    return 0;
}
