/* PE resources are already mapped guest bytes. No host resource loading occurs. */
#define WIN_RESOURCE_NAME_UNITS 255u
#define WIN_RESOURCE_DIRECTORY_ENTRIES 4096u

typedef struct win_resource_key {
    uint16_t id, text[WIN_RESOURCE_NAME_UNITS];
    size_t length;
    uint8_t named;
} win_resource_key;
typedef struct win_resource_image {
    uint64_t base, size, root;
    uint8_t flat;
    uint32_t directory_size, generation;
} win_resource_image;

static int win_resource_span(const win_resource_image *image,uint64_t rva,uint64_t count)
{
    return count<=image->size && rva<=image->size-count && image->base<=UINT64_MAX-rva;
}
static int win_resource_read(xxemul_windows *process,const win_resource_image *image,uint64_t offset,unsigned width,uint64_t *value)
{
    return offset<=image->directory_size && width<=image->directory_size-offset &&
        win_load(process,image->root+offset,(uint8_t)width,value);
}
static uint16_t win_resource_upper(uint16_t ch)
{
    if(ch>='a'&&ch<='z')return (uint16_t)(ch-('a'-'A'));
    if((ch>=0xe0u&&ch<=0xf6u)||(ch>=0xf8u&&ch<=0xfeu))return (uint16_t)(ch-0x20u);
    if(ch==0xffu)return 0x178u;
    if(ch==0x153u)return 0x152u;
    if(ch==0x161u)return 0x160u;
    if(ch==0x17eu)return 0x17du;
    return ch;
}
static int win_resource_key_read(xxemul_windows *process,uint64_t pointer,int wide,win_resource_key *key)
{
    size_t used=0u;
    memset(key,0,sizeof(*key));
    if(pointer<UINT64_C(0x10000)){key->id=(uint16_t)pointer;return 1;}
    key->named=1u;
    while(used<WIN_RESOURCE_NAME_UNITS){
        uint64_t value;
        if(pointer>UINT64_MAX-used*(wide?2u:1u)||!win_load(process,pointer+used*(wide?2u:1u),wide?2u:1u,&value))return 0;
        if(!value)break;
        if(!wide&&value>=0x80u&&value<0xa0u)value=win_cp1252_upper[value-0x80u];
        key->text[used++]=(uint16_t)value;
    }
    if(used==WIN_RESOURCE_NAME_UNITS)return 0;
    key->length=used;
    if(used>1u&&key->text[0]=='#'){
        uint32_t number=0u;size_t index;
        for(index=1u;index<used;++index){
            if(key->text[index]<'0'||key->text[index]>'9')return 1;
            number=number*10u+(key->text[index]-'0');
            if(number>UINT16_MAX)return 0;
        }
        key->named=0u;key->id=(uint16_t)number;key->length=0u;
    }
    return 1;
}
/* Where the data of an address is: a plain file has its sections at other places. */
static uint64_t win_resource_place(xxemul_windows *process,const win_resource_image *image,uint64_t rva)
{
    uint64_t pe,count,size;
    if(!image->flat||!win_load(process,image->base+0x3cu,4u,&pe)||!win_load(process,image->base+pe+6u,2u,&count)||
       !win_load(process,image->base+pe+20u,2u,&size))return rva;
    for(uint64_t i=0u;i<count;++i){
        uint64_t section=image->base+pe+24u+size+40u*i,start,raw_size,raw;
        if(!win_load(process,section+12u,4u,&start)||!win_load(process,section+16u,4u,&raw_size)||!win_load(process,section+20u,4u,&raw))break;
        if(rva>=start&&rva-start<raw_size)return rva-start+raw;
    }
    return UINT64_MAX;
}
static int win_resource_image_open(xxemul_windows *process,uint64_t module,win_resource_image *image)
{
    uint64_t pe,optional,magic,optional_size,resource_rva,resource_size,directories;
    uint32_t generation;
    memset(image,0,sizeof(*image));
    if(!win_guest_module_span(process,module,&image->base,&image->size,&generation)){
        process->last_error=6u;return 0;
    }
    image->generation=generation;
    if(!win_resource_span(image,0u,0x40u)||!win_load(process,image->base,2u,&magic)||magic!=0x5a4du||
       !win_load(process,image->base+0x3cu,4u,&pe)||!win_resource_span(image,pe,24u)||
       !win_load(process,image->base+pe,4u,&magic)||magic!=0x4550u||
       !win_load(process,image->base+pe+20u,2u,&optional_size))goto malformed;
    optional=pe+24u;
    if(!win_resource_span(image,optional,optional_size)||optional_size<2u||
       !win_load(process,image->base+optional,2u,&magic))goto malformed;
    directories=magic==0x10bu?96u:magic==0x20bu?112u:0u;
    if(!directories||optional_size<directories||
       !win_load(process,image->base+optional+directories-4u,4u,&magic))goto malformed;
    if(magic<3u||optional_size<directories+24u){process->last_error=1812u;return 0;}
    if(!win_load(process,image->base+optional+directories+16u,4u,&resource_rva)||
       !win_load(process,image->base+optional+directories+20u,4u,&resource_size))goto malformed;
    if(!resource_rva&&!resource_size){process->last_error=1812u;return 0;}
    image->flat=0u;
    for(size_t i=0u;i<process->module_count;++i)
        if(process->modules[i].live&&process->modules[i].base==image->base&&process->modules[i].data_file==1u)image->flat=1u;
    if(!resource_rva||resource_size<16u)goto malformed;
    resource_rva=win_resource_place(process,image,resource_rva);
    if(!win_resource_span(image,resource_rva,resource_size))goto malformed;
    image->root=image->base+resource_rva;image->directory_size=(uint32_t)resource_size;return 1;
malformed:
    process->last_error=193u;return 0;
}
static int win_resource_key_match(xxemul_windows *process,const win_resource_image *image,uint32_t value,const win_resource_key *key,int *matched)
{
    uint64_t length,word;size_t index;uint64_t offset=value&UINT32_C(0x7fffffff);
    *matched=0;
    if(!(value&UINT32_C(0x80000000))){
        if(value>UINT16_MAX)return 0;
        *matched=!key->named&&key->id==value;return 1;
    }
    if(!win_resource_read(process,image,offset,2u,&length)||length>WIN_RESOURCE_NAME_UNITS||
       offset+2u>image->directory_size||length*2u>image->directory_size-(offset+2u))return 0;
    if(!key->named||key->length!=length)return 1;
    *matched=1;
    for(index=0u;index<length;++index){
        if(!win_resource_read(process,image,offset+2u+index*2u,2u,&word))return 0;
        if(win_resource_upper((uint16_t)word)!=win_resource_upper(key->text[index]))*matched=0;
    }
    return 1;
}
static int win_resource_child(xxemul_windows *process,const win_resource_image *image,uint32_t directory,
                              const win_resource_key *key,int language_mode,uint16_t language,uint32_t *child,unsigned absent)
{
    uint64_t named,ids,raw_key,value;size_t index,count;int found=0,best=100;
    if(!win_resource_read(process,image,(uint64_t)directory+12u,2u,&named)||
       !win_resource_read(process,image,(uint64_t)directory+14u,2u,&ids)||
       named+ids>WIN_RESOURCE_DIRECTORY_ENTRIES || (uint64_t)directory+16u>image->directory_size ||
       (named+ids)*8u>image->directory_size-((uint64_t)directory+16u))goto malformed;
    count=(size_t)(named+ids);
    for(index=0u;index<count;++index){
        int match=0,rank=0;
        if(!win_resource_read(process,image,(uint64_t)directory+16u+index*8u,4u,&raw_key)||
           !win_resource_read(process,image,(uint64_t)directory+20u+index*8u,4u,&value))goto malformed;
        if((index<named)!=(!!(raw_key&UINT32_C(0x80000000))))goto malformed;
        if(!language_mode){if(!win_resource_key_match(process,image,(uint32_t)raw_key,key,&match))goto malformed;}
        else{
            if(raw_key>UINT16_MAX || value&UINT32_C(0x80000000))goto malformed;
            if(language_mode==1){match=raw_key==language;rank=0;}
            else{
                match=1;
                /* The process model supplies neutral/en-US resources; there
                 * are no host-dependent MUI files or preferred-language lists. */
                rank=raw_key==0u?0:raw_key==0x409u?1:raw_key==9u?2:3;
            }
        }
        if(!match)continue;
        if(found&&rank==best&&(!language_mode||language_mode==1))goto malformed;
        if(!found||rank<best){*child=(uint32_t)value;best=rank;found=1;}
    }
    if(found)return 1;
    process->last_error=absent;return 0;
malformed:
    process->last_error=193u;return 0;
}
static int win_resource_lookup_image(xxemul_windows *process,uint64_t module,const win_resource_key *type,const win_resource_key *name,
                               int explicit_language,uint16_t language,win_resource_image *image,uint32_t *entry,uint64_t *address,uint32_t *size)
{
    uint32_t type_dir,name_dir,data_entry;uint64_t payload,amount,reserved;
    if(!win_resource_image_open(process,module,image))return 0;
    if(!win_resource_child(process,image,0u,type,0,0u,&type_dir,1813u))return 0;
    if(!(type_dir&UINT32_C(0x80000000)))goto malformed;
    type_dir&=UINT32_C(0x7fffffff);
    if(!win_resource_child(process,image,type_dir,name,0,0u,&name_dir,1814u))return 0;
    if(!(name_dir&UINT32_C(0x80000000)))goto malformed;
    name_dir&=UINT32_C(0x7fffffff);
    if(!win_resource_child(process,image,name_dir,NULL,explicit_language?1:2,language?language:0x409u,&data_entry,1815u))return 0;
    if(data_entry&UINT32_C(0x80000000)||
       !win_resource_read(process,image,data_entry,4u,&payload)||
       !win_resource_read(process,image,(uint64_t)data_entry+4u,4u,&amount)||
       !win_resource_read(process,image,(uint64_t)data_entry+12u,4u,&reserved)||reserved)goto malformed;
    payload=win_resource_place(process,image,payload);
    if(!win_resource_span(image,payload,amount))goto malformed;
    *entry=data_entry;*address=image->base+payload;*size=(uint32_t)amount;return 1;
malformed:
    process->last_error=193u;return 0;
}

/* A program with a resource in Chinese, which expects a Chinese Windows. */
static int win_chinese_program(xxemul_windows *process)
{
    win_resource_image image;
    const uint32_t before = process->last_error;
    if (process->chinese) return process->chinese == 2u;
    process->chinese = 1u;
    if (win_resource_image_open(process, process->image_base, &image)) {
        uint32_t stack[3] = {0u}, at[3] = {0u};
        unsigned level = 0u;
        for (size_t steps = 0u; steps < 65536u; ++steps) {
            uint64_t named, ids, id, value;
            if (!win_resource_read(process, &image, (uint64_t)stack[level] + 12u, 2u, &named) ||
                !win_resource_read(process, &image, (uint64_t)stack[level] + 14u, 2u, &ids)) break;
            if (at[level] >= named + ids) {
                if (!level--) break;
                continue;
            }
            const uint64_t entry = (uint64_t)stack[level] + 16u + 8u * at[level]++;
            if (!win_resource_read(process, &image, entry, 4u, &id) || !win_resource_read(process, &image, entry + 4u, 4u, &value)) break;
            if (level == 2u) {
                if ((id & 0x800003ffu) != 4u) continue; /* LANG_CHINESE */
                process->chinese = 2u;
                break;
            }
            if (!(value & 0x80000000u)) continue;
            stack[++level] = (uint32_t)value & 0x7fffffffu;
            at[level] = 0u;
        }
    }
    process->last_error = before;
    return process->chinese == 2u;
}

/* The texts of Windows 11 programs are in en-US\\<file>.mui next to the file,
 * or in the folder of the language that its resource of the type "MUI" names
 * for the case that the language of the system is missing. */
static uint64_t win_resource_language_module(xxemul_windows *process,uint64_t module)
{
    const win_resource_key type={.text={'M','U','I'},.length=3u,.named=1u},name={.id=1u};
    win_resource_image image;uint64_t address,base;uint32_t entry,size;
    char path[2048];const char *file=process->program_path,*leaf,*p;win_module *loaded;
    if(!win_resource_lookup_image(process,module,&type,&name,0,0u,&image,&entry,&address,&size))return 0u;
    if(image.base!=process->image_base){
        const win_module *owner=win_dll_at(process,module);
        if(!owner||owner->data_file==2u&&strstr(owner->name,".mui"))return 0u;
        file=owner->file_path;
    }
    for(leaf=p=file;*p;++p)if(*p=='/'||*p=='\\')leaf=p+1;
    if(!*leaf)return 0u;
    char language[32]={0};
    uint64_t offset,length,unit;
    if(size>=0x84u&&win_load(process,address+0x7cu,4u,&offset)&&win_load(process,address+0x80u,4u,&length)&&length<=size&&offset<=size-length)
        for(unsigned i=0u;i<sizeof(language)-1u&&2u*i+2u<=length&&win_load(process,address+offset+2u*i,2u,&unit)&&
            (unit=='-'||(unit>='0'&&unit<='9')||((unit|32u)>='a'&&(unit|32u)<='z'));++i)language[i]=(char)unit;
    const char *const folders[]={"en-US","en",language};
    base=0u;
    for(unsigned i=0u;!base&&i<3u&&*folders[i];++i){
        if(snprintf(path,sizeof(path),"%.*s%s/%s.mui",(int)(leaf-file),file,folders[i],leaf)>=(int)sizeof(path))return 0u;
        base=win_dll_load(process,path,WIN_DLL_HOST_PATH);
    }
    loaded=base?win_dll_at(process,base):NULL;
    if(!loaded)return 0u;
    loaded->references=UINT32_MAX; /* stays with the process */
    return base;
}
static int win_resource_lookup(xxemul_windows *process,uint64_t module,const win_resource_key *type,const win_resource_key *name,
                               int explicit_language,uint16_t language,win_resource_image *image,uint32_t *entry,uint64_t *address,uint32_t *size)
{
    const uint32_t before=process->last_error;
    uint32_t error;uint64_t texts;
    if(win_resource_lookup_image(process,module,type,name,explicit_language,language,image,entry,address,size))return 1;
    error=process->last_error;
    if(error<1813u||error>1815u||(type->named&&type->length==3u&&type->text[0]=='M'))return 0;
    texts=win_resource_language_module(process,module);
    if(texts&&win_resource_lookup_image(process,texts,type,name,explicit_language,language,image,entry,address,size)){
        process->last_error=before;return 1;
    }
    process->last_error=error;return 0;
}

static int win_load_string(xxemul_windows *process, uint64_t module, uint32_t uid, uint64_t buffer,
                           uint32_t max_chars, int wide, uint64_t *result)
{
    uint32_t block = uid / 16u + 1u;
    if (block > UINT16_MAX || max_chars > INT32_MAX) return 0;
    win_resource_key type = {.id = 6u};
    win_resource_key name = {.id = (uint16_t)block};
    win_resource_image image;
    uint64_t address;
    uint32_t entry, size;
    if (!win_resource_lookup(process, module, &type, &name, 0, 0u, &image, &entry, &address, &size)) return 0;

    uint64_t end = address + size, length = 0u;
    for (uint32_t index = 0u; index <= uid % 16u; ++index) {
        if (end - address < 2u || !win_load(process, address, 2u, &length)) return 0;
        address += 2u;
        if (length > (end - address) / 2u) return 0;
        if (index < uid % 16u) address += length * 2u;
    }
    if (!max_chars) {
        if (wide) {
            if (buffer && !win_store(process, buffer, win_word_size(process->emulator), address)) return 0;
            *result = length;
        }
        return 1;
    }
    if (length >= max_chars) length = max_chars - 1u;
    unsigned unit = wide ? 2u : 1u;
    if (buffer) {
        if (!win_memory_span(process, buffer, (length + 1u) * unit)) return 0;
        for (uint64_t index = 0u; index < length; ++index) {
            uint64_t value;
            if (!win_load(process, address + index * 2u, 2u, &value)) return 0;
            if (!wide && value >= 0x80u) {
                unsigned code;
                for (code = 0u; code < 32u; ++code)
                    if (value == win_cp1252_upper[code]) break;
                value = code < 32u ? code + 0x80u : value >= 0xa0u && value <= 0xffu ? value : '?';
            }
            if (!win_store(process, buffer + index * unit, unit, value)) return 0;
        }
        if (!win_store(process, buffer + length * unit, unit, 0u)) return 0;
    }
    *result = length;
    return 1;
}

/* As in Windows, a resource handle is the address of its data entry. */
static int win_resource_entry(xxemul_windows *process,uint64_t module,uint64_t handle,uint64_t *address,uint64_t *size)
{
    win_resource_image image;uint64_t payload;
    if(!win_resource_image_open(process,module,&image)){
        if(process->last_error==6u)process->last_error=1812u;
        return 0;
    }
    if(handle<image.root||!win_resource_read(process,&image,handle-image.root,4u,&payload)||
       !win_resource_read(process,&image,handle-image.root+4u,4u,size)){process->last_error=193u;return 0;}
    payload=win_resource_place(process,&image,payload);
    if(!win_resource_span(&image,payload,*size)){process->last_error=193u;return 0;}
    *address=image.base+payload;return 1;
}
static int win_resource_call(xxemul_windows *process,const char *api,const uint64_t *arg,uint64_t *result)
{
    if(!strcmp(api,"FindResourceA")||!strcmp(api,"FindResourceW")||!strcmp(api,"FindResourceExA")||!strcmp(api,"FindResourceExW")){
        win_resource_key type,name;win_resource_image image;uint32_t entry,size;uint64_t address;
        int extended=strstr(api,"Ex")!=NULL,wide=api[strlen(api)-1u]=='W';
        if(!win_resource_key_read(process,arg[extended?1u:2u],wide,&type)||
           !win_resource_key_read(process,arg[extended?2u:1u],wide,&name)){
            process->last_error=998u;return 1;
        }
        if(!win_resource_lookup(process,arg[0],&type,&name,extended,(uint16_t)arg[3],&image,&entry,&address,&size))return 1;
        *result=image.root+entry;return 1;
    }
    if(!strcmp(api,"LoadResource")||!strcmp(api,"SizeofResource")){
        const uint32_t before=process->last_error;uint64_t address,size,texts;
        if(!arg[1]){process->last_error=87u;return 1;}
        if(!win_resource_entry(process,arg[0],arg[1],&address,&size)){
            /* The resource may come from the language file of the module. */
            const uint32_t error=process->last_error;
            texts=win_resource_language_module(process,arg[0]);
            if(!texts||!win_resource_entry(process,texts,arg[1],&address,&size)){process->last_error=error;return 1;}
            process->last_error=before;
        }
        *result=!strcmp(api,"SizeofResource")?size:address;return 1;
    }
    if(!strcmp(api,"LockResource")){*result=arg[0];return 1;}
    if(!strcmp(api,"FreeResource")){
        /* Obsolete Win32 API always returns FALSE; mapped data stays valid. */
        *result=0u;return 1;
    }
    return 0;
}
