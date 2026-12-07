/* Owned DDB storage for the headless display profile, without a renderer. */
#define WIN_GDI_SYSTEM_FONT_HEIGHT 16u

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
        win_find_allocation(process,object->resource)->active=0u;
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
static uint64_t win_gdi_default_font(xxemul_windows *p)
{
    size_t i;
    uint64_t h;
    win_gui_object *o;
    static const char name[]="System";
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
    for(i=0;i<sizeof(name);i++)o->text[i]=(uint8_t)name[i];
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

static uint64_t win_gdi_default_brush(xxemul_windows *p)
{
    for (size_t i = 0u; i < WIN_GUI_OBJECTS; ++i) {
        const win_gui_object *object = &p->gui_objects[i];
        if (object->active && object->kind == WIN_GUI_BRUSH && object->style == 1u) return 0x10000u + i;
    }
    return win_gdi_brush(p, 0x00ffffffu, 1u);
}
static uint8_t *win_gdi_bitmap_row(xxemul_windows *p,win_gui_object *o,int32_t y)
{
    int32_t row=o->dib_section && (int32_t)win_le32(o->dib_section->header+8u)<0 ? y : o->height-1-y;
    return p->emulator->region_data+(size_t)(o->resource-p->emulator->region_address)+(size_t)row*(uint32_t)o->increment;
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
        return (((value>>10u)&31u)*255u/31u<<16u) | (((value>>5u)&31u)*255u/31u<<8u) | ((value&31u)*255u/31u);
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
    if (o->style==16u) {
        win_put16(pixel,(uint16_t)(((value>>9u)&0x7c00u)|((value>>6u)&0x03e0u)|((value>>3u)&0x001fu)));
    } else if (o->style==24u) {
        pixel[0]=(uint8_t)value;
        pixel[1]=(uint8_t)(value>>8u);
        pixel[2]=(uint8_t)(value>>16u);
    } else win_put32(pixel,value);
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
    const uint8_t *dib = p->emulator->region_data + (size_t)(address - p->emulator->region_address);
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
                    win_find_allocation(p, bitmap->resource)->active = 0u;
                    memset(bitmap, 0, sizeof(*bitmap));
                    goto malformed;
                }
                pixel = win_le32(palette + index * 4u);
            } else if (depth == 16u) {
                const uint16_t rgb = win_le16(row + (size_t)x * 2u);
                const unsigned red = (rgb >> 10u) & 31u, green = (rgb >> 5u) & 31u, blue = rgb & 31u;
                pixel = ((red * 255u / 31u) << 16u) | ((green * 255u / 31u) << 8u) | (blue * 255u / 31u);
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
        const uint8_t *text = p->emulator->region_data + (size_t)(arg[1] - p->emulator->region_address);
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
    const win_gui_object *font = win_gui_at(p, dc->font);
    int64_t height, advance, leading;
    win_gdi_font_measure(font, &height, &advance, &leading);
    if (height > INT32_MAX || advance > INT32_MAX) {
        p->last_error = 534u;
        return 0u;
    }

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
    if (!win_write(p, arg[1], bytes, size)) {
        p->last_error = 998u;
        return 0u;
    }
    return 1u;
}

static uint64_t win_gdi_text_face(xxemul_windows *p, const uint64_t *arg, int wide)
{
    static const uint16_t default_face[] = {'S', 'y', 's', 't', 'e', 'm', 0};
    const win_gui_object *dc = win_gui_at(p, arg[0]);
    if (!dc || dc->kind != WIN_GUI_DC) {
        p->last_error = 6u;
        return 0u;
    }
    const win_gui_object *font = win_gui_at(p, dc->font);
    const uint16_t *face = font && font->kind == WIN_GUI_FONT && font->text[0] ? font->text : default_face;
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
static int win_gdi_call(xxemul_windows *p,const char *name,const uint64_t *arg,uint64_t *result,xxemul_status *status)
{
    win_gui_object *o;
    uint8_t width=win_word_size(p->emulator);
    if (win_equal(name, "GetTextExtentPointA") || win_equal(name, "GetTextExtentPointW") ||
        win_equal(name, "GetTextExtentPoint32A") || win_equal(name, "GetTextExtentPoint32W")) {
        *result = win_gdi_text_extent(p, arg, win_suffix(name, "W"));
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
        dst = win_gdi_surface(p, o, status);
        if (!dst) return 1;
        int32_t left = (int32_t)win_gdi_u32(bytes), top = (int32_t)win_gdi_u32(bytes + 4u);
        int32_t right = (int32_t)win_gdi_u32(bytes + 8u), bottom = (int32_t)win_gdi_u32(bytes + 12u);
        if (left < 0) left = 0;
        if (top < 0) top = 0;
        if (right > dst->width) right = dst->width;
        if (bottom > dst->height) bottom = dst->height;
        color = win_gdi_rgb(color);
        for (int32_t y = top; y < bottom; ++y)
            for (int32_t x = left; x < right; ++x)
                if (win_gdi_clip(p, o, x, y)) win_gdi_pixel_store(p, dst, x, y, color);
        *result = 1u;
        return 1;
    }
    if (win_equal(name, "LoadBitmapA") || win_equal(name, "LoadBitmapW")) {
        *result = win_gdi_load_bitmap(p, arg[0], arg[1], win_suffix(name, "W"));
        return 1;
    }
    if(win_equal(name,"StretchDIBits"))return win_stretch_dib(p,arg,result,status);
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
    if(win_equal(name,"DestroyIcon")){
        win_allocation *a;
        o=win_gui_at(p,arg[0]);
        if(!o||o->kind!=WIN_GUI_ICON){
            p->last_error=6u;
            return 1;
        }
        if(o->style==1u){
            p->last_error=87u;
            return 1;
        }
        a=win_find_allocation(p,o->resource);
        if(a)a->active=0;
        memset(o,0,sizeof(*o));
        *result=1u;
        return 1;
    }
    if (win_equal(name, "CreateICA") || win_equal(name, "CreateICW")) {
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
        o->style = 2u; /* Device information context. */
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
        win_gui_object *bm;
        o=win_gui_at(p,arg[0]);
        if(!o||o->kind!=WIN_GUI_DC||!o->style||o->owner_id!=p->threads[p->thread_current].id){
            p->last_error=6u;
            return 1;
        }
        bm=win_gui_at(p,o->resource);
        if(bm&&bm->kind==WIN_GUI_BITMAP&&!bm->id)bm->parent=0;
        memset(o,0,sizeof(*o));
        *result=1;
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
        else if(o->style){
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
            if(!o->style||(obj->parent&&obj->parent!=arg[0]&&!obj->id)){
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
            *result = o->brush ? o->brush : win_gdi_default_brush(p);
            if (*result) o->brush = arg[1];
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
    if(win_equal(name,"BitBlt")||win_equal(name,"StretchBlt")){
        win_gui_object *source_dc,*src,*dst;
        uint32_t rop=(uint32_t)arg[win_equal(name,"StretchBlt")?10u:8u],*copy,pattern=0u;
        int32_t x=(int32_t)arg[1],y=(int32_t)arg[2],cx=(int32_t)arg[3],cy=(int32_t)arg[4],sx=(int32_t)arg[6],sy=(int32_t)arg[7];
        if(win_equal(name,"StretchBlt")&&((int32_t)arg[8]!=cx||(int32_t)arg[9]!=cy)){
            *status=XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            return 1;
        }
        o=win_gui_at(p,arg[0]);
        source_dc=win_gui_at(p,arg[5]);
        if(!o||o->kind!=WIN_GUI_DC||!source_dc||source_dc->kind!=WIN_GUI_DC){
            p->last_error=6u;
            return 1;
        }
        if(rop!=0xcc0020u&&rop!=0x8800c6u&&rop!=0xee0086u&&rop!=0x660046u&&rop!=0x330008u&&rop!=0x1100a6u&&rop!=0x42u&&rop!=0xff0062u&&rop!=0xe20746u){
            *status=XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            return 1;
        }
        dst=win_gdi_surface(p,o,status);
        if(!dst)return 1;
        src=win_gdi_surface(p,source_dc,status);
        if(!src)return 1;
        if (rop == 0xe20746u) {
            const win_gui_object *brush = win_gui_at(p, o->brush);
            pattern = brush ? win_gdi_rgb(brush->id) : 0x00ffffffu;
        }
        if(!dst||!src||dst->kind!=WIN_GUI_BITMAP||src->kind!=WIN_GUI_BITMAP){
            p->last_error=6u;
            return 1;
        }
        if(cx<=0||cy<=0||x<0||y<0||sx<0||sy<0||x>dst->width||cx>dst->width-x||y>dst->height||cy>dst->height-y||sx>src->width||cx>src->width-sx||sy>src->height||cy>src->height-sy){
            p->last_error=87u;
            return 1;
        }
        if((uint64_t)(uint32_t)cx*(uint32_t)cy>4u*1024u*1024u){
            p->last_error=8u;
            return 1;
        }
        copy=(uint32_t*)malloc((size_t)cx*(uint32_t)cy*sizeof(*copy));
        if(!copy){
            p->last_error=8u;
            return 1;
        }
        for(int32_t row=0;row<cy;row++)for(int32_t col=0;col<cx;col++){
            uint32_t pixel=win_gdi_pixel(p,src,sx+col,sy+row);
            if(src->style==1u&&!src->dib_section&&dst->style>1u)pixel=win_gdi_rgb((uint32_t)(pixel?o->icon[0]:o->icon[1]));
            else if(src->style>1u&&dst->style==1u&&!dst->dib_section)pixel=(pixel&0xffffffu)==win_gdi_rgb((uint32_t)source_dc->icon[0])?0xffffffu:0u;
            copy[(size_t)row*(uint32_t)cx+col]=pixel;
        }
        for(int32_t row=0;row<cy;row++)for(int32_t col=0;col<cx;col++){
            uint32_t a=copy[(size_t)row*(uint32_t)cx+col],b=win_gdi_pixel(p,dst,x+col,y+row),v;
            switch(rop){
                case 0xcc0020u:v=a;
                break;
                case 0x8800c6u:v=a&b;
                break;
                case 0xee0086u:v=a|b;
                break;
                case 0x660046u:v=a^b;
                break;
                case 0x330008u:v=~a;
                break;
                case 0x1100a6u:v=~(a|b);
                break;
                case 0xe20746u:v=(a&pattern)|(~a&b); /* DSPDxax */
                break;
                case 0x42u:v=0;
                break;
                default:v=UINT32_MAX;
                break;
            }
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
        uint32_t size,format,colors,source_stride,palette[2]={
            0,0xffffffu
        };
        int32_t cx,cy;
        uint64_t count,h,data;
        win_allocation *allocation;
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
        colors=win_gdi_u32(header+12);
        if((size!=40u&&size!=108u&&size!=124u)||cx<=0||!cy||cy==INT32_MIN||(colors&0xffffu)!=1u||((uint32_t)arg[2]&~UINT32_C(4))||(uint32_t)arg[5]>1u){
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
        if(((colors>>16)!=32u&&(colors>>16)!=1u)||format||(uint32_t)arg[5]){
            *status=XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            return 1;
        }
        count=(uint64_t)(uint32_t)cx*4u*(uint32_t)(cy<0?-cy:cy);
        if(count>16u*1024u*1024u){
            p->last_error=8u;
            return 1;
        }
        source_stride=(uint32_t)(((uint64_t)(uint32_t)cx*(colors>>16)+31u)/32u*4u);
        if(arg[2]&4u){
            if(!win_read(p,arg[4],info,size)){
                *status=XXEMUL_STATUS_ADDRESS_FAULT;
                return 1;
            }
            if(win_gdi_u32(info)!=size||win_gdi_u32(info+4)!=(uint32_t)cx||win_gdi_u32(info+8)!=(uint32_t)cy||win_gdi_u32(info+12)!=colors||win_gdi_u32(info+16)!=format){
                p->last_error=87u;
                return 1;
            }
            if((colors>>16)==1u){
                uint8_t table[8];
                if(!win_read(p,arg[4]+size,table,8u)){
                    *status=XXEMUL_STATUS_ADDRESS_FAULT;
                    return 1;
                }
                palette[0]=win_gdi_u32(table)&0xffffffu;
                palette[1]=win_gdi_u32(table+4)&0xffffffu;
            }
            pixels=(uint8_t*)malloc((size_t)source_stride*(uint32_t)(cy<0?-cy:cy));
            if(!pixels){
                p->last_error=8u;
                return 1;
            }
            if(!win_read(p,arg[3],pixels,(size_t)source_stride*(uint32_t)(cy<0?-cy:cy))){
                free(pixels);
                *status=XXEMUL_STATUS_ADDRESS_FAULT;
                return 1;
            }
        }
        h=win_gui_new(p,WIN_GUI_BITMAP,0u);
        if(!h){
            free(pixels);
            p->last_error=8u;
            return 1;
        }
        data=win_heap_alloc(p,count);
        if(!data){
            free(pixels);
            memset(win_gui_at(p,h),0,sizeof(*o));
            p->last_error=8u;
            return 1;
        }
        allocation=win_find_allocation(p,data);
        allocation->heap_owner=UINT64_MAX;
        o=win_gui_at(p,h);
        o->resource=data;
        o->resource_size=(uint32_t)count;
        o->width=cx;
        o->height=cy<0?-cy:cy;
        o->style=32u;
        o->increment=cx*4;
        if(pixels){
            /* Canonical private rows are bottom-up like a positive-height DIB. */
            size_t row=(size_t)cx*4u;
            const int top_down=cy<0;
            for(int32_t y=0;y<o->height;y++){
                const int32_t source_y=top_down?o->height-1-y:y;
                const uint8_t *src=pixels+(size_t)source_y*source_stride;
                uint8_t *dst=p->emulator->region_data+(size_t)(data-p->emulator->region_address)+(size_t)y*row;
                if((colors>>16)==32u)memcpy(dst,src,row);
                else for(int32_t x=0;x<cx;x++)win_put32(dst+(size_t)x*4u,palette[(src[(uint32_t)x/8u]>>(7u-((uint32_t)x&7u)))&1u]);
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
        if (o && o->kind == WIN_GUI_BRUSH) {
            if (!o->style) {
                for (size_t i = 0u; i < WIN_GUI_OBJECTS; ++i)
                    if (p->gui_objects[i].active && p->gui_objects[i].kind == WIN_GUI_DC && p->gui_objects[i].brush == arg[0]) {
                        p->last_error = 170u;
                        return 1;
                    }
                memset(o, 0, sizeof(*o));
            }
            *result = 1u;
            return 1;
        }
        if(o&&o->kind==WIN_GUI_FONT){
            if(o->id==13u&&o->style==1u){
                *result=1;
                return 1;
            }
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
        if(a)a->active=0;
        free(o->dib_section);
        memset(o,0,sizeof(*o));
        *result=1u;
        return 1;
    }
    return 0;
}
