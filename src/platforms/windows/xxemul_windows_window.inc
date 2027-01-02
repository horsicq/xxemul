/* Bounded guest window lifecycle. Callbacks run through the normal instruction
 * engine; queued input never substitutes a branch or a callback result. */
static xxemul_status win_thread_yield(xxemul_windows *, xxemul_step_info *);
static win_gui_object *win_device_target(xxemul_windows *process);
static int win_device_contains(xxemul_windows *process, win_gui_object *root, win_gui_object *object);
static int win_dialog_contains(xxemul_windows *p, uint64_t root, uint64_t handle);
static void win_window_button_set_check(win_gui_object *button, uint64_t check);
#define WIN_WINDOW_DISABLE_OPERATION 9u
#define WIN_WINDOW_CHECK_RADIO_OPERATION 10u
#define WIN_WINDOW_ENUMERATE_OPERATION 11u
#define WIN_WINDOW_SHOW_OPERATION 12u
#define WIN_WINDOW_POSITION_HOOK_OPERATION 13u
#define WIN_WINDOW_SEND_WAIT_STATE 4u
#define WIN_WINDOW_DESTROY_OWNED_PHASE 4u
static uint64_t win_window_handle(xxemul_windows *p, const win_gui_object *o)
{ return UINT64_C(0x10000) + (uint64_t)(o - p->gui_objects); }
static win_gui_object *win_window_at(xxemul_windows *p, uint64_t h)
{ win_gui_object *o=win_gui_at(p,h); return o&&o->kind==WIN_GUI_WINDOW?o:NULL; }
static win_gui_object *win_hwnd_at(xxemul_windows *p, uint64_t h)
{
    win_gui_object *o=win_gui_at(p,h);
    return o&&(o->kind==WIN_GUI_WINDOW||o->kind==WIN_GUI_DIALOG||o->kind==WIN_GUI_CONTROL)?o:NULL;
}
static win_gui_object *win_window_frame_object(xxemul_windows *p,const win_window_frame *f)
{
    win_gui_object *o=win_hwnd_at(p,f->handle);
    return o&&o->generation==f->object_generation?o:NULL;
}
static win_window_frame *win_window_current(xxemul_windows *p)
{
    win_window_frame *f=NULL; size_t i; uint32_t id=p->threads[p->thread_current].id;
    for(i=0;i<WIN_WINDOW_FRAMES;i++)if(p->window_frames[i].active&&!p->window_frames[i].waiting_receiver&&p->window_frames[i].owner_id==id&&(!f||p->window_frames[i].sequence>f->sequence))f=&p->window_frames[i];
    return f;
}
static win_window_frame *win_window_request(xxemul_windows *p,uint64_t h,unsigned operation)
{
    size_t i; win_gui_object *o=win_hwnd_at(p,h); win_window_frame *f;
    if(!o&&(h||operation!=WIN_WINDOW_ENUMERATE_OPERATION))return NULL;
    if(p->window_sequence==UINT64_MAX){p->last_error=8u;return NULL;}
    for(i=0;i<WIN_WINDOW_FRAMES&&p->window_frames[i].active;i++){}
    if(i==WIN_WINDOW_FRAMES){p->last_error=8u;return NULL;}
    f=&p->window_frames[i];memset(f,0,sizeof(*f));f->active=1;f->operation=(uint8_t)operation;f->handle=h;
    if(o){f->procedure=o->procedure;f->object_generation=o->generation;}
    f->owner_id=p->threads[p->thread_current].id;f->sequence=++p->window_sequence;p->window_pending=(unsigned)i+1u;return f;
}
static void win_menu_release(xxemul_windows *p,uint64_t h,unsigned depth)
{
    win_gui_object *o=win_gui_at(p,h);unsigned i;if(!o||o->kind!=WIN_GUI_MENU||depth>WIN_GUI_OBJECTS)return;
    for(i=0;i<o->menu_count;i++)if(o->menu_items[i].flags&0x10u)win_menu_release(p,o->menu_items[i].id,depth+1u);
    free(o->menu_items);free(o->long_text);memset(o,0,sizeof(*o));
}
static void win_window_release(xxemul_windows *p,uint64_t h)
{
    win_gui_object *o=win_hwnd_at(p,h);win_allocation *a;size_t i;if(!o)return;
    if(o->menu)win_menu_release(p,o->menu,0u);
    if(o->system_menu)win_menu_release(p,o->system_menu,0u);
    if(o->canvas){win_gui_object *b=win_gui_at(p,o->canvas);if(b&&b->kind==WIN_GUI_BITMAP){win_allocation *a=win_find_allocation(p,b->resource);if(a)win_allocation_release(p, a);memset(b,0,sizeof(*b));}}
    if(o->window_region){win_gui_object *r=win_gui_at(p,o->window_region);if(r&&r->kind==WIN_GUI_REGION){free(r->region_rects);memset(r,0,sizeof(*r));}}
    a=win_find_allocation(p,o->extra);if(a)win_allocation_release(p, a);
    win_gui_class *window_class = win_gui_object_class(p, o);
    if (window_class && window_class->client_dc) {
        win_gui_object *dc = win_gui_at(p, window_class->client_dc);
        size_t sibling;
        for (sibling = 0; sibling < WIN_GUI_OBJECTS; ++sibling) {
            win_gui_object *candidate = win_hwnd_at(p, UINT64_C(0x10000) + sibling);
            if (candidate && candidate != o && candidate->class_ordinal == window_class->atom) break;
        }
        if (sibling == WIN_GUI_OBJECTS) {
            win_gui_release_dc(p, dc);
            window_class->client_dc = 0u;
        } else if (dc->parent == h) {
            dc->parent = 0u;
            win_gui_reset_dc_paint(dc);
        }
    }
    for (size_t dc = 0; dc < WIN_GUI_OBJECTS; ++dc) {
        win_gui_object *d = &p->gui_objects[dc];
        if (d->active && d->kind == WIN_GUI_DC && d->parent == h) win_gui_release_dc(p, d);
    }
    win_window_properties_release(p,o);
    win_listbox_release(o);
    free(o->tab_items);
    free(o->tree_view);
    memset(o,0,sizeof(*o));
    for(i=0;i<WIN_GUI_OBJECTS;i++){
        win_gui_object *font=&p->gui_objects[i];
        if(font->active&&font->kind==WIN_GUI_FONT&&font->parent==h)memset(font,0,sizeof(*font));
    }
    {size_t i=0;while(i<p->window_message_count){if(p->window_messages[i].handle==h){memmove(&p->window_messages[i],&p->window_messages[i+1u],(p->window_message_count-i-1u)*sizeof(p->window_messages[0]));--p->window_message_count;}else ++i;}}
}
/* CBT creation veto precedes all creation messages. Drop provisional descendants
 * and their host-owned resources without fabricating destroy notifications. */
static void win_window_discard_tree(xxemul_windows *p,uint64_t h,unsigned depth)
{
    size_t i;
    if(depth>WIN_GUI_OBJECTS)return;
    for(i=0;i<WIN_GUI_OBJECTS;i++){
        win_gui_object *o=&p->gui_objects[i];
        if(o->active&&(o->kind==WIN_GUI_WINDOW||o->kind==WIN_GUI_DIALOG||o->kind==WIN_GUI_CONTROL)&&o->parent==h)
            win_window_discard_tree(p,UINT64_C(0x10000)+i,depth+1u);
    }
    win_window_release(p,h);
}

enum {
    WIN_MESSAGE_COLS = 80, WIN_MESSAGE_ROWS = 25,
    WIN_MESSAGE_CELL_W = 8, WIN_MESSAGE_CELL_H = 19,
    WIN_MESSAGE_WIDTH = WIN_MESSAGE_COLS * WIN_MESSAGE_CELL_W,
    WIN_MESSAGE_HEIGHT = 480,
    WIN_MESSAGE_TEXT_TOP = (WIN_MESSAGE_HEIGHT - WIN_MESSAGE_ROWS * WIN_MESSAGE_CELL_H) / 2,
    WIN_MESSAGE_CLOSE = 255
};

static win_gui_object *win_message_box_root(xxemul_windows *p, const win_message_box *box)
{
    win_gui_object *root = win_hwnd_at(p, box->handle);
    return root && root->generation == box->generation ? root : NULL;
}

static win_gui_object *win_message_box_button(xxemul_windows *p, const win_message_box *box, unsigned index)
{
    uint64_t handle = index == WIN_MESSAGE_CLOSE ? box->close_button : index < box->count ? box->buttons[index] : 0;
    win_gui_object *button = win_hwnd_at(p, handle);
    return button && button->kind == WIN_GUI_CONTROL && button->parent == box->handle ? button : NULL;
}

static win_message_box *win_message_box_current(xxemul_windows *p)
{
    win_message_box *selected = NULL;
    for (unsigned i = 0; i < WIN_MAX_THREADS; ++i) {
        win_message_box *box = &p->message_boxes[i];
        if (box->handle && (!selected || box->sequence > selected->sequence) && win_message_box_root(p, box))
            selected = box;
    }
    return selected;
}

static int win_file_picker_accept(xxemul_windows *, win_message_box *);
static int win_file_picker_input(xxemul_windows *, win_message_box *, const xxemul_input_event *);
static void win_file_picker_paint(const struct win_file_picker *, uint8_t *, int, int);
static int win_file_picker_done(const win_message_box *);

static void win_message_box_discard(xxemul_windows *p, win_message_box *box)
{
    win_file_picker_destroy(box);
    if (win_message_box_root(p, box)) win_window_discard_tree(p, box->handle, 0u);
    memset(box, 0, sizeof(*box));
}

static unsigned win_message_box_cancel(xxemul_windows *p, const win_message_box *box)
{
    for (unsigned i = 0; i < box->count; ++i) {
        win_gui_object *button = win_message_box_button(p, box, i);
        if (button && (button->id == 2u || (box->count == 1u && button->id == 1u))) return i;
    }
    return box->count;
}

static int win_message_box_choose(xxemul_windows *p, win_message_box *box, unsigned index)
{
    if (!box || box->result || !win_message_box_root(p, box)) return 0;
    if (index == WIN_MESSAGE_CLOSE) {
        if (!win_message_box_button(p, box, index)) return 0;
        index = win_message_box_cancel(p, box);
    }
    win_gui_object *button = win_message_box_button(p, box, index);
    if (!button) return 0;
    if (box->picker && button->id == 1u && !win_file_picker_accept(p, box)) return 1;
    box->result = button->id;
    unsigned thread = (unsigned)(box - p->message_boxes);
    win_handle *event = win_handle_at(p, p->window_waits[thread].event);
    if (event) event->signaled = 1u;
    return 1;
}

static void win_message_box_label(uint16_t *out, const char *label)
{
    while (*label) *out++ = (uint8_t)*label++;
    *out = 0;
}

static int win_message_box_read(xxemul_windows *p, uint64_t address, int wide, uint16_t *text)
{
    uint8_t width = wide ? 2u : 1u;
    if (address) {
        for (size_t i = 0; i < 255u; ++i) {
            uint64_t value;
            if (address > UINT64_MAX - i * width || !win_load(p, address + i * width, width, &value)) return 0;
            if (!value) break;
            text[i] = wide ? (uint16_t)value : win_reg_ansi((uint8_t)value);
        }
    }
    return 1;
}

static xxemul_status win_message_box_begin(xxemul_windows *p, const uint64_t *arg, int wide)
{
    static const uint8_t ids[][3] = {{1}, {1, 2}, {3, 4, 5}, {6, 7, 2}, {6, 7}, {4, 2}, {2, 10, 11}};
    static const char *const labels[] = {
        [1]="OK", [2]="Cancel", [3]="Abort", [4]="Retry", [5]="Ignore", [6]="Yes", [7]="No", [10]="Try Again", [11]="Continue"
    };
    uint16_t caption[256] = {0}, message[256] = {0};
    unsigned type = (unsigned)arg[3] & 15u;
    win_message_box *box = &p->message_boxes[p->thread_current];
    win_window_wait *wait = &p->window_waits[p->thread_current];
    if (arg[0] && !win_hwnd_at(p, arg[0])) {
        p->last_error = 1400u;
        return XXEMUL_STATUS_OK;
    }
    if (type >= sizeof(ids) / sizeof(ids[0])) {
        p->last_error = 1004u;
        return XXEMUL_STATUS_OK;
    }
    if (!win_message_box_read(p, arg[1], wide, message) || !win_message_box_read(p, arg[2], wide, caption))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    if (!arg[2]) win_message_box_label(caption, "Error");
    if (box->handle || wait->active || p->window_sequence == UINT64_MAX) {
        p->last_error = 8u;
        return XXEMUL_STATUS_OK;
    }
    if (!wait->event) wait->event = win_create_sync(p, WIN_HANDLE_EVENT, 1u, 0u, 0u);
    if (!wait->event) {
        p->last_error = 8u;
        return XXEMUL_STATUS_OK;
    }

    uint64_t handle = win_gui_new(p, WIN_GUI_DIALOG, arg[0]);
    win_gui_object *root = win_hwnd_at(p, handle);
    if (!root) goto out_of_objects;
    box->handle = handle;
    box->generation = root->generation;
    box->sequence = ++p->window_sequence;
    box->flags = (uint32_t)arg[3];
    root->owner_id = p->threads[p->thread_current].id;
    root->style = 0x90c80000u;
    root->visible = 1u;
    root->wide = (uint8_t)wide;
    root->width = 480;
    root->height = 14 * WIN_MESSAGE_CELL_H;
    root->x = (WIN_MESSAGE_WIDTH - root->width) / 2;
    root->y = WIN_MESSAGE_TEXT_TOP + ((WIN_MESSAGE_ROWS - 14) / 2) * WIN_MESSAGE_CELL_H;
    memcpy(root->text, caption, sizeof(root->text));
    win_message_box_label(root->class_name, "#32770");

    box->body = win_gui_new(p, WIN_GUI_CONTROL, handle);
    win_gui_object *body = win_hwnd_at(p, box->body);
    if (!body) goto out_of_objects;
    body->owner_id = root->owner_id;
    body->id = UINT32_MAX;
    body->style = 0x50000000u;
    body->visible = 1u;
    body->wide = (uint8_t)wide;
    body->x = 16;
    body->y = 3 * WIN_MESSAGE_CELL_H;
    body->width = root->width - 32;
    body->height = 7 * WIN_MESSAGE_CELL_H;
    memcpy(body->text, message, sizeof(body->text));
    win_message_box_label(body->class_name, "Static");

    while (box->count < 3u && ids[type][box->count]) ++box->count;
    unsigned default_button = (box->flags >> 8u) & 3u;
    box->focus = (uint8_t)(default_button < box->count ? default_button : 0u);
    int32_t first = (root->width - (int32_t)box->count * 96 + 8) / 2;
    first -= first % WIN_MESSAGE_CELL_W;
    for (unsigned i = 0; i < box->count; ++i) {
        box->buttons[i] = win_gui_new(p, WIN_GUI_CONTROL, handle);
        win_gui_object *button = win_hwnd_at(p, box->buttons[i]);
        if (!button) goto out_of_objects;
        button->owner_id = root->owner_id;
        button->id = ids[type][i];
        button->style = 0x50010000u | (i == box->focus);
        button->visible = 1u;
        button->wide = (uint8_t)wide;
        button->x = first + (int32_t)i * 96;
        button->y = root->height - 3 * WIN_MESSAGE_CELL_H;
        button->width = 88;
        button->height = 2 * WIN_MESSAGE_CELL_H;
        win_message_box_label(button->class_name, "Button");
        win_message_box_label(button->text, labels[button->id]);
    }
    if (win_message_box_cancel(p, box) < box->count) {
        box->close_button = win_gui_new(p, WIN_GUI_CONTROL, handle);
        win_gui_object *close = win_message_box_button(p, box, WIN_MESSAGE_CLOSE);
        if (!close) goto out_of_objects;
        close->owner_id = root->owner_id;
        close->id = 0xf060u;
        close->style = 0x50000000u;
        close->visible = 1u;
        close->wide = (uint8_t)wide;
        close->x = root->width - 24;
        close->width = 16;
        close->height = WIN_MESSAGE_CELL_H;
        win_message_box_label(close->class_name, "Button");
        win_message_box_label(close->text, "Close");
    }
    box->pointer_x = box->pointer_y = -1;
    p->window_wait_pending = 1u;
    return XXEMUL_STATUS_OK;

out_of_objects:
    win_message_box_discard(p, box);
    p->last_error = 8u;
    return XXEMUL_STATUS_OK;
}

static int win_message_box_hit(xxemul_windows *p, const win_message_box *box)
{
    win_gui_object *root = win_message_box_root(p, box);
    int64_t x = (int64_t)box->pointer_x - root->x, y = (int64_t)box->pointer_y - root->y;
    for (unsigned i = 0; i < box->count; ++i) {
        const win_gui_object *button = win_message_box_button(p, box, i);
        if (button && x >= button->x && x < (int64_t)button->x + button->width &&
            y >= button->y && y < (int64_t)button->y + button->height) return (int)i + 1;
    }
    const win_gui_object *close = win_message_box_button(p, box, WIN_MESSAGE_CLOSE);
    if (close && x >= close->x && x < (int64_t)close->x + close->width &&
        y >= close->y && y < (int64_t)close->y + close->height) return WIN_MESSAGE_CLOSE;
    return 0;
}

static int win_message_box_input(xxemul_windows *p, const xxemul_input_event *event)
{
    win_message_box *box = win_message_box_current(p);
    if (!box) return 0;
    if (box->result || (box->picker && win_file_picker_input(p, box, event))) return 1;
    switch (event->type) {
    case XXEMUL_INPUT_RESET:
        box->pressed = 0;
        break;
    case XXEMUL_INPUT_POINTER_ABSOLUTE:
        box->pointer_x = event->x;
        box->pointer_y = event->y;
        break;
    case XXEMUL_INPUT_POINTER_BUTTON:
        if (event->button == 1u) {
            int hit = win_message_box_hit(p, box);
            if (event->pressed) {
                box->pressed = (uint8_t)hit;
                if (hit && hit != WIN_MESSAGE_CLOSE) box->focus = (uint8_t)(hit - 1);
            } else {
                int pressed = box->pressed;
                box->pressed = 0;
                if (hit && hit == pressed) {
                    unsigned index = hit == WIN_MESSAGE_CLOSE ? WIN_MESSAGE_CLOSE : (unsigned)(hit - 1);
                    (void)win_message_box_choose(p, box, index);
                }
            }
        }
        break;
    case XXEMUL_INPUT_KEY:
        if (event->pressed) {
            switch (event->key) {
            case 0x28: case 0x2c: case 0x58: /* Enter, Space, keypad Enter */
                (void)win_message_box_choose(p, box, box->focus);
                break;
            case 0x29: /* Escape */
                (void)win_message_box_choose(p, box, win_message_box_cancel(p, box));
                break;
            case 0x3d: /* Alt+F4 */
                if (event->modifiers & XXEMUL_MOD_ALT)
                    (void)win_message_box_choose(p, box, win_message_box_cancel(p, box));
                break;
            case 0x2b: /* Tab */
                box->focus = (uint8_t)((box->focus + ((event->modifiers & XXEMUL_MOD_SHIFT) ? box->count - 1u : 1u)) % box->count);
                break;
            case 0x4f: case 0x51: /* Right and Down */
                box->focus = (uint8_t)((box->focus + 1u) % box->count);
                break;
            case 0x50: case 0x52: /* Left and Up */
                box->focus = (uint8_t)((box->focus + box->count - 1u) % box->count);
                break;
            }
        }
        break;
    default:
        break;
    }
    return 1;
}

static void win_message_put(uint8_t *cells, int x, int y, uint8_t ch, uint8_t color)
{
    if ((unsigned)x < WIN_MESSAGE_COLS && (unsigned)y < WIN_MESSAGE_ROWS) {
        size_t index = ((size_t)y * WIN_MESSAGE_COLS + (unsigned)x) * 2u;
        cells[index] = ch;
        cells[index + 1u] = color;
    }
}

static void win_message_fill(uint8_t *cells, int x, int y, int width, int height, uint8_t color)
{
    int right = width > WIN_MESSAGE_COLS - x ? WIN_MESSAGE_COLS : x + width;
    int bottom = height > WIN_MESSAGE_ROWS - y ? WIN_MESSAGE_ROWS : y + height;
    for (int row = y < 0 ? 0 : y; row < bottom; ++row)
        for (int col = x < 0 ? 0 : x; col < right; ++col)
            win_message_put(cells, col, row, ' ', color);
}

static void win_message_line(uint8_t *cells, int x, int y, const uint16_t *text, size_t count, uint8_t color)
{
    for (size_t i = 0; i < count && text[i]; ++i) {
        uint16_t ch = text[i];
        win_message_put(cells, x + (int)i, y, ch >= 32u && ch < 127u ? (uint8_t)ch : '?', color);
    }
}

static void win_message_body(uint8_t *cells, int x, int y, int width, int height, const uint16_t *text, int right)
{
    if (width <= 0 || height <= 0) return;
    for (int row = 0; row < height && *text; ++row) {
        while (*text == ' ' || *text == '\t') ++text;
        size_t count = 0, space = 0;
        while (count < (size_t)width && text[count] && text[count] != '\r' && text[count] != '\n') {
            if (text[count] == ' ' || text[count] == '\t') space = count;
            ++count;
        }
        if (count == (size_t)width && space && text[count] && text[count] != ' ' && text[count] != '\r' && text[count] != '\n')
            count = space;
        int left = right ? x + width - (int)count : x;
        win_message_line(cells, left, y + row, text, count, 0x70u);
        text += count;
        if (*text == '\r') ++text;
        if (*text == '\n') ++text;
    }
}

#include "xxemul_windows_file_picker.inc"

static int win_file_picker_done(const win_message_box *box) { return box->picker->done; }

static xxemul_status win_message_box_publish(xxemul_windows *p, xxemul_devices *devices)
{
    win_message_box *box = win_message_box_current(p);
    if (!box) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    win_gui_object *root = win_message_box_root(p, box);
    uint8_t cells[WIN_MESSAGE_COLS * WIN_MESSAGE_ROWS * 2u];
    int x = root->x / WIN_MESSAGE_CELL_W, y = (int)(((int64_t)root->y - WIN_MESSAGE_TEXT_TOP) / WIN_MESSAGE_CELL_H);
    int width = root->width / WIN_MESSAGE_CELL_W, height = root->height / WIN_MESSAGE_CELL_H;
    if (width < 4 || height < 4) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    win_message_fill(cells, 0, 0, WIN_MESSAGE_COLS, WIN_MESSAGE_ROWS, 0x10u);
    win_message_fill(cells, x + 1, y + 1, width, height, 0x00u);
    win_message_fill(cells, x, y, width, height, 0x70u);
    win_message_fill(cells, x, y, width, 1, 0x1fu);
    size_t title_width = (size_t)(width - 4);
    if (title_width > sizeof(root->text) / sizeof(root->text[0])) title_width = sizeof(root->text) / sizeof(root->text[0]);
    win_message_line(cells, x + 1, y, root->text, title_width, 0x1fu);
    win_gui_object *close = win_message_box_button(p, box, WIN_MESSAGE_CLOSE);
    if (close) {
        int close_x = (int)(((int64_t)root->x + close->x) / WIN_MESSAGE_CELL_W);
        int close_y = (int)(((int64_t)root->y + close->y - WIN_MESSAGE_TEXT_TOP) / WIN_MESSAGE_CELL_H);
        uint8_t color = box->pressed == WIN_MESSAGE_CLOSE ? 0x4fu : 0x1fu;
        win_message_fill(cells, close_x, close_y, 2, 1, color);
        win_message_put(cells, close_x + 1, close_y, 'X', color);
    }

    win_gui_object *body = win_hwnd_at(p, box->body);
    if (box->picker) win_file_picker_paint(box->picker, cells, x, y);
    else if (body && body->parent == box->handle) {
        int body_x = (int)(((int64_t)root->x + body->x) / WIN_MESSAGE_CELL_W);
        int body_y = (int)(((int64_t)root->y + body->y - WIN_MESSAGE_TEXT_TOP) / WIN_MESSAGE_CELL_H);
        int body_w = body->width / WIN_MESSAGE_CELL_W, body_h = body->height / WIN_MESSAGE_CELL_H;
        unsigned icon = box->flags & 0xf0u;
        if (icon == 0x10u || icon == 0x20u || icon == 0x30u || icon == 0x40u) {
            win_message_put(cells, body_x, body_y, icon == 0x20u ? '?' : icon == 0x40u ? 'i' : '!', icon == 0x10u ? 0x7cu : 0x71u);
            body_x += 3;
            body_w -= 3;
        }
        win_message_body(cells, body_x, body_y, body_w, body_h, body->text, (box->flags & 0x80000u) != 0u);
    }
    for (unsigned i = 0; i < box->count; ++i) {
        win_gui_object *button = win_message_box_button(p, box, i);
        if (!button) continue;
        int button_x = (int)(((int64_t)root->x + button->x) / WIN_MESSAGE_CELL_W);
        int button_y = (int)(((int64_t)root->y + button->y - WIN_MESSAGE_TEXT_TOP) / WIN_MESSAGE_CELL_H);
        int button_w = button->width / WIN_MESSAGE_CELL_W, button_h = button->height / WIN_MESSAGE_CELL_H;
        if (button_w <= 0 || button_h <= 0) continue;
        uint8_t color = box->pressed == i + 1u ? 0x1eu : box->focus == i ? 0x1fu : 0x07u;
        size_t count = 0;
        while (count < (size_t)button_w && count < sizeof(button->text) / sizeof(button->text[0]) && button->text[count]) ++count;
        win_message_fill(cells, button_x, button_y, button_w, button_h, color);
        win_message_line(cells, button_x + (button_w - (int)count) / 2, button_y, button->text, count, color);
    }

    size_t count = WIN_MESSAGE_WIDTH * WIN_MESSAGE_HEIGHT;
    if (count > p->device_pixel_capacity) {
        uint32_t *pixels = realloc(p->device_pixels, count * sizeof(*pixels));
        if (!pixels) return XXEMUL_STATUS_OUT_OF_MEMORY;
        p->device_pixels = pixels;
        p->device_pixel_capacity = count;
    }
    xxemul_video_frame text = {
        .format = XXEMUL_VIDEO_TEXT_VGA, .width = WIN_MESSAGE_COLS, .height = WIN_MESSAGE_ROWS,
        .stride = WIN_MESSAGE_COLS * 2u, .pixels = cells
    };
    unsigned raster_width, raster_height;
    if (xxemul_video_frame_output_size(&text, &raster_width, &raster_height) != XXEMUL_STATUS_OK ||
        raster_width != WIN_MESSAGE_WIDTH || raster_height != WIN_MESSAGE_HEIGHT) return XXEMUL_STATUS_INVALID_ARGUMENT;
    xxemul_status status = xxemul_video_render_argb(&text, p->device_pixels, WIN_MESSAGE_WIDTH, NULL, NULL);
    if (status != XXEMUL_STATUS_OK) return status;
    xxemul_video_frame frame = {
        .format = XXEMUL_VIDEO_ARGB32, .width = WIN_MESSAGE_WIDTH, .height = WIN_MESSAGE_HEIGHT,
        .stride = WIN_MESSAGE_WIDTH * sizeof(uint32_t), .pixels = p->device_pixels
    };
    return xxemul_devices_publish_frame(devices, &frame);
}

/* Read/validate completely before committing host state. The immutable snapshot
 * is private metadata; a guest cannot change the admitted-field comparison. */
static xxemul_status win_window_cbt_apply(xxemul_windows *p,win_gui_object *o,uint64_t data,const uint8_t *initial,int wide)
{
    uint8_t cs[80],width=win_word_size(p->emulator);uint16_t *title=NULL;uint32_t title_length=0u;
    unsigned off=width==8u?32u:16u,name_off=width==8u?56u:36u,class_off=width==8u?64u:40u;
    uint64_t name;int32_t cx,cy;
    if(!win_read(p,data,cs,width==8u?80u:48u))return XXEMUL_STATUS_ADDRESS_FAULT;
    if(memcmp(cs+width,initial+width,3u*width)||
       memcmp(cs+off+16u,initial+off+16u,4u)||
       memcmp(cs+class_off,initial+class_off,width))return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    name=width==8u?win_le64(cs+name_off):win_le32(cs+name_off);
    if (name) {
        const xxemul_status read = win_gui_read_whole_text(p, name, wide, &title, &title_length);
        if (read != XXEMUL_STATUS_OK) return read == XXEMUL_STATUS_LIMIT_REACHED ? XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION : read;
    }
    cx=(int32_t)win_le32(cs+off+4u);cy=(int32_t)win_le32(cs+off);
    o->x=(int32_t)win_le32(cs+off+12u);o->y=(int32_t)win_le32(cs+off+8u);
    o->width=cx<0?0:cx;o->height=cy<0?0:cy;
    o->ex_style=win_le32(cs+(width==8u?72u:44u));
    {
        static const uint16_t nothing[1];
        const int stored = win_gui_store_text(o, title ? title : nothing, title_length);
        free(title);
        return stored ? XXEMUL_STATUS_OK : XXEMUL_STATUS_OUT_OF_MEMORY;
    }
}
static unsigned win_window_thread_slot(const xxemul_windows *p, uint32_t id)
{
    for (unsigned i = 0u; i < WIN_MAX_THREADS; ++i)
        if (p->threads[i].active && p->threads[i].id == id) return i;
    return WIN_MAX_THREADS;
}

static int win_window_can_receive_send(xxemul_windows *p, unsigned slot, uint64_t handle)
{
    if (slot >= WIN_MAX_THREADS) return 0;
    const win_thread_context *thread = &p->threads[slot];
    uint64_t ip = thread->cpu.ip;
    if (thread->suspended || (thread->blocked &&
        ip != p->runtime_base + WIN_DIALOG_WAIT_OFFSET && ip != p->runtime_base + WIN_WINDOW_WAIT_OFFSET)) return 0;
    const win_window_wait *wait = &p->window_waits[slot];
    if (wait->active && !wait->quit_pending) return 1;
    for (size_t i = 0u; i < WIN_GUI_DIALOGS; ++i) {
        const win_dialog_frame *dialog = &p->dialogs[i];
        if (dialog->active && !dialog->modeless && !dialog->ended && dialog->owner_id == thread->id &&
            win_dialog_contains(p, dialog->handle, handle)) return 1;
    }
    return 0;
}

static void win_window_complete_send(xxemul_windows *p, uint32_t sender_id, uint64_t result, uint32_t error)
{
    unsigned slot = win_window_thread_slot(p, sender_id);
    if (slot >= WIN_MAX_THREADS) return;
    win_thread_context *sender = &p->threads[slot];
    if (sender->blocked != WIN_WINDOW_SEND_WAIT_STATE) return;
    sender->cpu.gpr[XXEMUL_X86_RAX] = win_word_size(p->emulator) == 8u ? result : (uint32_t)result;
    if (error) sender->last_error = error;
    sender->blocked = 0u;
}

static xxemul_status win_window_invoke(xxemul_windows *, win_window_frame *, xxemul_step_info *);
static win_window_frame *win_window_next_deferred(xxemul_windows *, uint64_t, uint64_t *, xxemul_status *);

static xxemul_status win_window_finish_result(xxemul_windows *p,win_window_frame *f,uint64_t result,xxemul_step_info *info)
{
    xxemul_x86_state caller=f->caller;uint8_t width=win_word_size(p->emulator);
    uint32_t sender_id = f->sender_id;
    uint64_t deferred = f->deferred_position;
    xxemul_status status = XXEMUL_STATUS_OK;
    if (f->timed_send) {
        if (f->send_output && !win_store(p, f->send_output, width, result)) {
            result = 0u;
            p->last_error = 998u;
        } else result = 1u;
    }
    if(f->data){win_allocation *a=win_find_allocation(p,f->data);if(a)win_allocation_release(p, a);}
    memset(f,0,sizeof(*f));p->emulator->x86=caller;
    if (deferred) {
        win_window_frame *next = win_window_next_deferred(p, deferred, &result, &status);
        if (next) {
            p->window_pending = 0u;
            next->caller = caller;
            return win_window_invoke(p, next, info);
        }
    }
    (void)win_store(p,win_current_teb(p)+(width==8u?0x68u:0x34u),4u,p->last_error);
    if (sender_id) win_window_complete_send(p, sender_id, result, 0u);
    else p->emulator->x86.gpr[0]=width==8u?result:(uint32_t)result;
    if(info)info->next_address=caller.ip;
    return status;
}
static void win_window_message_wake(xxemul_windows *p, uint64_t window, uint32_t owner)
{
    for (size_t i = 0u; i < WIN_MAX_THREADS; ++i) {
        if (p->threads[i].id != owner) continue;
        ++p->window_waits[i].generation;
        win_handle *event = win_handle_at(p, p->window_waits[i].event);
        if (event) event->signaled = 1u;
    }
    win_dialog_signal_message(p, window);
}

static int win_window_post(xxemul_windows *p,uint64_t h,uint32_t msg,uint64_t wp,uint64_t lp)
{
    win_gui_object *o=h?win_hwnd_at(p,h):NULL;win_window_message *m;
    uint32_t owner=o?o->owner_id:p->threads[p->thread_current].id;
    if(h&&!o){p->last_error=1400u;return 0;}
    if(p->window_message_count==WIN_WINDOW_MESSAGES){p->last_error=1816u;return 0;}
    m=&p->window_messages[p->window_message_count++];m->handle=h;m->generation=o?o->generation:0u;m->message=msg;m->wparam=wp;m->lparam=lp;m->owner_id=owner;m->time=(uint32_t)p->scheduler_tick;m->paint_update=0u;
    win_window_message_wake(p, h, owner);
    return 1;
}

static int win_window_visible_client(xxemul_windows *p, win_gui_object *window)
{
    for (size_t depth = 0u; window && depth < WIN_GUI_OBJECTS; ++depth) {
        if (!window->visible || window->destroying) return 0;
        if (!(window->style & 0x40000000u)) return 1;
        window = win_hwnd_at(p, window->parent);
    }
    return 0;
}

static int win_window_invalidate(xxemul_windows *p, win_gui_object *window, const win_region_rect *rectangle, int erase)
{
    if (!win_window_visible_client(p, window)) return 1;
    win_region_rect dirty = rectangle ? *rectangle : (win_region_rect){0, 0, window->width, window->height};
    if (dirty.left < 0) dirty.left = 0;
    if (dirty.top < 0) dirty.top = 0;
    if (dirty.right > window->width) dirty.right = window->width;
    if (dirty.bottom > window->height) dirty.bottom = window->height;
    if (dirty.left >= dirty.right || dirty.top >= dirty.bottom) return 1;

    uint64_t handle = win_window_handle(p, window);
    size_t index;
    for (index = 0u; index < p->window_message_count; ++index) {
        const win_window_message *message = &p->window_messages[index];
        if (message->paint_update && message->handle == handle && message->generation == window->generation) break;
    }
    if (index == p->window_message_count) {
        if (!win_window_post(p, handle, 0x000fu, 0u, 0u)) return 0;
        p->window_messages[index].paint_update = 1u;
    } else win_window_message_wake(p, handle, window->owner_id);

    if (window->paint_pending) {
        if (window->paint_rect.left < dirty.left) dirty.left = window->paint_rect.left;
        if (window->paint_rect.top < dirty.top) dirty.top = window->paint_rect.top;
        if (window->paint_rect.right > dirty.right) dirty.right = window->paint_rect.right;
        if (window->paint_rect.bottom > dirty.bottom) dirty.bottom = window->paint_rect.bottom;
    }
    window->paint_rect = dirty;
    window->paint_pending = 1u;
    window->paint_erase |= (uint8_t)erase;
    return 1;
}

static void win_window_validate_paint(xxemul_windows *p, win_gui_object *window)
{
    uint64_t handle = win_window_handle(p, window);
    window->paint_pending = 0u;
    window->paint_erase = 0u;
    window->paint_rect = (win_region_rect){0};
    for (size_t i = 0u; i < p->window_message_count; ++i) {
        win_window_message *message = &p->window_messages[i];
        if (!message->paint_update || message->handle != handle || message->generation != window->generation) continue;
        memmove(message, message + 1u, (p->window_message_count - i - 1u) * sizeof(*message));
        --p->window_message_count;
        break;
    }
}

static uint64_t win_window_focus_handle(xxemul_windows *p)
{
    win_gui_object *object = win_hwnd_at(p, p->gui_input_focus);
    return object && !object->destroying && object->generation == p->gui_input_focus_generation &&
           object->owner_id == p->threads[p->thread_current].id ? p->gui_input_focus : 0u;
}

static uint64_t win_window_focus_root(xxemul_windows *p, uint64_t handle)
{
    for (size_t depth = 0u; handle && depth < WIN_GUI_OBJECTS; ++depth) {
        win_gui_object *object = win_hwnd_at(p, handle);
        if (!object) break;
        if (!(object->style & 0x40000000u)) return handle; /* WS_CHILD */
        handle = object->parent;
    }
    return 0u;
}

static win_gui_object *win_window_focus_edit(xxemul_windows *p, win_gui_object *object)
{
    static const uint16_t edit[] = {'E', 'd', 'i', 't', 0};
    if (!object || (object->class_ordinal != 0x81u &&
        (object->class_ordinal || !win_reg_name_equal(object->class_name, edit)))) return NULL;
    win_gui_object *parent = win_hwnd_at(p, object->parent);
    return parent && !parent->destroying ? object : NULL;
}

static int win_window_set_focus(xxemul_windows *p, uint64_t handle)
{
    uint64_t previous = win_window_focus_handle(p);
    win_gui_object *object = handle ? win_hwnd_at(p, handle) : NULL;
    if (handle && (!object || object->destroying || object->owner_id != p->threads[p->thread_current].id)) {
        p->last_error = 1400u;
        return 0;
    }
    if (object && (object->style & 0x08000000u)) { /* WS_DISABLED */
        p->last_error = 5u;
        return 0;
    }
    if (handle == previous) return 1;
    uint64_t old_root = win_window_focus_root(p, previous), new_root = win_window_focus_root(p, handle);
    int activate = new_root && new_root != old_root;
    win_gui_object *old_edit = win_window_focus_edit(p, win_hwnd_at(p, previous));
    win_gui_object *new_edit = win_window_focus_edit(p, object);
    size_t messages = (previous != 0u) + (handle != 0u) + (activate ? 1u + (old_root != 0u) : 0u) +
                      (old_edit != NULL) + (new_edit != NULL);
    if (messages > WIN_WINDOW_MESSAGES - p->window_message_count) {
        p->last_error = 1816u;
        return 0;
    }
    p->gui_input_focus = handle;
    p->gui_input_focus_generation = object ? object->generation : 0u;
    if (activate && old_root) (void)win_window_post(p, old_root, 0x0006u, 0u, new_root); /* WM_ACTIVATE / WA_INACTIVE */
    if (activate) (void)win_window_post(p, new_root, 0x0006u, 1u, old_root); /* WM_ACTIVATE / WA_ACTIVE */
    if (previous) (void)win_window_post(p, previous, 0x0008u, handle, 0u); /* WM_KILLFOCUS */
    if (old_edit) (void)win_window_post(p, old_edit->parent, 0x0111u, 0x02000000u | (old_edit->id & 0xffffu), previous); /* EN_KILLFOCUS */
    if (handle) (void)win_window_post(p, handle, 0x0007u, previous, 0u); /* WM_SETFOCUS */
    if (new_edit) (void)win_window_post(p, new_edit->parent, 0x0111u, 0x01000000u | (new_edit->id & 0xffffu), handle); /* EN_SETFOCUS */
    return 1;
}

static void win_window_disable_state(xxemul_windows *p, win_gui_object *window)
{
    window->style |= 0x08000000u; /* WS_DISABLED */
    win_gui_object *focused = win_hwnd_at(p, win_window_focus_handle(p));
    if (win_device_contains(p, window, focused)) (void)win_window_set_focus(p, 0u);
    win_gui_object *captured = win_hwnd_at(p, p->gui_pressed_control);
    if (captured && captured->generation == p->gui_pressed_generation &&
        win_device_contains(p, window, captured)) p->gui_pressed_control = 0u;
}

static int win_window_show_activates(uint32_t command)
{
    return command == 1u || command == 3u || command == 5u || command == 9u || command == 10u;
}

static int win_window_show_needs_activation(xxemul_windows *process, uint64_t handle, const win_gui_object *window, uint32_t command)
{
    return window->width > 0 && window->height > 0 && !(window->style & 0x48000000u) && win_window_show_activates(command) &&
           win_window_focus_root(process, win_window_focus_handle(process)) != handle;
}

static int win_window_current_thread_cbt(const xxemul_windows *process)
{
    uint32_t owner = process->threads[process->thread_current].id;
    for (size_t i = 0u; i < WIN_HOOK_SLOTS; ++i) {
        const win_hook_record *hook = &process->hooks.records[i];
        if (hook->allocated && hook->enabled && hook->id == 5 && hook->owner_id == owner) return 1;
    }
    return 0;
}

static int win_window_show_state(xxemul_windows *process, uint64_t handle, win_gui_object *window, uint32_t command, int activate)
{
    int visible = command != 0u;
    int changed = visible != window->visible;
    uint64_t focus = win_window_focus_handle(process);
    if (command == 3u) window->style = (window->style & ~0x20000000u) | 0x01000000u;
    if (command == 2u || command == 6u || command == 7u || command == 11u)
        window->style = (window->style & ~0x01000000u) | 0x20000000u;
    if (command == 1u || command == 4u || command == 9u) window->style &= ~0x21000000u;
    window->visible = (uint8_t)visible;
    if (visible) window->style |= 0x10000000u;
    else window->style &= ~0x10000000u;
    if (activate && win_window_show_needs_activation(process, handle, window, command))
        (void)win_window_set_focus(process, handle);
    else if (!visible && (focus == handle || win_window_focus_root(process, focus) == handle))
        (void)win_window_set_focus(process, 0u);
    return changed;
}

static xxemul_status win_dialog_default_message(xxemul_windows *p,uint64_t handle,uint64_t generation,
    uint32_t message,uint64_t wp,uint64_t lp,int wide,uint64_t *result)
{
    win_gui_object *o=win_hwnd_at(p,handle);
    *result=0u;
    if(!o||o->kind!=WIN_GUI_DIALOG||o->generation!=generation)return XXEMUL_STATUS_OK;
    if(message==0x30u||message==0x31u)return win_gui_message(p,handle,message,wp,lp,wide,result);
    if(message==0x10u){
        /* The stock dialog procedure posts IDCANCEL/BN_CLICKED. The command
         * runs through the current WNDPROC only when the real queue is pumped.
         * Like the pinned Wine default, return zero even if PostMessage fails. */
        uint64_t cancel=win_gui_child(p,handle,2u);
        (void)win_window_post(p,handle,0x111u,2u,cancel);
        return XXEMUL_STATUS_OK;
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}
#include "xxemul_windows_timer.inc"

static int win_window_progress_message(win_gui_object *object, uint32_t message, uint64_t wp, uint64_t lp, uint64_t *result)
{
    if (object->class_ordinal != WIN_GUI_PROGRESS_ORDINAL || !object->stock_procedure) return 0;
    int64_t position = object->position;
    *result = (uint32_t)position;
    switch (message) {
    case 0x401u: /* PBM_SETRANGE */
    case 0x406u: { /* PBM_SETRANGE32 */
        int32_t minimum = message == 0x401u ? (uint16_t)lp : (int32_t)wp;
        int32_t maximum = message == 0x401u ? (uint16_t)(lp >> 16u) : (int32_t)lp;
        *result = (uint16_t)object->minimum | (uint32_t)(uint16_t)object->maximum << 16u;
        if (minimum <= maximum) { object->minimum = minimum; object->maximum = maximum; }
        break;
    }
    case 0x402u: position = (int32_t)wp; break; /* PBM_SETPOS */
    case 0x403u: position += (int32_t)wp; break; /* PBM_DELTAPOS */
    case 0x404u: /* PBM_SETSTEP */
        *result = (uint32_t)object->increment;
        object->increment = (int32_t)wp;
        return 1;
    case 0x405u: { /* PBM_STEPIT */
        int64_t span = (int64_t)object->maximum - object->minimum;
        position += object->increment;
        if (span > 0 && position > object->maximum) position = object->minimum + (position - object->minimum) % span;
        break;
    }
    case 0x408u: return 1; /* PBM_GETPOS */
    default: *result = 0u; return 0;
    }
    if (position < object->minimum) position = object->minimum;
    if (position > object->maximum) position = object->maximum;
    object->position = (int32_t)position;
    return 1;
}

static int win_window_message_get(xxemul_windows *p,const uint64_t *arg,int remove,uint64_t *result)
{
    uint8_t width=win_word_size(p->emulator),out[48]={0};size_t size=width==8u?48u:28u,i;
    size_t paint_index = SIZE_MAX;
    uint32_t owner=p->threads[p->thread_current].id,lo=(uint32_t)arg[2],hi=(uint32_t)arg[3];
    uint64_t thread_only=width==8u?UINT64_MAX:UINT32_MAX;win_window_wait *wait=&p->window_waits[p->thread_current];
    if(!win_memory_span(p,arg[0],size)){p->last_error=998u;*result=width==8u?UINT64_MAX:UINT32_MAX;return -1;}
    if(arg[1]&&arg[1]!=thread_only&&!win_hwnd_at(p,arg[1])){p->last_error=1400u;*result=width==8u?UINT64_MAX:UINT32_MAX;return -1;}
    wait->observed=wait->generation;
    for(i=0;i<=p->window_message_count;i++){
        win_window_message generated={0},*m;uint64_t h;
        win_window_timer *timer=NULL;
        if(i==p->window_message_count){
            generated.owner_id=owner;
            if(wait->quit_pending){generated.message=0x12u;generated.wparam=wait->quit_code;}
            else if (paint_index != SIZE_MAX) generated = p->window_messages[paint_index];
            else{
                timer=win_window_timer_next(p,arg);
                if(!timer||timer->deadline>win_window_timer_now(p))break;
                generated.handle=timer->window;generated.generation=timer->generation;generated.message=0x113u;
                generated.wparam=timer->id;generated.time=(uint32_t)(1000u+win_window_timer_now(p));
            }
            m=&generated;
        }else m=&p->window_messages[i];h=m->handle;
        if(m->owner_id!=owner)continue;
        if(m->message!=0x12u){
            if(arg[1]==thread_only&&h)continue;
            if(arg[1]&&arg[1]!=thread_only&&!win_window_message_in_window(p,h,arg[1]))continue;
            if((lo||hi)&&(m->message<lo||m->message>hi))continue;
        }
        /* Dirty paint is synthesized after ordinary queued messages. The
           update stays pending until BeginPaint or validation consumes it. */
        if (m->paint_update && i < p->window_message_count) {
            if (paint_index == SIZE_MAX && win_window_visible_client(p, win_hwnd_at(p, h))) paint_index = i;
            continue;
        }
        if(width==8u){win_put64(out,m->handle);win_put32(out+8u,m->message);win_put64(out+16u,m->wparam);win_put64(out+24u,m->lparam);win_put32(out+32u,m->time);}
        else{win_put32(out,(uint32_t)m->handle);win_put32(out+4u,m->message);win_put32(out+8u,(uint32_t)m->wparam);win_put32(out+12u,(uint32_t)m->lparam);win_put32(out+16u,m->time);}
        if(!win_write(p,arg[0],out,size)){p->last_error=998u;*result=UINT32_MAX;return -1;}
        *result=m->message==0x12u?0u:1u;
        if(remove&&!m->paint_update){if(timer)timer->deadline=win_window_timer_now(p)+timer->period;
            else if(i==p->window_message_count)wait->quit_pending=0;
            else{memmove(m,m+1u,(p->window_message_count-i-1u)*sizeof(*m));--p->window_message_count;}}
        return 1;
    }
    return 0;
}

static void win_message_box_posted(xxemul_windows *p, win_message_box *box)
{
    for (size_t i = 0; i < p->window_message_count && !box->result; ) {
        win_window_message *message = &p->window_messages[i];
        unsigned action = box->count;
        if (message->handle == box->handle && message->generation == box->generation) {
            if (message->message == 0x10u ||
                (message->message == 0x112u && (message->wparam & 0xfff0u) == 0xf060u)) {
                action = WIN_MESSAGE_CLOSE;
            } else if (message->message == 0x111u && !(message->wparam & 0xffff0000u)) {
                if (message->wparam == 0xf060u) action = WIN_MESSAGE_CLOSE;
                for (unsigned j = 0; j < box->count; ++j) {
                    win_gui_object *button = win_message_box_button(p, box, j);
                    if (button && button->id == (uint16_t)message->wparam) action = j;
                }
            }
        } else {
            win_gui_object *close = win_message_box_button(p, box, WIN_MESSAGE_CLOSE);
            unsigned j;
            for (j = 0; j < box->count; ++j) {
                win_gui_object *button = win_message_box_button(p, box, j);
                if (button && message->handle == box->buttons[j] && message->generation == button->generation) break;
            }
            int close_match = close && message->handle == box->close_button && message->generation == close->generation;
            if (j == box->count && !close_match) {
                ++i;
                continue;
            }
            if (message->message == 0xf5u) action = close_match ? WIN_MESSAGE_CLOSE : j; /* BM_CLICK */
        }
        memmove(message, message + 1, (p->window_message_count - i - 1u) * sizeof(*message));
        --p->window_message_count;
        if (action != box->count) (void)win_message_box_choose(p, box, action);
    }
}

static xxemul_status win_window_wait_resume(xxemul_windows *p,xxemul_step_info *info)
{
    win_window_wait *w=&p->window_waits[p->thread_current];win_thread_context *t=&p->threads[p->thread_current];uint64_t value=0;int got;
    win_message_box *box = &p->message_boxes[p->thread_current];
    int get_message = 0;
    if(!w->active)return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
retry_messages:
    if (box->handle) {
        win_message_box_posted(p, box);
        got = box->result || !win_message_box_root(p, box);
        value = box->picker ? (uint64_t)win_file_picker_done(box) : box->result;
        if (got) win_message_box_discard(p, box);
    } else if(w->wait_only){
        const win_window_timer *timer=win_window_timer_next(p,NULL);
        got=w->generation!=w->observed||(timer&&timer->deadline<=win_window_timer_now(p));
        value=1u;if(got)w->observed=w->generation;
    }
    else {
        get_message = 1;
        got = win_window_message_get(p, w->arguments, 1, &value);
    }
    if (got) {
        p->emulator->x86 = w->caller;
        p->emulator->x86.gpr[XXEMUL_X86_RAX] = value;
        w->active = 0;
        t->blocked = 0;
        if (info) info->next_address = w->caller.ip;
        if (get_message && got > 0) return win_getmessage_hook(p, w->arguments[0], 1, info);
        return XXEMUL_STATUS_OK;
    }
    {win_handle *e=win_handle_at(p,w->event);size_t i;int others=0;if(e)e->signaled=0;
     for(i=0;i<WIN_MAX_THREADS;i++)if(i!=p->thread_current&&p->threads[i].active&&!p->threads[i].suspended)others=1;
     const win_window_timer *timer=box->handle?NULL:win_window_timer_next(p,w->wait_only?NULL:w->arguments);
     uint64_t now=win_window_timer_now(p),delay=timer&&timer->deadline>now?timer->deadline-now:0u;
     if(!others&&delay){p->tick_clock+=delay*1000u;p->scheduler_tick+=delay;p->virtual_tick=(uint32_t)p->scheduler_tick;goto retry_messages;}
     if(!others&&p->device_enabled&&(box->handle||win_device_target(p))){
      if(info)info->next_address=p->emulator->x86.ip;
      return XXEMUL_STATUS_INPUT_REQUIRED;
     }
     /* WaitMessage has no WM_QUIT result: it returns only when a new message
      * arrives. With nothing left that could post one, the wait stays armed
      * and the host is asked for input (xxemul_post_window_message resumes it);
      * the headless quit fallback below is for GetMessage loops only. */
     if(!others&&w->wait_only&&!box->handle){
      if(info)info->next_address=p->emulator->x86.ip;
      return XXEMUL_STATUS_INPUT_REQUIRED;
     }
     if(!others){ /* Headless quit fallback: no other runnable thread, resume the
     wait as if WM_QUIT arrived so GetMessage-style loops terminate cleanly. */
      w->active=0;t->blocked=0;p->emulator->x86=w->caller;
      p->emulator->x86.gpr[XXEMUL_X86_RAX]=0u;if(info)info->next_address=w->caller.ip;
      return XXEMUL_STATUS_OK;}
     t->blocked=2;t->deadline=delay?p->scheduler_tick+delay:UINT64_MAX;t->wait_count=1;t->wait_handles[0]=w->event;t->wait_all=0;
     return win_thread_yield(p,info);}
}
static xxemul_status win_window_position_supported(xxemul_windows *p,uint32_t flags,int wide)
{
    if ((flags & 3u) == 3u) return XXEMUL_STATUS_OK;
    return win_cbt_event_supported(p,0,wide);
}

static int win_window_position_rect(xxemul_windows *process, win_window_frame *frame, uint64_t address, int read)
{
    uint8_t bytes[16];
    uint64_t position = frame->data + 2u * win_word_size(process->emulator);
    if (read) {
        if (!win_read(process, address, bytes, sizeof(bytes))) return 0;
        int64_t width = (int64_t)(int32_t)win_le32(bytes + 8u) - (int32_t)win_le32(bytes);
        int64_t height = (int64_t)(int32_t)win_le32(bytes + 12u) - (int32_t)win_le32(bytes + 4u);
        if (width < 0 || width > INT32_MAX || height < 0 || height > INT32_MAX) {
            process->last_error = 87u;
            return 0;
        }
        win_put32(bytes + 8u, (uint32_t)width);
        win_put32(bytes + 12u, (uint32_t)height);
        return win_write(process, position, bytes, sizeof(bytes));
    }
    if (!win_read(process, position, bytes, sizeof(bytes))) return 0;
    int64_t right = (int64_t)(int32_t)win_le32(bytes) + (int32_t)win_le32(bytes + 8u);
    int64_t bottom = (int64_t)(int32_t)win_le32(bytes + 4u) + (int32_t)win_le32(bytes + 12u);
    if (right < INT32_MIN || right > INT32_MAX || bottom < INT32_MIN || bottom > INT32_MAX) {
        process->last_error = 87u;
        return 0;
    }
    win_put32(bytes + 8u, (uint32_t)right);
    win_put32(bytes + 12u, (uint32_t)bottom);
    return win_write(process, address, bytes, sizeof(bytes));
}
static int win_window_position_apply(xxemul_windows *p,win_window_frame *f)
{
    win_gui_object *o=win_window_frame_object(p,f);
    uint8_t width=win_word_size(p->emulator);
    uint64_t v;
    int32_t x,y,cx,cy;
    uint32_t flags;
    unsigned off=width*2u;
    if(!o){
        p->last_error=1400u;
        return 0;
    }
    if(!win_load(p,f->data+off,4u,&v))goto memory_fault;
    x=(int32_t)v;
    if(!win_load(p,f->data+off+4u,4u,&v))goto memory_fault;
    y=(int32_t)v;
    if(!win_load(p,f->data+off+8u,4u,&v))goto memory_fault;
    cx=(int32_t)v;
    if(!win_load(p,f->data+off+12u,4u,&v))goto memory_fault;
    cy=(int32_t)v;
    if(!win_load(p,f->data+off+16u,4u,&v))goto memory_fault;
    flags=(uint32_t)v;
    if(flags&~0x27ffu||(flags&0xc0u)==0xc0u||(!(flags&1u)&&(cx<0||cy<0))){
        p->last_error=87u;
        return 0;
    }
    if((flags&2u)||(x==o->x&&y==o->y))flags|=2u;
    if((flags&1u)||(cx==o->width&&cy==o->height))flags|=1u;
    if(!win_store(p,f->data+off+16u,4u,flags))goto memory_fault;
    if(!(flags&2u)){
        o->x=x;
        o->y=y;
    }
    if(!(flags&1u)){
        o->width=cx;
        o->height=cy;
    }
    if (f->repaint_after_move && !(flags & 8u)) win_window_invalidate(p, o, NULL, 1);
    if(flags&0x40u){
        o->visible=1;
        o->style|=0x10000000u;
    }
    if(flags&0x80u){
        o->visible=0;
        o->style&=~0x10000000u;
    }
    return 1;
    memory_fault:
    p->last_error=998u;
    return 0;
}

static win_gui_object *win_window_position_target(xxemul_windows *p, const uint64_t *arg)
{
    const uint32_t flags = (uint32_t)arg[6];
    const uint64_t minus_one = win_word_size(p->emulator) == 8u ? UINT64_MAX : UINT32_MAX;
    win_gui_object *object = win_hwnd_at(p, arg[0]);
    if (!object || object->owner_id != p->threads[p->thread_current].id ||
        (!(flags & 4u) && arg[1] > 1u && arg[1] != minus_one && arg[1] != minus_one - 1u && !win_hwnd_at(p, arg[1]))) {
        p->last_error = 1400u;
        return NULL;
    }
    if ((flags & ~0x27ffu) || (flags & 0xc0u) == 0xc0u || (!(flags & 1u) && ((int32_t)arg[4] < 0 || (int32_t)arg[5] < 0))) {
        p->last_error = 87u;
        return NULL;
    }
    return object;
}

static win_window_frame *win_window_request_position(xxemul_windows *p, const uint64_t *arg, xxemul_status *status)
{
    uint8_t width = win_word_size(p->emulator);
    uint8_t pos[40] = {0};
    unsigned off = 2u * width;
    unsigned pos_size = width == 8u ? 40u : 28u;
    uint32_t flags = (uint32_t)arg[6];
    win_gui_object *object = win_window_position_target(p, arg);
    if (!object) return NULL;
    *status = win_window_position_supported(p, flags, object->wide);
    if (*status != XXEMUL_STATUS_OK) return NULL;

    int hook = (flags & 3u) != 3u && win_window_current_thread_cbt(p);
    win_window_frame *frame = win_window_request(p, arg[0], hook ? WIN_WINDOW_POSITION_HOOK_OPERATION : 5u);
    if (!frame) return NULL;
    frame->cbt_wide = object->wide;
    frame->data = win_heap_alloc(p, pos_size + (hook ? 16u : 0u));
    if (!frame->data) {
        p->last_error = 8u;
        goto failed;
    }
    win_find_allocation(p, frame->data)->heap_owner = UINT64_MAX;
    if (width == 8u) {
        win_put64(pos, arg[0]);
        win_put64(pos + 8u, arg[1]);
    } else {
        win_put32(pos, (uint32_t)arg[0]);
        win_put32(pos + 4u, (uint32_t)arg[1]);
    }
    win_put32(pos + off, (uint32_t)(flags & 2u ? object->x : (int32_t)arg[2]));
    win_put32(pos + off + 4u, (uint32_t)(flags & 2u ? object->y : (int32_t)arg[3]));
    win_put32(pos + off + 8u, (uint32_t)(flags & 1u ? object->width : (int32_t)arg[4]));
    win_put32(pos + off + 12u, (uint32_t)(flags & 1u ? object->height : (int32_t)arg[5]));
    win_put32(pos + off + 16u, flags);
    if (!win_write(p, frame->data, pos, pos_size)) {
        *status = XXEMUL_STATUS_ADDRESS_FAULT;
        goto failed;
    }
    if (!hook && (flags & 0x400u)) {
        if (!win_window_position_apply(p, frame)) goto failed;
        frame->phase = 1u;
    }
    return frame;

failed:
    if (frame->data) win_allocation_release(p, win_find_allocation(p, frame->data));
    memset(frame, 0, sizeof(*frame));
    p->window_pending = 0u;
    return NULL;
}

typedef struct win_deferred_window_position {
    uint64_t args[7];
    uint64_t generation;
} win_deferred_window_position;

struct win_deferred_window_batch {
    uint64_t parent;
    size_t count, capacity, next;
    win_deferred_window_position positions[];
};

static void win_window_release_deferred(win_gui_object *object)
{
    free(object->deferred_window_batch);
    memset(object, 0, sizeof(*object));
}

static uint64_t win_window_position_parent(const win_gui_object *object)
{
    if (object->message_only) return WIN_MESSAGE_HWND;
    return (object->style & 0x40000000u) ? object->parent : 0u;
}

static int win_window_deferred_target(xxemul_windows *p, const win_deferred_window_batch *batch, const win_deferred_window_position *position)
{
    win_gui_object *object = win_window_position_target(p, position->args);
    if (!object) return 0;
    if (object->generation != position->generation || win_window_position_parent(object) != batch->parent) {
        p->last_error = 1400u;
        return 0;
    }
    return 1;
}

static win_window_frame *win_window_next_deferred(xxemul_windows *p, uint64_t handle, uint64_t *result, xxemul_status *status)
{
    win_gui_object *object = win_gui_at(p, handle);
    win_deferred_window_batch *batch = object->deferred_window_batch;
    if (*result && batch->next < batch->count) {
        win_deferred_window_position *position = &batch->positions[batch->next++];
        if (win_window_deferred_target(p, batch, position)) {
            win_window_frame *frame = win_window_request_position(p, position->args, status);
            if (frame) {
                frame->deferred_position = handle;
                return frame;
            }
        }
        *result = 0u;
    }
    win_window_release_deferred(object);
    return NULL;
}

static int win_window_defer_position(xxemul_windows *p, const char *name, const uint64_t *arg, uint64_t *result, xxemul_status *status)
{
    win_gui_object *object;
    win_deferred_window_batch *batch;
    if (win_equal(name, "BeginDeferWindowPos")) {
        int32_t count = (int32_t)arg[0];
        if (count < 0) {
            p->last_error = 87u;
            return 1;
        }
        size_t capacity = count ? (size_t)count : 8u;
        if (capacity > WIN_GUI_OBJECTS) capacity = WIN_GUI_OBJECTS;
        batch = calloc(1u, sizeof(*batch) + capacity * sizeof(batch->positions[0]));
        if (batch) {
            uint64_t handle = win_gui_new(p, WIN_GUI_DEFERRED_POSITION, 0u);
            object = win_gui_at(p, handle);
            if (object) {
                batch->capacity = capacity;
                object->deferred_window_batch = batch;
                object->owner_id = p->threads[p->thread_current].id;
                *result = handle;
                return 1;
            }
            free(batch);
        }
        p->last_error = 8u;
        return 1;
    }

    object = win_gui_at(p, arg[0]);
    if (!object || object->kind != WIN_GUI_DEFERRED_POSITION || object->owner_id != p->threads[p->thread_current].id ||
        object->deferred_window_batch->next != 0u) {
        p->last_error = 6u;
        return 1;
    }
    batch = object->deferred_window_batch;
    if (win_equal(name, "EndDeferWindowPos")) {
        for (size_t i = 0u; i < batch->count; ++i) {
            if (!win_window_deferred_target(p, batch, &batch->positions[i])) {
                win_window_release_deferred(object);
                return 1;
            }
        }
        *result = 1u;
        (void)win_window_next_deferred(p, arg[0], result, status);
        return 1;
    }

    win_gui_object *window = win_window_position_target(p, arg + 1u);
    if (!window) goto failed;
    uint64_t parent = win_window_position_parent(window);
    if (!batch->count) batch->parent = parent;
    if (parent != batch->parent) {
        p->last_error = 87u;
        goto failed;
    }
    uint32_t flags = (uint32_t)arg[7];
    for (size_t i = 0u; i < batch->count; ++i) {
        win_deferred_window_position *position = &batch->positions[i];
        if (position->args[0] != arg[1] || position->generation != window->generation) continue;
        if (!(flags & 4u)) position->args[1] = arg[2]; /* SWP_NOZORDER */
        if (!(flags & 2u)) { position->args[2] = arg[3]; position->args[3] = arg[4]; } /* SWP_NOMOVE */
        if (!(flags & 1u)) { position->args[4] = arg[5]; position->args[5] = arg[6]; } /* SWP_NOSIZE */
        /* Any request that moves, resizes or redraws takes precedence over its corresponding NO flag. */
        position->args[6] &= flags | ~UINT64_C(0x31f);
        if (flags & 0xc0u) position->args[6] &= ~UINT64_C(0xc0);
        position->args[6] |= flags & 0xe0u; /* FRAMECHANGED, SHOWWINDOW, HIDEWINDOW */
        *result = arg[0];
        return 1;
    }
    if (batch->count == batch->capacity) {
        size_t capacity = batch->capacity * 2u;
        if (capacity > WIN_GUI_OBJECTS) capacity = WIN_GUI_OBJECTS;
        win_deferred_window_batch *expanded = capacity == batch->capacity ? NULL :
            realloc(batch, sizeof(*batch) + capacity * sizeof(batch->positions[0]));
        if (!expanded) {
            p->last_error = 8u;
            goto failed;
        }
        object->deferred_window_batch = batch = expanded;
        batch->capacity = capacity;
    }
    win_deferred_window_position *position = &batch->positions[batch->count++];
    memcpy(position->args, arg + 1u, sizeof(position->args));
    position->generation = window->generation;
    *result = arg[0];
    return 1;

failed:
    win_window_release_deferred(object);
    return 1;
}
static int win_window_radio_member(xxemul_windows *p, uint64_t root, const win_gui_object *child, int32_t first, int32_t last)
{
    int32_t id = (int32_t)child->id;
    return child->active && !child->destroying && (child->style & 0x40000000u) &&
           id >= first && id <= last && win_dialog_contains(p, root, child->parent);
}

static int win_window_radio_callback(const win_gui_object *child)
{
    return child->procedure && (child->dialog_proc || child->procedure != child->stock_procedure);
}

static uint64_t win_window_enumerate_next(xxemul_windows *process, win_window_frame *frame)
{
    if (frame->handle && !win_window_frame_object(process, frame)) return 0u;
    while (frame->enumeration_next < WIN_GUI_OBJECTS) {
        uint64_t handle = UINT64_C(0x10000) + frame->enumeration_next++;
        win_gui_object *window = win_hwnd_at(process, handle);
        if (!window || window->destroying || window->generation > frame->enumeration_generation) continue;
        if (frame->enumeration_thread && window->owner_id != frame->enumeration_thread) continue;
        if (!frame->handle && !(window->style & 0x40000000u) && !window->message_only) return handle;
        for (size_t depth = 0u; frame->handle && window && (window->style & 0x40000000u) && depth < WIN_GUI_OBJECTS; ++depth) {
            if (window->parent == frame->handle) return handle;
            window = win_hwnd_at(process, window->parent);
        }
    }
    return 0u;
}

static xxemul_status win_window_destroy_next(xxemul_windows *, win_window_frame *, xxemul_step_info *);
static xxemul_status win_window_invoke(xxemul_windows *p,win_window_frame *f,xxemul_step_info *info)
{
    xxemul *e=p->emulator;
    uint8_t width=win_word_size(e);
    uint64_t sp=(f->caller.gpr[XXEMUL_X86_RSP]&~UINT64_C(15))-(width==8u?40u:32u);
    uint64_t msg=f->message,wp=f->wparam,lp=f->lparam,callback_handle=f->handle;
    if (f->operation == WIN_WINDOW_POSITION_HOOK_OPERATION) {
        uint64_t rectangle = f->data + (width == 8u ? 40u : 28u);
        if (!win_window_frame_object(p, f) || !win_window_position_rect(p, f, rectangle, 0))
            return win_window_finish_result(p, f, 0u, info);
        f->cbt_state = 1u;
        xxemul_status status = win_cbt_begin(p, 0, f->handle, rectangle, f->cbt_wide,
                                           WIN_HOOK_RESUME_WINDOW, (unsigned)(f - p->window_frames), f->sequence, info);
        if (status != XXEMUL_STATUS_OK && f->active && f->operation == WIN_WINDOW_POSITION_HOOK_OPERATION)
            win_window_finish_result(p, f, 0u, info);
        return status;
    }
    if (f->operation == WIN_WINDOW_SHOW_OPERATION) {
        win_gui_object *window = win_window_frame_object(p, f);
        if (!window) return win_window_finish_result(p, f, f->result, info);
        uint8_t activation[16] = {0};
        uint64_t old_active = win_window_focus_root(p, win_window_focus_handle(p));
        if (width == 8u) win_put64(activation + 8u, old_active);
        else win_put32(activation + 4u, (uint32_t)old_active);
        f->data = win_heap_alloc(p, width * 2u);
        if (!f->data) return win_window_finish_result(p, f, f->result, info);
        win_find_allocation(p, f->data)->heap_owner = UINT64_MAX;
        if (!win_write(p, f->data, activation, width * 2u)) {
            win_window_finish_result(p, f, f->result, info);
            return XXEMUL_STATUS_ADDRESS_FAULT;
        }
        f->cbt_state = 1u;
        xxemul_status status = win_cbt_begin(p, 5, f->handle, f->data, f->cbt_wide,
                                           WIN_HOOK_RESUME_WINDOW, (unsigned)(f - p->window_frames), f->sequence, info);
        if (status != XXEMUL_STATUS_OK && f->active && f->operation == WIN_WINDOW_SHOW_OPERATION)
            win_window_finish_result(p, f, f->result, info);
        return status;
    }
    int enumerating = f->operation == WIN_WINDOW_ENUMERATE_OPERATION;
    if (enumerating) {
        callback_handle = win_window_enumerate_next(p, f);
        if (!callback_handle) return win_window_finish_result(p, f, 1u, info);
        msg = f->lparam; /* WNDENUMPROC(HWND, LPARAM) */
    }
    if (f->operation == WIN_WINDOW_CHECK_RADIO_OPERATION) {
        win_gui_object *root = win_window_frame_object(p, f);
        if (!root || root->destroying) return win_window_finish_result(p, f, 1u, info);
        callback_handle = 0u;
        while (f->radio_next < WIN_GUI_OBJECTS) {
            win_gui_object *child = &p->gui_objects[f->radio_next++];
            if (child->generation > f->radio_generation ||
                !win_window_radio_member(p, f->handle, child, f->radio_first, f->radio_last)) continue;
            wp = (int32_t)child->id == f->radio_selected;
            if (!win_window_radio_callback(child)) {
                win_window_button_set_check(child, wp);
                continue;
            }
            if (child->owner_id != f->owner_id) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            callback_handle = win_window_handle(p, child);
            f->procedure = child->procedure;
            break;
        }
        if (!callback_handle) return win_window_finish_result(p, f, 1u, info);
        msg = 0x00f1u; /* BM_SETCHECK */
        lp = 0u;
    }
    if((f->operation==1u||f->operation==2u)&&!f->cbt_state){
        win_gui_object *o=win_window_frame_object(p,f);xxemul_status status;
        unsigned code=f->operation==1u?3u:4u;
        if(!o)return win_window_finish_result(p,f,f->operation==2u?f->result:0u,info);
        status=win_cbt_event_supported(p,(int)code,f->cbt_wide);
        if(status!=XXEMUL_STATUS_OK)return status;
        f->cbt_state=1u;
        status=win_cbt_begin(p,(int)code,f->handle,f->operation==1u?f->data+96u:0u,f->cbt_wide,
                             1u,(unsigned)(f-p->window_frames),f->sequence,info);
        if(status!=XXEMUL_STATUS_OK&&f->active){
            xxemul_x86_state caller=f->caller;
            if(f->operation==1u&&win_window_frame_object(p,f))win_window_discard_tree(p,f->handle,0u);
            if(f->data){win_allocation *a=win_find_allocation(p,f->data);if(a)win_allocation_release(p, a);}
            memset(f,0,sizeof(*f));e->x86=caller;e->x86.gpr[0]=0u;
        }
        return status;
    }
    if (f->operation == 2u && f->phase == WIN_WINDOW_DESTROY_OWNED_PHASE)
        return win_window_destroy_next(p, f, info);
    if(f->operation==1u||f->operation==2u||f->operation==5u||f->operation==6u||f->operation==7u){
        win_gui_object *live=win_window_frame_object(p,f);
        if(!live)return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        f->procedure=live->procedure;
    }
    if(f->operation==1u){
        msg=f->phase==0u?0x81u:f->phase==1u?0x83u:f->phase==2u?1u:f->phase==3u?2u:0x82u;
        wp=0;
        lp=f->phase==1u?f->data+80u:f->phase<3u?f->data:0;
    }
    else if(f->operation==2u){
        msg=f->phase==1u?2u:0x82u;
        wp=lp=0;
    }
    if((f->operation==1u&&f->phase==5u)||(f->operation==2u&&f->phase==0u)){
        win_gui_object *child=win_window_frame_object(p,f),*parent;
        if(!child)return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if(!f->lparam)f->lparam=child->parent;
        parent=win_hwnd_at(p,f->lparam);
        if(!parent)return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        callback_handle=f->lparam;
        f->procedure=parent->procedure;
        msg=0x210u;
        wp=(f->operation==1u?1u:2u)|((uint64_t)(child->id&0xffffu)<<16);
        lp=f->handle;
    }
    if(f->operation==5u||f->operation==7u){
        msg=f->phase?0x47u:0x46u;
        wp=0;
        lp=f->data;
    }
    else if(f->operation==6u){
        win_gui_object *o=win_window_frame_object(p,f);
        msg=f->phase?5u:3u;
        wp=0;
        lp=f->phase?((uint32_t)o->width&0xffffu)|(((uint32_t)o->height&0xffffu)<<16):((uint32_t)o->x&0xffffu)|(((uint32_t)o->y&0xffffu)<<16);
    }
    if(!win_store(p,sp,width,p->runtime_base+WIN_WINDOW_RETURN_OFFSET))return XXEMUL_STATUS_ADDRESS_FAULT;
    e->x86=f->caller;
    if(width==8u){
        e->x86.gpr[1]=callback_handle;
        e->x86.gpr[2]=msg;
        e->x86.gpr[8]=wp;
        e->x86.gpr[9]=lp;
    }
    else if(!win_store(p,sp+4u,4u,callback_handle)||!win_store(p,sp+8u,4u,msg)||
            (!enumerating&&(!win_store(p,sp+12u,4u,wp)||!win_store(p,sp+16u,4u,lp))))return XXEMUL_STATUS_ADDRESS_FAULT;
    f->call_sp=sp;
    e->x86.gpr[4]=sp;
    e->x86.ip=f->procedure;
    if(info)info->next_address=f->procedure;
    return XXEMUL_STATUS_OK;
}
static int win_window_notifies_parent(xxemul_windows *p,win_gui_object *o)
{
    return (o->style&0x40000000u)&&!(o->ex_style&4u)&&win_hwnd_at(p,o->parent);
}
static int win_window_notify_next(xxemul_windows *p,win_window_frame *f)
{
    win_gui_object *ancestor=win_hwnd_at(p,f->lparam);
    if(ancestor&&(ancestor->style&0x40000000u)&&win_hwnd_at(p,ancestor->parent)){
        f->lparam=ancestor->parent;
        return 1;
    }
    f->lparam=0;
    return 0;
}
static xxemul_status win_window_destroy_next(xxemul_windows *p,win_window_frame *parent,xxemul_step_info *info)
{
    size_t i;
    win_window_frame *child;
    win_gui_object *object, *root = win_window_frame_object(p, parent);
    int owned = parent->phase == WIN_WINDOW_DESTROY_OWNED_PHASE;
    if (!root) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    for(i=0;i<WIN_GUI_OBJECTS;i++){
        object=&p->gui_objects[i];
        if(!object->active||(object->kind!=WIN_GUI_WINDOW&&object->kind!=WIN_GUI_DIALOG&&object->kind!=WIN_GUI_CONTROL)||object->parent!=parent->handle)continue;
        int owned_window = (object->style & 0x40000000u) == 0u;
        if (owned != owned_window) continue;
        if(object->destroying||++parent->message>WIN_GUI_OBJECTS)return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        child=win_window_request(p,UINT64_C(0x10000)+i,2u);
        if(!child)return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        p->window_pending=0;
        if (!owned) parent->phase = 2u;
        object->destroying=1;
        child->phase=WIN_WINDOW_DESTROY_OWNED_PHASE;
        child->result=1u;
        child->cbt_state=2u; /* Implicit children do not repeat explicit DestroyWindow's CBT4. */
        child->caller=parent->caller;
        child->caller.ip=p->runtime_base+WIN_WINDOW_RETURN_OFFSET;
        return win_window_invoke(p,child,info);
    }
    if (owned) parent->phase = win_window_notifies_parent(p, root) ? 0u : 1u;
    else parent->phase = 3u;
    return win_window_invoke(p,parent,info);
}
/* Validate the bounded synchronous child tree before any destroy callback.
 * Owned top-level windows are destroyed before their owner's WM_DESTROY.
 * Children still receive destruction after their parent's WM_DESTROY.
 * Reentry into an already destroying ancestor uses DestroyWindow's guard. */
static int win_window_destroy_tree_check(xxemul_windows *p,uint64_t handle,const win_window_frame *exclude)
{
    size_t i,j;
    unsigned active=0,max_depth=1;
    uint32_t owner=p->threads[p->thread_current].id;
    for(i=0;i<WIN_WINDOW_FRAMES;i++)if(p->window_frames[i].active && &p->window_frames[i]!=exclude)++active;
    for(i=0;i<WIN_GUI_OBJECTS;i++){
        win_gui_object *o=&p->gui_objects[i],*ancestor=o;
        unsigned depth=0;
        uint64_t child=UINT64_C(0x10000)+i;
        if(!o->active||(o->kind!=WIN_GUI_WINDOW&&o->kind!=WIN_GUI_DIALOG&&o->kind!=WIN_GUI_CONTROL)||child==handle)continue;
        while(ancestor&&ancestor->parent&&ancestor->parent!=handle&&depth<WIN_GUI_OBJECTS){
            ancestor=win_hwnd_at(p,ancestor->parent);
            ++depth;
        }
        if(!ancestor||ancestor->parent!=handle)continue;
        if(o->owner_id!=owner||o->destroying)return -1;
        for(j=0;j<WIN_WINDOW_FRAMES;j++)if(p->window_frames[j].active&&p->window_frames[j].handle==child&&p->window_frames[j].operation==1u)return -1;
        if(depth+2u>max_depth)max_depth=depth+2u;
    }
    return active+max_depth<=WIN_WINDOW_FRAMES?1:0;
}
static int win_window_destroy_tree(xxemul_windows *p,uint64_t handle)
{return win_window_destroy_tree_check(p,handle,NULL);}
static xxemul_status win_window_cbt_resume(xxemul_windows *p,unsigned slot,uint64_t sequence,uint64_t value,xxemul_step_info *info)
{
    win_window_frame *f;win_gui_object *o;uint8_t width=win_word_size(p->emulator);xxemul_status status;
    if(slot>=WIN_WINDOW_FRAMES)return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    f=&p->window_frames[slot];
    if(!f->active||f->sequence!=sequence||f->owner_id!=p->threads[p->thread_current].id||
       f->cbt_state!=1u)return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    o=win_window_frame_object(p,f);f->cbt_state=2u;
    if (f->operation == WIN_WINDOW_POSITION_HOOK_OPERATION) {
        uint64_t flags;
        if (value || !o) return win_window_finish_result(p, f, 0u, info);
        if (!win_load(p, f->data + 2u * width + 16u, 4u, &flags)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (!win_window_position_rect(p, f, f->data + (width == 8u ? 40u : 28u), 1))
            return win_window_finish_result(p, f, 0u, info);
        f->operation = 5u;
        if (flags & 0x400u) { /* SWP_NOSENDCHANGING */
            if (!win_window_position_apply(p, f)) return win_window_finish_result(p, f, 0u, info);
            f->phase = 1u;
        }
        return win_window_invoke(p, f, info);
    }
    if (f->operation == WIN_WINDOW_SHOW_OPERATION) {
        if (!o || !win_window_show_state(p, f->handle, o, (uint32_t)f->wparam, !value))
            return win_window_finish_result(p, f, f->result, info);
        f->operation = 3u;
        f->procedure = o->procedure;
        f->message = 0x18u; /* WM_SHOWWINDOW */
        f->wparam = o->visible;
        f->fixed_result = 1u;
        return win_window_invoke(p, f, info);
    }
    if(f->operation!=1u&&f->operation!=2u)return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if(f->operation==1u){
        uint64_t pcs,insert;uint8_t rectangle[16]={0};
        if(!o)return win_window_finish_result(p,f,0u,info);
        if(value){win_window_discard_tree(p,f->handle,0u);return win_window_finish_result(p,f,0u,info);}
        if(!win_load(p,f->data+96u,width,&pcs)||!win_load(p,f->data+96u+width,width,&insert))
            return XXEMUL_STATUS_ADDRESS_FAULT;
        if(pcs!=f->data||insert)return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if(!xxemul_windows_memory_access(p,f->data+80u,sizeof(rectangle),1u,1))return XXEMUL_STATUS_ADDRESS_FAULT;
        status=win_window_cbt_apply(p,o,f->data,f->create_initial,f->cbt_wide);
        if(status!=XXEMUL_STATUS_OK)return status;
        win_put32(rectangle+8u,(uint32_t)o->width);win_put32(rectangle+12u,(uint32_t)o->height);
        if(!win_write(p,f->data+80u,rectangle,sizeof(rectangle)))return XXEMUL_STATUS_ADDRESS_FAULT;
    }else{
        int tree;
        if(!o)return win_window_finish_result(p,f,f->result,info);
        if(value)return win_window_finish_result(p,f,0u,info);
        tree=win_window_destroy_tree_check(p,f->handle,f);
        if(tree<0)return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if(!tree){p->last_error=8u;return win_window_finish_result(p,f,0u,info);}
        o->destroying=1u;
        f->phase=WIN_WINDOW_DESTROY_OWNED_PHASE;
    }
    return win_window_invoke(p,f,info);
}
static xxemul_status win_window_return(xxemul_windows *p,xxemul_step_info *info)
{
    win_window_frame *f=win_window_current(p);
    xxemul *e=p->emulator;
    uint8_t width=win_word_size(e);
    uint64_t value=e->x86.gpr[0],result;
    unsigned i;
    static const unsigned nv32[]={
        3,5,6,7
    }
    ,nv64[]={
        3,5,6,7,12,13,14,15
    };
    if(f&&f->operation==2u&&(f->phase==2u||f->phase==WIN_WINDOW_DESTROY_OWNED_PHASE)){
        if(e->x86.gpr[4]!=f->caller.gpr[4])return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if(!win_window_frame_object(p,f))return win_window_finish_result(p,f,f->result,info);
        return win_window_destroy_next(p,f,info);
    }
    if(!f||e->x86.gpr[4]!=f->call_sp+(width==8u?8u:f->operation==WIN_WINDOW_ENUMERATE_OPERATION?12u:20u))return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    for(i=0;i<(width==8u?8u:4u);i++){
        unsigned r=width==8u?nv64[i]:nv32[i];
        if(e->x86.gpr[r]!=f->caller.gpr[r])return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    if(width==8u&&memcmp(e->x86.xmm[6],f->caller.xmm[6],10u*16u))return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (f->operation == WIN_WINDOW_ENUMERATE_OPERATION)
        return (uint32_t)value ? win_window_invoke(p, f, info) : win_window_finish_result(p, f, 0u, info);
    if (f->operation == WIN_WINDOW_CHECK_RADIO_OPERATION) return win_window_invoke(p, f, info);
    if (f->operation == WIN_WINDOW_DISABLE_OPERATION) {
        win_gui_object *window = win_window_frame_object(p, f);
        if (!f->phase && window && !window->destroying) {
            int changed = !(window->style & 0x08000000u);
            win_window_disable_state(p, window);
            if (changed && window->procedure) {
                f->phase = 1u;
                f->procedure = window->procedure;
                f->message = 0x000au; /* WM_ENABLE, wParam FALSE */
                return win_window_invoke(p, f, info);
            }
        }
        result = f->result;
    }
    else if(f->operation==7u){
        /* The region transfer is committed before notification. A callback may
         * replace it or destroy the window; the outer frame never reinstalls it. */
        if(!f->phase&&win_window_at(p,f->handle)){
            f->phase=1u;
            return win_window_invoke(p,f,info);
        }
        result=1u;
    }
    else if(f->operation==5u){
        if(!win_window_frame_object(p,f)){
            p->last_error=1400u;
            result=0;
            goto finished;
        }
        if(!f->phase){
            win_gui_object *o=win_window_frame_object(p,f);uint64_t flags;xxemul_status status;
            if(!win_load(p,f->data+width*2u+16u,4u,&flags))return XXEMUL_STATUS_ADDRESS_FAULT;
            /* The real callback may edit WINDOWPOS or install a hook. Recheck
             * both before position_apply commits geometry or visibility. */
            status=win_window_position_supported(p,(uint32_t)flags,o->wide);
            if(status!=XXEMUL_STATUS_OK)return status;
            if(!win_window_position_apply(p,f)){
                result=0;
                goto finished;
            }
            f->phase=1;
            return win_window_invoke(p,f,info);
        }
        result=1;
    }
    else if(f->operation==6u){
        if(!f->phase&&!(f->result&1u)){
            f->phase=1;
            return win_window_invoke(p,f,info);
        }
        result=0;
    }
    else if(f->operation==1u){
        if(!win_window_frame_object(p,f)){
            f->failed=1;
            result=0;
            goto finished;
        }
        if(f->phase==5u&&win_window_notify_next(p,f))return win_window_invoke(p,f,info);
        if(f->phase==0u&&!value){
            win_window_frame_object(p,f)->destroying=1;
            f->failed=1;
            f->operation=2u;
            f->cbt_state=2u;
            f->result=0;
            f->phase=2u;
            return win_window_destroy_next(p,f,info);
        }
        if(f->phase==2u&&(width==8u?value==UINT64_MAX:(uint32_t)value==UINT32_MAX)){
            win_window_frame_object(p,f)->destroying=1;
            f->failed=1;
            f->operation=2u;
            f->cbt_state=2u;
            f->result=0;
            f->phase=1u;
            return win_window_invoke(p,f,info);
        }
        if(f->phase<2u||f->phase==3u){
            ++f->phase;
            return win_window_invoke(p,f,info);
        }
        if(!f->failed&&f->phase==2u&&win_window_notifies_parent(p,win_window_frame_object(p,f))){
            f->phase=5u;
            return win_window_invoke(p,f,info);
        }
        result=f->failed?0u:f->handle;
        win_gui_object *created = win_window_frame_object(p, f);
        if (result && created && (created->ex_style & 0x40u)) {
            win_gui_object *client = win_hwnd_at(p, created->parent);
            if (client && client->class_ordinal == WIN_GUI_MDI_ORDINAL) client->mdi_active = result;
        }
        if(f->failed){
            win_window_release(p,f->handle);
            p->last_error=1407u;
        }
    }
    else if(f->operation==2u){
        if(!win_window_frame_object(p,f)){
            result=f->result;
            goto finished;
        }
        if(f->phase==0u){
            if(win_window_notify_next(p,f))return win_window_invoke(p,f,info);
            f->phase=1u;
            return win_window_invoke(p,f,info);
        }
        if(f->phase==1u)return win_window_destroy_next(p,f,info);
        result=f->result;
        win_window_release(p,f->handle);
        if(f->failed)p->last_error=1407u;
    }
    else if(f->operation==8u){
        if(!value){
            result=f->result;
            if (f->message == 0x000fu) {
                win_gui_object *window = win_window_frame_object(p, f);
                if (window) win_window_validate_paint(p, window);
            }
            if(f->message==0x10u||f->message==0x30u||f->message==0x31u){
                win_gui_object *o=win_window_frame_object(p,f);xxemul_status status;
                if(!o)return win_window_finish_result(p,f,0u,info);
                status=win_dialog_default_message(p,f->handle,f->object_generation,(uint32_t)f->message,f->wparam,f->lparam,o->wide,&result);
                if(status!=XXEMUL_STATUS_OK)return status;
            }
        }
        else if(!f->fixed_result)result=value;
        else{
            win_gui_object *o=win_window_frame_object(p,f);
            if(!o||!o->extra)return win_window_finish_result(p,f,0u,info);
            if(!win_load(p,o->extra,width,&result))return XXEMUL_STATUS_ADDRESS_FAULT;
        }
    }
    else result=f->operation==4u?((uint32_t)value!=0u):f->fixed_result?f->result:value;
    finished:
    return win_window_finish_result(p,f,result,info);
}
static int win_window_stock_button(const win_gui_object *object)
{
    static const uint16_t name[] = {'B', 'u', 't', 't', 'o', 'n', 0};
    return object && !object->destroying &&
        (object->class_ordinal == 0x80u || object->delegates_button ||
         (!object->class_ordinal && win_reg_name_equal(object->class_name, name)));
}

static unsigned win_window_button_check_limit(const win_gui_object *button)
{
    if (!win_window_stock_button(button)) return 0u;
    switch (button->style & 0x0fu) {
    case 2u: case 3u: case 4u: case 9u:
        return 1u; /* BS_CHECKBOX, BS_AUTOCHECKBOX, BS_RADIOBUTTON, BS_AUTORADIOBUTTON */
    case 5u: case 6u:
        return 2u; /* BS_3STATE, BS_AUTO3STATE */
    default:
        return 0u;
    }
}

static void win_window_button_set_check(win_gui_object *button, uint64_t check)
{
    unsigned limit = win_window_button_check_limit(button);
    if (!limit) return;
    button->button_check_state = (uint8_t)(check < limit ? check : limit);
    unsigned type = button->style & 0x0fu;
    if (type == 4u || type == 9u) {
        if (button->button_check_state) button->style |= 0x00010000u; /* WS_TABSTOP */
        else button->style &= ~0x00010000u;
    }
}

static int win_window_button_group_peer(const win_gui_object *button, const win_gui_object *peer)
{
    return peer->active && !peer->destroying && (peer->style & 0x40000000u) && peer->parent == button->parent;
}

static void win_window_button_auto_check(xxemul_windows *process, win_gui_object *button)
{
    unsigned type = button->style & 0x0fu;
    if (type == 3u || type == 6u) {
        win_window_button_set_check(button, (button->button_check_state + 1u) % (type == 3u ? 2u : 3u));
        return;
    }
    if (type != 9u || !win_window_stock_button(button)) return;
    uint64_t first = 0u, end = UINT64_MAX;
    /* Creation order is the modeled sibling tab order. WS_GROUP starts the
     * next group even when its first control is not a radio button. */
    for (size_t i = 0; i < WIN_GUI_OBJECTS; ++i) {
        win_gui_object *peer = &process->gui_objects[i];
        if (!win_window_button_group_peer(button, peer) || !(peer->style & 0x00020000u)) continue;
        if (peer->generation <= button->generation && peer->generation > first) first = peer->generation;
        if (peer->generation > button->generation && peer->generation < end) end = peer->generation;
    }
    for (size_t i = 0; i < WIN_GUI_OBJECTS; ++i) {
        win_gui_object *peer = &process->gui_objects[i];
        unsigned peer_type = peer->style & 0x0fu;
        if (peer != button && win_window_button_group_peer(button, peer) &&
            peer->generation >= first && peer->generation < end && (peer_type == 4u || peer_type == 9u))
            win_window_button_set_check(peer, 0u);
    }
    win_window_button_set_check(button, 1u);
}

static int win_window_button_message(win_gui_object *button, uint32_t message, uint64_t wparam, uint64_t *result)
{
    if (!win_window_stock_button(button)) return 0;
    if (message == 0x00f0u) { /* BM_GETCHECK */
        *result = win_window_button_check_limit(button) ? button->button_check_state : 0u;
        return 1;
    }
    if (message == 0x00f1u) { /* BM_SETCHECK */
        win_window_button_set_check(button, wparam);
        *result = 0u;
        return 1;
    }
    return 0;
}

static int win_listbox_text_order(const uint16_t *left, const uint16_t *right)
{
    for (; win_reg_fold(*left) == win_reg_fold(*right); ++left, ++right)
        if (!*left) return 0;
    return (int)win_reg_fold(*left) - (int)win_reg_fold(*right);
}

static int win_window_stock_listbox(const win_gui_object *list)
{
    static const uint16_t name[] = {'L', 'i', 's', 't', 'B', 'o', 'x', 0};
    return list->class_ordinal == 0x83u || (!list->class_ordinal && win_reg_name_equal(list->class_name, name));
}

static int win_window_listbox_message(xxemul_windows *process, win_gui_object *list, const uint64_t *arg,
                                      int wide, int combo, uint64_t *result, xxemul_status *status)
{
    uint32_t message = (uint32_t)arg[1];
    uint32_t index = (uint32_t)arg[2];
    int has_strings = !(list->style & 0x30u) || (list->style & (combo ? 0x0200u : 0x0040u));
    switch (message) {
    case 0x0180u: /* LB_ADDSTRING */
    case 0x0181u: { /* LB_INSERTSTRING */
        win_listbox_item item = {0};
        if (has_strings) {
            xxemul_status read = win_gui_read_whole_text(process, arg[3], wide, &item.text, &item.length);
            if (read != XXEMUL_STATUS_OK) {
                if (read == XXEMUL_STATUS_ADDRESS_FAULT) *status = read;
                *result = UINT64_MAX - 1u; /* LB_ERRSPACE */
                return 1;
            }
        } else if (combo || !(list->style & 0x2000u)) { /* LBS_NODATA */
            item.data = arg[3];
        }
        if (message == 0x0180u || index == UINT32_MAX) index = list->listbox_count;
        if (index > list->listbox_count) {
            free(item.text);
            *result = UINT64_MAX; /* LB_ERR */
            return 1;
        }
        if (message == 0x0180u && has_strings && (list->style & (combo ? 0x0100u : 0x0002u))) { /* CBS_SORT / LBS_SORT */
            index = 0u;
            while (index < list->listbox_count && win_listbox_text_order(item.text, list->listbox_items[index].text) >= 0) ++index;
        }
        if (list->listbox_count == list->listbox_capacity) {
            const uint32_t max_items = 4096u;
            uint32_t capacity = list->listbox_capacity ? 2u * list->listbox_capacity : 16u;
            win_listbox_item *items = capacity <= max_items ? realloc(list->listbox_items, capacity * sizeof(*items)) : NULL;
            if (!items) {
                free(item.text);
                *result = UINT64_MAX - 1u;
                return 1;
            }
            list->listbox_items = items;
            list->listbox_capacity = capacity;
        }
        if (index < list->listbox_count)
            memmove(&list->listbox_items[index + 1u], &list->listbox_items[index],
                    (list->listbox_count - index) * sizeof(item));
        list->listbox_items[index] = item;
        ++list->listbox_count;
        if (combo && list->combo_selection > index) ++list->combo_selection;
        *result = index;
        return 1;
    }
    case 0x0182u: /* LB_DELETESTRING */
        *result = UINT64_MAX;
        if (index < list->listbox_count) {
            --list->listbox_count;
            free(list->listbox_items[index].text);
            if (index < list->listbox_count)
                memmove(&list->listbox_items[index], &list->listbox_items[index + 1u],
                        (list->listbox_count - index) * sizeof(*list->listbox_items));
            if (combo && list->combo_selection == index + 1u) {
                list->combo_selection = 0u;
                if (has_strings) list->text[0] = 0u;
            } else if (combo && list->combo_selection > index + 1u) {
                --list->combo_selection;
            }
            *result = list->listbox_count;
        }
        return 1;
    case 0x0184u: /* LB_RESETCONTENT */
        win_listbox_release(list);
        if (combo) {
            list->combo_selection = 0u;
            if (has_strings) list->text[0] = 0u;
        }
        *result = 0u;
        return 1;
    case 0x0185u: { /* LB_SETSEL */
        uint32_t selected = (uint32_t)arg[3];
        *result = UINT64_MAX;
        if (!(list->style & 0x0808u)) return 1; /* LBS_EXTENDEDSEL | LBS_MULTIPLESEL */
        if (selected == UINT32_MAX) {
            for (size_t i = 0u; i < list->listbox_count; ++i) list->listbox_items[i].selected = (uint8_t)(arg[2] != 0u);
        } else {
            if (selected >= list->listbox_count) return 1;
            list->listbox_items[selected].selected = (uint8_t)(arg[2] != 0u);
        }
        *result = 0u;
        return 1;
    }
    case 0x0187u: /* LB_GETSEL */
        *result = index < list->listbox_count ? list->listbox_items[index].selected : UINT64_MAX;
        return 1;
    case 0x0189u: /* LB_GETTEXT */
    case 0x018au: /* LB_GETTEXTLEN */
        *result = UINT64_MAX;
        if (index >= list->listbox_count) return 1;
        if (!has_strings) {
            uint8_t width = win_word_size(process->emulator);
            if (message == 0x0189u && !win_store(process, arg[3], width, list->listbox_items[index].data))
                *status = XXEMUL_STATUS_ADDRESS_FAULT;
            *result = width;
        } else if (message == 0x0189u) {
            *status = win_gui_write_text(process, list->listbox_items[index].text, arg[3], list->listbox_items[index].length + 1u, wide, result);
        } else {
            *result = list->listbox_items[index].length;
        }
        return 1;
    case 0x018bu: /* LB_GETCOUNT */
        *result = list->listbox_count;
        return 1;
    case 0x0198u: { /* LB_GETITEMRECT */
        uint8_t rectangle[16] = {0};
        *result = UINT64_MAX;
        if (index >= list->listbox_count) return 1;
        /* ListBox rows use the modeled 16-pixel stock font height. */
        win_put32(rectangle + 4u, index * 16u);
        win_put32(rectangle + 8u, (uint32_t)list->width);
        win_put32(rectangle + 12u, (index + 1u) * 16u);
        if (!win_write(process, arg[3], rectangle, sizeof(rectangle))) *status = XXEMUL_STATUS_ADDRESS_FAULT;
        else *result = 0u;
        return 1;
    }
    case 0x0199u: /* LB_GETITEMDATA */
        *result = index < list->listbox_count ? list->listbox_items[index].data : UINT64_MAX;
        return 1;
    case 0x019au: /* LB_SETITEMDATA */
        *result = 0u;
        if (index == UINT32_MAX) {
            for (size_t i = 0u; i < list->listbox_count; ++i) list->listbox_items[i].data = arg[3];
        } else if (index < list->listbox_count) {
            list->listbox_items[index].data = arg[3];
        } else *result = UINT64_MAX;
        return 1;
    case 0x01a2u: { /* LB_FINDSTRINGEXACT */
        uint16_t *pattern;
        uint32_t length;
        *result = UINT64_MAX;
        if (!has_strings || (index != UINT32_MAX && index >= list->listbox_count)) return 1;
        xxemul_status read = win_gui_read_whole_text(process, arg[3], wide, &pattern, &length);
        if (read == XXEMUL_STATUS_ADDRESS_FAULT) *status = read;
        if (read != XXEMUL_STATUS_OK) return 1;
        for (size_t i = 0u; i < list->listbox_count; ++i) {
            if (++index >= list->listbox_count) index = 0u;
            if (win_listbox_text_order(pattern, list->listbox_items[index].text) == 0) {
                *result = index;
                break;
            }
        }
        free(pattern);
        return 1;
    }
    default:
        return 0;
    }
}

static int win_window_combobox_message(xxemul_windows *process, win_gui_object *object, uint32_t message,
                                       uint64_t wparam, uint64_t lparam, int wide, uint64_t *result, xxemul_status *status)
{
    static const uint16_t name[] = {'C', 'o', 'm', 'b', 'o', 'B', 'o', 'x', 0};
    uint64_t args[4] = {0u, 0u, wparam, lparam};
    uint32_t index = (uint32_t)wparam;
    if (object->class_ordinal != 0x85u && (object->class_ordinal || !win_reg_name_equal(object->class_name, name))) return 0;
    switch (message) {
    case 0x0143u: args[1] = 0x0180u; break; /* CB_ADDSTRING */
    case 0x0144u: args[1] = 0x0182u; break; /* CB_DELETESTRING */
    case 0x0146u: args[1] = 0x018bu; break; /* CB_GETCOUNT */
    case 0x0147u: /* CB_GETCURSEL */
        *result = object->combo_selection ? object->combo_selection - 1u : UINT64_MAX;
        return 1;
    case 0x0148u: args[1] = 0x0189u; break; /* CB_GETLBTEXT */
    case 0x0149u: args[1] = 0x018au; break; /* CB_GETLBTEXTLEN */
    case 0x014au: args[1] = 0x0181u; break; /* CB_INSERTSTRING */
    case 0x014bu: args[1] = 0x0184u; break; /* CB_RESETCONTENT */
    case 0x014eu: /* CB_SETCURSEL */
        *result = UINT64_MAX;
        if (index >= object->listbox_count && index != UINT32_MAX) return 1;
        object->combo_selection = index + 1u;
        if (!(object->style & 0x30u) || (object->style & 0x0200u)) {
            if (index == UINT32_MAX) object->text[0] = 0u;
            else (void)win_gui_store_text(object, object->listbox_items[index].text, object->listbox_items[index].length);
        }
        if (index != UINT32_MAX) *result = index;
        return 1;
    case 0x0150u: args[1] = 0x0199u; break; /* CB_GETITEMDATA */
    case 0x0151u: args[1] = 0x019au; break; /* CB_SETITEMDATA */
    case 0x0158u: args[1] = 0x01a2u; break; /* CB_FINDSTRINGEXACT */
    default: return 0;
    }
    return win_window_listbox_message(process, object, args, wide, 1, result, status);
}

static int win_window_listbox_try_step(xxemul_windows *process, xxemul_step_info *info, xxemul_status *status)
{
    xxemul *emulator = process->emulator;
    uint64_t ip = emulator->x86.ip, arguments[4], result = 0u, return_address;
    int wide = ip == win_gui_stock_listbox_procedure(process, 1);
    if (!wide && ip != win_gui_stock_listbox_procedure(process, 0)) return 0;
    *status = XXEMUL_STATUS_ADDRESS_FAULT;
    for (size_t i = 0u; i < 4u; ++i)
        if (!win_get_arg(process, (unsigned)i, &arguments[i])) return 1;

    /* A guest class can forward messages to this procedure even when its
     * registered name and atom differ from those of the stock ListBox. */
    win_gui_object *list = win_hwnd_at(process, arguments[0]);
    *status = XXEMUL_STATUS_OK;
    /* A guest subclass calling the stock procedure uses ListBox styles,
     * even if its registered class is named something else. */
    if (!list || !win_window_listbox_message(process, list, arguments, wide, 0, &result, status)) {
        uint64_t fallback = win_resolve_entry(process, "user32.dll", wide ? "DefWindowProcW" : "DefWindowProcA", NULL);
        if (!fallback) {
            *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            return 1;
        }
        emulator->x86.ip = fallback;
    } else if (*status == XXEMUL_STATUS_OK) {
        uint8_t width = win_word_size(emulator);
        if (!win_load(process, emulator->x86.gpr[XXEMUL_X86_RSP], width, &return_address)) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        emulator->x86.ip = return_address;
        emulator->x86.gpr[XXEMUL_X86_RSP] += width == 8u ? 8u : 20u;
        emulator->x86.gpr[XXEMUL_X86_RAX] = result;
    }
    if (info) info->next_address = emulator->x86.ip;
    return 1;
}

static win_window_frame *win_window_button_notify(xxemul_windows *process, win_gui_object *button)
{
    /* A registered guest subclass can delegate to the stock Button procedure. */
    if (!button || button->destroying || (button->style & 0x08000000u)) return NULL;
    win_window_button_auto_check(process, button);
    win_gui_object *parent = win_hwnd_at(process, button->parent);
    if (!parent || parent->destroying || !parent->procedure || parent->owner_id != button->owner_id) return NULL;
    win_window_frame *notification = win_window_request(process, button->parent, 3u);
    if (notification) {
        notification->message = 0x0111u; /* WM_COMMAND with BN_CLICKED */
        notification->wparam = button->id & 0xffffu;
        notification->lparam = win_window_handle(process, button);
        notification->fixed_result = 1u;
        notification->result = 0u;
    }
    return notification;
}

static win_gui_object *win_window_button_capture(xxemul_windows *process)
{
    win_gui_object *button = win_hwnd_at(process, process->gui_pressed_control);
    return button && !button->destroying && button->generation == process->gui_pressed_generation ? button : NULL;
}

static win_gui_object *win_window_capture(xxemul_windows *process)
{
    win_gui_object *window = win_hwnd_at(process, process->gui_capture);
    return window && !window->destroying && window->generation == process->gui_capture_generation ? window : NULL;
}

static win_gui_object *win_device_target(xxemul_windows *);
static win_gui_object *win_device_hit(xxemul_windows *, win_gui_object *, int64_t, int64_t, int);
static int win_device_key_down(const xxemul_windows *, uint8_t);

static int win_window_button_contains(const win_gui_object *button, uint64_t lparam)
{
    int x = (int16_t)(uint16_t)lparam;
    int y = (int16_t)(uint16_t)(lparam >> 16u);
    return x >= 0 && y >= 0 && x < button->width && y < button->height;
}

static int win_window_button_try_step(xxemul_windows *process, xxemul_step_info *info, xxemul_status *status)
{
    xxemul *emulator = process->emulator;
    uint64_t ip = emulator->x86.ip;
    int wide = ip == process->runtime_base + WIN_BUTTON_PROC_W_OFFSET;
    if (!wide && ip != process->runtime_base + WIN_BUTTON_PROC_A_OFFSET) return 0;

    uint64_t handle, message, lparam, return_address;
    unsigned width = win_word_size(emulator);
    *status = XXEMUL_STATUS_ADDRESS_FAULT;
    if (!win_get_arg(process, 0u, &handle) || !win_get_arg(process, 1u, &message) ||
        !win_get_arg(process, 3u, &lparam) ||
        !win_load(process, emulator->x86.gpr[XXEMUL_X86_RSP], width, &return_address)) return 1;

    win_window_frame *notification = NULL;
    win_gui_object *button = win_hwnd_at(process, handle);
    if (button && button->owner_id != process->threads[process->thread_current].id) button = NULL;
    if (button) button->delegates_button = 1u;
    win_gui_object *captured = win_window_button_capture(process);
    switch ((uint32_t)message) {
    case 0x0201u: /* WM_LBUTTONDOWN */
        if (button && !button->destroying && !(button->style & 0x08000000u) &&
            win_window_button_contains(button, lparam)) {
            process->gui_pressed_control = handle;
            process->gui_pressed_generation = button->generation;
            (void)win_window_set_focus(process, handle);
        }
        break;
    case 0x0202u: /* WM_LBUTTONUP */
        if (button && button == captured) {
            process->gui_pressed_control = 0u;
            if (win_window_button_contains(button, lparam)) notification = win_window_button_notify(process, button);
        }
        break;
    case 0x001fu: /* WM_CANCELMODE */
    case 0x0215u: /* WM_CAPTURECHANGED */
        if (button && button == captured) process->gui_pressed_control = 0u;
        break;
    default: {
        uint64_t fallback = win_resolve_entry(process, "user32.dll", wide ? "DefWindowProcW" : "DefWindowProcA", NULL);
        if (!fallback) return 1;
        emulator->x86.ip = fallback;
        if (info) info->next_address = fallback;
        *status = XXEMUL_STATUS_OK;
        return 1;
    }
    }

    emulator->x86.ip = return_address;
    emulator->x86.gpr[XXEMUL_X86_RSP] += width == 8u ? 8u : 20u;
    emulator->x86.gpr[XXEMUL_X86_RAX] = 0u;
    if (info) info->next_address = return_address;
    *status = XXEMUL_STATUS_OK;
    if (notification) {
        process->window_pending = 0u;
        notification->caller = emulator->x86;
        *status = win_window_invoke(process, notification, info);
    }
    return 1;
}

#include "xxemul_windows_tab.inc"
#include "xxemul_windows_tree.inc"

/* The guest desktop has a fixed 96-DPI profile. A sizing frame includes
 * the padded border on systems with a composited desktop. */
static uint32_t win_frame_size(const xxemul_windows *process)
{
    return win_version(process)->major >= 6u ? 8u : 4u;
}

static uint32_t win_caption_size(const xxemul_windows *process)
{
    return win_version(process)->major >= 6u ? 23u : 19u;
}

static xxemul_status win_adjust_window_rect(xxemul_windows *process, const uint64_t *arg, uint32_t ex_style, uint64_t *result)
{
    const uint32_t style = (uint32_t)arg[1];
    uint32_t border = 0u, above = arg[2] ? 19u : 0u;
    uint8_t bytes[16];
    if (!arg[0]) { process->last_error = 87u; return XXEMUL_STATUS_OK; }
    if (!win_read(process, arg[0], bytes, sizeof(bytes))) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (style & 0x40000u) border = win_frame_size(process); /* WS_THICKFRAME */
    else if ((style & 0x400000u) || (ex_style & 1u)) border = 3u; /* dialog frame */
    else if (style & 0x800000u) border = 1u;
    if ((ex_style & 0x100u) && border < 3u) border += 2u; /* WS_EX_WINDOWEDGE */
    else if ((ex_style & 0x20000u) && !border) border = 1u; /* WS_EX_STATICEDGE */
    if (ex_style & 0x200u) border += 2u; /* WS_EX_CLIENTEDGE */
    if ((style & 0xc00000u) == 0xc00000u) above += (ex_style & 0x80u) ? 17u : win_caption_size(process);
    win_put32(bytes, win_le32(bytes) - border);
    win_put32(bytes + 4u, win_le32(bytes + 4u) - border - above);
    win_put32(bytes + 8u, win_le32(bytes + 8u) + border);
    win_put32(bytes + 12u, win_le32(bytes + 12u) + border);
    if (!win_write(process, arg[0], bytes, sizeof(bytes))) return XXEMUL_STATUS_ADDRESS_FAULT;
    *result = 1u;
    return XXEMUL_STATUS_OK;
}

#include "xxemul_windows_mdi.inc"
#include "xxemul_windows_menus.inc"
#include "xxemul_windows_scroll.inc"

static int win_window_call(xxemul_windows *p,const char *name,const uint64_t *arg,uint64_t *result,xxemul_status *status)
{
    uint8_t width=win_word_size(p->emulator);win_gui_object *o;win_window_frame *f;size_t i;
    *status=XXEMUL_STATUS_OK;
    uint64_t converted[12];
    const uint64_t *mdi = NULL;
    if (win_equal(name, "DefFrameProcA") || win_equal(name, "DefFrameProcW")) {
        converted[0] = arg[0]; converted[1] = arg[2]; converted[2] = arg[3]; converted[3] = arg[4];
        name = win_suffix(name, "W") ? "DefWindowProcW" : "DefWindowProcA";
        arg = converted;
    } else if (win_equal(name, "DefMDIChildProcA") || win_equal(name, "DefMDIChildProcW")) {
        name = win_suffix(name, "W") ? "DefWindowProcW" : "DefWindowProcA";
    } else if (win_equal(name, "CreateMDIWindowA") || win_equal(name, "CreateMDIWindowW")) {
        win_gui_object *client = win_hwnd_at(p, arg[7]);
        if (!client || client->class_ordinal != WIN_GUI_MDI_ORDINAL) { p->last_error = 1400u; return 1; }
        mdi = arg;
        converted[0] = 0x40u; /* WS_EX_MDICHILD */
        converted[1] = arg[0];
        converted[2] = arg[1];
        converted[3] = (uint32_t)arg[2] | 0x54000000u; /* WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS */
        if (!(client->style & 1u)) converted[3] |= 0x00cf0000u; /* Default child frame unless MDIS_ALLCHILDSTYLES */
        for (i = 4u; i <= 8u; ++i) converted[i] = arg[i - 1u];
        converted[9] = client->mdi_next_id++;
        converted[10] = arg[8];
        converted[11] = 0u;
        name = win_suffix(name, "W") ? "CreateWindowExW" : "CreateWindowExA";
        arg = converted;
    }
    if (win_scroll_call(p, name, arg, result, status)) return 1;
    if (win_equal(name, "AdjustWindowRect") || win_equal(name, "AdjustWindowRectEx")) {
        *status = win_adjust_window_rect(p, arg, win_suffix(name, "Ex") ? (uint32_t)arg[3] : 0u, result);
        return 1;
    }
    if (win_equal(name, "GetMenuStringA") || win_equal(name, "GetMenuStringW")) {
        o = win_gui_at(p, arg[0]);
        if (!o || o->kind != WIN_GUI_MENU) { p->last_error = 1401u; return 1; }
        const win_menu_item *item = win_find_menu_item(p, &o, (uint32_t)arg[1], (arg[4] & 0x400u) != 0u, 0u);
        if (!item) { p->last_error = 1456u; return 1; }
        if (!arg[2] || !(uint32_t)arg[3]) {
            for (i = 0u; i < 255u && item->text[i]; ++i) {}
            *result = i;
        } else if ((int32_t)arg[3] > 0) {
            *status = win_gui_write_text(p, item->text, arg[2], (uint32_t)arg[3], win_suffix(name, "W"), result);
        }
        return 1;
    }
    if (win_equal(name, "IntersectRect")) {
        uint8_t a[16], b[16], intersection[16] = {0};
        int32_t edges[4];
        if (!arg[0] || !arg[1] || !arg[2]) return 1;
        if (!win_read(p, arg[1], a, sizeof(a)) || !win_read(p, arg[2], b, sizeof(b))) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        for (i = 0u; i < 4u; ++i) {
            int32_t x = (int32_t)win_le32(a + i * 4u), y = (int32_t)win_le32(b + i * 4u);
            edges[i] = (i < 2u ? x > y : x < y) ? x : y;
        }
        *result = edges[0] < edges[2] && edges[1] < edges[3];
        if (*result)
            for (i = 0u; i < 4u; ++i) win_put32(intersection + i * 4u, (uint32_t)edges[i]);
        if (!win_write(p, arg[0], intersection, sizeof(intersection))) *status = XXEMUL_STATUS_ADDRESS_FAULT;
        return 1;
    }
    if (win_equal(name, "EqualRect") || win_equal(name, "IsRectEmpty") || win_equal(name, "InflateRect")) {
        uint8_t first[16], second[16];
        if (!arg[0] || (win_equal(name, "EqualRect") && !arg[1])) return 1;
        if (!win_read(p, arg[0], first, sizeof(first)) || (win_equal(name, "EqualRect") && !win_read(p, arg[1], second, sizeof(second)))) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        if (win_equal(name, "EqualRect")) *result = memcmp(first, second, sizeof(first)) == 0;
        else if (win_equal(name, "IsRectEmpty"))
            *result = (int32_t)win_le32(first) >= (int32_t)win_le32(first + 8u) || (int32_t)win_le32(first + 4u) >= (int32_t)win_le32(first + 12u);
        else {
            win_put32(first, win_le32(first) - (uint32_t)arg[1]);
            win_put32(first + 4u, win_le32(first + 4u) - (uint32_t)arg[2]);
            win_put32(first + 8u, win_le32(first + 8u) + (uint32_t)arg[1]);
            win_put32(first + 12u, win_le32(first + 12u) + (uint32_t)arg[2]);
            if (!win_write(p, arg[0], first, sizeof(first))) *status = XXEMUL_STATUS_ADDRESS_FAULT;
            else *result = 1u;
        }
        return 1;
    }
    if (win_equal(name, "OffsetRect")) {
        uint8_t rectangle[16];
        uint32_t dx = (uint32_t)arg[1], dy = (uint32_t)arg[2];
        if (!arg[0]) return 1;
        if (!win_read(p, arg[0], rectangle, sizeof(rectangle))) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        win_put32(rectangle, win_le32(rectangle) + dx);
        win_put32(rectangle + 4u, win_le32(rectangle + 4u) + dy);
        win_put32(rectangle + 8u, win_le32(rectangle + 8u) + dx);
        win_put32(rectangle + 12u, win_le32(rectangle + 12u) + dy);
        if (!win_write(p, arg[0], rectangle, sizeof(rectangle))) *status = XXEMUL_STATUS_ADDRESS_FAULT;
        else *result = 1u;
        return 1;
    }
    if (win_equal(name, "PtInRect")) {
        uint8_t rectangle[16];
        int32_t x = (int32_t)arg[1];
        int32_t y = (int32_t)(width == 8u ? arg[1] >> 32u : arg[2]);
        if (!win_read(p, arg[0], rectangle, sizeof(rectangle))) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        *result = x >= (int32_t)win_le32(rectangle) && x < (int32_t)win_le32(rectangle + 8u) &&
                  y >= (int32_t)win_le32(rectangle + 4u) && y < (int32_t)win_le32(rectangle + 12u);
        return 1;
    }
    if (win_equal(name, "CopyRect") || win_equal(name, "SetRectEmpty")) {
        uint8_t rectangle[16] = {0};
        if ((win_equal(name, "CopyRect") && !win_read(p, arg[1], rectangle, sizeof(rectangle))) ||
            !win_write(p, arg[0], rectangle, sizeof(rectangle))) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        *result = 1u;
        return 1;
    }
    if (win_equal(name, "SetTimer") || win_equal(name, "KillTimer")) {
        win_window_timer_set(p, arg, win_equal(name, "SetTimer"), result);
        return 1;
    }
    if (win_equal(name, "EnumChildWindows") || win_equal(name, "EnumWindows") || win_equal(name, "EnumThreadWindows")) {
        int of_thread = win_equal(name, "EnumThreadWindows");
        int child = of_thread || win_equal(name, "EnumChildWindows");
        uint64_t parent = child && !of_thread ? arg[0] : 0u;
        uint64_t callback = arg[child];
        if (parent && !win_hwnd_at(p, parent)) {
            p->last_error = 1400u;
            return 1;
        }
        if (!callback) {
            p->last_error = 87u;
            return 1;
        }
        if (p->emulator->arch != XXEMUL_ARCH_X86) {
            *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            return 1;
        }
        f = win_window_request(p, parent, WIN_WINDOW_ENUMERATE_OPERATION);
        if (f) {
            f->procedure = callback;
            f->lparam = arg[child + 1];
            f->enumeration_generation = p->gui_generation;
            f->enumeration_thread = of_thread ? (uint32_t)arg[0] : 0u;
        }
        return 1;
    }
    if (win_equal(name, "BeginDeferWindowPos") || win_equal(name, "DeferWindowPos") || win_equal(name, "EndDeferWindowPos"))
        return win_window_defer_position(p, name, arg, result, status);
    if (win_equal(name, "MoveWindow")) {
        uint64_t position[] = {arg[0], 0u, arg[1], arg[2], arg[3], arg[4], (uint32_t)arg[5] ? 0x14u : 0x1cu};
        f = win_window_request_position(p, position, status);
        if (f) f->repaint_after_move = (uint32_t)arg[5] != 0u;
        return 1;
    }
    if (win_equal(name, "SetWindowPos")) {
        (void)win_window_request_position(p, arg, status);
        return 1;
    }
    if(win_equal(name,"CreateWindowExA")||win_equal(name,"CreateWindowExW")){
        uint32_t error;int wide=win_suffix(name,"W");uint64_t h;uint8_t cs[168]={0};unsigned off;
        const win_gui_stock_class *stock;
        uint64_t class_instance = arg[10] ? arg[10] : p->image_base;
        win_gui_class *c = win_gui_class_find(p, class_instance, arg[1], wide, &error, &stock);
        if (!c && !stock) {p->last_error=error;return 1;}
        const int message_only = (width == 8u ? arg[8] : (uint64_t)(int64_t)(int32_t)arg[8]) == WIN_MESSAGE_HWND;
        uint64_t message_arguments[12];
        if (message_only) { /* HWND_MESSAGE: never shown or enumerated */
            memcpy(message_arguments, arg, sizeof(message_arguments));
            message_arguments[8] = 0u;
            message_arguments[3] &= ~UINT64_C(0x10000000);
            arg = message_arguments;
        }
        if(arg[8]&&!win_hwnd_at(p,arg[8])){p->last_error=1400u;return 1;}
        if(arg[8]&&win_hwnd_at(p,arg[8])->owner_id!=p->threads[p->thread_current].id){*status=XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;return 1;}
        if(p->emulator->arch!=XXEMUL_ARCH_X86){*status=XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;return 1;}
        *status=win_cbt_event_supported(p,3,wide);if(*status!=XXEMUL_STATUS_OK)return 1;
        int child = ((uint32_t)arg[3] & 0x40000000u) != 0;
        if (stock && child && !arg[8]) {p->last_error=1406u;return 1;}
        int procedure_wide = c ? c->wide : wide;
        *status=win_cbt_event_supported(p,3,procedure_wide);if(*status!=XXEMUL_STATUS_OK)return 1;
        uint64_t procedure;
        if (c) procedure = c->procedure;
        else if (stock->ordinal == 0x80u) procedure = win_gui_stock_button_procedure(p, wide);
        else if (stock->ordinal == 0x81u) procedure = win_gui_stock_edit_procedure(p, wide);
        else if (stock->ordinal == 0x83u) procedure = win_gui_stock_listbox_procedure(p, wide);
        else if (stock->ordinal == WIN_GUI_TAB_ORDINAL) procedure = win_gui_stock_tab_procedure(p, wide);
        else if (stock->ordinal == WIN_GUI_TREE_ORDINAL) procedure = win_gui_stock_tree_procedure(p, wide);
        else if (stock->ordinal == WIN_GUI_RICHEDIT_ORDINAL) procedure = win_gui_stock_richedit_procedure(p, wide);
        else procedure = win_resolve_entry(p, "user32.dll", wide ? "DefWindowProcW" : "DefWindowProcA", NULL);
        if (!procedure) {p->last_error=8u;return 1;}
        h=win_gui_new(p,stock && child ? WIN_GUI_CONTROL : WIN_GUI_WINDOW,arg[8]);if(!h){p->last_error=8u;return 1;}o=win_hwnd_at(p,h);
        uint16_t *title;
        uint32_t title_length;
        *status = win_gui_read_whole_text(p, arg[2], wide, &title, &title_length);
        if (*status != XXEMUL_STATUS_OK) {
            memset(o, 0, sizeof(*o));
            return 1;
        }
        (void)win_gui_store_text(o, title, title_length);
        free(title);
        if (c) {
            memcpy(o->class_name, c->name, sizeof(c->name));
            o->class_ordinal = c->atom;
            o->class_style = c->style;
        } else {
            for (size_t letter = 0; stock->name[letter]; ++letter)
                o->class_name[letter] = (uint8_t)stock->name[letter];
            o->class_ordinal = stock->ordinal;
            o->stock_procedure = procedure;
            if (stock->ordinal == WIN_GUI_PROGRESS_ORDINAL) { o->maximum = 100; o->increment = 10; }
            if (stock->ordinal == WIN_GUI_MDI_ORDINAL && arg[11]) {
                uint64_t first;
                if (!win_load(p, arg[11] + width, 4u, &first)) {
                    free(o->long_text);
                    memset(o, 0, sizeof(*o));
                    *status = XXEMUL_STATUS_ADDRESS_FAULT;
                    return 1;
                }
                o->mdi_next_id = (uint32_t)first;
            }
        }
        o->message_only = (uint8_t)message_only;
        o->procedure=procedure;o->instance=arg[10];o->owner_id=p->threads[p->thread_current].id;
        o->style=(uint32_t)arg[3];o->ex_style=(uint32_t)arg[0];o->wide=(uint8_t)procedure_wide;o->menu=child?0u:arg[9];o->id=child?(uint32_t)arg[9]:0u;o->x=(int32_t)arg[4]==INT32_MIN?0:(int32_t)arg[4];o->y=(int32_t)arg[5]==INT32_MIN?0:(int32_t)arg[5];
        o->width=(int32_t)arg[6]==INT32_MIN?640:(int32_t)arg[6];o->height=(int32_t)arg[7]==INT32_MIN?480:(int32_t)arg[7];o->visible=(o->style&0x10000000u)!=0;
        if(o->width<0||o->height<0){memset(o,0,sizeof(*o));p->last_error=87u;return 1;}
        if(c&&c->window_extra){o->extra=win_heap_alloc(p,c->window_extra);if(!o->extra){win_window_release(p,h);p->last_error=8u;return 1;}memset(p->emulator->region_data+(size_t)(o->extra-p->emulator->region_address),0,c->window_extra);win_find_allocation(p,o->extra)->heap_owner=UINT64_MAX;}
        f=win_window_request(p,h,1u);if(!f){win_window_release(p,h);return 1;}f->data=win_heap_alloc(p,sizeof(cs));if(!f->data){memset(f,0,sizeof(*f));p->window_pending=0;win_window_release(p,h);p->last_error=8u;return 1;}
        win_find_allocation(p,f->data)->heap_owner=UINT64_MAX;
        if(width==8u){win_put64(cs,arg[11]);win_put64(cs+8,arg[10]);win_put64(cs+16,arg[9]);win_put64(cs+24,arg[8]);off=32;}else{win_put32(cs,(uint32_t)arg[11]);win_put32(cs+4,(uint32_t)arg[10]);win_put32(cs+8,(uint32_t)arg[9]);win_put32(cs+12,(uint32_t)arg[8]);off=16;}
        win_put32(cs+off,(uint32_t)o->height);win_put32(cs+off+4,(uint32_t)o->width);win_put32(cs+off+8,(uint32_t)o->y);win_put32(cs+off+12,(uint32_t)o->x);win_put32(cs+off+16,o->style);
        if(width==8u){win_put64(cs+56,arg[2]);win_put64(cs+64,arg[1]);win_put32(cs+72,(uint32_t)arg[0]);}else{win_put32(cs+36,(uint32_t)arg[2]);win_put32(cs+40,(uint32_t)arg[1]);win_put32(cs+44,(uint32_t)arg[0]);}
        win_put32(cs+88,(uint32_t)o->width);win_put32(cs+92,(uint32_t)o->height);
        if (mdi) win_mdi_create_data(cs, width, f->data, mdi);
        memcpy(f->create_initial,cs,width==8u?80u:48u);f->cbt_wide=(uint8_t)wide;
        if(width==8u)win_put64(cs+96u,f->data);else win_put32(cs+96u,(uint32_t)f->data);
        if(!win_write(p,f->data,cs,sizeof(cs))){win_allocation_release(p, win_find_allocation(p, f->data));memset(f,0,sizeof(*f));p->window_pending=0;win_window_release(p,h);*status=XXEMUL_STATUS_ADDRESS_FAULT;return 1;}*result=h;return 1;
    }
    if(win_equal(name,"DestroyWindow")||(win_prefix(name,"DefWindowProc")&&(uint32_t)arg[1]==0x10u)){
        o=win_hwnd_at(p,arg[0]);if(!o||o->owner_id!=p->threads[p->thread_current].id){p->last_error=1400u;return 1;}
        if(o->destroying){*result=1;return 1;}
        {int tree=win_window_destroy_tree(p,arg[0]);if(tree<0){*status=XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;return 1;}if(!tree){p->last_error=8u;return 1;}}
        *status=win_cbt_event_supported(p,4,o->wide);if(*status!=XXEMUL_STATUS_OK)return 1;
        f=win_window_request(p,arg[0],2u);if(f){f->cbt_wide=o->wide;f->phase=WIN_WINDOW_DESTROY_OWNED_PHASE;f->result=win_equal(name,"DestroyWindow")?1u:0u;*result=f->result;}return 1;
    }
    if(win_prefix(name,"DefWindowProc")&&(uint32_t)arg[1]==0x47u){
        uint64_t flags;o=win_hwnd_at(p,arg[0]);if(!o){p->last_error=1400u;return 1;}
        if(!win_load(p,arg[3]+width*2u+16u,4u,&flags)){*status=XXEMUL_STATUS_ADDRESS_FAULT;return 1;}
        if((flags&3u)!=3u){f=win_window_request(p,arg[0],6u);if(f){f->result=flags;f->phase=(flags&2u)?1u:0u;}}return 1;
    }
    if(win_prefix(name,"DefWindowProc")){
        o=win_hwnd_at(p,arg[0]);if(!o){p->last_error=1400u;return 1;}
        if ((uint32_t)arg[1] == 0x000fu) {
            win_window_validate_paint(p, o);
            return 1;
        }
        if (o->class_ordinal == WIN_GUI_MDI_ORDINAL && win_mdi_message(p, o, arg, result, status)) return 1;
        if (win_window_progress_message(o, (uint32_t)arg[1], arg[2], arg[3], result)) return 1;
        if (win_window_button_message(o, (uint32_t)arg[1], arg[2], result)) return 1;
        if (o->class_ordinal == 0x85u && win_window_combobox_message(p, o, (uint32_t)arg[1], arg[2], arg[3],
                                                                    win_suffix(name, "W"), result, status)) return 1;
        if (win_window_stock_listbox(o) && win_window_listbox_message(p, o, arg, win_suffix(name, "W"), 0, result, status)) return 1;
        if ((uint32_t)arg[1] == 0x00f5u && win_window_stock_button(o)) { /* BM_CLICK */
            (void)win_window_button_notify(p, o);
            return 1;
        }
        if((uint32_t)arg[1]==0x81u)*result=1u;
        else if((uint32_t)arg[1]==0xcu||(uint32_t)arg[1]==0xdu||(uint32_t)arg[1]==0xeu||
                (o->stock_procedure && ((uint32_t)arg[1]==0x30u||(uint32_t)arg[1]==0x31u)))
            return (*status=win_gui_message(p,arg[0],(uint32_t)arg[1],arg[2],arg[3],win_suffix(name,"W"),result)),1;
        return 1;
    }
    if(win_equal(name,"GetFocus")){*result=win_window_focus_handle(p);return 1;}
    if(win_equal(name,"GetCapture")){
        o=win_window_button_capture(p);
        if(!o)o=win_window_capture(p);
        if(o&&o->owner_id==p->threads[p->thread_current].id)*result=win_window_handle(p,o);
        return 1;
    }
    if (win_equal(name, "SetCapture") || win_equal(name, "ReleaseCapture")) {
        const int release = win_equal(name, "ReleaseCapture");
        win_gui_object *previous = win_window_capture(p), *window = release ? NULL : win_hwnd_at(p, arg[0]);
        if (release) *result = 1u;
        else if (previous) *result = win_window_handle(p, previous);
        if (window && window->owner_id != p->threads[p->thread_current].id) window = NULL;
        p->gui_capture = window ? win_window_handle(p, window) : 0u;
        p->gui_capture_generation = window ? window->generation : 0u;
        return 1;
    }
    if (win_equal(name, "GetKeyState")) {
        *result = win_device_key_down(p, (uint8_t)arg[0]) ? UINT32_C(0xffff8000) : 0u;
        return 1;
    }
    if (win_equal(name, "WindowFromPoint")) {
        const int packed = win_word_size(p->emulator) == 8u;
        const int32_t x = (int32_t)(uint32_t)arg[0], y = packed ? (int32_t)(uint32_t)(arg[0] >> 32u) : (int32_t)(uint32_t)arg[1];
        win_gui_object *root = win_device_target(p);
        o = root ? win_device_hit(p, root, x, y, 1) : NULL;
        if (o) *result = win_window_handle(p, o);
        return 1;
    }
    if(win_equal(name,"SetFocus")){
        uint64_t previous=win_window_focus_handle(p);
        if(win_window_set_focus(p,arg[0]))*result=previous;
        return 1;
    }
    if (win_equal(name, "GetActiveWindow") || win_equal(name, "GetForegroundWindow")) {
        uint64_t focus = win_window_focus_handle(p);
        if (win_equal(name, "GetForegroundWindow")) {
            const win_gui_object *foreground = win_hwnd_at(p, p->gui_input_focus);
            if (foreground && !foreground->destroying && foreground->generation == p->gui_input_focus_generation)
                focus = p->gui_input_focus;
        }
        *result = win_window_focus_root(p, focus);
        return 1;
    }
    if (win_equal(name, "SetActiveWindow") || win_equal(name, "SetForegroundWindow")) {
        int foreground = win_equal(name, "SetForegroundWindow");
        uint64_t previous = win_window_focus_root(p, win_window_focus_handle(p));
        uint64_t target = win_window_focus_root(p, arg[0]);
        if ((arg[0] && !target) || (foreground && !target)) {
            p->last_error = 1400u;
            return 1;
        }
        if (win_window_set_focus(p, target)) *result = foreground ? 1u : previous;
        return 1;
    }
    if (win_equal(name, "InvalidateRect")) {
        if (!arg[0]) {
            *result = 1u;
            for (size_t index = 0u; index < WIN_GUI_OBJECTS; ++index) {
                o = win_hwnd_at(p, UINT64_C(0x10000) + index);
                if (o && !o->destroying && !win_window_invalidate(p, o, NULL, (uint32_t)arg[2] != 0u)) *result = 0u;
            }
            return 1;
        }
        o = win_hwnd_at(p, arg[0]);
        if (!o || o->destroying) {
            p->last_error = 1400u;
            return 1;
        }
        win_region_rect rectangle;
        if (arg[1]) {
            uint8_t bytes[16];
            if (!win_read(p, arg[1], bytes, sizeof(bytes))) {
                p->last_error = 998u;
                return 1;
            }
            rectangle = (win_region_rect){(int32_t)win_le32(bytes), (int32_t)win_le32(bytes + 4u),
                (int32_t)win_le32(bytes + 8u), (int32_t)win_le32(bytes + 12u)};
        }
        *result = (uint64_t)win_window_invalidate(p, o, arg[1] ? &rectangle : NULL, (uint32_t)arg[2] != 0u);
        return 1;
    }
    if (win_equal(name, "GetUpdateRect") || win_equal(name, "ValidateRgn")) {
        o = win_hwnd_at(p, arg[0]);
        if (!o || o->destroying) {
            p->last_error = 1400u;
            return 1;
        }
        if (win_equal(name, "ValidateRgn")) {
            if (arg[1]) {
                p->last_error = 50u;
                return 1;
            }
            win_window_validate_paint(p, o);
            *result = 1u;
            return 1;
        }
        int dirty = o->paint_pending && win_window_visible_client(p, o);
        if (arg[1]) {
            win_region_rect area = dirty ? o->paint_rect : (win_region_rect){0};
            uint8_t bytes[16];
            win_put32(bytes, (uint32_t)area.left);
            win_put32(bytes + 4u, (uint32_t)area.top);
            win_put32(bytes + 8u, (uint32_t)area.right);
            win_put32(bytes + 12u, (uint32_t)area.bottom);
            if (!win_write(p, arg[1], bytes, sizeof(bytes))) {
                p->last_error = 998u;
                return 1;
            }
        }
        *result = (uint64_t)dirty;
        return 1;
    }
    if(win_equal(name,"ShowWindow")||win_equal(name,"UpdateWindow")){
        o=win_hwnd_at(p,arg[0]);if(!o){p->last_error=1400u;return 1;}*result=win_equal(name,"ShowWindow")?o->visible:1u;
        if(win_equal(name,"ShowWindow")){
            uint32_t command=(uint32_t)arg[1];
            if (win_window_show_needs_activation(p, arg[0], o, command) && win_window_current_thread_cbt(p)) {
                *status = win_cbt_event_supported(p, 5, o->wide);
                if (*status != XXEMUL_STATUS_OK) return 1;
                f = win_window_request(p, arg[0], WIN_WINDOW_SHOW_OPERATION);
                if (f) {
                    f->wparam = command;
                    f->result = *result;
                    f->cbt_wide = o->wide;
                }
                return 1;
            }
            if (!win_window_show_state(p, arg[0], o, command, 1)) return 1;
        }
        f=win_window_request(p,arg[0],3u);if(f){f->message=win_equal(name,"ShowWindow")?0x18u:0xfu;f->wparam=win_equal(name,"ShowWindow")?o->visible:0;f->fixed_result=1;f->result=*result;}return 1;
    }
    if(win_equal(name,"PostMessageA")||win_equal(name,"PostMessageW")){*result=win_window_post(p,arg[0],(uint32_t)arg[1],arg[2],arg[3]);return 1;}
    if(win_equal(name,"PostQuitMessage")){win_window_wait *w=&p->window_waits[p->thread_current];win_handle *event=win_handle_at(p,w->event);++w->generation;w->quit_pending=1;w->quit_code=(uint32_t)arg[0];if(event)event->signaled=1;return 1;}
    if (win_equal(name, "GetDoubleClickTime")) { *result = 500u; return 1; }
    if(win_equal(name,"WaitMessage")){
        win_window_wait *w=&p->window_waits[p->thread_current];if(w->generation!=w->observed){w->observed=w->generation;*result=1;return 1;}
        if(!w->event)w->event=win_create_sync(p,WIN_HANDLE_EVENT,1u,0u,0u);if(!w->event){p->last_error=8u;return 1;}w->wait_only=1;p->window_wait_pending=1;return 1;
    }
    if(win_equal(name,"GetMessageA")||win_equal(name,"GetMessageW")||win_equal(name,"PeekMessageA")||win_equal(name,"PeekMessageW")){
        int peek = win_prefix(name, "Peek"), remove = !peek || (arg[4] & 1u), got;
        if (peek && (arg[4] & ~UINT64_C(3))) { p->last_error = 87u; return 1; }
        got = win_window_message_get(p, arg, remove, result);
        if (got > 0) win_getmessage_hook_pending(p, arg[0], remove);
        if (peek) { *result = got > 0; return 1; }
        if (got) return 1;
        {win_window_wait *w=&p->window_waits[p->thread_current];if(!w->event)w->event=win_create_sync(p,WIN_HANDLE_EVENT,1u,0u,0u);if(!w->event){*result=UINT32_MAX;return 1;}memcpy(w->arguments,arg,4u*sizeof(*arg));w->wait_only=0;p->window_wait_pending=1;}return 1;
    }
    if(win_equal(name,"DispatchMessageA")||win_equal(name,"DispatchMessageW")){
        uint64_t h,msg,wp,lp;if(!win_load(p,arg[0],width,&h)||!win_load(p,arg[0]+(width==8u?8u:4u),4u,&msg)||!win_load(p,arg[0]+(width==8u?16u:8u),width,&wp)||!win_load(p,arg[0]+(width==8u?24u:12u),width,&lp)){*status=XXEMUL_STATUS_ADDRESS_FAULT;return 1;}
        if(!h||msg==0x12u)return 1;o=win_hwnd_at(p,h);if(!o||o->owner_id!=p->threads[p->thread_current].id){p->last_error=1400u;return 1;}
        f=win_window_request(p,h,3u);if(f){f->message=msg;f->wparam=wp;f->lparam=lp;}return 1;
    }
    if(win_equal(name,"TranslateMessage")){
        uint64_t msg;if(!win_load(p,arg[0]+(width==8u?8u:4u),4u,&msg)){*status=XXEMUL_STATUS_ADDRESS_FAULT;return 1;}
        if(msg>=0x100u&&msg<=0x109u){
            /* The display input adapter queues committed text separately. */
            if(p->device_enabled)*result=msg==0x100u||msg==0x101u||msg==0x104u||msg==0x105u;
            else *status=XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        }
        return 1;
    }
    if(win_equal(name,"CreateMenu")||win_equal(name,"CreatePopupMenu")){*result=win_gui_new(p,WIN_GUI_MENU,0u);if(!*result)p->last_error=8u;return 1;}
    if (win_menu_edit(p, name, arg, result, status)) return 1;
    if (win_equal(name, "GetSystemMenu")) {
        o = win_hwnd_at(p, arg[0]);
        if (o) *result = win_system_menu(p, o, (uint32_t)arg[1] != 0u);
        else p->last_error = 1400u;
        return 1;
    }
    if (win_equal(name, "DrawMenuBar")) {
        o = win_hwnd_at(p, arg[0]);
        if (o) *result = win_window_invalidate(p, o, NULL, 0);
        else p->last_error = 1400u;
        return 1;
    }
    if (win_equal(name, "IsMenu")) {
        o = win_gui_at(p, arg[0]);
        *result = o && o->kind == WIN_GUI_MENU;
        return 1;
    }
    if(win_equal(name,"SetMenu")){o=win_hwnd_at(p,arg[0]);if(!o){p->last_error=1400u;return 1;}if(arg[1]){win_gui_object *m=win_gui_at(p,arg[1]);if(!m||m->kind!=WIN_GUI_MENU||(m->parent&&m->parent!=arg[0])){p->last_error=1401u;return 1;}}{win_gui_object *old=win_gui_at(p,o->menu);if(old&&old->kind==WIN_GUI_MENU)old->parent=0;}o->menu=arg[1];if(arg[1])win_gui_at(p,arg[1])->parent=arg[0];*result=1;return 1;}
    if(win_equal(name,"GetMenu")){o=win_hwnd_at(p,arg[0]);if(o)*result=o->menu;else p->last_error=1400u;return 1;}
    if (win_equal(name, "DestroyMenu")) {
        o = win_gui_at(p, arg[0]);
        if (!o || o->kind != WIN_GUI_MENU) { p->last_error = 1401u; return 1; }
        win_gui_object *parent = win_gui_at(p, o->parent);
        if (parent) {
            if (parent->system_menu == arg[0]) parent->system_menu = 0u;
            if (parent->menu == arg[0]) parent->menu = 0u;
            for (i = 0u; i < parent->menu_count; ++i) {
                win_menu_item *entry = &parent->menu_items[i];
                if ((entry->flags & 0x10u) && entry->id == arg[0]) {
                    --parent->menu_count;
                    memmove(entry, entry + 1, (parent->menu_count - i) * sizeof(*entry));
                    break;
                }
            }
        }
        win_menu_release(p, arg[0], 0u);
        *result = 1u;
        return 1;
    }
    return 0;
}
