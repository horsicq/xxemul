/* SPDX-License-Identifier: MIT */
/* Icons and cursors as pixels: GetIconInfo, CreateIconIndirect, DrawIconEx.
 *
 * An object holds its image in one of two forms: the AND mask followed by the
 * XOR bits, as CreateIcon receives them (maximum is the color depth, increment
 * the mask size), or the resource data of RT_ICON (a DIB or a PNG).
 * x and y are the hot spot of a cursor. */
#include "xxfclib/algo/deflate/xx_deflate.h"

typedef struct win_icon_image {
    int32_t width, height;
    uint32_t *color; /* 0xaarrggbb */
    uint8_t *mask;   /* 1 keeps the destination */
    int has_color, has_alpha;
} win_icon_image;

static void win_icon_free(win_icon_image *image)
{
    free(image->color);
    free(image->mask);
    memset(image, 0, sizeof(*image));
}

static int win_icon_allocate(win_icon_image *image, int64_t width, int64_t height)
{
    memset(image, 0, sizeof(*image));
    if (width <= 0 || height <= 0 || width > 8192 || height > 8192 || width * height > 16 * 1024 * 1024) return 0;
    image->width = (int32_t)width;
    image->height = (int32_t)height;
    image->color = (uint32_t *)calloc((size_t)(width * height), sizeof(*image->color));
    image->mask = (uint8_t *)calloc((size_t)(width * height), 1u);
    if (image->color && image->mask) return 1;
    win_icon_free(image);
    return 0;
}

static uint32_t win_icon_be32(const uint8_t *data)
{
    return (uint32_t)data[0] << 24u | (uint32_t)data[1] << 16u | (uint32_t)data[2] << 8u | data[3];
}

static unsigned win_icon_paeth(int a, int b, int c)
{
    const int pa = abs(b - c), pb = abs(a - c), pc = abs(a + b - 2 * c);
    return (unsigned)(pa <= pb && pa <= pc ? a : pb <= pc ? b : c);
}

/* Eight bits per channel, not interlaced: what icon files hold. */
static int win_icon_png(const uint8_t *data, size_t size, win_icon_image *image)
{
    uint8_t palette[1024] = {0}, *packed = NULL, *raw = NULL;
    size_t used = 0u, written = 0u;
    unsigned channels = 0u, type;
    int ok = 0;
    if (size < 33u) return 0;
    const uint32_t width = win_icon_be32(data + 16u), height = win_icon_be32(data + 20u);
    type = data[25u];
    channels = type == 6u ? 4u : type == 2u ? 3u : type == 4u ? 2u : type == 0u || type == 3u ? 1u : 0u;
    if (data[24u] != 8u || data[28u] || !channels || !win_icon_allocate(image, width, height)) return 0;
    for (unsigned i = 0u; i < 256u; ++i) palette[i * 4u + 3u] = 255u;
    packed = (uint8_t *)malloc(size);
    const size_t stride = (size_t)width * channels, total = (stride + 1u) * height;
    raw = (uint8_t *)malloc(total);
    if (!packed || !raw) goto done;
    for (size_t at = 8u; size - at >= 12u;) {
        const uint32_t length = win_icon_be32(data + at);
        const uint8_t *chunk = data + at + 8u;
        if (length > size - at - 12u) break;
        if (!memcmp(data + at + 4u, "IDAT", 4u)) {
            memcpy(packed + used, chunk, length);
            used += length;
        } else if (!memcmp(data + at + 4u, "PLTE", 4u)) {
            for (uint32_t i = 0u; i < length / 3u && i < 256u; ++i) memcpy(palette + i * 4u, chunk + i * 3u, 3u);
        } else if (!memcmp(data + at + 4u, "tRNS", 4u) && type == 3u) {
            for (uint32_t i = 0u; i < length && i < 256u; ++i) palette[i * 4u + 3u] = chunk[i];
        }
        at += (size_t)length + 12u;
    }
    if (!xx_zlib_stream_decode_memory(packed, used, raw, total, &written) || written != total) goto done;
    for (uint32_t y = 0u; y < height; ++y) {
        uint8_t *row = raw + (stride + 1u) * y + 1u;
        const uint8_t *above = y ? row - stride - 1u : NULL;
        const unsigned filter = row[-1];
        if (filter > 4u) goto done;
        for (size_t i = 0u; i < stride; ++i) {
            const int a = i >= channels ? row[i - channels] : 0, b = above ? above[i] : 0;
            const int c = above && i >= channels ? above[i - channels] : 0;
            const unsigned add = filter == 1u ? (unsigned)a : filter == 2u ? (unsigned)b : filter == 3u ? (unsigned)(a + b) / 2u :
                                 filter == 4u ? win_icon_paeth(a, b, c) : 0u;
            row[i] = (uint8_t)(row[i] + add);
        }
        for (uint32_t x = 0u; x < width; ++x) {
            const uint8_t *pixel = type == 3u ? palette + row[x] * 4u : row + (size_t)x * channels;
            const int gray = type == 0u || type == 4u;
            const uint32_t alpha = type == 6u || type == 3u ? pixel[3] : type == 4u ? pixel[1] : 255u;
            image->color[(size_t)y * width + x] = alpha << 24u | (uint32_t)pixel[0] << 16u |
                                                  (uint32_t)pixel[gray ? 0 : 1] << 8u | pixel[gray ? 0 : 2];
            image->mask[(size_t)y * width + x] = alpha == 0u;
        }
    }
    image->has_color = ok = 1;
done:
    free(packed);
    free(raw);
    if (!ok) win_icon_free(image);
    return ok;
}

/* The DIB of an icon: its height counts the color bits and the mask below. */
static int win_icon_dib(const uint8_t *data, size_t size, win_icon_image *image)
{
    uint32_t colors[256] = {0};
    if (size < 12u) return 0;
    const uint32_t header = win_le32(data);
    const int core = header == 12u;
    if ((!core && header < 40u) || header > size) return 0;
    const int64_t width = core ? win_le16(data + 4u) : (int32_t)win_le32(data + 4u);
    const int64_t height = (core ? win_le16(data + 6u) : (int32_t)win_le32(data + 8u)) / 2;
    const unsigned bits = win_le16(data + (core ? 10u : 14u));
    if ((!core && win_le32(data + 16u)) ||
        (bits != 1u && bits != 4u && bits != 8u && bits != 16u && bits != 24u && bits != 32u)) return 0;
    uint32_t count = bits > 8u ? 0u : core || !win_le32(data + 32u) ? 1u << bits : win_le32(data + 32u);
    if (bits <= 8u && count > (1u << bits)) count = 1u << bits;
    const size_t entry = core ? 3u : 4u;
    if (count * entry > size - header || !win_icon_allocate(image, width, height)) return 0;
    for (uint32_t i = 0u; i < count; ++i) {
        const uint8_t *color = data + header + i * entry;
        colors[i] = (uint32_t)color[2] << 16u | (uint32_t)color[1] << 8u | color[0];
    }
    const uint8_t *pixels = data + header + count * entry;
    const size_t left = size - header - count * entry;
    const size_t stride = ((size_t)width * bits + 31u) / 32u * 4u, mask_stride = ((size_t)width + 31u) / 32u * 4u;
    if (stride * (size_t)height > left) {
        win_icon_free(image);
        return 0;
    }
    const uint8_t *mask = pixels + stride * (size_t)height;
    const int masked = mask_stride * (size_t)height <= left - stride * (size_t)height;
    for (int64_t y = 0; y < height; ++y) {
        const uint8_t *row = pixels + stride * (size_t)(height - 1 - y);
        const uint8_t *mask_row = mask + mask_stride * (size_t)(height - 1 - y);
        for (int64_t x = 0; x < width; ++x) {
            const size_t at = (size_t)(y * width + x);
            uint32_t value;
            if (bits <= 8u) value = colors[row[(size_t)x * bits / 8u] >> (8u - bits - (((unsigned)x * bits) & 7u)) & ((1u << bits) - 1u)];
            else if (bits == 16u) {
                value = win_le16(row + x * 2);
                value = win_gdi_five(value >> 10u) << 16u | win_gdi_five(value >> 5u) << 8u | win_gdi_five(value);
            } else if (bits == 24u) value = (uint32_t)row[x * 3 + 2] << 16u | (uint32_t)row[x * 3 + 1] << 8u | row[x * 3];
            else value = win_le32(row + x * 4);
            image->color[at] = value;
            if (bits == 32u && value >> 24u) image->has_alpha = 1;
            image->mask[at] = masked ? mask_row[x / 8] >> (7 - (x & 7)) & 1u : 0u;
        }
    }
    image->has_color = bits != 1u;
    return 1;
}

/* CopyImage of 32-bit pixels: the mean of four for half the size, the nearest
 * one for less than half, otherwise between the nearest four with the corners
 * fixed. Windows counts the rows from the bottom. */
static void win_gdi_smooth(const uint32_t *from, int32_t source_width, int32_t source_height, uint32_t *to, int32_t width, int32_t height)
{
    const int half = source_width == 2 * width && source_height == 2 * height;
    const int nearest = source_width / 2 > width || source_height / 2 > height;
    const int64_t step_x = width > 1 ? ((int64_t)(source_width - 1) << 16) / (width - 1) : 0;
    const int64_t step_y = height > 1 ? ((int64_t)(source_height - 1) << 16) / (height - 1) : 0;
    for (int32_t y = 0; y < height; ++y)
        for (int32_t x = 0; x < width; ++x) {
            uint32_t *out = to + (size_t)(height - 1 - y) * (uint32_t)width + (uint32_t)x;
            if (!half && nearest) {
                *out = from[(size_t)win_gdi_stretched(height - 1 - y, source_height, height, 0) * (uint32_t)source_width +
                            (uint32_t)win_gdi_stretched(x, source_width, width, 0)];
                continue;
            }
            const int64_t at_x = half ? ((int64_t)x << 17) + 32768 : x * step_x, at_y = half ? ((int64_t)y << 17) + 32768 : y * step_y;
            const int64_t part_x = at_x & 65535, part_y = at_y & 65535;
            const uint32_t *row = from + (size_t)(source_height - 1 - (at_y >> 16)) * (uint32_t)source_width + (size_t)(at_x >> 16);
            const ptrdiff_t right = part_x ? 1 : 0, down = part_y ? -(ptrdiff_t)source_width : 0;
            uint32_t value = 0u;
            for (unsigned shift = 0u; shift < 32u; shift += 8u) {
                const int64_t top = (row[0] >> shift & 255u) * (65536 - part_x) + (row[right] >> shift & 255u) * part_x;
                const int64_t bottom = (row[down] >> shift & 255u) * (65536 - part_x) + (row[down + right] >> shift & 255u) * part_x;
                value |= (uint32_t)((top * (65536 - part_y) + bottom * part_y) >> 32) << shift;
            }
            *out = value;
        }
}

/* The first source pixel that only this destination pixel covers. */
static int32_t win_gdi_covered(int32_t at, int32_t source, int32_t size)
{
    const int32_t own = win_gdi_stretched(at, source, size, 0);
    if (size >= source) return own;
    return at ? win_gdi_stretched(at - 1, source, size, 0) + 1 : 0;
}

static void win_icon_scale(win_icon_image *image, int32_t width, int32_t height, int smooth)
{
    win_icon_image result;
    if ((width == image->width && height == image->height) || !win_icon_allocate(&result, width, height)) return;
    result.has_color = image->has_color;
    result.has_alpha = image->has_alpha;
    const int near_size = !smooth && abs(width - image->width) <= 1 && abs(height - image->height) <= 1;
    for (int32_t y = 0; y < height; ++y) {
        for (int32_t x = 0; x < width; ++x) {
            const int32_t sx = win_gdi_stretched(x, image->width, width, near_size), sy = win_gdi_stretched(y, image->height, height, near_size);
            const size_t at = (size_t)y * (uint32_t)width + (uint32_t)x, from = (size_t)sy * (uint32_t)image->width + (uint32_t)sx;
            result.mask[at] = image->mask[from];
            result.color[at] = image->color[from];
            /* A smaller monochrome bitmap keeps the black pixels: BLACKONWHITE.
             * Drawing a color icon takes the nearest mask pixel instead. */
            const int covering = smooth || !image->has_color;
            for (int32_t v = covering && height < image->height ? win_gdi_covered(y, image->height, height) : sy; v <= sy; ++v)
                for (int32_t u = covering && width < image->width ? win_gdi_covered(x, image->width, width) : sx; u <= sx; ++u) {
                    const size_t covered = (size_t)v * (uint32_t)image->width + (uint32_t)u;
                    result.mask[at] &= image->mask[covered];
                    if (!image->has_color) result.color[at] &= image->color[covered];
                }
        }
    }
    if (smooth && image->has_color) win_gdi_smooth(image->color, image->width, image->height, result.color, width, height);
    win_icon_free(image);
    *image = result;
}

static win_gui_object *win_icon_at(xxemul_windows *p, uint64_t handle)
{
    win_gui_object *object = win_gui_at(p, handle);
    return object && (object->kind == WIN_GUI_ICON || object->kind == WIN_GUI_CURSOR) ? object : NULL;
}

/* A system icon or cursor has no artwork here: it is fully transparent.
 * An image that cannot be decoded gives an unsupported status. */
static int win_icon_load(xxemul_windows *p, const win_gui_object *object, win_icon_image *image, xxemul_status *status)
{
    static const uint8_t png[] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
    const int32_t width = object->width ? object->width : 32, height = object->height ? object->height : 32;
    uint8_t *data;
    int ok = 0;
    if (!object->resource) {
        if (win_icon_allocate(image, width, height)) {
            memset(image->mask, 1, (size_t)width * (uint32_t)height);
            image->has_color = 1;
            return 1;
        }
        p->last_error = 8u;
        return 0;
    }
    data = (uint8_t *)malloc((size_t)object->resource_size + 1u);
    if (!data) {
        p->last_error = 8u;
        return 0;
    }
    if (!win_read(p, object->resource, data, object->resource_size)) {
        free(data);
        *status = XXEMUL_STATUS_ADDRESS_FAULT;
        return 0;
    }
    if (object->maximum == 1 || object->maximum == 32) { /* mask and color bits of CreateIcon */
        const size_t mask_stride = ((size_t)width + 15u) / 16u * 2u;
        const int color = object->maximum == 32;
        ok = win_icon_allocate(image, width, height);
        for (size_t at = 0u; ok && at < (size_t)width * (uint32_t)height; ++at) {
            const size_t x = at % (uint32_t)width, y = at / (uint32_t)width;
            const uint8_t *bits = data + object->increment + (color ? at * 4u : y * mask_stride + x / 8u);
            image->mask[at] = data[y * mask_stride + x / 8u] >> (7u - (x & 7u)) & 1u;
            image->color[at] = color ? win_le32(bits) : *bits >> (7u - (x & 7u)) & 1u ? 0xffffffu : 0u;
            if (color && bits[3]) image->has_alpha = 1;
        }
        if (ok) image->has_color = color;
    } else {
        const size_t prefix = object->kind == WIN_GUI_CURSOR ? 4u : 0u, size = object->resource_size;
        if (size > prefix + sizeof(png) && !memcmp(data + prefix, png, sizeof(png))) {
            ok = win_icon_png(data + prefix, size - prefix, image);
            if (ok) image->has_alpha = 1;
        } else if (size > prefix) ok = win_icon_dib(data + prefix, size - prefix, image);
        if (ok) win_icon_scale(image, width, height, 0);
    }
    free(data);
    if (!ok) *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    return ok;
}

static uint64_t win_icon_store(xxemul_windows *p, const win_icon_image *image, int cursor, int32_t hot_x, int32_t hot_y)
{
    const size_t stride = ((size_t)image->width + 15u) / 16u * 2u, mask = stride * (uint32_t)image->height;
    const size_t pixels = (size_t)image->width * (uint32_t)image->height, total = mask + (image->has_color ? pixels * 4u : mask);
    uint64_t handle = win_gui_new(p, cursor ? WIN_GUI_CURSOR : WIN_GUI_ICON, 0u), data;
    win_gui_object *object = win_gui_at(p, handle);
    if (!object || !(data = win_heap_alloc(p, total))) {
        if (object) memset(object, 0, sizeof(*object));
        p->last_error = 8u;
        return 0u;
    }
    win_find_allocation(p, data)->heap_owner = UINT64_MAX;
    uint8_t *bytes = p->emulator->region_data + (size_t)(data - p->emulator->region_address);
    memset(bytes, 0, total);
    for (size_t at = 0u; at < pixels; ++at) {
        const size_t x = at % (uint32_t)image->width, y = at / (uint32_t)image->width;
        const uint8_t bit = (uint8_t)(0x80u >> (x & 7u));
        if (image->mask[at]) bytes[y * stride + x / 8u] |= bit;
        if (image->has_color) win_put32(bytes + mask + at * 4u, image->color[at]);
        else if (image->color[at] & 0xffffffu) bytes[mask + y * stride + x / 8u] |= bit;
    }
    object->resource = data;
    object->resource_size = (uint32_t)total;
    object->width = image->width;
    object->height = image->height;
    object->increment = (int32_t)mask;
    object->maximum = image->has_color ? 32 : 1;
    object->x = hot_x;
    object->y = hot_y;
    return handle;
}

static uint64_t win_icon_info(xxemul_windows *p, const uint64_t *arg, xxemul_status *status)
{
    const win_gui_object *object = win_icon_at(p, arg[0]);
    const unsigned width = win_word_size(p->emulator);
    const size_t size = width == 8u ? 32u : 20u;
    uint8_t info[32] = {0};
    win_icon_image image;
    uint64_t mask, color = 0u;
    if (!object) {
        p->last_error = 1402u; /* ERROR_INVALID_CURSOR_HANDLE */
        return 0u;
    }
    if (!win_icon_load(p, object, &image, status)) return 0u;
    const int icon = object->kind == WIN_GUI_ICON;
    win_put32(info, (uint32_t)icon);
    win_put32(info + 4u, (uint32_t)(icon ? image.width / 2 : object->x));
    win_put32(info + 8u, (uint32_t)(icon ? image.height / 2 : object->y));
    mask = win_gdi_bitmap(p, image.width, image.height * (image.has_color ? 1 : 2), 1u);
    if (mask && image.has_color) color = win_gdi_bitmap(p, image.width, image.height, 32u);
    if (!mask || (image.has_color && !color)) {
        win_icon_free(&image);
        return 0u;
    }
    win_gui_object *mask_bitmap = win_gui_at(p, mask), *color_bitmap = win_gui_at(p, color);
    for (int32_t y = 0; y < image.height; ++y)
        for (int32_t x = 0; x < image.width; ++x) {
            const size_t at = (size_t)y * (uint32_t)image.width + (uint32_t)x;
            win_gdi_pixel_store(p, mask_bitmap, x, y, image.mask[at]);
            if (color_bitmap) win_gdi_pixel_store(p, color_bitmap, x, y, image.color[at]);
            else win_gdi_pixel_store(p, mask_bitmap, x, y + image.height, image.color[at] & 0xffffffu);
        }
    win_icon_free(&image);
    if (width == 8u) {
        win_put64(info + 16u, mask);
        win_put64(info + 24u, color);
    } else {
        win_put32(info + 12u, (uint32_t)mask);
        win_put32(info + 16u, (uint32_t)color);
    }
    if (!win_write(p, arg[1], info, size)) {
        *status = XXEMUL_STATUS_ADDRESS_FAULT;
        return 0u;
    }
    return 1u;
}

static uint64_t win_icon_indirect(xxemul_windows *p, const uint64_t *arg, xxemul_status *status)
{
    const unsigned width = win_word_size(p->emulator);
    uint8_t info[32] = {0};
    win_icon_image image;
    if (!win_read(p, arg[0], info, width == 8u ? 32u : 20u)) {
        *status = XXEMUL_STATUS_ADDRESS_FAULT;
        return 0u;
    }
    const uint64_t mask_handle = width == 8u ? win_le64(info + 16u) : win_le32(info + 12u);
    const uint64_t color_handle = width == 8u ? win_le64(info + 24u) : win_le32(info + 16u);
    win_gui_object *mask = win_gui_at(p, mask_handle), *color = win_gui_at(p, color_handle);
    if (!mask || mask->kind != WIN_GUI_BITMAP || (color_handle && (!color || color->kind != WIN_GUI_BITMAP))) {
        p->last_error = 6u;
        return 0u;
    }
    const int32_t height = color ? color->height : mask->height / 2, across = color ? color->width : mask->width;
    if (!win_icon_allocate(&image, across, height)) {
        p->last_error = 87u;
        return 0u;
    }
    image.has_color = color != NULL;
    for (int32_t y = 0; y < height; ++y)
        for (int32_t x = 0; x < across; ++x) {
            const size_t at = (size_t)y * (uint32_t)across + (uint32_t)x;
            image.mask[at] = x < mask->width && y < mask->height && (win_gdi_pixel(p, mask, x, y) & 0xffffffu);
            image.color[at] = color ? win_gdi_pixel(p, color, x, y) : win_gdi_pixel(p, mask, x, y + height);
        }
    const uint64_t handle = win_icon_store(p, &image, !win_le32(info), (int32_t)win_le32(info + 4u), (int32_t)win_le32(info + 8u));
    win_icon_free(&image);
    return handle;
}

/* DrawIconEx(dc, x, y, icon, width, height, step, brush, flags) */
static uint64_t win_icon_draw(xxemul_windows *p, const uint64_t *arg, xxemul_status *status)
{
    enum { MASK = 1, IMAGE = 2, DEFAULT_SIZE = 8 };
    win_gui_object *dc = win_gui_at(p, arg[0]), *target;
    const win_gui_object *object = win_icon_at(p, arg[3]), *brush = win_gui_at(p, arg[7]);
    const uint32_t flags = (uint32_t)arg[8];
    win_icon_image image;
    if (!dc || dc->kind != WIN_GUI_DC || !object) {
        p->last_error = dc && dc->kind == WIN_GUI_DC ? 1402u : 6u;
        return 0u;
    }
    if (!(target = win_gdi_surface(p, dc, status)) || !win_icon_load(p, object, &image, status)) return 0u;
    int32_t width = (int32_t)arg[4], height = (int32_t)arg[5];
    if (!width) width = flags & DEFAULT_SIZE ? 32 : image.width;
    if (!height) height = flags & DEFAULT_SIZE ? 32 : image.height;
    win_region_rect box = win_gdi_map_box(dc, (int32_t)arg[1], (int32_t)arg[2], (int64_t)(int32_t)arg[1] + width,
                                          (int64_t)(int32_t)arg[2] + height, 0);
    win_icon_scale(&image, box.right - box.left, box.bottom - box.top, 0);
    for (int32_t y = 0; y < image.height; ++y)
        for (int32_t x = 0; x < image.width; ++x) {
            const int64_t left = (int64_t)box.left + x, top = (int64_t)box.top + y;
            const size_t at = (size_t)y * (uint32_t)image.width + (uint32_t)x;
            if (left < 0 || top < 0 || left >= target->width || top >= target->height ||
                !win_gdi_clip(p, dc, (int32_t)left, (int32_t)top)) continue;
            const uint32_t color = image.color[at];
            uint32_t value = win_gdi_pixel(p, target, (int32_t)left, (int32_t)top) & 0xffffffu;
            if (brush && brush->kind == WIN_GUI_BRUSH) value = win_gdi_brush_pixel(p, dc, brush, (int32_t)left, (int32_t)top);
            if ((flags & 3u) == MASK) value = image.mask[at] ? 0xffffffu : 0u;
            else if ((flags & 3u) == IMAGE) value = color & 0xffffffu;
            else if ((flags & 3u) && image.has_alpha) {
                const uint32_t alpha = color >> 24u;
                uint32_t premultiplied = alpha << 24u;
                for (unsigned shift = 0u; shift < 24u; shift += 8u) premultiplied |= (color >> shift & 255u) * alpha / 255u << shift;
                value = win_gdi_blend(premultiplied, value, UINT32_C(0x01ff0000)) & 0xffffffu;
            } else if (flags & 3u) value = ((image.mask[at] ? value : 0u) ^ color) & 0xffffffu;
            win_gdi_pixel_store(p, target, (int32_t)left, (int32_t)top, value);
        }
    win_icon_free(&image);
    return 1u;
}

/* Icons for CopyImage: another size, or LR_MONOCHROME. */
static uint64_t win_icon_copy(xxemul_windows *p, const win_gui_object *object, int32_t width, int32_t height, int monochrome, xxemul_status *status)
{
    win_icon_image image;
    if (!win_icon_load(p, object, &image, status)) return 0u;
    const int32_t old_width = image.width, old_height = image.height;
    win_icon_scale(&image, width ? width : old_width, height ? height : old_height, 1);
    for (size_t at = 0u; monochrome && at < (size_t)image.width * (uint32_t)image.height; ++at) {
        const uint32_t color = image.color[at];
        image.color[at] = (color & 255u) + (color >> 8u & 255u) + (color >> 16u & 255u) > 382u ? 0xffffffu : 0u;
    }
    const uint64_t handle = win_icon_store(p, &image, object->kind == WIN_GUI_CURSOR, object->x * image.width / old_width,
                                           object->y * image.height / old_height);
    win_icon_free(&image);
    return handle;
}

static int win_icon_call(xxemul_windows *p, const char *name, const uint64_t *arg, uint64_t *result, xxemul_status *status)
{
    if (win_equal(name, "GetIconInfo")) *result = win_icon_info(p, arg, status);
    else if (win_equal(name, "CreateIconIndirect")) *result = win_icon_indirect(p, arg, status);
    else if (win_equal(name, "DrawIconEx")) *result = win_icon_draw(p, arg, status);
    else if (win_equal(name, "DrawIcon")) {
        const uint64_t full[9] = {arg[0], arg[1], arg[2], arg[3], 0u, 0u, 0u, 0u, 3u | 8u};
        *result = win_icon_draw(p, full, status);
    } else if (win_equal(name, "CopyIcon")) {
        const win_gui_object *object = win_icon_at(p, arg[0]);
        if (object) *result = win_icon_copy(p, object, 0, 0, 0, status);
        else p->last_error = 1402u;
    } else if (win_equal(name, "CreateCursor")) {
        /* (instance, hot x, hot y, width, height, mask, bits) as CreateIcon */
        const uint64_t icon[7] = {arg[0], arg[3], arg[4], 1u, 1u, arg[5], arg[6]};
        (void)win_gdi_call(p, "CreateIcon", icon, result, status);
        if (*result) {
            win_gui_object *object = win_gui_at(p, *result);
            object->kind = WIN_GUI_CURSOR;
            object->x = (int32_t)arg[1];
            object->y = (int32_t)arg[2];
        }
    } else return 0;
    return 1;
}
