/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* The chat: your words on the right in the accent colour, the persona's on the left on the surface,
 * notes (an error, a hint) in between without a bubble. Text wraps at words; a word longer than the
 * bubble (a link) is broken between characters. Each message keeps its wrapped lines for the width
 * it was last drawn at, so an answer streaming in measures only itself again, not the whole chat.
 * The wheel scrolls; while you're at the bottom it stays there as text comes, scrolled up it stays
 * where you are. Right-click a message: Copy. The persona's answers in markdown (md.c); yours and
 * notes as they are. An answer's thinking sits in a fold at its top, dim: open while the model
 * thinks, shut once the answer begins, a click opens or shuts it. Only shown: not copied, not sent.
 * A long chat's summary ("So far", longchat.c) is a box at the top, with a line where it ends. */
#define _GNU_SOURCE
#include "chat.h"
#include "md.h"
#include "persona.h"
#include <stdlib.h>
#include <string.h>

/* wrapped lines of a text: where each begins, how long it is */
typedef struct {
    int *start, *count, n, cap;
    int wrap_w;                     /* the width they are for; -1 = measure again */
    int w;                          /* the widest */
} Lines;

typedef struct {
    int who;
    char *text;
    size_t len, cap;
    int wrap_w;                     /* the width it's laid out for; -1 = measure again */
    Lines ln;                       /* yours and notes: the text's lines */
    int text_w;                     /* the widest line (the bubble's width) */
    char *think;                    /* an answer's thinking, NULL none */
    size_t think_len, think_cap;
    int think_open;                 /* its fold open */
    Lines tl;                       /* its lines (while open) */
    int think_hw;                   /* the fold's line: its width */
    SxImage *im;                    /* a picture: as shown (loaded the first time it's drawn) */
    int marks;                      /* 👍 👎 ★ done on it (1 << CHAT_A_UP …) */
    int im_box;                     /* the size it was loaded for */
    MdLayout md;                    /* an answer: laid out as markdown (for wrap_w) */
    char *pic;                      /* yours: a picture that goes with it (its name in the chat's folder) */
    SxImage *pim;                   /* …as shown (small) */
} Msg;

typedef struct {
    SxWidget base;
    Msg *m;
    int n, cap;
    int offset;                     /* pixels scrolled from the top */
    int stick;                      /* at the bottom: stays there as text comes */
    char *empty;
    int menu_msg;
    char dir[1024];                 /* where pictures' names are from (the persona's folder) */
    SxImage *edit_icon;             /* the icon at a picture's corner */
    SxImage *act_icon[CHAT_N_ACTIONS];  /* the icons under messages */
    int listen;                     /* answers get 🔊 */
    void (*on_remember)(SxWidget *w, int i, int which, void *data);
    void *remember_data;
    int remember_first;             /* the menu's first Remember item */
    int hover_msg;                  /* the message under the mouse, -1 none */
    void (*on_action)(SxWidget *w, int i, int action, void *data);
    int copy_only;                  /* chat_copy_only: under each message only Copy */
    void *action_data;
    void (*on_picture)(SxWidget *w, const char *picture, void *data);
    void *picture_data;
    MdFonts md_fonts;
    /* a long chat's summary (longchat.c), and its "So far" box at the top while it's valid */
    char *sum;
    int sum_covered, sum_edited;
    char sum_digest[17];
    int sofar;                      /* shown */
    char sofar_name[128];
    MdLayout sofar_md;
    int sofar_room;                 /* the width it's laid out for; -1 again */
    int link_top, edit_x0, edit_x1, drop_x0, drop_x1;   /* where its edit · drop were drawn */
} Chat;

/* ---- sizes ---- */
static int pad(SxApp *a) { return sx_px(a, a->theme.padding > 0 ? a->theme.padding : 8); }
static int gap(SxApp *a) { return sx_px(a, 10); }
static int bubble_room(Chat *c) { return c->base.w * 3 / 4 - 2 * pad(c->base.win->app); }

static int utf8_next(const char *s, int i, int len)
{
    i++;
    while (i < len && ((unsigned char) s[i] & 0xC0) == 0x80)
        i++;
    return i;
}

static void add_line(Lines *m, int start, int count)
{
    if (m->n == m->cap) {
        int cap = m->cap ? m->cap * 2 : 8;
        int *s = realloc(m->start, sizeof *s * (size_t) cap), *c;
        if (!s)
            return;
        m->start = s;
        if (!(c = realloc(m->count, sizeof *c * (size_t) cap)))
            return;
        m->count = c;
        m->cap = cap;
    }
    m->start[m->n] = start;
    m->count[m->n++] = count;
}

static void lines_free(Lines *l)
{
    free(l->start);
    free(l->count);
    *l = (Lines) { .wrap_w = -1 };
}

/* a text's lines at width room: at a newline, before a word that doesn't fit; a word longer
 * than the whole room is cut where it reaches the edge */
static void wrap(SxApp *a, XftFont *f, const char *t, int len, Lines *m, int room)
{
    if (m->wrap_w == room)
        return;
    m->wrap_w = room;
    m->n = 0;
    m->w = 0;
    if (!t)
        t = "";
    int s = 0;
    while (s <= len) {
        int end = s, fit = -1;
        while (end < len && t[end] != '\n') {
            int we = end;
            while (we < len && t[we] == ' ')
                we++;
            while (we < len && t[we] != ' ' && t[we] != '\n')
                we++;
            if (sx_text_measure(a, f, t + s, we - s) > room) {
                if (fit >= 0)
                    break;
                /* one word wider than the room: as many characters as fit */
                int k = s, last = s;
                while (k < we) {
                    int nk = utf8_next(t, k, len);
                    if (sx_text_measure(a, f, t + s, nk - s) > room && last > s)
                        break;
                    last = k = nk;
                }
                end = last;
                fit = end;
                break;
            }
            fit = end = we;
        }
        int w = sx_text_measure(a, f, t + s, end - s);
        if (w > m->w)
            m->w = w;
        add_line(m, s, end - s);
        if (end >= len)
            break;
        s = end;
        while (s < len && t[s] == ' ')
            s++;
        if (s >= len)                   /* only spaces after it (a word streaming in): no empty line */
            break;
        if (t[s] == '\n')
            s++;
        else if (s == end && fit < 0)   /* nothing fitted and nothing skipped: never stand still */
            s = utf8_next(t, s, len);
    }
}

static int is_note(const Msg *m) { return m->who == CHAT_NOTE || m->who == CHAT_INFO; }

/* a picture's file: its name is from the chat's folder */
static void picture_path(Chat *c, const Msg *m, char *out, size_t n)
{
    if (m->text && m->text[0] == '/')
        snprintf(out, n, "%s", m->text);
    else
        snprintf(out, n, "%s/%s", c->dir, m->text ? m->text : "");
}

/* the room a picture has: the chat's width, its height */
static void picture_room(Chat *c, int *mw, int *mh)
{
    SxApp *a = c->base.win->app;
    *mw = c->base.w - 2 * pad(a) - sx_px(a, 8);
    *mh = c->base.h - 2 * gap(a);
    if (*mw < sx_px(a, 80))
        *mw = sx_px(a, 80);
    if (*mh < sx_px(a, 80))
        *mh = sx_px(a, 80);
}

/* a picture, loaded (again when the chat got much bigger) */
static void picture_load(Chat *c, Msg *m)
{
    if (m->who != CHAT_PICTURE)
        return;
    int mw, mh;
    picture_room(c, &mw, &mh);
    int box = mw > mh ? mw : mh;
    if (m->im && box <= m->im_box * 5 / 4)
        return;
    if (m->im)
        sx_image_free(m->im);
    char path[1400];
    picture_path(c, m, path, sizeof path);
    m->im = sx_pic_load(c->base.win->app, path, box);
    m->im_box = box;
}

/* as big as the chat lets it be: its whole width, or its whole height when it's tall */
static void picture_size(Chat *c, Msg *m, int *w, int *h)
{
    SxApp *a = c->base.win->app;
    picture_load(c, m);
    if (!m->im || m->im->w < 1 || m->im->h < 1) {
        *w = sx_px(a, 160);
        *h = sx_font_height(a->font_small);
        return;
    }
    int mw, mh;
    picture_room(c, &mw, &mh);
    int iw = mw, ih = (int) ((long) m->im->h * mw / m->im->w);
    if (ih > mh) {
        ih = mh;
        iw = (int) ((long) m->im->w * mh / m->im->h);
    }
    *w = iw;
    *h = ih;
}

static int icon_box(Chat *c) { return sx_px(c->base.win->app, 40); }

/* an answer's thinking: the fold's line ("▸ Thinking"), and its words below while open */
static void think_label(const Msg *m, char *out, size_t n)
{
    snprintf(out, n, "%s %s", m->think_open ? "▾" : "▸", _("Thinking"));
}

static int think_line_h(SxApp *a) { return sx_font_height(a->font_small) + sx_px(a, 4); }

/* how tall the fold is (0: no thinking); its lines wrapped, its line measured */
static int think_height(Chat *c, Msg *m)
{
    if (!m->think_len)
        return 0;
    SxApp *a = c->base.win->app;
    char label[80];
    think_label(m, label, sizeof label);
    m->think_hw = sx_text_width(a, a->font_small, label);
    int h = think_line_h(a);
    if (m->think_open) {
        wrap(a, a->font_small, m->think, (int) m->think_len, &m->tl, bubble_room(c));
        h += m->tl.n * sx_font_height(a->font_small) + sx_px(a, 8);
    }
    return h;
}

/* a picture of yours with your message: small, in your bubble */
static void your_picture_size(Chat *c, Msg *m, int *w, int *h)
{
    SxApp *a = c->base.win->app;
    int box = sx_px(a, 220);
    if (!m->pim) {
        char path[1400];
        snprintf(path, sizeof path, "%s/%s", c->dir, m->pic);
        m->pim = sx_pic_load(a, path, box);
    }
    if (!m->pim || m->pim->w < 1 || m->pim->h < 1) {
        *w = box / 2;
        *h = sx_font_height(a->font_small);
        return;
    }
    if (m->pim->w >= m->pim->h) {
        *w = box;
        *h = (int) ((long) m->pim->h * box / m->pim->w);
    } else {
        *h = box;
        *w = (int) ((long) m->pim->w * box / m->pim->h);
    }
}

/* how tall a message is, its bubble included */
static int msg_height(Chat *c, Msg *m)
{
    SxApp *a = c->base.win->app;
    if (m->who == CHAT_PICTURE) {
        int w, h;
        picture_size(c, m, &w, &h);
        return h;
    }
    if (m->who == CHAT_MODEL) {     /* markdown, under its thinking's fold */
        int room = bubble_room(c);
        if (m->wrap_w != room) {
            md_layout(a, &c->md_fonts, m->text ? m->text : "", (int) m->len, room, &m->md);
            m->wrap_w = room;
        }
        int th = think_height(c, m), tw = m->md.w;
        if (th && m->think_hw > tw)
            tw = m->think_hw;
        if (th && m->think_open && m->tl.w > tw)
            tw = m->tl.w;
        m->text_w = tw;
        return th + m->md.h + 2 * pad(a);
    }
    XftFont *f = is_note(m) ? a->font_small : a->font;
    wrap(a, f, m->text, (int) m->len, &m->ln, is_note(m) ? c->base.w - 2 * pad(a) : bubble_room(c));
    m->text_w = m->ln.w;
    int lines = m->ln.n ? m->ln.n : 1, ph = 0;
    if (m->pic) {                   /* yours with a picture: it above the words */
        int pw;
        your_picture_size(c, m, &pw, &ph);
        if (pw > m->text_w)
            m->text_w = pw;
        if (!m->len)
            lines = 0;
        else
            ph += sx_px(a, 6);
    }
    return ph + lines * sx_font_height(f) + (is_note(m) ? 0 : 2 * pad(a));
}

/* the icons under a message: their size, and which (yours / an answer) */
static int act_size(SxApp *a) { return sx_px(a, 30); }
static int acts_of(const Chat *c, const Msg *m, int *out)
{
    static const int YOU[] = { CHAT_A_COPY, CHAT_A_EDIT, CHAT_A_DELETE },
                     MODEL[] = { CHAT_A_COPY, CHAT_A_EDIT, CHAT_A_AGAIN, CHAT_A_UP, CHAT_A_DOWN, CHAT_A_STAR,
                                 CHAT_A_LISTEN };
    if (c->copy_only) {
        if ((m->who == CHAT_YOU || m->who == CHAT_MODEL) && m->len) {
            out[0] = CHAT_A_COPY;
            return 1;
        }
        return 0;
    }
    if (m->who == CHAT_YOU) {
        memcpy(out, YOU, sizeof YOU);
        /* the last one, nobody answered it (stopped, or the answer failed): answer it */
        int k = (int) (m - c->m) + 1;
        while (k < c->n && (c->m[k].who == CHAT_NOTE || c->m[k].who == CHAT_INFO))
            k++;
        if (k >= c->n) {
            out[3] = CHAT_A_AGAIN;
            return 4;
        }
        return 3;
    }
    if (m->who == CHAT_MODEL && !m->len && m->think_len) {     /* only thinking: answer again */
        out[0] = CHAT_A_AGAIN;
        return 1;
    }
    if (m->who == CHAT_MODEL && m->len) {
        memcpy(out, MODEL, sizeof MODEL);
        int k = 6 + (c->listen != 0);
        return k;
    }
    return 0;
}

/* a message with its icon row */
static int full_height(Chat *c, Msg *m)
{
    int acts[CHAT_N_ACTIONS];
    return msg_height(c, m) + (acts_of(c, m, acts) ? act_size(c->base.win->app) : 0);
}

/* ---- "So far": the summary's box at the top, a line where what it covers ends ---- */
static int saved_msg(const Msg *m)
{
    return (m->who == CHAT_YOU || m->who == CHAT_MODEL || m->who == CHAT_PICTURE) && m->len;
}

/* the message the summary's line goes above (-1 none) */
static int divider_at(Chat *c)
{
    if (!c->sofar)
        return -1;
    for (int i = 0, n = c->sum_covered; i < c->n; i++)
        if (saved_msg(&c->m[i]) && n-- == 0)
            return i;
    return -1;
}

static int sofar_height(Chat *c)
{
    if (!c->sofar || !c->sum)
        return 0;
    SxApp *a = c->base.win->app;
    int p = pad(a), room = c->base.w - 4 * p;
    if (c->sofar_room != room) {
        md_layout(a, &c->md_fonts, c->sum, (int) strlen(c->sum), room, &c->sofar_md);
        c->sofar_room = room;
    }
    return 2 * p + sx_font_height(a->font_bold) + sx_px(a, 4) + c->sofar_md.h + sx_px(a, 4) +
           sx_font_height(a->font_small);
}

static int divider_h(SxApp *a) { return sx_font_height(a->font_small); }

/* what comes before message i: the box (before the first), the line (before the first after it) */
static int extra_before(Chat *c, int i)
{
    SxApp *a = c->base.win->app;
    int h = 0;
    if (i == 0 && c->sofar)
        h += sofar_height(c) + gap(a);
    if (c->sofar && i == divider_at(c))
        h += divider_h(a) + gap(a);
    return h;
}

static int content_height(Chat *c)
{
    int h = gap(c->base.win->app);
    for (int i = 0; i < c->n; i++)
        h += extra_before(c, i) + full_height(c, &c->m[i]) + gap(c->base.win->app);
    return h;
}

static void sofar_paint(Chat *c, SxCanvas *cv, int y)
{
    SxWidget *w = &c->base;
    SxApp *a = w->win->app;
    SxTheme *t = &a->theme;
    int p = pad(a), bw = w->w - 2 * p, bh = sofar_height(c);
    XftColor soft;
    sx_color_mix(a, &t->bg, &t->accent, 15, &soft);
    sx_rrect(cv, &soft, w->x + p, y, bw, bh, sx_px(a, t->radius > 0 ? t->radius : 6));
    XftColorFree(a->dpy, a->visual, a->cmap, &soft);
    int x = w->x + 2 * p, ty = y + p, hb = sx_font_height(a->font_bold);
    const char *head = _("So far");
    sx_text(cv, a->font_bold, &t->fg, x, ty, head);
    char what[400];
    /* TRANSLATORS: the persona; how many messages the summary covers */
    snprintf(what, sizeof what, _(" — what %s knows of the first %d messages%s"), c->sofar_name, c->sum_covered,
             c->sum_edited ? _(" (edited by you)") : "");
    sx_text(cv, a->font_small, &t->dim, x + sx_text_width(a, a->font_bold, head),
            ty + (hb - sx_font_height(a->font_small)), what);
    ty += hb + sx_px(a, 4);
    md_paint(cv, a, &c->md_fonts, &c->sofar_md, x, ty, bw - 2 * p, &t->fg);
    ty += c->sofar_md.h + sx_px(a, 4);
    const char *e = _("edit"), *d = _("drop"), *dot = " · ";
    int ew = sx_text_width(a, a->font_small, e), dw = sx_text_width(a, a->font_small, dot);
    sx_text(cv, a->font_small, &t->accent, x, ty, e);
    sx_text(cv, a->font_small, &t->dim, x + ew, ty, dot);
    sx_text(cv, a->font_small, &t->accent, x + ew + dw, ty, d);
    c->link_top = ty - w->y;
    c->edit_x0 = x - w->x;
    c->edit_x1 = c->edit_x0 + ew;
    c->drop_x0 = c->edit_x1 + dw;
    c->drop_x1 = c->drop_x0 + sx_text_width(a, a->font_small, d);
}

static void divider_paint(Chat *c, SxCanvas *cv, int y)
{
    SxWidget *w = &c->base;
    SxApp *a = w->win->app;
    char line[300];
    snprintf(line, sizeof line, _("— above this line %s sees only the summary —"), c->sofar_name);
    int tw = sx_text_width(a, a->font_small, line);
    sx_text(cv, a->font_small, &a->theme.dim, w->x + (w->w - tw) / 2, y, line);
}

static void clamp(Chat *c)
{
    int most = content_height(c) - c->base.h;
    if (most < 0)
        most = 0;
    if (c->stick || c->offset > most)
        c->offset = most;
    if (c->offset < 0)
        c->offset = 0;
    c->stick = c->offset >= most;
}

/* ---- drawing ---- */
static void chat_paint(SxWidget *w, SxCanvas *cv)
{
    Chat *c = (Chat *) w;
    SxApp *a = w->win->app;
    SxTheme *t = &a->theme;
    sx_canvas_clip(cv, w->x, w->y, w->w, w->h);
    sx_fill(cv, &t->bg, w->x, w->y, w->w, w->h);
    if (!c->n && c->empty) {
        int tw = sx_text_width(a, a->font, c->empty);
        sx_text(cv, a->font, &t->dim, w->x + (w->w - tw) / 2, w->y + w->h / 2 - sx_font_height(a->font) / 2, c->empty);
    }
    clamp(c);
    int y = w->y + gap(a) - c->offset, p = pad(a), r = sx_px(a, t->radius > 0 ? t->radius : 6);
    for (int i = 0; i < c->n; i++) {
        Msg *m = &c->m[i];
        if (i == 0 && c->sofar) {
            sofar_paint(c, cv, y);
            y += sofar_height(c) + gap(a);
        }
        if (c->sofar && i == divider_at(c)) {
            divider_paint(c, cv, y);
            y += divider_h(a) + gap(a);
        }
        int h = msg_height(c, m);
        if (y + h >= w->y && y < w->y + w->h) {
            XftFont *f = is_note(m) ? a->font_small : a->font;
            int lh = sx_font_height(f);
            if (m->who == CHAT_PICTURE) {
                int pw, ph;
                picture_size(c, m, &pw, &ph);
                if (m->im) {
                    sx_image_draw(cv, m->im, w->x + p, y, pw, ph);
                    /* its corner: the icon that opens how it was made (to make it again) */
                    int ib = icon_box(c), ix = w->x + p + pw - ib - sx_px(a, 6), iy = y + sx_px(a, 6);
                    sx_rrect(cv, &t->surface, ix, iy, ib, ib, sx_px(a, 6));
                    if (!c->edit_icon)
                        c->edit_icon = sx_icon_load(a, "document-edit", sx_px(a, 24));
                    if (c->edit_icon)
                        sx_image_draw(cv, c->edit_icon, ix + (ib - sx_px(a, 24)) / 2, iy + (ib - sx_px(a, 24)) / 2,
                                      sx_px(a, 24), sx_px(a, 24));
                } else
                    sx_text(cv, a->font_small, &t->dim, w->x + p, y, _("(a picture that isn't there any more)"));
            } else if (is_note(m)) {
                for (int l = 0; l < m->ln.n; l++)
                    sx_text_draw(cv, f, m->who == CHAT_NOTE ? &t->danger : &t->dim, w->x + p, y + l * lh,
                                 m->text + m->ln.start[l], m->ln.count[l]);
            } else {
                int you = m->who == CHAT_YOU, bw = m->text_w + 2 * p;
                if (bw < lh + 2 * p)
                    bw = lh + 2 * p;
                int bx = you ? w->x + w->w - p - bw : w->x + p;
                sx_rrect(cv, you ? &t->accent : &t->surface, bx, y, bw, h, r);
                const XftColor *col = you ? &t->accent_text : &t->fg;
                if (!m->len && !m->think_len && !m->pic)         /* an answer that hasn't begun */
                    sx_text(cv, f, &t->dim, bx + p, y + p, "…");
                int th = m->who == CHAT_MODEL ? think_height(c, m) : 0;
                if (th) {                   /* its thinking: the fold, dim */
                    char label[80];
                    think_label(m, label, sizeof label);
                    sx_text(cv, a->font_small, &t->dim, bx + p, y + p, label);
                    int sl = sx_font_height(a->font_small), ty = y + p + think_line_h(a) + sx_px(a, 2);
                    for (int l = 0; m->think_open && l < m->tl.n; l++)
                        sx_text_draw(cv, a->font_small, &t->dim, bx + p, ty + l * sl, m->think + m->tl.start[l],
                                     m->tl.count[l]);
                }
                if (m->who == CHAT_MODEL)
                    md_paint(cv, a, &c->md_fonts, &m->md, bx + p, y + p + th, bw - 2 * p, col);
                else
                {
                    int ty = y + p;
                    if (m->pic) {           /* yours with a picture: it first */
                        int pw, ph;
                        your_picture_size(c, m, &pw, &ph);
                        if (m->pim)
                            sx_image_draw(cv, m->pim, bx + bw - p - pw, ty, pw, ph);
                        else
                            sx_text(cv, a->font_small, &t->accent_text, bx + p, ty, _("(a picture that isn't there any more)"));
                        ty += ph + sx_px(a, 6);
                    }
                    for (int l = 0; m->len && l < m->ln.n; l++)
                        sx_text_draw(cv, f, col, bx + p, ty + l * lh, m->text + m->ln.start[l], m->ln.count[l]);
                }
                /* under it its icons: clear while the mouse is on the message, quiet otherwise */
                int acts[CHAT_N_ACTIONS], na = acts_of(c, m, acts), as = act_size(a), isz = sx_px(a, 20);
                static const char *const NAMES[] = { "edit-copy", "document-edit", "edit-delete", "view-refresh",
                                                     "rating-up", "rating-down", "starred", "audio-volume-high" };
                int ax = you ? bx + bw - na * as : bx, lit = w->hover && i == c->hover_msg;
                for (int k = 0; k < na; k++) {
                    int act = acts[k];
                    if (!c->act_icon[act])
                        c->act_icon[act] = sx_icon_load(a, NAMES[act], isz);
                    int ix = ax + k * as, iy = y + h + sx_px(a, 3);
                    if (m->marks & (1 << act)) {    /* done: 👍 👎 ★ stay marked */
                        XftColor soft;
                        sx_color_mix(a, &t->bg, &t->accent, 35, &soft);
                        sx_rrect(cv, &soft, ix + sx_px(a, 2), iy, as - sx_px(a, 4), as - sx_px(a, 4), sx_px(a, 6));
                        XftColorFree(a->dpy, a->visual, a->cmap, &soft);
                    }
                    if (c->act_icon[act])
                        sx_image_draw_faded(cv, c->act_icon[act], ix + (as - isz) / 2, iy + (as - sx_px(a, 4) - isz) / 2,
                                            isz, isz, lit || (m->marks & (1 << act)) ? 100 : 30);
                }
            }
        }
        y += full_height(c, m) + gap(a);
    }
    int bx, by, bw2, bh;            /* a thin bar while there's more than fits */
    int total = content_height(c);
    if (total > w->h) {
        bh = w->h * w->h / total;
        if (bh < sx_px(a, 24))
            bh = sx_px(a, 24);
        by = w->y + (int) ((long long) (w->h - bh) * c->offset / (total - w->h));
        bw2 = sx_px(a, 4);
        bx = w->x + w->w - bw2 - sx_px(a, 2);
        sx_rrect(cv, &t->border, bx, by, bw2, bh, bw2 / 2);
    }
    sx_canvas_unclip(cv);
}

static int chat_scroll(SxWidget *w, int x, int y, int dir)
{
    (void) x;
    (void) y;
    Chat *c = (Chat *) w;
    int before = c->offset;
    c->stick = 0;
    c->offset += dir * sx_font_height(w->win->app->font) * 3;
    clamp(c);
    sx_widget_redraw(w);
    return c->offset != before;
}

/* ---- right click: Copy ---- */
static void copy_one(SxMenu *menu, int item, void *data)
{
    (void) menu;
    (void) item;
    Chat *c = data;
    if (c->menu_msg >= 0 && c->menu_msg < c->n && c->m[c->menu_msg].text)
        sx_clip_set(c->base.win->app, c->m[c->menu_msg].text, 0);
}

static void copy_picture(SxMenu *menu, int item, void *data)
{
    (void) menu;
    (void) item;
    Chat *c = data;
    if (c->menu_msg < 0 || c->menu_msg >= c->n || c->m[c->menu_msg].who != CHAT_PICTURE)
        return;
    char path[1400];
    picture_path(c, &c->m[c->menu_msg], path, sizeof path);
    sx_clip_set_image(c->base.win->app, path);
}

static void remember_item(SxMenu *menu, int item, void *data)
{
    (void) menu;
    Chat *c = data;
    if (c->on_remember && c->menu_msg >= 0 && c->menu_msg < c->n)
        c->on_remember(&c->base, c->menu_msg, item - c->remember_first, c->remember_data);
}

static void copy_all(SxMenu *menu, int item, void *data)
{
    (void) menu;
    (void) item;
    Chat *c = data;
    size_t n = 1;
    for (int i = 0; i < c->n; i++)
        n += c->m[i].len + 2;
    char *all = malloc(n), *p = all;
    if (!all)
        return;
    for (int i = 0; i < c->n; i++) {
        if (c->m[i].who == CHAT_NOTE || c->m[i].who == CHAT_INFO || !c->m[i].len)
            continue;
        if (p != all) {
            memcpy(p, "\n\n", 2);
            p += 2;
        }
        memcpy(p, c->m[i].text, c->m[i].len);
        p += c->m[i].len;
    }
    *p = 0;
    sx_clip_set(c->base.win->app, all, 0);
    free(all);
}

static void menu_free(SxMenu *m, void *data)
{
    (void) data;
    sx_menu_free(m);
}

static void chat_press(SxWidget *w, int x, int y, int button)
{
    Chat *c = (Chat *) w;
    if (button == 1 && c->n) {      /* a picture: open it in slynxview */
        SxApp *a = w->win->app;
        if (c->sofar && c->on_action && y >= c->link_top && y < c->link_top + sx_font_height(a->font_small)) {
            if (x >= c->edit_x0 && x < c->edit_x1) {        /* So far: edit · drop */
                c->on_action(w, -1, CHAT_A_EDIT, c->action_data);
                return;
            }
            if (x >= c->drop_x0 && x < c->drop_x1) {
                c->on_action(w, -1, CHAT_A_DELETE, c->action_data);
                return;
            }
        }
        int top = gap(a) - c->offset;
        for (int i = 0; i < c->n; i++) {
            top += extra_before(c, i);
            int h = msg_height(c, &c->m[i]);
            int acts[CHAT_N_ACTIONS], na = acts_of(c, &c->m[i], acts), as = act_size(a);
            if (na && y >= top + h && y < top + h + as && c->on_action) {     /* an icon under it */
                Msg *m = &c->m[i];
                int p = pad(a), lh = sx_font_height(a->font), bw = m->text_w + 2 * p;
                if (bw < lh + 2 * p)
                    bw = lh + 2 * p;
                int you = m->who == CHAT_YOU, bx = you ? w->w - p - bw : p, ax = you ? bx + bw - na * as : bx;
                int k = x >= ax ? (x - ax) / as : -1;
                if (k >= 0 && k < na)
                    c->on_action(w, i, acts[k], c->action_data);
                return;
            }
            Msg *m = &c->m[i];
            if (m->who == CHAT_MODEL && m->think_len && y >= top && y < top + pad(a) + think_line_h(a) &&
                x >= pad(a) && x < 2 * pad(a) + m->text_w) {    /* the thinking's fold: open / shut */
                m->think_open = !m->think_open;
                m->tl.wrap_w = -1;
                sx_widget_redraw(w);
                return;
            }
            if (y >= top && y < top + h && c->m[i].who == CHAT_YOU && c->m[i].pic && c->m[i].pim) {
                int pw, ph, p = pad(a);     /* your picture: open it in slynxview */
                your_picture_size(c, &c->m[i], &pw, &ph);
                if (y >= top + p && y < top + p + ph) {
                    char path[1400];
                    snprintf(path, sizeof path, "%s/%s", c->dir, c->m[i].pic);
                    char *argv[] = { "xdg-open", path, NULL };
                    sx_spawn(argv, NULL);
                    return;
                }
            }
            if (y >= top && y < top + h && c->m[i].who == CHAT_PICTURE && c->m[i].im) {
                int pw, ph, ib = icon_box(c), p = pad(a);
                picture_size(c, &c->m[i], &pw, &ph);
                int ix = p + pw - ib - sx_px(a, 6), iy = top + sx_px(a, 6);
                if (x >= ix && x < ix + ib && y >= iy && y < iy + ib) {     /* the icon: its window */
                    if (c->on_picture)
                        c->on_picture(w, c->m[i].text, c->picture_data);
                    return;
                }
                if (x >= p + pw)        /* beside it */
                    return;
                char path[1400];
                picture_path(c, &c->m[i], path, sizeof path);
                char *argv[] = { "xdg-open", path, NULL };
                sx_spawn(argv, NULL);
                return;
            }
            top += full_height(c, &c->m[i]) + gap(a);
        }
    }
    if (button != 3 || !c->n)
        return;
    SxApp *a = w->win->app;
    int top = gap(a) - c->offset;
    c->menu_msg = -1;
    for (int i = 0; i < c->n; i++) {
        top += extra_before(c, i);
        int h = full_height(c, &c->m[i]);
        if (y >= top && y < top + h)
            c->menu_msg = i;
        top += h + gap(a);
    }
    SxMenu *m = sx_menu_new(a);
    if (c->menu_msg >= 0 && c->m[c->menu_msg].who == CHAT_PICTURE)
        sx_menu_add(m, _("Copy picture"), copy_picture, c);
    else
        sx_menu_add(m, _("Copy this message"), copy_one, c);
    if (c->menu_msg < 0)
        sx_menu_disable(m, 0);
    sx_menu_add(m, _("Copy the whole chat"), copy_all, c);
    if (c->on_remember && c->menu_msg >= 0 &&
        (c->m[c->menu_msg].who == CHAT_YOU || c->m[c->menu_msg].who == CHAT_MODEL) && c->m[c->menu_msg].len) {
        c->remember_first = 2;
        for (int k = 0; k < N_MEMORY; k++) {
            char label[120];
            snprintf(label, sizeof label, _("Remember: %s"), _(MEMORY_NAMES[k]));
            sx_menu_add(m, label, remember_item, c);
        }
    }
    sx_menu_on_done(m, menu_free, NULL);
    sx_menu_popup_at_pointer(m, 1);
}

static void chat_motion(SxWidget *w, int x, int y)
{
    (void) x;
    Chat *c = (Chat *) w;
    SxApp *a = w->win->app;
    int top = gap(a) - c->offset, at = -1;
    for (int i = 0; i < c->n && at < 0; i++) {
        top += extra_before(c, i);
        int h = full_height(c, &c->m[i]);
        if (y >= top && y < top + h)
            at = i;
        top += h + gap(a);
    }
    if (at != c->hover_msg) {
        c->hover_msg = at;
        sx_widget_redraw(w);
    }
}

static void chat_destroy(SxWidget *w)
{
    Chat *c = (Chat *) w;
    if (c->edit_icon)
        sx_image_free(c->edit_icon);
    for (int k = 0; k < CHAT_N_ACTIONS; k++)
        if (c->act_icon[k])
            sx_image_free(c->act_icon[k]);
    chat_clear(w);
    free(c->m);
    free(c->empty);
    md_free(&c->sofar_md);
    md_fonts_free(w->win->app, &c->md_fonts);
}

static const SxClass CHAT = { .name = "chat", .paint = chat_paint, .scroll = chat_scroll, .press = chat_press,
                              .motion = chat_motion,
                              .destroy = chat_destroy, .swipe = 1 };

/* ---- the outside ---- */
SxWidget *chat_new(SxWindow *win, const char *empty)
{
    Chat *c = calloc(1, sizeof *c);
    if (!c)
        return NULL;
    c->base.cls = &CHAT;
    c->base.visible = 1;
    c->stick = 1;
    c->hover_msg = -1;
    c->empty = empty ? strdup(empty) : NULL;
    sx_window_add(win, &c->base);
    return &c->base;
}

static int put(Msg *m, const char *text, size_t n)
{
    if (m->len + n + 1 > m->cap) {
        size_t cap = m->cap ? m->cap : 256;
        while (cap < m->len + n + 1)
            cap *= 2;
        char *t = realloc(m->text, cap);
        if (!t)
            return 0;
        m->text = t;
        m->cap = cap;
    }
    memcpy(m->text + m->len, text, n);
    m->len += n;
    m->text[m->len] = 0;
    m->wrap_w = m->ln.wrap_w = -1;
    return 1;
}

int chat_add(SxWidget *w, int who, const char *text)
{
    Chat *c = (Chat *) w;
    if (c->n == c->cap) {
        Msg *t = realloc(c->m, sizeof *t * (size_t) (c->cap = c->cap ? c->cap * 2 : 16));
        if (!t)
            return -1;
        c->m = t;
    }
    Msg *m = &c->m[c->n];
    memset(m, 0, sizeof *m);
    m->who = who;
    m->wrap_w = m->ln.wrap_w = m->tl.wrap_w = -1;
    put(m, text ? text : "", text ? strlen(text) : 0);
    c->stick = 1;                   /* something new: show it */
    sx_widget_redraw(w);
    return c->n++;
}

void chat_append(SxWidget *w, int i, const char *text)
{
    Chat *c = (Chat *) w;
    if (i >= 0 && i < c->n && text) {
        Msg *m = &c->m[i];
        if (!m->len && *text && m->think_open) {    /* the answer begins: its thinking folds */
            m->think_open = 0;
            m->tl.wrap_w = -1;
        }
        put(m, text, strlen(text));
        sx_widget_redraw(w);
    }
}

static void think_put(Msg *m, const char *text, size_t n)
{
    if (m->think_len + n + 1 > m->think_cap) {
        size_t cap = m->think_cap ? m->think_cap : 256;
        while (cap < m->think_len + n + 1)
            cap *= 2;
        char *t = realloc(m->think, cap);
        if (!t)
            return;
        m->think = t;
        m->think_cap = cap;
    }
    memcpy(m->think + m->think_len, text, n);
    m->think_len += n;
    m->think[m->think_len] = 0;
    m->tl.wrap_w = -1;
}

void chat_think_add(SxWidget *w, int i, const char *words)
{
    Chat *c = (Chat *) w;
    if (i < 0 || i >= c->n || !words || !*words)
        return;
    Msg *m = &c->m[i];
    if (!m->len && !m->think_len)   /* it begins to think: the fold opens */
        m->think_open = 1;
    think_put(m, words, strlen(words));
    sx_widget_redraw(w);
}

void chat_think_set(SxWidget *w, int i, const char *words)
{
    Chat *c = (Chat *) w;
    if (i < 0 || i >= c->n)
        return;
    c->m[i].think_len = 0;
    c->m[i].think_open = 0;
    if (words && *words)
        think_put(&c->m[i], words, strlen(words));
    else if (c->m[i].think)
        c->m[i].think[0] = 0;
    sx_widget_redraw(w);
}

void chat_set_picture(SxWidget *w, int i, const char *name)
{
    Chat *c = (Chat *) w;
    if (i < 0 || i >= c->n)
        return;
    Msg *m = &c->m[i];
    free(m->pic);
    if (m->pim)
        sx_image_free(m->pim);
    m->pim = NULL;
    m->pic = name && *name ? strdup(name) : NULL;
    m->wrap_w = m->ln.wrap_w = -1;
    sx_widget_redraw(w);
}

const char *chat_picture(SxWidget *w, int i)
{
    Chat *c = (Chat *) w;
    return i >= 0 && i < c->n ? c->m[i].pic : NULL;
}

const char *chat_think(SxWidget *w, int i)
{
    Chat *c = (Chat *) w;
    return i >= 0 && i < c->n && c->m[i].think_len ? c->m[i].think : "";
}

void chat_set(SxWidget *w, int i, const char *text)
{
    Chat *c = (Chat *) w;
    if (i >= 0 && i < c->n) {
        c->m[i].len = 0;
        put(&c->m[i], text ? text : "", text ? strlen(text) : 0);
        sx_widget_redraw(w);
    }
}

void chat_remove(SxWidget *w, int i)
{
    Chat *c = (Chat *) w;
    if (i < 0 || i >= c->n)
        return;
    free(c->m[i].text);
    free(c->m[i].think);
    free(c->m[i].pic);
    if (c->m[i].pim)
        sx_image_free(c->m[i].pim);
    lines_free(&c->m[i].ln);
    lines_free(&c->m[i].tl);
    md_free(&c->m[i].md);
    if (c->m[i].im)
        sx_image_free(c->m[i].im);
    memmove(&c->m[i], &c->m[i + 1], sizeof *c->m * (size_t) (c->n - i - 1));
    c->n--;
    sx_widget_redraw(w);
}


void chat_copy_only(SxWidget *w)
{
    ((Chat *) w)->copy_only = 1;
}

void chat_on_action(SxWidget *w, void (*cb)(SxWidget *w, int i, int action, void *data), void *data)
{
    ((Chat *) w)->on_action = cb;
    ((Chat *) w)->action_data = data;
}

void chat_mark(SxWidget *w, int i, int action)
{
    Chat *c = (Chat *) w;
    if (i < 0 || i >= c->n)
        return;
    if (action == CHAT_A_UP || action == CHAT_A_DOWN)   /* one of the two */
        c->m[i].marks &= ~(1 << CHAT_A_UP | 1 << CHAT_A_DOWN);
    c->m[i].marks |= 1 << action;
    sx_widget_redraw(w);
}

void chat_on_remember(SxWidget *w, void (*cb)(SxWidget *w, int i, int which, void *data), void *data)
{
    ((Chat *) w)->on_remember = cb;
    ((Chat *) w)->remember_data = data;
}

void chat_listen(SxWidget *w, int on)
{
    Chat *c = (Chat *) w;
    c->listen = on;
    sx_widget_redraw(w);
}

void chat_unmark(SxWidget *w, int i, int action)
{
    Chat *c = (Chat *) w;
    if (i < 0 || i >= c->n)
        return;
    c->m[i].marks &= ~(1 << action);
    sx_widget_redraw(w);
}

void chat_on_picture(SxWidget *w, void (*cb)(SxWidget *w, const char *picture, void *data), void *data)
{
    ((Chat *) w)->on_picture = cb;
    ((Chat *) w)->picture_data = data;
}

void chat_set_dir(SxWidget *w, const char *dir)
{
    snprintf(((Chat *) w)->dir, sizeof ((Chat *) w)->dir, "%s", dir ? dir : "");
}

void chat_clear(SxWidget *w)
{
    Chat *c = (Chat *) w;
    while (c->n)
        chat_remove(w, c->n - 1);
    chat_summary_set(w, NULL, 0, NULL, 0);
    c->sofar = 0;
    c->offset = 0;
    c->stick = 1;
}

int chat_count(SxWidget *w) { return ((Chat *) w)->n; }
int chat_who(SxWidget *w, int i) { Chat *c = (Chat *) w; return i >= 0 && i < c->n ? c->m[i].who : -1; }

const char *chat_text(SxWidget *w, int i)
{
    Chat *c = (Chat *) w;
    return i >= 0 && i < c->n && c->m[i].text ? c->m[i].text : "";
}

void chat_summary_set(SxWidget *w, const char *text, int covered, const char *digest, int edited)
{
    Chat *c = (Chat *) w;
    free(c->sum);
    c->sum = text && *text ? strdup(text) : NULL;
    c->sum_covered = c->sum ? covered : 0;
    snprintf(c->sum_digest, sizeof c->sum_digest, "%s", c->sum && digest ? digest : "");
    c->sum_edited = c->sum ? edited : 0;
    c->sofar_room = -1;
    sx_widget_redraw(w);
}

const char *chat_summary(SxWidget *w, int *covered, const char **digest, int *edited)
{
    Chat *c = (Chat *) w;
    if (covered)
        *covered = c->sum_covered;
    if (digest)
        *digest = c->sum_digest;
    if (edited)
        *edited = c->sum_edited;
    return c->sum;
}

void chat_sofar(SxWidget *w, int shown, const char *name)
{
    Chat *c = (Chat *) w;
    shown = shown && c->sum;
    if (shown == c->sofar && !strcmp(c->sofar_name, name ? name : ""))
        return;
    c->sofar = shown;
    snprintf(c->sofar_name, sizeof c->sofar_name, "%s", name ? name : "");
    c->sofar_room = -1;
    sx_widget_redraw(w);
}

int chat_at_end(SxWidget *w)
{
    return ((Chat *) w)->stick;
}

void chat_to_end(SxWidget *w)
{
    ((Chat *) w)->stick = 1;
    sx_widget_redraw(w);
}
