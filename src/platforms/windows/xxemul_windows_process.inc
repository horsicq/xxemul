/* Bounded independent Windows guest processes. Never spawn a host executable. */
static win_child_process *win_child_at(xxemul_windows *process, const win_handle *handle)
{
    if (!handle || !handle->child_slot || handle->child_slot > WIN_MAX_CHILDREN) return NULL;
    return process->children[handle->child_slot-1u].active ? &process->children[handle->child_slot-1u] : NULL;
}

xxemul *xxemul_windows_child_emulator(xxemul_windows *process, uint64_t handle)
{
    win_child_process *child = process ? win_child_at(process, win_handle_at(process, handle)) : NULL;
    return child && child->emulator && child->emulator->windows && !child->finished ? child->emulator : NULL;
}

static int win_child_referenced(const xxemul_windows *process, size_t slot)
{
    size_t i;
    for (i=0u;i<WIN_MAX_HANDLES;++i)
        if (process->handles[i].in_use && process->handles[i].kind!=WIN_HANDLE_ALIAS &&
            process->handles[i].child_slot==slot+1u && process->handles[i].references) return 1;
    return 0;
}

static void win_child_output(void *context, int stream, const void *bytes, size_t size)
{
    xxemul_windows *parent=(xxemul_windows*)context;
    if(!xxemul_emit_output(parent->emulator,stream,bytes,size) && size)
        (void)fwrite(bytes,1u,size,stream==2?stderr:stdout);
}

/* What a process counts against the limit of its tree; a large stack is hardly touched. */
static uint64_t win_tree_memory(const xxemul *emulator)
{
    return emulator->region_size - emulator->image_stack_room;
}

static void win_child_discard(xxemul_windows *process, win_child_process *child)
{
    if (child->emulator) {
        uint64_t memory=win_tree_memory(child->emulator);
        xxemul_destroy(child->emulator);
        if (process->process_tree) {
            process->process_tree->memory-=memory;
            --process->process_tree->processes;
        }
    }
    memset(child,0,sizeof(*child));
}

/* Either event can happen first: the child exits, or its last process
 * and thread handles close. Release both the slot and the tree's memory
 * charge as soon as neither the parent nor a descendant needs it. */
static void win_child_collect(xxemul_windows *process, size_t slot)
{
    if (slot >= WIN_MAX_CHILDREN) return;
    win_child_process *child = &process->children[slot];
    if (!child->active || !child->finished || win_child_referenced(process, slot)) return;
    if (child->emulator) {
        const xxemul_windows *nested = child->emulator->windows;
        for (size_t i = 0u; i < WIN_MAX_CHILDREN; ++i)
            if (nested->children[i].active) return;
    }
    win_child_discard(process, child);
}

static void win_process_tree_free(win_process_tree *tree)
{
    for (size_t i = 0u; tree && i < WIN_MAX_PIPES; ++i) free(tree->pipes[i].extra);
    free(tree);
}

static void win_children_destroy(xxemul_windows *process)
{
    size_t i;
    for(i=0u;i<WIN_MAX_CHILDREN;++i) if(process->children[i].active) win_child_discard(process,&process->children[i]);
    if(process->tree_owner) win_process_tree_free(process->process_tree);
}

static int win_child_threads_runnable(const win_child_process *child)
{
    size_t i;
    if(!child->emulator || child->finished)return 0;
    for(i=0u;i<WIN_MAX_THREADS;++i)
        if(child->emulator->windows->threads[i].active && !child->emulator->windows->threads[i].suspended)return 1;
    return 0;
}

static void win_release_process_handles(xxemul_windows *process)
{
    if (process->process_handles_closed) return;
    process->process_handles_closed = 1u;
    /* Flush every view before closing the backing files and deleting paths. */
    win_mapping_cleanup(process, 1);
    win_pipe_release_process(process);
    for (size_t i = 0u; i < WIN_MAX_HANDLES; ++i) {
        win_handle *entry=&process->handles[i];
        if (entry->io && xx_io_close(entry->io) && entry->file_path[0]) win_scratch_fail(process, XXEMUL_STATUS_IO_ERROR);
        win_find_destroy(entry->find);free(entry->snapshot);free(entry->mapping_data);
    }
    for (size_t i = 0u; i < WIN_MAX_HANDLES; ++i) win_file_delete_on_close(process, &process->handles[i]);
    memset(process->handles,0,sizeof(process->handles));
    win_resource_updates_destroy(process);
#if defined(_WIN32)
    win_storage_destroy(process);
#endif
}

static void win_child_finish(win_child_process *child, uint32_t code)
{
    xxemul_windows *process=child->emulator->windows;
    size_t i;
    /* Release kernel objects before the parent observes a signaled child. */
    win_release_process_handles(process);
    for(i=0u;i<WIN_MAX_THREADS;++i) {
        win_actctx_abandon_thread(process,process->threads[i].id);
        win_tls_thread_release(process,&process->threads[i]);
        if(process->threads[i].active) {
            win_cbt_abandon_thread(process,process->threads[i].id);
            process->threads[i].active=0u;process->threads[i].exit_code=code;
        }
    }
    process->exit_code=code;process->process_terminated=1u;
    (void)win_current_filetime(process, &process->exited_filetime);
    if (process->exited_filetime < process->created_filetime) process->exited_filetime = process->created_filetime;
    child->emulator->halted=1u;child->emulator->exit_code=(uint8_t)code;
    child->exit_code=code;child->finished=1u;
}

/* A child that waits for standard input can go on when the frontend has
 * queued a byte or has reached the end of the input. */
static int win_child_waits_input(const win_child_process *child)
{
    if (!child->input_waiting) return 0;
    if (!child->emulator || !child->emulator->windows || !child->emulator->windows->stdin_waiting) return 1;
    const xxemul *input = win_input_owner(child->emulator->windows)->emulator;
    return !input->key_count && input->console_mode != XXEMUL_CONSOLE_ENDED;
}

static int win_children_runnable(const xxemul_windows *process)
{
    size_t i;
    for(i=0u;i<WIN_MAX_CHILDREN;++i) {
        const win_child_process *child=&process->children[i];
        if(child->active && !child->failure && ((!win_child_waits_input(child) && win_child_threads_runnable(child)) ||
           (child->emulator && child->emulator->windows && win_children_runnable(child->emulator->windows)))) return 1;
    }
    return 0;
}

static int win_children_need_input(const xxemul_windows *process)
{
    for (size_t i = 0; i < WIN_MAX_CHILDREN; ++i) {
        const win_child_process *child = &process->children[i];
        if (!child->active || child->failure || !child->emulator || !child->emulator->windows) continue;
        if ((!child->finished && win_child_waits_input(child)) || win_children_need_input(child->emulator->windows)) return 1;
    }
    return 0;
}

static int win_child_resume_input(xxemul_windows *process, const xxemul_windows *target)
{
    if (process == target) return 1;
    for (size_t i = 0; i < WIN_MAX_CHILDREN; ++i) {
        win_child_process *child = &process->children[i];
        if (!child->active || !child->emulator || !child->emulator->windows) continue;
        if (win_child_resume_input(child->emulator->windows, target)) {
            child->input_waiting = 0;
            return 1;
        }
    }
    return 0;
}

static xxemul_status win_children_pump(xxemul_windows *process, unsigned quantum)
{
    size_t i;
    for(i=0u;i<WIN_MAX_CHILDREN;++i) {
        win_child_process *child=&process->children[i];
        unsigned n;
        if(!child->active) continue;
        if(child->failure) return child->failure;
        if(child->finished || win_child_waits_input(child) || !win_child_threads_runnable(child)) {
            if(child->emulator && child->emulator->windows) {
                xxemul_status nested=win_children_pump(child->emulator->windows,quantum);
                if(nested!=XXEMUL_STATUS_OK) return nested;
            }
            win_child_collect(process, i);
            continue;
        }
        if(child->emulator->windows->threads[child->emulator->windows->thread_current].suspended) {
            xxemul_status switched=win_thread_yield(child->emulator->windows,NULL);
            if(switched!=XXEMUL_STATUS_OK){child->failure=switched;return switched;}
        }
        child->input_waiting=0u;
        for(n=0u;n<quantum;++n) {
            xxemul_status status;
            child->emulator->windows->stdin_waiting=0u;
            if(++child->steps>UINT64_C(0x40000000)) { child->failure=XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION; return child->failure; }
            status=xxemul_step(child->emulator,NULL);
            if (status == XXEMUL_STATUS_OK && child->emulator->windows->child_waiting) break;
            if(status==XXEMUL_STATUS_HALTED && child->emulator->windows->process_terminated) {
                win_child_finish(child,xxemul_windows_exit_code(child->emulator->windows));
                win_child_collect(process, i);
                break;
            }
            if(status==XXEMUL_STATUS_INPUT_REQUIRED) {
                child->input_waiting=1u;
                break;
            }
            if(status!=XXEMUL_STATUS_OK) {
                /* An emulator limitation or arbitrary HLT is not a fabricated
                 * successful process exit. Preserve it as an execution error. */
                child->failure=status==XXEMUL_STATUS_HALTED?XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION:status;
                const uint64_t ip = win_seh_ip(child->emulator->windows);
                const char *thunk = xxemul_windows_thunk_qualified_name(child->emulator, ip);
                /* The parent stops too; say that its own position is not the cause. */
                if (child->emulator->windows_error[0])
                    (void)win_copy(process->emulator->windows_error, sizeof(process->emulator->windows_error), child->emulator->windows_error);
                else
                    snprintf(process->emulator->windows_error, sizeof(process->emulator->windows_error), "Child process %u stopped: %s at 0x%llx%s%s%s",
                             (unsigned)child->process_id, xxemul_status_string(child->failure), (unsigned long long)ip,
                             thunk ? " (" : "", thunk ? thunk : "", thunk ? ")" : "");
                if (win_trace_enabled()) {
                    fprintf(stderr, "[xxemul child failure] pid=%u step=%llu ip=%llx status=%d%s%s\n", child->process_id,
                            (unsigned long long)child->steps, (unsigned long long)ip, (int)child->failure,
                            thunk ? " api=" : "", thunk ? thunk : "");
                }
                return child->failure;
            }
        }
    }
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_windows_after_exit(xxemul_windows *process)
{
    /* A launcher can exit as soon as it starts the installer. Keep the
     * session available to its guest descendants until they exit as well. */
    if (!process->process_terminated) return XXEMUL_STATUS_HALTED;
    win_release_process_handles(process);
    if (!process->tree_owner) return XXEMUL_STATUS_HALTED;
    xxemul_status status = win_children_pump(process, 0x1000u);
    if (status != XXEMUL_STATUS_OK) return status;
    if (win_children_runnable(process)) return XXEMUL_STATUS_OK;
    if (win_children_need_input(process)) return XXEMUL_STATUS_INPUT_REQUIRED;
    return XXEMUL_STATUS_HALTED;
}

static int win_child_arguments(const char *command, char *storage, size_t capacity, const char **argv, size_t *argc)
{
    const char *p=command;
    size_t used=0u,count=0u;
    while(*p) {
        int quoted=0;
        while(*p==' ' || *p=='\t') ++p;
        if(!*p) break;
        if(count>=127u) return 0;
        argv[count++]=storage+used;
        while(*p && (quoted || (*p!=' ' && *p!='\t'))) {
            size_t slashes=0u,j;
            while(*p=='\\') { ++slashes; ++p; }
            if(*p=='"') {
                for(j=0u;j<slashes/2u;++j) { if(used+1u>=capacity)return 0;storage[used++]='\\'; }
                if(slashes&1u) { if(used+1u>=capacity)return 0;storage[used++]='"';++p; }
                else if(quoted && p[1]=='"') { if(used+1u>=capacity)return 0;storage[used++]='"';p+=2; }
                else { quoted=!quoted; ++p; }
            } else {
                for(j=0u;j<slashes;++j) { if(used+1u>=capacity)return 0;storage[used++]='\\'; }
                if(!*p || (!quoted && (*p==' ' || *p=='\t'))) break;
                if(used+1u>=capacity)return 0;
                storage[used++]=*p++;
            }
        }
        if(quoted || used>=capacity) return 0;
        storage[used++]=0;
    }
    argv[count]=NULL; *argc=count; return count!=0u;
}

static int win_child_security(xxemul_windows *process, uint64_t pointer, uint32_t *inherit)
{
    uint8_t width=win_word_size(process->emulator);
    uint64_t length,descriptor,value;
    *inherit=0u;
    if(!pointer)return 1;
    if(!win_load(process,pointer,4u,&length) || length!=(width==8u?24u:12u) ||
       !win_load(process,pointer+(width==8u?8u:4u),width,&descriptor) ||
       !win_load(process,pointer+(width==8u?16u:8u),4u,&value)) { process->last_error=87u;return 0; }
    if(descriptor) { process->last_error=50u;return 0; }
    *inherit=value!=0u;return 1;
}

/* A child starts before it knows the mounted drives and the private journal
 * of its parent. With them its own path can lie on another drive. */
static int win_child_program_path(xxemul_windows *child)
{
    char before[sizeof(child->guest_program_path)];
    const uint8_t width = win_word_size(child->emulator);
    const uint64_t params = child->runtime_base + 0x4000u;
    size_t length;
    uint64_t text;
    memcpy(before, child->guest_program_path, sizeof(before));
    if (!win_set_guest_program_path(child)) return 0;
    if (!strcmp(before, child->guest_program_path)) return 1;
    length = win_path_to_utf16(child->guest_program_path, NULL, 0u);
    return length != SIZE_MAX && length < 1024u && win_load(child, params + (width == 8u ? 0x68u : 0x3cu), width, &text) &&
           win_write_path(child, text, child->guest_program_path, 1024u, 1) &&
           win_store(child, params + (width == 8u ? 0x60u : 0x38u), 2u, length * 2u) &&
           win_store(child, params + (width == 8u ? 0x62u : 0x3au), 2u, (length + 1u) * 2u) && win_loader_lists(child);
}

static int win_child_environment(xxemul_windows *parent, xxemul_windows *child, uint64_t source, int wide)
{
    char block[WIN_ENV_MAX_BYTES];size_t used=0u,entries=0u;
    if(!source) {
        memcpy(child->environment_data,parent->environment_data,parent->environment_size);
        child->environment_size=parent->environment_size;
        return win_sync_environment(child);
    }
    for(;;) {
        char entry[WIN_ENV_MAX_BYTES];size_t length,units;
        if(!win_environment_text(parent,source,wide,entry,sizeof(entry))) return 0;
        length=strlen(entry);
        if(!length) { if(!used)block[used++]=0;block[used++]=0;break; }
        if(!strchr(entry,'=') || entry[0]=='=' || ++entries>WIN_ENV_MAX_ENTRIES ||
           length+2u>sizeof(block)-used) { parent->last_error=87u;return 0; }
        memcpy(block+used,entry,length+1u);used+=length+1u;
        units=wide?win_path_to_utf16(entry,NULL,0u):win_path_to_ansi(entry,NULL,0u);
        if(units==SIZE_MAX || source>UINT64_MAX-(units+1u)*(wide?2u:1u)) { parent->last_error=998u;return 0; }
        source+=(units+1u)*(wide?2u:1u);
    }
    memcpy(child->environment_data,block,used);child->environment_size=used;
    return win_sync_environment(child);
}

static int win_child_program(xxemul_windows *process, const char *application, char *host, size_t capacity)
{
    char candidate[1024],directory[1024];const char *at;size_t length;
    if(!application || !*application || !win_copy(candidate,sizeof(candidate),application)) return 0;
    length=strlen(candidate);
    at=strrchr(candidate,'\\');if(!at)at=strrchr(candidate,'/');if(!at)at=candidate;
    if(!strchr(at,'.')) { if(length+5u>sizeof(candidate))return 0;memcpy(candidate+length,".exe",5u); }
    /* Search the executable's directory, then the guest CWD.
     * Guest system directories and PATH search are not modeled. */
    if(!strpbrk(candidate,"/\\:")) {
        const char *last=process->program_path;
        for(at=last;*at;++at)if(*at=='/'||*at=='\\')last=at;
        length=(size_t)(last-process->program_path);
        if(length && length+strlen(candidate)+2u<=sizeof(directory)) {
            memcpy(directory,process->program_path,length);directory[length]='/';strcpy(directory+length+1u,candidate);
            if(win_guest_path(process,directory,host,capacity) && win_host_file_exists(host))return 1;
        }
    }
    if(win_guest_path(process,candidate,host,capacity) && win_host_file_exists(host))return 1;
    return 0;
}

typedef struct win_command_start {
    const char *application, *line;
    uint64_t handles[3];
} win_command_start;

/* legacy is WinExec. A CRT command comes with legacy and start, without arg,
 * and gets the handle of the process as the result. */
static int win_attribute_find(xxemul_windows *process, uint64_t list, uint64_t attribute, uint64_t *value, uint64_t *size);
static int win_attribute_allows_handle(xxemul_windows *process, uint64_t list, uint64_t handle);

static xxemul_status win_start_guest_process(xxemul_windows *process, const uint64_t *arg, int wide, int legacy,
                                             const win_command_start *start, uint64_t *result)
{
    char command[2048],application[1024],storage[2048],host[2048],cwd[1024];
    const char *argv[128];size_t argc=0u,slot,process_slot,thread_slot,i;
    uint8_t width=win_word_size(process->emulator);uint32_t process_inherit=0u,thread_inherit=0u;
    uint64_t startup_size,startup_flags=1u,value,flags=legacy?0u:(uint32_t)arg[5];
    uint64_t startup_handles[3]={process->standard_handles[0],process->standard_handles[1],process->standard_handles[2]},inherited_handles[3];
    uint16_t startup_show=0u;
    uint64_t attributes=0u; /* the process attribute list */
    xxemul *emulator=NULL;xxemul_windows *child_process;xxemul_status status;
    win_child_process *child;xxemul_image_format format=XXEMUL_IMAGE_PE32;
    *result=0u;
    if(process->emulator->arch!=XXEMUL_ARCH_X86 || process->process_depth>=4u) { process->last_error=50u;return XXEMUL_STATUS_OK; }
    if(start) {
        startup_flags=0x100u;
        memcpy(startup_handles,start->handles,sizeof(startup_handles));
    } else if(legacy) {
        startup_show=(uint16_t)arg[1];
    } else {
        if(!arg[9] || !win_memory_span(process,arg[9],width*2u+8u) || !arg[8] ||
           !win_load(process,arg[8],4u,&startup_size) || startup_size<(width==8u?104u:68u) ||
           !win_memory_span(process,arg[8],startup_size)) { process->last_error=998u;return XXEMUL_STATUS_OK; }
        /* The priority classes use the guest scheduler, and no guest sends control
         * events, so a process group of its own (0x200) changes nothing.
         * A child never inherits the error mode here, so CREATE_DEFAULT_ERROR_MODE changes nothing. */
        if((flags&0x80000u) && startup_size>=(width==8u?112u:72u) &&
           !win_load(process,arg[8]+(width==8u?104u:68u),width,&attributes)) { process->last_error=998u;return XXEMUL_STATUS_OK; }
        if((flags&~UINT64_C(0x0c08c7e4)) || win_attribute_find(process,attributes,UINT32_C(0x20000),&value,&startup_size)) { process->last_error=50u;return XXEMUL_STATUS_OK; }
        if(!win_child_security(process,arg[2],&process_inherit) || !win_child_security(process,arg[3],&thread_inherit))return XXEMUL_STATUS_OK;
        if(!win_load(process,arg[8]+(width==8u?60u:44u),4u,&startup_flags)) { process->last_error=998u;return XXEMUL_STATUS_OK; }
        if(startup_flags&~UINT64_C(0x101)) { process->last_error=50u;return XXEMUL_STATUS_OK; }
        if(startup_flags&1u) {
            (void)win_load(process,arg[8]+(width==8u?64u:48u),2u,&value);
            startup_show=(uint16_t)value;
        }
        if(startup_flags&0x100u) for(i=0u;i<3u;++i) {
            if(!win_load(process,arg[8]+(width==8u?80u:56u)+i*width,width,&startup_handles[i])) {
                process->last_error=998u;return XXEMUL_STATUS_OK;
            }
        }
    }
    command[0]=application[0]=0;
    value=start?0u:legacy?arg[0]:arg[1];
    if(start && (!win_copy(command,sizeof(command),start->line) || !win_copy(application,sizeof(application),start->application))) {
        process->last_error=206u;return XXEMUL_STATUS_OK;
    }
    if (value) {
        win_path_read read = win_guest_path_text(process,value,command,sizeof(command),wide);
        if (read != WIN_PATH_OK) { process->last_error = win_path_error(read, 206u); return XXEMUL_STATUS_OK; }
    }
    if (!legacy && arg[0]) {
        win_path_read read = win_guest_file_text(process,arg[0],application,sizeof(application),wide);
        if (read != WIN_PATH_OK) { process->last_error = win_path_error(read, 206u); return XXEMUL_STATUS_OK; }
    }
    if(!command[0]) {
        size_t length=0u;
        if(!application[0] || !win_append_quoted(command,sizeof(command),&length,application)) { process->last_error=87u;return XXEMUL_STATUS_OK; }
    }
    if(!win_child_arguments(command,storage,sizeof(storage),argv,&argc)) { process->last_error=87u;return XXEMUL_STATUS_OK; }
    if(!application[0] && !win_copy(application,sizeof(application),argv[0])) { process->last_error=206u;return XXEMUL_STATUS_OK; }
    int builtin_rundll32=0;
    if(!win_child_program(process,application,host,sizeof(host))) {
        char rundll32[48];
        (void)snprintf(rundll32,sizeof(rundll32),"%s\\rundll32.exe",win_system_directory(process));
        if(!win_rundll32_builtin_path(process,application) || !win_guest_path(process,rundll32,host,sizeof(host))) {
            process->last_error=2u;return XXEMUL_STATUS_OK;
        }
        builtin_rundll32=!win_host_file_exists(host);
    }
    if(!legacy && arg[7]) {
        win_path_read read = win_guest_path_text(process, arg[7], cwd, sizeof(cwd), wide);
        if (read != WIN_PATH_OK) { process->last_error = win_path_error(read, 206u); return XXEMUL_STATUS_OK; }
    } else if(!win_copy(cwd,sizeof(cwd),process->guest_directory)) { process->last_error=206u;return XXEMUL_STATUS_OK; }
    if(!builtin_rundll32) {
        uint8_t dos[64],header[26];uint32_t nt;
        xx_io_device *file=xxemul_host_file_open(host,"rb");
        if(!file) { process->last_error=2u;return XXEMUL_STATUS_OK; }
        if(xx_io_read(file,dos,sizeof(dos))!=(ssize_t)sizeof(dos) || dos[0]!='M'||dos[1]!='Z') {xx_io_close(file);process->last_error=193u;return XXEMUL_STATUS_OK;}
        nt=win_le32(dos+60u);
        if(nt>UINT32_C(0x100000) || xx_io_seek64(file,nt,SEEK_SET)!=0 ||
           xx_io_read(file,header,sizeof(header))!=(ssize_t)sizeof(header) || memcmp(header,"PE\0\0",4u) ||
           (win_le16(header+22u)&0x2000u) ||
           !((win_le16(header+4u)==0x14cu&&win_le16(header+24u)==0x10bu)||
             (win_le16(header+4u)==0x8664u&&win_le16(header+24u)==0x20bu))) {
            xx_io_close(file);process->last_error=193u;return XXEMUL_STATUS_OK;
        }
        format=win_le16(header+24u)==0x20bu?XXEMUL_IMAGE_PE64:XXEMUL_IMAGE_PE32;
        xx_io_close(file);
    }
    slot = WIN_MAX_CHILDREN;
    for (i = 0u; i < WIN_MAX_CHILDREN; ++i) {
        win_child_collect(process, i);
        if (!process->children[i].active && slot == WIN_MAX_CHILDREN) slot = i;
    }
    process_slot=thread_slot=WIN_MAX_HANDLES;
    if(!legacy || start) for(i=0u;i<WIN_MAX_HANDLES;++i)if(!process->handles[i].in_use) {if(process_slot==WIN_MAX_HANDLES)process_slot=i;else{thread_slot=i;break;}}
    if(slot==WIN_MAX_CHILDREN || ((!legacy || start) && thread_slot==WIN_MAX_HANDLES)) { process->last_error=4u;return XXEMUL_STATUS_OK; }
    if(!win_process_tree_prepare(process)) return XXEMUL_STATUS_OK;
    if(process->process_tree->processes>=8u || process->process_tree->next_id>UINT32_MAX-2u) {process->last_error=8u;return XXEMUL_STATUS_OK;}
    emulator=builtin_rundll32 ? win_rundll32_create_guest(command, argc>1u ? argv[1] : NULL, startup_flags&1u ? startup_show : 1u, &status) :
                               xxemul_create_image_file(format,host,&status);
    if(!emulator) {
        process->last_error=status==XXEMUL_STATUS_OUT_OF_MEMORY ? 8u :
                            builtin_rundll32 && status==XXEMUL_STATUS_INVALID_ARGUMENT ? 87u : 193u;
        return XXEMUL_STATUS_OK;
    }
    emulator->windows_analysis_profile=process->emulator->windows_analysis_profile;
    if(process->emulator->windows_native_dll_count){
        const char *selected[XXEMUL_WINDOWS_NATIVE_DLL_MAX_NAMES];size_t policy_index;
        for(policy_index=0u;policy_index<process->emulator->windows_native_dll_count;++policy_index)selected[policy_index]=process->emulator->windows_native_dlls[policy_index];
        status=xxemul_set_windows_native_dlls(emulator,selected,process->emulator->windows_native_dll_count);
        if(status!=XXEMUL_STATUS_OK){xxemul_destroy(emulator);process->last_error=120u;return XXEMUL_STATUS_OK;}
    }
    if(process->emulator->windows_default_actctx){
        status=xxemul_set_windows_activation_context(emulator,1);
        if(status!=XXEMUL_STATUS_OK){xxemul_destroy(emulator);process->last_error=50u;return XXEMUL_STATUS_OK;}
    }
    if(win_tree_memory(emulator)>UINT64_C(0x10000000)-process->process_tree->memory) {
        xxemul_destroy(emulator);process->last_error=8u;return XXEMUL_STATUS_OK;
    }
    if(process->emulator->windows_version && xxemul_windows_set_version(emulator,(xxemul_windows_version)process->emulator->windows_version)!=XXEMUL_STATUS_OK) {
        xxemul_destroy(emulator);process->last_error=193u;return XXEMUL_STATUS_OK;
    }
    emulator->windows_dep=process->emulator->windows_dep;
    status=xxemul_start_process(emulator,format,host,process->working_directory,(int)argc,argv);
    if(status!=XXEMUL_STATUS_OK) {xxemul_destroy(emulator);process->last_error=193u;return XXEMUL_STATUS_OK;}
    emulator->windows_guest_administrator=process->emulator->windows_guest_administrator;
    emulator->windows_native_amd64 = process->emulator->windows_native_amd64;
    emulator->windows_managed_limit = process->emulator->windows_managed_limit;
    child_process=emulator->windows;
    /* Guest path validation below must already resolve through the root
     * transaction; attaching only after CWD setup bypasses scratch redirection. */
    child_process->process_tree=process->process_tree;
    child_process->device_enabled=process->device_enabled;
    for(i=0u;i<26u;++i) if(process->drive_roots[i]) {
        size_t root_size=strlen(process->drive_roots[i])+1u;
        child_process->drive_roots[i]=malloc(root_size);
        if(!child_process->drive_roots[i]) {xxemul_destroy(emulator);process->last_error=8u;return XXEMUL_STATUS_OK;}
        memcpy(child_process->drive_roots[i],process->drive_roots[i],root_size);
    }
    if(!win_child_program_path(child_process)) {xxemul_destroy(emulator);process->last_error=8u;return XXEMUL_STATUS_OK;}
    child_process->startup_flags=(uint32_t)startup_flags;
    if(startup_flags&1u) child_process->startup_show=startup_show;
    (void)win_copy(child_process->guest_directory,sizeof(child_process->guest_directory),process->guest_directory);
    if(!win_set_guest_directory(child_process,cwd)) {
        uint32_t error=child_process->last_error;xxemul_destroy(emulator);process->last_error=error;return XXEMUL_STATUS_OK;
    }
    if(!win_child_environment(process,child_process,legacy?0u:arg[6],(flags&0x400u)!=0u)) {
        xxemul_destroy(emulator);return XXEMUL_STATUS_OK;
    }
    if(!win_set_startup_command_line(child_process,command)) {
        xxemul_destroy(emulator);process->last_error=8u;return XXEMUL_STATUS_OK;
    }
    {
        uint64_t cursor=child_process->runtime_base+WIN_CRT_STRINGS_OFFSET;
        for(i=0u;i<argc;++i) {
            if(!win_write_startup_argument(child_process,i,&cursor,argv[i])) {
                xxemul_destroy(emulator);process->last_error=8u;return XXEMUL_STATUS_OK;
            }
        }
    }
    for(i=0u;i<3u;++i) if(!win_attribute_allows_handle(process,attributes,startup_handles[i])) startup_handles[i]=0u;
    if(!win_pipe_inherit_standard(process,child_process,start!=NULL || (!legacy && arg[4]!=0u),(startup_flags&0x100u)!=0u,startup_handles,inherited_handles)) {
        win_pipe_release_process(child_process);xxemul_destroy(emulator);return XXEMUL_STATUS_OK;
    }
    for(i=0u;i<3u;++i) child_process->standard_handles[i]=inherited_handles[i];
    /* The child output callback forwards the underlying stdout/stderr
     * channels. Preserve their file/pipe classification through nesting.
     * Explicit guest pipe handles are resolved separately above. */
    memcpy(emulator->output_kind, process->emulator->output_kind, sizeof(emulator->output_kind));
    emulator->console_file = process->emulator->console_file;
    emulator->console_file_context = process->emulator->console_file_context;
    xxemul_set_output_callback(emulator,win_child_output,process);
    child=&process->children[slot];memset(child,0,sizeof(*child));
    process->children_started=1u;
    child->active=1u;child->emulator=emulator;child->suspended=(flags&4u)!=0u;
    child_process->threads[0].suspended=child->suspended;
    child->process_id=++process->process_tree->next_id;child->thread_id=++process->process_tree->next_id;
    child_process->process_tree=process->process_tree;child_process->process_depth=process->process_depth+1u;
    child_process->process_id=child->process_id;child_process->threads[0].id=child->thread_id;
    child_process->next_thread_id=child->thread_id;
    ++process->process_tree->processes;process->process_tree->memory+=win_tree_memory(emulator);
    child_process->parent_process_id = process->process_id;
    if (flags & 0x08000000u) { /* CREATE_NO_WINDOW: a console of its own */
        child_process->console_id = child->process_id;
        child_process->console_input_page = child_process->console_output_page = WIN_OEM_CODE_PAGE;
    } else {
        child_process->console_id = process->console_id;
        win_console_share(process, child_process);
    }
    child_process->job_id = process->job_id;
    (void)win_store(child_process,child_process->runtime_base+(win_word_size(emulator)==8u?0x40u:0x20u),win_word_size(emulator),child->process_id);
    (void)win_store(child_process,child_process->runtime_base+(win_word_size(emulator)==8u?0x48u:0x24u),win_word_size(emulator),child->thread_id);
    if(legacy && !start) {
        process->child_tick=1u;*result=33u;return XXEMUL_STATUS_OK;
    }
    for(i=0u;i<(start?1u:2u);++i) {
        size_t h=i?thread_slot:process_slot;win_handle *entry=&process->handles[h];
        memset(entry,0,sizeof(*entry));entry->in_use=1u;entry->references=1u;entry->root_slot=(uint16_t)h;
        entry->kind=i?WIN_HANDLE_THREAD:WIN_HANDLE_PROCESS;entry->child_slot=(uint16_t)(slot+1u);
        if(!i)entry->process_access=0x1fffffu;
        entry->flags=i?thread_inherit:process_inherit;
    }
    if(start) {
        process->child_tick=1u;*result=0x100u+process_slot;return XXEMUL_STATUS_OK;
    }
    (void)win_store(process,arg[9],width,0x100u+process_slot);
    (void)win_store(process,arg[9]+width,width,0x100u+thread_slot);
    (void)win_store(process,arg[9]+width*2u,4u,child->process_id);
    (void)win_store(process,arg[9]+width*2u+4u,4u,child->thread_id);
    process->child_tick=1u;*result=1u;return XXEMUL_STATUS_OK;
}

static xxemul_status win_exec(xxemul_windows *process, const uint64_t *arg, uint64_t *result)
{
    xxemul_status status=win_start_guest_process(process,arg,0,1,NULL,result);
    if(status==XXEMUL_STATUS_OK && !*result) {
        switch(process->last_error) {
        case 2u: case 3u: *result=process->last_error; break;
        case 193u: *result=11u; break;
        default: break;
        }
    }
    return status;
}

static size_t win_enumerate_guest_processes(const xxemul_windows *process, uint32_t *ids, size_t capacity)
{
    size_t i, count=0u;
    if(!process || !capacity) return 0u;
    if(!process->process_terminated) ids[count++]=process->process_id;
    for(i=0u;i<WIN_MAX_CHILDREN && count<capacity;++i) {
        const win_child_process *child=&process->children[i];
        if(child->active && child->emulator)
            count+=win_enumerate_guest_processes(child->emulator->windows,ids+count,capacity-count);
    }
    return count;
}

static xxemul_status win_enum_processes(xxemul_windows *process, const uint64_t *arg, uint64_t *result)
{
    uint32_t ids[WIN_MAX_CHILDREN];
    size_t i, count=(uint32_t)arg[1]/4u;
    const xxemul_windows *root=process->process_tree?process->process_tree->root:process;
    if(count>WIN_MAX_CHILDREN) count=WIN_MAX_CHILDREN;
    count=win_enumerate_guest_processes(root,ids,count);
    if(!arg[2] || !win_memory_span(process,arg[2],4u) ||
       (count && (!arg[0] || !win_memory_span(process,arg[0],count*4u)))) {
        process->last_error=998u;
        *result=0u;
        return XXEMUL_STATUS_OK;
    }
    for(i=0u;i<count;++i) (void)win_store(process,arg[0]+i*4u,4u,ids[i]);
    (void)win_store(process,arg[2],4u,count*4u);
    *result=1u;
    return XXEMUL_STATUS_OK;
}

static xxemul_windows *win_process_by_handle(xxemul_windows *process, uint64_t handle)
{
    uint8_t width=win_word_size(process->emulator);
    win_handle *entry=win_handle_at(process,handle);
    win_child_process *child=win_child_at(process,entry);
    xxemul_windows *target=win_is_current_process_handle(process,handle,width)?process:
                           child && entry->kind==WIN_HANDLE_PROCESS?child->emulator->windows:NULL;
    if(!target) {
        process->last_error=6u;
        return NULL;
    }
    return target;
}

static xxemul_windows *win_psapi_target(xxemul_windows *process, uint64_t handle, int limited)
{
    xxemul_windows *target = win_process_by_handle(process, handle);
    win_handle *entry = win_handle_at(process, handle);
    uint8_t width = win_word_size(process->emulator);
    if (!target) return NULL;
    if(entry && !(entry->process_access&0x12000000u) && (entry->process_access&0x410u)!=0x410u &&
       !(limited && (entry->process_access&0x1400u))) {
        process->last_error=5u;
        return NULL;
    }
    if(!limited && width<win_word_size(target->emulator)) {
        process->last_error=299u;
        return NULL;
    }
    return target;
}

static xxemul_status win_enum_process_modules(xxemul_windows *process, const uint64_t *arg, uint64_t *result)
{
    xxemul_windows *target=win_psapi_target(process,arg[0],0);
    if(!target) return XXEMUL_STATUS_OK;
    uint8_t width=win_word_size(process->emulator);
    uint64_t modules[WIN_MAX_MODULES+1u];
    size_t i, count=0u, capacity=(uint32_t)arg[2]/width;
    if(target->image_base) modules[count++]=target->image_base;
    for(i=0u;i<target->module_count;++i) {
        win_module *module=&target->modules[i];
        if(module->live && !module->primary && !module->data_only) modules[count++]=module->base;
    }
    if(capacity>count) capacity=count;
    if(!arg[3] || !win_memory_span(process,arg[3],4u) ||
       (capacity && (!arg[1] || !win_memory_span(process,arg[1],capacity*width)))) {
        process->last_error=998u;
        return XXEMUL_STATUS_OK;
    }
    for(i=0u;i<capacity;++i) (void)win_store(process,arg[1]+i*width,width,modules[i]);
    (void)win_store(process,arg[3],4u,count*width);
    *result=1u;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_process_module_name(xxemul_windows *process, const uint64_t *arg, int basename,
                                             int wide, uint64_t *result)
{
    xxemul_windows *target=win_psapi_target(process,arg[0],!basename && !arg[1]);
    char path[2048];
    const char *name=path;
    size_t capacity=(uint32_t)arg[3];
    if(!target) return XXEMUL_STATUS_OK;
    if(!arg[1] || arg[1]==target->image_base) {
        if(!win_copy(path,sizeof(path),target->guest_program_path)) return XXEMUL_STATUS_OK;
    } else {
        win_module *module=win_dll_at(target,arg[1]);
        if(!module || module->data_only || !win_loader_module_path(target,module,path,sizeof(path))) {
            process->last_error=6u;
            return XXEMUL_STATUS_OK;
        }
    }
    if(basename) {
        const char *separator=strrchr(path,'\\');
        if(separator) name=separator+1u;
    }
    if(!capacity) {
        process->last_error=122u;
        return XXEMUL_STATUS_OK;
    }
    size_t length=win_write_truncated_path(process,arg[2],name,capacity,wide);
    if(length==SIZE_MAX) {
        process->last_error=998u;
        return XXEMUL_STATUS_OK;
    }
    *result=length<capacity?length:capacity-1u;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_process_job(xxemul_windows *p, const uint64_t *arg, int assign, uint64_t *result)
{
    uint64_t handle = arg[assign ? 1 : 0], job = arg[assign ? 0 : 1];
    win_handle *entry = win_handle_at(p, job);
    xxemul_windows *target = assign ? win_process_by_handle(p, handle) : win_psapi_target(p, handle, 1);
    if (!target) return XXEMUL_STATUS_OK;
    if ((assign || job) && (!entry || entry->kind != WIN_HANDLE_JOB)) {
        p->last_error = 6u;
        return XXEMUL_STATUS_OK;
    }
    uint64_t id = entry ? ((uint64_t)p->process_id << 32u) | entry->object_id : 0u;
    if (assign) {
        win_handle *process = win_handle_at(p, handle);
        /* PROCESS_SET_QUOTA | PROCESS_TERMINATE, or a full-access handle. */
        if (target->process_terminated || target->job_id ||
            (process && !(process->process_access & 0x12000000u) && (process->process_access & 0x101u) != 0x101u)) {
            p->last_error = 5u;
            return XXEMUL_STATUS_OK;
        }
        target->job_id = id;
    } else if (!win_store(p, arg[2], 4u, id ? id == target->job_id : target->job_id != 0u)) {
        p->last_error = 998u;
        return XXEMUL_STATUS_OK;
    }
    *result = 1u;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_process_image_name(xxemul_windows *p, const uint64_t *arg, int wide, uint64_t *result)
{
    xxemul_windows *target = win_psapi_target(p, arg[0], 1);
    if (!target) return XXEMUL_STATUS_OK;
    uint64_t capacity;
    const char *path = target->guest_program_path;
    char native[sizeof(target->guest_program_path) + 32u];
    if ((uint32_t)arg[1] > 1u) { p->last_error = 87u; return XXEMUL_STATUS_OK; }
    if (!win_load(p, arg[3], 4u, &capacity)) { p->last_error = 998u; return XXEMUL_STATUS_OK; }
    if ((uint32_t)arg[1] && path[0] && path[1] == ':') {
        unsigned drive = (unsigned)(toupper((unsigned char)path[0]) - 'A');
        snprintf(native, sizeof(native), "\\Device\\HarddiskVolume%u%s", drive + 1u, path + 2u);
        path = native;
    }
    size_t units = wide ? win_path_to_utf16(path, NULL, 0u) : win_path_to_ansi(path, NULL, 0u);
    if (units >= capacity) { p->last_error = 122u; return XXEMUL_STATUS_OK; }
    if (!win_write_path(p, arg[2], path, units + 1u, wide) || !win_store(p, arg[3], 4u, units)) {
        p->last_error = 998u;
        return XXEMUL_STATUS_OK;
    }
    *result = 1u;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_process_times(xxemul_windows *p, const uint64_t *arg, uint64_t *result)
{
    xxemul_windows *target = win_psapi_target(p, arg[0], 1);
    if (!target) return XXEMUL_STATUS_OK;
    /* This model has a single guest instruction clock and no guest kernel execution. */
    uint64_t times[] = {target->created_filetime, target->exited_filetime, 0u, target->tick_clock * 10u};
    for (size_t i = 0; i < 4u; ++i) {
        if (!win_store(p, arg[i + 1u], 8u, times[i])) { p->last_error = 998u; return XXEMUL_STATUS_OK; }
    }
    *result = 1u;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_process_memory_info(xxemul_windows *p, const uint64_t *arg, uint64_t *result)
{
    xxemul_windows *target = win_psapi_target(p, arg[0], 1);
    if (!target) return XXEMUL_STATUS_OK;
    uint8_t width = win_word_size(p->emulator);
    uint32_t size = 8u + width * ((uint32_t)arg[2] >= 8u + 9u * width ? 9u : 8u);
    if ((uint32_t)arg[2] < size) { p->last_error = 122u; return XXEMUL_STATUS_OK; }
    if (!win_memory_span(p, arg[1], size)) { p->last_error = 998u; return XXEMUL_STATUS_OK; }
    /* Treat committed guest pages as resident, keeping observed peaks for each process. */
    uint64_t working = 0u, private_bytes = 0u;
    for (size_t i = 0; i < target->memory_page_count; ++i) {
        const win_memory_page *page = &target->memory_pages[i];
        if (page->state != 0x1000u) continue;
        working += 4096u;
        if (page->type == 0x20000u) private_bytes += 4096u;
    }
    if (working > target->peak_working_set) target->peak_working_set = working;
    if (private_bytes > target->peak_private_bytes) target->peak_private_bytes = private_bytes;
    uint64_t counters[] = {target->peak_working_set, working, 0u, 0u, 0u, 0u,
                           private_bytes, target->peak_private_bytes, private_bytes};
    if (!win_store(p, arg[1], 4u, size) || !win_store(p, arg[1] + 4u, 4u, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    for (uint32_t offset = 8u; offset < size; offset += width) {
        if (!win_store(p, arg[1] + offset, width, counters[(offset - 8u) / width])) return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    *result = 1u;
    return XXEMUL_STATUS_OK;
}
