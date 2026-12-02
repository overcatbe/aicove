/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Pictures read (libslynx; millerSX's preview and gallery, slynxview): a file read into pixels no
 * bigger than they need to be for the box they're shown in (box 0: all of it). Nothing here talks to
 * X, so background workers use it too; sx_pic_load turns the pixels into an SxImage.
 *
 *   JPEG       libjpeg: decoded already shrunk (scale_denom 1/2/4/8, so a 50 MP photo doesn't
 *              cost 200 MB), then turned as its EXIF orientation says (phones store pictures
 *              sideways and say so there)
 *   WebP       libwebp, scaled while decoding
 *   PNG        libpng
 *   SVG        nanosvg (in libslynx), drawn at the box's size
 *
 * What these can't read comes from programs, when they are there (pic_media): ffmpeg for other
 * pictures (AVIF, HEIC, TIFF, GIF…), a video's frame and a music file's cover; pdftoppm for a
 * PDF's first page. They write a PNG into a temporary file (our own folder, see pic_tmp_init) and
 * get a few seconds, then are killed. */
#define _GNU_SOURCE
#include "slynx.h"
#include "svg/svg.h"
#include "svg/svgrast.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <jpeglib.h>
#include <png.h>
#include <poll.h>
#include <pwd.h>
#include <setjmp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <webp/decode.h>

#define MAX_SIDE 16384              /* bigger than this isn't decoded (a broken or hostile file) */
/* and no more pixels than this in all: 16384² is 1 GB as RGBA, twice over while it is converted
 * (security review); 100 megapixels is past any camera's photo */
#define MAX_PIXELS (100LL * 1000 * 1000)

/* ---- our temporary files: in a folder of our own ($XDG_RUNTIME_DIR/millerSX-<pid>), not /tmp, which
 * may be a column being watched (a picture written there would reload it, again and again). Made by
 * the window before any worker starts; workers inherit the name. Gone when the window goes; ones
 * left by a millerSX that died are cleared at the next start. */
static char TMPDIR_[PATH_MAX];

static void rm_tree(const char *dir)
{
    DIR *d = opendir(dir);
    if (d) {
        struct dirent *e;
        char p[PATH_MAX];
        while ((e = readdir(d)))
            if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) {
                snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
                unlink(p);
            }
        closedir(d);
    }
    rmdir(dir);
}

void sx_pic_tmp_init(void)
{
    const char *r = getenv("XDG_RUNTIME_DIR");
    char base[PATH_MAX];
    if (r && *r && access(r, W_OK) == 0)
        snprintf(base, sizeof base, "%s", r);
    else
        snprintf(base, sizeof base, "%s/.cache", getenv("HOME") ? getenv("HOME") : "/tmp");
    DIR *d = opendir(base);
    if (d) {                        /* left over by one that's gone */
        struct dirent *e;
        while ((e = readdir(d))) {
            int pid;
            char p[PATH_MAX];
            if (sscanf(e->d_name, "millersx-%d", &pid) == 1 && pid > 0 && kill(pid, 0) != 0 && errno == ESRCH) {
                snprintf(p, sizeof p, "%s/%s", base, e->d_name);
                rm_tree(p);
            }
        }
        closedir(d);
    }
    snprintf(TMPDIR_, sizeof TMPDIR_, "%s/millersx-%d", base, (int) getpid());
    /* only a folder of our own: one already there (someone else's, or a link) isn't used, and then
     * no temporary pictures are made at all (no video/PDF previews) rather than ones in a stranger's place */
    struct stat st;
    if (mkdir(TMPDIR_, 0700) != 0
        && !(errno == EEXIST && lstat(TMPDIR_, &st) == 0 && S_ISDIR(st.st_mode)
             && st.st_uid == geteuid() && !(st.st_mode & 077)))
        *TMPDIR_ = 0;
}

void sx_pic_tmp_done(void)
{
    if (*TMPDIR_)
        rm_tree(TMPDIR_);
}

/* a new temporary .png: its name in out, 1 when made */
int sx_pic_tmp_png(char *out, size_t n)
{
    if (!*TMPDIR_)                  /* no folder of our own: none */
        return 0;
    snprintf(out, n, "%s/XXXXXX.png", TMPDIR_);
    int fd = mkstemps(out, 4);
    if (fd < 0)
        return 0;
    close(fd);
    return 1;
}

const char *sx_pic_ext(const char *path)
{
    const char *b = strrchr(path, '/'), *e = strrchr(b ? b : path, '.');
    return e && e != (b ? b + 1 : path) ? e + 1 : "";
}

static int ext_in(const char *e, const char *const *list)
{
    for (int i = 0; list[i]; i++)
        if (!strcasecmp(e, list[i]))
            return 1;
    return 0;
}

static const char *const OWN[] = { "png", "svg", "jpg", "jpeg", "jfif", "jpe", "webp", NULL };
static const char *const FF_PICTURES[] = { "avif", "heic", "heif", "tif", "tiff", "gif", "bmp", "ico", "jxl",
                                           "tga", "pcx", "ppm", "pgm", "pbm", "dds", "exr", "hdr", "qoi", NULL };
static const char *const VIDEOS[] = { "mp4", "mkv", "webm", "avi", "mov", "m4v", "wmv", "flv", "mpg", "mpeg",
                                      "ts", "m2ts", "mts", "ogv", "3gp", "vob", "divx", "rm", "rmvb", "asf", NULL };
static const char *const AUDIO[] = { "mp3", "flac", "ogg", "oga", "opus", "m4a", "aac", "wav", "wma", "ape",
                                     "alac", "aiff", "aif", "mka", "wv", "mpc", NULL };

static int USE_FFMPEG = 1, USE_PDFTOPPM = 1, USE_BLENDER = 1;

void sx_pic_blender(int use)
{
    USE_BLENDER = use;
}

/* Blender's own helper copies the picture saved inside a .blend file out as a PNG. Blender is often
 * unpacked by hand into /opt, several versions side by side: PATH first, then /opt/blender (usually
 * the newest), then the newest /opt/blender-* by version number (4.10 after 4.2) (as millerX) */
const char *sx_pic_blender_path(void)
{
    static int looked;
    static char found[PATH_MAX];
    if (looked)
        return *found ? found : NULL;
    looked = 1;
    const char *path = getenv("PATH");
    char dirs[4096], p[PATH_MAX];
    snprintf(dirs, sizeof dirs, "%s", path ? path : "/usr/bin:/bin");
    for (char *sv, *d = strtok_r(dirs, ":", &sv); d; d = strtok_r(NULL, ":", &sv)) {
        snprintf(p, sizeof p, "%s/blender-thumbnailer", d);
        if (access(p, X_OK) == 0) {
            snprintf(found, sizeof found, "%s", p);
            return found;
        }
    }
    if (access("/opt/blender/blender-thumbnailer", X_OK) == 0) {
        snprintf(found, sizeof found, "/opt/blender/blender-thumbnailer");
        return found;
    }
    DIR *od = opendir("/opt");
    char best[NAME_MAX + 1] = "";
    for (struct dirent *e; od && (e = readdir(od));) {
        if (strncmp(e->d_name, "blender-", 8) || (*best && strverscmp(e->d_name, best) <= 0))
            continue;
        snprintf(p, sizeof p, "/opt/%s/blender-thumbnailer", e->d_name);
        if (access(p, X_OK) == 0)
            snprintf(best, sizeof best, "%s", e->d_name);
    }
    if (od)
        closedir(od);
    if (*best)
        snprintf(found, sizeof found, "/opt/%s/blender-thumbnailer", best);
    return *found ? found : NULL;
}

void sx_pic_helpers(int ffmpeg, int pdftoppm)
{
    USE_FFMPEG = ffmpeg;
    USE_PDFTOPPM = pdftoppm;
}

static int have(const char *prog)
{
    static int ff = -1, pdf = -1;
    if (!strcmp(prog, "ffmpeg") ? !USE_FFMPEG : !USE_PDFTOPPM)
        return 0;                       /* switched off in slynxsys */
    int *k = !strcmp(prog, "ffmpeg") ? &ff : &pdf;
    if (*k < 0) {
        *k = 0;
        const char *path = getenv("PATH");
        char dirs[4096], p[PATH_MAX];
        snprintf(dirs, sizeof dirs, "%s", path ? path : "/usr/bin:/bin");
        for (char *s, *d = strtok_r(dirs, ":", &s); d && !*k; d = strtok_r(NULL, ":", &s)) {
            snprintf(p, sizeof p, "%s/%s", d, prog);
            *k = access(p, X_OK) == 0;
        }
    }
    return *k;
}

int sx_pic_kind(const char *path)
{
    const char *e = sx_pic_ext(path);
    if (ext_in(e, OWN))
        return SX_PIC_OWN;
    if (!strcasecmp(e, "pdf"))
        return have("pdftoppm") ? SX_PIC_PDF : SX_PIC_NONE;
    if (!strcasecmp(e, "blend"))
        return USE_BLENDER && sx_pic_blender_path() ? SX_PIC_BLEND : SX_PIC_NONE;
    if (!have("ffmpeg"))
        return SX_PIC_NONE;
    if (ext_in(e, FF_PICTURES))
        return SX_PIC_FFPICTURE;
    if (ext_in(e, VIDEOS))
        return SX_PIC_VIDEO;
    if (ext_in(e, AUDIO))
        return SX_PIC_AUDIO;
    return SX_PIC_NONE;
}

int sx_pic_is_picture(const char *path)
{
    return sx_pic_kind(path) == SX_PIC_OWN;
}

/* ---- fitting: shrunk (averaging the pixels it takes together) so the longer side is box ---- */
uint32_t *sx_pic_fit(uint32_t *px, int *w, int *h, int box)
{
    int W = *w, H = *h, big = W > H ? W : H;
    if (box <= 0 || big <= box)
        return px;
    int nw = (int) ((long) W * box / big), nh = (int) ((long) H * box / big);
    if (nw < 1)
        nw = 1;
    if (nh < 1)
        nh = 1;
    uint32_t *out = malloc((size_t) nw * (size_t) nh * 4);
    if (!out)
        return px;
    for (int y = 0; y < nh; y++) {
        int y0 = (int) ((long) y * H / nh), y1 = (int) ((long) (y + 1) * H / nh);
        if (y1 <= y0)
            y1 = y0 + 1;
        for (int x = 0; x < nw; x++) {
            int x0 = (int) ((long) x * W / nw), x1 = (int) ((long) (x + 1) * W / nw);
            if (x1 <= x0)
                x1 = x0 + 1;
            unsigned long a = 0, r = 0, g = 0, b = 0, n = 0;
            for (int yy = y0; yy < y1; yy++)
                for (int xx = x0; xx < x1; xx++) {
                    uint32_t p = px[(size_t) yy * (size_t) W + (size_t) xx];
                    unsigned pa = p >> 24;
                    a += pa;
                    r += ((p >> 16) & 255) * pa;    /* weighted by alpha: no dark fringes */
                    g += ((p >> 8) & 255) * pa;
                    b += (p & 255) * pa;
                    n++;
                }
            uint32_t o = 0;
            if (a)
                o = (uint32_t) (a / n) << 24 | (uint32_t) (r / a) << 16 | (uint32_t) (g / a) << 8 | (uint32_t) (b / a);
            out[(size_t) y * (size_t) nw + (size_t) x] = o;
        }
    }
    free(px);
    *w = nw, *h = nh;
    return out;
}

/* ---- JPEG ---- */
struct jerr {
    struct jpeg_error_mgr pub;
    jmp_buf jump;
};

static void jpeg_fail(j_common_ptr c)
{
    longjmp(((struct jerr *) c->err)->jump, 1);
}

static void jpeg_quiet(j_common_ptr c, int level)
{
    (void) c; (void) level;         /* "corrupt data" warnings: the picture is shown anyway */
}

/* EXIF orientation (1… 8) from the APP1 marker, 1 when there is none */
static int exif_orientation(struct jpeg_decompress_struct *c)
{
    for (jpeg_saved_marker_ptr m = c->marker_list; m; m = m->next) {
        if (m->marker != JPEG_APP0 + 1 || m->data_length < 14 || memcmp(m->data, "Exif\0\0", 6))
            continue;
        const unsigned char *t = m->data + 6;
        size_t len = m->data_length - 6;
        int le = t[0] == 'I';
#define U16(p) (le ? (unsigned) ((p)[0] | (p)[1] << 8) : (unsigned) ((p)[0] << 8 | (p)[1]))
#define U32(p) (le ? ((unsigned) (p)[0] | (unsigned) (p)[1] << 8 | (unsigned) (p)[2] << 16 | (unsigned) (p)[3] << 24) \
                   : ((unsigned) (p)[0] << 24 | (unsigned) (p)[1] << 16 | (unsigned) (p)[2] << 8 | (unsigned) (p)[3]))
        size_t ifd = U32(t + 4);
        if (ifd + 2 > len)
            return 1;
        unsigned n = U16(t + ifd);
        for (unsigned i = 0; i < n; i++) {
            size_t e = ifd + 2 + 12 * (size_t) i;
            if (e + 12 > len)
                break;
            if (U16(t + e) == 0x0112) {
                unsigned v = U16(t + e + 8);
                return v >= 1 && v <= 8 ? (int) v : 1;
            }
        }
#undef U16
#undef U32
    }
    return 1;
}

/* turned / mirrored as the orientation says; returns a new buffer, w and h swapped for 5… 8 */
static uint32_t *orient(uint32_t *px, int *w, int *h, int o)
{
    if (o <= 1)
        return px;
    int W = *w, H = *h, nw = o >= 5 ? H : W, nh = o >= 5 ? W : H;
    uint32_t *out = malloc((size_t) nw * (size_t) nh * 4);
    if (!out)
        return px;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            int nx, ny;
            switch (o) {
            case 2: nx = W - 1 - x, ny = y; break;
            case 3: nx = W - 1 - x, ny = H - 1 - y; break;
            case 4: nx = x, ny = H - 1 - y; break;
            case 5: nx = y, ny = x; break;
            case 6: nx = H - 1 - y, ny = x; break;
            case 7: nx = H - 1 - y, ny = W - 1 - x; break;
            default: nx = y, ny = W - 1 - x; break;   /* 8 */
            }
            out[(size_t) ny * (size_t) nw + (size_t) nx] = px[(size_t) y * (size_t) W + (size_t) x];
        }
    free(px);
    *w = nw, *h = nh;
    return out;
}

static uint32_t *read_jpeg(const char *path, int box, int *ow, int *oh)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    struct jpeg_decompress_struct c;
    struct jerr err;
    uint32_t *volatile px = NULL;
    unsigned char *volatile row = NULL;
    c.err = jpeg_std_error(&err.pub);
    err.pub.error_exit = jpeg_fail;
    err.pub.emit_message = jpeg_quiet;
    if (setjmp(err.jump)) {
        jpeg_destroy_decompress(&c);
        fclose(f);
        free(px);
        free(row);
        return NULL;
    }
    jpeg_create_decompress(&c);
    jpeg_stdio_src(&c, f);
    jpeg_save_markers(&c, JPEG_APP0 + 1, 0xffff);
    jpeg_read_header(&c, TRUE);
    int o = exif_orientation(&c);
    /* shrink while decoding: the biggest 1/2/4/8 that still covers the box */
    unsigned big = c.image_width > c.image_height ? c.image_width : c.image_height;
    c.scale_num = 1;
    c.scale_denom = 1;
    while (box > 0 && c.scale_denom < 8 && big / (c.scale_denom * 2) >= (unsigned) box)
        c.scale_denom *= 2;
    c.out_color_space = JCS_RGB;
    jpeg_start_decompress(&c);
    int w = (int) c.output_width, h = (int) c.output_height;
    if (w > MAX_SIDE || h > MAX_SIDE || (long long) w * h > MAX_PIXELS)
        longjmp(err.jump, 1);
    px = malloc((size_t) w * (size_t) h * 4);
    row = malloc((size_t) w * 3);
    if (!px || !row)
        longjmp(err.jump, 1);
    while (c.output_scanline < c.output_height) {
        int y = (int) c.output_scanline;
        JSAMPROW r = row;
        jpeg_read_scanlines(&c, &r, 1);
        for (int x = 0; x < w; x++)
            px[(size_t) y * (size_t) w + (size_t) x] =
                0xff000000u | (uint32_t) row[3 * x] << 16 | (uint32_t) row[3 * x + 1] << 8 | row[3 * x + 2];
    }
    jpeg_finish_decompress(&c);
    jpeg_destroy_decompress(&c);
    fclose(f);
    free(row);
    uint32_t *res = orient(px, &w, &h, o);
    *ow = w, *oh = h;
    return res;
}

/* ---- WebP ---- */
static uint32_t *read_webp(const char *path, int box, int *ow, int *oh)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 0 || n > 256L * 1024 * 1024) {
        fclose(f);
        return NULL;
    }
    uint8_t *data = malloc((size_t) n);
    size_t got = data ? fread(data, 1, (size_t) n, f) : 0;
    fclose(f);
    WebPDecoderConfig cfg;
    uint32_t *px = NULL;
    if (got == (size_t) n && WebPInitDecoderConfig(&cfg) && WebPGetFeatures(data, got, &cfg.input) == VP8_STATUS_OK) {
        int w = cfg.input.width, h = cfg.input.height, big = w > h ? w : h;
        if (big > box && box > 0) {
            cfg.options.use_scaling = 1;
            cfg.options.scaled_width = (int) ((long) w * box / big);
            cfg.options.scaled_height = (int) ((long) h * box / big);
            if (cfg.options.scaled_width < 1)
                cfg.options.scaled_width = 1;
            if (cfg.options.scaled_height < 1)
                cfg.options.scaled_height = 1;
        }
        cfg.output.colorspace = MODE_BGRA;      /* = 0xAARRGGBB in memory on x86 */
        if (WebPDecode(data, got, &cfg) == VP8_STATUS_OK) {
            int w2 = cfg.output.width, h2 = cfg.output.height;
            if (w2 <= MAX_SIDE && h2 <= MAX_SIDE && (long long) w2 * h2 <= MAX_PIXELS) {
                px = malloc((size_t) w2 * (size_t) h2 * 4);
                if (px) {
                    for (int y = 0; y < h2; y++)
                        memcpy(px + (size_t) y * (size_t) w2,
                               cfg.output.u.RGBA.rgba + (size_t) y * (size_t) cfg.output.u.RGBA.stride, (size_t) w2 * 4);
                    *ow = w2, *oh = h2;
                }
            }
            WebPFreeDecBuffer(&cfg.output);
        }
    }
    free(data);
    return px;
}

/* ---- PNG ---- */
static uint32_t *from_rgba(const unsigned char *rgba, int w, int h)
{
    uint32_t *px = malloc((size_t) w * (size_t) h * 4);
    if (px)
        for (size_t i = 0; i < (size_t) w * (size_t) h; i++)
            px[i] = (uint32_t) rgba[4 * i + 3] << 24 | (uint32_t) rgba[4 * i] << 16 | (uint32_t) rgba[4 * i + 1] << 8 |
                    rgba[4 * i + 2];
    return px;
}

uint32_t *sx_png_pixels(const char *path, int *ow, int *oh)
{
    png_image pi;
    memset(&pi, 0, sizeof pi);
    pi.version = PNG_IMAGE_VERSION;
    if (!png_image_begin_read_from_file(&pi, path))
        return NULL;
    pi.format = PNG_FORMAT_RGBA;
    if (pi.width > MAX_SIDE || pi.height > MAX_SIDE || (long long) pi.width * pi.height > MAX_PIXELS) {
        png_image_free(&pi);
        return NULL;
    }
    unsigned char *rgba = malloc(PNG_IMAGE_SIZE(pi));
    uint32_t *px = NULL;
    if (rgba && png_image_finish_read(&pi, NULL, rgba, 0, NULL)) {
        px = from_rgba(rgba, (int) pi.width, (int) pi.height);
        *ow = (int) pi.width, *oh = (int) pi.height;
    } else {
        png_image_free(&pi);
    }
    free(rgba);
    return px;
}

/* ---- SVG ---- */
/* css: extra CSS for the SVG's own classes (the icon theme's colours, icon.c), or NULL */
uint32_t *sx_svg_pixels(const char *path, int box, const char *css, int *ow, int *oh)
{
    nsvgSetUserCSS(css);
    NSVGimage *svg = nsvgParseFromFile(path, "px", 96.0f);
    nsvgSetUserCSS(NULL);
    if (!svg)
        return NULL;
    uint32_t *px = NULL;
    if (svg->width > 0 && svg->height > 0) {
        if (box <= 0)
            box = 512;
        float s = (float) box / (svg->width > svg->height ? svg->width : svg->height);
        int w = (int) (svg->width * s + 0.5f), h = (int) (svg->height * s + 0.5f);
        if (w < 1)
            w = 1;
        if (h < 1)
            h = 1;
        unsigned char *rgba = calloc((size_t) w * (size_t) h, 4);
        NSVGrasterizer *r = nsvgCreateRasterizer();
        if (rgba && r) {
            nsvgRasterize(r, svg, 0, 0, s, rgba, w, h, w * 4);
            px = from_rgba(rgba, w, h);
            *ow = w, *oh = h;
        }
        if (r)
            nsvgDeleteRasterizer(r);
        free(rgba);
    }
    nsvgDelete(svg);
    return px;
}

/* read here, in this process (as root: only ever from the worker of not_as_root, below) */
static uint32_t *pixels_ext(const char *path, const char *e, int box, int *w, int *h)
{
    uint32_t *px = NULL;
    if (!strcasecmp(e, "jpg") || !strcasecmp(e, "jpeg") || !strcasecmp(e, "jfif") || !strcasecmp(e, "jpe"))
        px = read_jpeg(path, box, w, h);
    else if (!strcasecmp(e, "webp"))
        px = read_webp(path, box, w, h);
    else if (!strcasecmp(e, "png"))
        px = sx_png_pixels(path, w, h);
    else if (!strcasecmp(e, "svg"))
        px = sx_svg_pixels(path, box, NULL, w, h);
    return px ? sx_pic_fit(px, w, h, box) : NULL;
}

static uint32_t *pixels_here(const char *path, int box, int *w, int *h)
{
    return pixels_ext(path, sx_pic_ext(path), box, w, h);
}

SxImage *sx_pic_load(SxApp *app, const char *path, int box)
{
    int w, h;
    uint32_t *px = sx_pic_pixels(path, box, &w, &h);
    if (!px)
        return NULL;
    SxImage *im = sx_image_new(app, px, w, h);
    free(px);
    return im;
}

/* ---- writing a PNG (thumbnails), with tEXt keys and values ---- */
int sx_pic_save_png(const char *path, const uint32_t *px, int w, int h, const char *const *keys,
                 const char *const *values, int n)
{
    FILE *f = fopen(path, "wb");
    if (!f)
        return 0;
    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    png_infop info = png ? png_create_info_struct(png) : NULL;
    unsigned char *volatile row = NULL;
    if (!png || !info || setjmp(png_jmpbuf(png))) {
        png_destroy_write_struct(&png, &info);
        fclose(f);
        free(row);
        return 0;
    }
    png_init_io(png, f);
    png_set_IHDR(png, info, (png_uint_32) w, (png_uint_32) h, 8, PNG_COLOR_TYPE_RGBA, PNG_INTERLACE_NONE,
                 PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
    png_text text[8];
    int nt = n > 8 ? 8 : n;         /* (n itself never changes after setjmp: -Wclobbered) */
    for (int i = 0; i < nt; i++) {
        memset(&text[i], 0, sizeof text[i]);
        text[i].compression = PNG_TEXT_COMPRESSION_NONE;
        text[i].key = (char *) keys[i];
        text[i].text = (char *) values[i];
    }
    if (nt)
        png_set_text(png, info, text, nt);
    png_write_info(png, info);
    row = malloc((size_t) w * 4);
    if (!row)
        png_error(png, "no memory");
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            uint32_t p = px[(size_t) y * (size_t) w + (size_t) x];
            row[4 * x] = (unsigned char) (p >> 16);
            row[4 * x + 1] = (unsigned char) (p >> 8);
            row[4 * x + 2] = (unsigned char) p;
            row[4 * x + 3] = (unsigned char) (p >> 24);
        }
        png_write_row(png, row);
    }
    png_write_end(png, NULL);
    png_destroy_write_struct(&png, &info);
    free(row);
    return fclose(f) == 0;
}

/* ---- programs: ffmpeg, pdftoppm ---- */

/* runs argv (stdin, stdout and stderr on /dev/null); waits up to timeout_ms, then kills it.
 * 1: it ran to the end and said it worked. Only in a worker: SIGCHLD must not be ignored there. */
static int run(char *const argv[], int timeout_ms)
{
    pid_t pid = fork();
    if (pid < 0)
        return 0;
    if (pid == 0) {
        setpgid(0, 0);                  /* a group of its own: what it starts goes with it */
        int nul = open("/dev/null", O_RDWR);
        if (nul >= 0) {
            dup2(nul, 0), dup2(nul, 1), dup2(nul, 2);
            if (nul > 2)
                close(nul);
        }
        execvp(argv[0], argv);
        _exit(127);
    }
    struct timespec t0, now;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (;;) {
        int st;
        pid_t r = waitpid(pid, &st, WNOHANG);
        if (r == pid)
            return WIFEXITED(st) && WEXITSTATUS(st) == 0;
        if (r < 0)
            return 0;
        clock_gettime(CLOCK_MONOTONIC, &now);
        long ms = (now.tv_sec - t0.tv_sec) * 1000 + (now.tv_nsec - t0.tv_nsec) / 1000000;
        if (ms > timeout_ms) {
            kill(-pid, SIGKILL);
            kill(pid, SIGKILL);
            waitpid(pid, &st, 0);
            return 0;
        }
        usleep(20000);
    }
}

/* the file's picture through a program, into a PNG: 1 and out holds its path */
static int media_png(const char *path, int kind, int box, int timeout_ms, char *out, size_t n)
{
    if (!sx_pic_tmp_png(out, n))
        return 0;
    char scale[96], sz[16];
    snprintf(scale, sizeof scale, "scale=%d:%d:force_original_aspect_ratio=decrease", box, box);
    snprintf(sz, sizeof sz, "%d", box);
    int ok = 0;
    struct stat st;
    if (kind == SX_PIC_BLEND) {
        /* the picture Blender saved in the file (files saved without one have none) */
        char *argv[] = { (char *) sx_pic_blender_path(), (char *) path, out, NULL };
        ok = argv[0] && run(argv, timeout_ms);
    } else if (kind == SX_PIC_PDF) {
        /* pdftoppm adds .png to the name it's given */
        char prefix[PATH_MAX];
        snprintf(prefix, sizeof prefix, "%.*s", (int) strlen(out) - 4, out);
        char *argv[] = { "pdftoppm", "-f", "1", "-l", "1", "-png", "-singlefile", "-scale-to", sz, (char *) path,
                         prefix, NULL };
        ok = run(argv, timeout_ms);
    } else if (kind == SX_PIC_VIDEO) {
        /* a frame a little way in (the first is often black), else the first one */
        char *argv[] = { "ffmpeg", "-nostdin", "-v", "error", "-y", "-ss", "4", "-protocol_whitelist", "file", "-i", (char *) path, "-an",
                         "-frames:v", "1", "-vf", scale, "-f", "image2", "-c:v", "png", out, NULL };
        ok = run(argv, timeout_ms) && stat(out, &st) == 0 && st.st_size > 0;
        if (!ok) {
            char *again[] = { "ffmpeg", "-nostdin", "-v", "error", "-y", "-protocol_whitelist", "file", "-i", (char *) path, "-an", "-frames:v",
                              "1", "-vf", scale, "-f", "image2", "-c:v", "png", out, NULL };
            ok = run(again, timeout_ms);
        }
    } else {
        /* a picture ffmpeg reads, or a music file's cover (its video stream) */
        char *argv[] = { "ffmpeg", "-nostdin", "-v", "error", "-y", "-protocol_whitelist", "file", "-i", (char *) path,
                         "-an", "-frames:v", "1",
                         "-vf", scale, "-f", "image2", "-c:v", "png", out, NULL };
        ok = run(argv, timeout_ms);
    }
    if (!ok || stat(out, &st) != 0 || st.st_size == 0) {
        unlink(out);
        return 0;
    }
    return 1;
}

static uint32_t *media_here(const char *path, int kind, int box, int timeout_ms, int *w, int *h)
{
    if (kind == SX_PIC_OWN)
        return pixels_here(path, box, w, h);
    if (kind == SX_PIC_NONE)
        return NULL;
    char png[PATH_MAX];
    if (!media_png(path, kind, box, timeout_ms, png, sizeof png))
        return NULL;
    uint32_t *px = sx_png_pixels(png, w, h);
    unlink(png);
    return px ? sx_pic_fit(px, w, h, box) : NULL;
}

/* ---- as root: the picture is never read by root ----
 * A picture is read by our decoders, libjpeg, libpng, libwebp, nanosvg, ffmpeg, pdftoppm: code that
 * reads outside data, and a hostile file that hits a bug in one of them gets whatever rights the
 * reader has. So when this program runs as root (millerSX, slynxview opened by root), a worker
 * does it, and it is not root:
 *
 *   1. root opens the file (it may read anything), checks it's a plain file
 *   2. the worker becomes the file's owner when that is a person (uid 1000 and up: whoever wrote
 *      it has those rights anyway), else nobody; no groups, no new privileges, every other
 *      file and the X connection closed
 *   3. it reads the picture through the file root opened (/proc/self/fd), never by the path;
 *      a file the new user may not read is first copied (up to 256 MB) into memory it may read
 *   4. the pixels come back through a pipe, checked (size, count) as anything from outside;
 *      a worker that takes too long is killed
 *
 * The temporary folder for ffmpeg/pdftoppm: a new one inside ours, handed to the worker's user. */
#define COPY_MAX (256LL * 1024 * 1024)

static void as_whom(const struct stat *st, uid_t *u, gid_t *g)
{
    struct passwd *pw = st->st_uid >= 1000 ? getpwuid(st->st_uid) : NULL;
    if (!pw)
        pw = getpwnam("nobody");
    *u = pw ? pw->pw_uid : 65534;
    *g = pw ? pw->pw_gid : 65534;
}

static int may_read(const struct stat *st, uid_t u)
{
    return st->st_uid == u ? (st->st_mode & S_IRUSR) != 0 : (st->st_mode & S_IROTH) != 0;
}

static int copy_in(int from, off_t size)
{
    if (size > COPY_MAX)
        return -1;
    int m = memfd_create("slynx-picture", 0);
    if (m < 0)
        return -1;
    char buf[65536];
    ssize_t r;
    while ((r = read(from, buf, sizeof buf)) > 0)
        if (write(m, buf, (size_t) r) != r) {
            close(m);
            return -1;
        }
    if (r < 0) {
        close(m);
        return -1;
    }
    return m;
}

static int write_all(int fd, const void *p, size_t n)
{
    const char *c = p;
    while (n) {
        ssize_t r = write(fd, c, n);
        if (r < 0 && errno == EINTR)
            continue;
        if (r <= 0)
            return 0;
        c += r, n -= (size_t) r;
    }
    return 1;
}

/* reads n bytes before the deadline (ms on CLOCK_MONOTONIC); 1 when all came */
static int read_all(int fd, void *p, size_t n, long long deadline)
{
    char *c = p;
    while (n) {
        struct timespec t;
        clock_gettime(CLOCK_MONOTONIC, &t);
        long long left = deadline - ((long long) t.tv_sec * 1000 + t.tv_nsec / 1000000);
        if (left <= 0)
            return 0;
        struct pollfd pf = { fd, POLLIN, 0 };
        int k = poll(&pf, 1, (int) left);
        if (k < 0 && errno == EINTR)
            continue;
        if (k <= 0)
            return 0;
        ssize_t r = read(fd, c, n);
        if (r < 0 && errno == EINTR)
            continue;
        if (r <= 0)
            return 0;
        c += r, n -= (size_t) r;
    }
    return 1;
}

/* in the worker: no longer root, or gone */
static void drop(uid_t u, gid_t g)
{
    if (setgroups(0, NULL) != 0 || setresgid(g, g, g) != 0 || setresuid(u, u, u) != 0)
        _exit(2);
    if (geteuid() == 0 || getuid() == 0 || setuid(0) == 0)
        _exit(2);
    prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
    prctl(PR_SET_DUMPABLE, 1, 0, 0, 0);     /* /proc/self/fd is its own again (step 3) */
}

enum { FD_PIC = 3, FD_DIR = 4, FD_OUT = 5 };

static uint32_t *not_as_root(const char *path, int kind, int box, int timeout_ms, int *ow, int *oh)
{
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    struct stat st;
    if (fd < 0)
        return NULL;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(fd);
        return NULL;
    }
    uid_t u;
    gid_t g;
    as_whom(&st, &u, &g);
    int pic = fd;
    if (!may_read(&st, u)) {            /* root's own, 0600 …: a copy the worker may read */
        pic = copy_in(fd, st.st_size);
        close(fd);
        if (pic < 0 || fchown(pic, u, g) != 0 || fchmod(pic, 0400) != 0) {
            if (pic >= 0)
                close(pic);
            return NULL;
        }
    }
    /* ffmpeg/pdftoppm write into a folder: a new one inside ours, the worker's */
    char dir[PATH_MAX] = "";
    int dfd = -1;
    if (kind != SX_PIC_OWN && *TMPDIR_) {
        snprintf(dir, sizeof dir, "%s/w-XXXXXX", TMPDIR_);
        if (!mkdtemp(dir) || chown(dir, u, g) != 0 || (dfd = open(dir, O_PATH | O_DIRECTORY | O_CLOEXEC)) < 0) {
            if (*dir)
                rmdir(dir);
            close(pic);
            return NULL;
        }
    }
    int pp[2];
    if (pipe2(pp, O_CLOEXEC) != 0) {
        close(pic);
        if (dfd >= 0)
            close(dfd), rm_tree(dir);
        return NULL;
    }
    pid_t pid = fork();
    if (pid == 0) {
        setpgid(0, 0);                  /* a group of its own, killed as one (below) */
        signal(SIGCHLD, SIG_DFL);       /* it waits for ffmpeg */
        signal(SIGPIPE, SIG_DFL);
        int nul = open("/dev/null", O_RDWR);
        if (nul < 0)
            _exit(2);
        /* everything at its own number, the rest closed (the X connection, other files); first
         * all of them up out of the way, so one already sitting on a number isn't overwritten */
        int hp = fcntl(pic, F_DUPFD_CLOEXEC, 16), ho = fcntl(pp[1], F_DUPFD_CLOEXEC, 16),
            hd = fcntl(dfd >= 0 ? dfd : nul, F_DUPFD_CLOEXEC, 16), hn = fcntl(nul, F_DUPFD_CLOEXEC, 16);
        if (hp < 0 || ho < 0 || hd < 0 || hn < 0 || dup2(hn, 0) < 0 || dup2(hn, 1) < 0 || dup2(hp, FD_PIC) < 0
            || dup2(hd, FD_DIR) < 0 || dup2(ho, FD_OUT) < 0)
            _exit(2);
        sx_close_from(FD_OUT + 1);
        fcntl(FD_PIC, F_SETFD, 0);       /* ffmpeg and pdftoppm get it (dup2 has no CLOEXEC) */
        fcntl(FD_DIR, F_SETFD, 0);
        fcntl(FD_OUT, F_SETFD, FD_CLOEXEC);
        drop(u, g);
        /* the file root opened, never the path (the readers choose by the path's ending: given apart) */
        char in[32];
        snprintf(in, sizeof in, "/proc/self/fd/%d", FD_PIC);
        if (dfd >= 0)
            snprintf(TMPDIR_, sizeof TMPDIR_, "/proc/self/fd/%d", FD_DIR);
        int w = 0, h = 0;
        uint32_t *px = kind == SX_PIC_OWN ? pixels_ext(in, sx_pic_ext(path), box, &w, &h)
                                          : media_here(in, kind, box, timeout_ms, &w, &h);
        int head[2] = { px ? w : 0, px ? h : 0 };
        if (write_all(FD_OUT, head, sizeof head) && px)
            write_all(FD_OUT, px, (size_t) w * (size_t) h * 4);
        _exit(0);
    }
    close(pp[1]);
    close(pic);
    if (dfd >= 0)
        close(dfd);
    uint32_t *px = NULL;
    if (pid > 0) {
        struct timespec t;
        clock_gettime(CLOCK_MONOTONIC, &t);
        long long deadline = (long long) t.tv_sec * 1000 + t.tv_nsec / 1000000 + (timeout_ms > 0 ? timeout_ms : 8000) + 4000;
        int head[2];
        if (read_all(pp[0], head, sizeof head, deadline) && head[0] > 0 && head[1] > 0 && head[0] <= MAX_SIDE
            && head[1] <= MAX_SIDE && (long long) head[0] * head[1] <= MAX_PIXELS
            && (px = malloc((size_t) head[0] * (size_t) head[1] * 4))) {
            if (read_all(pp[0], px, (size_t) head[0] * (size_t) head[1] * 4, deadline)) {
                *ow = head[0];
                *oh = head[1];
            } else {
                free(px);
                px = NULL;
            }
        }
        kill(-pid, SIGKILL);            /* done, or too slow: either way it goes, with what it started */
        kill(pid, SIGKILL);
        waitpid(pid, NULL, 0);
    }
    close(pp[0]);
    if (*dir)
        rm_tree(dir);
    return px;
}

uint32_t *sx_pic_pixels(const char *path, int box, int *w, int *h)
{
    if (geteuid() == 0)
        return not_as_root(path, SX_PIC_OWN, box, 0, w, h);
    return pixels_here(path, box, w, h);
}

uint32_t *sx_pic_media(const char *path, int kind, int box, int timeout_ms, int *w, int *h)
{
    if (kind == SX_PIC_NONE)
        return NULL;
    if (geteuid() == 0)
        return not_as_root(path, kind, box, timeout_ms, w, h);
    return media_here(path, kind, box, timeout_ms, w, h);
}
