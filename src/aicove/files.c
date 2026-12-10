/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* File tools for the chat, as AIcove's files.py: a persona with "files: read" or "files: write" may
 * look at the files of this machine and, after a yes from you for every single change, write text
 * files. It cannot run commands. What it may touch is in ~/AIcove/access.txt (persona window →
 * File access…), read again at every call, so a change there counts at once. The model never gets
 * to decide: every path is checked here after symbolic links are followed, the never-list below
 * can't be switched off, and a write only happens after Yes. Every call is logged to
 * ~/.local/state/aicove/access.log (paths only, never contents).
 *
 * The same rules, numbers and answers as there. Not here: read_guide (it reads AIcove's own guide
 * to the AIcove app). The answers that named AIcove's Settings tab name AIcove's File access. */
#define _GNU_SOURCE
#include "files.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* word for word from AIcove's files.py (NO_COMMANDS, HINT, READ_TOOLS without read_guide, WRITE_TOOLS) */
static const char NO_COMMANDS[] =
    "You cannot run commands or change system files. When something has to be run or changed there, explain it and give the user the exact command to run.";
const char FILES_HINT[] =
    "You have tools for the files of this computer; use them when the user asks about files, about this machine or about your notes, instead of guessing. You cannot run commands or change system files. When something has to be run or changed there, explain it and give the user the exact command to run.";
static const char READ_TOOLS[] =
    "[{\"type\": \"function\", \"function\": {\"name\": \"list_folder\", \"description\": \"List what is in a folder of this computer: names, sizes, and which entries are folders.\", \"parameters\": {\"type\": \"object\", \"properties\": {\"path\": {\"type\": \"string\", \"description\": \"The folder, as a full path such as /etc or ~/Documents.\"}}, \"required\": [\"path\"]}}}, {\"type\": \"function\", \"function\": {\"name\": \"read_file\", \"description\": \"Read a text file of this computer (also system files such as /etc/fstab or logs in /var/log). Long files come in parts: the answer says which lines it holds and how to get the next part. You cannot run commands or change system files. When something has to be run or changed there, explain it and give the user the exact command to run.\", \"parameters\": {\"type\": \"object\", \"properties\": {\"path\": {\"type\": \"string\", \"description\": \"The file, as a full path.\"}, \"start_line\": {\"type\": \"integer\", \"description\": \"The first line to return (1 = from the top). 0 = the end of the file: the last max_lines lines, which is what you want for logs.\"}, \"max_lines\": {\"type\": \"integer\", \"description\": \"How many lines to return at most (default 300).\"}}, \"required\": [\"path\"]}}}, {\"type\": \"function\", \"function\": {\"name\": \"find_files\", \"description\": \"Find files by name below a folder, e.g. every file with \\\"fstab\\\" in its name, or *.conf.\", \"parameters\": {\"type\": \"object\", \"properties\": {\"folder\": {\"type\": \"string\", \"description\": \"Where to look, as a full path. Everything below it is searched.\"}, \"name\": {\"type\": \"string\", \"description\": \"Part of the file name, or a pattern with * and ?.\"}}, \"required\": [\"folder\", \"name\"]}}}, {\"type\": \"function\", \"function\": {\"name\": \"search_text\", \"description\": \"Find the lines that contain a text, in the text files below a folder (like grep -ri). Upper and lower case don't matter.\", \"parameters\": {\"type\": \"object\", \"properties\": {\"folder\": {\"type\": \"string\", \"description\": \"Where to look, as a full path. Everything below it is searched.\"}, \"text\": {\"type\": \"string\", \"description\": \"The text to look for.\"}, \"name\": {\"type\": \"string\", \"description\": \"Only look in files whose name matches this, e.g. *.conf. Leave out for all files.\"}}, \"required\": [\"folder\", \"text\"]}}}, {\"type\": \"function\", \"function\": {\"name\": \"my_folder\", \"description\": \"Your own folder on this computer, which only you have. Its knowledge folder holds files the user gave you to work from; its notes folder holds your notes from earlier chats. You remember nothing from earlier chats except what is written there, so look here when the user refers to earlier work, to your notes, or to documents they gave you. Returns the folder's path and the list of its files; read them with read_file or search them with search_text.\", \"parameters\": {\"type\": \"object\", \"properties\": {}, \"required\": []}}}]";
static const char WRITE_TOOLS[] =
    "[{\"type\": \"function\", \"function\": {\"name\": \"write_file\", \"description\": \"Create a text file, or replace the whole text of one, in a folder the user allowed for writing. The user is shown the change and has to approve it first. For a small change to an existing file use edit_file instead.\", \"parameters\": {\"type\": \"object\", \"properties\": {\"path\": {\"type\": \"string\", \"description\": \"The file, as a full path.\"}, \"content\": {\"type\": \"string\", \"description\": \"The complete new text of the file.\"}}, \"required\": [\"path\", \"content\"]}}}, {\"type\": \"function\", \"function\": {\"name\": \"edit_file\", \"description\": \"Change one place in an existing text file: old_text is replaced by new_text. old_text must be copied exactly from the file and occur in it exactly once, so include enough of the surrounding lines. The user is shown the change and has to approve it first.\", \"parameters\": {\"type\": \"object\", \"properties\": {\"path\": {\"type\": \"string\", \"description\": \"The file, as a full path.\"}, \"old_text\": {\"type\": \"string\", \"description\": \"The exact text that is there now.\"}, \"new_text\": {\"type\": \"string\", \"description\": \"The text that goes in its place.\"}}, \"required\": [\"path\", \"old_text\", \"new_text\"]}}}]";

/* "System files": what can be read when the setting is on. Never written. */
static const char *const SYSTEM_ROOTS[] = { "/etc", "/var/log", "/var/lib", "/proc", "/sys", "/usr", "/boot", "/opt",
                                            "/lib", "/lib64", "/bin", "/sbin", NULL };
/* Never read, never written, whatever the settings say (in the home folder; then two others). */
static const char *const NEVER_HOME[] = { ".password-store", ".gnupg", ".ssh", ".mozilla", ".config/mozilla",
                                          ".config/chromium", ".config/google-chrome", ".config/BraveSoftware",
                                          ".local/share/keyrings", ".claude", ".cache", ".aws", ".kube", ".docker",
                                          ".config/gh", NULL };
static const char *const NEVER_NAMES[] = { "id_rsa*", "id_dsa*", "id_ecdsa*", "id_ed25519*", "ssh_host_*key", "*.pem",
                                           "*.key", "*.p12", "*.pfx", "*.kdbx", "*.gpg", "*.asc", ".netrc", ".pgpass",
                                           ".my.cnf", ".git-credentials", ".env", ".env.*", "shadow", "shadow-",
                                           "gshadow", "gshadow-", "sudoers", "*secret*", "*password*", "*credential*",
                                           "wpa_supplicant*.conf", "*_history", "webui.db", NULL };
/* Never written: places where a file is run later (that would be running commands by the back door). */
static const char *const NO_WRITE_HOME[] = { "bin", ".local/bin", NULL };

#define MAX_BYTES 2000000           /* of one file that is looked at */
#define MAX_OUTPUT 24000            /* characters handed back to the model in one answer */
#define MAX_LINE 1000
/* The parts of a persona's folder that are its own to read and write; its persona file and chats are not. */
static const char *const OWN_PARTS[] = { "knowledge", "notes", NULL };
#define WHERE_SET "AIcove, File access"

/* ---- text ---- */
typedef struct {
    char *s;
    size_t len, cap;
} Buf;

static void put(Buf *b, const char *s, size_t n)
{
    if (b->len + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 1024;
        while (b->len + n + 1 > cap)
            cap *= 2;
        char *t = realloc(b->s, cap);
        if (!t)
            return;
        b->s = t;
        b->cap = cap;
    }
    memcpy(b->s + b->len, s, n);
    b->len += n;
    b->s[b->len] = 0;
}

static void puts_(Buf *b, const char *s) { put(b, s, strlen(s)); }

static void putf(Buf *b, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void putf(Buf *b, const char *fmt, ...)
{
    char *t = NULL;
    va_list ap;
    va_start(ap, fmt);
    int n = vasprintf(&t, fmt, ap);
    va_end(ap);
    if (n >= 0)
        put(b, t, (size_t) n);
    free(t);
}

static char *take(Buf *b) { return b->s ? b->s : strdup(""); }

static char *fmt(const char *f, ...) __attribute__((format(printf, 1, 2)));
static char *fmt(const char *f, ...)
{
    char *t = NULL;
    va_list ap;
    va_start(ap, f);
    if (vasprintf(&t, f, ap) < 0)
        t = NULL;
    va_end(ap);
    return t ? t : strdup("");
}

static size_t chars(const char *s, size_t len)
{
    size_t n = 0;
    for (size_t i = 0; i < len; i++)
        n += ((unsigned char) s[i] & 0xC0) != 0x80;
    return n;
}

static size_t first_chars(const char *s, size_t len, size_t n)
{
    size_t i = 0;
    for (; i < len && n; n--) {
        i++;
        while (i < len && ((unsigned char) s[i] & 0xC0) == 0x80)
            i++;
    }
    return i;
}

static void lower_ascii(char *s)
{
    for (; *s; s++)
        if (*s >= 'A' && *s <= 'Z')
            *s += 32;
}

/* ---- paths ---- */
static const char *home(void)
{
    const char *h = getenv("HOME");
    return h && *h ? h : "/";
}

/* os.path.realpath(os.path.expanduser(path)): links followed as far as the path exists */
static void real(const char *path, char *out, size_t n)
{
    char p[PATH_MAX * 2];
    if (path[0] == '~' && (path[1] == '/' || !path[1]))
        snprintf(p, sizeof p, "%s%s", home(), path + 1);
    else if (path[0] != '/') {
        char cwd[PATH_MAX];
        snprintf(p, sizeof p, "%s/%s", getcwd(cwd, sizeof cwd) ? cwd : "/", path);
    } else
        snprintf(p, sizeof p, "%s", path);
    char head[PATH_MAX * 2], resolved[PATH_MAX];
    const char *tail = "";              /* the part that isn't there: kept as written */
    snprintf(head, sizeof head, "%s", p);
    while (!realpath(head, resolved)) {
        char *slash = strrchr(head, '/');
        if (!slash || slash == head) {
            tail = p + (slash ? 1 : 0);
            snprintf(resolved, sizeof resolved, "/");
            break;
        }
        *slash = 0;
        tail = p + (slash - head) + 1;
    }
    /* the rest, with "." and ".." as they read */
    char joined[PATH_MAX * 3];
    snprintf(joined, sizeof joined, "%s/%s", resolved, tail);
    char *parts[512];
    int np = 0;
    for (char *save = NULL, *c = strtok_r(joined, "/", &save); c && np < 512; c = strtok_r(NULL, "/", &save)) {
        if (!strcmp(c, "."))
            continue;
        if (!strcmp(c, "..")) {
            if (np)
                np--;
            continue;
        }
        parts[np++] = c;
    }
    size_t l = 0;
    out[0] = 0;
    for (int i = 0; i < np && l + 2 < n; i++)
        l += (size_t) snprintf(out + l, n - l, "/%s", parts[i]);
    if (!np)
        snprintf(out, n, "/");
}

typedef struct {
    char **v;
    int n, cap;
} List;

static void add(List *l, const char *s)
{
    if (l->n == l->cap) {
        char **t = realloc(l->v, sizeof *t * (size_t) (l->cap = l->cap ? l->cap * 2 : 16));
        if (!t)
            return;
        l->v = t;
    }
    l->v[l->n++] = strdup(s);
}

static void list_free(List *l)
{
    for (int i = 0; i < l->n; i++)
        free(l->v[i]);
    free(l->v);
    *l = (List) { 0 };
}

typedef struct {
    char own[PATH_MAX];             /* the persona's folder ("" none) */
    List read, write, never_dirs, never_names;
    int system;
} Rules;

void files_access_path(char *out, size_t n)
{
    char dir[1024];
    personas_dir(dir, sizeof dir);
    char *slash = strrchr(dir, '/');        /* ~/AIcove/personas → ~/AIcove */
    if (slash)
        *slash = 0;
    snprintf(out, n, "%s/access.txt", dir);
}

void files_access_load(FilesAccess *a)
{
    memset(a, 0, sizeof *a);
    char path[1100], line[1200];
    files_access_path(path, sizeof path);
    FILE *f = fopen(path, "re");
    while (f && fgets(line, sizeof line, f)) {
        line[strcspn(line, "\n")] = 0;
        char *colon = strchr(line, ':');
        if (line[0] == '#' || !colon)
            continue;
        *colon = 0;
        char *v = colon + 1;
        sx_trim(line);
        sx_trim(v);
        char *into = !strcmp(line, "read") ? a->read : !strcmp(line, "write") ? a->write :
                     !strcmp(line, "never") ? a->never : NULL;
        if (into && *v) {
            size_t l = strlen(into);
            snprintf(into + l, sizeof a->read - l, "%s%s", l ? "\n" : "", v);
        } else if (!strcmp(line, "system"))
            a->system = !strcmp(v, "on");
    }
    if (f)
        fclose(f);
}

int files_access_save(const FilesAccess *a)
{
    Buf b = { 0 };
    puts_(&b, "# What personas with file access may reach (AIcove: persona window, File access…).\n"
              "# read: a folder they may read; write: one they may also write in (each change asks first);\n"
              "# never: a folder or a name pattern (*.sql) never read; system: on lets them read /etc, /var/log …\n");
    const char *keys[] = { "read", "write", "never" }, *vals[] = { a->read, a->write, a->never };
    for (int k = 0; k < 3; k++) {
        char copy[2048];
        snprintf(copy, sizeof copy, "%s", vals[k]);
        for (char *save = NULL, *l = strtok_r(copy, "\n,", &save); l; l = strtok_r(NULL, "\n,", &save)) {
            sx_trim(l);
            if (*l)
                putf(&b, "%s: %s\n", keys[k], l);
        }
    }
    putf(&b, "system: %s\n", a->system ? "on" : "off");
    char path[1100];
    files_access_path(path, sizeof path);
    int err = text_write(path, b.s ? b.s : "");
    free(b.s);
    return err;
}

/* the persona's folder, when it is one */
static void own_folder(const Persona *p, char *out, size_t n)
{
    char pf[1300];
    struct stat st;
    snprintf(pf, sizeof pf, "%s/persona.txt", p->dir);
    if (p && *p->dir && stat(pf, &st) == 0 && S_ISREG(st.st_mode))
        real(p->dir, out, n);
    else
        *out = 0;
}

static void rules(const Persona *p, Rules *r)
{
    memset(r, 0, sizeof *r);
    FilesAccess a;
    files_access_load(&a);
    char buf[PATH_MAX + 64];
    const char *srcs[] = { a.read, a.write };
    List *dst[] = { &r->read, &r->write };
    for (int k = 0; k < 2; k++) {
        char copy[2048];
        snprintf(copy, sizeof copy, "%s", srcs[k]);
        for (char *save = NULL, *l = strtok_r(copy, "\n", &save); l; l = strtok_r(NULL, "\n", &save))
            if (*sx_trim(l)) {
                real(l, buf, sizeof buf);
                add(dst[k], buf);
            }
    }
    r->system = a.system;
    /* A persona's knowledge and notes are always its to read and to write in. */
    if (p)
        own_folder(p, r->own, sizeof r->own);
    for (int i = 0; *r->own && OWN_PARTS[i]; i++) {
        snprintf(buf, sizeof buf, "%s/%s", r->own, OWN_PARTS[i]);
        add(&r->write, buf);
    }
    for (int i = 0; NEVER_HOME[i]; i++) {
        snprintf(buf, sizeof buf, "%s/%s", home(), NEVER_HOME[i]);
        add(&r->never_dirs, buf);
    }
    add(&r->never_dirs, "/etc/ssl/private");
    add(&r->never_dirs, "/root");
    real("~/.password-store", buf, sizeof buf);
    add(&r->never_dirs, buf);
    for (int i = 0; NEVER_NAMES[i]; i++)
        add(&r->never_names, NEVER_NAMES[i]);
    char copy[2048];
    snprintf(copy, sizeof copy, "%s", a.never);
    for (char *save = NULL, *l = strtok_r(copy, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
        if (!*sx_trim(l))
            continue;
        if (strchr(l, '/') || l[0] == '~') {
            real(l, buf, sizeof buf);
            add(&r->never_dirs, buf);
        } else
            add(&r->never_names, l);
    }
}

static void rules_free(Rules *r)
{
    list_free(&r->read);
    list_free(&r->write);
    list_free(&r->never_dirs);
    list_free(&r->never_names);
}

static int inside_one(const char *path, const char *root)
{
    size_t l = strlen(root);
    while (l > 1 && root[l - 1] == '/')
        l--;
    return !strcmp(path, root) || (!strncmp(path, root, l) && path[l] == '/') || (l == 1 && root[0] == '/');
}

static int inside(const char *path, const List *roots)
{
    for (int i = 0; i < roots->n; i++)
        if (inside_one(path, roots->v[i]))
            return 1;
    return 0;
}

static int inside_list(const char *path, const char *const *roots)
{
    for (int i = 0; roots[i]; i++)
        if (inside_one(path, roots[i]))
            return 1;
    return 0;
}

/* Why this path is off limits for good, or NULL. */
static const char *never(const char *path, const Rules *r)
{
    for (int i = 0; i < r->never_dirs.n; i++) {
        const char *d = r->never_dirs.v[i];
        char dstar[PATH_MAX + 4];
        size_t l = strlen(d);
        while (l > 1 && d[l - 1] == '/')
            l--;
        snprintf(dstar, sizeof dstar, "%.*s/*", (int) l, d);
        if (inside_one(path, d) || !fnmatch(d, path, 0) || !fnmatch(dstar, path, 0))
            return "it is in a place that holds keys or passwords";
    }
    char copy[PATH_MAX];
    snprintf(copy, sizeof copy, "%s", path);
    for (char *save = NULL, *part = strtok_r(copy, "/", &save); part; part = strtok_r(NULL, "/", &save)) {
        char low[NAME_MAX + 1];
        snprintf(low, sizeof low, "%s", part);
        lower_ascii(low);
        for (int i = 0; i < r->never_names.n; i++) {
            char pat[512];
            snprintf(pat, sizeof pat, "%s", r->never_names.v[i]);
            lower_ascii(pat);
            if (!fnmatch(pat, low, 0))
                return "its name says it holds keys or passwords";
        }
    }
    return NULL;
}

/* "/x/y" in path as whole parts (a "/.ssh" in "/home/you/.ssh/known_hosts", not in "/a/.sshd") */
static int has_parts(const char *path, const char *parts)
{
    size_t l = strlen(parts);
    for (const char *at = strstr(path, parts); at; at = strstr(at + 1, parts))
        if ((at == path || at[-1] == '/' || parts[0] == '/') && (at[l] == '/' || !at[l]))
            return 1;
    return 0;
}

const char *files_never_anywhere(const char *path)
{
    static const char *const MORE_DIRS[] = { "/etc/ssl/private", "/root", "/etc/openvpn", "/etc/wireguard", NULL };
    static const char *const MORE_NAMES[] = { "*.ovpn", NULL };
    static const char KEYS[] = "it is in a place that holds keys or passwords";
    static const char NAME[] = "its name says it holds keys or passwords";
    if (inside_list(path, MORE_DIRS))
        return KEYS;
    char seg[PATH_MAX];
    for (int i = 0; NEVER_HOME[i]; i++) {
        snprintf(seg, sizeof seg, "/%s", NEVER_HOME[i]);
        if (has_parts(path, seg))
            return KEYS;
    }
    if (!strncmp(path, "/proc/", 6)) {     /* single programs' files (their environment, memory) */
        const char *q = path + 6;
        size_t n = strcspn(q, "/");
        int digits = n > 0;
        for (size_t i = 0; i < n; i++)
            digits = digits && q[i] >= '0' && q[i] <= '9';
        if (digits || (n == 4 && !strncmp(q, "self", 4)) || (n == 11 && !strncmp(q, "thread-self", 11)))
            return "the files of single running programs in /proc are not readable";
    }
    FilesAccess a;
    files_access_load(&a);
    List names = { 0 };
    for (int i = 0; NEVER_NAMES[i]; i++)
        add(&names, NEVER_NAMES[i]);
    for (int i = 0; MORE_NAMES[i]; i++)
        add(&names, MORE_NAMES[i]);
    const char *why = NULL;
    for (char *save = NULL, *l = strtok_r(a.never, "\n", &save); l && !why; l = strtok_r(NULL, "\n", &save)) {
        if (!*sx_trim(l))
            continue;
        if (l[0] == '/')                   /* a place: there too */
            why = inside_one(path, l) ? KEYS : NULL;
        else if (l[0] == '~' && l[1] == '/') {      /* in a home folder: in any */
            snprintf(seg, sizeof seg, "/%s", l + 2);
            why = has_parts(path, seg) ? KEYS : NULL;
        } else if (!strchr(l, '/'))
            add(&names, l);
    }
    char copy[PATH_MAX];
    snprintf(copy, sizeof copy, "%s", path);
    for (char *save = NULL, *part = strtok_r(copy, "/", &save); part && !why; part = strtok_r(NULL, "/", &save)) {
        char low[NAME_MAX + 1];
        snprintf(low, sizeof low, "%s", part);
        lower_ascii(low);
        for (int i = 0; i < names.n && !why; i++) {
            char pat[512];
            snprintf(pat, sizeof pat, "%s", names.v[i]);
            lower_ascii(pat);
            if (!fnmatch(pat, low, 0))
                why = NAME;
        }
    }
    list_free(&names);
    return why;
}

static char *readable_places(const Rules *r)
{
    Buf b = { 0 };
    for (int i = 0; i < r->write.n; i++)
        putf(&b, "%s%s", b.len ? "; " : "", r->write.v[i]);
    for (int i = 0; i < r->read.n; i++)
        putf(&b, "%s%s", b.len ? "; " : "", r->read.v[i]);
    if (r->system) {
        putf(&b, "%ssystem files (", b.len ? "; " : "");
        for (int i = 0; SYSTEM_ROOTS[i]; i++)
            putf(&b, "%s%s", i ? ", " : "", SYSTEM_ROOTS[i]);
        puts_(&b, ")");
    }
    if (!b.len)
        puts_(&b, "nothing — the user has not allowed any folder yet (" WHERE_SET ")");
    return take(&b);
}

static char *why_not_read(const char *path, const Rules *r)
{
    const char *reason = never(path, r);
    if (reason)
        return fmt("Not allowed: %s can never be read, %s. Don't look for another way; tell the user.", path, reason);
    if (inside(path, &r->write) || inside(path, &r->read))
        return NULL;
    if (r->system && inside_list(path, SYSTEM_ROOTS)) {
        if (!strncmp(path, "/proc/", 6)) {
            const char *p = path + 6;
            size_t n = strcspn(p, "/");
            int digits = n > 0;
            for (size_t i = 0; i < n; i++)
                digits = digits && p[i] >= '0' && p[i] <= '9';
            if (digits || (n == 4 && !strncmp(p, "self", 4)) || (n == 11 && !strncmp(p, "thread-self", 11)))
                return strdup("Not allowed: the files of single running programs in /proc are not readable.");
        }
        return NULL;
    }
    char *places = readable_places(r), *t = fmt("Not allowed: %s is outside what you may read. You may read: %s.", path, places);
    free(places);
    return t;
}

static char *why_not_write(const char *path, const Rules *r)
{
    const char *reason = never(path, r);
    if (reason)
        return fmt("Not allowed: %s can never be written, %s.", path, reason);
    const char *root = NULL;
    for (int i = 0; i < r->write.n && !root; i++)
        if (inside_one(path, r->write.v[i]))
            root = r->write.v[i];
    if (!root || !strcmp(path, root)) {
        Buf b = { 0 };
        for (int i = 0; i < r->write.n; i++)
            putf(&b, "%s%s", i ? "; " : "", r->write.v[i]);
        if (!b.len)
            puts_(&b, "nowhere — the user has not allowed a folder for writing (" WHERE_SET ")");
        char *places = take(&b), *t = fmt("Not allowed: you may only write inside: %s. %s", places, NO_COMMANDS);
        free(places);
        return t;
    }
    char nw[PATH_MAX];
    int hidden = 0;
    for (int i = 0; NO_WRITE_HOME[i] && !hidden; i++) {
        snprintf(nw, sizeof nw, "%s/%s", home(), NO_WRITE_HOME[i]);
        hidden = inside_one(path, nw);
    }
    char rest[PATH_MAX];
    snprintf(rest, sizeof rest, "%s", path + strlen(root));
    for (char *save = NULL, *part = strtok_r(rest, "/", &save); part && !hidden; part = strtok_r(NULL, "/", &save))
        hidden = part[0] == '.';
    if (hidden)
        return fmt("Not allowed: hidden files and folders, and folders of programs, are not written. %s", NO_COMMANDS);
    struct stat st;
    if (stat(path, &st) != 0)
        return NULL;
    if (!S_ISREG(st.st_mode))
        return fmt("Not allowed: %s is not an ordinary file.", path);
    if (st.st_mode & 0111)
        return fmt("Not allowed: %s is a program (it can be run). Propose the change to the user instead.", path);
    return NULL;
}

static void log_call(const Persona *p, const char *what, const char *path, const char *outcome)
{
    const char *st = getenv("XDG_STATE_HOME");
    char dir[1100], file[1200], when[32];
    if (st && *st)
        snprintf(dir, sizeof dir, "%s/aicove", st);
    else
        snprintf(dir, sizeof dir, "%s/.local/state/aicove", home());
    sx_mkdirs(dir, 0700);
    snprintf(file, sizeof file, "%s/access.log", dir);
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S", &tm);
    FILE *f = fopen(file, "ae");
    if (f) {
        fprintf(f, "%s  %-24.24s  %-12s  %-10s  %s\n", when, p ? p->name : "-", what, outcome, path);
        fclose(f);
    }
}

/* the text of a file, or NULL and why not (*note: "" or what was left out). end: of a very big
 * file the last part (logs), else the first */
static char *read_text(const char *path, int end, char **note)
{
    *note = NULL;
    struct stat st;
    if (stat(path, &st) != 0) {
        *note = fmt("Can't read %s: %s.", path, strerror(errno));
        return NULL;
    }
    if (S_ISDIR(st.st_mode)) {
        *note = fmt("%s is a folder — use list_folder.", path);
        return NULL;
    }
    if (!S_ISREG(st.st_mode)) {
        *note = fmt("%s is not an ordinary file.", path);
        return NULL;
    }
    FILE *f = fopen(path, "rbe");
    if (!f) {
        *note = fmt("Can't read %s: %s.", path, strerror(errno));
        return NULL;
    }
    const char *cut = "";
    char *data = malloc(MAX_BYTES + 2);
    size_t got = 0;
    if (data && end && st.st_size > MAX_BYTES) {
        fseeko(f, st.st_size - MAX_BYTES, SEEK_SET);
        got = fread(data, 1, MAX_BYTES, f);
        cut = "last";
        char *nl = memchr(data, '\n', got);
        if (nl) {                       /* from the first whole line on */
            size_t skip = (size_t) (nl - data) + 1;
            memmove(data, data + skip, got - skip);
            got -= skip;
        }
    } else if (data) {
        got = fread(data, 1, MAX_BYTES + 1, f);
        if (got > MAX_BYTES) {
            cut = "first";
            got = MAX_BYTES;
        }
    }
    fclose(f);
    if (!data) {
        *note = fmt("Can't read %s: out of memory.", path);
        return NULL;
    }
    if (memchr(data, 0, got < 8192 ? got : 8192)) {
        free(data);
        *note = fmt("%s is not a text file.", path);
        return NULL;
    }
    data[got] = 0;
    *note = *cut ? fmt(" (only the %s %d MB were looked at)", cut, MAX_BYTES / 1000000) : strdup("");
    return data;
}

/* Files below a folder that may be read, hidden folders left out: cb(path) until it says stop */
typedef int (*Each)(const char *path, void *data);

static int by_name(const void *a, const void *b) { return strcmp(*(char *const *) a, *(char *const *) b); }

static int walk(const char *folder, const Rules *r, int *seen, int limit, Each cb, void *data)
{
    DIR *d = opendir(folder);
    if (!d)
        return 0;
    List files = { 0 }, dirs = { 0 };
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
            continue;
        char full[PATH_MAX];
        snprintf(full, sizeof full, "%s/%s", folder, e->d_name);
        struct stat st;
        if (stat(full, &st) == 0 && S_ISDIR(st.st_mode)) {
            if (e->d_name[0] == '.')
                continue;
            char rp[PATH_MAX];
            real(full, rp, sizeof rp);
            char *why = why_not_read(rp, r);
            if (!why)
                add(&dirs, e->d_name);
            free(why);
        } else
            add(&files, e->d_name);
    }
    closedir(d);
    if (files.n)
        qsort(files.v, (size_t) files.n, sizeof *files.v, by_name);
    if (dirs.n)
        qsort(dirs.v, (size_t) dirs.n, sizeof *dirs.v, by_name);
    int stop = 0;
    for (int i = 0; i < files.n && !stop; i++) {
        if (++*seen > limit) {
            stop = 1;
            break;
        }
        char full[PATH_MAX];
        snprintf(full, sizeof full, "%s/%s", folder, files.v[i]);
        stop = cb(full, data);
    }
    for (int i = 0; i < dirs.n && !stop; i++) {
        char full[PATH_MAX];
        snprintf(full, sizeof full, "%s/%s", folder, dirs.v[i]);
        stop = walk(full, r, seen, limit, cb, data);
    }
    list_free(&files);
    list_free(&dirs);
    return stop;
}

/* ---- the reading tools ---- */
static char *do_read(const char *given, long start, long max_lines, const Rules *r, const char **outcome)
{
    char path[PATH_MAX];
    real(given, path, sizeof path);
    char *refusal = why_not_read(path, r);
    if (refusal) {
        *outcome = "refused";
        return refusal;
    }
    long count = max_lines < 1 ? 1 : max_lines > 2000 ? 2000 : max_lines;
    char *note, *text = read_text(path, start < 1, &note);
    if (!text) {
        *outcome = "failed";
        return note;
    }
    /* the lines; a last empty one (after the last newline) isn't one */
    int nl = 0, cap = 1024;
    char **lines = malloc(sizeof *lines * (size_t) cap);
    for (char *p = text; lines;) {
        char *e = strchr(p, '\n');
        if (e)
            *e = 0;
        if (nl == cap) {
            char **m = realloc(lines, sizeof *m * (size_t) (cap *= 2));
            if (!m)
                break;
            lines = m;
        }
        lines[nl++] = p;
        if (!e)
            break;
        p = e + 1;
    }
    if (nl && !*lines[nl - 1])
        nl--;
    /* start_line below 1 = the end of the file. */
    if (start < 1)
        start = nl - count + 1 > 1 ? nl - count + 1 : 1;
    Buf out = { 0 };
    long used = 0, last = start - 1;
    long stop = start + count - 1 < nl ? start + count - 1 : nl;
    for (long number = start; number <= stop; number++) {
        const char *line = lines[number - 1];
        size_t len = strlen(line), lc = chars(line, len);
        char *shown = NULL;
        if (lc > MAX_LINE) {
            shown = fmt("%.*s […line cut]", (int) first_chars(line, len, MAX_LINE), line);
            line = shown;
            lc = chars(line, strlen(line));
        }
        if (used + (long) lc > MAX_OUTPUT) {
            free(shown);
            break;
        }
        if (out.len || number > start)
            put(&out, "\n", 1);
        puts_(&out, line);
        free(shown);
        used += (long) lc + 1;
        last = number;
    }
    Buf head = { 0 };
    putf(&head, "%s: lines %ld-%ld of %d%s", path, start, last, nl, note);
    if (last < nl)
        putf(&head, ". More: call again with start_line=%ld", last + 1);
    putf(&head, "\n%s", out.s ? out.s : "");
    free(out.s);
    free(note);
    free(lines);
    free(text);
    *outcome = "ok";
    return take(&head);
}

static int by_lower(const void *a, const void *b)
{
    char x[NAME_MAX + 1], y[NAME_MAX + 1];
    snprintf(x, sizeof x, "%s", *(char *const *) a);
    snprintf(y, sizeof y, "%s", *(char *const *) b);
    lower_ascii(x);
    lower_ascii(y);
    return strcmp(x, y);
}

static char *do_list(const char *given, const Rules *r, const char **outcome)
{
    char path[PATH_MAX];
    real(given, path, sizeof path);
    char *refusal = why_not_read(path, r);
    if (refusal) {
        *outcome = "refused";
        return refusal;
    }
    DIR *d = opendir(path);
    if (!d) {
        *outcome = "failed";
        return fmt("Can't list %s: %s.", path, strerror(errno));
    }
    List names = { 0 };
    struct dirent *e;
    while ((e = readdir(d)))
        if (strcmp(e->d_name, ".") && strcmp(e->d_name, ".."))
            add(&names, e->d_name);
    closedir(d);
    if (names.n)
        qsort(names.v, (size_t) names.n, sizeof *names.v, by_lower);
    Buf b = { 0 };
    putf(&b, "%s: %d entries", path, names.n);
    for (int i = 0; i < names.n && i < 400; i++) {
        char full[PATH_MAX * 2 + 2];
        snprintf(full, sizeof full, "%s/%s", path, names.v[i]);
        struct stat st;
        if (stat(full, &st) != 0)
            putf(&b, "\n%s", names.v[i]);
        else if (S_ISDIR(st.st_mode))
            putf(&b, "\n%s/", names.v[i]);
        else
            putf(&b, "\n%s  (%lld bytes)", names.v[i], (long long) st.st_size);
    }
    if (names.n > 400)
        putf(&b, "\n… and %d more", names.n - 400);
    list_free(&names);
    *outcome = "ok";
    return take(&b);
}

static double now_s(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double) t.tv_sec + t.tv_nsec / 1e9;
}

static const char *base_name(const char *p)
{
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}

typedef struct {
    char pattern[600];
    List found;
    double end;
} Find;

static int find_one(const char *path, void *data)
{
    Find *f = data;
    char low[NAME_MAX + 1];
    snprintf(low, sizeof low, "%s", base_name(path));
    lower_ascii(low);
    if (!fnmatch(f->pattern, low, 0)) {
        add(&f->found, path);
        if (f->found.n >= 200)
            return 1;
    }
    return now_s() > f->end;
}

static int has_glob(const char *s) { return strpbrk(s, "*?[") != NULL; }

static char *do_find(const char *given, const char *name, const Rules *r, const char **outcome)
{
    char folder[PATH_MAX];
    real(given, folder, sizeof folder);
    char *refusal = why_not_read(folder, r);
    if (refusal) {
        *outcome = "refused";
        return refusal;
    }
    Find f = { .end = now_s() + 15 };
    char low[512];
    snprintf(low, sizeof low, "%s", name);
    lower_ascii(low);
    if (has_glob(name))
        snprintf(f.pattern, sizeof f.pattern, "%s", low);
    else
        snprintf(f.pattern, sizeof f.pattern, "*%s*", low);
    int seen = 0;
    walk(folder, r, &seen, 20000, find_one, &f);
    Buf b = { 0 };
    putf(&b, "%d file(s) named like %s under %s%s:", f.found.n, name, folder, f.found.n >= 200 ? " (stopped at 200)" : "");
    for (int i = 0; i < f.found.n; i++)
        putf(&b, "\n%s", f.found.v[i]);
    list_free(&f.found);
    *outcome = "ok";
    return take(&b);
}

typedef struct {
    char pattern[600], needle[2048];
    List hits;
    int files;
    double end;
    const Rules *r;
} Search;

static int search_one(const char *path, void *data)
{
    Search *s = data;
    if (now_s() > s->end || s->hits.n >= 60 || s->files >= 4000)
        return 1;
    char low[NAME_MAX + 1], rp[PATH_MAX];
    snprintf(low, sizeof low, "%s", base_name(path));
    lower_ascii(low);
    real(path, rp, sizeof rp);
    if (fnmatch(s->pattern, low, 0) || never(rp, s->r))
        return 0;
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > MAX_BYTES)
        return 0;
    char *note, *content = read_text(path, 0, &note);
    free(note);
    s->files++;
    if (!content)
        return 0;
    int number = 0;
    for (char *line = content; line;) {
        char *e = strchr(line, '\n');
        if (e)
            *e = 0;
        number++;
        char *l2 = strdup(line);
        if (l2) {
            lower_ascii(l2);
            if (strstr(l2, s->needle)) {
                char *a = line, *z = line + strlen(line);     /* line.strip()[:300] */
                while (a < z && (*a == ' ' || *a == '\t' || *a == '\r'))
                    a++;
                while (z > a && (z[-1] == ' ' || z[-1] == '\t' || z[-1] == '\r'))
                    z--;
                char *hit = fmt("%s:%d: %.*s", path, number, (int) first_chars(a, (size_t) (z - a), 300), a);
                add(&s->hits, hit);
                free(hit);
            }
            free(l2);
        }
        if (s->hits.n >= 60)
            break;
        line = e ? e + 1 : NULL;
    }
    free(content);
    return 0;
}

static char *do_search(const char *given, const char *text, const char *name, const Rules *r, const char **outcome)
{
    char folder[PATH_MAX];
    real(given, folder, sizeof folder);
    char *refusal = why_not_read(folder, r);
    if (refusal) {
        *outcome = "refused";
        return refusal;
    }
    const char *t = text;
    while (*t == ' ' || *t == '\t' || *t == '\n')
        t++;
    if (!*t) {
        *outcome = "failed";
        return strdup("Give the text to look for.");
    }
    Search s = { .end = now_s() + 20, .r = r };
    char pat[512];
    snprintf(pat, sizeof pat, "%s", name && *name ? name : "*");
    lower_ascii(pat);
    if (has_glob(pat))
        snprintf(s.pattern, sizeof s.pattern, "%s", pat);
    else
        snprintf(s.pattern, sizeof s.pattern, "*%s*", pat);
    snprintf(s.needle, sizeof s.needle, "%s", text);
    lower_ascii(s.needle);
    int seen = 0;
    walk(folder, r, &seen, 20000, search_one, &s);
    Buf b = { 0 };
    putf(&b, "%d line(s) with \"%s\" under %s%s, %d files looked at:", s.hits.n, text, folder,
         s.hits.n >= 60 ? " (stopped at 60)" : "", s.files);
    for (int i = 0; i < s.hits.n; i++)
        putf(&b, "\n%s", s.hits.v[i]);
    list_free(&s.hits);
    *outcome = "ok";
    return take(&b);
}

typedef struct {
    List rows;
    const Rules *r;
} Own;

static void own_walk(const char *dir, Own *o)
{
    DIR *d = opendir(dir);
    if (!d)
        return;
    List files = { 0 }, dirs = { 0 };
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.')
            continue;
        char full[PATH_MAX];
        snprintf(full, sizeof full, "%s/%s", dir, e->d_name);
        struct stat st;
        if (stat(full, &st) != 0)
            continue;
        add(S_ISDIR(st.st_mode) ? &dirs : &files, e->d_name);
    }
    closedir(d);
    if (files.n)
        qsort(files.v, (size_t) files.n, sizeof *files.v, by_name);
    if (dirs.n)
        qsort(dirs.v, (size_t) dirs.n, sizeof *dirs.v, by_name);
    for (int i = 0; i < files.n; i++) {
        char full[PATH_MAX];
        snprintf(full, sizeof full, "%s/%s", dir, files.v[i]);
        struct stat st;
        if (!never(full, o->r) && stat(full, &st) == 0) {
            char *row = fmt("%s  (%lld bytes)", full, (long long) st.st_size);
            add(&o->rows, row);
            free(row);
        }
    }
    for (int i = 0; i < dirs.n; i++) {
        char full[PATH_MAX];
        snprintf(full, sizeof full, "%s/%s", dir, dirs.v[i]);
        own_walk(full, o);
    }
    list_free(&files);
    list_free(&dirs);
}

static char *do_own(const Rules *r, const char **outcome)
{
    const char *own = r->own;
    if (!*own) {
        *outcome = "none";
        return strdup("Only a persona has a folder of its own; this chat runs on the plain model.");
    }
    Own o = { .r = r };
    for (int i = 0; OWN_PARTS[i]; i++) {
        char dir[PATH_MAX + 64];
        snprintf(dir, sizeof dir, "%s/%s", own, OWN_PARTS[i]);
        if (sx_mkdirs(dir, 0755) != 0) {
            list_free(&o.rows);
            *outcome = "failed";
            return fmt("Can't look into %s: %s.", own, strerror(errno));
        }
        own_walk(dir, &o);
    }
    Buf b = { 0 };
    putf(&b, "Your own folder is %s\n"
             "- %s/knowledge: what the user put there for you to work from\n"
             "- %s/notes: your notes from earlier chats. To remember something for later chats, "
             "write it to a file in there (write_file or edit_file, if you have them; the user approves it).\n\n",
         own, own, own);
    if (!o.rows.n)
        puts_(&b, "It is still empty.");
    else {
        putf(&b, "%d file(s):", o.rows.n);
        for (int i = 0; i < o.rows.n && i < 300; i++)
            putf(&b, "\n%s", o.rows.v[i]);
        if (o.rows.n > 300)
            putf(&b, "\n… and %d more; use list_folder", o.rows.n - 300);
    }
    list_free(&o.rows);
    *outcome = "ok";
    return take(&b);
}

/* ---- writing: shown to you first, then done ---- */
/* What you are shown before saying yes: a new file's start, or the change as diff -U1 shows it */
static char *change_summary(const char *path, const char *old, const char *new)
{
    Buf b = { 0 };
    if (!old) {
        int lines = 1;
        for (const char *p = new; *p; p++)
            lines += *p == '\n';
        putf(&b, "NEW FILE: %s\n%d lines, %zu bytes\n\n", path, lines, strlen(new));
        const char *p = new;
        for (int i = 0; i < 25 && *p; i++) {
            size_t n = strcspn(p, "\n");
            if (i)
                put(&b, "\n", 1);
            put(&b, p, n);
            p += n + (p[n] == '\n');
        }
        if (lines > 25)
            puts_(&b, "\n…");
        return take(&b);
    }
    /* the two into files of ours, diff between them */
    const char *run = getenv("XDG_RUNTIME_DIR");
    char a[1200], z[1200];
    snprintf(a, sizeof a, "%s/aicove-diff-%d-a", run && *run ? run : "/tmp", (int) getpid());
    snprintf(z, sizeof z, "%s/aicove-diff-%d-b", run && *run ? run : "/tmp", (int) getpid());
    const char *texts[] = { old, new }, *names[] = { a, z };
    for (int k = 0; k < 2; k++) {
        int fd = open(names[k], O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (fd >= 0) {
            size_t len = strlen(texts[k]);
            ssize_t w = write(fd, texts[k], len);
            (void) w;
            if (len)                    /* split("\n") sees a last line without one */
                (void) !write(fd, "\n", 1);
            close(fd);
        }
    }
    char *out = NULL;
    char *argv[] = { "diff", "-U1", a, z, NULL };
    sx_run(argv, NULL, NULL, SX_RUN_QUIET, &out);
    unlink(a);
    unlink(z);
    int added = 0, removed = 0, n = 0;
    Buf shown = { 0 };
    const char *p = out ? out : "";
    for (int skip = 0; *p;) {           /* the two lines naming the files go */
        size_t len = strcspn(p, "\n");
        if (skip < 2 && (!strncmp(p, "---", 3) || !strncmp(p, "+++", 3))) {
            skip++;
            p += len + (p[len] == '\n');
            continue;
        }
        if (*p == '+')
            added++;
        else if (*p == '-')
            removed++;
        if (n < 40) {
            if (n)
                put(&shown, "\n", 1);
            put(&shown, p, first_chars(p, len, 200));
        }
        n++;
        p += len + (p[len] == '\n');
    }
    free(out);
    putf(&b, "CHANGE: %s\n%d lines added, %d removed (the old version is kept)\n\n%s%s", path, added, removed,
         shown.s ? shown.s : "", n > 40 ? "\n…" : "");
    free(shown.s);
    return take(&b);
}

static int save(const char *path, const char *old, const char *new)
{
    char dir[PATH_MAX];
    snprintf(dir, sizeof dir, "%s", path);
    char *slash = strrchr(dir, '/');
    if (slash && slash != dir) {
        *slash = 0;
        if (sx_mkdirs(dir, 0755) != 0)
            return errno ? errno : EIO;
    }
    mode_t mode = 0644;
    if (old) {                          /* the old version is kept */
        struct stat st;
        if (stat(path, &st) == 0)
            mode = st.st_mode & 0666;
        const char *sh = getenv("XDG_STATE_HOME");
        char keep[1200], to[1500], when[32];
        if (sh && *sh)
            snprintf(keep, sizeof keep, "%s/aicove/access-backups", sh);
        else
            snprintf(keep, sizeof keep, "%s/.local/state/aicove/access-backups", home());
        sx_mkdirs(keep, 0700);
        time_t now = time(NULL);
        struct tm tm;
        localtime_r(&now, &tm);
        strftime(when, sizeof when, "%Y%m%d-%H%M%S", &tm);
        snprintf(to, sizeof to, "%s/%s-%s", keep, when, base_name(path));
        FILE *f = fopen(to, "we");
        if (f) {
            fputs(old, f);
            fclose(f);
        }
    }
    char tmp[PATH_MAX + 16];
    snprintf(tmp, sizeof tmp, "%s.aicove-new", path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, mode);
    if (fd < 0)
        return errno;
    size_t len = strlen(new);
    ssize_t w = write(fd, new, len);
    int err = w == (ssize_t) len ? 0 : errno ? errno : EIO;
    if (close(fd) != 0 && !err)
        err = errno;
    if (!err && rename(tmp, path) != 0)
        err = errno;
    if (err)
        unlink(tmp);
    return err;
}

struct FilesWrite {
    Persona p;                      /* the name and folder are all that's used */
    char path[PATH_MAX], what[16];
    char *old, *new;                /* old NULL: a new file */
};

static FilesWrite *prepare_change(const Persona *p, const char *given, const char *new, const char *what, char **answer,
                                  char **title, char **message)
{
    Rules r;
    rules(p, &r);
    char path[PATH_MAX];
    real(given, path, sizeof path);
    char *refusal = why_not_write(path, &r);
    rules_free(&r);
    if (refusal) {
        log_call(p, what, path, "refused");
        *answer = refusal;
        return NULL;
    }
    char *old = NULL;
    struct stat st;
    if (lstat(path, &st) == 0) {
        char *note;
        old = read_text(path, 0, &note);
        if (!old) {
            log_call(p, what, path, "failed");
            *answer = note;
            return NULL;
        }
        free(note);
    }
    if (old && !strcmp(old, new)) {
        free(old);
        *answer = fmt("%s already has exactly this text; nothing to do.", path);
        return NULL;
    }
    if (strlen(new) > MAX_BYTES) {
        free(old);
        *answer = fmt("Too big: a file written this way can have at most %d MB.", MAX_BYTES / 1000000);
        return NULL;
    }
    FilesWrite *w = calloc(1, sizeof *w);
    if (!w) {
        free(old);
        *answer = strdup("Out of memory.");
        return NULL;
    }
    snprintf(w->p.name, sizeof w->p.name, "%s", p->name);
    snprintf(w->p.dir, sizeof w->p.dir, "%s", p->dir);
    snprintf(w->path, sizeof w->path, "%s", path);
    snprintf(w->what, sizeof w->what, "%s", what);
    w->old = old;
    w->new = strdup(new);
    *title = fmt("%s wants to write a file", p->name);
    *message = change_summary(path, old, new);
    return w;
}

char *files_commit(FilesWrite *w, int yes)
{
    char *answer;
    if (!yes) {
        log_call(&w->p, w->what, w->path, "declined");
        answer = fmt("The user did not approve writing %s. Nothing was changed. Don't try again unless the user asks.", w->path);
    } else {
        /* What was approved is what is written: the file must not have changed while the question was open. */
        struct stat st;
        char *now = NULL, *note = NULL;
        if (lstat(w->path, &st) == 0)
            now = read_text(w->path, 0, &note);
        free(note);
        Rules r;
        rules(&w->p, &r);
        char *refusal = why_not_write(w->path, &r);
        rules_free(&r);
        int same = (!now && !w->old) || (now && w->old && !strcmp(now, w->old));
        free(now);
        if (!same || refusal) {
            free(refusal);
            log_call(&w->p, w->what, w->path, "failed");
            answer = fmt("%s changed while the question was open. Nothing was written; read it again.", w->path);
        } else {
            int err = save(w->path, w->old, w->new);
            if (err) {
                log_call(&w->p, w->what, w->path, "failed");
                answer = fmt("Can't write %s: %s.", w->path, strerror(err));
            } else {
                int lines = 1;
                for (const char *c = w->new; *c; c++)
                    lines += *c == '\n';
                log_call(&w->p, w->what, w->path, "written");
                answer = fmt("Written: %s (%d lines).%s", w->path, lines, w->old ? " The old version was kept." : "");
            }
        }
    }
    free(w->old);
    free(w->new);
    free(w);
    return answer;
}

/* ---- the tools as the model sees them ---- */
SxJson *files_tools(const char *files)
{
    if (!files || (strcmp(files, "read") && strcmp(files, "write")))
        return NULL;
    SxJson *t = sx_json_parse(READ_TOOLS, (size_t) -1, NULL);
    if (!strcmp(files, "write")) {
        SxJson *w = sx_json_parse(WRITE_TOOLS, (size_t) -1, NULL);
        for (size_t i = 0; i < sx_json_len(w); i++) {
            char *s = sx_json_write(sx_json_at(w, i), 0);
            sx_json_push(t, s ? sx_json_parse(s, (size_t) -1, NULL) : sx_json_new_object());
            free(s);
        }
        sx_json_free(w);
    }
    return t;
}

static const char *const NAMES[] = { "list_folder", "read_file", "find_files", "search_text", "my_folder",
                                     "write_file", "edit_file", NULL };

int files_is_tool(const char *name)
{
    for (int i = 0; name && NAMES[i]; i++)
        if (!strcmp(name, NAMES[i]))
            return 1;
    return 0;
}

int files_is_write(const char *name)
{
    return name && (!strcmp(name, "write_file") || !strcmp(name, "edit_file"));
}

static int allowed(const Persona *p, const char *name)
{
    if (!strcmp(p->files, "write"))
        return files_is_tool(name);
    if (!strcmp(p->files, "read"))
        return files_is_tool(name) && !files_is_write(name);
    return 0;
}

/* the arguments as an object, or NULL and why */
static SxJson *args_of(const char *arguments, char **why)
{
    SxJson *a = sx_json_parse(arguments && *arguments ? arguments : "{}", (size_t) -1, NULL);
    if (!a || !sx_json_is(a, SX_JSON_OBJECT)) {
        sx_json_free(a);
        *why = strdup("The arguments were not valid JSON. Call the tool again with proper arguments.");
        return NULL;
    }
    return a;
}

/* a text argument (a number is taken as its digits), NULL when it isn't there */
static const char *text_arg(SxJson *a, const char *key, char *buf, size_t n)
{
    SxJson *v = sx_json_get(a, key);
    if (!v || sx_json_is(v, SX_JSON_NULL))
        return NULL;
    const char *s = sx_json_str(v);
    if (s)
        return s;
    snprintf(buf, n, "%lld", (long long) sx_json_int(v, 0));
    return buf;
}

/* a whole number (int()): missing → dflt; "or" fallback when 0/None (or_dflt) */
static int int_arg(SxJson *a, const char *key, long dflt, int zero_is_unset, long *out, char **why, const char *name)
{
    SxJson *v = sx_json_get(a, key);
    if (!v || sx_json_is(v, SX_JSON_NULL)) {
        *out = dflt;
        return 1;
    }
    const char *s = sx_json_str(v);
    long n;
    if (s) {
        char *end;
        n = strtol(s, &end, 10);
        while (*end == ' ')
            end++;
        if (!*s || *end) {
            *why = fmt("Wrong argument for %s: invalid literal for int() with base 10: '%s'.", name, s);
            return 0;
        }
    } else
        n = (long) sx_json_int(v, 0);
    *out = zero_is_unset && !n ? dflt : n;
    return 1;
}

static char *missing(const char *key, const char *name)
{
    return fmt("Missing argument '%s' for %s.", key, name);
}

char *files_run(const Persona *p, const char *name, const char *arguments)
{
    if (!allowed(p, name))
        return fmt("There is no tool called %s for you.", name);
    char *why = NULL;
    SxJson *a = args_of(arguments, &why);
    if (!a)
        return why;
    Rules r;
    rules(p, &r);
    const char *outcome = "ok";
    char *text = NULL, b1[64], b2[64], b3[64];
    char rp[PATH_MAX];
    if (!strcmp(name, "list_folder")) {
        const char *path = text_arg(a, "path", b1, sizeof b1);
        if (!path)
            text = missing("path", name);
        else {
            text = do_list(path, &r, &outcome);
            real(path, rp, sizeof rp);
            log_call(p, "list", rp, outcome);
        }
    } else if (!strcmp(name, "read_file")) {
        const char *path = text_arg(a, "path", b1, sizeof b1);
        long start, max;
        if (!path)
            text = missing("path", name);
        else if (!int_arg(a, "start_line", 1, 0, &start, &why, name) || !int_arg(a, "max_lines", 300, 1, &max, &why, name))
            text = why;
        else {
            text = do_read(path, start, max, &r, &outcome);
            real(path, rp, sizeof rp);
            log_call(p, "read", rp, outcome);
        }
    } else if (!strcmp(name, "find_files")) {
        const char *folder = text_arg(a, "folder", b1, sizeof b1), *nm = text_arg(a, "name", b2, sizeof b2);
        if (!folder)
            text = missing("folder", name);
        else if (!nm)
            text = missing("name", name);
        else {
            text = do_find(folder, nm, &r, &outcome);
            real(folder, rp, sizeof rp);
            log_call(p, "find", rp, outcome);
        }
    } else if (!strcmp(name, "search_text")) {
        const char *folder = text_arg(a, "folder", b1, sizeof b1), *tx = text_arg(a, "text", b2, sizeof b2),
                   *nm = text_arg(a, "name", b3, sizeof b3);
        if (!folder)
            text = missing("folder", name);
        else if (!tx)
            text = missing("text", name);
        else {
            text = do_search(folder, tx, nm && *nm ? nm : "*", &r, &outcome);
            real(folder, rp, sizeof rp);
            log_call(p, "search", rp, outcome);
        }
    } else if (!strcmp(name, "my_folder")) {
        text = do_own(&r, &outcome);
        log_call(p, "own folder", *r.own ? r.own : "-", outcome);
    } else
        text = fmt("There is no tool called %s for you.", name);
    rules_free(&r);
    sx_json_free(a);
    return text ? text : strdup("");
}

FilesWrite *files_prepare(const Persona *p, const char *name, const char *arguments, char **answer,
                          char **title, char **message)
{
    *answer = *title = *message = NULL;
    if (!allowed(p, name)) {
        *answer = fmt("There is no tool called %s for you.", name);
        return NULL;
    }
    char *why = NULL;
    SxJson *a = args_of(arguments, &why);
    if (!a) {
        *answer = why;
        return NULL;
    }
    char b1[64], b2[64], b3[64];
    const char *path = text_arg(a, "path", b1, sizeof b1);
    FilesWrite *w = NULL;
    if (!strcmp(name, "write_file")) {
        const char *content = text_arg(a, "content", b2, sizeof b2);
        if (!path)
            *answer = missing("path", name);
        else if (!content)
            *answer = missing("content", name);
        else
            w = prepare_change(p, path, content, "write", answer, title, message);
    } else {
        const char *old_text = text_arg(a, "old_text", b2, sizeof b2), *new_text = text_arg(a, "new_text", b3, sizeof b3);
        if (!path)
            *answer = missing("path", name);
        else if (!old_text)
            *answer = missing("old_text", name);
        else if (!new_text)
            *answer = missing("new_text", name);
        else {
            Rules r;
            rules(p, &r);
            char full[PATH_MAX];
            real(path, full, sizeof full);
            char *refusal = why_not_write(full, &r);
            rules_free(&r);
            if (refusal) {
                log_call(p, "edit", full, "refused");
                *answer = refusal;
            } else {
                char *note, *text = read_text(full, 0, &note);
                if (!text)
                    *answer = note;
                else {
                    free(note);
                    int count = 0;
                    size_t ol = strlen(old_text);
                    for (const char *c = text; ol && (c = strstr(c, old_text)); c += ol)
                        count++;
                    if (count != 1)
                        *answer = fmt("old_text was found %d times in %s; it has to be there exactly once. "
                                      "Read the file and copy the text exactly, with enough lines around it.", count, full);
                    else {
                        const char *at = strstr(text, old_text);
                        char *changed = fmt("%.*s%s%s", (int) (at - text), text, new_text, at + ol);
                        w = prepare_change(p, full, changed, "write", answer, title, message);
                        free(changed);
                    }
                    free(text);
                }
            }
        }
    }
    sx_json_free(a);
    return w;
}

char *files_describe(const char *name, const char *arguments)
{
    SxJson *a = sx_json_parse(arguments && *arguments ? arguments : "{}", (size_t) -1, NULL);
    static const char *const WHAT[][2] = { { "list_folder", "Looked into" }, { "read_file", "Read" },
                                           { "find_files", "Looked for files in" }, { "search_text", "Searched" },
                                           { "my_folder", "Looked into its own folder" }, { "write_file", "Write" },
                                           { "edit_file", "Change" } };
    const char *what = name;
    for (size_t i = 0; i < sizeof WHAT / sizeof WHAT[0]; i++)
        if (!strcmp(name, WHAT[i][0]))
            what = WHAT[i][1];
    const char *target = sx_json_str(sx_json_get(a, "path"));
    if (!target || !*target)
        target = sx_json_str(sx_json_get(a, "folder"));
    if (!target || !*target)
        target = sx_json_str(sx_json_get(a, "topic"));
    Buf b = { 0 };
    putf(&b, "%s %s", what, target ? target : "");
    const char *t = sx_json_str(sx_json_get(a, "text")), *n = sx_json_str(sx_json_get(a, "name"));
    if (!strcmp(name, "search_text") && t && *t)
        putf(&b, " for \"%s\"", t);
    if (!strcmp(name, "find_files") && n && *n)
        putf(&b, " (%s)", n);
    sx_json_free(a);
    char *s = take(&b);
    sx_trim(s);
    return s;
}
