/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Export, as AIcove's writing.py: a whole story as one file.
 *   .md    "# title", "## chapter", paragraphs with an empty line between
 *   .txt   headings without #, quotes indented, *, ** and _ gone
 *   .html  one page (Georgia, 40em wide); the Markdown as Python-Markdown (sane_lists) makes it
 *   .epub  EPUB 3: a page per chapter, contents, author; zipped with `zip` (mimetype first, stored)
 *   .docx  Word: title, a heading per chapter on a new page, *italic*, **bold**, quotes, A4
 * Copy for posting (AO3): a chapter's body as <p>s, scene breaks centred. */
#define _GNU_SOURCE
#include "export.h"
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

const char *const EX_NAMES[EX_KINDS] = { N_("Markdown"), N_("Plain text"), N_("Web page (HTML)"),
                                         N_("E-book (EPUB)"), N_("Word (.docx)") };
const char *const EX_ENDS[EX_KINDS] = { ".md", ".txt", ".html", ".epub", ".docx" };

static const char STYLE[] =
    "body { font-family: Georgia, serif; line-height: 1.5; max-width: 40em; margin: 2em auto; "
    "padding: 0 1em; } h1, h2 { text-align: center; } h2 { margin-top: 3em; } "
    ".break { text-align: center; } blockquote { font-style: italic; }";

/* ---- a growing string ---- */
typedef struct {
    char *s;
    size_t n, cap;
} Buf;

static void addn(Buf *b, const char *s, size_t k)
{
    if (b->n + k + 1 > b->cap) {
        size_t cap = (b->n + k + 1) * 2;
        char *t = realloc(b->s, cap);
        if (!t)
            return;
        b->s = t;
        b->cap = cap;
    }
    memcpy(b->s + b->n, s, k);
    b->n += k;
    b->s[b->n] = 0;
}

static void add(Buf *b, const char *s)
{
    addn(b, s, strlen(s));
}

static void addf(Buf *b, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    char *t = NULL;
    if (vasprintf(&t, fmt, ap) >= 0) {
        add(b, t);
        free(t);
    }
    va_end(ap);
}

static char *done(Buf *b)
{
    return b->s ? b->s : strdup("");
}

/* text for HTML/XML: & < > (and " with quotes) */
static void esc(Buf *b, const char *s, size_t k, int quotes)
{
    for (size_t i = 0; i < k; i++) {
        char c = s[i];
        if (c == '&')
            add(b, "&amp;");
        else if (c == '<')
            add(b, "&lt;");
        else if (c == '>')
            add(b, "&gt;");
        else if (c == '"' && quotes)
            add(b, "&quot;");
        else if (c == '\'' && quotes)
            add(b, "&#x27;");
        else
            addn(b, &c, 1);
    }
}

/* ---- Markdown → HTML, the part a story uses, as Python-Markdown 3 does it ---- */
static const char ESCAPABLE[] = "\\`*_{}[]()>#+-.!";

/* the next unescaped `close` (k characters) from i, before end; -1 none */
static long find_close(const char *s, size_t i, size_t end, const char *close, size_t k)
{
    for (; i + k <= end; i++) {
        if (s[i] == '\\' && i + 1 < end && strchr(ESCAPABLE, s[i + 1])) {
            i++;
            continue;
        }
        if (!strncmp(s + i, close, k))
            return (long) i;
    }
    return -1;
}

static void inl(Buf *b, const char *s, size_t n);

/* <tag …>, </tag>, <!-- … -->: as they are */
static size_t html_tag(const char *s, size_t i, size_t n)
{
    size_t j = i + 1;
    if (j + 2 < n && !strncmp(s + j, "!--", 3)) {
        const char *e = strstr(s + j + 3, "--");
        return e && (size_t) (e - s) + 2 < n && s[e - s + 2] == '>' ? (size_t) (e - s) + 3 : 0;
    }
    if (j < n && s[j] == '/')
        j++;
    if (j >= n || !isalpha((unsigned char) s[j]))
        return 0;
    while (j < n && s[j] != '<' && s[j] != '>' && s[j] != '@' && s[j] != ' ')
        j++;
    if (j < n && s[j] == ' ')
        while (j < n && s[j] != '<' && s[j] != '>')
            j++;
    return j < n && s[j] == '>' ? j + 1 : 0;
}

/* what isn't plain text nor * or _: code, \x, links, <http…>, tags, entities. Where it ends (0: none
 * here); out: written there (NULL: only measured). Python-Markdown takes these before emphasis,
 * so a * inside them is no delimiter. */
static size_t special(Buf *out, const char *s, size_t i, size_t n)
{
    char c = s[i];
    if (c == '`') {                     /* code: as it is */
        size_t k = 0;
        while (i + k < n && s[i + k] == '`')
            k++;
        for (size_t j = i + k; j + k <= n; j++)
            if (!strncmp(s + j, s + i, k) && (j + k == n || s[j + k] != '`') && s[j - 1] != '`') {
                if (j == i + k)
                    break;
                size_t a = i + k, z = j;
                while (a < z && s[a] == ' ')
                    a++;
                while (z > a && s[z - 1] == ' ')
                    z--;
                if (out) {
                    add(out, "<code>");
                    esc(out, s + a, z - a, 0);
                    add(out, "</code>");
                }
                return j + k;
            }
        if (out)
            addn(out, s + i, k);
        return i + k;
    }
    if (c == '\\' && i + 1 < n && strchr(ESCAPABLE, s[i + 1])) {
        if (out)
            esc(out, s + i + 1, 1, 0);
        return i + 2;
    }
    if (c == '[') {                     /* [text](url) or [text](url "title") */
        long close = find_close(s, i + 1, n, "]", 1);
        if (close > 0 && (size_t) close + 1 < n && s[close + 1] == '(') {
            const char *e = memchr(s + close + 2, ')', n - (size_t) close - 2);
            if (e) {
                size_t u = (size_t) close + 2, ue = (size_t) (e - s);
                if (out) {
                    const char *title = NULL;
                    size_t tl = 0, urlend = ue;
                    const char *q = memchr(s + u, '"', ue - u);
                    if (q && q > s + u && q[-1] == ' ' && e[-1] == '"' && e - 1 > q) {
                        title = q + 1;
                        tl = (size_t) (e - 1 - title);
                        urlend = (size_t) (q - s);
                    }
                    while (urlend > u && s[urlend - 1] == ' ')
                        urlend--;
                    add(out, "<a href=\"");
                    esc(out, s + u, urlend - u, 1);
                    add(out, "\"");
                    if (title) {
                        add(out, " title=\"");
                        esc(out, title, tl, 1);
                        add(out, "\"");
                    }
                    add(out, ">");
                    inl(out, s + i + 1, (size_t) close - i - 1);
                    add(out, "</a>");
                }
                return ue + 1;
            }
        }
        return 0;
    }
    if (c == '<') {
        if (i + 8 < n && (!strncasecmp(s + i + 1, "http://", 7) || !strncasecmp(s + i + 1, "https://", 8))) {
            const char *e = memchr(s + i, '>', n - i);
            if (e && !memchr(s + i + 1, '<', (size_t) (e - s) - i - 1)) {
                if (out) {
                    add(out, "<a href=\"");
                    esc(out, s + i + 1, (size_t) (e - s) - i - 1, 1);
                    add(out, "\">");
                    esc(out, s + i + 1, (size_t) (e - s) - i - 1, 0);
                    add(out, "</a>");
                }
                return (size_t) (e - s) + 1;
            }
        }
        size_t t = html_tag(s, i, n);
        if (t && out)
            addn(out, s + i, t - i);
        return t;
    }
    if (c == '&') {                     /* an entity stays one */
        size_t j = i + 1;
        if (j < n && s[j] == '#') {
            j++;
            if (j < n && (s[j] == 'x' || s[j] == 'X')) {
                j++;
                while (j < n && isxdigit((unsigned char) s[j]))
                    j++;
            } else {
                while (j < n && isdigit((unsigned char) s[j]))
                    j++;
            }
        } else {
            while (j < n && isalnum((unsigned char) s[j]))
                j++;
        }
        if (j > i + 1 && j < n && s[j] == ';' && s[j - 1] != '#' && s[j - 1] != 'x') {
            if (out)
                addn(out, s + i, j + 1 - i);
            return j + 1;
        }
    }
    return 0;
}

/* * and _ runs paired as Python-Markdown's delimiter processor does: an opener has no space after
 * it, a closer none before it (for _ also no letter before the opener nor after the closer, so
 * snake_case stays); a closer pairs with the latest open run of its kind; three = em in strong. */
typedef struct {
    size_t at, len;
    char c;
    int open, close;                    /* can */
    int left;                           /* not paired yet */
    int lead, tail;                     /* how many of its characters close (at its start), open (at its end) */
    int ctag[3], otag[3], nc, no;       /* sizes of the tags: closed here (inner first), opened (outer first) */
} Run;

static int word_c2(unsigned char c)
{
    return isalnum(c) || c == '_' || c >= 0x80;
}

static int rule_of_3(int a, int b)
{
    return (a + b) % 3 == 0 && (a % 3 != 0 || b % 3 != 0);
}

static void inl(Buf *b, const char *s, size_t n)
{
    Run *r = NULL;
    int nr = 0, cap = 0;
    for (size_t i = 0; i < n;) {
        size_t t = special(NULL, s, i, n);
        if (t) {
            i = t;
            continue;
        }
        if (s[i] != '*' && s[i] != '_') {
            i++;
            continue;
        }
        char c = s[i];
        size_t k = 0;
        while (i + k < n && s[i + k] == c)
            k++;
        if (nr == cap) {
            Run *m = realloc(r, sizeof *r * (size_t) (cap = cap ? cap * 2 : 16));
            if (!m)
                break;
            r = m;
        }
        Run *x = &r[nr++];
        memset(x, 0, sizeof *x);
        x->at = i;
        x->len = k;
        x->c = c;
        int sp_after = i + k >= n || isspace((unsigned char) s[i + k]);
        int sp_before = i == 0 || isspace((unsigned char) s[i - 1]);
        x->open = !sp_after;
        x->close = !sp_before;
        if (c == '_') {
            if (i > 0 && word_c2((unsigned char) s[i - 1]))
                x->open = 0;
            if (i + k < n && word_c2((unsigned char) s[i + k]))
                x->close = 0;
        }
        x->left = (int) k;
        i += k;
    }
    /* pairing: a stack per kind */
    int *st = calloc((size_t) (nr ? nr : 1), sizeof *st);
    for (int ci = 0; st && ci < 2; ci++) {
        char c = ci ? '_' : '*';
        int top = 0;
        for (int q = 0; q < nr; q++) {
            Run *x = &r[q];
            if (x->c != c)
                continue;
            int cur = x->left, amb = x->open && x->close;
            if (x->close && top) {
                while (cur && top) {
                    Run *o = &r[st[top - 1]];
                    int last = o->left;
                    if (amb && cur != last && rule_of_3((int) o->len, (int) x->len))
                        break;
                    int take = cur < last ? cur : last;
                    while (take) {
                        int size = (o->left == 3 || take == 1) ? 1 : 2;
                        if (size > take)
                            size = take;
                        if (o->no < 3)
                            o->otag[o->no++] = size;
                        if (x->nc < 3)
                            x->ctag[x->nc++] = size;
                        o->left -= size;
                        o->tail += size;
                        x->lead += size;
                        cur -= size;
                        take -= size;
                    }
                    if (!o->left)
                        top--;
                }
                x->left = cur;
                if (cur && x->open && x->lead)
                    st[top++] = q;
                else if (cur && x->open && !x->lead)
                    st[top++] = q;
            } else if (x->open) {
                st[top++] = q;
            }
        }
    }
    free(st);
    /* writing it: a run's closing tags, its unpaired characters, its opening tags */
    int q = 0;
    for (size_t i = 0; i < n;) {
        if (q < nr && r[q].at == i) {
            Run *x = &r[q++];
            for (int k = 0; k < x->nc; k++)
                add(b, x->ctag[k] == 2 ? "</strong>" : "</em>");
            int mid = (int) x->len - x->lead - x->tail;
            if (mid > 0)
                addn(b, s + i, (size_t) mid);
            for (int k = x->no - 1; k >= 0; k--)
                add(b, x->otag[k] == 2 ? "<strong>" : "<em>");
            i += x->len;
            continue;
        }
        size_t t = special(b, s, i, n);
        if (t) {
            while (q < nr && r[q].at < t)   /* runs inside it (it was measured the same way) */
                q++;
            i = t;
            continue;
        }
        esc(b, s + i, 1, 0);
        i++;
    }
    free(r);
}


static const char *const BLOCK_TAGS[] = { "address", "article", "aside", "blockquote", "body", "canvas", "center", "dd",
    "del", "details", "div", "dl", "dt", "fieldset", "figcaption", "figure", "footer", "form", "h1", "h2", "h3", "h4",
    "h5", "h6", "header", "hgroup", "hr", "html", "iframe", "ins", "li", "main", "math", "menu", "nav", "noscript", "ol",
    "p", "pre", "script", "section", "style", "summary", "table", "tbody", "td", "tfoot", "th", "thead", "tr", "ul",
    "video", NULL };

static int raw_block(const char *l)
{
    if (*l != '<')
        return 0;
    for (int i = 0; BLOCK_TAGS[i]; i++) {
        size_t k = strlen(BLOCK_TAGS[i]);
        if (!strncasecmp(l + 1, BLOCK_TAGS[i], k) && (l[1 + k] == ' ' || l[1 + k] == '>' || l[1 + k] == '/'))
            return 1;
    }
    return 0;
}

static int is_rule(const char *l)        /* ---, ***, ___ (spaces between allowed) */
{
    while (*l == ' ')
        l++;
    char c = *l;
    if (c != '-' && c != '*' && c != '_')
        return 0;
    int k = 0;
    for (; *l; l++) {
        if (*l == c)
            k++;
        else if (*l != ' ')
            return 0;
    }
    return k >= 3;
}

/* the list item a line starts: 'u' (- * +), 'o' (1.), 0 none; its text and number */
static int list_item(const char *l, const char **text, long *num)
{
    int sp = 0;
    while (l[sp] == ' ' && sp < 3)
        sp++;
    const char *p = l + sp;
    if ((*p == '-' || *p == '*' || *p == '+') && p[1] == ' ') {
        p++;
        while (*p == ' ')
            p++;
        *text = p;
        return 'u';
    }
    if (isdigit((unsigned char) *p)) {
        char *e;
        long v = strtol(p, &e, 10);
        if (*e == '.' && e[1] == ' ') {
            e++;
            while (*e == ' ')
                e++;
            *text = e;
            *num = v;
            return 'o';
        }
    }
    return 0;
}

static void block_lines(Buf *b, char **lines, int n);

static void one_block(Buf *b, const char *l)
{
    if (raw_block(l)) {
        add(b, l);
        return;
    }
    if (is_rule(l)) {
        add(b, "<hr />");
        return;
    }
    if (*l == '#') {
        int lv = 0;
        while (l[lv] == '#' && lv < 6)
            lv++;
        const char *t = l + lv;
        while (*t == ' ')
            t++;
        size_t k = strlen(t);
        while (k && t[k - 1] == '#')
            k--;
        while (k && t[k - 1] == ' ')
            k--;
        addf(b, "<h%d>", lv);
        inl(b, t, k);
        addf(b, "</h%d>", lv);
        return;
    }
    const char *t = l;
    while (*t == ' ')
        t++;
    add(b, "<p>");
    inl(b, t, strlen(t));
    add(b, "</p>");
}

/* the blocks: one a line (empty lines between don't count); quotes and list items next to each
 * other become one quote or list */
static void block_lines(Buf *b, char **lines, int n)
{
    int first = 1;
    for (int i = 0; i < n;) {
        const char *l = lines[i];
        if (!*l) {
            i++;
            continue;
        }
        if (!first)
            add(b, "\n");
        first = 0;
        int sp = 0;
        while (l[sp] == ' ' && sp < 3)
            sp++;
        if (l[sp] == '>') {             /* a quote: these lines without their > */
            char **inner = calloc((size_t) n, sizeof *inner);
            int k = 0;
            while (i < n && (!*lines[i] || lines[i][strspn(lines[i], " ")] == '>')) {
                const char *q = lines[i] + strspn(lines[i], " ");
                if (*q == '>') {
                    q++;
                    if (*q == ' ')
                        q++;
                }
                if (inner)
                    inner[k++] = (char *) q;
                i++;
            }
            int any = 0;
            for (int q = 0; q < k && !any; q++)
                any = *inner[q] != 0;
            if (any) {
                add(b, "<blockquote>\n");
                block_lines(b, inner, k);
                add(b, "\n</blockquote>");
            } else {
                add(b, "<blockquote></blockquote>");
            }
            free(inner);
            continue;
        }
        const char *text;
        long num = 1;
        int kind = list_item(l, &text, &num);
        if (kind && !is_rule(l)) {
            if (kind == 'o' && num != 1)
                addf(b, "<ol start=\"%ld\">\n", num);
            else
                add(b, kind == 'u' ? "<ul>\n" : "<ol>\n");
            const char *items[4096];
            int ni = 0;
            while (i < n) {
                if (!*lines[i]) {
                    i++;
                    continue;
                }
                long nn;
                const char *tt;
                if (list_item(lines[i], &tt, &nn) != kind || is_rule(lines[i]) || ni == 4096)
                    break;
                items[ni++] = tt;
                i++;
            }
            for (int q = 0; q < ni; q++) {
                const char *t2;
                long n2;
                int sp2 = 0;
                while (items[q][sp2] == ' ')
                    sp2++;
                if ((list_item(items[q], &t2, &n2) && !is_rule(items[q])) || items[q][sp2] == '#' ||
                    items[q][sp2] == '>') {     /* a list, heading or quote in it: blocks */
                    char *one[1] = { (char *) items[q] };
                    add(b, "<li>\n");
                    block_lines(b, one, 1);
                    add(b, "\n</li>\n");
                } else if (ni == 1) {   /* one item: tight, no <p> */
                    add(b, "<li>");
                    inl(b, items[q], strlen(items[q]));
                    add(b, "</li>\n");
                } else {
                    add(b, "<li>\n");
                    one_block(b, items[q]);
                    add(b, "\n</li>\n");
                }
            }
            add(b, kind == 'u' ? "</ul>" : "</ol>");
            continue;
        }
        one_block(b, l);
        i++;
        if (raw_block(l)) {             /* raw HTML: Python-Markdown leaves an empty line after it */
            int more = 0;
            for (int q = i; q < n && !more; q++)
                more = *lines[q] != 0;
            if (more)
                add(b, "\n");
        }
    }
}

/* a body (one paragraph a line) as Python-Markdown makes it after writing.py's as_markdown; a line
 * "* * *" is a scene break */
char *ex_md_html(const char *body)
{
    char *t = strdup(body ? body : "");
    if (!t)
        return strdup("");
    char *s = t;
    while (isspace((unsigned char) *s))
        s++;
    size_t k = strlen(s);
    while (k && isspace((unsigned char) s[k - 1]))
        s[--k] = 0;
    int n = 1;
    for (char *p = s; *p; p++)
        n += *p == '\n';
    char **lines = calloc((size_t) n, sizeof *lines);
    Buf b = { 0 };
    if (lines) {
        int i = 0;
        for (char *p = s;; i++) {
            lines[i] = p;
            char *e = strchr(p, '\n');
            if (!e)
                break;
            *e = 0;
            p = e + 1;
        }
        for (int j = 0; j < n; j++) {
            size_t m = strlen(lines[j]);
            while (m && (lines[j][m - 1] == '\r'))
                lines[j][--m] = 0;
            if (!strcmp(lines[j], "* * *"))
                lines[j] = "<p class=\"break\">* * *</p>";
            else if (!lines[j][strspn(lines[j], " \t")])
                lines[j] = "";
        }
        block_lines(&b, lines, n);
    }
    free(lines);
    free(t);
    return done(&b);
}

char *ex_for_posting(const char *body)
{
    char *h = ex_md_html(body);
    Buf b = { 0 };
    const char *brk = "<p class=\"break\">* * *</p>";
    for (const char *p = h; *p;) {
        if (!strncmp(p, brk, strlen(brk))) {
            add(&b, "<p align=\"center\">* * *</p>");
            p += strlen(brk);
        } else if (*p == '\n') {
            while (p[1] == '\n')
                p++;
            add(&b, "\n");
            p++;
        } else {
            addn(&b, p, 1);
            p++;
        }
    }
    free(h);
    char *o = done(&b);
    size_t k = strlen(o);
    while (k && isspace((unsigned char) o[k - 1]))
        o[--k] = 0;
    char *s = o;
    while (isspace((unsigned char) *s))
        s++;
    char *r = NULL;
    if (asprintf(&r, "%s\n", s) < 0)
        r = NULL;
    free(o);
    return r ? r : strdup("\n");
}

/* ---- the chapters: (title, body) in reading order ---- */
typedef struct {
    char *title, *body;
} Ch;

static int chapters(const WrProject *p, int only_done, Ch **out)
{
    Ch *v = calloc((size_t) (p->n ? p->n : 1), sizeof *v);
    int k = 0;
    for (int i = 0; v && i < p->n; i++) {
        if (only_done && !p->ch[i].done)
            continue;
        char *text = wr_chapter(p, p->ch[i].file), fallback[32], title[512];
        snprintf(fallback, sizeof fallback, "Chapter %d", i + 1);
        wr_title_of(text ? text : "", fallback, title, sizeof title);
        const char *body = wr_body_of(text ? text : "");
        while (isspace((unsigned char) *body))
            body++;
        char *bd = strdup(body);
        size_t m = bd ? strlen(bd) : 0;
        while (m && isspace((unsigned char) bd[m - 1]))
            bd[--m] = 0;
        v[k].title = strdup(title);
        v[k].body = bd;
        k++;
        free(text);
    }
    *out = v;
    return k;
}

static void chapters_free(Ch *v, int n)
{
    for (int i = 0; i < n; i++) {
        free(v[i].title);
        free(v[i].body);
    }
    free(v);
}

/* as_markdown: a line a paragraph, an empty line between */
static void as_markdown(Buf *b, const char *body)
{
    for (const char *p = body; *p; p++) {
        if (*p == '\n')
            add(b, "\n\n");
        else
            addn(b, p, 1);
    }
}

static char *to_markdown(const char *title, Ch *c, int n)
{
    Buf b = { 0 };
    addf(&b, "# %s\n\n", title);
    for (int i = 0; i < n; i++) {
        if (i)
            add(&b, "\n\n");
        addf(&b, "## %s\n\n", c[i].title);
        as_markdown(&b, c[i].body);
    }
    add(&b, "\n");
    return done(&b);
}

/* plain: no #s at line starts, > as four spaces, *x* **x** _x_ without their marks */
static void plain(Buf *b, const char *text)
{
    for (const char *l = text; *l;) {
        const char *e = strchr(l, '\n');
        size_t k = e ? (size_t) (e - l) : strlen(l);
        const char *s = l, *end = l + k;
        size_t h = 0;
        while (s + h < end && s[h] == '#' && h < 6)
            h++;
        if (h && s + h < end && isspace((unsigned char) s[h])) {
            s += h;
            while (s < end && isspace((unsigned char) *s))
                s++;
        } else if (s < end && *s == '>') {
            s++;
            if (s < end && isspace((unsigned char) *s))
                s++;
            add(b, "    ");
        }
        while (s < end) {               /* INLINE: **x**, *x*, _x_ (no newline inside) */
            if (*s == '*' && s + 1 < end && s[1] == '*') {
                const char *z = s + 2;
                while (z < end && *z != '*')
                    z++;
                if (z > s + 2 && z + 1 < end && z[1] == '*') {
                    addn(b, s + 2, (size_t) (z - s - 2));
                    s = z + 2;
                    continue;
                }
            }
            if (*s == '*' || *s == '_') {
                const char *z = s + 1;
                while (z < end && *z != *s && !(*s == '*' && *z == '*'))
                    z++;
                if (z > s + 1 && z < end && *z == *s) {
                    addn(b, s + 1, (size_t) (z - s - 1));
                    s = z + 1;
                    continue;
                }
            }
            addn(b, s, 1);
            s++;
        }
        if (!e)
            break;
        add(b, "\n");
        l = e + 1;
    }
}

static char *to_plain(const char *title, Ch *c, int n)
{
    Buf b = { 0 };
    addf(&b, "%s\n\n\n", title);
    for (int i = 0; i < n; i++) {
        if (i)
            add(&b, "\n\n\n");
        addf(&b, "%s\n\n", c[i].title);
        plain(&b, c[i].body);
    }
    add(&b, "\n");
    return done(&b);
}

static char *to_html(const char *title, Ch *c, int n)
{
    Buf b = { 0 };
    add(&b, "<!DOCTYPE html>\n<html><head><meta charset=\"utf-8\"><title>");
    esc(&b, title, strlen(title), 1);
    addf(&b, "</title><style>%s</style></head>\n<body>\n<h1>", STYLE);
    esc(&b, title, strlen(title), 1);
    add(&b, "</h1>\n");
    for (int i = 0; i < n; i++) {
        if (i)
            add(&b, "\n");
        add(&b, "<h2>");
        esc(&b, c[i].title, strlen(c[i].title), 1);
        add(&b, "</h2>\n");
        char *h = ex_md_html(c[i].body);
        add(&b, h);
        free(h);
    }
    add(&b, "\n</body></html>\n");
    return done(&b);
}

/* ---- files ---- */
static int put(const char *dir, const char *name, const char *text)
{
    char path[1400];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    if (sx_mkdirs_for(path, 0755))
        return -1;
    FILE *f = fopen(path, "we");
    if (!f)
        return -1;
    int ok = fputs(text, f) >= 0;
    return fclose(f) == 0 && ok ? 0 : -1;
}

static int write_text(const char *path, const char *text, char *why, size_t n)
{
    char tmp[1200];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "we");
    int ok = f && fputs(text, f) >= 0;
    if (f && fclose(f))
        ok = 0;
    if (!ok || rename(tmp, path)) {
        snprintf(why, n, "%s", _("Couldn't write it there."));
        unlink(tmp);
        return -1;
    }
    return 0;
}

/* the files of dir into the zip at path: mimetype first and stored (EPUB wants it so) */
static int zip_up(const char *dir, const char *path, const char *const *names, int stored_first, char *why, size_t n)
{
    char tmp[1200], cwd[600] = "";
    if (path[0] != '/' && !getcwd(cwd, sizeof cwd))    /* zip runs in dir: the file by its full path */
        cwd[0] = 0;
    snprintf(tmp, sizeof tmp, "%s%s%s.tmp", cwd, *cwd ? "/" : "", path);
    unlink(tmp);
    int code = 0;
    if (stored_first) {
        char *argv[] = { "zip", "-q", "-X", "-0", tmp, (char *) names[0], NULL };
        code = sx_run(argv, NULL, dir, SX_RUN_QUIET, NULL);
        names++;
    }
    if (!code) {
        char *argv[64] = { "zip", "-q", "-X", "-D", "-9", "-r", tmp };
        int k = 7;
        for (int i = 0; names[i] && k < 62; i++)
            argv[k++] = (char *) names[i];
        argv[k] = NULL;
        code = sx_run(argv, NULL, dir, SX_RUN_QUIET, NULL);
    }
    if (code || rename(tmp, path)) {
        unlink(tmp);
        snprintf(why, n, "%s", code == 127 ? _("zip isn't installed.") : _("Couldn't write it there."));
        return -1;
    }
    return 0;
}

static void rm_tree(const char *dir)
{
    char *argv[] = { "rm", "-rf", "--", (char *) dir, NULL };
    sx_run(argv, NULL, NULL, SX_RUN_QUIET, NULL);
}

static void esc_s(Buf *b, const char *s)
{
    esc(b, s, strlen(s), 1);
}

static int write_epub(const char *path, const char *title, Ch *c, int n, const char *author, char *why, size_t wn)
{
    char dir[] = "/tmp/aicove-epub-XXXXXX";
    if (!mkdtemp(dir)) {
        snprintf(why, wn, "%s", _("Couldn't write it there."));
        return -1;
    }
    unsigned char r[16];
    FILE *u = fopen("/dev/urandom", "re");
    if (!u || fread(r, 1, sizeof r, u) != sizeof r)
        for (int i = 0; i < 16; i++)
            r[i] = (unsigned char) rand();
    if (u)
        fclose(u);
    r[6] = (unsigned char) ((r[6] & 0x0f) | 0x40);
    r[8] = (unsigned char) ((r[8] & 0x3f) | 0x80);
    char book[64];
    snprintf(book, sizeof book, "urn:uuid:%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x", r[0], r[1],
             r[2], r[3], r[4], r[5], r[6], r[7], r[8], r[9], r[10], r[11], r[12], r[13], r[14], r[15]);
    const char *X1 = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<!DOCTYPE html>\n<html xmlns=\"http://www.w3.org/1999/xhtml\">"
                     "<head><meta charset=\"utf-8\"/><title>";
    const char *X2 = "</title><link rel=\"stylesheet\" href=\"style.css\"/></head><body>";
    const char *X3 = "</body></html>";
    int bad = put(dir, "mimetype", "application/epub+zip");
    bad |= put(dir, "META-INF/container.xml", "<?xml version=\"1.0\"?><container version=\"1.0\" "
               "xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\"><rootfiles><rootfile "
               "full-path=\"OEBPS/content.opf\" media-type=\"application/oebps-package+xml\"/></rootfiles></container>");
    bad |= put(dir, "OEBPS/style.css", STYLE);
    Buf items = { 0 }, spine = { 0 }, nav = { 0 };
    for (int i = 0; i < n; i++) {
        char name[32];
        snprintf(name, sizeof name, "c%03d.xhtml", i + 1);
        Buf p = { 0 };
        add(&p, X1);
        esc_s(&p, c[i].title);
        add(&p, X2);
        add(&p, "<h2>");
        esc_s(&p, c[i].title);
        add(&p, "</h2>");
        char *h = ex_md_html(c[i].body);
        add(&p, h);
        free(h);
        add(&p, X3);
        char rel[64];
        snprintf(rel, sizeof rel, "OEBPS/%s", name);
        bad |= put(dir, rel, p.s ? p.s : "");
        free(p.s);
        addf(&items, "<item id=\"c%d\" href=\"%s\" media-type=\"application/xhtml+xml\"/>", i + 1, name);
        addf(&spine, "<itemref idref=\"c%d\"/>", i + 1);
        addf(&nav, "<li><a href=\"%s\">", name);
        esc_s(&nav, c[i].title);
        add(&nav, "</a></li>");
    }
    Buf p = { 0 };
    add(&p, "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<!DOCTYPE html>\n<html xmlns:epub=\"http://www.idpf.org/2007/ops\" "
            "xmlns=\"http://www.w3.org/1999/xhtml\"><head><meta charset=\"utf-8\"/><title>Contents");
    add(&p, X2);
    add(&p, "<nav xmlns:epub=\"http://www.idpf.org/2007/ops\" epub:type=\"toc\"><h1>");
    esc_s(&p, title);
    add(&p, "</h1><ol>");
    add(&p, nav.s ? nav.s : "");
    add(&p, "</ol></nav>");
    add(&p, X3);
    bad |= put(dir, "OEBPS/nav.xhtml", p.s ? p.s : "");
    free(p.s);
    char when[32];
    time_t now = time(NULL);
    strftime(when, sizeof when, "%Y-%m-%dT%H:%M:%SZ", gmtime(&now));
    Buf o = { 0 };
    addf(&o, "<?xml version=\"1.0\" encoding=\"utf-8\"?><package xmlns=\"http://www.idpf.org/2007/opf\" "
             "version=\"3.0\" unique-identifier=\"id\"><metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">"
             "<dc:identifier id=\"id\">%s</dc:identifier><dc:title>", book);
    esc_s(&o, title);
    add(&o, "</dc:title><dc:creator>");
    esc_s(&o, author ? author : "");
    addf(&o, "</dc:creator><dc:language>en</dc:language><meta property=\"dcterms:modified\">%s</meta>"
             "</metadata><manifest><item id=\"nav\" href=\"nav.xhtml\" media-type=\"application/xhtml+xml\" "
             "properties=\"nav\"/><item id=\"css\" href=\"style.css\" media-type=\"text/css\"/>%s"
             "</manifest><spine>%s</spine></package>", when, items.s ? items.s : "", spine.s ? spine.s : "");
    bad |= put(dir, "OEBPS/content.opf", o.s ? o.s : "");
    free(o.s);
    free(items.s);
    free(spine.s);
    free(nav.s);
    int r2 = -1;
    if (bad) {
        snprintf(why, wn, "%s", _("Couldn't write it there."));
    } else {
        const char *names[] = { "mimetype", "META-INF", "OEBPS", NULL };
        r2 = zip_up(dir, path, names, 1, why, wn);
    }
    rm_tree(dir);
    return r2;
}

/* Markdown inline text as Word runs: plain, *italic*, **bold** (INLINE split) */
static void docx_runs(Buf *b, const char *t)
{
    for (const char *s = t; *s;) {
        const char *start = s, *z = NULL;
        int kind = 0;                   /* 1 bold, 2 italic */
        for (; *s; s++) {
            if (s[0] == '*' && s[1] == '*' && s[2] && s[2] != '*') {
                const char *q = s + 2;
                while (*q && *q != '*' && *q != '\n')
                    q++;
                if (q > s + 2 && q[0] == '*' && q[1] == '*') {
                    kind = 1;
                    z = q + 2;
                    break;
                }
            }
            if ((s[0] == '*' || s[0] == '_') && s[1] && s[1] != s[0] && s[1] != '\n') {
                const char *q = s + 1;
                while (*q && *q != s[0] && *q != '\n' && !(s[0] == '*' && *q == '*'))
                    q++;
                if (q > s + 1 && *q == s[0]) {
                    kind = 2;
                    z = q + 1;
                    break;
                }
            }
        }
        for (int part = 0; part < 2; part++) {
            const char *a = part ? s : start, *e = part ? z : s;
            if (!a || !e || e <= a)
                continue;
            const char *props = "";
            if (part) {
                if (kind == 1)
                    a += 2, e -= 2, props = "<w:b/>";
                else
                    a += 1, e -= 1, props = "<w:i/>";
            }
            add(b, "<w:r>");
            if (*props)
                addf(b, "<w:rPr>%s</w:rPr>", props);
            add(b, "<w:t xml:space=\"preserve\">");
            esc(b, a, (size_t) (e - a), 0);
            add(b, "</w:t></w:r>");
        }
        if (!kind)
            break;
        s = z;
    }
}

static void para(Buf *b, const char *text, const char *style, int center, int page_break)
{
    add(b, "<w:p>");
    if (*style || center || page_break) {
        add(b, "<w:pPr>");
        if (*style)
            addf(b, "<w:pStyle w:val=\"%s\"/>", style);
        if (center)
            add(b, "<w:jc w:val=\"center\"/>");
        if (page_break)
            add(b, "<w:pageBreakBefore/>");
        add(b, "</w:pPr>");
    }
    docx_runs(b, text);
    add(b, "</w:p>");
}

static int write_docx(const char *path, const char *title, Ch *c, int n, char *why, size_t wn)
{
    char dir[] = "/tmp/aicove-docx-XXXXXX";
    if (!mkdtemp(dir)) {
        snprintf(why, wn, "%s", _("Couldn't write it there."));
        return -1;
    }
    Buf body = { 0 };
    para(&body, title, "Title", 0, 0);
    for (int i = 0; i < n; i++) {
        para(&body, c[i].title, "Heading1", 0, 1);
        char *t = strdup(c[i].body);
        for (char *save = NULL, *l = t ? strtok_r(t, "\n", &save) : NULL; l; l = strtok_r(NULL, "\n", &save)) {
            while (isspace((unsigned char) *l))
                l++;
            size_t k = strlen(l);
            while (k && isspace((unsigned char) l[k - 1]))
                l[--k] = 0;
            if (!*l)
                continue;
            if (!strcmp(l, "* * *")) {
                para(&body, "* * *", "", 1, 0);
            } else if (*l == '>') {
                l++;
                if (isspace((unsigned char) *l))
                    l++;
                para(&body, l, "Quote", 0, 0);
            } else {
                int h = 0;
                while (l[h] == '#' && h < 6)
                    h++;
                if (h && isspace((unsigned char) l[h])) {
                    const char *x = l + h;
                    while (isspace((unsigned char) *x))
                        x++;
                    para(&body, x, "Heading2", 0, 0);
                } else {
                    para(&body, l, "", 0, 0);
                }
            }
        }
        free(t);
    }
    const char *ns = "xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\"";
    Buf st = { 0 };
    addf(&st, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?><w:styles %s>", ns);
    add(&st, "<w:docDefaults><w:rPrDefault><w:rPr><w:rFonts w:ascii=\"Georgia\" w:hAnsi=\"Georgia\"/><w:sz w:val=\"24\"/>"
             "</w:rPr></w:rPrDefault><w:pPrDefault><w:pPr><w:spacing w:after=\"160\" w:line=\"300\" w:lineRule=\"auto\"/>"
             "</w:pPr></w:pPrDefault></w:docDefaults>"
             "<w:style w:type=\"paragraph\" w:default=\"1\" w:styleId=\"Normal\"><w:name w:val=\"Normal\"/></w:style>"
             "<w:style w:type=\"paragraph\" w:styleId=\"Title\"><w:name w:val=\"Title\"/><w:pPr><w:jc w:val=\"center\"/>"
             "</w:pPr><w:rPr><w:b/><w:sz w:val=\"48\"/></w:rPr></w:style>"
             "<w:style w:type=\"paragraph\" w:styleId=\"Heading1\"><w:name w:val=\"heading 1\"/><w:pPr><w:jc w:val=\"center\"/>"
             "<w:spacing w:before=\"480\" w:after=\"240\"/><w:outlineLvl w:val=\"0\"/></w:pPr><w:rPr><w:b/><w:sz w:val=\"32\"/></w:rPr></w:style>"
             "<w:style w:type=\"paragraph\" w:styleId=\"Heading2\"><w:name w:val=\"heading 2\"/><w:pPr><w:outlineLvl w:val=\"1\"/>"
             "</w:pPr><w:rPr><w:b/><w:sz w:val=\"28\"/></w:rPr></w:style>"
             "<w:style w:type=\"paragraph\" w:styleId=\"Quote\"><w:name w:val=\"Quote\"/><w:pPr><w:ind w:left=\"720\"/></w:pPr>"
             "<w:rPr><w:i/></w:rPr></w:style></w:styles>");
    Buf doc = { 0 };
    addf(&doc, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?><w:document %s><w:body>%s"
               "<w:sectPr><w:pgSz w:w=\"11906\" w:h=\"16838\"/><w:pgMar w:top=\"1440\" w:right=\"1440\" w:bottom=\"1440\" "
               "w:left=\"1440\"/></w:sectPr></w:body></w:document>", ns, body.s ? body.s : "");
    int bad = put(dir, "[Content_Types].xml",
                  "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?><Types "
                  "xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"><Default Extension=\"rels\" "
                  "ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/><Default Extension=\"xml\" "
                  "ContentType=\"application/xml\"/><Override PartName=\"/word/document.xml\" ContentType=\"application/"
                  "vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml\"/><Override PartName=\"/word/"
                  "styles.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.styles+xml\"/></Types>");
    bad |= put(dir, "_rels/.rels",
               "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?><Relationships xmlns=\"http://"
               "schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"http://schemas."
               "openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"word/document.xml\"/></Relationships>");
    bad |= put(dir, "word/_rels/document.xml.rels",
               "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?><Relationships "
               "xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"http://"
               "schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/></Relationships>");
    bad |= put(dir, "word/styles.xml", st.s ? st.s : "");
    bad |= put(dir, "word/document.xml", doc.s ? doc.s : "");
    free(body.s);
    free(st.s);
    free(doc.s);
    int r = -1;
    if (bad) {
        snprintf(why, wn, "%s", _("Couldn't write it there."));
    } else {
        const char *names[] = { "[Content_Types].xml", "_rels", "word", NULL };
        r = zip_up(dir, path, names, 0, why, wn);
    }
    rm_tree(dir);
    return r;
}

int ex_export(const WrProject *p, int kind, const char *path, const char *author, int only_done, char *why, size_t n)
{
    *why = 0;
    if (kind < 0 || kind >= EX_KINDS)
        return -1;
    Ch *c;
    int k = chapters(p, only_done, &c);
    if (!k) {
        chapters_free(c, k);
        return 0;
    }
    int r = 0;
    if (kind == 3) {
        r = write_epub(path, p->title, c, k, author, why, n);
    } else if (kind == 4) {
        r = write_docx(path, p->title, c, k, why, n);
    } else {
        char *text = kind == 0 ? to_markdown(p->title, c, k) : kind == 1 ? to_plain(p->title, c, k) : to_html(p->title, c, k);
        r = write_text(path, text, why, n);
        free(text);
    }
    chapters_free(c, k);
    return r ? -1 : k;
}
