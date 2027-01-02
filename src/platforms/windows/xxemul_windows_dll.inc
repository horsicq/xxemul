/* Bounded guest PE DLL loader. All entry points execute as guest instructions. */
static win_module *win_dll_at(xxemul_windows *process, uint64_t handle)
{
    size_t i;
    for (i=0u;i<process->module_count;++i)
        if (process->modules[i].live && (process->modules[i].base==handle || process->modules[i].base+process->modules[i].data_file==handle)) return &process->modules[i];
    return NULL;
}
static int win_guest_module_span(xxemul_windows *process,uint64_t handle,uint64_t *base,uint64_t *size,uint32_t *generation)
{
    win_module *module;
    if (!handle || handle==process->image_base) {
        *base=process->image_base;*size=process->image_size;*generation=1u;return 1;
    }
    module=win_dll_at(process,handle);
    if (!module || !module->real) return 0;
    *base=module->base;*size=module->image_size;*generation=module->generation;return 1;
}
static int win_dll_rva(xxemul_windows *process,const win_module *module,uint64_t rva,uint64_t count,const uint8_t **bytes)
{
    if (!module->live || rva>module->image_size || count>module->image_size-rva) return 0;
    if (bytes && !(*bytes=win_host_bytes(process,module->base+rva,count)))return 0;
    return 1;
}
static int win_dll_string(xxemul_windows *process,const win_module *module,uint32_t rva,char *text,size_t capacity)
{
    const uint8_t *bytes;size_t i;
    if (!win_dll_rva(process,module,rva,1u,&bytes)) return 0;
    for(i=0u;i<capacity && i<module->image_size-rva;++i){text[i]=(char)bytes[i];if(!bytes[i])return 1;}
    return 0;
}
static int win_dll_host_path(xxemul_windows *process,const char *name,char *host,size_t capacity)
{
    char guest[2048];size_t length;
#if !defined(_WIN32)
    struct stat info;
#endif
    if (!win_copy(guest,sizeof(guest),name)) return 0;
    length=strlen(guest);
    {const char *base=guest,*p;for(p=guest;*p;++p)if(*p=='/'||*p=='\\')base=p+1;
     if (!strchr(base,'.')) {if(length+5u>sizeof(guest))return 0;memcpy(guest+length,".dll",5u);}}
    if (process->dll_directory && !strpbrk(guest,"/\\:")) {
        win_host_stat_info found;
        if (snprintf(host,capacity,"%s/%s",process->dll_directory,guest)<(int)capacity && win_host_stat(host,&found)==0) return 1;
    }
    /* Windows searches the application directory before anything else for
     * dependent-DLL names. Bare names must also resolve beside the image. */
    {int bare=1;const char *bp;
     for(bp=guest;*bp;++bp)if(*bp=='/'||*bp=='\\'||*bp==':'){bare=0;break;}
     if(bare&&process->program_path[0]){
         char directory[2048],candidate[2048];char *slash;size_t di;
         if(win_copy(directory,sizeof(directory),process->program_path)){
             for(di=0;directory[di];++di)if(directory[di]=='\\')directory[di]='/';
             slash=strrchr(directory,'/');
             if(slash){
                 *slash=0;
#if defined(_WIN32)
                 if(snprintf(candidate,sizeof(candidate),"%s/%s",directory,guest)<(int)sizeof(candidate)){
                     DWORD attributes=win_host_get_attributes(candidate);
                     if(attributes!=INVALID_FILE_ATTRIBUTES&&!(attributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)))
                         return win_copy(host,capacity,candidate);}
#else
                 {struct stat probe;
                  if(snprintf(candidate,sizeof(candidate),"%s/%s",directory,guest)<(int)sizeof(candidate)&&
                     stat(candidate,&probe)==0&&S_ISREG(probe.st_mode))
                      return win_copy(host,capacity,candidate);}
                 {DIR *dir;struct dirent *item;struct stat info;
                  dir=opendir(directory);
                  if(dir){
                      while((item=readdir(dir))!=NULL){
                          if(!win_equal(item->d_name,guest))continue;
                          if(snprintf(candidate,sizeof(candidate),"%s/%s",directory,item->d_name)>=(int)sizeof(candidate))break;
                          if(lstat(candidate,&info)==0&&S_ISREG(info.st_mode)){closedir(dir);return win_copy(host,capacity,candidate);}
                          break;}
                      closedir(dir);}}
#endif
             }}}
    }
#if defined(_WIN32)
    if (win_guest_path(process,guest,host,capacity)) {
        DWORD attributes=win_host_get_attributes(host);
        if (attributes!=INVALID_FILE_ATTRIBUTES && !(attributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))) return 1;
    }
    /* Real system components live under the host Windows directory. A guest
     * path such as C:\Windows\WinSxS\Manifests\x.manifest has no shadow in
     * the working root; fall back to the host tree (the DLL policy already
     * reads system images from there). */
    {const char *rest=NULL;
     if(!_strnicmp(guest,"C:\\Windows\\",11u))rest=guest+11;
     else if(!_strnicmp(guest,"C:/Windows/",11u))rest=guest+11;
     if(rest&&*rest){
         char windir[1024],candidate[2048],absolute[2048];
         if(win_host_windows_directory(windir,sizeof(windir))){
             size_t k;for(k=0u;windir[k];++k)if(windir[k]=='\\')windir[k]='/';
             if(snprintf(candidate,sizeof(candidate),"%s/%s",windir,rest)<(int)sizeof(candidate) &&
                win_host_full_path(candidate,absolute,sizeof(absolute)) && xxemul_host_path_relative(windir,absolute)){
                 DWORD attributes=win_host_get_attributes(absolute);
                 if(attributes!=INVALID_FILE_ATTRIBUTES&&!(attributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)))
                     return win_copy(host,capacity,absolute);
             }
         }
     }}
    return 0;
#else
    if (!win_guest_path(process,guest,host,capacity)) return 0;
    if (stat(host,&info)==0) return S_ISREG(info.st_mode)!=0;
    /* Case-insensitive final-component lookup, confined by win_guest_path. */
    {char directory[2048],actual[2048],*slash;DIR *dir;struct dirent *item;int found=0;
     if (!win_copy(directory,sizeof(directory),host)) return 0;
     slash=strrchr(directory,'/');if(!slash)return 0;*slash=0;
     dir=opendir(directory);if(!dir)return 0;
     while((item=readdir(dir))!=NULL){
         if(!win_equal(item->d_name,slash+1))continue;
         if(snprintf(actual,sizeof(actual),"%s/%s",directory,item->d_name)>=(int)sizeof(actual))break;
         if(!win_guest_path(process,actual,host,capacity))break;
         if(lstat(host,&info)==0 && S_ISREG(info.st_mode))found=1;
         break;
     }
     closedir(dir);return found;}
#endif
}
static uint64_t win_dll_dependencies_release(xxemul_windows *process,size_t slot)
{
    win_module *module=&process->modules[slot];uint64_t mask=0u;size_t i;
    if(!module->live || !module->real || !module->references || module->references==UINT32_MAX)return 0u;
    if(--module->references)return 0u;
    mask=UINT64_C(1)<<slot;
    for(i=0u;i<process->module_count;++i)
        if(module->dependencies&(UINT64_C(1)<<i))mask|=win_dll_dependencies_release(process,i);
    return mask;
}
static void win_dll_discard(xxemul_windows *process,size_t slot)
{
    win_module *module=&process->modules[slot];win_allocation *allocation;
    if(!module->real || !module->live)return;
    win_tls_release_image(process,&module->tls);
    if(!module->primary){
        win_sparse *mapping=win_sparse_find(process,module->base);
        if(mapping)win_sparse_release(process,mapping);
        else{
            memset(process->emulator->region_data+(size_t)(module->base-process->image_base),0,(size_t)module->image_size);
            if(process->memory_pages && module->base>=process->emulator->region_address){
                size_t first=(size_t)((module->base-process->emulator->region_address)/4096u);
                size_t pages=((size_t)module->image_size+4095u)/4096u;
                for(size_t i=0u;i<pages && first+i<process->memory_page_count;++i){
                    win_memory_page *m=&process->memory_pages[first+i];
                    m->allocation=process->emulator->region_address+((process->image_size+4095u)&~UINT64_C(4095));
                    m->protect=m->initial_protect=4u;
                    m->copied=0u;
                    m->state=0x1000u;
                    m->type=0x20000u;
                }
            }
        }
    }
    allocation=win_find_allocation(process,module->allocation);
    if(allocation)win_allocation_release(process,allocation);
    allocation=win_find_allocation(process,module->ldr_name);
    if(allocation)win_allocation_release(process,allocation);
    module->ldr_name=0u;module->ldr_name_capacity=0u;
    module->live=0u;module->initialized=0u;module->initializing=0u;module->references=0u;
    ++process->module_lifecycle_generation;
    (void)win_loader_lists(process);
}
static void win_dll_rollback(xxemul_windows *process,size_t slot)
{
    uint64_t mask=win_dll_dependencies_release(process,slot);size_t i;
    for(i=0u;i<process->module_count;++i)if(mask&(UINT64_C(1)<<i))win_dll_discard(process,i);
}
static uint64_t win_dll_export(xxemul_windows *process,win_module *module,const char *name,unsigned depth,int by_ordinal);
/* Delay-load imports belong to the guest linker helper, not the OS import
 * binder. Validate the bounded native RVA form without resolving, loading or
 * rewriting it. A module-handle cell may legitimately live in zero-filled data. */
static int win_dll_delay_span(const uint8_t *raw,size_t length,uint32_t optional,uint16_t optional_size,
                              uint32_t image_size,uint32_t rva,uint64_t count,int file_backed,const uint8_t **out)
{
    uint32_t nt=win_le32(raw+0x3cu),sections=win_le16(raw+nt+6u),headers=win_le32(raw+optional+60u);
    const uint8_t *result=NULL;unsigned owners=0u;size_t i;
    if(!count || rva>image_size || count>(uint64_t)image_size-rva)return 0;
    if(rva<headers && count<=(uint64_t)headers-rva){
        if((uint64_t)rva+count>length)return 0;
        ++owners;result=raw+rva;
    }
    for(i=0u;i<sections;++i){
        const uint8_t *section=raw+optional+optional_size+i*40u;
        uint32_t va=win_le32(section+12u),virtual_size=win_le32(section+8u),raw_size=win_le32(section+16u),offset=win_le32(section+20u);
        uint64_t extent=virtual_size>raw_size?virtual_size:raw_size,delta;
        if(rva<va || (delta=(uint64_t)rva-va)>extent || count>extent-delta)continue;
        ++owners;
        if(delta<=raw_size && count<=(uint64_t)raw_size-delta &&
           (uint64_t)offset+delta<=length && count<=(uint64_t)length-offset-delta)
            result=raw+(size_t)((uint64_t)offset+delta);
        else if(file_backed)return 0;
    }
    if(owners!=1u || (file_backed&&!result))return 0;
    if(out)*out=result;
    return 1;
}
static int win_dll_delay_string(const uint8_t *raw,size_t length,uint32_t optional,uint16_t optional_size,
                                uint32_t image_size,uint32_t rva)
{
    unsigned n;
    for(n=0u;n<4096u;++n){const uint8_t *at;
        if(rva>UINT32_MAX-n || !win_dll_delay_span(raw,length,optional,optional_size,image_size,rva+n,1u,1,&at))return 0;
        if(!*at)return n!=0u;
    }
    return 0;
}
static uint32_t win_dll_delay_validate(const uint8_t *raw,size_t length,uint32_t optional,uint16_t optional_size,
                                       uint32_t image_size,uint32_t dir_offset,uint8_t width)
{
    uint32_t rva=win_le32(raw+optional+dir_offset+13u*8u),size=win_le32(raw+optional+dir_offset+13u*8u+4u);
    const uint8_t *directory;uint32_t offset,total=0u;
    if(!rva&&!size)return 0u;
    if(!rva||size<32u||(size%32u)||!win_dll_delay_span(raw,length,optional,optional_size,image_size,rva,size,1,&directory))return 193u;
    if(size>96u*32u)return 8u;
    for(offset=0u;offset+32u<=size;offset+=32u){
        const uint8_t *entry=directory+offset;uint32_t fields[8],i,count;uint64_t mask=width==8u?UINT64_C(0x8000000000000000):UINT64_C(0x80000000);
        for(i=0u;i<8u;++i)fields[i]=win_le32(entry+i*4u);
        for(i=0u;i<8u&&!fields[i];++i){}
        if(i==8u)return 0u;
        if(fields[0]&~1u)return 193u;
        if(!fields[0])return 120u; /* Earlier VA-based descriptors are outside this bounded profile. */
        if(!fields[1]||!fields[2]||!fields[3]||!fields[4]||
           !win_dll_delay_string(raw,length,optional,optional_size,image_size,fields[1])||
           !win_dll_delay_span(raw,length,optional,optional_size,image_size,fields[2],width,0,NULL))return 193u;
        for(count=0u;count<4096u;++count){const uint8_t *value;uint64_t selector,at=(uint64_t)fields[4]+(uint64_t)count*width;
            if(at>UINT32_MAX||!win_dll_delay_span(raw,length,optional,optional_size,image_size,(uint32_t)at,width,1,&value))return 193u;
            selector=width==8u?win_le64(value):win_le32(value);
            if(!selector)break;
            if(++total>4096u)return 8u;
            if(selector&mask){if(selector&~(mask|UINT64_C(0xffff)))return 193u;}
            else if(selector>UINT32_MAX-2u||!win_dll_delay_span(raw,length,optional,optional_size,image_size,(uint32_t)selector,2u,1,NULL)||
                    !win_dll_delay_string(raw,length,optional,optional_size,image_size,(uint32_t)selector+2u))return 193u;
        }
        if(count==4096u)return 8u;
        for(i=3u;i<=6u;++i){
            if(i==4u||!fields[i])continue;
            if(!win_dll_delay_span(raw,length,optional,optional_size,image_size,fields[i],((uint64_t)count+1u)*width,1,NULL))return 193u;
        }
    }
    return 193u; /* Descriptor array must terminate inside its declared directory. */
}
static int win_dll_machine_matches(xxemul_windows *process, uint16_t machine)
{
    int wide = win_word_size(process->emulator) == 8u;
    if (process->emulator->arch == XXEMUL_ARCH_ARM)
        return wide ? machine == 0xaa64u : (machine == 0x1c0u || machine == 0x1c2u || machine == 0x1c4u);
    return process->emulator->arch == XXEMUL_ARCH_X86 && machine == (wide ? 0x8664u : 0x14cu);
}

/* No code: Windows loads such a DLL into a process of any machine. */
static int win_dll_without_code(const uint8_t *raw,uint32_t optional,uint32_t optional_size,uint32_t count)
{
    if(win_le32(raw+optional+16u)||win_le32(raw+optional+4u))return 0;
    for(uint32_t i=0u;i<count;++i)if(win_le32(raw+optional+optional_size+40u*i+36u)&0x20000020u)return 0;
    return 1;
}
static uint64_t win_dll_load_file(xxemul_windows *process,const char *name,uint32_t flags);
static void win_memory_map_file(xxemul_windows *p,uint64_t base,uint64_t size);
static int win_dll_leaf(win_module *module,const char *host)
{
    const char *leaf=host,*p;
    for(p=host;*p;++p)if(*p=='/'||*p=='\\')leaf=p+1;
    if(!win_copy(module->name,sizeof(module->name),leaf))return 0;
    for(size_t i=0u;module->name[i];++i)module->name[i]=(char)tolower((unsigned char)module->name[i]);
    return 1;
}
#define WIN_DLL_HOST_PATH UINT32_C(0x80000000) /* the name is a host path: a language file */
static uint64_t win_dll_load(xxemul_windows *process,const char *name,uint32_t flags)
{
    const char *const before=process->dll_directory;
    char directory[2048];
    if(flags&~(WIN_DLL_HOST_PATH|0xfffbu)){process->last_error=87u;return 0u;}
    if(!(flags&WIN_DLL_HOST_PATH)&&!(flags&0x62u)&&strpbrk(name,"/\\:")&&flags&0x108u&&win_dll_host_path(process,name,directory,sizeof(directory))){
        char *leaf=strrchr(directory,'/'),*other=strrchr(directory,'\\');
        if(!leaf||(other&&other>leaf))leaf=other;
        if(leaf){*leaf=0;process->dll_directory=directory;}
    }
    /* LOAD_LIBRARY_SEARCH_SYSTEM32 and the added folders, without the folder of the program. */
    if(!strpbrk(name,"/\\:")&&flags&0xd00u&&!(flags&0x1200u)){process->last_error=126u;return 0u;}
    const uint64_t base=win_dll_load_file(process,name,flags);
    process->dll_directory=before;
    if(!base)return 0u;
    for(size_t i=0u;i<process->module_count;++i)
        if(process->modules[i].live&&process->modules[i].base==base)return base+process->modules[i].data_file;
    return base;
}
static uint64_t win_dll_load_file(xxemul_windows *process,const char *name,uint32_t flags)
{
    char host[2048];FILE *file;const uint8_t data_file=(uint8_t)(flags&(WIN_DLL_HOST_PATH|0x20u)?2u:flags&0x42u?1u:0u);const int resources=data_file||(flags&1u)!=0u;int pe64=win_word_size(process->emulator)==8u;long length;uint8_t *raw=NULL;xxemul *mapped=NULL;
    uint32_t nt,optional,image_size,entry,dir_offset,headers,section_count;uint16_t optional_size;
    uint64_t allocation=0u,mapping=0u,base;size_t i,slot;win_module *module;xxemul_status status;uint32_t generation;
    process->last_error=0u;
    if(process->emulator->arch!=XXEMUL_ARCH_X86 && process->emulator->arch!=XXEMUL_ARCH_ARM){process->last_error=120u;return 0u;}
    if(process->dll_exiting){process->last_error=1115u;return 0u;}
    if(flags&WIN_DLL_HOST_PATH){if(!win_copy(host,sizeof(host),name)){process->last_error=206u;return 0u;}}
    else{
        int redirected=win_actctx_host_path(process,name,host,sizeof(host));
        if(redirected<0)return 0u;
        if(!redirected&&!win_dll_host_path(process,name,host,sizeof(host))){process->last_error=data_file?2u:126u;return 0u;}
    {char full[2048];if(win_host_full_path(host,full,sizeof(full)))(void)win_copy(host,sizeof(host),full);}
    }
    if(win_trace_enabled())fprintf(stderr,"[xxemul native] load %s host=%s\n",name,host);
    for(i=0u;i<process->module_count;++i){module=&process->modules[i];
        if(module->real&&module->live&&(!module->data_file||flags&WIN_DLL_HOST_PATH)&&win_equal(module->file_path,host)){
            if(module->references!=UINT32_MAX){if(module->references==UINT32_MAX-1u){process->last_error=8u;return 0u;}++module->references;}
            return module->base;}}
    slot=process->module_count;
    for(i=0u;i<process->module_count;++i)if(process->modules[i].real&&!process->modules[i].live){slot=i;break;}
    if(slot==WIN_MAX_MODULES){process->last_error=8u;return 0u;}
    file=xxemul_fopen_utf8(host,"rb");if(!file){process->last_error=5u;return 0u;}
    if(fseek(file,0,SEEK_END)!=0||(length=ftell(file))<0 || length>WIN_MAX_IO || fseek(file,0,SEEK_SET)!=0){fclose(file);process->last_error=193u;return 0u;}
    if(length<64 || !(raw=(uint8_t*)malloc((size_t)length))){fclose(file);process->last_error=length<64?193u:8u;return 0u;}
    if(fread(raw,1,(size_t)length,file)!=(size_t)length){fclose(file);free(raw);process->last_error=193u;return 0u;}fclose(file);
    nt=win_le32(raw+0x3c);optional=nt+24u;
    /* The resources of a data file are read whatever its machine is. */
    if(nt<=(uint32_t)length-26u)pe64=win_le16(raw+optional)==0x20bu;
    dir_offset=pe64?112u:96u;
    if(raw[0]!='M'||raw[1]!='Z'||nt>(uint32_t)length-24u||memcmp(raw+nt,"PE\0\0",4u) ||
       (!resources&&!(win_le16(raw+nt+22u)&0x2000u)))goto invalid;
    optional_size=win_le16(raw+nt+20u);
    if(optional_size<dir_offset+16u*8u || optional_size>(uint32_t)length || optional>(uint32_t)length-optional_size ||
       win_le16(raw+optional)!=(pe64?0x20bu:0x10bu))goto invalid;
    if(win_trace_enabled())fprintf(stderr,"[xxemul native] header machine=%x optsz=%u magic=%x\n",(unsigned)win_le16(raw+nt+4u),(unsigned)optional_size,(unsigned)win_le16(raw+optional));
    image_size=win_le32(raw+optional+56u);entry=win_le32(raw+optional+16u);headers=win_le32(raw+optional+60u);section_count=win_le16(raw+nt+6u);
    if(!image_size || image_size>WIN_MAX_IO || entry>=image_size || headers>image_size || headers>(uint32_t)length ||
       !section_count || section_count>96u || section_count*40u>(uint32_t)length || optional+optional_size>(uint32_t)length-section_count*40u)goto invalid;
    if(!data_file&&!win_dll_machine_matches(process,win_le16(raw+nt+4u))&&!win_dll_without_code(raw,optional,optional_size,section_count))goto invalid;
    if(flags&0x80u&&!data_file){process->last_error=577u;goto failed;} /* TRUST_E_NOSIGNATURE: signatures are not read */
    if(data_file==1u){
        if(process->dll_generation==UINT32_MAX||!(allocation=win_heap_alloc(process,(((uint64_t)length+4095u)&~UINT64_C(4095))+0xffffu))){process->last_error=8u;goto failed;}
        base=(allocation+0xffffu)&~UINT64_C(0xffff);
        module=&process->modules[slot];memset(module,0,sizeof(*module));
        module->generation=++process->dll_generation;module->base=base;module->allocation=allocation;module->image_size=(uint64_t)length;
        module->references=1u;module->real=module->live=module->initialized=module->data_only=module->data_file=1u;
        if(slot==process->module_count)++process->module_count;
        ++process->module_lifecycle_generation;
        if(!win_copy(module->file_path,sizeof(module->file_path),host)||!win_dll_leaf(module,host)||!win_write(process,base,raw,(size_t)length))goto module_failed;
        win_memory_map_file(process,base,(uint64_t)length);
        free(raw);process->last_error=0u;return base;
    }
    /* Native delay imports remain owned by the guest's linker helper. CLR
     * initialization still requires a separate managed-runtime contract. */
    if(!resources&&(win_le32(raw+optional+dir_offset+14u*8u)||win_le32(raw+optional+dir_offset+14u*8u+4u))){
        process->last_error=120u;goto failed;}
    {uint32_t delay_error=resources?0u:win_dll_delay_validate(raw,(size_t)length,optional,optional_size,image_size,dir_offset,win_word_size(process->emulator));
     /* Delay-load imports stay with the guest linker helper; a real vendor DLL
      * (MFC80) may carry a descriptor form this bounded validator does not
      * recognise. Loading it with delay imports ignored is safer than
      * rejecting a genuine system DLL. */
     if(delay_error){if(win_trace_enabled())fprintf(stderr,"[xxemul native] delay imports ignored (%u)\n",(unsigned)delay_error);process->last_error=0u;}}
    if(process->dll_generation==UINT32_MAX){process->last_error=8u;goto failed;}
    /* Without relocations the code only works at the address it was linked for. */
    base=0u;
    if(!resources&&((win_le16(raw+nt+22u)&1u)||!win_le32(raw+optional+dir_offset+5u*8u)))
        base=win_sparse_map_image(process,win_word_size(process->emulator)==8u?win_le64(raw+optional+24u):win_le32(raw+optional+28u),image_size);
    if(base)mapping=base;
    else{
        allocation=win_heap_alloc(process,(((uint64_t)image_size+4095u)&~UINT64_C(4095))+0xffffu);if(!allocation){process->last_error=8u;goto failed;}
        base=(allocation+0xffffu)&~UINT64_C(0xffff);
    }
    mapped=xxemul_create_image_at(pe64?XXEMUL_IMAGE_PE64:XXEMUL_IMAGE_PE32,raw,(size_t)length,
                                  pe64||win_word_size(process->emulator)==4u?base:0u,&status);
    if(!mapped){process->last_error=status==XXEMUL_STATUS_OUT_OF_MEMORY?8u:193u;goto failed;}
    mapping=0u; /* Owned by the module from here on. */
    module=&process->modules[slot];generation=++process->dll_generation;
    memset(module,0,sizeof(*module));module->generation=generation;module->base=base;module->allocation=allocation;
    module->image_size=image_size;module->entry_rva=entry;module->references=1u;module->real=1u;module->live=1u;
    /* Preserve the DLL's own instruction set, independently of its caller. */
    if(entry && mapped->arch==XXEMUL_ARCH_ARM && mapped->mode==XXEMUL_MODE_ARM_T32)module->entry_rva|=1u;
    module->data_file=data_file;module->data_only=(uint8_t)resources;module->initialized=module->data_only;
    ++process->module_lifecycle_generation;
    /* A DLL built without DllMain can still export executable code. */
    if (!module->data_only) {
        for (i=0; i<section_count; ++i) {
            const uint8_t *section=raw+optional+optional_size+40u*i;
            uint32_t rva=win_le32(section+12u);
            if ((win_le32(section+36u)&0x20000000u) && win_le32(section+16u) && rva && rva<image_size &&
                (!module->code_rva || rva<module->code_rva)) module->code_rva=rva;
        }
    }
    if(slot==process->module_count)++process->module_count;
    module->export_rva=win_le32(raw+optional+dir_offset);module->export_size=win_le32(raw+optional+dir_offset+4u);
    module->resource_rva=win_le32(raw+optional+dir_offset+16u);module->resource_size=win_le32(raw+optional+dir_offset+20u);
    if(!win_copy(module->file_path,sizeof(module->file_path),host))goto module_failed;
    if(!win_dll_leaf(module,host))goto module_failed;
    if(!win_write(process,base,mapped->region_data,image_size))goto module_failed;
    xxemul_destroy(mapped);mapped=NULL;
    if(!module->data_only){
        if(!win_tls_bind_image(process,&module->tls,base,image_size,
             win_le32(raw+optional+dir_offset+9u*8u),win_le32(raw+optional+dir_offset+9u*8u+4u),(uint32_t)slot+1u,0)){
            if(win_trace_enabled())fprintf(stderr,"[xxemul native] %s tls bind failed\n",module->name);
            if(!process->last_error)process->last_error=193u;
            goto module_failed;
        }
        uint32_t imports=win_le32(raw+optional+dir_offset+8u),size=win_le32(raw+optional+dir_offset+12u);const uint8_t *descriptor;
        if(imports){uint64_t cursor=0u;int terminated=0;
            if(size<20u || !win_dll_rva(process,module,imports,size,&descriptor))goto module_failed;
            while(cursor+20u<=size){uint32_t lookup=win_le32(descriptor+cursor),dll=win_le32(descriptor+cursor+12u),iat=win_le32(descriptor+cursor+16u);char dependency[48];size_t symbol;win_module *dep;
                if(!lookup&&!dll&&!iat){terminated=1;break;}
                if(!dll||!iat||!win_dll_string(process,module,dll,dependency,sizeof(dependency)))goto module_failed;
                dep=win_find_module(process,dependency,0);
                /* The classifier excludes explicitly native-required names;
                 * those retain this normal real-DLL ownership/rollback path. */
                if(!dep){
                    /* An admitted API set remains a contract-owned synthetic
                     * module even for a native DLL dependency. This preserves
                     * the contract!export identity in its reconstructed IAT. */
                    if(win_loadable_module(process,dependency))dep=win_find_module(process,dependency,1);
                    else{uint64_t handle=win_dll_load(process,dependency,0u);dep=win_dll_at(process,handle);}}
                else if(dep->real && !dep->init_order && !dep->data_only){process->last_error=120u;goto module_failed;}
                else if(dep->real && !(module->dependencies&(UINT64_C(1)<<(size_t)(dep-process->modules)))){
                    if(dep->references==UINT32_MAX-1u)goto module_failed;
                    if(dep->references!=UINT32_MAX)++dep->references;}
                if(!dep){if(win_trace_enabled())fprintf(stderr,"[xxemul native] %s dependency %s failed (loadable=%d native=%d modules=%u apis=%u)\n",module->name,dependency,win_loadable_module(process,dependency),win_native_required(process,dependency),(unsigned)process->module_count,(unsigned)process->api_count);goto module_failed;}
                if(dep->real){size_t dependency_slot=(size_t)(dep-process->modules);if(dep==module)goto module_failed;module->dependencies|=UINT64_C(1)<<dependency_slot;}
                if(!lookup)lookup=iat;
                for(symbol=0u;symbol<4096u;++symbol){const uint8_t *value;uint64_t raw_symbol,address;char function[4096];
                    uint8_t width=win_word_size(process->emulator);uint64_t source=(uint64_t)lookup+symbol*width,destination=(uint64_t)iat+symbol*width;
                    if(!win_dll_rva(process,module,source,width,&value)||!win_dll_rva(process,module,destination,width,NULL))goto module_failed;
                    raw_symbol=width==8u?win_le64(value):win_le32(value);if(!raw_symbol)break;
                    if(raw_symbol&(width==8u?UINT64_C(0x8000000000000000):UINT64_C(0x80000000)))snprintf(function,sizeof(function),"#%u",(unsigned)(raw_symbol&0xffffu));
                    else if(raw_symbol>UINT32_MAX-2u || !win_dll_string(process,module,(uint32_t)raw_symbol+2u,function,sizeof(function)))goto module_failed;
                    if (!dep->real && win_explicit_module(dep->name) &&
                        (raw_symbol & (width == 8u ? UINT64_C(0x8000000000000000) : UINT64_C(0x80000000))))
                        address = win_resolve_ordinal(process, dep->name, (uint16_t)(raw_symbol & 0xffffu));
                    else address=dep->real?win_dll_export(process,dep,function,0u,(raw_symbol&(width==8u?UINT64_C(0x8000000000000000):UINT64_C(0x80000000)))!=0u):win_resolve(process,dep->name,function);
                    if(!address){
                        if(win_trace_enabled())fprintf(stderr,"[xxemul native] %s cannot bind %s!%s\n",module->name,dependency,function);
                        if(!process->last_error)process->last_error=127u;
                        goto module_failed;
                    }
                    if(!win_store(process,base+destination,width,address))goto module_failed;
                }
                if(symbol==4096u)goto module_failed;
                cursor+=20u;
            }
            if(!terminated){if(win_trace_enabled())fprintf(stderr,"[xxemul native] %s import descriptors unterminated\n",module->name);goto module_failed;}
        }
        module->init_order=++process->dll_sequence;
        ++process->module_lifecycle_generation;
    }
    if(!win_loader_lists(process)){if(win_trace_enabled())fprintf(stderr,"[xxemul native] %s loader lists failed\n",module->name);goto module_failed;}
    win_memory_map_image(process,base,image_size);
    free(raw);return base;
invalid:process->last_error=193u;
failed:
    if(win_trace_enabled())fprintf(stderr,"[xxemul native] load %s failed early error=%u (redirected/early: size=%ld)\n",name,(unsigned)process->last_error,length);
    if(mapped)xxemul_destroy(mapped);
    if(allocation){win_allocation *block=win_find_allocation(process,allocation);if(block)win_allocation_release(process,block);}
    if(mapping)win_sparse_release(process,win_sparse_find(process,mapping));
    free(raw);return 0u;
module_failed:
    if(win_trace_enabled())fprintf(stderr,"[xxemul native] module %s failed error=%u\n",process->modules[slot].name,(unsigned)process->last_error);
    if(!process->last_error)process->last_error=193u;
    if(mapped)xxemul_destroy(mapped);
    win_dll_rollback(process,slot);free(raw);return 0u;
}
static int win_dll_reaches(const xxemul_windows *process,size_t from,size_t target,uint64_t visited)
{
    size_t i;
    if(from==target)return 1;
    if(visited&(UINT64_C(1)<<from))return 0;
    visited|=UINT64_C(1)<<from;
    for(i=0u;i<process->module_count;++i)
        if((process->modules[from].dependencies&(UINT64_C(1)<<i))&&win_dll_reaches(process,i,target,visited))return 1;
    return 0;
}
typedef struct win_dll_exports {
    uint64_t image_size;
    uint32_t rva, size, ordinal_base, count, named;
    const uint8_t *functions, *names, *ordinals;
} win_dll_exports;

/* Read the current mapped PE view. Cached admission fields must not give a
 * changed header/table an ownership or range which it no longer declares. */
static int win_dll_export_view(xxemul_windows *process,const win_module *module,
                               int by_ordinal,win_dll_exports *view)
{
    const uint8_t *header,*optional,*directory;
    uint32_t nt,offset,headers,directories;
    uint16_t optional_size,sections;
    uint64_t at,limit=module->image_size;
    if(!module->live || !module->real)return 0;
    header=win_symbol_rva(process,module->base,module->image_size,limit,0u,64u);
    if(!header || header[0]!='M' || header[1]!='Z')return 0;
    nt=win_le32(header+0x3cu);
    header=win_symbol_rva(process,module->base,module->image_size,limit,nt,24u);
    if(!header || memcmp(header,"PE\0\0",4u) ||
       !win_dll_machine_matches(process,win_le16(header+4u)))return 0;
    optional_size=win_le16(header+20u);sections=win_le16(header+6u);
    at=(uint64_t)nt+24u;offset=win_word_size(process->emulator)==8u?112u:96u;
    if(optional_size<offset+8u)return 0;
    optional=win_symbol_rva(process,module->base,module->image_size,limit,at,optional_size);
    if(!optional || win_le16(optional)!=(offset==112u?0x20bu:0x10bu))return 0;
    directories=win_le32(optional+offset-4u);
    if(!directories || directories>(optional_size-offset)/8u)return 0;
    limit=win_le32(optional+56u);headers=win_le32(optional+60u);
    if(!limit || limit>module->image_size || at>limit || optional_size>limit-at ||
       !sections || sections>96u || headers>limit || at>headers ||
       optional_size>headers-at || (uint64_t)sections*40u>headers-at-optional_size)return 0;
    memset(view,0,sizeof(*view));view->image_size=limit;
    view->rva=win_le32(optional+offset);view->size=win_le32(optional+offset+4u);
    if(!view->rva || view->size<40u ||
       !(directory=win_symbol_rva(process,module->base,module->image_size,limit,view->rva,view->size)))return 0;
    view->ordinal_base=win_le32(directory+16u);view->count=win_le32(directory+20u);
    view->named=win_le32(directory+24u);
    if(!view->count || view->count>65536u || !win_le32(directory+28u))return 0;
    view->functions=win_symbol_rva(process,module->base,module->image_size,limit,win_le32(directory+28u),(uint64_t)view->count*4u);
    if(!view->functions)return 0;
    /* Numeric ordinals need only the EAT. Optional names must not hide an
     * otherwise present entry, and no name strings are scanned on this path. */
    if(by_ordinal)return 1;
    if(view->named>65536u || (view->named && (!win_le32(directory+32u)||!win_le32(directory+36u))))return 0;
    view->names=win_symbol_rva(process,module->base,module->image_size,limit,win_le32(directory+32u),(uint64_t)view->named*4u);
    view->ordinals=win_symbol_rva(process,module->base,module->image_size,limit,win_le32(directory+36u),(uint64_t)view->named*2u);
    return !view->named || (view->names && view->ordinals);
}

static int win_dll_export_string(xxemul_windows *process,const win_module *module,
                                 uint64_t limit,uint32_t rva,char text[4096],size_t *budget)
{
    size_t i;
    for(i=0u;i<4096u;++i){
        const uint8_t *byte=win_symbol_rva(process,module->base,module->image_size,limit,(uint64_t)rva+i,1u);
        if(!byte || !*budget)return 0;
        --*budget;text[i]=(char)*byte;
        if(!*byte)return 1;
    }
    return 0;
}

static uint64_t win_dll_export_bounded(xxemul_windows *process,win_module *module,
                                      const char *name,unsigned depth,int by_ordinal,size_t *budget)
{
    win_dll_exports view;uint32_t index=UINT32_MAX,function_rva;size_t i;
    if(depth>=8u || !name || !*name)return 0u;
    for(i=0u;i<4096u && name[i];++i){}
    if(i==4096u || !win_dll_export_view(process,module,by_ordinal,&view))return 0u;
    if(by_ordinal){
        uint32_t ordinal=0u;
        if(name[0]!='#'||!name[1])return 0u;
        for(i=1u;name[i];++i){
            unsigned digit=(unsigned char)name[i]-'0';
            if(digit>9u || ordinal>(UINT16_MAX-digit)/10u)return 0u;
            ordinal=ordinal*10u+digit;
        }
        if(ordinal<view.ordinal_base || ordinal-view.ordinal_base>=view.count)return 0u;
        index=ordinal-view.ordinal_base;
    }else for(i=0u;i<view.named;++i){
        char exported[4096];
        if(!win_dll_export_string(process,module,view.image_size,win_le32(view.names+i*4u),exported,budget))return 0u;
        if(strcmp(exported,name))continue;
        index=win_le16(view.ordinals+i*2u);break;
    }
    if(index>=view.count)return 0u;
    function_rva=win_le32(view.functions+index*4u);
    if(!function_rva || !win_symbol_rva(process,module->base,module->image_size,view.image_size,function_rva,1u))return 0u;
    if(function_rva>=view.rva && function_rva-view.rva<view.size){
        char forward[4096],*dot;win_module *destination;const char *function;int existed;
        if(!win_dll_export_string(process,module,(uint64_t)view.rva+view.size,function_rva,forward,budget) ||
           !(dot=strrchr(forward,'.')))return 0u;
        *dot=0;function=dot+1;if(!*forward||!*function)return 0u;
        destination=win_find_module(process,forward,0);existed=destination!=NULL;
        /* Forwarders honor the same pre-start module selection as imports. */
        if(!destination){if(win_loadable_module(process,forward))destination=win_find_module(process,forward,1);
            else destination=win_dll_at(process,win_dll_load(process,forward,0u));}
        if(!destination)return 0u;
        if(destination->real){size_t slot=(size_t)(destination-process->modules);
            if(destination==module)return win_dll_export_bounded(process,destination,function,depth+1u,function[0]=='#',budget);
            if(win_dll_reaches(process,slot,(size_t)(module-process->modules),0u)){
                if(!existed)win_dll_rollback(process,slot);
                process->last_error=120u;return 0u;
            }
            if(!(module->dependencies&(UINT64_C(1)<<slot))){module->dependencies|=UINT64_C(1)<<slot;
                /* Newly loaded forwarder modules already own the reference. */
                if(existed && destination->references!=UINT32_MAX)++destination->references;}
            return win_dll_export_bounded(process,destination,function,depth+1u,function[0]=='#',budget);}
        if (function[0] == '#' && win_explicit_module(destination->name))
            return win_resolve_ordinal_label(process, destination->name, function);
        return win_resolve(process,destination->name,function);
    }
    return module->base+function_rva;
}
static uint64_t win_dll_export(xxemul_windows *process,win_module *module,const char *name,unsigned depth,int by_ordinal)
{
    size_t budget=8u*1024u*1024u;
    return win_dll_export_bounded(process,module,name,depth,by_ordinal,&budget);
}
static int win_dll_thread_active(xxemul_windows *process)
{
    size_t i;uint32_t owner=process->threads[process->thread_current].id;
    for(i=0u;i<process->dll_depth;++i)if(process->dll_frames[i].owner_id==owner)return 1;
    return 0;
}
#include "xxemul_windows_notify.inc"
