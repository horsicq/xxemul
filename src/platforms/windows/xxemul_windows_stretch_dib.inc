/* Window DC pixels
 * belong to an engine-owned backing bitmap, not a host desktop or renderer. */
enum { WIN_DESKTOP_WIDTH = 640, WIN_DESKTOP_HEIGHT = 480 };
enum { WIN_DESKTOP_MAX_WIDTH = 1280, WIN_DESKTOP_MAX_HEIGHT = 1024 };
#define WIN_DESKTOP_BACKGROUND UINT32_C(0xff324753)

static xxemul_status win_compose_desktop(xxemul_windows *process);

static win_gui_object *win_gdi_desktop_surface(xxemul_windows *process)
{
    win_gui_object *bitmap = win_gui_at(process, process->desktop_bitmap);
    if (bitmap) return bitmap;
    process->desktop_bitmap = win_gdi_bitmap(process, WIN_DESKTOP_WIDTH, WIN_DESKTOP_HEIGHT, 32u);
    bitmap = win_gui_at(process, process->desktop_bitmap);
    if (!bitmap) return NULL;
    for (int32_t y = 0; y < WIN_DESKTOP_HEIGHT; ++y) {
        uint8_t *row = win_gdi_bitmap_row(process, bitmap, y);
        for (size_t x = 0; x < WIN_DESKTOP_WIDTH; ++x)
            win_put32(row + x * 4u, WIN_DESKTOP_BACKGROUND & UINT32_C(0x00ffffff));
    }
    return bitmap;
}

static win_gui_object *win_gdi_surface(xxemul_windows *p,win_gui_object *dc,xxemul_status *status)
{
    win_gui_object *window,*bitmap,*old;
    uint64_t h;
    if(dc->owner_id!=p->threads[p->thread_current].id){p->last_error=6u;return NULL;}
    if(dc->style&&dc->style!=WIN_GDI_OWNED_DISPLAY_DC){bitmap=win_gui_at(p,dc->resource);return bitmap&&bitmap->kind==WIN_GUI_BITMAP?bitmap:NULL;}
    if (!dc->parent) {
        if (!dc->persistent_dc) return win_gdi_desktop_surface(p);
        p->last_error = 6u;
        return NULL;
    }
    window=win_hwnd_at(p,dc->parent);
    if(!window){*status=XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;return NULL;}
    old=win_gui_at(p,window->canvas);
    if(old&&old->kind==WIN_GUI_BITMAP&&old->width==window->width&&old->height==window->height)return old;
    if(window->width<=0||window->height<=0){p->last_error=87u;return NULL;}
    h=win_gdi_bitmap(p,window->width,window->height,32u);if(!h)return NULL;
    bitmap=win_gui_at(p,h);bitmap->parent=win_window_handle(p,window);
    if(old&&old->kind==WIN_GUI_BITMAP){
        int32_t cx=old->width<bitmap->width?old->width:bitmap->width,cy=old->height<bitmap->height?old->height:bitmap->height;
        for(int32_t y=0;y<cy;y++)for(int32_t x=0;x<cx;x++)win_gdi_pixel_store(p,bitmap,x,y,win_gdi_pixel(p,old,x,y));
        win_allocation *allocation=win_find_allocation(p,old->resource);if(allocation)win_allocation_release(p, allocation);
        memset(old,0,sizeof(*old));
    }
    window->canvas=h;return bitmap;
}
static int win_gdi_clip(xxemul_windows *p,const win_gui_object *dc,int32_t x,int32_t y)
{
    const win_gui_object *window,*region;
    if (dc->clip_region) {
        uint32_t i;
        for (i = 0u; i < dc->clip_region->count; ++i) {
            const win_region_rect *r = &dc->clip_region->rects[i];
            if (x >= r->left && x < r->right && y >= r->top && y < r->bottom) break;
        }
        if (i == dc->clip_region->count) return 0;
    }
    if (dc->paint_pending && (x < dc->paint_rect.left || x >= dc->paint_rect.right ||
                             y < dc->paint_rect.top || y >= dc->paint_rect.bottom)) return 0;
    if(dc->style&&dc->style!=WIN_GDI_OWNED_DISPLAY_DC)return 1;
    if (!dc->parent) return !dc->persistent_dc && x >= 0 && x < WIN_DESKTOP_WIDTH && y >= 0 && y < WIN_DESKTOP_HEIGHT;
    window=win_hwnd_at(p,dc->parent);if(!window)return 0;
    region=win_gui_at(p,window->window_region);if(!region)return 1;
    for(uint32_t i=0;i<region->region_count;i++){
        const win_region_rect *r=&region->region_rects[i];
        if(x>=r->left&&x<r->right&&y>=r->top&&y<r->bottom)return 1;
    }
    return 0;
}
#include "xxemul_windows_dib.inc"
