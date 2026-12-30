static int win_window_call(xxemul_windows *, const char *, const uint64_t *, uint64_t *, xxemul_status *);

static int win_mdi_child(const win_gui_object *child, uint64_t client)
{
    return child && child->parent == client && (child->ex_style & 0x40u) && !child->destroying;
}

/* MDICREATESTRUCT follows the CREATESTRUCT and the CBT scratch area in
   the creation frame, so lpCreateParams lives through both callbacks. */
static void win_mdi_create_data(uint8_t *cs, uint8_t width, uint64_t data, const uint64_t *a)
{
    uint8_t *mdi = cs + 112u;
    if (width == 8u) {
        win_put64(cs, data + 112u);
        win_put64(mdi, a[0]);
        win_put64(mdi + 8, a[1]);
        win_put64(mdi + 16, a[8]);
        win_put64(mdi + 48, a[9]);
    } else {
        win_put32(cs, (uint32_t)(data + 112u));
        win_put32(mdi, (uint32_t)a[0]);
        win_put32(mdi + 4, (uint32_t)a[1]);
        win_put32(mdi + 8, (uint32_t)a[8]);
        win_put32(mdi + 32, (uint32_t)a[9]);
    }
    for (unsigned i = 0u; i < 4u; ++i) win_put32(mdi + width * 3u + i * 4u, (uint32_t)a[3u + i]);
    win_put32(mdi + width * 3u + 16u, (uint32_t)a[2]);
}

static int win_mdi_message(xxemul_windows *p, win_gui_object *client, const uint64_t *a,
                           uint64_t *result, xxemul_status *status)
{
    uint32_t message = (uint32_t)a[1];
    if (message == 0x220u) { /* WM_MDICREATE */
        uint64_t create[10] = {0};
        uint8_t w = win_word_size(p->emulator);
        create[7] = a[0];
        if (!a[3] || !win_load(p, a[3], w, &create[0]) || !win_load(p, a[3] + w, w, &create[1]) ||
            !win_load(p, a[3] + w * 2u, w, &create[8]) || !win_load(p, a[3] + w * 3u + 16u, 4u, &create[2]) ||
            !win_load(p, a[3] + (w == 8u ? 48u : 32u), w, &create[9])) goto fault;
        for (unsigned i = 0u; i < 4u; ++i)
            if (!win_load(p, a[3] + w * 3u + i * 4u, 4u, &create[3 + i])) goto fault;
        return win_window_call(p, client->wide ? "CreateMDIWindowW" : "CreateMDIWindowA", create, result, status);
    }
    if (message == 0x229u) { /* WM_MDIGETACTIVE */
        win_gui_object *active = win_hwnd_at(p, client->mdi_active);
        if (!win_mdi_child(active, a[0])) {
            active = NULL;
            for (size_t i = 0u; i < WIN_GUI_OBJECTS; ++i) {
                win_gui_object *candidate = win_hwnd_at(p, win_window_handle(p, &p->gui_objects[i]));
                if (win_mdi_child(candidate, a[0]) && (!active || active->generation < candidate->generation))
                    active = candidate;
            }
            client->mdi_active = active ? win_window_handle(p, active) : 0u;
        }
        if (a[3] && !win_store(p, a[3], 4u, active && (active->style & 0x1000000u))) goto fault;
        *result = client->mdi_active;
        return 1;
    }
    if (message == 0x221u || message == 0x222u || message == 0x223u || message == 0x225u) {
        win_gui_object *child = win_hwnd_at(p, a[2]);
        if (!win_mdi_child(child, a[0])) return 1;
        if (message == 0x221u) { /* WM_MDIDESTROY */
            uint64_t args[1] = {a[2]};
            return win_window_call(p, "DestroyWindow", args, result, status);
        }
        client->mdi_active = a[2];
        if (message == 0x225u || message == 0x223u)
            win_window_show_state(p, a[2], child, message == 0x225u ? 3u : 9u, 1);
        return 1;
    }
    return 0;
fault:
    *status = XXEMUL_STATUS_ADDRESS_FAULT;
    return 1;
}
