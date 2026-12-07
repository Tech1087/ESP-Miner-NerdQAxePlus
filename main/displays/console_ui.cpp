// LCD console screens, styled after the web console. See console_ui.h.

#include "console_ui.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "qrcodegen.h"

using namespace console;

// ---------------------------------------------------------------------------------------------
// formatting
// ---------------------------------------------------------------------------------------------

void console::fmtThousands(char *buf, int len, uint64_t v)
{
    char tmp[32];
    snprintf(tmp, sizeof(tmp), "%llu", (unsigned long long) v);
    int n = (int) strlen(tmp), o = 0;
    for (int i = 0; i < n && o < len - 1; i++) {
        if (i > 0 && (n - i) % 3 == 0 && o < len - 1) buf[o++] = ',';
        if (o < len - 1) buf[o++] = tmp[i];
    }
    buf[o] = 0;
}

void console::fmtSi(char *buf, int len, double v)
{
    static const char *suf[] = {"", "K", "M", "G", "T", "P", "E"};
    int i = 0;
    while (v >= 1000.0 && i < 6) {
        v /= 1000.0;
        i++;
    }
    if (i == 0) snprintf(buf, len, "%.0f", v);
    else if (v >= 100.0) snprintf(buf, len, "%.0f%s", v, suf[i]);
    else if (v >= 10.0) snprintf(buf, len, "%.1f%s", v, suf[i]);
    else snprintf(buf, len, "%.2f%s", v, suf[i]);
}

void console::fmtSiUnit(char *buf, int len, double v, const char *unit)
{
    static const char *suf[] = {"", "K", "M", "G", "T", "P", "E", "Z"};
    int i = 0;
    while (v >= 1000.0 && i < 7) {
        v /= 1000.0;
        i++;
    }
    const char *f = v >= 100.0 ? "%.0f %s%s" : (v >= 10.0 ? "%.1f %s%s" : "%.2f %s%s");
    snprintf(buf, len, f, v, suf[i], unit);
}

void console::fmtHashrate(char *num, int nlen, char *unit, int ulen, float ghs)
{
    if (ghs >= 100000.0f) {
        snprintf(num, nlen, "%.1f", ghs / 1000.0f);
        snprintf(unit, ulen, "TH/s");
    } else if (ghs >= 1000.0f) {
        snprintf(num, nlen, "%.2f", ghs / 1000.0f);
        snprintf(unit, ulen, "TH/s");
    } else {
        snprintf(num, nlen, "%.0f", ghs);
        snprintf(unit, ulen, "GH/s");
    }
}

void console::fmtDuration(char *buf, int len, uint32_t s)
{
    if (s < 60) snprintf(buf, len, "%lus", (unsigned long) s);
    else if (s < 3600) snprintf(buf, len, "%lum %lus", (unsigned long) (s / 60), (unsigned long) (s % 60));
    else if (s < 86400) snprintf(buf, len, "%luh %lum", (unsigned long) (s / 3600), (unsigned long) (s % 3600 / 60));
    else snprintf(buf, len, "%lud %luh", (unsigned long) (s / 86400), (unsigned long) (s % 86400 / 3600));
}

static void fmtLongTime(char *buf, int len, double sec)
{
    if (sec <= 0 || !isfinite(sec)) snprintf(buf, len, "-");
    else if (sec < 3600) snprintf(buf, len, "%.0f min", sec / 60);
    else if (sec < 86400) snprintf(buf, len, "%.0f h", sec / 3600);
    else if (sec < 86400 * 365.25) snprintf(buf, len, "%.0f days", sec / 86400);
    else {
        char t[24];
        fmtThousands(t, sizeof(t), (uint64_t) llround(sec / (86400 * 365.25)));
        snprintf(buf, len, "%s years", t);
    }
}

static void setText(lv_obj_t *l, const char *t)
{
    if (!l) return;
    const char *cur = lv_label_get_text(l);
    if (cur && strcmp(cur, t) == 0) return; // no invalidation for unchanged text
    lv_label_set_text(l, t);
}

static void setColor(lv_obj_t *l, uint32_t c)
{
    if (l) lv_obj_set_style_text_color(l, col(c), 0);
}

// ---------------------------------------------------------------------------------------------
// building blocks
// ---------------------------------------------------------------------------------------------

void ConsoleUi::styleScreen(lv_obj_t *scr)
{
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(scr, col(C_SCREEN), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(scr, col(C_FG), 0);
    lv_obj_set_style_text_font(scr, &ui_font_chakra_md13, 0);
}

lv_obj_t *ConsoleUi::panel(lv_obj_t *parent, int w, int h, uint32_t border)
{
    lv_obj_t *p = lv_obj_create(parent);
    lv_obj_remove_style_all(p);
    lv_obj_set_size(p, w, h);
    lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(p, col(C_SCREEN), 0);
    lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(p, col(border), 0);
    lv_obj_set_style_border_width(p, 1, 0);
    lv_obj_set_style_border_opa(p, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(p, 8, 0);
    return p;
}

lv_obj_t *ConsoleUi::newScreen()
{
    lv_obj_t *s = lv_obj_create(NULL);
    styleScreen(s);
    return s;
}

lv_obj_t *ConsoleUi::label(lv_obj_t *parent, const lv_font_t *font, uint32_t color, int x, int y, const char *text)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, col(color), 0);
    lv_obj_set_pos(l, x, y);
    lv_label_set_text(l, text);
    return l;
}

lv_obj_t *ConsoleUi::hline(lv_obj_t *parent, int x, int y, int w, uint32_t color)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, 1);
    lv_obj_set_style_bg_color(o, col(color), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    return o;
}

lv_obj_t *ConsoleUi::vline(lv_obj_t *parent, int x, int y, int h, uint32_t color)
{
    lv_obj_t *o = hline(parent, x, y, 1, color);
    lv_obj_set_height(o, h);
    return o;
}

lv_obj_t *ConsoleUi::layer(lv_obj_t *scr)
{
    lv_obj_t *o = lv_obj_create(scr);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, 0, 0);
    lv_obj_set_size(o, 320, 170);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

lv_obj_t *ConsoleUi::section(lv_obj_t *parent, int x, int y, const char *title)
{
    lv_obj_t *sq = lv_obj_create(parent);
    lv_obj_remove_style_all(sq);
    lv_obj_set_pos(sq, x, y + 4);
    lv_obj_set_size(sq, 5, 5);
    lv_obj_set_style_bg_color(sq, col(C_AMBER), 0);
    lv_obj_set_style_bg_opa(sq, LV_OPA_COVER, 0);
    lv_obj_t *l = label(parent, &ui_font_chakra_sb11, C_DIM, x + 10, y, title);
    lv_obj_set_style_text_letter_space(l, 2, 0);
    return l;
}

ConsoleUi::Kv ConsoleUi::kv(lv_obj_t *parent, int x, int y, int w, const char *key)
{
    Kv r;
    r.key = label(parent, &ui_font_chakra_md13, C_DIM, x, y, key);
    r.val = label(parent, &ui_font_chakra_md13, C_FG, x, y, "-");
    lv_obj_set_width(r.val, w);
    lv_label_set_long_mode(r.val, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(r.val, LV_TEXT_ALIGN_RIGHT, 0);
    return r;
}

ConsoleUi::Ring ConsoleUi::ring(lv_obj_t *parent, int x, int y, int size, uint32_t color)
{
    Ring r;
    r.arc = lv_arc_create(parent);
    lv_obj_set_pos(r.arc, x, y);
    lv_obj_set_size(r.arc, size, size);
    lv_arc_set_rotation(r.arc, 135);
    lv_arc_set_bg_angles(r.arc, 0, 270);
    lv_arc_set_range(r.arc, 0, 1000);
    lv_arc_set_value(r.arc, 0);
    lv_obj_remove_style(r.arc, NULL, LV_PART_KNOB);
    lv_obj_clear_flag(r.arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_pad_all(r.arc, 0, 0);
    lv_obj_set_style_bg_opa(r.arc, LV_OPA_TRANSP, 0);
    lv_obj_set_style_arc_width(r.arc, 4, LV_PART_MAIN);
    lv_obj_set_style_arc_width(r.arc, 4, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(r.arc, col(C_LINE), LV_PART_MAIN);
    lv_obj_set_style_arc_color(r.arc, col(color), LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(r.arc, false, LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(r.arc, false, LV_PART_INDICATOR);
    r.value = lv_label_create(r.arc);
    lv_obj_set_style_text_font(r.value, &ui_font_chakra_md15, 0);
    lv_obj_set_style_text_color(r.value, col(C_FG), 0);
    lv_label_set_text(r.value, "-");
    lv_obj_align(r.value, LV_ALIGN_CENTER, 0, 1);
    return r;
}

// --- tick bar: the web UI's "|||||" bars, drawn by hand (one object, no children) ---

struct TickData {
    int16_t permille;
    int16_t mark;
    uint32_t fill;
};

static void tickBarEvent(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_target(e);
    TickData *d = (TickData *) lv_obj_get_user_data(obj);
    const lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_DELETE) {
        lv_mem_free(d);
        lv_obj_set_user_data(obj, NULL);
        return;
    }
    if (code == LV_EVENT_REFR_EXT_DRAW_SIZE) {
        lv_event_set_ext_draw_size(e, 3);
        return;
    }
    if (code != LV_EVENT_DRAW_MAIN || !d) return;

    lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);
    lv_area_t a;
    lv_obj_get_coords(obj, &a);
    const int w = lv_area_get_width(&a);
    const int fillPx = w * d->permille / 1000;

    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.bg_opa = LV_OPA_COVER;
    dsc.radius = 0;
    for (int x = a.x1; x + 1 <= a.x2; x += 3) {
        lv_area_t r = {(lv_coord_t) x, a.y1, (lv_coord_t) (x + 1), a.y2};
        dsc.bg_color = (x - a.x1 < fillPx) ? col(d->fill) : col(C_STRIPE);
        lv_draw_rect(ctx, &dsc, &r);
    }
    if (d->mark >= 0) {
        const int mx = a.x1 + w * d->mark / 1000;
        lv_area_t r = {(lv_coord_t) (mx - 1), (lv_coord_t) (a.y1 - 3), (lv_coord_t) mx, (lv_coord_t) (a.y2 + 3)};
        dsc.bg_color = col(C_MINT);
        lv_draw_rect(ctx, &dsc, &r);
    }
}

lv_obj_t *ConsoleUi::tickBar(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    TickData *d = (TickData *) lv_mem_alloc(sizeof(TickData));
    d->permille = 0;
    d->mark = -1;
    d->fill = C_AMBER;
    lv_obj_set_user_data(o, d);
    lv_obj_add_event_cb(o, tickBarEvent, LV_EVENT_ALL, NULL);
    lv_obj_refresh_ext_draw_size(o);
    return o;
}

void ConsoleUi::setTickBar(lv_obj_t *bar, int permille, uint32_t fill, int mark)
{
    if (!bar) return;
    TickData *d = (TickData *) lv_obj_get_user_data(bar);
    if (!d) return;
    if (permille < 0) permille = 0;
    if (permille > 1000) permille = 1000;
    if (mark > 1000) mark = 1000;
    if (d->permille == permille && d->mark == mark && d->fill == fill) return;
    d->permille = (int16_t) permille;
    d->mark = (int16_t) mark;
    d->fill = fill;
    lv_obj_invalidate(bar);
}

static int permille(float v, float lo, float hi)
{
    if (hi <= lo) return 0;
    float p = (v - lo) / (hi - lo) * 1000.0f;
    if (!(p > 0)) return 0;
    return p > 1000 ? 1000 : (int) p;
}

void ConsoleUi::brand(lv_obj_t *parent, const lv_font_t *font, int letterSpace, lv_align_t align, int x, int y)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_recolor(l, true);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_letter_space(l, letterSpace, 0);
    lv_label_set_text(l, m_brand);
    lv_obj_align(l, align, x, y);
}

void ConsoleUi::header(lv_obj_t *scr, int idx, const char *title)
{
    brand(scr, &ui_font_chakra_md15, 2, LV_ALIGN_TOP_LEFT, 8, 3);
    if (title) {
        lv_obj_t *t = label(scr, &ui_font_chakra_sb11, C_AMBER, 104, 6, title);
        lv_obj_set_style_text_letter_space(t, 2, 0);
    }
    if (idx >= 0) {
        // page dots
        for (int i = 0; i < PAGE_COUNT; i++) {
            lv_obj_t *d = lv_obj_create(scr);
            lv_obj_remove_style_all(d);
            lv_obj_set_size(d, i == idx ? 8 : 3, 3);
            lv_obj_set_style_bg_color(d, col(i == idx ? C_AMBER : C_STRIPE), 0);
            lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
            int x = 104;
            for (int k = 0; k < i; k++) x += (k == idx ? 8 : 3) + 3;
            lv_obj_set_pos(d, x, 18);
        }
        Header &h = m_hdr[idx];
        h.status = label(scr, &ui_font_chakra_md13, C_DIM, 0, 4, "");
        lv_obj_set_width(h.status, 120);
        lv_obj_set_style_text_align(h.status, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_align(h.status, LV_ALIGN_TOP_RIGHT, -8, 4);
        h.dot = lv_obj_create(scr);
        lv_obj_remove_style_all(h.dot);
        lv_obj_set_size(h.dot, 6, 6);
        lv_obj_set_style_radius(h.dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(h.dot, col(C_CRIT), 0);
        lv_obj_set_style_bg_opa(h.dot, LV_OPA_COVER, 0);
        lv_obj_set_pos(h.dot, 192, 10);
    }
    hline(scr, 0, 24, 320, C_LINE);
}

// ---------------------------------------------------------------------------------------------
// screens
// ---------------------------------------------------------------------------------------------

void ConsoleUi::init(const char *model, const char *asicModel, int asicCount, const char *version)
{
    // brand like the web header: "NERD" in the text colour, the rest amber
    char up[24];
    snprintf(up, sizeof(up), "%s", model ? model : "NERD");
    for (char *p = up; *p; p++) if (*p >= 'a' && *p <= 'z') *p -= 32;
    int cut = strncmp(up, "NERD", 4) == 0 ? 4 : (int) (strlen(up) + 1) / 2;
    char a[24], b[24];
    snprintf(a, sizeof(a), "%.*s", cut, up);
    snprintf(b, sizeof(b), "%s", up + cut);
    snprintf(m_brand, sizeof(m_brand), "#dcd8cf %s##e08a1e %s#", a, b);
    snprintf(m_asicModel, sizeof(m_asicModel), "%s", asicModel ? asicModel : "");
    m_asicCount = asicCount > ConsoleData::MAX_ASICS ? ConsoleData::MAX_ASICS : asicCount;
    snprintf(m_version, sizeof(m_version), "%s", version ? version : "");

    buildSplash();
    buildPortal();
    buildDash();
    buildAsics();
    buildTuner();
    buildPool();
    buildPower();
    buildChain();
}

void ConsoleUi::buildSplash()
{
    char sub[48];
    snprintf(sub, sizeof(sub), "%d \xC3\x97 %s", m_asicCount, m_asicModel);

    for (int s = 0; s < 2; s++) {
        lv_obj_t *scr = newScreen();
        brand(scr, &ui_font_chakra_sb22, 5, LV_ALIGN_CENTER, 0, -18);
        lv_obj_t *bar = lv_obj_create(scr);
        lv_obj_remove_style_all(bar);
        lv_obj_set_size(bar, 44, 2);
        lv_obj_set_style_bg_color(bar, col(C_AMBER), 0);
        lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
        lv_obj_align(bar, LV_ALIGN_CENTER, 0, 4);
        lv_obj_t *l = label(scr, &ui_font_chakra_md13, C_DIM, 0, 0, sub);
        lv_obj_set_style_text_letter_space(l, 1, 0);
        lv_obj_align(l, LV_ALIGN_CENTER, 0, 20);
        lv_obj_t *v = label(scr, &ui_font_chakra_sb11, C_FAINT, 0, 0, m_version);
        lv_obj_set_style_text_letter_space(v, 1, 0);
        lv_obj_align(v, LV_ALIGN_BOTTOM_MID, 0, -8);
        if (s == 0) {
            splash1 = scr;
        } else {
            splash2 = scr;
            m_connect = label(scr, &ui_font_chakra_md13, C_AMBER, 0, 0, "Connecting...");
            lv_obj_align(m_connect, LV_ALIGN_CENTER, 0, 44);
        }
    }
}

void ConsoleUi::setConnectStatus(const char *text)
{
    setText(m_connect, text ? text : "");
    if (m_connect) lv_obj_align(m_connect, LV_ALIGN_CENTER, 0, 44);
}

void ConsoleUi::buildPortal()
{
    portal = newScreen();
    header(portal, -1, "SETUP");
    section(portal, 8, 32, "WI-FI SETUP");
    label(portal, &ui_font_chakra_md13, C_DIM, 8, 52, "1  Join this network");
    m_portalSsid = label(portal, &ui_font_chakra_md15, C_AMBER, 22, 68, "-");
    label(portal, &ui_font_chakra_md13, C_DIM, 8, 92, "2  Open in a browser");
    label(portal, &ui_font_chakra_md15, C_FG, 22, 108, "192.168.4.1");
    label(portal, &ui_font_chakra_md13, C_DIM, 8, 132, "3  Enter Wi-Fi and pool,");
    label(portal, &ui_font_chakra_md13, C_DIM, 22, 148, "save and restart");
}

void ConsoleUi::setPortal(const char *ssid)
{
    setText(m_portalSsid, ssid ? ssid : "");
    if (!portal || !ssid) return;

    // QR to join the (open) setup network
    char payload[96];
    snprintf(payload, sizeof(payload), "WIFI:T:nopass;S:%s;;", ssid);
    const int maxVer = 5;
    static uint8_t tmp[qrcodegen_BUFFER_LEN_FOR_VERSION(5)];
    static uint8_t qr[qrcodegen_BUFFER_LEN_FOR_VERSION(5)];
    if (!qrcodegen_encodeText(payload, tmp, qr, qrcodegen_Ecc_LOW, qrcodegen_VERSION_MIN, maxVer, qrcodegen_Mask_AUTO, true)) {
        return;
    }
    const int n = qrcodegen_getSize(qr);
    const int quiet = 2;
    const int scale = 110 / (n + 2 * quiet) > 1 ? 110 / (n + 2 * quiet) : 1;
    const int px = (n + 2 * quiet) * scale;

    if (!m_qr) {
        m_qrBuf = (lv_color_t *) lv_mem_alloc(px * px * sizeof(lv_color_t));
        if (!m_qrBuf) return;
        m_qr = lv_canvas_create(portal);
        lv_canvas_set_buffer(m_qr, m_qrBuf, px, px, LV_IMG_CF_TRUE_COLOR);
        lv_obj_align(m_qr, LV_ALIGN_TOP_RIGHT, -10, 32);
        lv_obj_t *cap = label(portal, &ui_font_chakra_sb11, C_FAINT, 0, 0, "SCAN TO JOIN");
        lv_obj_set_style_text_letter_space(cap, 1, 0);
        lv_obj_align_to(cap, m_qr, LV_ALIGN_OUT_BOTTOM_MID, 0, 4);
    }
    const lv_color_t white = col(0xdcd8cf), black = col(C_SCREEN);
    for (int y = 0; y < px; y++) {
        for (int x = 0; x < px; x++) {
            const int mx = x / scale - quiet, my = y / scale - quiet;
            const bool dark = mx >= 0 && my >= 0 && mx < n && my < n && qrcodegen_getModule(qr, mx, my);
            m_qrBuf[y * px + x] = dark ? black : white;
        }
    }
    lv_obj_invalidate(m_qr);
}

void ConsoleUi::buildDash()
{
    lv_obj_t *s = page[PAGE_DASH] = newScreen();
    header(s, PAGE_DASH, "DASHBOARD");

    section(s, 8, 30, "HASHRATE");
    m_hrAside = label(s, &ui_font_chakra_sb11, C_FAINT, 0, 30, "10 MIN");
    lv_obj_set_width(m_hrAside, 80);
    lv_obj_set_style_text_align(m_hrAside, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_x(m_hrAside, 102);
    m_hrValue = label(s, &ui_font_chakra_sb40, C_AMBER, 6, 42, "0.00");
    m_hrUnit = label(s, &ui_font_chakra_md13, C_DIM, 0, 0, "TH/s");
    m_hrLine1 = label(s, &ui_font_chakra_md13, C_FG, 8, 88, "");
    lv_label_set_recolor(m_hrLine1, true);
    m_hrLine2 = label(s, &ui_font_chakra_md13, C_FG, 8, 104, "");
    lv_label_set_recolor(m_hrLine2, true);

    // rings: chips and power
    m_ringTemp = ring(s, 196, 32, 54, C_AMBER);
    m_ringPower = ring(s, 258, 32, 54, C_MINT);
    m_ringTempCap = label(s, &ui_font_chakra_sb11, C_FAINT, 192, 88, "CHIPS \xC2\xB0" "C");
    lv_obj_set_width(m_ringTempCap, 62);
    lv_obj_set_style_text_align(m_ringTempCap, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_t *pc = label(s, &ui_font_chakra_sb11, C_FAINT, 254, 88, "WATTS");
    lv_obj_set_width(pc, 62);
    lv_obj_set_style_text_align(pc, LV_TEXT_ALIGN_CENTER, 0);
    m_notice = label(s, &ui_font_chakra_md13, C_DIM, 196, 104, "");
    lv_obj_set_width(m_notice, 116);
    lv_obj_set_style_text_align(m_notice, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(m_notice, LV_LABEL_LONG_DOT);

    // bottom strip
    hline(s, 8, 124, 304, C_LINE_SOFT);
    static const char *keys[4] = {"SHARES", "BEST", "ALL-TIME", "POOL DIFF"};
    for (int i = 0; i < 4; i++) {
        const int x = 8 + i * 77;
        lv_obj_t *k = label(s, &ui_font_chakra_sb11, C_FAINT, x, 131, keys[i]);
        lv_obj_set_style_text_letter_space(k, 1, 0);
        m_cell[i] = label(s, &ui_font_chakra_md15, C_FG, x, 146, "-");
        lv_obj_set_width(m_cell[i], 72);
        lv_label_set_long_mode(m_cell[i], LV_LABEL_LONG_DOT);
        if (i > 0) {
            lv_obj_t *v = lv_obj_create(s);
            lv_obj_remove_style_all(v);
            lv_obj_set_pos(v, x - 6, 132);
            lv_obj_set_size(v, 1, 30);
            lv_obj_set_style_bg_color(v, col(C_LINE_SOFT), 0);
            lv_obj_set_style_bg_opa(v, LV_OPA_COVER, 0);
        }
    }
}

void ConsoleUi::buildAsics()
{
    lv_obj_t *s = page[PAGE_ASICS] = newScreen();
    header(s, PAGE_ASICS, "ASICS");
    label(s, &ui_font_chakra_sb11, C_FAINT, 156, 6, "TH/s");

    const int n = m_asicCount > 0 ? m_asicCount : 1;
    const bool compact = n > 4;
    const int gap = compact ? 4 : 8;
    const int w = (304 - (n - 1) * gap) / n;
    m_asicAside = nullptr;

    for (int i = 0; i < n && i < ConsoleData::MAX_ASICS; i++) {
        AsicCol &c = m_asic[i];
        const int x = 8 + i * (w + gap);
        char name[12];
        snprintf(name, sizeof(name), compact ? "#%d" : "ASIC %d", i);
        lv_obj_t *nm = label(s, &ui_font_chakra_sb11, C_DIM, x, 30, name);
        lv_obj_set_style_text_letter_space(nm, 1, 0);
        // health: a dot right of the name (mint ok, yellow drift/errors, red check/hot)
        c.flag = lv_obj_create(s);
        lv_obj_remove_style_all(c.flag);
        lv_obj_set_size(c.flag, 6, 6);
        lv_obj_set_style_radius(c.flag, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(c.flag, col(C_FAINT), 0);
        lv_obj_set_style_bg_opa(c.flag, LV_OPA_COVER, 0);
        lv_obj_set_pos(c.flag, x + w - 6, 34);
        c.value = label(s, compact ? &ui_font_chakra_md15 : &ui_font_chakra_sb22, C_FG, x, 44, "-");
        c.bar = tickBar(s, x, compact ? 66 : 74, w, 10);
        if (compact) continue;
        // Temp: own sensor (NerdQX) | Clk: clock in MHz, tuner trim | Err: hardware errors
        // vs: 10-min hashrate vs the other chips | Shr: share count vs the clock split
        static const char *keys[AsicCol::ROWS] = {"Temp", "Clk", "Err", "vs", "Shr"};
        for (int r = 0; r < AsicCol::ROWS; r++) {
            c.rows[r] = kv(s, x, 88 + r * 15, w, keys[r]);
        }
        lv_label_set_recolor(c.rows[1].val, true);
    }
    if (compact) {
        hline(s, 8, 148, 304, C_LINE_SOFT);
        m_tunerLine = label(s, &ui_font_chakra_md13, C_FG, 8, 152, "");
        lv_obj_set_width(m_tunerLine, 304);
        lv_label_set_recolor(m_tunerLine, true);
        lv_label_set_long_mode(m_tunerLine, LV_LABEL_LONG_DOT);
    }
}

void ConsoleUi::buildTuner()
{
    lv_obj_t *s = page[PAGE_TUNER] = newScreen();
    header(s, PAGE_TUNER, "TUNER");

    section(s, 8, 30, "AUTO-TUNER");
    m_tunAside = label(s, &ui_font_chakra_sb11, C_FAINT, 0, 30, "");
    lv_obj_set_width(m_tunAside, 200);
    lv_obj_set_style_text_align(m_tunAside, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_x(m_tunAside, 112);
    lv_label_set_recolor(m_tunAside, true);

    // running point, big
    m_tunFreq = label(s, &ui_font_chakra_sb22, C_AMBER, 8, 44, "-");
    m_tunFreqU = label(s, &ui_font_chakra_md13, C_DIM, 0, 0, "MHz");
    m_tunMv = label(s, &ui_font_chakra_sb22, C_FG, 0, 44, "-");
    m_tunMvU = label(s, &ui_font_chakra_md13, C_DIM, 0, 0, "mV");
    // right of the big numbers: goal and range (small)
    m_tunMeas = label(s, &ui_font_chakra_sb11, C_DIM, 176, 45, "");
    lv_obj_set_width(m_tunMeas, 136);
    lv_obj_set_style_text_align(m_tunMeas, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_style_text_line_space(m_tunMeas, 1, 0);
    lv_label_set_recolor(m_tunMeas, true);

    m_tun[0] = kv(s, 8, 76, 304, "Proven");
    m_tun[1] = kv(s, 8, 91, 304, "Holding");
    m_tun[2] = kv(s, 8, 106, 304, "Last window");
    lv_label_set_recolor(m_tun[1].val, true);

    hline(s, 8, 123, 304, C_LINE_SOFT);
    for (int k = 0; k < TUN_EVENTS; k++) {
        const int y = 127 + k * 14;
        m_tunEvAge[k] = label(s, &ui_font_chakra_sb11, C_FAINT, 8, y + 1, "");
        lv_obj_set_width(m_tunEvAge[k], 34);
        m_tunEvText[k] = label(s, &ui_font_chakra_md13, C_FG, 44, y - 1, "");
        lv_obj_set_width(m_tunEvText[k], 268);
        lv_label_set_long_mode(m_tunEvText[k], LV_LABEL_LONG_DOT);
    }
}

// pool page row names: a Stratum pool, or your own Bitcoin Core node (getblocktemplate)
static const char *POOL_KEYS[8] = {"Status", "Host", "Port", "Worker", "Difficulty", "Acc / rej", "Ping \xC2\xB7 resp", "Last share"};
static const char *POOL_KEYS_GBT[8] = {"Status", "Node", "RPC", "Height", "Txs", "Fees", "Tmpl age", "Blocks"};
static const char *DUAL_KEYS[6] = {"Status", "Diff", "Acc / rej", "Ping", "Stratum", "Best"};
static const char *DUAL_KEYS_GBT[6] = {"Status", "Height", "Txs", "Ping", "Tmpl age", "Best"};

// sat -> "0.01912 BTC" / "3.144 BTC"
static void fmtBtc(char *buf, int len, uint64_t sat)
{
    snprintf(buf, len, sat >= 100000000ULL ? "%.3f BTC" : "%.5f BTC", (double) sat / 1e8);
}

// "5m 12s · 3.9 s": template age and how long it took to read
static void fmtTemplateAge(char *buf, int len, const ConsoleGbt &g)
{
    if (g.templateAgeS < 0) { snprintf(buf, len, "-"); return; }
    char a[16];
    console::fmtDuration(a, sizeof(a), (uint32_t) g.templateAgeS);
    if (g.fetchMs >= 1000) snprintf(buf, len, "%s \xC2\xB7 %.1f s", a, g.fetchMs / 1000.0);
    else snprintf(buf, len, "%s \xC2\xB7 %lu ms", a, (unsigned long) g.fetchMs);
}

// short enough for the row next to "Status"; the web dashboard shows the whole reason
static const char *gbtState(const ConsoleGbt &g, bool connected)
{
    if (connected) return g.emptyJob ? "empty job" : "mining";
    const char *e = g.lastError;
    if (!e[0]) return "connecting";
    if (strstr(e, "restart")) return "restart needed";
    if (strstr(e, "401")) return "login refused";
    if (strstr(e, "403")) return "call refused";
    if (strstr(e, "payout") || strstr(e, "address")) return "bad address";
    if (strstr(e, "rpcuser")) return "check login";
    if (strstr(e, "memory")) return "no memory";
    if (strstr(e, "new block")) return "node stuck";
    if (strstr(e, "bad answer") || strstr(e, "HTTP")) return "node error";
    return "no answer";
}

void ConsoleUi::buildPool()
{
    lv_obj_t *scr = page[PAGE_POOL] = newScreen();
    header(scr, PAGE_POOL, "POOL");

    // ---- dual pool: both pools side by side ----
    lv_obj_t *dl = m_poolDual = layer(scr);
    for (int p = 0; p < 2; p++) {
        DualCol &c = m_dual[p];
        const int x = 8 + p * 160;
        c.title = section(dl, x, 30, p ? "POOL 2" : "POOL 1");
        c.host = label(dl, &ui_font_chakra_md13, C_FG, x, 44, "-");
        lv_obj_set_width(c.host, 144);
        lv_label_set_long_mode(c.host, LV_LABEL_LONG_DOT);
        for (int i = 0; i < 6; i++) c.rows[i] = kv(dl, x, 60 + i * 15, 144, DUAL_KEYS[i]);
    }
    vline(dl, 160, 30, 120, C_LINE_SOFT);
    hline(dl, 8, 151, 304, C_LINE_SOFT);
    m_dualNet = label(dl, &ui_font_chakra_md13, C_DIM, 8, 153, "");
    lv_obj_set_width(m_dualNet, 304);
    lv_label_set_long_mode(m_dualNet, LV_LABEL_LONG_DOT);
    lv_obj_add_flag(dl, LV_OBJ_FLAG_HIDDEN);

    // ---- one pool (failover mode) ----
    lv_obj_t *s = m_poolSingle = layer(scr);
    section(s, 8, 30, "POOL");
    m_poolAside = label(s, &ui_font_chakra_sb11, C_FAINT, 0, 30, "");
    lv_obj_set_width(m_poolAside, 100);
    lv_obj_set_style_text_align(m_poolAside, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_x(m_poolAside, 52);
    for (int i = 0; i < 8; i++) m_pool[i] = kv(s, 8, 46 + i * 15, 144, POOL_KEYS[i]);

    hline(s, 160, 30, 1, C_LINE_SOFT);
    lv_obj_set_height(lv_obj_get_child(s, lv_obj_get_child_cnt(s) - 1), 132);

    section(s, 168, 30, "BEST SHARE");
    static const char *bk[3] = {"Session", "All time", "Blocks"};
    for (int i = 0; i < 3; i++) m_best[i] = kv(s, 168, 46 + i * 15, 144, bk[i]);
    section(s, 168, 96, "NETWORK");
    static const char *nk[3] = {"Link", "IP", "Host"};
    for (int i = 0; i < 3; i++) m_net[i] = kv(s, 168, 112 + i * 15, 144, nk[i]);
}

void ConsoleUi::buildPower()
{
    lv_obj_t *s = page[PAGE_POWER] = newScreen();
    header(s, PAGE_POWER, "POWER");
    static const char *k[PWR_ROWS] = {"PIN", "VIN", "IIN", "VCORE", "FAN 1", "FAN 2", "VR", "VR INT", "CHIPS"};
    for (int i = 0; i < PWR_ROWS; i++) {
        const int y = 31 + i * 15;
        m_pwrKey[i] = label(s, &ui_font_chakra_sb11, C_FAINT, 8, y, k[i]);
        lv_obj_set_style_text_letter_space(m_pwrKey[i], 1, 0);
        m_pwr[i].bar = tickBar(s, 58, y + 2, 156, 8);
        m_pwr[i].val = label(s, &ui_font_chakra_md13, C_FG, 220, y - 2, "-");
        lv_obj_set_width(m_pwr[i].val, 92);
        lv_obj_set_style_text_align(m_pwr[i].val, LV_TEXT_ALIGN_RIGHT, 0);
        lv_label_set_long_mode(m_pwr[i].val, LV_LABEL_LONG_DOT);
    }
}

void ConsoleUi::buildChain()
{
    lv_obj_t *s = page[PAGE_CHAIN] = newScreen();
    header(s, PAGE_CHAIN, "BITCOIN");

    section(s, 8, 30, "BLOCKS");
    m_tip = label(s, &ui_font_chakra_sb22, C_MINT, 8, 44, "-");
    lv_obj_t *tc = label(s, &ui_font_chakra_sb11, C_FAINT, 8, 70, "TIP HEIGHT");
    lv_obj_set_style_text_letter_space(tc, 1, 0);
    static const char *ck[4] = {"Difficulty", "Hashrate", "Halving", "Price"};
    for (int i = 0; i < 4; i++) m_chain[i] = kv(s, 8, 88 + i * 15, 144, ck[i]);

    hline(s, 160, 30, 1, C_LINE_SOFT);
    lv_obj_set_height(lv_obj_get_child(s, lv_obj_get_child_cnt(s) - 1), 132);

    section(s, 168, 30, "FEES SAT/VB");
    static const char *fk[3] = {"FAST", "30 MIN", "1 HOUR"};
    for (int i = 0; i < 3; i++) {
        const int x = 168 + i * 49;
        lv_obj_t *box = lv_obj_create(s);
        lv_obj_remove_style_all(box);
        lv_obj_set_pos(box, x, 46);
        lv_obj_set_size(box, 45, 42);
        lv_obj_set_style_border_color(box, col(C_LINE), 0);
        lv_obj_set_style_border_width(box, 1, 0);
        lv_obj_set_style_border_opa(box, LV_OPA_COVER, 0);
        m_fee[i] = label(box, &ui_font_chakra_sb22, C_MINT, 0, 0, "-");
        lv_obj_align(m_fee[i], LV_ALIGN_TOP_MID, 0, 2);
        lv_obj_t *cap = label(box, &ui_font_chakra_sb11, C_FAINT, 0, 0, fk[i]);
        lv_obj_align(cap, LV_ALIGN_BOTTOM_MID, 0, -3);
    }
    section(s, 168, 96, "SOLO ODDS");
    static const char *ok[3] = {"Per day", "Expected", "Share"};
    for (int i = 0; i < 3; i++) m_odds[i] = kv(s, 168, 112 + i * 15, 144, ok[i]);
}

// ---------------------------------------------------------------------------------------------
// update
// ---------------------------------------------------------------------------------------------

void ConsoleUi::update(const ConsoleData &d)
{
    char b[192], c[64];

    // header on every page
    char up[24];
    fmtDuration(up, sizeof(up), d.uptimeSec);
    const char *link = d.can ? "CAN" : (d.eth ? "LAN" : (d.ip[0] ? "WI-FI" : "NO NET"));
    snprintf(b, sizeof(b), "%s  %s", link, up);
    const int poolsUp = d.dualPool ? (int) d.pool[0].connected + (int) d.pool[1].connected : (d.poolConnected ? 1 : 0);
    const uint32_t dotCol = poolsUp == 0 ? C_CRIT : ((d.dualPool && poolsUp == 1) ? C_WARN : C_MINT);
    for (int i = 0; i < PAGE_COUNT; i++) {
        setText(m_hdr[i].status, b);
        if (m_hdr[i].dot) {
            lv_obj_set_style_bg_color(m_hdr[i].dot, col(dotCol), 0);
        }
    }
    // the status label is right aligned in a fixed box: place the dot by the text width
    for (int i = 0; i < PAGE_COUNT; i++) {
        if (!m_hdr[i].dot || !m_hdr[i].status) continue;
        lv_point_t sz;
        lv_txt_get_size(&sz, b, &ui_font_chakra_md13, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        lv_obj_set_pos(m_hdr[i].dot, 320 - 8 - sz.x - 11, 9);
    }

    // ---- dashboard ----
    const float hr = d.hr10m > 0 ? d.hr10m : d.hrNow;
    char unit[8];
    fmtHashrate(b, sizeof(b), unit, sizeof(unit), d.shutdown ? 0 : hr);
    setText(m_hrValue, b);
    setText(m_hrUnit, unit);
    lv_obj_align_to(m_hrUnit, m_hrValue, LV_ALIGN_OUT_RIGHT_BOTTOM, 4, -7);
    setText(m_hrAside, d.hr10mWarming ? "WARMING UP" : "10 MIN AVG");

    const float pct = d.hrExpected > 0 ? hr / d.hrExpected * 100.0f : 0;
    {
        char now[16], nu[8], ex[16], eu[8];
        fmtHashrate(now, sizeof(now), nu, sizeof(nu), d.hrNow);
        fmtHashrate(ex, sizeof(ex), eu, sizeof(eu), d.hrExpected);
        snprintf(b, sizeof(b), "#8a8b86 Now# %s  #8a8b86 Exp# %s  #8a8b86 %s#", now, ex, nu);
        setText(m_hrLine1, b);
        const float eff = hr > 0 ? d.pin / (hr / 1000.0f) : 0;
        if (eff > 0 && eff < 1000) snprintf(c, sizeof(c), "%.1f", eff); else snprintf(c, sizeof(c), "-");
        uint32_t pc = (pct > 0 && pct < 999) ? (uint32_t) (pct + 0.5f) : 0;
        snprintf(b, sizeof(b), "%s%lu%%# #8a8b86 of expected  ##dcd8cf %s# #8a8b86 J/TH#",
                 pct >= 97 ? "#78d8c8 " : (pct >= 90 ? "#e7c44a " : "#ef5b4c "), (unsigned long) pc, c);
        setText(m_hrLine2, hr > 0 ? b : "#8a8b86 waiting for hashrate#");
    }

    // chip ring: 30 °C .. limit, amber, warn within 8 °C, crit within 3 °C
    {
        snprintf(b, sizeof(b), "%.1f", d.chipTemp);
        setText(m_ringTemp.value, d.chipTemp > 0 ? b : "-");
        lv_arc_set_value(m_ringTemp.arc, permille(d.chipTemp, 30, d.chipLimit));
        const uint32_t tc = d.chipTemp >= d.chipLimit - 3 ? C_CRIT : (d.chipTemp >= d.chipLimit - 8 ? C_WARN : C_AMBER);
        lv_obj_set_style_arc_color(m_ringTemp.arc, col(tc), LV_PART_INDICATOR);
        setText(m_ringTempCap, d.chipTempEstimated ? "CHIPS EST" : "CHIPS \xC2\xB0" "C");
        snprintf(b, sizeof(b), "%.0f", d.pin);
        setText(m_ringPower.value, d.pin > 0 ? b : "-");
        lv_arc_set_value(m_ringPower.arc, permille(d.pin, 0, d.pinMax > 0 ? d.pinMax : 100));
    }
    {
        // notice under the rings: what needs attention, else the running clock
        if (d.shutdown) { setText(m_notice, "ASICs off"); setColor(m_notice, C_CRIT); }
        else if (poolsUp == 0) { setText(m_notice, d.dualPool ? "pools down" : "pool down"); setColor(m_notice, C_CRIT); }
        else if (d.chipTemp >= d.chipLimit - 3) { setText(m_notice, "chips near shutdown"); setColor(m_notice, C_CRIT); }
        else if (d.vrTemp > 0 && d.vrTemp >= d.vrLimit - 3) { setText(m_notice, "VR near shutdown"); setColor(m_notice, C_CRIT); }
        else if (d.chainMismatch) { setText(m_notice, "not Bitcoin work"); setColor(m_notice, C_CRIT); }
        else if (d.dualPool && poolsUp == 1) {
            setText(m_notice, d.pool[0].connected ? "pool 2 down" : "pool 1 down");
            setColor(m_notice, C_WARN);
        }
        else if (d.tuner.autoDisabled) { setText(m_notice, "tuner switched off"); setColor(m_notice, C_WARN); }
        else if (d.tuner.enabled && strcmp(d.tuner.state, "paused") == 0) { setText(m_notice, "tuner paused"); setColor(m_notice, C_WARN); }
        else {
            snprintf(b, sizeof(b), "%.0f MHz \xC2\xB7 %d mV", d.baseFreq, d.coreMv);
            setText(m_notice, b);
            setColor(m_notice, C_DIM);
        }
    }
    snprintf(b, sizeof(b), "%llu/%llu", (unsigned long long) d.accepted, (unsigned long long) d.rejected);
    if (d.accepted >= 100000) {
        char a[16];
        fmtSi(a, sizeof(a), (double) d.accepted);
        snprintf(b, sizeof(b), "%s/%llu", a, (unsigned long long) d.rejected);
    }
    setText(m_cell[0], b);
    fmtSi(b, sizeof(b), d.bestSession);
    setText(m_cell[1], b);
    fmtSi(b, sizeof(b), d.bestAll);
    setText(m_cell[2], b);
    fmtSi(b, sizeof(b), (double) d.poolDiff);
    setText(m_cell[3], d.poolDiff ? b : "-");

    // ---- asics ----
    {
        float scale = 0;
        for (int i = 0; i < d.asicCount && i < m_asicCount; i++) {
            const float e = d.asic[i].ghsExpected * 1.15f;
            if (e > scale) scale = e;
            if (d.asic[i].ghs > scale) scale = d.asic[i].ghs;
        }
        if (scale <= 0) scale = 1;
        for (int i = 0; i < m_asicCount; i++) {
            AsicCol &col_ = m_asic[i];
            if (!col_.value) continue;
            const ConsoleAsic &a = d.asic[i];
            const bool have = i < d.asicCount;
            char nu[8];
            fmtHashrate(b, sizeof(b), nu, sizeof(nu), have && !d.shutdown ? a.ghs : 0);
            setText(col_.value, b);

            uint32_t fc = C_MINT;
            if (a.health == 1 || (a.errPct > 2.0f && a.health == 0)) fc = C_WARN;
            if (a.health == 2 || (a.temp > 0 && a.temp >= d.chipLimit - 3)) fc = C_CRIT;
            if (d.shutdown || !have) fc = C_FAINT;
            lv_obj_set_style_bg_color(col_.flag, col(fc), 0);
            setColor(col_.value, fc == C_CRIT ? C_CRIT : (fc == C_WARN ? C_WARN : C_FG));

            const uint32_t barCol = a.health == 2 ? C_CRIT : (a.health == 1 ? C_WARN : C_AMBER);
            setTickBar(col_.bar, (int) (a.ghs / scale * 1000.0f), barCol,
                       a.ghsExpected > 0 ? (int) (a.ghsExpected / scale * 1000.0f) : -1);

            if (!col_.rows[0].val) continue;
            // Temp
            if (a.temp > 0) snprintf(b, sizeof(b), "%.1f\xC2\xB0", a.temp); else snprintf(b, sizeof(b), "-");
            setText(col_.rows[0].val, b);
            setColor(col_.rows[0].val, a.temp >= d.chipLimit - 3 ? C_CRIT : (a.temp >= d.chipLimit - 8 ? C_WARN : C_FG));
            // MHz, with the tuner trim in grey
            char f[16];
            if (fabsf(a.freq - roundf(a.freq)) > 0.05f) snprintf(f, sizeof(f), "%.1f", a.freq); else snprintf(f, sizeof(f), "%.0f", a.freq);
            if (a.freq <= 0) snprintf(b, sizeof(b), "-");
            else if (d.tunerOn && fabsf(a.trim) > 0.1f) {
                char t[12];
                if (fabsf(a.trim - roundf(a.trim)) > 0.05f) snprintf(t, sizeof(t), "%+.1f", a.trim); else snprintf(t, sizeof(t), "%+.0f", a.trim);
                snprintf(b, sizeof(b), "%s#5d5e5a %s#", f, t);
            } else snprintf(b, sizeof(b), "%s", f);
            setText(col_.rows[1].val, b);
            // Err
            if (a.errPct >= 0) snprintf(b, sizeof(b), "%.2f%%", a.errPct); else snprintf(b, sizeof(b), "-");
            setText(col_.rows[2].val, b);
            setColor(col_.rows[2].val, a.errPct > 2 ? C_CRIT : (a.errPct > 1 ? C_WARN : C_FG));
            // vs the other chips (flags at -3 / -5 %)
            if (a.vsPeersValid) snprintf(b, sizeof(b), "%+.1f%%", a.vsPeersPct); else snprintf(b, sizeof(b), "-");
            setText(col_.rows[3].val, b);
            setColor(col_.rows[3].val, !a.vsPeersValid ? C_FG : (a.vsPeersPct <= -5 ? C_CRIT : (a.vsPeersPct <= -3 ? C_WARN : C_FG)));
            // shares vs the clock split, % (coloured at -3.5 / -5 standard deviations; the fonts have no sigma)
            if (a.sharesZValid) snprintf(b, sizeof(b), "%+.1f%%", a.sharesDevPct); else snprintf(b, sizeof(b), "-");
            setText(col_.rows[4].val, b);
            setColor(col_.rows[4].val, !a.sharesZValid ? C_FG : (a.sharesZ <= -5 ? C_CRIT : (a.sharesZ <= -3.5f ? C_WARN : C_FG)));
        }
        if (d.tunerOn) {
            char f[16];
            if (fabsf(d.baseFreq - roundf(d.baseFreq)) > 0.05f) snprintf(f, sizeof(f), "%.1f", d.baseFreq);
            else snprintf(f, sizeof(f), "%.0f", d.baseFreq);
            snprintf(b, sizeof(b), "#e08a1e TUNER# %s \xC2\xB7 %s MHz \xC2\xB7 %d mV%s%s", d.tunerState, f, d.coreMv,
                     d.tunerBlocker[0] ? " \xC2\xB7 #e7c44a " : "", d.tunerBlocker[0] ? d.tunerBlocker : "");
            if (d.tunerBlocker[0]) strncat(b, "#", sizeof(b) - strlen(b) - 1);
        } else {
            snprintf(b, sizeof(b), "#5d5e5a TUNER# #8a8b86 off \xC2\xB7 manual# %.0f MHz \xC2\xB7 %d mV", d.baseFreq, d.coreMv);
        }
        setText(m_tunerLine, b);
    }

    // ---- tuner ----
    {
        const ConsoleTuner &t = d.tuner;
        char f[16];
        const float base = t.enabled ? t.base : d.baseFreq;
        if (fabsf(base - roundf(base)) > 0.05f) snprintf(f, sizeof(f), "%.1f", base); else snprintf(f, sizeof(f), "%.0f", base);
        setText(m_tunFreq, base > 0 ? f : "-");
        setColor(m_tunFreq, t.enabled ? C_AMBER : C_FG);
        lv_obj_align_to(m_tunFreqU, m_tunFreq, LV_ALIGN_OUT_RIGHT_BOTTOM, 3, -4);
        snprintf(b, sizeof(b), "%d", t.enabled ? t.mv : d.coreMv);
        setText(m_tunMv, b);
        lv_obj_align_to(m_tunMv, m_tunFreqU, LV_ALIGN_OUT_RIGHT_BOTTOM, 10, 4);
        lv_obj_align_to(m_tunMvU, m_tunMv, LV_ALIGN_OUT_RIGHT_BOTTOM, 3, -4);
        // goal, and the range the tuner may use (MHz base clock, mV)
        if (t.freqMax) snprintf(b, sizeof(b), "#dcd8cf %s#\n%u-%u \xC2\xB7 %u-%u", t.mode ? "EFFICIENCY" : "MAX HASHRATE",
                                t.freqMin, t.freqMax, t.voltMin, t.voltMax);
        else snprintf(b, sizeof(b), "#dcd8cf %s#", t.mode ? "EFFICIENCY" : "MAX HASHRATE");
        setText(m_tunMeas, b);

        if (!t.enabled) {
            setText(m_tunAside, t.autoDisabled ? "#e7c44a OFF \xC2\xB7 SWITCHED ITSELF OFF#" : "#8a8b86 OFF \xC2\xB7 MANUAL CLOCKS#");
        } else {
            char st[16];
            snprintf(st, sizeof(st), "%s", t.state);
            for (char *q = st; *q; q++) if (*q >= 'a' && *q <= 'z') *q -= 32;
            const char *sc = strcmp(t.state, "paused") == 0 ? "#e7c44a " : "#78d8c8 ";
            char left[16];
            fmtDuration(left, sizeof(left), (uint32_t) t.phaseLeftSec);
            if (t.phaseLeftSec > 0) snprintf(b, sizeof(b), "%s%s# #5d5e5a \xC2\xB7 %s left#", sc, st, left);
            else snprintf(b, sizeof(b), "%s%s#", sc, st);
            setText(m_tunAside, b);
        }
        if (t.goodValid) {
            if (fabsf(t.goodBase - roundf(t.goodBase)) > 0.05f) snprintf(f, sizeof(f), "%.1f", t.goodBase); else snprintf(f, sizeof(f), "%.0f", t.goodBase);
            snprintf(b, sizeof(b), "%s MHz \xC2\xB7 %d mV", f, t.goodMv);
        } else snprintf(b, sizeof(b), "-");
        setText(m_tun[0].val, b);
        if (!t.enabled) snprintf(b, sizeof(b), "#8a8b86 -#");
        else if (t.blocker[0]) snprintf(b, sizeof(b), "#e7c44a %s#", t.blocker);
        else snprintf(b, sizeof(b), "#78d8c8 nothing \xC2\xB7 free to climb#");
        setText(m_tun[1].val, b);
        if (t.wPin > 0) snprintf(b, sizeof(b), "fan %.0f%% \xC2\xB7 %.0f W \xC2\xB7 %.1f \xC2\xB0" "C", t.wFan, t.wPin, t.wTemp); else snprintf(b, sizeof(b), "-");
        setText(m_tun[2].val, b);

        for (int k = 0; k < TUN_EVENTS; k++) {
            if (k < t.eventCount) {
                const ConsoleTuner::Event &e = t.ev[k];
                if (e.agoSec < 60) snprintf(b, sizeof(b), "%lus", (unsigned long) e.agoSec);
                else if (e.agoSec < 3600) snprintf(b, sizeof(b), "%lum", (unsigned long) (e.agoSec / 60));
                else if (e.agoSec < 86400) snprintf(b, sizeof(b), "%luh%02lu", (unsigned long) (e.agoSec / 3600), (unsigned long) (e.agoSec % 3600 / 60));
                else snprintf(b, sizeof(b), "%lud", (unsigned long) (e.agoSec / 86400));
                setText(m_tunEvAge[k], b);
                setText(m_tunEvText[k], e.text);
                const bool bad = strstr(e.text, "emergency") || strstr(e.text, "unstable") || strstr(e.text, "disabled");
                const bool good = strncmp(e.text, "proven", 6) == 0;
                setColor(m_tunEvText[k], bad ? C_CRIT : (good ? C_MINT : C_FG));
            } else {
                setText(m_tunEvAge[k], "");
                setText(m_tunEvText[k], k == 0 ? (t.enabled ? "no events yet" : "enable it in Settings > Auto-tuner") : "");
                setColor(m_tunEvText[k], C_DIM);
            }
        }
    }

    // ---- pool ----
    {
        setText(m_pool[0].val, d.poolConnected ? "connected" : "down");
        setColor(m_pool[0].val, d.poolConnected ? C_MINT : C_CRIT);
        setText(m_pool[1].val, d.poolHost[0] ? d.poolHost : "-");
        snprintf(b, sizeof(b), "%d", d.poolPort);
        setText(m_pool[2].val, d.poolPort ? b : "-");
        setText(m_pool[3].val, d.worker[0] ? d.worker : "-");
        fmtSi(b, sizeof(b), (double) d.poolDiff);
        setText(m_pool[4].val, d.poolDiff ? b : "-");
        char a1[16], r1[16];
        fmtThousands(a1, sizeof(a1), d.accepted);
        fmtThousands(r1, sizeof(r1), d.rejected);
        snprintf(b, sizeof(b), "%s / %s", a1, r1);
        setText(m_pool[5].val, b);
        if (d.pingMs > 0 && d.responseMs > 0) snprintf(b, sizeof(b), "%.0f \xC2\xB7 %.0f ms", d.pingMs, d.responseMs);
        else if (d.responseMs > 0) snprintf(b, sizeof(b), "- \xC2\xB7 %.0f ms", d.responseMs);
        else if (d.pingMs > 0) snprintf(b, sizeof(b), "%.0f ms \xC2\xB7 -", d.pingMs);
        else snprintf(b, sizeof(b), "-");
        setText(m_pool[6].val, b);
        if (d.lastShareAgeSec >= 0) {
            fmtDuration(c, sizeof(c), (uint32_t) d.lastShareAgeSec);
            snprintf(b, sizeof(b), "%s ago", c);
        } else {
            snprintf(b, sizeof(b), "-");
        }
        setText(m_pool[7].val, b);
        if (d.dualPool) snprintf(b, sizeof(b), "DUAL \xC2\xB7 POOL %d", d.poolIndex + 1);
        else snprintf(b, sizeof(b), "%s%s", d.gbt.on ? "NODE \xC2\xB7 " : "", d.poolIndex ? "FALLBACK" : "PRIMARY");
        setText(m_poolAside, b);

        // your own Bitcoin Core node: no shares go out below the network difficulty, so the
        // rows show the template instead of worker, acc/rej and stratum response
        for (int i = 0; i < 8; i++) setText(m_pool[i].key, d.gbt.on ? POOL_KEYS_GBT[i] : POOL_KEYS[i]);
        if (d.gbt.on) {
            const ConsoleGbt &g = d.gbt;
            setText(m_pool[0].val, gbtState(g, d.poolConnected));
            setColor(m_pool[0].val, d.poolConnected ? (g.emptyJob ? C_AMBER : C_MINT) : C_CRIT);
            snprintf(b, sizeof(b), "%d \xC2\xB7 %s", d.poolPort, g.longPoll ? "long-poll" : "polling");
            setText(m_pool[2].val, d.poolPort ? b : "-");
            fmtThousands(c, sizeof(c), g.height);
            setText(m_pool[3].val, g.height ? c : "-");
            const bool tpl = g.height && !g.emptyJob; // the empty job carries no transactions
            if (tpl) {
                char t1[16];
                fmtThousands(t1, sizeof(t1), g.txCount);
                if (g.templateKb >= 1000) snprintf(b, sizeof(b), "%s \xC2\xB7 %.1f MB", t1, g.templateKb / 1000.0);
                else snprintf(b, sizeof(b), "%s \xC2\xB7 %lu kB", t1, (unsigned long) g.templateKb);
            } else snprintf(b, sizeof(b), g.emptyJob ? "reading..." : "-");
            setText(m_pool[4].val, b);
            fmtBtc(b, sizeof(b), g.fees);
            setText(m_pool[5].val, tpl ? b : "-");
            if (tpl) fmtTemplateAge(b, sizeof(b), g); else snprintf(b, sizeof(b), "-");
            setText(m_pool[6].val, b);
            snprintf(b, sizeof(b), "%lu sent \xC2\xB7 %lu ok", (unsigned long) g.submitted, (unsigned long) g.accepted);
            setText(m_pool[7].val, b);
            setColor(m_pool[7].val, g.accepted ? C_AMBER : C_FG);
        } else {
            setColor(m_pool[7].val, C_FG);
        }

        fmtSi(b, sizeof(b), d.bestSession);
        setText(m_best[0].val, b);
        fmtSi(b, sizeof(b), d.bestAll);
        setText(m_best[1].val, b);
        snprintf(b, sizeof(b), "%lu / %lu", (unsigned long) d.blocksSession, (unsigned long) d.blocksTotal);
        setText(m_best[2].val, b);

        if (d.can) snprintf(b, sizeof(b), "CAN");
        else if (d.eth) snprintf(b, sizeof(b), "Ethernet");
        else if (d.ip[0]) snprintf(b, sizeof(b), "Wi-Fi %d dBm", d.rssi);
        else snprintf(b, sizeof(b), "none");
        setText(m_net[0].val, b);
        setText(m_net[1].val, d.ip[0] ? d.ip : "-");
        setText(m_net[2].val, d.hostname[0] ? d.hostname : "-");

        // dual pool: both columns
        if (d.dualPool) lv_obj_clear_flag(m_poolDual, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(m_poolDual, LV_OBJ_FLAG_HIDDEN);
        if (d.dualPool) lv_obj_add_flag(m_poolSingle, LV_OBJ_FLAG_HIDDEN); else lv_obj_clear_flag(m_poolSingle, LV_OBJ_FLAG_HIDDEN);
        for (int p = 0; p < 2 && d.dualPool; p++) {
            const ConsolePool &q = d.pool[p];
            DualCol &cc = m_dual[p];
            snprintf(b, sizeof(b), "POOL %d \xC2\xB7 %d%%", p + 1, q.split);
            setText(cc.title, b);
            if (q.port) snprintf(b, sizeof(b), "%s:%d", q.host, q.port); else snprintf(b, sizeof(b), "%s", q.host[0] ? q.host : "-");
            setText(cc.host, b);
            setText(cc.rows[0].val, q.connected ? "connected" : "down");
            setColor(cc.rows[0].val, q.connected ? C_MINT : C_CRIT);
            fmtSi(b, sizeof(b), (double) q.diff);
            setText(cc.rows[1].val, q.diff ? b : "-");
            char a1[16], r1[16];
            if (q.accepted >= 100000) fmtSi(a1, sizeof(a1), (double) q.accepted); else fmtThousands(a1, sizeof(a1), q.accepted);
            fmtThousands(r1, sizeof(r1), q.rejected);
            snprintf(b, sizeof(b), "%s / %s", a1, r1);
            setText(cc.rows[2].val, b);
            setColor(cc.rows[2].val, q.rejected ? C_WARN : C_FG);
            if (q.pingMs > 0) snprintf(b, sizeof(b), q.pingLossPct > 0.05f ? "%.0f ms \xC2\xB7 %.0f%%" : "%.0f ms", q.pingMs, q.pingLossPct); else snprintf(b, sizeof(b), "-");
            setText(cc.rows[3].val, b);
            setColor(cc.rows[3].val, q.pingLossPct > 1 ? C_WARN : C_FG);
            if (q.responseMs > 0) snprintf(b, sizeof(b), "%.0f ms", q.responseMs); else snprintf(b, sizeof(b), "-");
            setText(cc.rows[4].val, b);
            fmtSi(b, sizeof(b), q.best);
            setText(cc.rows[5].val, q.best > 0 ? b : "-");
            setColor(cc.rows[5].val, q.best > 0 ? C_AMBER : C_FG);
            for (int i = 0; i < 6; i++) setText(cc.rows[i].key, q.gbt.on ? DUAL_KEYS_GBT[i] : DUAL_KEYS[i]);
            if (q.gbt.on) {
                const ConsoleGbt &g = q.gbt;
                setText(cc.rows[0].val, gbtState(g, q.connected));
                setColor(cc.rows[0].val, q.connected ? (g.emptyJob ? C_AMBER : C_MINT) : C_CRIT);
                fmtThousands(c, sizeof(c), g.height);
                setText(cc.rows[1].val, g.height ? c : "-");
                const bool tpl = g.height && !g.emptyJob;
                fmtThousands(c, sizeof(c), g.txCount);
                setText(cc.rows[2].val, tpl ? c : (g.emptyJob ? "reading..." : "-"));
                setColor(cc.rows[2].val, C_FG);
                if (tpl) fmtTemplateAge(b, sizeof(b), g); else snprintf(b, sizeof(b), "-");
                setText(cc.rows[4].val, b);
            }
        }
        if (d.dualPool) {
            if (d.can) snprintf(c, sizeof(c), "CAN");
            else if (d.eth) snprintf(c, sizeof(c), "LAN");
            else if (d.ip[0]) snprintf(c, sizeof(c), "Wi-Fi %d dBm", d.rssi);
            else snprintf(c, sizeof(c), "no network");
            snprintf(b, sizeof(b), "%s \xC2\xB7 %s \xC2\xB7 %s", c, d.ip[0] ? d.ip : "-", d.hostname[0] ? d.hostname : "-");
            setText(m_dualNet, b);
        }
    }

    // ---- power & cooling ----
    {
        snprintf(b, sizeof(b), "%.1f W", d.pin);
        setText(m_pwr[0].val, b);
        setTickBar(m_pwr[0].bar, permille(d.pin, 0, d.pinMax > 0 ? d.pinMax : 100), C_AMBER);
        snprintf(b, sizeof(b), "%.2f V", d.vin);
        setText(m_pwr[1].val, b);
        const bool vinOk = d.vin <= 0 || d.vinMin <= 0 || (d.vin >= d.vinMin && d.vin <= d.vinMax);
        setTickBar(m_pwr[1].bar, permille(d.vin, 0, d.vinMax > 0 ? d.vinMax * 1.1f : 14), vinOk ? C_MINT : C_CRIT);
        snprintf(b, sizeof(b), "%.2f A", d.iin);
        setText(m_pwr[2].val, b);
        setTickBar(m_pwr[2].bar, permille(d.iin, 0, d.iinMax > 0 ? d.iinMax : 10), C_AMBER);
        snprintf(b, sizeof(b), "%.0f mV", d.vcoreMv);
        setText(m_pwr[3].val, b);
        setTickBar(m_pwr[3].bar, permille(d.vcoreMv, 0, d.vcoreMaxMv > 0 ? d.vcoreMaxMv : 1400), C_AMBER,
                   d.vcoreSetMv > 0 ? permille(d.vcoreSetMv, 0, d.vcoreMaxMv > 0 ? d.vcoreMaxMv : 1400) : -1);
        for (int f = 0; f < 2; f++) {
            const bool has = f < d.numFans;
            if (has) snprintf(b, sizeof(b), "%d%% \xC2\xB7 %d", d.fanPct[f], d.fanRpm[f]);
            else snprintf(b, sizeof(b), "-");
            setText(m_pwr[4 + f].val, b);
            setTickBar(m_pwr[4 + f].bar, has ? d.fanPct[f] * 10 : 0, C_MINT);
        }
        // VR: the bar runs to the VR shutdown temperature; the mint tick is where the tuner stops
        snprintf(b, sizeof(b), "%.1f / %.0f\xC2\xB0", d.vrTemp, d.vrLimit);
        setText(m_pwr[6].val, d.vrTemp > 0 ? b : "-");
        setTickBar(m_pwr[6].bar, permille(d.vrTemp, 30, d.vrLimit),
                   d.vrTemp >= d.vrLimit - 3 ? C_CRIT : (d.vrTemp >= d.vrLimit - 8 ? C_WARN : C_AMBER),
                   d.tunerVrCap > 0 ? permille(d.tunerVrCap, 30, d.vrLimit) : -1);
        // regulator die sensor: informational (the regulator itself faults far higher)
        snprintf(b, sizeof(b), "%.1f \xC2\xB0" "C", d.vrTempInt);
        setText(m_pwr[7].val, d.vrTempInt > 0 ? b : "-");
        setTickBar(m_pwr[7].bar, permille(d.vrTempInt, 30, 100), C_MINT);
        // chips: the bar runs to the overheat shutdown; the mint tick is the tuner's chip limit
        snprintf(b, sizeof(b), "%.1f / %.0f\xC2\xB0%s", d.chipTemp, d.chipLimit, d.chipTempEstimated ? " est" : "");
        setText(m_pwr[8].val, d.chipTemp > 0 ? b : "-");
        setTickBar(m_pwr[8].bar, permille(d.chipTemp, 30, d.chipLimit),
                   d.chipTemp >= d.chipLimit - 3 ? C_CRIT : (d.chipTemp >= d.chipLimit - 8 ? C_WARN : C_AMBER),
                   d.tunerChipCap > 0 ? permille(d.tunerChipCap, 30, d.chipLimit) : -1);
    }

    // ---- bitcoin ----
    {
        if (d.blockHeight) fmtThousands(b, sizeof(b), d.blockHeight); else snprintf(b, sizeof(b), "-");
        setText(m_tip, b);
        if (d.netDiff > 0) { fmtSiUnit(b, sizeof(b), d.netDiff, ""); } else snprintf(b, sizeof(b), "-");
        setText(m_chain[0].val, b);
        if (d.netHashHs > 0) { fmtSiUnit(b, sizeof(b), d.netHashHs, "H/s"); } else snprintf(b, sizeof(b), "-");
        setText(m_chain[1].val, b);
        if (d.blocksToHalving) { fmtThousands(c, sizeof(c), d.blocksToHalving); snprintf(b, sizeof(b), "%s blk", c); } else snprintf(b, sizeof(b), "-");
        setText(m_chain[2].val, b);
        if (d.price) { fmtThousands(c, sizeof(c), d.price); snprintf(b, sizeof(b), "$%s", c); } else snprintf(b, sizeof(b), "-");
        setText(m_chain[3].val, b);

        const uint32_t fees[3] = {d.feeFast, d.feeMid, d.feeLow};
        for (int i = 0; i < 3; i++) {
            snprintf(b, sizeof(b), "%lu", (unsigned long) fees[i]);
            setText(m_fee[i], fees[i] ? b : "-");
            lv_obj_align(m_fee[i], LV_ALIGN_TOP_MID, 0, 2);
        }

        // solo odds from this miner's hashrate and the network difficulty
        const double H = (double) hr * 1e9;
        const double expSec = (d.netDiff > 0 && H > 0) ? d.netDiff * 4294967296.0 / H : 0;
        if (expSec > 0) {
            const double perDay = 86400.0 / expSec;
            fmtThousands(c, sizeof(c), (uint64_t) llround(1.0 / perDay));
            snprintf(b, sizeof(b), "1 in %s", c);
            setText(m_odds[0].val, b);
            fmtLongTime(b, sizeof(b), expSec);
            setText(m_odds[1].val, b);
            const double share = d.netHashHs > 0 ? H / d.netHashHs * 100.0 : 0;
            if (share > 0) {
                // 5.94e-07 -> 5.94e-7, as the web console writes it
                char e[24];
                snprintf(e, sizeof(e), "%.2e", share);
                char *x = strchr(e, 'e');
                if (x && (x[1] == '-' || x[1] == '+')) {
                    char *dgt = x + 2;
                    while (dgt[0] == '0' && dgt[1]) memmove(dgt, dgt + 1, strlen(dgt));
                    if (x[1] == '+') memmove(x + 1, x + 2, strlen(x + 1));
                }
                snprintf(b, sizeof(b), "%s %%", e);
            } else {
                snprintf(b, sizeof(b), "-");
            }
            setText(m_odds[2].val, b);
        } else {
            for (int i = 0; i < 3; i++) setText(m_odds[i].val, "-");
        }
    }
}
