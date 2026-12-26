/* purr_ui_widgets.c - see purr_ui_widgets.h (the UI core toolkit, plan1.md D19; was purr_w10m_widgets.c). */
#include "purr_ui_widgets.h"

#include "purr_ui_theme.h"
#include "purr_ui_fonts.h"
#include "purr_ui_metrics.h"

/* The grouped list (the iPod look inside apps, plan7.md "looks table"): a section heading (purr_ui_title) is a small capital label, and the rows and switches that follow it on the same
 * parent are gathered in one rounded white card with hairlines between them. Nothing in the callers changes: any other widget on that parent closes the card, and so does a
 * parent that has grown another child since. In the other looks none of this exists and every helper builds straight on the parent. */
static lv_obj_t *s_grp;                 /* the card being filled */
static lv_obj_t *s_grp_parent;
static lv_obj_t *s_label_parent;        /* a heading just made on this parent: the next row opens a card under it */

static void grp_close(lv_obj_t *parent)
{
    if (s_grp_parent == parent) {
        s_grp = NULL;
        s_grp_parent = NULL;
    }
    if (s_label_parent == parent) {
        s_label_parent = NULL;
    }
}

/* Where a row goes: the card, or the parent itself. *in_card says which; *first is set for the first row of a card. */
static lv_obj_t *grp_for(lv_obj_t *parent, int *in_card, int *first)
{
    *in_card = 0;
    *first = 0;
    if (!purr_theme_wheel_look()) {
        return parent;
    }
    uint32_t n = lv_obj_get_child_count(parent);
    lv_obj_t *last = n > 0 ? lv_obj_get_child(parent, (int32_t)n - 1) : NULL;
    if (s_grp != NULL && s_grp_parent == parent && last == s_grp) {
        *in_card = 1;
        return s_grp;
    }
    if (s_label_parent == parent && last != NULL) {
        lv_obj_t *card = lv_obj_create(parent);
        lv_obj_remove_style_all(card);
        lv_obj_set_width(card, LV_PCT(100));
        lv_obj_set_height(card, LV_SIZE_CONTENT);
        lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_bg_color(card, lv_color_white(), 0);
        lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(card, PURR_PX(8), 0);
        lv_obj_set_style_border_width(card, PURR_PX(1), 0);
        lv_obj_set_style_border_color(card, lv_color_hex(0xB6BCC6), 0);
        lv_obj_set_style_clip_corner(card, true, 0);
        lv_obj_set_style_pad_all(card, 0, 0);
        lv_obj_set_style_pad_row(card, 0, 0);
        s_grp = card;
        s_grp_parent = parent;
        s_label_parent = NULL;
        *in_card = 1;
        *first = 1;
        return card;
    }
    return parent;                      /* a row on its own: white, edge to edge */
}

/* The look of a row in the iPod look: inside a card a hairline above every row but the first; on its own a white bar with a hairline below. */
static void grp_row_look(lv_obj_t *row, int in_card, int first)
{
    if (!purr_theme_wheel_look()) {
        return;
    }
    if (in_card) {
        if (!first) {
            lv_obj_set_style_border_side(row, LV_BORDER_SIDE_TOP, 0);
            lv_obj_set_style_border_width(row, PURR_PX(1), 0);
            lv_obj_set_style_border_color(row, lv_color_hex(0xDCDFE4), 0);
        }
    } else {
        lv_obj_set_style_bg_color(row, lv_color_white(), 0);
        lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
        purr_theme_row_divider(row);
    }
}

lv_obj_t *purr_ui_text(lv_obj_t *parent, const char *text)
{
    grp_close(parent);
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, purr_theme_wheel_look() ? IPOD_F_ROW : PURR_FONT(14), 0);
    purr_theme_apply(l, PURR_TH_TEXT);
    return l;
}

lv_obj_t *purr_ui_dim(lv_obj_t *parent, const char *text)
{
    grp_close(parent);
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, LV_PCT(100));
    lv_obj_set_style_text_font(l, purr_theme_wheel_look() ? IPOD_F_BODY : PURR_FONT(12), 0);
    purr_theme_apply(l, PURR_TH_DIM);
    return l;
}

lv_obj_t *purr_ui_title(lv_obj_t *parent, const char *text)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, PURR_FONT(16), 0);
    grp_close(parent);
    if (purr_theme_wheel_look()) {                      /* the iPod look: a small capital label above a card (the rows that follow) */
        char up[96];
        size_t i = 0;
        for (; text[i] != '\0' && i + 1 < sizeof(up); i++) {
            up[i] = (char)((text[i] >= 'a' && text[i] <= 'z') ? text[i] - 32 : text[i]);
        }
        up[i] = '\0';
        lv_label_set_text(l, up);
        lv_obj_set_style_text_font(l, IPOD_F_TITLE, 0);
        lv_obj_set_width(l, LV_PCT(100));
        lv_obj_set_style_text_color(l, lv_color_hex(0x6B727C), 0);
        lv_obj_set_style_pad_left(l, PURR_PX(10), 0);
        lv_obj_set_style_pad_top(l, PURR_PX(8), 0);
        lv_obj_set_style_pad_bottom(l, PURR_PX(3), 0);
        s_label_parent = parent;
        return l;
    }
    if (purr_theme_type_look()) {                       /* ink, spaced, with a short rule in the accent under it (the accent as text may not read on paper) */
        purr_theme_apply(l, PURR_TH_TEXT);
        lv_obj_set_style_text_letter_space(l, PURR_PX(2), 0);
        lv_obj_set_style_border_side(l, LV_BORDER_SIDE_BOTTOM, 0);
        lv_obj_set_style_border_width(l, PURR_PX(3), 0);
        lv_obj_set_style_border_color(l, purr_theme_accent_color(), 0);
        lv_obj_set_style_pad_bottom(l, PURR_PX(2), 0);
        return l;
    }
    purr_theme_apply(l, PURR_TH_ACCENT_TEXT);
    return l;
}

void purr_ui_space(lv_obj_t *parent, int h)
{
    grp_close(parent);
    lv_obj_t *s = lv_obj_create(parent);
    lv_obj_remove_style_all(s);
    lv_obj_set_size(s, PURR_PX(1), h);
}

lv_obj_t *purr_ui_switch(lv_obj_t *parent, const char *text, int on, lv_event_cb_t cb)
{
    int wheel = purr_theme_wheel_look(), in_card, first;
    lv_obj_t *cont = grp_for(parent, &in_card, &first);
    lv_obj_t *row = lv_obj_create(cont);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), wheel ? PURR_PX(32) : (purr_theme_type_look() ? PURR_PX(36) : PURR_PX(30)));
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    if (wheel) {
        grp_row_look(row, in_card, first);
    } else {
        purr_theme_row_divider(row);
    }
    lv_obj_t *l = purr_ui_text(row, text);
    lv_obj_align(l, LV_ALIGN_LEFT_MID, wheel ? PURR_PX(10) : 0, 0);
    lv_obj_t *sw = lv_switch_create(row);
    lv_obj_set_size(sw, PURR_PX(44), PURR_PX(22));
    lv_obj_align(sw, LV_ALIGN_RIGHT_MID, wheel ? PURR_PX(-10) : 0, 0);
    if (on) {
        lv_obj_add_state(sw, LV_STATE_CHECKED);
    }
    lv_obj_add_event_cb(sw, cb, LV_EVENT_VALUE_CHANGED, NULL);
    return sw;
}

lv_obj_t *purr_ui_slider(lv_obj_t *parent, int value, int min, int max, lv_event_code_t when, lv_event_cb_t cb)
{
    grp_close(parent);
    lv_obj_t *sl = lv_slider_create(parent);
    lv_obj_set_width(sl, LV_PCT(92));
    lv_obj_set_height(sl, PURR_PX(8));
    lv_slider_set_range(sl, min, max);
    lv_slider_set_value(sl, value, LV_ANIM_OFF);
    lv_obj_add_event_cb(sl, cb, when, NULL);
    lv_obj_set_ext_click_area(sl, PURR_PX(8));
    return sl;
}

/* An open list is on the screen layer, so LVGL does not know the navigation bar covers the bottom of it: when it would run under the bar,
 * put it above the box if that fits, otherwise slide it up until its last row is visible. */
static void dropdown_fit_cb(lv_event_t *e)
{
    lv_obj_t *dd = lv_event_get_target(e);
    lv_obj_t *list = lv_dropdown_get_list(dd);
    if (!list) {
        return;
    }
    lv_obj_update_layout(list);
    lv_area_t a, b;
    lv_obj_get_coords(list, &a);
    lv_obj_get_coords(dd, &b);
    int32_t limit = lv_display_get_vertical_resolution(NULL) - (int32_t)purr_theme_nav_h();
    int32_t h = a.y2 - a.y1 + 1;
    if (a.y2 <= limit) {
        return;
    }
    int32_t top = b.y1 - h;
    if (top < (int32_t)purr_theme_status_h()) {
        top = limit - h;
        if (top < (int32_t)purr_theme_status_h()) {
            top = purr_theme_status_h();
        }
    }
    lv_obj_set_y(list, top);
}

lv_obj_t *purr_ui_dropdown(lv_obj_t *parent, const char *options, int selected, int width, lv_event_cb_t cb)
{
    grp_close(parent);
    lv_obj_t *dd = lv_dropdown_create(parent);
    lv_dropdown_set_options(dd, options);
    lv_dropdown_set_selected(dd, (uint32_t)selected);
    lv_obj_set_width(dd, width);
    lv_obj_set_style_text_font(dd, purr_theme_wheel_look() ? IPOD_F_BODY : PURR_FONT(14), 0);
    lv_obj_add_event_cb(dd, cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(dd, dropdown_fit_cb, LV_EVENT_READY, NULL);
    return dd;
}

static lv_obj_t *s_last_button;

static void last_button_cb(lv_event_t *e)
{
    lv_obj_t *b = lv_event_get_target(e);
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_DELETE) {
        if (s_last_button == b) {
            s_last_button = NULL;
        }
    } else if (code == LV_EVENT_PRESSED || code == LV_EVENT_CLICKED) {      /* used, not merely drawn or laid out */
        s_last_button = b;
    }
}

lv_obj_t *purr_ui_last_button(void)
{
    return s_last_button;
}

lv_obj_t *purr_ui_button(lv_obj_t *parent, const char *text, lv_event_cb_t cb, void *ud)
{
    grp_close(parent);
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_add_event_cb(b, last_button_cb, LV_EVENT_ALL, NULL);               /* so an error can be shown right under the button that failed */
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, purr_theme_wheel_look() ? IPOD_F_ROW : PURR_FONT(14), 0);
    lv_obj_center(l);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    return b;
}

void purr_ui_button_text(lv_obj_t *b, const char *text)
{
    lv_label_set_text(lv_obj_get_child(b, 0), text);
}

/* A one-line text box on the hardware keyboard; every box on a page joins the page's keypad group. */
lv_obj_t *purr_ui_input(lv_obj_t *parent, lv_group_t *group, const char *placeholder, int secret)
{
    grp_close(parent);
    lv_obj_t *ta = lv_textarea_create(parent);
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_placeholder_text(ta, placeholder);
    lv_textarea_set_password_mode(ta, secret != 0);
    lv_obj_set_width(ta, LV_PCT(100));
    lv_obj_set_style_text_font(ta, purr_theme_wheel_look() ? IPOD_F_BODY : PURR_FONT(14), 0);
    if (group != NULL) {
        lv_group_add_obj(group, ta);
    }
    return ta;
}

/* A tappable row: title over a dim line, optional right-hand text. */
lv_obj_t *purr_ui_row(lv_obj_t *parent, const char *title, const char *sub, int enabled, lv_event_cb_t cb, void *ud)
{
    int wheel = purr_theme_wheel_look(), in_card, first;
    lv_obj_t *cont = grp_for(parent, &in_card, &first);
    lv_obj_t *row = lv_obj_create(cont);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), PURR_PX(38));
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(row, LV_OBJ_FLAG_EVENT_BUBBLE);
    if (cb != NULL && enabled) {
        lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
        purr_theme_apply(row, PURR_TH_ROW_PRESSED);
        lv_obj_add_event_cb(row, cb, LV_EVENT_CLICKED, ud);
    }
    lv_obj_set_style_opa(row, enabled ? LV_OPA_COVER : LV_OPA_40, 0);
    int type = purr_theme_type_look() && !wheel;
    if (wheel) {                                        /* the iPod look: 32 px for a name, 44 with a second line; a grey chevron on a row that opens something */
        lv_obj_set_height(row, sub != NULL ? PURR_PX(44) : PURR_PX(32));
        grp_row_look(row, in_card, first);
    }
    if (type) {                                         /* the Type layout: taller, the title larger, a hairline under it and a chevron when it opens something */
        lv_obj_set_height(row, PURR_PX(46));
        purr_theme_row_divider(row);
    }
    lv_obj_t *t = purr_ui_text(row, title);
    if (type) {
        lv_obj_set_style_text_font(t, PURR_FONT(16), 0);
    }
    lv_obj_align(t, LV_ALIGN_LEFT_MID, wheel ? PURR_PX(10) : (type ? PURR_PX(6) : PURR_PX(2)), sub ? (wheel ? PURR_PX(-9) : (type ? PURR_PX(-9) : PURR_PX(-8))) : 0);
    if (sub != NULL) {
        lv_obj_t *d = lv_label_create(row);
        lv_label_set_text(d, sub);
        const lv_font_t *sub_font = wheel ? IPOD_F_VAL : PURR_FONT(12);
        lv_obj_set_style_text_font(d, sub_font, 0);
        lv_label_set_long_mode(d, LV_LABEL_LONG_DOT);       /* one line, cut with dots: the row has one height, and a second line would run over the title */
        lv_obj_set_size(d, LV_PCT(90), lv_font_get_line_height(sub_font));
        purr_theme_apply(d, PURR_TH_DIM);
        lv_obj_align(d, LV_ALIGN_LEFT_MID, wheel ? PURR_PX(10) : (type ? PURR_PX(6) : PURR_PX(2)), wheel ? PURR_PX(10) : (type ? PURR_PX(10) : PURR_PX(9)));
    }
    if ((type || (wheel && in_card)) && cb != NULL && enabled) {
        lv_obj_t *c = lv_label_create(row);
        lv_label_set_text(c, LV_SYMBOL_RIGHT);
        lv_obj_set_style_text_font(c, PURR_FONT(14), 0);
        if (wheel) {
            lv_obj_set_style_text_color(c, lv_color_hex(0x8A919C), 0);
        }
        lv_obj_align(c, LV_ALIGN_RIGHT_MID, wheel ? PURR_PX(-10) : PURR_PX(-6), 0);
    }
    return row;
}

/* A full-screen page: a title (with a back arrow when `back` is given, and an optional word at the right), a blue rule, then a column that scrolls.
 * Returns the column; its parent is the page, which covers what is beneath it and takes its touches. */
lv_obj_t *purr_ui_page(lv_obj_t *parent, const char *title, const char *right, lv_obj_t **right_out, lv_event_cb_t back)
{
    lv_obj_t *root = lv_obj_create(parent);
    lv_obj_remove_style_all(root);
    purr_theme_apply(root, PURR_TH_SHEET);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    lv_obj_set_size(root, LV_PCT(100), LV_PCT(100));
    lv_obj_remove_flag(root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(root, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);

    lv_obj_t *head = lv_obj_create(root);
    lv_obj_remove_style_all(head);
    lv_obj_remove_flag(head, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(head, LV_PCT(100), PURR_PX(32));
    int x = PURR_PX(10);
    if (back != NULL) {
        lv_obj_add_flag(head, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(head, back, LV_EVENT_CLICKED, NULL);
        lv_obj_t *arrow = lv_label_create(head);
        lv_label_set_text(arrow, LV_SYMBOL_LEFT);
        purr_theme_apply(arrow, PURR_TH_TEXT);
        lv_obj_align(arrow, LV_ALIGN_LEFT_MID, PURR_PX(8), 0);
        x = PURR_PX(28);
    }
    lv_obj_t *t = lv_label_create(head);
    lv_obj_set_style_text_font(t, PURR_FONT(16), 0);
    purr_theme_apply(t, PURR_TH_TEXT);
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_obj_set_size(t, LV_PCT(70), PURR_FONT(16)->line_height);
    lv_label_set_text(t, title);
    lv_obj_align(t, LV_ALIGN_LEFT_MID, x, 0);
    if (right != NULL) {
        lv_obj_t *r = lv_label_create(head);
        lv_obj_set_style_text_font(r, PURR_FONT(16), 0);
        purr_theme_apply(r, PURR_TH_TEXT);
        lv_label_set_text(r, right);
        lv_obj_align(r, LV_ALIGN_RIGHT_MID, PURR_PX(-8), 0);
        if (right_out != NULL) {
            *right_out = r;
        }
    }
    lv_obj_t *rule = lv_obj_create(root);
    lv_obj_remove_style_all(rule);
    lv_obj_set_size(rule, LV_PCT(100), PURR_PX(2));
    lv_obj_set_style_bg_color(rule, purr_theme_accent_color(), 0);
    lv_obj_set_style_bg_opa(rule, LV_OPA_COVER, 0);

    lv_obj_t *body = lv_obj_create(root);
    lv_obj_remove_style_all(body);
    lv_obj_set_width(body, LV_PCT(100));
    lv_obj_set_flex_grow(body, 1);
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(body, PURR_PX(8), 0);
    lv_obj_set_style_pad_top(body, PURR_PX(2), 0);
    lv_obj_set_style_pad_bottom(body, PURR_PX(6), 0);
    lv_obj_set_style_pad_row(body, PURR_PX(4), 0);
    lv_obj_set_scroll_dir(body, LV_DIR_VER);
    return body;
}
