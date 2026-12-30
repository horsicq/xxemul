/* Explicit current-backed Windows page profile, independent of host permissions. */
#define WIN_MEMORY_PAGE_SIZE UINT64_C(4096)
static int win_memory_init(xxemul_windows *p,int dep)
{
    size_t i;uint64_t base=p->emulator->region_address,image_end=(p->image_size+4095u)&~UINT64_C(4095);
    p->memory_page_count=(p->emulator->region_size+4095u)/4096u;
    p->memory_pages=(win_memory_page*)calloc(p->memory_page_count,sizeof(*p->memory_pages));if(!p->memory_pages)return 0;
    p->memory_dep=(uint8_t)dep;
    for(i=0;i<p->memory_page_count;i++){win_memory_page *m=&p->memory_pages[i];m->allocation=i*4096u<image_end?base:base+image_end;m->protect=m->initial_protect=0x40u;m->state=0x1000u;m->type=i*4096u<image_end?0x1000000u:0x20000u;}
    for(i=0;i<p->module_count;i++)if(p->modules[i].live)win_module_mark_image(p,&p->modules[i]);
    return 1;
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
        const uint32_t mask=access==1u?0xccu:access==8u&&p->memory_dep?0xe0u:0xeeu;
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
        else if(access==8u)allowed=base_prot==0x20u||base_prot==0x40u||base_prot==0x80u||(!p->memory_dep&&(base_prot==2u||base_prot==4u||base_prot==8u));
        else allowed=base_prot==2u||base_prot==4u||base_prot==8u||base_prot==0x20u||base_prot==0x40u||base_prot==0x80u;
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
/* Protection values accepted by VirtualProtect/VirtualAlloc for a page of the
 * given MEM_* type. A base value cannot be combined with another base, and at
 * most one modifier may be present. PAGE_GUARD cannot accompany PAGE_NOACCESS.
 * PAGE_NOCACHE and PAGE_WRITECOMBINE are private-memory only, and
 * PAGE_WRITECOMBINE only accompanies PAGE_READONLY or PAGE_READWRITE.
 * Copy-on-write bases are unavailable to private memory; a mapped view also
 * accepts execute bases only when its section is execution-capable. */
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
    if(type==0x20000u)return base!=8u&&base!=0x80u;
    if(type==0x40000u&&(initial_protect&0xffu)<0x20u)return base<=8u;
    return 1;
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
                memset(p->emulator->region_data+i*4096u,0,4096u);p->memory_pages[i].state=0x1000u;p->memory_pages[i].protect=protect;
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
            for(i=first;i<last;i++){win_memory_page*m=&p->memory_pages[i];m->allocation=address;m->initial_protect=protect;m->state=(flags&0x1000u)?0x1000u:0x2000u;m->protect=(flags&0x1000u)?protect:0u;m->type=0x20000u;}
            *result=address;return 1;
        }
        entry=win_allocation_append(p);if(!entry){p->last_error=8u;return 1;}
        first=(size_t)((address-base)/4096u);last=first+(size_t)(rounded/4096u);
        if(flags&0x1000u)memset(p->emulator->region_data+(size_t)(address-base),0,(size_t)rounded);
        entry->address=address;entry->size=arg[1];entry->capacity=rounded;entry->heap_owner=UINT64_MAX;entry->live=1u;entry->virtual_memory=1u;win_heap_index_note(p,p->allocation_count-1u);
        p->heap_cursor=address+rounded;
        for(i=first;i<last;i++){win_memory_page*m=&p->memory_pages[i];m->allocation=address;m->initial_protect=protect;m->state=(flags&0x1000u)?0x1000u:0x2000u;m->protect=(flags&0x1000u)?protect:0u;m->type=0x20000u;}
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
        size_t first,last,i;uint32_t protect=(uint32_t)arg[2],old;
        if(!arg[1]||!win_memory_span(p,arg[0],arg[1])){p->last_error=487u;return 1;}
        first=(size_t)((arg[0]-base)/4096u);last=(size_t)((arg[0]-base+arg[1]-1u)/4096u);
        if(!win_memory_protect_valid(protect,p->memory_pages[first].type,p->memory_pages[first].initial_protect)){p->last_error=87u;return 1;}
        for(i=first;i<=last;i++)if(p->memory_pages[i].state!=0x1000u||p->memory_pages[i].allocation!=p->memory_pages[first].allocation){p->last_error=487u;return 1;}
        if(!arg[3]||!xxemul_windows_memory_access(p,arg[3],4u,1u,0)){p->last_error=998u;return 1;}
        old=p->memory_pages[first].protect;
        if(!win_store(p,arg[3],4u,old)){p->last_error=998u;return 1;}
        for(i=first;i<=last;i++)p->memory_pages[i].protect=protect;
        win_stack_note_protection(p, p->memory_pages[first].allocation, base + (uint64_t)(last + 1u) * 4096u, protect);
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
        while(end<p->memory_page_count&&!memcmp(m,&p->memory_pages[end],sizeof(*m)))++end;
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
