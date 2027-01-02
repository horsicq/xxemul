/* Owned DDB storage for the headless display profile, without a renderer. */
#define WIN_GDI_SYSTEM_FONT_HEIGHT 16u
#define WIN_GDI_OWNED_DISPLAY_DC 3u

static uint32_t win_gdi_u32(const uint8_t *b)
{
    return (uint32_t)b[0]|((uint32_t)b[1]<<8)|((uint32_t)b[2]<<16)|((uint32_t)b[3]<<24);
}
static uint64_t win_gdi_bitmap_storage(xxemul_windows *p,int32_t cx,int32_t cy,unsigned bpp,unsigned align)
{
    uint64_t count,data,h;
    uint32_t stride;
    win_gui_object *o;
    if(cx<=0||cy<=0||cx>8192||cy>8192){
        p->last_error=87u;
        return 0;
    }
    stride=(uint32_t)(((uint64_t)(uint32_t)cx*bpp+align-1u)/align*(align/8u));
    count=(uint64_t)stride*(uint32_t)cy;
    if(count>16u*1024u*1024u){
        p->last_error=8u;
        return 0;
    }
    h=win_gui_new(p,WIN_GUI_BITMAP,0u);
    if(!h){
        p->last_error=8u;
        return 0;
    }
    data=win_heap_alloc(p,count);
    if(!data){
        memset(win_gui_at(p,h),0,sizeof(*o));
        p->last_error=8u;
        return 0;
    }
    win_find_allocation(p,data)->heap_owner=UINT64_MAX;
    o=win_gui_at(p,h);
    o->resource=data;
    o->resource_size=(uint32_t)count;
    o->width=cx;
    o->height=cy;
    o->increment=(int32_t)stride;
    o->style=bpp;
    memset(p->emulator->region_data+(size_t)(data-p->emulator->region_address),0,(size_t)count);
    return h;
}

static uint64_t win_gdi_bitmap(xxemul_windows *p,int32_t cx,int32_t cy,unsigned bpp)
{
    return win_gdi_bitmap_storage(p,cx,cy,bpp,16u);
}

static uint64_t win_gdi_palette_new(xxemul_windows *process, const uint32_t *entries, unsigned count)
{
    uint32_t *colors = malloc(count * sizeof(*colors));
    if (!colors) return 0u;
    uint64_t handle = win_gui_new(process, WIN_GUI_PALETTE, 0u);
    if (!handle) {
        free(colors);
        return 0u;
    }
    win_gui_object *palette = win_gui_at(process, handle);
    memcpy(colors, entries, count * sizeof(*colors));
    palette->palette_entries = colors;
    palette->resource_size = count;
    return handle;
}

static uint64_t win_gdi_default_palette(xxemul_windows *process)
{
    static const uint32_t colors[] = {
        0x000000u, 0x800000u, 0x008000u, 0x808000u, 0x000080u, 0x800080u, 0x008080u, 0xc0c0c0u,
        0xc0dcc0u, 0xa6caf0u, 0xfffbf0u, 0xa0a0a4u, 0x808080u, 0xff0000u, 0x00ff00u, 0xffff00u,
        0x0000ffu, 0xff00ffu, 0x00ffffu, 0xffffffu
    };
    for (size_t i = 0u; i < WIN_GUI_OBJECTS; ++i) {
        const win_gui_object *object = &process->gui_objects[i];
        if (object->active && object->kind == WIN_GUI_PALETTE && object->id == 15u) return 0x10000u + i;
    }
    uint64_t handle = win_gdi_palette_new(process, colors, sizeof(colors) / sizeof(colors[0]));
    if (handle) win_gui_at(process, handle)->id = 15u;
    return handle;
}

static int win_gdi_rgb_masks(const uint8_t *bytes, uint32_t bits, uint32_t masks[3], unsigned shifts[3])
{
    uint32_t used = 0u;
    for (unsigned i = 0u; i < 3u; ++i) {
        uint32_t mask = win_le32(bytes + i * 4u);
        if (!mask || (mask & used) || (bits < 32u && (mask >> bits))) return 0;
        used |= mask;
        unsigned shift = 0u;
        while (!(mask & 1u)) {
            mask >>= 1u;
            ++shift;
        }
        if (mask & (mask + 1u)) return 0; /* A channel must occupy consecutive bits. */
        masks[i] = mask;
        shifts[i] = shift;
    }
    return 1;
}

static uint32_t win_gdi_masked_rgb(uint32_t source, const uint32_t masks[3], const unsigned shifts[3])
{
    uint32_t color = 0u;
    for (unsigned i = 0u; i < 3u; ++i) {
        uint32_t channel = (source >> shifts[i]) & masks[i];
        color = (color << 8u) | (uint32_t)(((uint64_t)channel * 255u + masks[i] / 2u) / masks[i]);
    }
    return color;
}

static uint64_t win_gdi_dib_bitmap(xxemul_windows *process, int32_t cx, int32_t cy, const win_dib_section *info)
{
    win_dib_section *section=malloc(sizeof(*section));
    if (!section) {
        process->last_error=8u;
        return 0u;
    }
    uint64_t handle=win_gdi_bitmap_storage(process,cx,cy<0?-cy:cy,win_le16(info->header+14u),32u);
    if (!handle) {
        free(section);
        return 0u;
    }
    win_gui_object *object=win_gui_at(process,handle);
    *section=*info;
    win_put32(section->header,40u);
    win_put32(section->header+4u,(uint32_t)cx);
    win_put32(section->header+8u,(uint32_t)cy);
    win_put32(section->header+20u,object->resource_size);
    object->dib_section=section;
    return handle;
}

static uint64_t win_gdi_dib_section(xxemul_windows *process, const uint64_t *arg)
{
    uint8_t width = win_word_size(process->emulator);
    uint8_t header[124], colors[1024];
    if (!arg[3] || !win_store(process,arg[3],width,0u) || !arg[1] || !win_read(process,arg[1],header,40u)) {
        process->last_error = 998u;
        return 0u;
    }
    uint32_t size = win_le32(header), bpp = win_le16(header+14u), color_count = win_le32(header+32u);
    int32_t cx = (int32_t)win_le32(header+4u), cy = (int32_t)win_le32(header+8u);
    if ((size!=40u && size!=108u && size!=124u) || cx<=0 || !cy || cy==INT32_MIN ||
        win_le16(header+12u)!=1u || (bpp!=1u && bpp!=4u && bpp!=8u && bpp!=16u && bpp!=24u && bpp!=32u)) {
        process->last_error = 87u;
        return 0u;
    }
    if (arg[4] || arg[2] || win_le32(header+16u)) {
        process->last_error = 120u; /* Mapped, logical-palette and compressed or bitfield DIBs. */
        return 0u;
    }
    if (bpp<=8u && !color_count) color_count = 1u<<bpp;
    if (bpp>8u) color_count = 0u;
    if (color_count>256u || (bpp<=8u && color_count>(1u<<bpp))) {
        process->last_error = 87u;
        return 0u;
    }
    if ((size>40u && !win_read(process,arg[1],header,size)) ||
        (color_count && !win_read(process,arg[1]+size,colors,color_count*4u))) {
        process->last_error = 998u;
        return 0u;
    }
    win_dib_section info={0};
    memcpy(info.header,header,sizeof(info.header));
    info.color_count=color_count;
    for (size_t i=0u;i<color_count;++i) info.colors[i]=win_le32(colors+i*4u)&0xffffffu;
    uint64_t handle=win_gdi_dib_bitmap(process,cx,cy,&info);
    if (!handle) return 0u;
    win_gui_object *object=win_gui_at(process,handle);
    if (!win_store(process,arg[3],width,object->resource)) {
        win_allocation_release(process, win_find_allocation(process, object->resource));
        free(object->dib_section);
        memset(object,0,sizeof(*object));
        process->last_error=998u;
        return 0u;
    }
    return handle;
}
static uint64_t win_gdi_default_bitmap(xxemul_windows *p)
{
    size_t i;
    uint64_t h;
    for(i=0;i<WIN_GUI_OBJECTS;i++)if(p->gui_objects[i].active&&p->gui_objects[i].kind==WIN_GUI_BITMAP&&p->gui_objects[i].id==21u)return 0x10000u+i;
    h=win_gdi_bitmap(p,1,1,1u);
    if(h)win_gui_at(p,h)->id=21u;
    return h;
}
static const uint16_t win_gdi_system_face[] = {'S', 'y', 's', 't', 'e', 'm', 0};

static uint64_t win_gdi_default_font(xxemul_windows *p)
{
    size_t i;
    uint64_t h;
    win_gui_object *o;
    for(i=0;i<WIN_GUI_OBJECTS;i++)if(p->gui_objects[i].active&&p->gui_objects[i].kind==WIN_GUI_FONT&&p->gui_objects[i].id==13u&&p->gui_objects[i].style==1u)return 0x10000u+i;
    h=win_gui_new(p,WIN_GUI_FONT,0u);
    if(!h){
        p->last_error=8u;
        return 0;
    }
    o=win_gui_at(p,h);
    o->id=13u;
    o->style=1u;
    win_put32(o->logfont,WIN_GDI_SYSTEM_FONT_HEIGHT);
    o->logfont[23]=1u;
    memcpy(o->text, win_gdi_system_face, sizeof(win_gdi_system_face));
    return h;
}
static uint32_t win_gdi_rgb(uint32_t colorref)
{
    return ((colorref&0xffu)<<16)|(colorref&0xff00u)|((colorref>>16)&0xffu);
}

/* Fixed COLORREF values for the classic guest desktop. */
static const uint32_t win_gdi_system_colors[] = {
    0xc0c0c0u, 0x808000u, 0x800000u, 0x808080u, 0xc0c0c0u, 0xffffffu, 0x000000u, 0x000000u,
    0x000000u, 0xffffffu, 0xc0c0c0u, 0xc0c0c0u, 0x808080u, 0x800000u, 0xffffffu, 0xc0c0c0u,
    0x808080u, 0x808080u, 0x000000u, 0xc0c0c0u, 0xffffffu, 0x404040u, 0xdfdfdfu, 0x000000u,
    0xe1ffffu, 0x000000u, 0xcc6600u, 0xff9933u, 0xaaaaaau, 0x800000u, 0xc0c0c0u
};

static uint64_t win_gdi_brush(xxemul_windows *p, uint32_t color, unsigned stock)
{
    uint64_t handle = win_gui_new(p, WIN_GUI_BRUSH, 0u);
    if (!handle) {
        p->last_error = 8u;
        return 0u;
    }
    win_gui_object *object = win_gui_at(p, handle);
    object->style = stock;
    object->id = color & 0x00ffffffu;
    return handle;
}

static int win_gdi_call(xxemul_windows *, const char *, const uint64_t *, uint64_t *, xxemul_status *);

/* A pattern brush owns a private bitmap, whose handle is its resource. */
static uint64_t win_gdi_pattern_brush(xxemul_windows *p, uint64_t bitmap, unsigned type)
{
    uint64_t handle = bitmap ? win_gdi_brush(p, 0u, 0u) : 0u, ignored;
    xxemul_status status = XXEMUL_STATUS_OK;
    if (handle) {
        win_gui_object *brush = win_gui_at(p, handle);
        brush->resource = bitmap;
        brush->class_style = type;
    } else if (bitmap) (void)win_gdi_call(p, "DeleteObject", &bitmap, &ignored, &status);
    return handle;
}

/* CreatePatternBrush copies the bitmap, which the program may delete afterwards. */
static uint64_t win_gdi_bitmap_brush(xxemul_windows *p, uint64_t source)
{
    const win_gui_object *object = win_gui_at(p, source);
    uint64_t copy;
    if (!object || object->kind != WIN_GUI_BITMAP) {
        p->last_error = 6u;
        return 0u;
    }
    copy = object->dib_section ? win_gdi_dib_bitmap(p, object->width, (int32_t)win_le32(object->dib_section->header + 8u), object->dib_section) :
                                 win_gdi_bitmap(p, object->width, object->height, object->style);
    if (!copy) return 0u;
    if (win_crt_copy(p, win_gui_at(p, copy)->resource, object->resource, object->resource_size) != XXEMUL_STATUS_OK) {
        p->last_error = 8u;
        return 0u;
    }
    return win_gdi_pattern_brush(p, copy, 3u); /* BS_PATTERN */
}

static uint64_t win_dib_any_brush(xxemul_windows *p, uint64_t address, uint32_t usage, xxemul_status *status);

/* A packed DIB: header, colors and pixels in one block. */
static uint64_t win_gdi_dib_brush(xxemul_windows *p, uint64_t address, uint32_t usage, xxemul_status *status)
{
    uint8_t header[40], table[1024];
    win_dib_section info = {0};
    uint64_t bitmap;
    if (usage > 2u) p->last_error = 87u;
    if (!address || usage > 2u) return 0u;
    if (!win_read(p, address, header, sizeof(header))) {
        *status = XXEMUL_STATUS_ADDRESS_FAULT;
        return 0u;
    }
    const int32_t cx = (int32_t)win_le32(header + 4u), cy = (int32_t)win_le32(header + 8u);
    const unsigned bits = win_le16(header + 14u);
    if (usage || win_le32(header) != 40u || win_le32(header + 16u) ||
        (bits != 1u && bits != 4u && bits != 8u && bits != 16u && bits != 24u && bits != 32u)) {
        return win_dib_any_brush(p, address, usage, status); /* Palette indices, other headers, compression. */
    }
    uint32_t colors = win_le32(header + 32u);
    if (bits <= 8u && (!colors || colors > (1u << bits))) colors = 1u << bits;
    if (cx <= 0 || cx > 8192 || !cy || cy > 8192 || cy < -8192) {
        p->last_error = 87u;
        return 0u;
    }
    memcpy(info.header, header, sizeof(info.header));
    if (bits <= 8u) {
        info.color_count = colors;
        if (!win_read(p, address + sizeof(header), table, colors * 4u)) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 0u;
        }
        for (uint32_t i = 0u; i < colors; ++i) info.colors[i] = win_le32(table + i * 4u) & 0xffffffu;
    }
    bitmap = win_gdi_dib_bitmap(p, cx, cy, &info);
    if (!bitmap) return 0u;
    const win_gui_object *object = win_gui_at(p, bitmap);
    if (win_crt_copy(p, object->resource, address + sizeof(header) + (uint64_t)colors * 4u, object->resource_size) != XXEMUL_STATUS_OK) {
        uint64_t ignored;
        xxemul_status cleanup = XXEMUL_STATUS_OK;
        (void)win_gdi_call(p, "DeleteObject", &bitmap, &ignored, &cleanup);
        *status = XXEMUL_STATUS_ADDRESS_FAULT;
        return 0u;
    }
    return win_gdi_pattern_brush(p, bitmap, 5u); /* BS_DIBPATTERN */
}

#define WIN_GDI_HATCHED 2u /* BS_HATCHED in class_style; minimum is the HS_ value */

/* The eight by eight patterns of CreateHatchBrush. */
static int win_gdi_hatch_bit(const win_gui_object *dc, const win_gui_object *brush, int32_t x, int32_t y)
{
    const unsigned column = (unsigned)((int64_t)x - dc->mapping.brush_origin[0]) & 7u;
    const unsigned row = (unsigned)((int64_t)y - dc->mapping.brush_origin[1]) & 7u;
    switch (brush->minimum) {
        case 0: return row == 3u;
        case 1: return column == 4u;
        case 2: return column == row;
        case 3: return column + row == 7u;
        case 4: return row == 3u || column == 4u;
        default: return column == row || column + row == 7u;
    }
}

/* The color that a brush gives to one device pixel. */
static uint32_t win_gdi_brush_pixel(xxemul_windows *p, const win_gui_object *dc, const win_gui_object *brush, int32_t x, int32_t y)
{
    if (brush && brush->class_style == WIN_GDI_HATCHED)
        return win_gdi_rgb(win_gdi_hatch_bit(dc, brush, x, y) ? brush->id : (uint32_t)dc->icon[0]);
    win_gui_object *bitmap = brush && brush->resource ? win_gui_at(p, brush->resource) : NULL;
    if (!bitmap) return brush ? win_gdi_rgb(brush->id) : 0x00ffffffu;
    int64_t column = ((int64_t)x - dc->mapping.brush_origin[0]) % bitmap->width;
    int64_t row = ((int64_t)y - dc->mapping.brush_origin[1]) % bitmap->height;
    if (column < 0) column += bitmap->width;
    if (row < 0) row += bitmap->height;
    const uint32_t pixel = win_gdi_pixel(p, bitmap, (int32_t)column, (int32_t)row) & 0x00ffffffu;
    /* A monochrome bitmap takes the text color for 0 and the background color for 1. */
    if (bitmap->style == 1u && !bitmap->dib_section) return win_gdi_rgb((uint32_t)(pixel ? dc->icon[0] : dc->icon[1]));
    return pixel;
}

enum {
    WIN_GDI_WHITE_BRUSH = 0u,
    WIN_GDI_BLACK_BRUSH = 4u,
    WIN_GDI_LTGRAY_BRUSH = 1u, WIN_GDI_GRAY_BRUSH = 2u, WIN_GDI_DKGRAY_BRUSH = 3u,
    WIN_GDI_NULL_BRUSH = 5u,
    WIN_GDI_WHITE_PEN = 6u,
    WIN_GDI_BLACK_PEN = 7u,
    WIN_GDI_NULL_PEN = 8u,
    WIN_GDI_SYSTEM_FONT = 13u,
    WIN_GDI_DEFAULT_PALETTE = 15u
};

static uint64_t win_gdi_stock_brush(xxemul_windows *p, unsigned id)
{
    for (size_t i = 0u; i < WIN_GUI_OBJECTS; ++i) {
        const win_gui_object *object = &p->gui_objects[i];
        if (object->active && object->kind == WIN_GUI_BRUSH && object->style == id + 1u) return 0x10000u + i;
    }
    static const uint32_t colors[] = {0x00ffffffu, 0x00c0c0c0u, 0x00808080u, 0x00404040u};
    return win_gdi_brush(p, id < 4u ? colors[id] : 0u, id + 1u);
}

static uint64_t win_gdi_stock_pen(xxemul_windows *p, unsigned id)
{
    for (size_t i = 0u; i < WIN_GUI_OBJECTS; ++i) {
        const win_gui_object *object = &p->gui_objects[i];
        if (object->active && object->kind == WIN_GUI_PEN && !object->style && object->id == id) return 0x10000u + i;
    }
    const uint64_t handle = win_gui_new(p, WIN_GUI_PEN, 0u);
    if (handle) win_gui_at(p, handle)->id = id;
    else p->last_error = 8u;
    return handle;
}
static uint8_t *win_gdi_bitmap_row(xxemul_windows *p,win_gui_object *o,int32_t y)
{
    /* Device bitmaps keep their top row first. Only a DIB can be bottom-up. */
    int32_t row=!o->dib_section || (int32_t)win_le32(o->dib_section->header+8u)<0 ? y : o->height-1-y;
    return p->emulator->region_data+(size_t)(o->resource-p->emulator->region_address)+(size_t)row*(uint32_t)o->increment;
}

/* The source pixel under the centre of a stretched one. GDI does not stretch
 * when both sizes differ by at most one pixel: it repeats or drops the last. */
static int32_t win_gdi_stretched(int32_t at,int32_t source,int32_t target,int near_size)
{
    if(near_size)return at<source?at:source-1;
    return (int32_t)((2*(int64_t)at+1)*source/(2*(int64_t)target));
}

/* Five colour bits as eight: the high bits fill the low ones, as GDI does. */
static uint32_t win_gdi_five(uint32_t value)
{
    value&=31u;
    return value<<3u|value>>2u;
}

static uint32_t win_gdi_pixel(xxemul_windows *p,win_gui_object *o,int32_t x,int32_t y)
{
    const uint8_t *row=win_gdi_bitmap_row(p,o,y);
    uint32_t value;
    if (o->style<=8u) {
        unsigned offset=(unsigned)x*o->style;
        unsigned index=(row[offset/8u]>>(8u-o->style-(offset&7u)))&((1u<<o->style)-1u);
        return o->dib_section?o->dib_section->colors[index]:(index?0xffffffu:0u);
    }
    const uint8_t *pixel=row+(size_t)x*(o->style/8u);
    if (o->style==16u) {
        value=win_le16(pixel);
        return win_gdi_five(value>>10u)<<16u | win_gdi_five(value>>5u)<<8u | win_gdi_five(value);
    }
    if (o->style==24u) return ((uint32_t)pixel[2]<<16u)|((uint32_t)pixel[1]<<8u)|pixel[0];
    return win_gdi_u32(pixel);
}

static unsigned win_gdi_palette_index(const win_dib_section *section, uint32_t color)
{
    unsigned best=0u, distance=UINT_MAX;
    for (unsigned i=0u;i<section->color_count;++i) {
        uint32_t candidate=section->colors[i];
        int r=(int)((color>>16u)&255u)-(int)((candidate>>16u)&255u);
        int g=(int)((color>>8u)&255u)-(int)((candidate>>8u)&255u);
        int b=(int)(color&255u)-(int)(candidate&255u);
        unsigned score=(unsigned)(r*r+g*g+b*b);
        if (score<distance) {
            distance=score;
            best=i;
        }
        if (!score) break;
    }
    return best;
}

static void win_gdi_store_rgb(uint8_t *pixel, unsigned depth, uint32_t color)
{
    if (depth == 16u) {
        win_put16(pixel, (uint16_t)(((color >> 9u) & 0x7c00u) | ((color >> 6u) & 0x03e0u) | ((color >> 3u) & 31u)));
    } else if (depth == 24u) {
        pixel[0] = (uint8_t)color;
        pixel[1] = (uint8_t)(color >> 8u);
        pixel[2] = (uint8_t)(color >> 16u);
    } else win_put32(pixel, color);
}

static void win_gdi_pixel_store(xxemul_windows *p,win_gui_object *o,int32_t x,int32_t y,uint32_t value)
{
    uint8_t *row=win_gdi_bitmap_row(p,o,y);
    if (o->style<=8u) {
        unsigned offset=(unsigned)x*o->style, shift=8u-o->style-(offset&7u);
        unsigned index=o->dib_section?win_gdi_palette_index(o->dib_section,value):(value!=0u);
        uint8_t mask=(uint8_t)(((1u<<o->style)-1u)<<shift);
        row[offset/8u]=(uint8_t)((row[offset/8u]&~mask)|(index<<shift));
        return;
    }
    uint8_t *pixel=row+(size_t)x*(o->style/8u);
    win_gdi_store_rgb(pixel, o->style, value);
}

static uint64_t win_gdi_get_dibits(xxemul_windows *p, const uint64_t *arg)
{
    const win_gui_object *dc = win_gui_at(p, arg[0]);
    win_gui_object *bitmap = win_gui_at(p, arg[1]);
    const win_gui_object *selection = bitmap ? win_gui_at(p, bitmap->parent) : NULL;
    if (!dc || dc->kind != WIN_GUI_DC || !bitmap || bitmap->kind != WIN_GUI_BITMAP ||
        (selection && selection->kind == WIN_GUI_DC)) {
        p->last_error = 87u;
        return 0u;
    }
    uint8_t info[40u + 256u * 4u] = {0};
    if (!arg[5] || !win_read(p, arg[5], info, 4u)) {
        p->last_error = 998u;
        return 0u;
    }
    if (win_le32(info) != 40u || (uint32_t)arg[6] != 0u) {
        p->last_error = 50u;
        return 0u;
    }
    if (!win_read(p, arg[5], info, 40u)) {
        p->last_error = 998u;
        return 0u;
    }
    unsigned requested = win_le16(info + 14u);
    unsigned depth = requested ? requested : bitmap->style;
    int top_down = requested && (int32_t)win_le32(info + 8u) < 0;
    if ((arg[4] && (!requested || win_le16(info + 12u) != 1u)) ||
        (depth != 1u && depth != 4u && depth != 8u && depth != 16u && depth != 24u && depth != 32u)) {
        p->last_error = 87u;
        return 0u;
    }
    if ((requested && win_le32(info + 16u)) || (depth <= 8u && depth != bitmap->style)) {
        p->last_error = 50u;
        return 0u;
    }

    size_t width = (size_t)bitmap->width, height = (size_t)bitmap->height;
    size_t stride = ((width * depth + 31u) / 32u) * 4u;
    size_t image_size = stride * height;
    if (image_size > 16u * 1024u * 1024u) {
        p->last_error = 8u;
        return 0u;
    }
    size_t count = 0u, first = (uint32_t)arg[2];
    if (arg[4] && first < height) {
        count = (uint32_t)arg[3];
        if (count > height - first) count = height - first;
    }
    size_t palette_count = 0u;
    if (requested && depth <= 8u)
        palette_count = bitmap->dib_section ? bitmap->dib_section->color_count : 2u;
    size_t info_size = 40u + palette_count * 4u;
    size_t pixels_size = count * stride;
    if (!win_memory_span(p, arg[5], info_size) || !xxemul_windows_memory_access(p, arg[5], info_size, 1u, 0) ||
        (pixels_size && (!win_memory_span(p, arg[4], pixels_size) || !xxemul_windows_memory_access(p, arg[4], pixels_size, 1u, 0)))) {
        p->last_error = 998u;
        return 0u;
    }

    uint8_t *pixels = pixels_size ? (uint8_t *)calloc(1u, pixels_size) : NULL;
    if (pixels_size && !pixels) {
        p->last_error = 8u;
        return 0u;
    }
    /* A scan index is relative to the bitmap's bottom. The requested DIB
       orientation determines the order of the selected scan lines. */
    for (size_t y = 0u; y < count; ++y) {
        int32_t source_y = (int32_t)(top_down ? height - first - count + y : height - first - 1u - y);
        uint8_t *out = pixels + y * stride;
        if (depth == bitmap->style) memcpy(out, win_gdi_bitmap_row(p, bitmap, source_y), (width * depth + 7u) / 8u);
        else for (size_t x = 0u; x < width; ++x)
            win_gdi_store_rgb(out + x * (depth / 8u), depth, win_gdi_pixel(p, bitmap, (int32_t)x, source_y));
    }
    memset(info + 4u, 0, info_size - 4u);
    win_put32(info + 4u, (uint32_t)width);
    win_put32(info + 8u, (uint32_t)(top_down ? -(int32_t)height : (int32_t)height));
    win_put16(info + 12u, 1u);
    win_put16(info + 14u, (uint16_t)depth);
    win_put32(info + 20u, (uint32_t)image_size);
    win_put32(info + 32u, (uint32_t)palette_count);
    for (size_t i = 0u; i < palette_count; ++i)
        win_put32(info + 40u + i * 4u, bitmap->dib_section ? bitmap->dib_section->colors[i] : (i ? 0x00ffffffu : 0u));
    int written = win_write(p, arg[5], info, info_size) && (!pixels_size || win_write(p, arg[4], pixels, pixels_size));
    free(pixels);
    if (!written) {
        p->last_error = 998u;
        return 0u;
    }
    return arg[4] ? count : 1u;
}

static uint64_t win_gdi_load_bitmap(xxemul_windows *p, uint64_t module, uint64_t name, int wide)
{
    const win_resource_key type = {.id = 2u}; /* RT_BITMAP */
    win_resource_key key;
    win_resource_image image;
    uint32_t entry, size;
    uint64_t address;
    if (!module) {
        p->last_error = 1814u; /* OEM bitmaps are outside the guest resource tree. */
        return 0u;
    }
    if (!win_resource_key_read(p, name, wide, &key)) {
        p->last_error = 998u;
        return 0u;
    }
    if (!win_resource_lookup(p, module, &type, &key, 0, 0u, &image, &entry, &address, &size)) return 0u;
    if (size < 4u) goto malformed;
    if (!win_memory_span(p, address, size) || !xxemul_windows_memory_access(p, address, size, 0u, 0)) {
        p->last_error = 998u;
        return 0u;
    }
    const uint8_t *dib = win_host_bytes(p, address, size);
    if (!dib) {
        p->last_error = 998u;
        return 0u;
    }
    if (win_le32(dib) != 40u) {
        p->last_error = 50u; /* ERROR_NOT_SUPPORTED */
        return 0u;
    }
    if (size < 40u) goto malformed;
    const int32_t width = (int32_t)win_le32(dib + 4u), height = (int32_t)win_le32(dib + 8u);
    const unsigned depth = win_le16(dib + 14u);
    if (width <= 0 || !height || height == INT32_MIN || win_le16(dib + 12u) != 1u) goto malformed;
    if (win_le32(dib + 16u) || (depth != 1u && depth != 4u && depth != 8u &&
        depth != 16u && depth != 24u && depth != 32u)) {
        p->last_error = 50u;
        return 0u;
    }
    const int32_t rows = height < 0 ? -height : height;
    if (width > 8192 || rows > 8192) {
        p->last_error = 8u;
        return 0u;
    }
    uint32_t colors = win_le32(dib + 32u);
    if (depth <= 8u) {
        if (!colors) colors = 1u << depth;
        if (colors > (1u << depth)) goto malformed;
    }
    const uint64_t pixel_offset = 40u + (uint64_t)colors * 4u;
    const uint32_t source_stride = ((uint32_t)width * depth + 31u) / 32u * 4u;
    if (pixel_offset + (uint64_t)source_stride * (uint32_t)rows > size) goto malformed;

    uint64_t handle = win_gdi_bitmap(p, width, rows, 32u);
    if (!handle) return 0u;
    win_gui_object *bitmap = win_gui_at(p, handle);
    const uint8_t *palette = dib + 40u, *source = dib + (size_t)pixel_offset;
    for (int32_t y = 0; y < rows; ++y) {
        const uint8_t *row = source + (size_t)(height < 0 ? y : rows - 1 - y) * source_stride;
        for (int32_t x = 0; x < width; ++x) {
            uint32_t pixel;
            if (depth <= 8u) {
                const unsigned bit = (uint32_t)x * depth;
                const unsigned index = (row[bit / 8u] >> (8u - depth - (bit & 7u))) & ((1u << depth) - 1u);
                if (index >= colors) {
                    win_allocation_release(p, win_find_allocation(p, bitmap->resource));
                    memset(bitmap, 0, sizeof(*bitmap));
                    goto malformed;
                }
                pixel = win_le32(palette + index * 4u);
            } else if (depth == 16u) {
                const uint16_t rgb = win_le16(row + (size_t)x * 2u);
                const unsigned red = (rgb >> 10u) & 31u, green = (rgb >> 5u) & 31u, blue = rgb & 31u;
                pixel = (win_gdi_five(red) << 16u) | (win_gdi_five(green) << 8u) | win_gdi_five(blue);
            } else {
                const uint8_t *rgb = row + (size_t)x * (depth / 8u);
                pixel = rgb[0] | ((uint32_t)rgb[1] << 8u) | ((uint32_t)rgb[2] << 16u);
            }
            win_gdi_pixel_store(p, bitmap, x, y, pixel & 0x00ffffffu);
        }
    }
    return handle;
malformed:
    p->last_error = 87u; /* ERROR_INVALID_PARAMETER */
    return 0u;
}

static void win_gdi_font_measure(const win_gui_object *font, int64_t *height, int64_t *advance, int64_t *leading)
{
    *height = 0;
    *advance = 0;
    *leading = 0;
    if (font && font->kind == WIN_GUI_FONT) {
        *height = (int32_t)win_le32(font->logfont);
        *advance = (int32_t)win_le32(font->logfont + 4u);
    }
    /* A negative LOGFONT height specifies character height. Approximate the
     * extra cell leading in the same logical units as the modeled font. */
    if (*height < 0) {
        *height = -*height;
        *leading = (*height + 2) / 5;
        *height += *leading;
    }
    if (!*height) *height = WIN_GDI_SYSTEM_FONT_HEIGHT;
    if (*advance < 0) *advance = -*advance;
    if (!*advance) *advance = (*height + 1) / 2;
}

static uint64_t win_gdi_text_extent(xxemul_windows *p, const uint64_t *arg, int wide)
{
    const win_gui_object *dc = win_gui_at(p, arg[0]);
    if (!dc || dc->kind != WIN_GUI_DC) {
        p->last_error = 6u;
        return 0u;
    }
    int32_t count = (int32_t)arg[2];
    unsigned unit = wide ? 2u : 1u;
    if (count < 0 || (uint32_t)count > WIN_MAX_IO / unit || (count && !arg[1]) || !arg[3]) {
        p->last_error = 87u;
        return 0u;
    }
    size_t bytes = (size_t)count * unit;
    if ((bytes && (!win_memory_span(p, arg[1], bytes) || !xxemul_windows_memory_access(p, arg[1], bytes, 0u, 0))) ||
        !win_memory_span(p, arg[3], 8u) || !xxemul_windows_memory_access(p, arg[3], 8u, 1u, 0)) {
        p->last_error = 998u;
        return 0u;
    }

    uint32_t glyphs = (uint32_t)count;
    if (wide && count) {
        const uint8_t *text = win_host_bytes(p, arg[1], bytes);
        if (!text) {
            p->last_error = 998u;
            return 0u;
        }
        for (size_t i = 0u; i + 2u < bytes; i += 2u) {
            uint16_t high = win_le16(text + i), low = win_le16(text + i + 2u);
            if (high >= 0xd800u && high <= 0xdbffu && low >= 0xdc00u && low <= 0xdfffu) {
                --glyphs;
                i += 2u;
            }
        }
    }

    const win_gui_object *font = win_gui_at(p, dc->font);
    int64_t height, advance, leading;
    win_gdi_font_measure(font, &height, &advance, &leading);
    uint64_t width = (uint64_t)advance * glyphs;
    if (count && (width > INT32_MAX || height > INT32_MAX)) {
        p->last_error = 534u;
        return 0u;
    }

    uint8_t size[8];
    win_put32(size, (uint32_t)width);
    win_put32(size + 4u, count ? (uint32_t)height : 0u);
    if (!win_write(p, arg[3], size, sizeof(size))) {
        p->last_error = 998u;
        return 0u;
    }
    return 1u;
}

static uint64_t win_gdi_char_widths(xxemul_windows *p, const uint64_t *arg)
{
    const win_gui_object *dc = win_gui_at(p, arg[0]);
    uint32_t first = (uint32_t)arg[1], last = (uint32_t)arg[2];
    if (!dc || dc->kind != WIN_GUI_DC || first > last || last > UINT8_MAX) {
        p->last_error = 87u;
        return 0u;
    }
    int64_t height, advance, leading;
    win_gdi_font_measure(win_gui_at(p, dc->font), &height, &advance, &leading);
    if (advance > INT32_MAX) {
        p->last_error = 534u;
        return 0u;
    }

    uint8_t widths[256u * 4u];
    size_t count = (size_t)last - first + 1u;
    for (size_t i = 0u; i < count; ++i) win_put32(widths + i * 4u, (uint32_t)advance);
    if (!arg[3] || !win_write(p, arg[3], widths, count * 4u)) {
        p->last_error = 998u;
        return 0u;
    }
    return 1u;
}

static int win_gdi_build_text_metrics(const win_gui_object *font, int wide, uint8_t bytes[60])
{
    int64_t height, advance, leading;
    win_gdi_font_measure(font, &height, &advance, &leading);
    if (height > INT32_MAX || advance > INT32_MAX) return 0;

    uint32_t descent = (uint32_t)height / 4u;
    uint32_t weight = font && font->kind == WIN_GUI_FONT ? win_le32(font->logfont + 16u) : 0u;
    win_put32(bytes, (uint32_t)height);
    win_put32(bytes + 4u, (uint32_t)height - descent);
    win_put32(bytes + 8u, descent);
    win_put32(bytes + 12u, (uint32_t)leading);
    win_put32(bytes + 20u, (uint32_t)advance);
    win_put32(bytes + 24u, (uint32_t)advance);
    win_put32(bytes + 28u, weight ? weight : 400u);
    win_put32(bytes + 36u, 96u);
    win_put32(bytes + 40u, 96u);
    unsigned unit = wide ? 2u : 1u;
    bytes[44u] = ' ';
    bytes[44u + unit] = '~';
    bytes[44u + 2u * unit] = '?';
    bytes[44u + 3u * unit] = ' ';
    unsigned attributes = 44u + 4u * unit;
    bytes[attributes + 4u] = 1u; /* DEFAULT_CHARSET */
    if (font && font->kind == WIN_GUI_FONT) {
        bytes[attributes] = font->logfont[20u];
        bytes[attributes + 1u] = font->logfont[21u];
        bytes[attributes + 2u] = font->logfont[22u];
        bytes[attributes + 4u] = font->logfont[23u];
    }
    return 1;
}

static uint64_t win_gdi_text_metrics(xxemul_windows *p, const uint64_t *arg, int wide)
{
    const win_gui_object *dc = win_gui_at(p, arg[0]);
    if (!dc || dc->kind != WIN_GUI_DC) {
        p->last_error = 6u;
        return 0u;
    }
    uint8_t bytes[60] = {0};
    size_t size = wide ? sizeof(bytes) : 56u;
    if (!arg[1] || !win_memory_span(p, arg[1], size) || !xxemul_windows_memory_access(p, arg[1], size, 1u, 0)) {
        p->last_error = 998u;
        return 0u;
    }
    if (!win_gdi_build_text_metrics(win_gui_at(p, dc->font), wide, bytes)) {
        p->last_error = 534u;
        return 0u;
    }
    if (!win_write(p, arg[1], bytes, size)) {
        p->last_error = 998u;
        return 0u;
    }
    return 1u;
}

static uint64_t win_gdi_text_face(xxemul_windows *p, const uint64_t *arg, int wide)
{
    const win_gui_object *dc = win_gui_at(p, arg[0]);
    if (!dc || dc->kind != WIN_GUI_DC) {
        p->last_error = 6u;
        return 0u;
    }
    const win_gui_object *font = win_gui_at(p, dc->font);
    const uint16_t *face = font && font->kind == WIN_GUI_FONT && font->text[0] ? font->text : win_gdi_system_face;
    size_t length = 0u;
    while (length < 31u && face[length]) ++length;
    if (!arg[2]) return length + 1u;

    const int32_t capacity = (int32_t)arg[1];
    if (capacity <= 0) {
        p->last_error = 87u;
        return 0u;
    }
    if (length >= (uint32_t)capacity) length = (uint32_t)capacity - 1u;
    uint8_t bytes[64] = {0};
    for (size_t i = 0u; i < length; ++i) {
        if (wide) win_put16(bytes + i * 2u, face[i]);
        else bytes[i] = win_reg_unansi(face[i]);
    }
    const size_t size = (length + 1u) * (wide ? 2u : 1u);
    if (!win_memory_span(p, arg[2], size) || !xxemul_windows_memory_access(p, arg[2], size, 1u, 0) ||
        !win_write(p, arg[2], bytes, size)) {
        p->last_error = 998u;
        return 0u;
    }
    /* GetTextFaceW includes the written terminator in its return value. */
    return length + (wide ? 1u : 0u);
}

#include "xxemul_windows_stretch_dib.inc"
static uint64_t win_gdi_icon_resource(xxemul_windows *process, const uint64_t *args, int extended)
{
    static const uint8_t png[] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
    uint32_t size = (uint32_t)args[1], version = (uint32_t)args[3], dimensions[2];
    uint32_t prefix = args[2] ? 0u : 4u;
    uint8_t header[24];
    if (!args[0] || size > WIN_MAX_IO || size < prefix + sizeof(header) ||
        version < 0x20000u || version > 0x30000u || args[0] > UINT64_MAX - size ||
        !win_read(process, args[0] + prefix, header, sizeof(header))) return 0u;
    if (!memcmp(header, png, sizeof(png)) && !memcmp(header + 12u, "IHDR", 4u)) {
        for (unsigned i = 0u; i < 2u; ++i) {
            const uint8_t *value = header + 16u + i * 4u;
            dimensions[i] = (uint32_t)value[0] << 24u | (uint32_t)value[1] << 16u | (uint32_t)value[2] << 8u | value[3];
        }
    } else {
        uint32_t dib_size = win_le32(header);
        if (dib_size == 12u) {
            dimensions[0] = win_le16(header + 4u);
            dimensions[1] = win_le16(header + 6u) / 2u;
        } else if (dib_size >= 40u && dib_size <= size - prefix) {
            dimensions[0] = win_le32(header + 4u);
            dimensions[1] = win_le32(header + 8u) / 2u;
        } else return 0u;
    }
    if (!dimensions[0] || !dimensions[1] || dimensions[0] > 8192u || dimensions[1] > 8192u) return 0u;
    if (extended) {
        for (unsigned i = 0u; i < 2u; ++i) {
            uint32_t requested = (uint32_t)args[4u + i];
            if (requested > 8192u) return 0u;
            if (requested) dimensions[i] = requested;
            else if ((uint32_t)args[6] & 0x40u) dimensions[i] = 32u; /* LR_DEFAULTSIZE */
        }
    } else dimensions[0] = dimensions[1] = 32u;
    if (!xxemul_windows_memory_access(process, args[0], size, 0u, 0)) return 0u;
    uint64_t handle = win_gui_new(process, prefix ? WIN_GUI_CURSOR : WIN_GUI_ICON, 0u);
    win_gui_object *icon = win_gui_at(process, handle);
    if (!icon) return 0u;
    uint64_t data = win_heap_alloc(process, size);
    if (!data) {
        memset(icon, 0, sizeof(*icon));
        return 0u;
    }
    win_allocation *allocation = win_find_allocation(process, data);
    allocation->heap_owner = UINT64_MAX;
    if (!win_read(process, args[0], process->emulator->region_data + (size_t)(data - process->emulator->region_address), size)) {
        win_allocation_release(process, allocation);
        memset(icon, 0, sizeof(*icon));
        return 0u;
    }
    icon->resource = data;
    icon->resource_size = size;
    if (prefix) {
        uint64_t hot;
        if (win_load(process, args[0], 2u, &hot)) icon->x = (int32_t)hot;
        if (win_load(process, args[0] + 2u, 2u, &hot)) icon->y = (int32_t)hot;
    }
    icon->width = (int32_t)dimensions[0];
    icon->height = (int32_t)dimensions[1];
    return handle;
}

static int win_gdi_saved_selection(const xxemul_windows *p, uint64_t object, const win_gui_object *exclude)
{
    for (size_t i = 0u; i < WIN_GUI_OBJECTS; ++i) {
        const win_gui_object *dc = &p->gui_objects[i];
        if (!dc->active || dc->kind != WIN_GUI_DC || dc == exclude) continue;
        for (size_t j = 0u; j < dc->dc_state_count; ++j) {
            const win_gdi_dc_state *state = &dc->dc_states[j];
            if (state->bitmap == object || state->font == object || state->brush == object || state->pen == object ||
                state->palette == object || state->realized_palette == object) return 1;
        }
    }
    return 0;
}

static unsigned win_gdi_save_dc(xxemul_windows *p, win_gui_object *dc)
{
    const size_t limit = 1024u;
    if (dc->dc_state_count == dc->dc_state_capacity) {
        if (dc->dc_state_count == limit) {
            p->last_error = 8u;
            return 0u;
        }
        size_t capacity = dc->dc_state_capacity ? dc->dc_state_capacity * 2u : 4u;
        win_gdi_dc_state *states = (win_gdi_dc_state *)realloc(dc->dc_states, capacity * sizeof(*states));
        if (!states) {
            p->last_error = 8u;
            return 0u;
        }
        dc->dc_states = states;
        dc->dc_state_capacity = capacity;
    }
    dc->dc_states[dc->dc_state_count++] = (win_gdi_dc_state){
        .bitmap = dc->resource, .font = dc->font, .brush = dc->brush, .pen = dc->pen,
        .palette = dc->palette, .realized_palette = dc->realized_palette,
        .colors = {dc->icon[0], dc->icon[1]}, .x = dc->x, .y = dc->y, .background_mode = dc->id, .rop2 = dc->rop2, .mapping = dc->mapping,
        .clip_region = dc->clip_region
    };
    if (dc->clip_region) ++dc->clip_region->references;
    return (unsigned)dc->dc_state_count;
}

static int win_gdi_restore_dc(xxemul_windows *p, win_gui_object *dc, uint64_t handle, int32_t saved)
{
    int64_t index = saved < 0 ? (int64_t)dc->dc_state_count + saved : (int64_t)saved - 1;
    if (index < 0 || (uint64_t)index >= dc->dc_state_count) {
        p->last_error = 87u;
        return 0;
    }
    const win_gdi_dc_state *state = &dc->dc_states[index];
    if (dc->style == 1u && dc->resource != state->bitmap) {
        win_gui_object *old = win_gui_at(p, dc->resource);
        win_gui_object *restored = win_gui_at(p, state->bitmap);
        if (old && !old->id) old->parent = 0u;
        if (restored && !restored->id) restored->parent = handle;
    }
    dc->resource = state->bitmap;
    dc->font = state->font;
    dc->brush = state->brush;
    dc->pen = state->pen;
    dc->palette = state->palette;
    dc->realized_palette = state->realized_palette;
    dc->icon[0] = state->colors[0];
    dc->icon[1] = state->colors[1];
    dc->x = state->x;
    dc->y = state->y;
    dc->id = state->background_mode;
    dc->rop2 = state->rop2;
    dc->mapping = state->mapping;
    win_gdi_release_clip(dc->clip_region);
    dc->clip_region = state->clip_region;
    for (size_t i = (size_t)index + 1u; i < dc->dc_state_count; ++i)
        win_gdi_release_clip(dc->dc_states[i].clip_region);
    dc->dc_state_count = (size_t)index;
    return 1;
}

#include "xxemul_windows_gdi_map.inc"

static uint64_t win_gdi_pat_blt(xxemul_windows *process, const uint64_t *arg, xxemul_status *status)
{
    win_gui_object *dc = win_gui_at(process, arg[0]);
    if (!dc || dc->kind != WIN_GUI_DC || dc->owner_id != process->threads[process->thread_current].id) {
        process->last_error = 6u;
        return 0u;
    }
    unsigned truth = ((uint32_t)arg[5] >> 16u) & 0xffu;
    /* Each ROP3 bit is indexed by (pattern, source, destination). A
       PatBlt operation must have equal entries for either source value. */
    if ((truth ^ (truth >> 2u)) & 0x33u) return 0u;
    const win_gui_object *brush = win_gui_at(process, dc->brush);
    if (((truth ^ (truth >> 4u)) & 0x0fu) && brush && brush->style == WIN_GDI_NULL_BRUSH + 1u) return 1u;

    int32_t width = (int32_t)arg[3], height = (int32_t)arg[4];
    if (!width || !height) return 1u;
    int64_t left = (int32_t)arg[1], top = (int32_t)arg[2];
    int64_t right = left + width, bottom = top + height;
    win_region_rect mapped = win_gdi_map_box(dc, left, top, right, bottom, 0);
    left = mapped.left; top = mapped.top; right = mapped.right; bottom = mapped.bottom;
    win_gui_object *dest = win_gdi_surface(process, dc, status);
    if (!dest) return 0u;
    int32_t start_x = (int32_t)(left < 0 ? 0 : left), start_y = (int32_t)(top < 0 ? 0 : top);
    int32_t end_x = (int32_t)(right > dest->width ? dest->width : right);
    int32_t end_y = (int32_t)(bottom > dest->height ? dest->height : bottom);

    uint32_t pattern = brush ? win_gdi_rgb(brush->id) : 0x00ffffffu;
    int monochrome = dest->style == 1u && !dest->dib_section;
    const int tiled = brush && (brush->resource || brush->class_style);
    for (int32_t y = start_y; y < end_y; ++y) {
        for (int32_t x = start_x; x < end_x; ++x) {
            if (!win_gdi_clip(process, dc, x, y)) continue;
            if (tiled) pattern = win_gdi_brush_pixel(process, dc, brush, x, y);
            if (monochrome) pattern = pattern ? UINT32_MAX : 0u;
            uint32_t dest_zero = (truth & 0x01u ? ~pattern : 0u) | (truth & 0x10u ? pattern : 0u);
            uint32_t dest_one = (truth & 0x02u ? ~pattern : 0u) | (truth & 0x20u ? pattern : 0u);
            uint32_t before = win_gdi_pixel(process, dest, x, y);
            uint32_t after = (dest_zero & ~before) | (dest_one & before);
            win_gdi_pixel_store(process, dest, x, y, monochrome ? (after & 0x00ffffffu) != 0u : after);
        }
    }
    return 1u;
}

#include "xxemul_windows_emf.inc"
#include "xxemul_windows_gdi_shapes.inc"
#include "xxemul_windows_gdi_text.inc"

#include "xxemul_windows_icons.inc"

/* CopyImage(image, type, width, height, flags) */
static uint64_t win_gdi_copy_image(xxemul_windows *p, const uint64_t *arg, xxemul_status *status)
{
    const uint32_t type = (uint32_t)arg[1], flags = (uint32_t)arg[4];
    win_gui_object *source = win_gui_at(p, arg[0]), *copy;
    int32_t cx = (int32_t)arg[2], cy = (int32_t)arg[3];
    uint64_t handle;
    if (type > 2u) {
        p->last_error = 87u;
        return 0u;
    }
    if (!source || (type ? source->kind != WIN_GUI_ICON && source->kind != WIN_GUI_CURSOR : source->kind != WIN_GUI_BITMAP)) {
        p->last_error = type ? 1402u : 6u; /* ERROR_INVALID_CURSOR_HANDLE, ERROR_INVALID_HANDLE */
        return 0u;
    }
    if (type) {
        win_allocation *image = win_find_allocation(p, source->resource);
        uint64_t data = 0u;
        uint8_t *bytes;
        if (flags & 0x40u) { /* LR_DEFAULTSIZE */
            if (!cx) cx = 32;
            if (!cy) cy = 32;
        }
        if (cx < 0 || cy < 0 || cx > 8192 || cy > 8192) {
            *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            return 0u;
        }
        if ((flags & 1u) || (cx && cx != source->width) || (cy && cy != source->height)) {
            handle = win_icon_copy(p, source, cx, cy, flags & 1u, status);
            if (handle && (flags & 8u) && source->style != 1u) { /* LR_COPYDELETEORG */
                uint64_t deleted;
                (void)win_gdi_call(p, "DestroyIcon", arg, &deleted, status);
            }
            return handle;
        }
        if (image && image->heap_owner == UINT64_MAX) { /* an image of its own, not one in a module */
            bytes = (uint8_t *)malloc(source->resource_size ? source->resource_size : 1u);
            data = bytes ? win_heap_alloc(p, source->resource_size) : 0u;
            if (!data || !win_read(p, source->resource, bytes, source->resource_size) || !win_write(p, data, bytes, source->resource_size)) {
                free(bytes);
                p->last_error = 8u;
                return 0u;
            }
            free(bytes);
            win_find_allocation(p, data)->heap_owner = UINT64_MAX;
        }
        handle = win_gui_new(p, source->kind, 0u);
        if (!handle) {
            if (data) win_allocation_release(p, win_find_allocation(p, data));
            p->last_error = 8u;
            return 0u;
        }
        copy = win_gui_at(p, handle);
        const uint32_t generation = copy->generation;
        *copy = *source;
        copy->generation = generation;
        copy->style = 0u; /* DestroyIcon may free it, unlike a shared icon */
        if (data) copy->resource = data;
        return handle;
    }
    if ((flags & ~UINT32_C(0x600d)) || ((flags & 0x2000u) && !source->dib_section && source->style != 1u)) {
        /* a section made from a color device bitmap */
        *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        return 0u;
    }
    if (!cx) cx = source->width;
    if (!cy) cy = source->height;
    if (cx <= 0 || cy <= 0 || cx > 8192 || cy > 8192) {
        *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        return 0u;
    }
    const int scaled = cx != source->width || cy != source->height;
    win_dib_section mono = {.colors = {0u, 0xffffffu}, .color_count = 2u};
    win_put16(mono.header + 12u, 1u);
    win_put16(mono.header + 14u, 1u);
    handle = flags & 0x2000u ? win_gdi_dib_bitmap(p, cx, cy, source->dib_section ? source->dib_section : &mono) :
        win_gdi_bitmap(p, cx, cy, (flags & 1u) || (source->style == 1u && !source->dib_section) ? 1u : 32u);
    const int darken = (flags & 0x2001u) == 1u; /* LR_MONOCHROME, which a section ignores */
    if (!handle) return 0u;
    copy = win_gui_at(p, handle);
    source = win_gui_at(p, arg[0]);
    if (!(flags & 1u) && (cx != source->width || cy != source->height) &&
        (source->dib_section ? source->dib_section->header[14] == 32u : source->style != 1u)) {
        uint32_t *from = (uint32_t *)malloc((size_t)source->width * (uint32_t)source->height * sizeof(*from));
        uint32_t *to = (uint32_t *)malloc((size_t)cx * (uint32_t)cy * sizeof(*to));
        if (from && to) {
            for (int32_t y = 0; y < source->height; ++y)
                for (int32_t x = 0; x < source->width; ++x) from[(size_t)y * (uint32_t)source->width + (uint32_t)x] = win_gdi_pixel(p, source, x, y);
            win_gdi_smooth(from, source->width, source->height, to, cx, cy);
            for (int32_t y = 0; y < cy; ++y)
                for (int32_t x = 0; x < cx; ++x) win_gdi_pixel_store(p, copy, x, y, to[(size_t)y * (uint32_t)cx + (uint32_t)x]);
        }
        free(from);
        free(to);
    } else for (int32_t y = 0; y < cy; ++y)
        for (int32_t x = 0; x < cx; ++x)
        {
            uint32_t pixel = win_gdi_pixel(p, source, win_gdi_stretched(x, source->width, cx, 0), win_gdi_stretched(y, source->height, cy, 0));
            if (darken) {
                /* Smaller: BLACKONWHITE, a black pixel stays black. */
                const int32_t right = win_gdi_stretched(x, source->width, cx, 0), bottom = win_gdi_stretched(y, source->height, cy, 0);
                int white = (pixel & 255u) + (pixel >> 8u & 255u) + (pixel >> 16u & 255u) > 382u;
                for (int32_t v = win_gdi_covered(y, source->height, cy); v <= bottom; ++v)
                    for (int32_t u = win_gdi_covered(x, source->width, cx); u <= right; ++u) {
                        const uint32_t covered = win_gdi_pixel(p, source, u, v);
                        white &= (covered & 255u) + (covered >> 8u & 255u) + (covered >> 16u & 255u) > 382u;
                    }
                pixel = (uint32_t)white;
            }
            win_gdi_pixel_store(p, copy, x, y, pixel);
        }
    if (flags & 8u) { /* LR_COPYDELETEORG */
        uint64_t deleted;
        (void)win_gdi_call(p, "DeleteObject", arg, &deleted, status);
    }
    if (scaled) p->last_error = 6u; /* as in Windows, which still succeeds */
    return handle;
}

static int win_gdi_call(xxemul_windows *p,const char *name,const uint64_t *arg,uint64_t *result,xxemul_status *status)
{
    win_gui_object *o;
    uint8_t width=win_word_size(p->emulator);
    if (win_emf_call(p, name, arg, result)) { *status = XXEMUL_STATUS_OK; return 1; }
    if (win_equal(name, "TextOutA") || win_equal(name, "TextOutW") || win_equal(name, "DrawTextA") || win_equal(name, "DrawTextW")) {
        *status = XXEMUL_STATUS_OK;
        *result = win_gdi_draw_text(p, arg, win_prefix(name, "DrawText"), win_suffix(name, "W"), status);
        return 1;
    }
    if (win_equal(name, "GetTextExtentPointA") || win_equal(name, "GetTextExtentPointW") ||
        win_equal(name, "GetTextExtentPoint32A") || win_equal(name, "GetTextExtentPoint32W")) {
        *result = win_gdi_text_extent(p, arg, win_suffix(name, "W"));
        return 1;
    }
    if (win_equal(name, "GetCharWidthA")) {
        *result = win_gdi_char_widths(p, arg);
        return 1;
    }
    if (win_equal(name, "GetDIBits")) {
        *result = win_gdi_get_dibits(p, arg);
        return 1;
    }
    if (win_equal(name, "GetFontData")) {
        o = win_gui_at(p, arg[0]);
        if (!o || o->kind != WIN_GUI_DC) p->last_error = 6u;
        /* The guest fonts use the modeled raster glyphs and have no sfnt tables. */
        *result = UINT32_MAX; /* GDI_ERROR */
        return 1;
    }
    if (win_equal(name, "GetTextMetricsA") || win_equal(name, "GetTextMetricsW")) {
        *result = win_gdi_text_metrics(p, arg, win_suffix(name, "W"));
        return 1;
    }
    if (win_equal(name, "GetTextFaceA") || win_equal(name, "GetTextFaceW")) {
        *result = win_gdi_text_face(p, arg, win_suffix(name, "W"));
        return 1;
    }
    *status=XXEMUL_STATUS_OK;
    if (win_gdi_map_call(p, name, arg, result, status)) return 1;
    if (win_gdi_lines(p, name, arg, result, status)) return 1;
    if (win_equal(name, "GetPixel") || win_equal(name, "Ellipse") || win_equal(name, "Polygon")) {
        int read_pixel = win_equal(name, "GetPixel");
        *result = read_pixel ? UINT32_MAX : 0u;
        o = win_gui_at(p, arg[0]);
        if (!o || o->kind != WIN_GUI_DC) { p->last_error = 6u; return 1; }
        win_gui_object *dst = win_gdi_surface(p, o, status);
        if (!dst) return 1;
        if (read_pixel) {
            int32_t x = win_gdi_dx(o, (int32_t)arg[1]), y = win_gdi_dy(o, (int32_t)arg[2]);
            if (x >= 0 && y >= 0 && x < dst->width && y < dst->height && win_gdi_clip(p, o, x, y))
                *result = win_gdi_rgb(win_gdi_pixel(p, dst, x, y));
            return 1;
        }
        win_gdi_shape shape = win_gdi_shape_state(p, o, dst);
        if (win_equal(name, "Polygon")) *result = win_gdi_polygon(&shape, arg[1], (int32_t)arg[2]);
        else {
            win_gdi_ellipse(&shape, win_gdi_dx(o, (int32_t)arg[1]), win_gdi_dy(o, (int32_t)arg[2]),
                           win_gdi_dx(o, (int32_t)arg[3]), win_gdi_dy(o, (int32_t)arg[4]));
            *result = 1u;
        }
        return 1;
    }
    if (win_equal(name, "SaveDC") || win_equal(name, "RestoreDC")) {
        o = win_gui_at(p, arg[0]);
        if (!o || o->kind != WIN_GUI_DC || o->owner_id != p->threads[p->thread_current].id) {
            p->last_error = 6u;
            return 1;
        }
        *result = win_equal(name, "SaveDC") ? win_gdi_save_dc(p, o) : (uint64_t)win_gdi_restore_dc(p, o, arg[0], (int32_t)arg[1]);
        return 1;
    }
    if (win_equal(name, "GetWindowExtEx") || win_equal(name, "GetViewportExtEx")) {
        uint8_t extent[8];
        o = win_gui_at(p, arg[0]);
        if (!o || o->kind != WIN_GUI_DC || o->owner_id != p->threads[p->thread_current].id || !arg[1]) return 1;
        /* The Win32 raster currently uses MM_TEXT: both coordinate extents are 1:1. */
        win_put32(extent, 1u);
        win_put32(extent + 4u, 1u);
        if (!win_write(p, arg[1], extent, sizeof(extent))) *status = XXEMUL_STATUS_ADDRESS_FAULT;
        else *result = 1u;
        return 1;
    }
    if (win_equal(name, "MoveToEx") || win_equal(name, "GetCurrentPositionEx")) {
        int move = win_equal(name, "MoveToEx");
        uint64_t point = arg[move ? 3u : 1u];
        o = win_gui_at(p, arg[0]);
        if (!o || o->kind != WIN_GUI_DC || o->owner_id != p->threads[p->thread_current].id) {
            p->last_error = 6u;
            return 1;
        }
        if (!move || point) {
            uint8_t previous[8];
            win_put32(previous, (uint32_t)o->x);
            win_put32(previous + 4u, (uint32_t)o->y);
            if (!win_write(p, point, previous, sizeof(previous))) {
                *status = XXEMUL_STATUS_ADDRESS_FAULT;
                return 1;
            }
        }
        if (move) {
            o->x = (int32_t)arg[1];
            o->y = (int32_t)arg[2];
        }
        *result = 1u;
        return 1;
    }
    if (win_equal(name, "SetRect")) {
        win_region_rect rect = {(int32_t)arg[1], (int32_t)arg[2], (int32_t)arg[3], (int32_t)arg[4]};
        uint8_t bytes[16];
        win_region_put_rect(bytes, &rect);
        if (!win_write(p, arg[0], bytes, sizeof(bytes))) *status = XXEMUL_STATUS_ADDRESS_FAULT;
        else *result = 1u;
        return 1;
    }
    if (win_equal(name, "GetSysColor")) {
        uint32_t index = (uint32_t)arg[0];
        if (index < sizeof(win_gdi_system_colors) / sizeof(*win_gdi_system_colors)) *result = win_gdi_system_colors[index];
        return 1;
    }
    if (win_equal(name, "CreateSolidBrush")) {
        *result = win_gdi_brush(p, (uint32_t)arg[0], 0u);
        return 1;
    }
    if (win_equal(name, "GetObjectType")) {
        o = win_gui_at(p, arg[0]);
        switch (o ? o->kind : 0u) {
            case WIN_GUI_PEN: *result = 1u; break;
            case WIN_GUI_BRUSH: *result = 2u; break;
            case WIN_GUI_DC: *result = o->style == 1u ? 10u : 3u; break; /* OBJ_MEMDC, OBJ_DC */
            case WIN_GUI_PALETTE: *result = 5u; break;
            case WIN_GUI_FONT: *result = 6u; break;
            case WIN_GUI_BITMAP: *result = 7u; break;
            case WIN_GUI_REGION: *result = 8u; break;
            default: if (!arg[0]) p->last_error = 6u; break;
        }
        return 1;
    }
    if (win_equal(name, "CreateHatchBrush")) {
        const int32_t style = (int32_t)arg[0];
        if (style < 0 || style > 12) return 1;
        *result = win_gdi_brush(p, (uint32_t)arg[1], 0u);
        if (*result && style < 6) { /* HS_SOLIDCLR and the values above are solid */
            o = win_gui_at(p, *result);
            o->class_style = WIN_GDI_HATCHED;
            o->minimum = style;
        }
        return 1;
    }
    if (win_equal(name, "CreateBrushIndirect")) {
        uint8_t info[16];
        if (!win_read(p, arg[0], info, width == 8u ? 16u : 12u)) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        const uint32_t style = win_le32(info), color = win_le32(info + 4u);
        const uint64_t hatch = width == 8u ? win_le64(info + 8u) : win_le32(info + 8u);
        const uint64_t call[2] = {hatch, color};
        switch (style) {
            case 0u: *result = win_gdi_brush(p, color, 0u); break;
            case 1u: *result = win_gdi_stock_brush(p, WIN_GDI_NULL_BRUSH); break;
            case 2u: return win_gdi_call(p, "CreateHatchBrush", call, result, status);
            case 3u: return win_gdi_call(p, "CreatePatternBrush", call, result, status);
            case 5u: return win_gdi_call(p, "CreateDIBPatternBrush", call, result, status);
            case 6u: return win_gdi_call(p, "CreateDIBPatternBrushPt", call, result, status);
            default: p->last_error = 87u; break;
        }
        return 1;
    }
    if (win_equal(name, "CreatePatternBrush")) {
        *result = win_gdi_bitmap_brush(p, arg[0]);
        return 1;
    }
    if (win_equal(name, "CreateDIBPatternBrushPt")) {
        *result = win_gdi_dib_brush(p, arg[0], (uint32_t)arg[1], status);
        return 1;
    }
    if (win_equal(name, "CreateDIBPatternBrush")) {
        const win_allocation *block = arg[0] ? win_global_block(p, arg[0]) : NULL;
        *result = win_gdi_dib_brush(p, block ? block->address : 0u, (uint32_t)arg[1], status);
        return 1;
    }
    if (win_equal(name, "SetBrushOrgEx") || win_equal(name, "GetBrushOrgEx")) {
        const int set = win_equal(name, "SetBrushOrgEx");
        const uint64_t output = arg[set ? 3 : 1];
        uint8_t point[8];
        o = win_gui_at(p, arg[0]);
        if (!o || o->kind != WIN_GUI_DC) {
            p->last_error = 6u;
            return 1;
        }
        win_put32(point, (uint32_t)o->mapping.brush_origin[0]);
        win_put32(point + 4u, (uint32_t)o->mapping.brush_origin[1]);
        if (output && !win_write(p, output, point, sizeof(point))) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        if (set) {
            o->mapping.brush_origin[0] = (int32_t)arg[1];
            o->mapping.brush_origin[1] = (int32_t)arg[2];
        }
        *result = set || output;
        return 1;
    }
    if (win_equal(name, "FillRect")) {
        uint8_t bytes[16];
        win_gui_object *brush = win_gui_at(p, arg[2]), *dst;
        uint32_t color;
        o = win_gui_at(p, arg[0]);
        if (!o || o->kind != WIN_GUI_DC) {
            p->last_error = 6u;
            return 1;
        }
        if (brush && brush->kind == WIN_GUI_BRUSH) color = brush->id;
        else if (arg[2] && arg[2] <= sizeof(win_gdi_system_colors) / sizeof(*win_gdi_system_colors))
            color = win_gdi_system_colors[arg[2] - 1u];
        else {
            p->last_error = 6u;
            return 1;
        }
        if (!win_read(p, arg[1], bytes, sizeof(bytes))) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        if (brush && brush->kind == WIN_GUI_BRUSH && brush->style == WIN_GDI_NULL_BRUSH + 1u) {
            *result = 1u;
            return 1;
        }
        dst = win_gdi_surface(p, o, status);
        if (!dst) return 1;
        int32_t left = (int32_t)win_gdi_u32(bytes), top = (int32_t)win_gdi_u32(bytes + 4u);
        int32_t right = (int32_t)win_gdi_u32(bytes + 8u), bottom = (int32_t)win_gdi_u32(bytes + 12u);
        if (right <= left || bottom <= top) { *result = 1u; return 1; }
        win_region_rect mapped = win_gdi_map_box(o, left, top, right, bottom, 0);
        left = mapped.left; top = mapped.top; right = mapped.right; bottom = mapped.bottom;
        if (left < 0) left = 0;
        if (top < 0) top = 0;
        if (right > dst->width) right = dst->width;
        if (bottom > dst->height) bottom = dst->height;
        color = win_gdi_rgb(color);
        const int tiled = brush && brush->kind == WIN_GUI_BRUSH && (brush->resource || brush->class_style);
        for (int32_t y = top; y < bottom; ++y)
            for (int32_t x = left; x < right; ++x)
                if (win_gdi_clip(p, o, x, y)) win_gdi_pixel_store(p, dst, x, y, tiled ? win_gdi_brush_pixel(p, o, brush, x, y) : color);
        *result = 1u;
        return 1;
    }
    if (win_equal(name, "LoadBitmapA") || win_equal(name, "LoadBitmapW")) {
        *result = win_gdi_load_bitmap(p, arg[0], arg[1], win_suffix(name, "W"));
        return 1;
    }
    if (win_equal(name, "CopyImage")) {
        *result = win_gdi_copy_image(p, arg, status);
        return 1;
    }
    if (win_dib_call(p, name, arg, result, status)) return 1;
    if (win_icon_call(p, name, arg, result, status)) return 1;
    if (win_equal(name, "CreateIconFromResource") || win_equal(name, "CreateIconFromResourceEx")) {
        *result = win_gdi_icon_resource(p, arg, win_equal(name, "CreateIconFromResourceEx"));
        if (!*result) p->last_error = 13u;
        return 1;
    }
    if(win_equal(name,"CreateIcon")){
        int32_t cx=(int32_t)arg[1],cy=(int32_t)arg[2];
        unsigned planes=(uint8_t)arg[3],bpp=(uint8_t)arg[4];
        uint64_t mask,colors,total,h,data;
        uint8_t *copy;
        if(cx<=0||cy<=0||cx>8192||cy>8192||planes!=1u){
            p->last_error=87u;
            return 1;
        }
        if(bpp!=1u&&bpp!=32u){
            *status=XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            return 1;
        }
        mask=((uint64_t)(uint32_t)cx+15u)/16u*2u*(uint32_t)cy;
        colors=((uint64_t)(uint32_t)cx*bpp+15u)/16u*2u*(uint32_t)cy;
        total=mask+colors;
        if(total>16u*1024u*1024u){
            p->last_error=8u;
            return 1;
        }
        copy=(uint8_t*)malloc((size_t)total);
        if(!copy){
            p->last_error=8u;
            return 1;
        }
        if(!win_read(p,arg[5],copy,(size_t)mask)||!win_read(p,arg[6],copy+(size_t)mask,(size_t)colors)){
            free(copy);
            *status=XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        h=win_gui_new(p,WIN_GUI_ICON,0u);
        if(!h){
            free(copy);
            p->last_error=8u;
            return 1;
        }
        data=win_heap_alloc(p,total);
        if(!data){
            memset(win_gui_at(p,h),0,sizeof(*o));
            free(copy);
            p->last_error=8u;
            return 1;
        }
        win_find_allocation(p,data)->heap_owner=UINT64_MAX;
        o=win_gui_at(p,h);
        o->resource=data;
        o->resource_size=(uint32_t)total;
        o->width=cx;
        o->height=cy;
        o->instance=arg[0];
        o->increment=(int32_t)mask;
        o->maximum=(int32_t)bpp;
        memcpy(p->emulator->region_data+(size_t)(data-p->emulator->region_address),copy,(size_t)total);
        free(copy);
        *result=h;
        return 1;
    }
    if(win_equal(name,"DestroyIcon")||win_equal(name,"DestroyCursor")){
        win_allocation *a;
        o=win_gui_at(p,arg[0]);
        if(!o||(o->kind!=WIN_GUI_ICON&&o->kind!=WIN_GUI_CURSOR)){
            p->last_error=6u;
            return 1;
        }
        if(o->style==1u){
            p->last_error=87u;
            return 1;
        }
        *result=1u;
        if(!o->resource)return 1; /* a system cursor */
        a=win_find_allocation(p,o->resource);
        if(a)win_allocation_release(p, a);
        memset(o,0,sizeof(*o));
        return 1;
    }
    if (win_equal(name, "CreateDCA") || win_equal(name, "CreateICA") || win_equal(name, "CreateICW")) {
        char driver[32];
        uint64_t selector = arg[0] ? arg[0] : arg[1];
        if (!selector || !win_guest_string(p, selector, driver, sizeof(driver), win_suffix(name, "W"))) {
            p->last_error = 87u;
            return 1;
        }
        if (!win_equal(driver, "DISPLAY") || arg[3]) {
            p->last_error = 50u;
            return 1;
        }
        uint64_t handle = win_gui_new(p, WIN_GUI_DC, 0u);
        if (!handle) {
            p->last_error = 8u;
            return 1;
        }
        o = win_gui_at(p, handle);
        o->owner_id = p->threads[p->thread_current].id;
        o->style = win_equal(name, "CreateDCA") ? WIN_GDI_OWNED_DISPLAY_DC : 2u;
        o->icon[0] = 0xffffffu;
        o->id = 2u;
        *result = handle;
        return 1;
    }
    if(win_equal(name,"CreateCompatibleDC")){
        uint64_t h,bm;
        if(arg[0]){
            o=win_gui_at(p,arg[0]);
            if(!o||o->kind!=WIN_GUI_DC){
                p->last_error=6u;
                return 1;
            }
        }
        bm=win_gdi_default_bitmap(p);
        if(!bm)return 1;
        h=win_gui_new(p,WIN_GUI_DC,0u);
        if(!h){
            p->last_error=8u;
            return 1;
        }
        o=win_gui_at(p,h);
        o->owner_id=p->threads[p->thread_current].id;
        o->style=1u;
        o->resource=bm;
        o->icon[0]=0xffffffu;
        o->id=2u;
        *result=h;
        return 1;
    }
    if(win_equal(name,"DeleteDC")){
        o=win_gui_at(p,arg[0]);
        if(!o||o->kind!=WIN_GUI_DC||(!o->style&&!o->persistent_dc)||o->owner_id!=p->threads[p->thread_current].id){
            p->last_error=6u;
            return 1;
        }
        if (!o->persistent_dc) win_gui_release_dc(p, o);
        *result=1;
        return 1;
    }
    if (win_equal(name, "GdiFlush")) {
        /* The guest renderer applies drawing operations immediately. */
        *result = 1u;
        return 1;
    }
    if (win_equal(name, "SetStretchBltMode") || win_equal(name, "GetStretchBltMode")) {
        o = win_gui_at(p, arg[0]);
        if (!o || o->kind != WIN_GUI_DC) {
            p->last_error = 6u;
            return 1;
        }
        *result = win_stretch_mode(o);
        if (name[0] == 'S') o->mapping.stretch = (uint32_t)arg[1] + 1u; /* Windows checks nothing */
        return 1;
    }
    if (win_equal(name, "GetStockObject")) {
        switch ((uint32_t)arg[0]) {
        case WIN_GDI_WHITE_BRUSH:
        case WIN_GDI_LTGRAY_BRUSH:
        case WIN_GDI_GRAY_BRUSH:
        case WIN_GDI_DKGRAY_BRUSH:
        case WIN_GDI_BLACK_BRUSH:
        case WIN_GDI_NULL_BRUSH:
            *result = win_gdi_stock_brush(p, (unsigned)arg[0]);
            return 1;
        case WIN_GDI_WHITE_PEN:
        case WIN_GDI_BLACK_PEN:
        case WIN_GDI_NULL_PEN:
            *result = win_gdi_stock_pen(p, (unsigned)arg[0]);
            return 1;
        case WIN_GDI_SYSTEM_FONT:
            *result = win_gdi_default_font(p);
            return 1;
        case WIN_GDI_DEFAULT_PALETTE:
            *result = win_gdi_default_palette(p);
            return 1;
        }
        return 0;
    }
    if (win_equal(name, "CreatePalette")) {
        uint8_t header[4], entries[1024];
        uint32_t colors[256];
        if (!arg[0] || !win_read(p, arg[0], header, sizeof(header))) {
            p->last_error = 998u;
            return 1;
        }
        unsigned count = win_le16(header + 2u);
        if (win_le16(header) != 0x0300u || !count || count > 256u) {
            p->last_error = 87u;
            return 1;
        }
        if (!win_read(p, arg[0] + sizeof(header), entries, count * 4u)) {
            p->last_error = 998u;
            return 1;
        }
        for (unsigned i = 0u; i < count; ++i) {
            const uint8_t *entry = entries + i * 4u;
            colors[i] = ((uint32_t)entry[0] << 16u) | ((uint32_t)entry[1] << 8u) | entry[2];
        }
        *result = win_gdi_palette_new(p, colors, count);
        if (!*result) p->last_error = 8u;
        return 1;
    }
    if (win_equal(name, "SelectPalette") || win_equal(name, "RealizePalette")) {
        o = win_gui_at(p, arg[0]);
        if (!o || o->kind != WIN_GUI_DC) {
            if (win_equal(name, "RealizePalette")) *result = UINT32_MAX;
            p->last_error = 6u;
            return 1;
        }
        if (win_equal(name, "SelectPalette")) {
            const win_gui_object *palette = win_gui_at(p, arg[1]);
            if (!palette || palette->kind != WIN_GUI_PALETTE) {
                p->last_error = 6u;
                return 1;
            }
            *result = o->palette ? o->palette : win_gdi_default_palette(p);
            if (*result) o->palette = arg[1];
        } else if (o->palette && o->palette != o->realized_palette) {
            const win_gui_object *palette = win_gui_at(p, o->palette);
            o->realized_palette = o->palette;
            if (palette && palette->kind == WIN_GUI_PALETTE && !palette->id) *result = palette->resource_size;
        }
        return 1;
    }
    if(win_equal(name,"CreateBitmap")){
        int32_t cx=(int32_t)arg[0],cy=(int32_t)arg[1];
        unsigned planes=(uint32_t)arg[2],bpp=(uint32_t)arg[3];
        uint64_t h,count;
        uint8_t *copy=NULL;
        if(cx<0||cy<0||planes!=1u){
            p->last_error=87u;
            return 1;
        }
        if(!cx||!cy){
            cx=cy=1;
            bpp=1u;
        }
        if(bpp!=1u&&bpp!=32u){
            *status=XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            return 1;
        }
        if(cx>8192||cy>8192||(count=((uint64_t)(uint32_t)cx*bpp+15u)/16u*2u*(uint32_t)cy)>16u*1024u*1024u){
            p->last_error=8u;
            return 1;
        }
        if(arg[4]){
            copy=(uint8_t*)malloc((size_t)count);
            if(!copy){
                p->last_error=8u;
                return 1;
            }
            if(!win_read(p,arg[4],copy,(size_t)count)){
                free(copy);
                *status=XXEMUL_STATUS_ADDRESS_FAULT;
                return 1;
            }
        }
        h=win_gdi_bitmap(p,cx,cy,bpp);
        if(h&&copy){
            o=win_gui_at(p,h);
            memcpy(p->emulator->region_data+(size_t)(o->resource-p->emulator->region_address),copy,(size_t)count);
        }
        free(copy);
        *result=h;
        return 1;
    }
    if(win_equal(name,"CreateCompatibleBitmap")){
        unsigned bpp=32u;
        int32_t cx=(int32_t)arg[1],cy=(int32_t)arg[2];
        o=win_gui_at(p,arg[0]);
        if(!o||o->kind!=WIN_GUI_DC){
            p->last_error=6u;
            return 1;
        }
        if(cx<0||cy<0){
            p->last_error=87u;
            return 1;
        }
        if(!cx||!cy){
            cx=cy=1;
            bpp=1u;
        }
        else if(o->style && o->style != WIN_GDI_OWNED_DISPLAY_DC){
            win_gui_object *bm=win_gui_at(p,o->resource);
            if(!bm||bm->kind!=WIN_GUI_BITMAP){
                p->last_error=6u;
                return 1;
            }
            if (bm->dib_section) {
                *result=win_gdi_dib_bitmap(p,cx,cy,bm->dib_section);
                return 1;
            }
            bpp=bm->style;
        }
        *result=win_gdi_bitmap(p,cx,cy,bpp);
        return 1;
    }
    if(win_equal(name,"SelectObject")){
        win_gui_object *obj,*old;
        o=win_gui_at(p,arg[0]);
        obj=win_gui_at(p,arg[1]);
        if(!o||o->kind!=WIN_GUI_DC||!obj){
            p->last_error=6u;
            return 1;
        }
        if(obj->kind==WIN_GUI_BITMAP){
            if(!o->style||o->style==WIN_GDI_OWNED_DISPLAY_DC||
               (!obj->id&&((obj->parent&&obj->parent!=arg[0])||win_gdi_saved_selection(p,arg[1],o)))){
                p->last_error=87u;
                return 1;
            }
            old=win_gui_at(p,o->resource);
            *result=o->resource;
            if(old&&!old->id)old->parent=0;
            o->resource=arg[1];
            if(!obj->id)obj->parent=arg[0];
            return 1;
        }
        if(obj->kind==WIN_GUI_FONT){
            if(!o->font){
                o->font=win_gdi_default_font(p);
                if(!o->font)return 1;
            }
            *result=o->font;
            o->font=arg[1];
            return 1;
        }
        if (obj->kind == WIN_GUI_BRUSH) {
            *result = o->brush ? o->brush : win_gdi_stock_brush(p, WIN_GDI_WHITE_BRUSH);
            if (*result) o->brush = arg[1];
            return 1;
        }
        if (obj->kind == WIN_GUI_PEN) {
            *result = o->pen ? o->pen : win_gdi_stock_pen(p, WIN_GDI_BLACK_PEN);
            if (*result) o->pen = arg[1];
            return 1;
        }
        *status=XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        return 1;
    }
    if(win_equal(name,"SetBkColor")||win_equal(name,"SetTextColor")||win_equal(name,"SetBkMode")){
        o=win_gui_at(p,arg[0]);
        if(!o||o->kind!=WIN_GUI_DC){
            p->last_error=6u;
            *result=UINT32_MAX;
            return 1;
        }
        if(win_equal(name,"SetBkMode")){
            if((uint32_t)arg[1]!=1u&&(uint32_t)arg[1]!=2u){
                p->last_error=87u;
                return 1;
            }
            *result=o->id?o->id:2u;
            o->id=(uint32_t)arg[1];
        }
        else{
            unsigned field=win_equal(name,"SetBkColor")?0u:1u;
            *result=o->icon[field];
            o->icon[field]=(uint32_t)arg[1]&0xffffffu;
        }
        return 1;
    }
    if (win_equal(name, "GetBkColor")) {
        o = win_gui_at(p, arg[0]);
        if (!o || o->kind != WIN_GUI_DC) {
            p->last_error = 6u;
            *result = UINT32_MAX;
        } else *result = o->icon[0];
        return 1;
    }
    if (win_equal(name, "PatBlt")) {
        *result = win_gdi_pat_blt(p, arg, status);
        return 1;
    }
    if (win_equal(name, "SetBitmapBits")) {
        uint32_t amount = (uint32_t)arg[1];
        o = win_gui_at(p, arg[0]);
        if (!o || o->kind != WIN_GUI_BITMAP || !amount) {
            if (!o || o->kind != WIN_GUI_BITMAP) p->last_error = 6u;
            return 1;
        }
        if (amount > o->resource_size) amount = o->resource_size;
        if (win_crt_copy(p, o->resource, arg[2], amount) != XXEMUL_STATUS_OK) *status = XXEMUL_STATUS_ADDRESS_FAULT;
        else *result = amount;
        return 1;
    }
    if(win_equal(name,"GetBitmapBits")){
        uint32_t amount=(uint32_t)arg[1];
        o=win_gui_at(p,arg[0]);
        if(!o||o->kind!=WIN_GUI_BITMAP){
            p->last_error=6u;
            return 1;
        }
        if((int32_t)amount<0){
            p->last_error=87u;
            return 1;
        }
        if(amount>o->resource_size)amount=o->resource_size;
        if(!amount)return 1;
        uint8_t *copy=(uint8_t*)malloc(amount);
        if(!copy){
            p->last_error=8u;
            return 1;
        }
        memcpy(copy,p->emulator->region_data+(size_t)(o->resource-p->emulator->region_address),amount);
        int written=win_write(p,arg[2],copy,amount);
        free(copy);
        if(!written){
            *status=XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        *result=amount;
        return 1;
    }
    int blend = win_equal(name, "AlphaBlend") || win_equal(name, "GdiAlphaBlend");
    if(blend||win_equal(name,"BitBlt")||win_equal(name,"StretchBlt")){
        win_gui_object *source_dc,*src,*dst;
        int stretch=blend||win_equal(name,"StretchBlt");
        uint32_t rop=blend?0xcc0020u:(uint32_t)arg[stretch?10u:8u],*copy,pattern=0u;
        const win_gui_object *tiled = NULL;
        int32_t x=(int32_t)arg[1],y=(int32_t)arg[2],cx=(int32_t)arg[3],cy=(int32_t)arg[4],sx=(int32_t)arg[6],sy=(int32_t)arg[7];
        int32_t source_width=stretch?(int32_t)arg[8]:cx,source_height=stretch?(int32_t)arg[9]:cy;
        o=win_gui_at(p,arg[0]);
        source_dc=win_gui_at(p,arg[5]);
        if(!o||o->kind!=WIN_GUI_DC||!source_dc||source_dc->kind!=WIN_GUI_DC){
            p->last_error=6u;
            return 1;
        }
        const unsigned truth = rop >> 16u & 0xffu;
        x = win_gdi_dx(o, x); y = win_gdi_dy(o, y);
        sx = win_gdi_dx(source_dc, sx); sy = win_gdi_dy(source_dc, sy);
        cx = win_gdi_axis(o, 0, cx, 0, 1); cy = win_gdi_axis(o, 1, cy, 0, 1);
        source_width = win_gdi_axis(source_dc, 0, source_width, 0, 1);
        source_height = win_gdi_axis(source_dc, 1, source_height, 0, 1);
        dst=win_gdi_surface(p,o,status);
        if(!dst)return 1;
        src=win_gdi_surface(p,source_dc,status);
        if(!src)return 1;
        if ((truth ^ truth >> 4u) & 15u) { /* the operation uses the brush */
            const win_gui_object *brush = win_gui_at(p, o->brush);
            pattern = brush ? win_gdi_rgb(brush->id) : 0x00ffffffu;
            if (brush && (brush->resource || brush->class_style)) tiled = brush;
        }
        if(!dst||!src||dst->kind!=WIN_GUI_BITMAP||src->kind!=WIN_GUI_BITMAP){
            p->last_error=6u;
            return 1;
        }
        const int mirror = !blend && (cx < 0) != (source_width < 0), flip = !blend && (cy < 0) != (source_height < 0);
        if (!blend && (cx == INT32_MIN || cy == INT32_MIN || source_width == INT32_MIN || source_height == INT32_MIN)) cx = 0;
        if (!blend && cx < 0) { x += cx + 1; cx = -cx; }
        if (!blend && cy < 0) { y += cy + 1; cy = -cy; }
        if (!blend && source_width < 0) { sx += source_width + 1; source_width = -source_width; }
        if (!blend && source_height < 0) { sy += source_height + 1; source_height = -source_height; }
        if (!blend && (!cx || !cy || !source_width || !source_height)) {
            *result = 1u;
            return 1;
        }
        const int partial = sx < 0 || sy < 0 || sx > src->width || source_width > src->width - sx || sy > src->height || source_height > src->height - sy;
        if (cx <= 0 || cy <= 0 || source_width <= 0 || source_height <= 0 || (blend && partial)) {
            p->last_error=87u;
            return 1;
        }
        if (blend && (((uint32_t)arg[10] & 0xfe00ffffu) || ((arg[10] & 0x01000000u) && src->style != 32u) ||
                      (src == dst && x < sx + source_width && sx < x + cx && y < sy + source_height && sy < y + cy))) {
            p->last_error = 87u;
            return 1;
        }
        if((uint64_t)(uint32_t)cx*(uint32_t)cy>4u*1024u*1024u){
            p->last_error=8u;
            return 1;
        }
        /* Pixels outside the destination are left out; the rest keeps its scale. */
        const int near_size=!mirror&&!flip&&abs(source_width-cx)<=1&&abs(source_height-cy)<=1;
        const int32_t first_row=y<0?(y<-cy?cy:-y):0,first_col=x<0?(x<-cx?cx:-x):0;
        const int32_t end_row=(int64_t)y+cy>dst->height?dst->height-y:cy,end_col=(int64_t)x+cx>dst->width?dst->width-x:cx;
        if(first_row>=end_row||first_col>=end_col){
            *result=1u;
            return 1;
        }
        const uint32_t *screen = NULL;
        if ((!source_dc->style || source_dc->style == WIN_GDI_OWNED_DISPLAY_DC) && !source_dc->parent) {
            if (win_compose_desktop(p) != XXEMUL_STATUS_OK) {
                p->last_error = 8u;
                return 1;
            }
            screen = p->device_pixels;
        }
        copy=(uint32_t*)malloc((size_t)cx*(uint32_t)cy*sizeof(*copy));
        if(!copy){
            p->last_error=8u;
            return 1;
        }
        for(int32_t row=first_row;row<end_row;row++){
            int32_t source_y=win_gdi_stretched(row,source_height,cy,near_size);
            source_y = sy + (flip ? source_height - 1 - source_y : source_y);
            if (source_y < 0 || source_y >= src->height) continue;
            for(int32_t col=first_col;col<end_col;col++){
                int32_t source_x=win_gdi_stretched(col,source_width,cx,near_size);
                source_x = sx + (mirror ? source_width - 1 - source_x : source_x);
                if (source_x < 0 || source_x >= src->width) continue;
                uint32_t pixel = screen ? screen[(size_t)source_y * WIN_DESKTOP_WIDTH + (size_t)source_x] & UINT32_C(0x00ffffff) :
                                          win_gdi_pixel(p,src,source_x,source_y);
                if(src->style==1u&&!src->dib_section&&dst->style>1u)pixel=win_gdi_rgb((uint32_t)(pixel?o->icon[0]:o->icon[1]));
                else if(src->style>1u&&dst->style==1u&&!dst->dib_section)pixel=(pixel&0xffffffu)==win_gdi_rgb((uint32_t)source_dc->icon[0])?0xffffffu:0u;
                copy[(size_t)row*(uint32_t)cx+col]=pixel;
            }
        }
        if (!blend && !near_size && !screen && (cx != source_width || cy != source_height)) {
            /* The stretching mode matters only where pixels are joined. */
            const uint32_t pair[2] = {win_gdi_rgb((uint32_t)o->icon[1]), win_gdi_rgb((uint32_t)o->icon[0])};
            const int expand = src->style == 1u && !src->dib_section && dst->style > 1u, monochrome = dst->style == 1u && !dst->dib_section;
            const win_stretch_source whole = {NULL, src, expand ? pair : NULL, src->width, src->height, sx, sy, source_width, source_height, mirror, flip};
            const unsigned mode = win_stretch_mode(o);
            uint32_t *smooth = mode == 4u && !monochrome ? win_stretch_smooth(p, &whole, cx, cy) : NULL;
            if (smooth) memcpy(copy, smooth, (size_t)cx * (uint32_t)cy * sizeof(*copy));
            else if (mode && mode < 3u && !monochrome && (cx < source_width || cy < source_height))
                for (int32_t row = first_row; row < end_row; ++row)
                    for (int32_t col = first_col; col < end_col; ++col)
                        copy[(size_t)row * (uint32_t)cx + col] = win_stretch_shrunk(p, &whole, mode, col, row, cx, cy, copy[(size_t)row * (uint32_t)cx + col]);
            free(smooth);
        }
        for(int32_t row=first_row;row<end_row;row++)for(int32_t col=first_col;col<end_col;col++){
            if (partial) { /* nothing is drawn where the source has no pixel */
                const int32_t u = win_gdi_stretched(col, source_width, cx, near_size), v = win_gdi_stretched(row, source_height, cy, near_size);
                const int64_t from_x = (int64_t)sx + (mirror ? source_width - 1 - u : u), from_y = (int64_t)sy + (flip ? source_height - 1 - v : v);
                if (from_x < 0 || from_y < 0 || from_x >= src->width || from_y >= src->height) continue;
            }
            uint32_t a=copy[(size_t)row*(uint32_t)cx+col],b=win_gdi_pixel(p,dst,x+col,y+row),v;
            if (tiled) pattern = win_gdi_brush_pixel(p, o, tiled, x + col, y + row);
            if (blend) v = win_gdi_blend(a, b, (uint32_t)arg[10]);
            else v = win_gdi_rop3(truth, pattern, a, b);
            if(win_gdi_clip(p,o,x+col,y+row))win_gdi_pixel_store(p,dst,x+col,y+row,dst->style==1u&&!dst->dib_section?(v&0xffffffu)!=0:v);
        }
        free(copy);
        *result=1u;
        return 1;
    }
    if(win_equal(name,"CreateDIBSection")){
        *result=win_gdi_dib_section(p,arg);
        return 1;
    }
    if(win_equal(name,"CreateDIBitmap")){
        uint8_t header[124],info[124],*pixels=NULL;
        uint32_t size,format,bpp,source_stride,palette[256]={0};
        uint32_t masks[3]={31u,31u,31u};
        unsigned shifts[3]={10u,5u,0u};
        int32_t cx,cy;
        uint64_t count,h;
        o=win_gui_at(p,arg[0]);
        if(!o||o->kind!=WIN_GUI_DC||o->owner_id!=p->threads[p->thread_current].id){
            p->last_error=6u;
            return 1;
        }
        if(!win_read(p,arg[1],header,40u)){
            *status=XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        size=win_gdi_u32(header);
        cx=(int32_t)win_gdi_u32(header+4);
        cy=(int32_t)win_gdi_u32(header+8);
        format=win_gdi_u32(header+16);
        bpp=win_le16(header+14u);
        if((size!=40u&&size!=108u&&size!=124u)||cx<=0||!cy||cy==INT32_MIN||win_le16(header+12u)!=1u||((uint32_t)arg[2]&~UINT32_C(4))||(uint32_t)arg[5]>1u){
            p->last_error=87u;
            return 1;
        }
        if(size>40u&&!win_read(p,arg[1],header,size)){
            *status=XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        if(cx>8192||cy>8192||cy< -8192){
            p->last_error=8u;
            return 1;
        }
        int rle=(format==1u && bpp==8u)||(format==2u && bpp==4u);
        if(rle && cy<0){
            p->last_error=87u;
            return 1;
        }
        if((bpp!=1u&&bpp!=4u&&bpp!=8u&&bpp!=16u&&bpp!=24u&&bpp!=32u)||
           (format && !rle && (format!=3u || (bpp!=16u && bpp!=32u)))){
            if (win_trace_enabled()) fprintf(stderr, "[xxemul CreateDIBitmap] unimplemented %u-bpp compression %u\n", bpp, format);
            *status=XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            return 1;
        }
        count=(uint64_t)(uint32_t)cx*4u*(uint32_t)(cy<0?-cy:cy);
        if(count>16u*1024u*1024u){
            p->last_error=8u;
            return 1;
        }
        source_stride=(uint32_t)(((uint64_t)(uint32_t)cx*bpp+31u)/32u*4u);
        if(arg[2]&4u){
            if(!win_read(p,arg[4],info,size)){
                *status=XXEMUL_STATUS_ADDRESS_FAULT;
                return 1;
            }
            if(win_gdi_u32(info)!=size||win_gdi_u32(info+4)!=(uint32_t)cx||win_gdi_u32(info+8)!=(uint32_t)cy||
               win_le16(info+12u)!=1u||win_le16(info+14u)!=bpp||win_gdi_u32(info+16)!=format){
                p->last_error=87u;
                return 1;
            }
            if(format==3u){ /* BI_BITFIELDS */
                uint8_t mask_bytes[12];
                if(!win_read(p,arg[4]+40u,mask_bytes,sizeof(mask_bytes))){
                    *status=XXEMUL_STATUS_ADDRESS_FAULT;
                    return 1;
                }
                if(!win_gdi_rgb_masks(mask_bytes,bpp,masks,shifts)){
                    p->last_error=87u;
                    return 1;
                }
            }else if(bpp<=8u){
                uint8_t table[1024];
                uint32_t colors=win_gdi_u32(info+32u);
                unsigned entry_size=(uint32_t)arg[5]?2u:4u;
                if(!colors)colors=1u<<bpp;
                if(colors>(1u<<bpp)){
                    p->last_error=87u;
                    return 1;
                }
                if(!win_read(p,arg[4]+size,table,colors*entry_size)){
                    *status=XXEMUL_STATUS_ADDRESS_FAULT;
                    return 1;
                }
                if((uint32_t)arg[5]){
                    uint64_t selected=o->palette?o->palette:win_gdi_default_palette(p);
                    const win_gui_object *logical=win_gui_at(p,selected);
                    if(!logical){
                        p->last_error=8u;
                        return 1;
                    }
                    for(uint32_t i=0u;i<colors;++i){
                        uint16_t index=win_le16(table+i*2u);
                        if(index<logical->resource_size)palette[i]=logical->palette_entries[index];
                    }
                }else{
                    for(uint32_t i=0u;i<colors;++i)palette[i]=win_gdi_u32(table+i*4u)&0xffffffu;
                }
            }
            size_t source_size=rle?win_gdi_u32(info+20u):(size_t)source_stride*(uint32_t)(cy<0?-cy:cy);
            if(source_size<2u || source_size>WIN_MAX_IO){
                p->last_error=87u;
                return 1;
            }
            pixels=malloc(source_size);
            if(!pixels){
                p->last_error=8u;
                return 1;
            }
            if(!win_read(p,arg[3],pixels,source_size)){
                free(pixels);
                *status=XXEMUL_STATUS_ADDRESS_FAULT;
                return 1;
            }
            if(rle){
                uint8_t *indices=calloc((size_t)cx*(uint32_t)cy,1u);
                if(!indices){
                    free(pixels);
                    p->last_error=8u;
                    return 1;
                }
                int decoded=xx_bmp_decode_rle(pixels,source_size,bpp==4u,(uint32_t)cx,(uint32_t)cy,indices,NULL);
                free(pixels);
                if(!decoded){
                    free(indices);
                    p->last_error=13u;
                    return 1;
                }
                pixels=indices;
                source_stride=(uint32_t)cx;
            }
        }
        h=win_gdi_bitmap(p,cx,cy<0?-cy:cy,32u);
        if(!h){
            free(pixels);
            return 1;
        }
        o=win_gui_at(p,h);
        if(pixels){
            size_t row=(size_t)cx*4u;
            const int top_down=cy<0;
            for(int32_t y=0;y<o->height;y++){
                const int32_t source_y=top_down?y:o->height-1-y;
                const uint8_t *src=pixels+(size_t)source_y*source_stride;
                uint8_t *dst=p->emulator->region_data+(size_t)(o->resource-p->emulator->region_address)+(size_t)y*row;
                if(bpp==32u && !format){
                    memcpy(dst,src,row);
                    continue;
                }
                for(uint32_t x=0u;x<(uint32_t)cx;++x){
                    uint32_t color;
                    if(rle){
                        color=palette[src[x]];
                    }else if(bpp<=8u){
                        uint32_t bit=x*bpp;
                        color=palette[(src[bit/8u]>>(8u-bpp-(bit%8u)))&((1u<<bpp)-1u)];
                    }else if(bpp==16u || bpp==32u){
                        uint32_t rgb=bpp==16u?win_le16(src+x*2u):win_le32(src+x*4u);
                        color=win_gdi_masked_rgb(rgb,masks,shifts);
                    }else{
                        const uint8_t *bgr=src+x*3u;
                        color=bgr[0]|((uint32_t)bgr[1]<<8u)|((uint32_t)bgr[2]<<16u);
                    }
                    win_put32(dst+x*4u,color);
                }
            }
            free(pixels);
        }
        *result=h;
        return 1;
    }
    if(win_equal(name,"GetObjectA")||win_equal(name,"GetObjectW")){
        uint8_t bitmap[104]={
            0
        };
        unsigned amount=width==8u?32u:24u;
        o=win_gui_at(p,arg[0]);
        if (o && (o->kind == WIN_GUI_BRUSH || o->kind == WIN_GUI_PEN)) {
            uint8_t object[16] = {0};
            const int brush = o->kind == WIN_GUI_BRUSH;
            amount = brush && width == 4u ? 12u : sizeof(object);
            if (brush) {
                win_put32(object, o->class_style ? o->class_style : o->style == WIN_GDI_NULL_BRUSH + 1u ? 1u : 0u); /* BS_NULL, BS_SOLID */
                win_put32(object + 4u, o->id);
                win_put32(object + 8u, (uint32_t)o->minimum);
            } else {
                win_put32(object, o->style ? o->style - 1u : o->id == WIN_GDI_NULL_PEN ? 5u : 0u);
                win_put32(object + 4u, o->style ? (uint32_t)o->width : o->id == WIN_GDI_NULL_PEN ? 0u : 1u);
                win_put32(object + 12u, o->style ? o->id : o->id == WIN_GDI_WHITE_PEN ? 0xffffffu : 0u);
            }
            if (arg[2] && (int32_t)arg[1] < (int32_t)amount) p->last_error = 87u;
            else if (arg[2] && !win_write(p, arg[2], object, amount)) *status = XXEMUL_STATUS_ADDRESS_FAULT;
            else *result = amount;
            return 1;
        }
        if(!o||o->kind!=WIN_GUI_BITMAP)return 0;
        if(!arg[2]){
            *result=amount;
            return 1;
        }
        if((int32_t)arg[1]<(int32_t)amount){
            p->last_error=87u;
            return 1;
        }
        win_put32(bitmap+4,(uint32_t)o->width);
        win_put32(bitmap+8,(uint32_t)o->height);
        win_put32(bitmap+12,(uint32_t)o->increment);
        bitmap[16]=1u;
        bitmap[18]=(uint8_t)o->style;
        if (o->dib_section) {
            unsigned dib_amount=width==8u?104u:84u;
            if (width==8u) win_put64(bitmap+24u,o->resource);
            else win_put32(bitmap+20u,(uint32_t)o->resource);
            if ((int32_t)arg[1]>=(int32_t)dib_amount) {
                memcpy(bitmap+amount,o->dib_section->header,sizeof(o->dib_section->header));
                amount=dib_amount;
            }
        }
        if(!win_write(p,arg[2],bitmap,amount)){
            *status=XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        *result=amount;
        return 1;
    }
    if(win_equal(name,"DeleteObject")){
        o=win_gui_at(p,arg[0]);
        if (o && ((o->kind == WIN_GUI_PEN && !o->style) || (o->kind == WIN_GUI_BRUSH && o->style) ||
                  (o->kind == WIN_GUI_FONT && o->id == WIN_GDI_SYSTEM_FONT && o->style == 1u))) {
            *result = 1u;
            return 1;
        }
        if (o && win_gdi_saved_selection(p, arg[0], NULL)) {
            p->last_error = 170u;
            return 1;
        }
        if (o && o->kind == WIN_GUI_PALETTE) {
            if (!o->id) {
                for (size_t i = 0u; i < WIN_GUI_OBJECTS; ++i) {
                    win_gui_object *dc = &p->gui_objects[i];
                    if (!dc->active || dc->kind != WIN_GUI_DC) continue;
                    if (dc->palette == arg[0]) dc->palette = 0u;
                    if (dc->realized_palette == arg[0]) dc->realized_palette = 0u;
                }
                free(o->palette_entries);
                memset(o, 0, sizeof(*o));
            }
            *result = 1u;
            return 1;
        }
        if (o && (o->kind == WIN_GUI_BRUSH || o->kind == WIN_GUI_PEN)) {
            for (size_t i = 0u; i < WIN_GUI_OBJECTS; ++i)
                if (p->gui_objects[i].active && p->gui_objects[i].kind == WIN_GUI_DC &&
                    (p->gui_objects[i].brush == arg[0] || p->gui_objects[i].pen == arg[0])) {
                    p->last_error = 170u;
                    return 1;
                }
            if (o->kind == WIN_GUI_BRUSH && o->resource) {
                const uint64_t bitmap = o->resource;
                uint64_t ignored;
                (void)win_gdi_call(p, "DeleteObject", &bitmap, &ignored, status);
            }
            memset(o, 0, sizeof(*o));
            *result = 1u;
            return 1;
        }
        if(o&&o->kind==WIN_GUI_FONT){
            for(size_t i=0;i<WIN_GUI_OBJECTS;i++)if(p->gui_objects[i].active&&p->gui_objects[i].kind==WIN_GUI_DC&&p->gui_objects[i].font==arg[0]){
                p->last_error=170u;
                return 1;
            }
        }
        win_allocation *a;
        o=win_gui_at(p,arg[0]);
        if(!o||o->kind!=WIN_GUI_BITMAP)return 0;
        if(o->id){
            *result=1;
            return 1;
        }
        if(o->parent){
            p->last_error=170u;
            return 1;
        }
        a=win_find_allocation(p,o->resource);
        if(a)win_allocation_release(p, a);
        free(o->dib_section);
        memset(o,0,sizeof(*o));
        *result=1u;
        return 1;
    }
    return 0;
}
