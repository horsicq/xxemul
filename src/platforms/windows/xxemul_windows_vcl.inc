static win_object_origin win_object_desktop_position(xxemul_windows *process, win_gui_object *object);

/* Reserve an HWND outside the guest window object slots for the screen surface. */
#define WIN_DESKTOP_HWND (UINT64_C(0x10000) + WIN_GUI_OBJECTS)

static uint64_t win_vcl_get_dc(xxemul_windows *process, uint64_t window, int whole_window)
{
    uint64_t *retained_handle = NULL;
    uint16_t class_atom = 0u;
    if (window == WIN_DESKTOP_HWND) window = 0u;
    win_gui_object *object = win_hwnd_at(process, window);
    if (window && !object) {
        process->last_error = 1400u;
        return 0u;
    }
    /* GetWindowDC always acquires a common DC. Only client DCs are retained. */
    if (object && !whole_window) {
        win_gui_class *window_class = win_gui_object_class(process, object);
        if (window_class && (window_class->style & 0x20u)) {
            retained_handle = &object->client_dc; /* CS_OWNDC */
        } else if (window_class && (window_class->style & 0x40u)) {
            retained_handle = &window_class->client_dc; /* CS_CLASSDC */
            class_atom = window_class->atom;
        }
    }
    if (retained_handle && *retained_handle) {
        win_gui_object *dc = win_gui_at(process, *retained_handle);
        if (dc->parent != window) win_gui_reset_dc_paint(dc);
        dc->parent = window;
        dc->owner_id = process->threads[process->thread_current].id;
        return *retained_handle;
    }
    uint64_t handle = win_gui_new(process, WIN_GUI_DC, window);
    win_gui_object *dc = win_gui_at(process, handle);
    if (!dc) {
        process->last_error = 8u;
        return 0u;
    }
    dc->owner_id = process->threads[process->thread_current].id;
    dc->icon[0] = 0xffffffu;
    dc->id = 2u;
    if (retained_handle) {
        dc->persistent_dc = 1u;
        dc->dc_class_atom = class_atom;
        *retained_handle = handle;
    }
    return handle;
}

static int win_vcl_release_dc(xxemul_windows *process, uint64_t window, uint64_t handle, int painting)
{
    win_gui_object *dc = win_gui_at(process, handle);
    if (window == WIN_DESKTOP_HWND) window = 0u;
    if (!dc || dc->kind != WIN_GUI_DC || dc->style || dc->owner_id != process->threads[process->thread_current].id) return 0;
    if (dc->persistent_dc) {
        if (painting) {
            if (dc->parent != window || !dc->user_data) return 0;
            win_gui_reset_dc_paint(dc);
        } else if (dc->dc_class_atom) {
            win_gui_object *object = win_hwnd_at(process, window);
            if (!object || object->class_ordinal != dc->dc_class_atom) return 0;
        } else if (dc->parent != window) return 0;
        return 1;
    }
    if (dc->parent != window || painting != (dc->user_data != 0u)) return 0;
    win_gui_release_dc(process, dc);
    return 1;
}

/* Window state/subclassing profile. Stored values are guest pointers; callback
 * execution uses the same asynchronous guest engine as creation/destruction. */
#include "xxemul_windows_window_tree.inc"
#include "xxemul_windows_accelerators.inc"

static int win_vcl_call(xxemul_windows *p,const char *name,const uint64_t *arg,uint64_t *result,xxemul_status *status)
{
    int set,ptr,wide=win_suffix(name,"W");
    uint8_t width=win_word_size(p->emulator);
    win_gui_object *o;
    size_t i;
    int32_t index;
    *status=XXEMUL_STATUS_OK;
    if (win_window_tree_call(p, name, arg, result, status)) return 1;
    if(win_equal(name,"IsWindow")){
        *result=arg[0] == WIN_DESKTOP_HWND || win_hwnd_at(p,arg[0])!=NULL;
        return 1;
    }
    if (win_equal(name, "CheckRadioButton")) {
        o = win_hwnd_at(p, arg[0]);
        if (!o || o->destroying) {
            p->last_error = 1400u;
            return 1;
        }
        int32_t first = (int32_t)arg[1], last = (int32_t)arg[2], selected = (int32_t)arg[3];
        uint32_t owner = p->threads[p->thread_current].id;
        for (size_t j = 0u; j < WIN_GUI_OBJECTS; ++j) {
            win_gui_object *child = &p->gui_objects[j];
            if (win_window_radio_member(p, arg[0], child, first, last) &&
                win_window_radio_callback(child) && child->owner_id != owner) {
                *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                return 1;
            }
        }
        win_window_frame *frame = win_window_request(p, arg[0], WIN_WINDOW_CHECK_RADIO_OPERATION);
        if (frame) {
            frame->radio_first = first;
            frame->radio_last = last;
            frame->radio_selected = selected;
            frame->radio_generation = p->gui_generation;
        }
        return 1;
    }
    int set_check = win_equal(name, "CheckDlgButton");
    int get_check = win_equal(name, "IsDlgButtonChecked");
    int send_check = (win_equal(name, "SendDlgItemMessageA") || win_equal(name, "SendDlgItemMessageW")) &&
        ((uint32_t)arg[2] == 0x00f0u || (uint32_t)arg[2] == 0x00f1u || (uint32_t)arg[2] == 0x00f5u);
    if (set_check || get_check || send_check) {
        uint64_t child = win_gui_child(p, arg[0], (uint32_t)arg[1]);
        uint32_t message = set_check ? 0x00f1u : get_check ? 0x00f0u : (uint32_t)arg[2];
        uint64_t check = set_check ? arg[2] : send_check ? arg[3] : 0u;
        o = win_hwnd_at(p, child);
        if (!o) {
            p->last_error = win_hwnd_at(p, arg[0]) ? 1421u : 1400u;
            return 1;
        }
        /* An ordinary stock button stores state directly. Let a subclass
         * receive its own message, just as it does through SendMessage. */
        if (o->procedure && (o->procedure != o->stock_procedure || message == 0x00f5u)) {
            if (p->emulator->arch != XXEMUL_ARCH_X86 || o->owner_id != p->threads[p->thread_current].id) {
                *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                return 1;
            }
            win_window_frame *frame = win_window_request(p, child, 3u);
            if (frame) {
                frame->message = message;
                frame->wparam = check;
                frame->lparam = send_check ? arg[4] : 0u;
                frame->fixed_result = frame->result = set_check;
            }
        } else {
            (void)win_window_button_message(o, message, check, result);
            if (set_check) *result = 1u;
        }
        return 1;
    }
    if (win_equal(name, "EnableWindow") || win_equal(name, "IsWindowEnabled")) {
        o = win_hwnd_at(p, arg[0]);
        if (!o || o->destroying) {
            p->last_error = 1400u;
            return 1;
        }
        int was_disabled = (o->style & 0x08000000u) != 0u;
        if (win_equal(name, "IsWindowEnabled")) {
            *result = !was_disabled;
            return 1;
        }
        int enable = (uint32_t)arg[1] != 0u;
        *result = was_disabled;
        if (enable && !was_disabled) return 1;

        if (o->procedure && p->emulator->arch == XXEMUL_ARCH_X86 &&
            o->owner_id == p->threads[p->thread_current].id) {
            win_window_frame *frame = win_window_request(p, arg[0], enable ? 3u : WIN_WINDOW_DISABLE_OPERATION);
            if (!frame) {
                *result = 0u;
                return 1;
            }
            frame->fixed_result = 1u;
            frame->result = *result;
            frame->message = enable ? 0x000au : 0x001fu; /* WM_ENABLE / WM_CANCELMODE */
            frame->wparam = enable;
            if (enable) o->style &= ~0x08000000u;
        } else {
            if (!enable && o->procedure) (void)win_window_post(p, arg[0], 0x001fu, 0u, 0u);
            if (enable) o->style &= ~0x08000000u;
            else win_window_disable_state(p, o);
            if (o->procedure && enable == was_disabled) (void)win_window_post(p, arg[0], 0x000au, enable, 0u);
        }
        return 1;
    }
    if (win_equal(name, "GetAncestor")) {
        o = win_hwnd_at(p, arg[0]);
        if (!o) {
            p->last_error = 1400u;
            return 1;
        }
        if ((uint32_t)arg[1] == 1u) { /* GA_PARENT */
            *result = (o->style & 0x40000000u) && o->parent ? o->parent : WIN_DESKTOP_HWND;
            return 1;
        }
        if ((uint32_t)arg[1] != 2u && (uint32_t)arg[1] != 3u) { /* GA_ROOT, GA_ROOTOWNER */
            p->last_error = 87u;
            return 1;
        }
        *result = arg[0];
        for (size_t depth = 0u; o->parent && depth < WIN_GUI_OBJECTS && ((uint32_t)arg[1] == 3u || (o->style & 0x40000000u)); ++depth) {
            win_gui_object *above = win_hwnd_at(p, o->parent);
            if (!above) break;
            *result = o->parent;
            o = above;
        }
        return 1;
    }
    if(win_equal(name,"GetParent")){
        o=win_hwnd_at(p,arg[0]);
        if(!o){
            p->last_error=1400u;
            return 1;
        }
        *result=o->parent;
        return 1;
    }
    if (win_equal(name, "GetWindowThreadProcessId")) {
        o = win_hwnd_at(p, arg[0]);
        if (!o) {
            p->last_error = 1400u;
            return 1;
        }
        if (arg[1] && !win_store(p, arg[1], 4u, p->process_id)) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        *result = o->owner_id;
        return 1;
    }
    if(win_equal(name,"MulDiv")){
        int64_t a=(int32_t)arg[0],b=(int32_t)arg[1],den=(int32_t)arg[2],product=a*b;
        uint64_t magnitude,divisor,rounded;
        int negative;
        if(!den){
            *result=UINT32_MAX;
            return 1;
        }
        negative=(product<0)!=(den<0);
        magnitude=(uint64_t)(product<0?-product:product);
        divisor=(uint64_t)(den<0?-den:den);
        rounded=magnitude/divisor;
        if(magnitude%divisor>=(divisor+1u)/2u)++rounded;
        if(rounded>(negative?UINT64_C(2147483648):UINT64_C(2147483647)))*result=UINT32_MAX;
        else *result=(uint32_t)(negative?-(int64_t)rounded:(int64_t)rounded);
        return 1;
    }
    if (win_equal(name, "ClientToScreen") || win_equal(name, "ScreenToClient")) {
        uint8_t point[8];
        o = win_hwnd_at(p, arg[0]);
        if (!o) {
            p->last_error = 1400u;
            return 1;
        }
        if (!win_read(p, arg[1], point, sizeof(point))) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        win_object_origin position = win_object_desktop_position(p, o);
        int direction = win_equal(name, "ClientToScreen") ? 1 : -1;
        int64_t x = (int32_t)win_le32(point) + position.x * direction;
        int64_t y = (int32_t)win_le32(point + 4u) + position.y * direction;
        if (x < INT32_MIN || x > INT32_MAX || y < INT32_MIN || y > INT32_MAX) {
            p->last_error = 87u;
            return 1;
        }
        win_put32(point, (uint32_t)x);
        win_put32(point + 4u, (uint32_t)y);
        if (!win_write(p, arg[1], point, sizeof(point))) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        *result = 1u;
        return 1;
    }
    if(win_equal(name,"GetWindowRect")||win_equal(name,"GetClientRect")){
        uint8_t rect[16];
        int64_t x=0,y=0,right,bottom;
        o=win_hwnd_at(p,arg[0]);
        if(!o){
            p->last_error=1400u;
            return 1;
        }
        if (win_equal(name, "GetWindowRect")) {
            win_object_origin position = win_object_desktop_position(p, o);
            x = position.x;
            y = position.y;
        }
        right=x+o->width;
        bottom=y+o->height;
        if(x<INT32_MIN||x>INT32_MAX||y<INT32_MIN||y>INT32_MAX||right<INT32_MIN||right>INT32_MAX||bottom<INT32_MIN||bottom>INT32_MAX){
            p->last_error=87u;
            return 1;
        }
        win_put32(rect,(uint32_t)x);
        win_put32(rect+4u,(uint32_t)y);
        win_put32(rect+8u,(uint32_t)right);
        win_put32(rect+12u,(uint32_t)bottom);
        if(!win_write(p,arg[1],rect,sizeof(rect))){
            *status=XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        *result=1;
        return 1;
    }
    if(win_equal(name,"IsWindowVisible")||win_equal(name,"IsWindowUnicode")||win_equal(name,"IsIconic")){
        o=win_hwnd_at(p,arg[0]);
        if(!o)return 1;
        if(win_equal(name,"IsWindowUnicode"))*result=o->wide;
        else if(win_equal(name,"IsIconic"))*result=(o->style&0x20000000u)!=0;
        else{
            win_gui_object *parent=o;
            unsigned depth=0;
            *result=1;
            while(parent){
                if(!parent->visible){
                    *result=0;
                    break;
                }
                if(!parent->parent)break;
                parent=win_hwnd_at(p,parent->parent);
                if(++depth>WIN_GUI_OBJECTS){
                    *result=0;
                    break;
                }
            }
        }
        return 1;
    }
    if((win_equal(name,"SystemParametersInfoA")||win_equal(name,"SystemParametersInfoW"))&&(uint32_t)arg[0]==0x30u){
        uint8_t rect[16]={
            0
        };
        if((uint32_t)arg[1]){
            p->last_error=87u;
            return 1;
        }
        win_put32(rect+8u,640u);
        win_put32(rect+12u,480u);
        if(!win_write(p,arg[2],rect,sizeof(rect))){
            *status=XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        *result=1;
        return 1;
    }
    if (win_equal(name, "MonitorFromRect")) {
        uint8_t rect[16];
        uint32_t flags = (uint32_t)arg[1];
        if (flags > 2u) {
            p->last_error = 87u;
            return 1;
        }
        if (!win_read(p, arg[0], rect, sizeof(rect))) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        int32_t left = (int32_t)win_le32(rect), top = (int32_t)win_le32(rect + 4u);
        int32_t right = (int32_t)win_le32(rect + 8u), bottom = (int32_t)win_le32(rect + 12u);
        if (flags || (left < right && top < bottom && left < 640 && top < 480 && right > 0 && bottom > 0))
            *result = UINT64_C(0x40000001);
        return 1;
    }
    if (win_equal(name, "MonitorFromPoint")) { /* (POINT, flags): a 64-bit register or two stack words */
        const int packed = win_word_size(p->emulator) == 8u;
        const int32_t x = (int32_t)(uint32_t)arg[0], y = packed ? (int32_t)(uint32_t)(arg[0] >> 32u) : (int32_t)(uint32_t)arg[1];
        const uint32_t flags = (uint32_t)arg[packed ? 1u : 2u];
        if (flags > 2u) p->last_error = 87u;
        else if (flags || (x >= 0 && y >= 0 && x < 640 && y < 480)) *result = UINT64_C(0x40000001);
        return 1;
    }
    if (win_equal(name, "GetMessageExtraInfo")) return 1; /* no input driver adds any */
    if(win_equal(name,"MonitorFromWindow")){
        o=win_hwnd_at(p,arg[0]);
        if((uint32_t)arg[1]>2u){
            p->last_error=87u;
            return 1;
        }
        if((o&&o->x<640&&o->y<480&&(int64_t)o->x+o->width>0&&(int64_t)o->y+o->height>0)||(uint32_t)arg[1])*result=UINT64_C(0x40000001);
        return 1;
    }
    if(win_equal(name,"GetMonitorInfoA")||win_equal(name,"GetMonitorInfoW")){
        uint64_t size;
        uint8_t info[104]={
            0
        };
        const char device[]="\\\\.\\DISPLAY1";
        unsigned expected=wide?104u:72u;
        if(arg[0]!=UINT64_C(0x40000001)){
            p->last_error=1461u;
            return 1;
        }
        if(!win_load(p,arg[1],4u,&size)){
            *status=XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        if(size!=40u&&size!=expected){
            p->last_error=87u;
            return 1;
        }
        win_put32(info,(uint32_t)size);
        win_put32(info+12u,640u);
        win_put32(info+16u,480u);
        win_put32(info+28u,640u);
        win_put32(info+32u,480u);
        win_put32(info+36u,1u);
        if(size!=40u)for(i=0;i<sizeof(device);i++)info[40u+i*(wide?2u:1u)]=(uint8_t)device[i];
        if(!win_write(p,arg[1],info,(size_t)size)){
            *status=XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        *result=1;
        return 1;
    }
    if(win_equal(name,"EnumDisplayMonitors")){
        uint8_t rect[16]={
            0
        };
        int32_t left=0,top=0,right=640,bottom=480;
        win_window_frame *f=NULL;
        uint64_t value;
        if(p->emulator->arch!=XXEMUL_ARCH_X86){
            *status=XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            return 1;
        }
        if(arg[0]){
            o=win_gui_at(p,arg[0]);
            if(!o||o->kind!=WIN_GUI_DC){
                p->last_error=6u;
                return 1;
            }
            /* DC clipping/coordinate transforms are not modeled. */*status=XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            return 1;
        }
        if(!arg[2]){
            p->last_error=87u;
            return 1;
        }
        if(arg[1]){
            int32_t bounds[4];
            for(i=0;i<4;i++){
                if(!win_load(p,arg[1]+i*4u,4u,&value)){
                    *status=XXEMUL_STATUS_ADDRESS_FAULT;
                    return 1;
                }
                bounds[i]=(int32_t)value;
            }
            if(bounds[0]>left)left=bounds[0];
            if(bounds[1]>top)top=bounds[1];
            if(bounds[2]<right)right=bounds[2];
            if(bounds[3]<bottom)bottom=bounds[3];
        }
        if(right<=left||bottom<=top){
            *result=1;
            return 1;
        }
        for(i=0;i<WIN_WINDOW_FRAMES;i++)if(!p->window_frames[i].active){
            f=&p->window_frames[i];
            break;
        }
        if(!f){
            p->last_error=8u;
            return 1;
        }
        memset(f,0,sizeof(*f));
        f->data=win_heap_alloc(p,sizeof(rect));
        if(!f->data){
            p->last_error=8u;
            return 1;
        }
        win_find_allocation(p,f->data)->heap_owner=UINT64_MAX;
        win_put32(rect,(uint32_t)left);
        win_put32(rect+4u,(uint32_t)top);
        win_put32(rect+8u,(uint32_t)right);
        win_put32(rect+12u,(uint32_t)bottom);
        if(!win_write(p,f->data,rect,sizeof(rect))){
            win_allocation_release(p, win_find_allocation(p, f->data));
            memset(f,0,sizeof(*f));
            *status=XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        f->active=1;
        f->operation=4;
        f->handle=UINT64_C(0x40000001);
        f->procedure=arg[2];
        f->message=arg[0];
        f->wparam=f->data;
        f->lparam=arg[3];
        f->owner_id=p->threads[p->thread_current].id;
        f->sequence=++p->window_sequence;
        p->window_pending=(unsigned)i+1u;
        return 1;
    }
    if(win_equal(name,"GetSystemMetrics")){
        /* Fixed96-DPI headless display:32px icons/16px small icons and17px
         * scrollbars/thumbs/arrows. These are configured profile dimensions,
         * not host measurements; no attached physical mouse is claimed. */
        switch((int32_t)arg[0]){
            case 0:case 78:*result=640u;
            break;
            case 1:case 79:*result=480u;
            break;
            case 76:case 77:*result=0u;
            break;
            case 0x4:*result=win_caption_size(p);
            break;
            case 15:*result=19u;
            break;
            case 32:case 33:*result=4u;
            break;
            case 45:case 46:*result=2u;
            break;
            case 51:*result=17u;
            break;
            case 92:*result=win_frame_size(p)-4u;
            break;
            case 0x5:case 0x6:*result=1u;
            break;
            case 0x7:case 0x8:*result=3u;
            break;
            case 11:case 12:case 0xd:case 0xe:*result=32u;
            break;
            case 49:case 50:*result=16u;
            break;
            case 2:case 3:case 9:case 10:case 20:case 21:*result=17u;
            break;
            case 19:case 75:*result=0u;
            break;
            /* No remote session, shutdown, remote control, slate mode or dock. */
            case 0x1000:case 0x2000:case 0x2001:case 0x2003:case 0x2004:*result=0u;
            break;
            /* SM_DBCSENABLED: this fixed en-US/ACP1252 User32 profile
             * does not provide DBCS text support. Preserve last_error. */
            case 0x2a:*result=0u;
            break;
            case 80:case 81:*result=1u;
            break;
            /* A valid-but-unmodeled SM_* index reads as zero rather than
             * aborting the guest (mPack 0.0.2 queries SM_CXMENUSIZE during
             * init); an index outside the System-metrics range is a genuine
             * gap and is surfaced as unsupported. */
            default:
                if ((uint32_t)(int32_t)arg[0] > 0x100u) { *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION; return 1; }
                *result=0u;
            break;
        }
        return 1;
    }
    if (win_equal(name, "GetDesktopWindow")) {
        *result = WIN_DESKTOP_HWND;
        return 1;
    }
    if (win_equal(name, "GetDC") || win_equal(name, "GetWindowDC")) {
        *result = win_vcl_get_dc(p, arg[0], win_equal(name, "GetWindowDC"));
        return 1;
    }
    if (win_equal(name, "ReleaseDC")) {
        *result = win_vcl_release_dc(p, arg[0], arg[1], 0);
        return 1;
    }
    if (win_equal(name, "BeginPaint")) {
        o = win_hwnd_at(p, arg[0]);
        if (!o) {
            p->last_error = 1400u;
            return 1;
        }
        uint64_t handle = win_vcl_get_dc(p, arg[0], 0);
        if (!handle) return 1;
        uint8_t paint[72] = {0};
        if (width == 8u) win_put64(paint, handle);
        else win_put32(paint, (uint32_t)handle);
        win_region_rect area = o->paint_pending ? o->paint_rect : (win_region_rect){0, 0, o->width, o->height};
        win_put32(paint + width, o->paint_erase);
        win_put32(paint + width + 4u, (uint32_t)area.left);
        win_put32(paint + width + 8u, (uint32_t)area.top);
        win_put32(paint + width + 12u, (uint32_t)area.right);
        win_put32(paint + width + 16u, (uint32_t)area.bottom);
        win_gui_object *dc = win_gui_at(p, handle);
        dc->user_data = 1u;
        dc->paint_pending = o->paint_pending;
        dc->paint_rect = area;
        if (!win_write(p, arg[1], paint, width == 8u ? 72u : 64u)) {
            (void)win_vcl_release_dc(p, arg[0], handle, 1);
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
        } else {
            win_window_validate_paint(p, o);
            *result = handle;
        }
        return 1;
    }
    if (win_equal(name, "EndPaint")) {
        uint64_t handle;
        if (!win_load(p, arg[1], width, &handle)) *status = XXEMUL_STATUS_ADDRESS_FAULT;
        else *result = win_vcl_release_dc(p, arg[0], handle, 1);
        return 1;
    }
    if(win_equal(name,"GetDeviceCaps")){
        o=win_gui_at(p,arg[0]);
        if(!o||o->kind!=WIN_GUI_DC||o->owner_id!=p->threads[p->thread_current].id){
            p->last_error=6u;
            return 1;
        }
        /* Fixed headless raster-display profile: 640x480, 32-bit RGB, 96dpi.
                         * No drawing or accelerated capability is advertised. */
        switch((int32_t)arg[1]){
            case 0:*result=0x300u;
            break;
            case 2:*result=1u;
            break;
            case 4:*result=169u;
            break;
            case 6:*result=127u;
            break;
            case 8:case 110:case 118:*result=640u;
            break;
            case 10:case 111:case 117:*result=480u;
            break;
            case 12:case 108:*result=32u;
            break;
            case 14:*result=1u;
            break;
            case 16:case 18:case 24:*result=UINT32_MAX;
            break;
            case 20:case 22:case 26:case 28:case 30:case 32:case 34:case 36:
            case 104:case 106:case 112:case 113:case 114:case 115:case 119:case 120:*result=0u;
            break;
            case 38:*result=1u;
            break;
            case 40:case 42:*result=36u;
            break;
            case 44:*result=51u;
            break;
            case 88:case 90:*result=96u;
            break;
            case 116:*result=60u;
            break;
            default:*status=XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            break;
        }
        return 1;
    }
    if(win_equal(name,"GetClassNameA")||win_equal(name,"GetClassNameW")){
        uint8_t output[512];const uint16_t *text;size_t length=0,copied;
        int32_t capacity=(int32_t)arg[2];
        o=win_hwnd_at(p,arg[0]);
        if(!o){p->last_error=1400u;return 1;}
        if(capacity<=0){p->last_error=87u;return 1;}
        text=o->class_name;
        if(!text[0]){p->last_error=1411u;return 1;}
        while(length<256u&&text[length])++length;
        if(length==256u){*status=XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;return 1;}
        copied=length<(size_t)capacity?length:(size_t)capacity-1u;
        for(i=0;i<copied;i++){
            if(wide)win_put16(output+i*2u,text[i]);else output[i]=win_reg_unansi(text[i]);
        }
        if(wide)win_put16(output+copied*2u,0u);else output[copied]=0u;
        if(!win_write(p,arg[1],output,(copied+1u)*(wide?2u:1u))){*status=XXEMUL_STATUS_ADDRESS_FAULT;return 1;}
        *result=copied;return 1;
    }
    if(win_equal(name,"SetPropA")||win_equal(name,"SetPropW")||win_equal(name,"GetPropA")||win_equal(name,"GetPropW")||win_equal(name,"RemovePropA")||win_equal(name,"RemovePropW")){
        uint16_t atom=0,s[256];
        uint32_t error=0;
        win_window_property *entry=NULL;
        size_t empty=WIN_WINDOW_PROPERTIES;
        int string=arg[1]>0xffffu,remove=win_prefix(name,"Remove");
        set=win_prefix(name,"Set");
        o=win_hwnd_at(p,arg[0]);
        if(!o){
            p->last_error=1400u;
            return 1;
        }
        if(string){
            error=win_reg_name(p,arg[1],wide,s,256u,0);
            if(!error&&!s[0])error=87u;
            if(error){
                p->last_error=error;
                return 1;
            }
            atom=win_atom_find_name(p,s);
        }
        else{
            atom=(uint16_t)arg[1];
            if(!atom){
                p->last_error=87u;
                return 1;
            }
        }
        if(o->properties)for(i=0;i<WIN_WINDOW_PROPERTIES;i++){
            win_window_property *e=&o->properties[i];
            if(e->active&&e->atom==atom)entry=e;
            else if(!e->active&&empty==WIN_WINDOW_PROPERTIES)empty=i;
        }
        if(!set){
            if(entry){
                *result=entry->data;
                if(remove){
                    if(entry->owns_atom)win_atom_delete(p,entry->atom);
                    memset(entry,0,sizeof(*entry));
                }
            }
            return 1;
        }
        if(!entry&&o->properties&&empty==WIN_WINDOW_PROPERTIES){
            p->last_error=8u;
            return 1;
        }
        if(!string&&!win_atom_live(p,atom)){
            p->last_error=6u;
            return 1;
        }
        if(!o->properties){
            o->properties=(win_window_property*)calloc(WIN_WINDOW_PROPERTIES,sizeof(*o->properties));
            if(!o->properties){
                p->last_error=8u;
                return 1;
            }
            empty=0;
        }
        if(string){
            atom=win_atom_add_name(p,s);
            if(!atom)return 1;
        }
        if(!entry)entry=&o->properties[empty];
        else if(entry->owns_atom)win_atom_delete(p,entry->atom);
        entry->active=1;
        entry->atom=atom;
        entry->data=width==4u?(uint32_t)arg[2]:arg[2];
        entry->owns_atom=(uint8_t)string;
        *result=1;
        return 1;
    }
    if(win_prefix(name,"GetWindowLong")||win_prefix(name,"SetWindowLong")){
        uint64_t old=0,value=arg[2];
        win_gui_class *c=NULL;
        set=win_prefix(name,"Set");
        ptr=strstr(name,"Ptr")!=NULL;
        uint8_t bytes=ptr?width:4u;
        o=win_hwnd_at(p,arg[0]);
        if(!o){
            p->last_error=1400u;
            return 1;
        }
        index=(int32_t)arg[1];
        c=win_gui_object_class(p,o);
        if(!ptr&&width==8u&&(index==-4||index==-6)){
            p->last_error=1413u;
            return 1;
        }
        if(index==-4)old=o->procedure;
        else if(index==-6)old=o->instance;
        else if(!set&&index==-8)old=o->parent; /* GWLP_HWNDPARENT */
        else if(index==-21)old=o->user_data;
        else if(index==-16)old=o->style;
        else if(index==-20)old=o->ex_style;
        else if(o->kind==WIN_GUI_DIALOG&&index==(int32_t)width){
            if(!ptr&&width==8u){p->last_error=1413u;return 1;}
            old=o->dialog_proc;
            if(set){
                if(!o->extra||!win_store(p,o->extra+width,bytes,value)){*status=XXEMUL_STATUS_ADDRESS_FAULT;return 1;}
                o->dialog_proc=bytes==4u?(uint32_t)value:value;
            }
            *result=old;return 1;
        }
        else if(index>=0&&o->extra&&
                (uint32_t)index<=(o->kind==WIN_GUI_DIALOG?64u:c?c->window_extra:0u)&&
                bytes<=(o->kind==WIN_GUI_DIALOG?64u:c?c->window_extra:0u)-(uint32_t)index){
            if(!win_load(p,o->extra+(uint32_t)index,bytes,&old)){
                *status=XXEMUL_STATUS_ADDRESS_FAULT;
                return 1;
            }
            if(set&&!win_store(p,o->extra+(uint32_t)index,bytes,value)){
                *status=XXEMUL_STATUS_ADDRESS_FAULT;
                return 1;
            }
            *result=old;
            return 1;
        }
        else{
            p->last_error=1413u;
            return 1;
        }
        if(set){
            if(bytes==4u)value=(uint32_t)value;
            if(index==-4)o->procedure=value;
            else if(index==-6)o->instance=value;
            else if(index==-21)o->user_data=value;
            else if(index==-16)o->style=(uint32_t)value;
            else o->ex_style=(uint32_t)value;
        }
        *result=bytes==4u?(uint32_t)old:old;
        return 1;
    }
    if(win_prefix(name,"GetClassLong")||win_prefix(name,"SetClassLong")){
        win_gui_class *c=NULL;
        uint64_t old;
        set=win_prefix(name,"Set");
        ptr=strstr(name,"Ptr")!=NULL;
        o=win_hwnd_at(p,arg[0]);
        if(!o){
            p->last_error=1400u;
            return 1;
        }
        c=win_gui_object_class(p,o);
        index=(int32_t)arg[1];
        if(index==-32){
            if(set)p->last_error=1413u;else *result=o->class_ordinal;
            return 1;
        }
        if(index==-26){
            old=c?c->style:o->class_style;
            if(set){
                if(c){
                    c->style=(uint32_t)arg[2];
                    for(i=0;i<WIN_GUI_OBJECTS;i++)if(p->gui_objects[i].active&&p->gui_objects[i].class_ordinal==c->atom)
                        p->gui_objects[i].class_style=c->style;
                }else{*status=XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;return 1;}
            }
            *result=(uint32_t)old;return 1;
        }
        if(!c){p->last_error=1411u;return 1;}
        if(index!=-14){
            p->last_error=1413u;
            return 1;
        }
        old=c->icon;
        if(set)c->icon=ptr&&width==8u?arg[2]:(uint32_t)arg[2];
        *result=ptr&&width==8u?old:(uint32_t)old;
        return 1;
    }
    if (win_accelerator_call(p, name, arg, result, status)) return 1;
    int timed = win_equal(name, "SendMessageTimeoutA") || win_equal(name, "SendMessageTimeoutW");
    if(timed||win_equal(name,"SendMessageA")||win_equal(name,"SendMessageW")){
        win_window_frame *f;
        o=win_hwnd_at(p,arg[0]);
        if (!o) {
            if (!timed) return 0;
            p->last_error = 1400u;
            return 1;
        }
        if (timed && arg[6] && !xxemul_windows_memory_access(p, arg[6], width, 1u, 0)) {
            p->last_error = 998u;
            return 1;
        }
        uint32_t sender = p->threads[p->thread_current].id;
        int cross_thread = o->owner_id != sender;
        if (p->emulator->arch != XXEMUL_ARCH_X86 ||
            (cross_thread && (!o->procedure || !win_window_can_receive_send(p, win_window_thread_slot(p, o->owner_id), arg[0])))) {
            if (timed && cross_thread) { p->last_error = 1460u; return 1; }
            *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            return 1;
        }
        /* The stock combo stores UTF-16 internally. Its entry point decodes
           and writes message buffers, so use the sender's encoding even if
           the control was created through the other API. Leave subclassed
           controls on their registered procedure. */
        uint64_t procedure = o->procedure;
        if (o->class_ordinal == 0x85u && procedure && procedure == o->stock_procedure && wide != o->wide) {
            procedure = win_resolve_entry(p, "user32.dll", wide ? "DefWindowProcW" : "DefWindowProcA", NULL);
            if (!procedure) { p->last_error = 8u; return 1; }
        }
        f=win_window_request(p,arg[0],3u);
        if(f){
            f->procedure = procedure;
            f->timed_send = (uint8_t)timed;
            f->send_output = timed ? arg[6] : 0u;
            f->message=(uint32_t)arg[1];
            f->wparam=arg[2];
            f->lparam=arg[3];
            if (cross_thread) {
                f->sender_id = sender;
                f->owner_id = o->owner_id;
                f->waiting_receiver = 1u;
            }
        }
        return 1;
    }
    if(win_equal(name,"CallWindowProcA")||win_equal(name,"CallWindowProcW")){
        win_window_frame *f;
        o=win_hwnd_at(p,arg[1]);
        if(!o){
            p->last_error=1400u;
            return 1;
        }
        if(p->emulator->arch!=XXEMUL_ARCH_X86){
            *status=XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            return 1;
        }
        f=win_window_request(p,arg[1],3u);
        if(f){
            f->procedure=arg[0];
            f->message=(uint32_t)arg[2];
            f->wparam=arg[3];
            f->lparam=arg[4];
        }
        return 1;
    }
    return 0;
}
