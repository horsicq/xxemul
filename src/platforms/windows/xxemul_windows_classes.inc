/* Process-local guest window classes. No host windows or procedure calls are
 * manufactured here: successful registration retains the actual guest class. */
static win_gui_class *win_gui_object_class(xxemul_windows *p,const win_gui_object *o)
{
    size_t i;
    for(i=0;i<WIN_GUI_CLASSES;i++)if(p->gui_classes[i].active&&p->gui_classes[i].atom==o->class_ordinal)
        return &p->gui_classes[i];
    return NULL;
}

typedef struct win_gui_stock_class {
    const char *name;
    uint16_t ordinal;
} win_gui_stock_class;
#define WIN_GUI_PROGRESS_ORDINAL 0x100u
#define WIN_GUI_TAB_ORDINAL 0x101u
#define WIN_GUI_TREE_ORDINAL 0x102u
#define WIN_GUI_RICHEDIT_ORDINAL 0x103u
#define WIN_GUI_MDI_ORDINAL 0x104u

/* Private guest WndProc addresses, outside the modeled USER32 export table. */
#define WIN_TAB_PROC_A_OFFSET UINT64_C(0x8e20)
#define WIN_TAB_PROC_W_OFFSET UINT64_C(0x8e30)
#define WIN_BUTTON_PROC_A_OFFSET UINT64_C(0x8e40)
#define WIN_BUTTON_PROC_W_OFFSET UINT64_C(0x8e50)
#define WIN_BUTTON_CLASS_NAME_OFFSET UINT64_C(0x8e60)
#define WIN_TAB_CLASS_NAME_OFFSET UINT64_C(0x8e78)
#define WIN_LISTBOX_PROC_A_OFFSET UINT64_C(0x9600)
#define WIN_LISTBOX_PROC_W_OFFSET UINT64_C(0x9610)
#define WIN_LISTBOX_CLASS_NAME_OFFSET UINT64_C(0x9620)
#define WIN_TREE_PROC_A_OFFSET UINT64_C(0x9660)
#define WIN_TREE_PROC_W_OFFSET UINT64_C(0x9670)
#define WIN_TREE_CLASS_NAME_OFFSET UINT64_C(0x9680)
#define WIN_RICHEDIT_PROC_A_OFFSET UINT64_C(0x96b0)
#define WIN_RICHEDIT_PROC_W_OFFSET UINT64_C(0x96c0)
#define WIN_RICHEDIT_CLASS_NAME_OFFSET UINT64_C(0x96d0)
#define WIN_EDIT_PROC_A_OFFSET UINT64_C(0x9700)
#define WIN_EDIT_PROC_W_OFFSET UINT64_C(0x9710)
#define WIN_EDIT_CLASS_NAME_OFFSET UINT64_C(0x9720)
_Static_assert(WIN_TAB_PROC_A_OFFSET >= 0x85a0u && WIN_BUTTON_CLASS_NAME_OFFSET + 24u <= WIN_TAB_CLASS_NAME_OFFSET &&
               WIN_TAB_CLASS_NAME_OFFSET + 48u <= WIN_CBT_RETURN_OFFSET,
               "Stock class storage must fit in the reserved runtime region");
_Static_assert(WIN_LISTBOX_PROC_A_OFFSET + WIN_THUNK_STRIDE <= WIN_LISTBOX_PROC_W_OFFSET &&
               WIN_LISTBOX_PROC_W_OFFSET + WIN_THUNK_STRIDE <= WIN_LISTBOX_CLASS_NAME_OFFSET &&
               WIN_LISTBOX_CLASS_NAME_OFFSET + 24u <= WIN_TREE_PROC_A_OFFSET,
               "Stock ListBox procedure and name must fit in the reserved runtime region");
_Static_assert(WIN_TREE_PROC_A_OFFSET + WIN_THUNK_STRIDE <= WIN_TREE_PROC_W_OFFSET &&
               WIN_TREE_PROC_W_OFFSET + WIN_THUNK_STRIDE <= WIN_TREE_CLASS_NAME_OFFSET &&
               WIN_TREE_CLASS_NAME_OFFSET + 48u <= WIN_RICHEDIT_PROC_A_OFFSET,
               "Stock TreeView procedure and name must fit in the reserved runtime region");
_Static_assert(WIN_RICHEDIT_PROC_A_OFFSET + WIN_THUNK_STRIDE <= WIN_RICHEDIT_PROC_W_OFFSET &&
               WIN_RICHEDIT_PROC_W_OFFSET + WIN_THUNK_STRIDE <= WIN_RICHEDIT_CLASS_NAME_OFFSET &&
               WIN_RICHEDIT_CLASS_NAME_OFFSET + 48u <= WIN_EDIT_PROC_A_OFFSET,
               "Stock RichEdit procedure and name must fit in the reserved runtime region");
_Static_assert(WIN_EDIT_PROC_A_OFFSET + WIN_THUNK_STRIDE <= WIN_EDIT_PROC_W_OFFSET &&
               WIN_EDIT_PROC_W_OFFSET + WIN_THUNK_STRIDE <= WIN_EDIT_CLASS_NAME_OFFSET &&
               WIN_EDIT_CLASS_NAME_OFFSET + 24u <= 0x10000u,
               "Stock Edit procedure and name must fit in the reserved runtime region");

static uint64_t win_gui_stock_button_procedure(const xxemul_windows *process, int wide)
{
    return process->runtime_base + (wide ? WIN_BUTTON_PROC_W_OFFSET : WIN_BUTTON_PROC_A_OFFSET);
}

static uint64_t win_gui_stock_tab_procedure(const xxemul_windows *process, int wide)
{
    return process->runtime_base + (wide ? WIN_TAB_PROC_W_OFFSET : WIN_TAB_PROC_A_OFFSET);
}

static uint64_t win_gui_stock_listbox_procedure(const xxemul_windows *process, int wide)
{
    return process->runtime_base + (wide ? WIN_LISTBOX_PROC_W_OFFSET : WIN_LISTBOX_PROC_A_OFFSET);
}

static uint64_t win_gui_stock_tree_procedure(const xxemul_windows *process, int wide)
{
    return process->runtime_base + (wide ? WIN_TREE_PROC_W_OFFSET : WIN_TREE_PROC_A_OFFSET);
}

static uint64_t win_gui_stock_richedit_procedure(const xxemul_windows *process, int wide)
{
    return process->runtime_base + (wide ? WIN_RICHEDIT_PROC_W_OFFSET : WIN_RICHEDIT_PROC_A_OFFSET);
}

static uint64_t win_gui_stock_edit_procedure(const xxemul_windows *process, int wide)
{
    return process->runtime_base + (wide ? WIN_EDIT_PROC_W_OFFSET : WIN_EDIT_PROC_A_OFFSET);
}

static int win_gui_stock_class_info(xxemul_windows *process, const win_gui_stock_class *stock, uint64_t instance,
                                   int wide, win_gui_class *value)
{
    int tab = stock->ordinal == WIN_GUI_TAB_ORDINAL;
    int tree = stock->ordinal == WIN_GUI_TREE_ORDINAL;
    int rich = stock->ordinal == WIN_GUI_RICHEDIT_ORDINAL;
    int edit = stock->ordinal == 0x81u;
    int listbox = stock->ordinal == 0x83u;
    uint8_t names[48] = {0};
    uint64_t address = process->runtime_base + (tab ? WIN_TAB_CLASS_NAME_OFFSET : WIN_BUTTON_CLASS_NAME_OFFSET);
    if (listbox) address = process->runtime_base + WIN_LISTBOX_CLASS_NAME_OFFSET;
    if (tree) address = process->runtime_base + WIN_TREE_CLASS_NAME_OFFSET;
    if (rich) address = process->runtime_base + WIN_RICHEDIT_CLASS_NAME_OFFSET;
    if (edit) address = process->runtime_base + WIN_EDIT_CLASS_NAME_OFFSET;
    size_t ansi_size = tab || tree || rich ? 16u : 8u;
    for (size_t i = 0u; stock->name[i]; ++i) {
        names[i] = (uint8_t)stock->name[i];
        names[ansi_size + i * 2u] = names[i];
    }
    if (!win_write(process, address, names, ansi_size * 3u)) return 0;
    memset(value, 0, sizeof(*value));
    value->style = tab ? 0x400bu : 0x408bu; /* CS_GLOBALCLASS | CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW, plus CS_PARENTDC for button. */
    value->procedure = tab ? win_gui_stock_tab_procedure(process, wide) : win_gui_stock_button_procedure(process, wide);
    if (listbox) {
        value->style = 0x4088u; /* CS_GLOBALCLASS | CS_PARENTDC | CS_DBLCLKS */
        value->procedure = win_gui_stock_listbox_procedure(process, wide);
    }
    if (tree) {
        value->style = 0x400bu; /* CS_GLOBALCLASS | CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW */
        value->procedure = win_gui_stock_tree_procedure(process, wide);
    }
    if (rich) {
        value->style = 0x4008u; /* CS_GLOBALCLASS | CS_DBLCLKS */
        value->procedure = win_gui_stock_richedit_procedure(process, wide);
    }
    if (edit) {
        value->style = 0x4088u; /* CS_GLOBALCLASS | CS_PARENTDC | CS_DBLCLKS */
        value->procedure = win_gui_stock_edit_procedure(process, wide);
    }
    value->window_extra = win_word_size(process->emulator);
    value->instance = instance;
    value->strings = address;
    return 1;
}

static const win_gui_stock_class *win_gui_stock_class_find(xxemul_windows *process, const uint16_t *name)
{
    static const win_gui_stock_class classes[] = {
        {"Button", 0x80u}, {"Edit", 0x81u}, {"Static", 0x82u},
        {"ListBox", 0x83u}, {"ScrollBar", 0x84u}, {"ComboBox", 0x85u}, {"MDICLIENT", WIN_GUI_MDI_ORDINAL},
        {"RichEdit", WIN_GUI_RICHEDIT_ORDINAL}, {"msctls_progress32", WIN_GUI_PROGRESS_ORDINAL}, {"SysTabControl32", WIN_GUI_TAB_ORDINAL},
        {"SysTreeView32", WIN_GUI_TREE_ORDINAL}
    };
    for (size_t i = 0; i < sizeof(classes) / sizeof(classes[0]); ++i) {
        uint16_t class_name[24] = {0};
        for (size_t j = 0; classes[i].name[j]; ++j) class_name[j] = (uint8_t)classes[i].name[j];
        if (!win_reg_name_equal(name, class_name)) continue;
        if (classes[i].ordinal == WIN_GUI_PROGRESS_ORDINAL && !(process->gui_common_controls & 0x20u)) return NULL;
        if (classes[i].ordinal == WIN_GUI_TAB_ORDINAL && !(process->gui_common_controls & 0x08u)) return NULL;
        if (classes[i].ordinal == WIN_GUI_TREE_ORDINAL && !(process->gui_common_controls & 0x02u)) return NULL;
        if (classes[i].ordinal == WIN_GUI_RICHEDIT_ORDINAL && !win_find_module(process, "riched32.dll", 0)) return NULL;
        return &classes[i];
    }
    return NULL;
}

static win_gui_class *win_gui_registered_class(xxemul_windows *process, uint64_t instance,
                                              uint16_t atom, const uint16_t *name)
{
    for (size_t i = 0u; i < WIN_GUI_CLASSES; ++i) {
        win_gui_class *c = &process->gui_classes[i];
        if (!c->active || (c->instance != instance && !(c->style & 0x4000u))) continue;
        if (atom ? c->atom == atom : win_reg_name_equal(c->name, name)) return c;
    }
    return NULL;
}

static win_gui_class *win_gui_class_find(xxemul_windows *process, uint64_t instance,
                                       uint64_t selector, int wide, uint32_t *error,
                                       const win_gui_stock_class **stock)
{
    uint16_t name[256]; uint16_t atom = selector <= 0xffffu ? (uint16_t)selector : 0u;
    *error = 1411u;
    if (stock) *stock = NULL;
    if (!atom) {
        uint32_t read_error = win_reg_name(process, selector, wide, name, 256u, 0);
        if (read_error || !name[0]) { *error = read_error == 998u ? 998u : 87u; return NULL; }
    }
    win_gui_class *c = win_gui_registered_class(process, instance, atom, name);
    if (c) return c;
    if (stock && !atom) *stock = win_gui_stock_class_find(process, name);
    return NULL;
}

static int win_gui_class_call(xxemul_windows *process, const char *api,
                              const uint64_t *arg, uint64_t *result)
{
    int wide = win_suffix(api, "W"); uint8_t width = win_word_size(process->emulator);
    int extended = win_equal(api, "RegisterClassExA") || win_equal(api, "RegisterClassExW") ||
        win_equal(api, "GetClassInfoExA") || win_equal(api, "GetClassInfoExW");
    unsigned size = width == 8u ? (extended ? 80u : 72u) : (extended ? 48u : 40u);
    unsigned proc_offset = width == 8u ? 8u : (extended ? 8u : 4u);
    unsigned extra_offset = width == 8u ? 16u : (extended ? 12u : 8u);
    unsigned instance_offset = width == 8u ? 24u : (extended ? 20u : 16u);
    uint32_t error; win_gui_class *c; size_t i;
    if (win_equal(api, "RegisterClassA") || win_equal(api, "RegisterClassW") ||
        win_equal(api, "RegisterClassExA") || win_equal(api, "RegisterClassExW")) {
        win_gui_class value; uint8_t strings[1536] = {0}; uint64_t fields[6], loaded, menu;
        uint16_t menu_name[256] = {0}; unsigned slot;
        memset(&value, 0, sizeof(value));
        if (!win_memory_span(process, arg[0], size) || !win_load(process, arg[0], 4u, &loaded)) {
            process->last_error = 998u; return 1;
        }
        if (extended && loaded != size) { process->last_error = 87u; return 1; }
        if (extended && !win_load(process, arg[0] + 4u, 4u, &loaded)) { process->last_error = 998u; return 1; }
        value.style = (uint32_t)loaded;
        if (!win_load(process, arg[0] + proc_offset, width, &value.procedure) ||
            !win_load(process, arg[0] + extra_offset, 4u, &loaded)) { process->last_error = 998u; return 1; }
        value.class_extra = (uint32_t)loaded;
        if (!win_load(process, arg[0] + extra_offset + 4u, 4u, &loaded)) { process->last_error = 998u; return 1; }
        value.window_extra = (uint32_t)loaded;
        for (i = 0u; i < 6u; ++i)
            if (!win_load(process, arg[0] + instance_offset + i * width, width, &fields[i])) {
                process->last_error = 998u; return 1;
            }
        value.instance = fields[0] ? fields[0] : process->image_base;
        value.icon = fields[1]; value.cursor = fields[2]; value.brush = fields[3]; menu = fields[4];
        if (extended && !win_load(process, arg[0] + instance_offset + 6u * width, width, &value.small_icon)) {
            process->last_error = 998u; return 1;
        }
        error = fields[5] <= 0xffffu ? 87u : win_reg_name(process, fields[5], wide, value.name, 256u, 0);
        if (error || !value.name[0] || !value.procedure || !win_memory_span(process, value.procedure, 1u) ||
            value.class_extra > 4096u || value.window_extra > 4096u) {
            process->last_error = error == 998u ? 998u : 87u; return 1;
        }
        for (slot = 0u; slot < WIN_GUI_CLASSES; ++slot) {
            c = &process->gui_classes[slot];
            if (c->active && win_reg_name_equal(c->name, value.name) &&
                (c->instance == value.instance || (c->style & 0x4000u) || (value.style & 0x4000u))) {
                process->last_error = 1410u; return 1;
            }
        }
        for (slot = 0u; slot < WIN_GUI_CLASSES && process->gui_classes[slot].active; ++slot) {}
        if (slot == WIN_GUI_CLASSES || process->gui_class_sequence >= 0x4000u) { process->last_error = 8u; return 1; }
        if (menu > 0xffffu) {
            error = win_reg_name(process, menu, wide, menu_name, 256u, 0);
            if (error) { process->last_error = error == 998u ? 998u : 87u; return 1; }
            value.menu_named = 1u;
        } else value.menu_atom = menu;
        for (i = 0u; i < 256u; ++i) {
            strings[i] = win_reg_unansi(value.name[i]); win_put16(strings + 256u + i * 2u, value.name[i]);
            strings[768u + i] = win_reg_unansi(menu_name[i]); win_put16(strings + 1024u + i * 2u, menu_name[i]);
        }
        value.strings = win_heap_alloc(process, sizeof(strings) + value.class_extra);
        if (!value.strings) { process->last_error = 8u; return 1; }
        /* These are class-owned strings, not a caller HeapAlloc block. */
        { win_allocation *allocation = win_find_allocation(process, value.strings); if (allocation) allocation->heap_owner = UINT64_MAX; }
        if (!win_write(process, value.strings, strings, sizeof(strings))) {
            win_allocation *allocation = win_find_allocation(process, value.strings);
            if (allocation) win_allocation_release(process, allocation);
            process->last_error = 998u; return 1;
        }
        if (value.class_extra) memset(process->emulator->region_data + (size_t)(value.strings + sizeof(strings) - process->emulator->region_address), 0, value.class_extra);
        value.active = 1u; value.wide = (uint8_t)wide; value.atom = (uint16_t)(0xc000u + process->gui_class_sequence++);
        process->gui_classes[slot] = value; *result = value.atom; return 1;
    }
    if (win_equal(api, "GetClassInfoA") || win_equal(api, "GetClassInfoW") ||
        win_equal(api, "GetClassInfoExA") || win_equal(api, "GetClassInfoExW")) {
        uint8_t output[80] = {0}; uint64_t fields[6], caller_size;
        win_gui_class stock_info;
        const win_gui_stock_class *stock;
        c = win_gui_class_find(process, arg[0], arg[1], wide, &error, &stock);
        if (!c && (!stock || (stock->ordinal != 0x80u && stock->ordinal != 0x81u && stock->ordinal != 0x83u && stock->ordinal != WIN_GUI_TAB_ORDINAL &&
                              stock->ordinal != WIN_GUI_TREE_ORDINAL && stock->ordinal != WIN_GUI_RICHEDIT_ORDINAL) ||
                   process->emulator->arch != XXEMUL_ARCH_X86)) {
            process->last_error = error; return 1;
        }
        if (!win_memory_span(process, arg[2], size)) { process->last_error = 998u; return 1; }
        if (extended && (!win_load(process, arg[2], 4u, &caller_size) || caller_size != size)) {
            process->last_error = 87u; return 1;
        }
        if (!c && !win_gui_stock_class_info(process, stock, arg[0], wide, &stock_info)) {
            process->last_error = 998u; return 1;
        }
        int system_class = c == NULL;
        if (system_class) c = &stock_info;
        if (extended) { win_put32(output, size); win_put32(output + 4u, c->style); }
        else win_put32(output, c->style);
        if (width == 8u) win_put64(output + proc_offset, c->procedure); else win_put32(output + proc_offset, (uint32_t)c->procedure);
        win_put32(output + extra_offset, c->class_extra); win_put32(output + extra_offset + 4u, c->window_extra);
        fields[0] = c->instance; fields[1] = c->icon; fields[2] = c->cursor; fields[3] = c->brush;
        fields[4] = c->menu_named ? c->strings + (wide ? 1024u : 768u) : c->menu_atom;
        fields[5] = c->strings + (wide ? (system_class ?
            (stock->ordinal == WIN_GUI_TAB_ORDINAL || stock->ordinal == WIN_GUI_TREE_ORDINAL ||
             stock->ordinal == WIN_GUI_RICHEDIT_ORDINAL ? 16u : 8u) : 256u) : 0u);
        for (i = 0u; i < 6u; ++i) {
            if (width == 8u) win_put64(output + instance_offset + i * width, fields[i]);
            else win_put32(output + instance_offset + i * width, (uint32_t)fields[i]);
        }
        if (extended) {
            if (width == 8u) win_put64(output + instance_offset + 6u * width, c->small_icon);
            else win_put32(output + instance_offset + 6u * width, (uint32_t)c->small_icon);
        }
        if (!win_write(process, arg[2], output, size)) { process->last_error = 998u; return 1; }
        *result = 1u; return 1;
    }
    if (win_equal(api, "UnregisterClassA") || win_equal(api, "UnregisterClassW")) {
        uint64_t instance = arg[1] ? arg[1] : process->image_base;
        c = win_gui_class_find(process, instance, arg[0], wide, &error, NULL);
        if (!c) { process->last_error = error; return 1; }
        if (c->instance != instance) { process->last_error = 1411u; return 1; }
        for (i = 0u; i < WIN_GUI_OBJECTS; ++i)
            if (process->gui_objects[i].active && process->gui_objects[i].class_ordinal == c->atom) {
                process->last_error = 1412u; return 1;
            }
        { win_allocation *allocation = win_find_allocation(process, c->strings); if (allocation) win_allocation_release(process, allocation); }
        memset(c, 0, sizeof(*c)); *result = 1u; return 1;
    }
    return 0;
}
