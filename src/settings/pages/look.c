/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Settings → Look: AIcove follows the desktop's look (its GTK or KDE colours and font, lib/desktop.c),
 * or wears one of its own themes. ~/.config/aicove/look: look = desktop | own, theme = <name>. */
#include "slynx.h"
#include "../sys.h"
#include <stdio.h>
#include <string.h>

static const char *const LOOKS[] = { "desktop", "own" };
/* TRANSLATORS: Settings → Look: where AIcove's colours and font come from */
static const char *const LOOK_NAMES[] = { N_("Follow the desktop (its colours and font)"), N_("A theme of AIcove's own") };
static const char *const THEMES[] = { "mars", "slynx", "sunny" };
static const char *const THEME_NAMES[] = { "Mars", "Slynx", "Sunny" };

static void build(SysForm *f)
{
    form_text(f, _("Following the desktop, AIcove takes the colours and font of your GTK theme (XFCE, MATE, "
                   "Cinnamon, GNOME …) or of KDE Plasma. A theme packed into a gtk.gresource can't be read: "
                   "AIcove then looks like Adwaita, with your font."));
    static const char *ln[2], *tn[3];
    for (int i = 0; i < 2; i++)
        ln[i] = _(LOOK_NAMES[i]);
    for (int i = 0; i < 3; i++)
        tn[i] = THEME_NAMES[i];
    form_setting_choice(f, _("Look"), "look", "look", LOOKS, ln, 2, "desktop");
    form_setting_choice(f, _("Own theme"), "look", "theme", THEMES, tn, 3, "mars");
}

static int apply(SysForm *f, char *msg, int len)
{
    if (!form_theme_apply(f, msg, len))
        return 0;
    SxApp *app = sys_app();
    char path[1024], line[256], theme[64] = "mars";
    sx_config_path("aicove/look", path, sizeof path);
    FILE *fp = fopen(path, "r");
    int own = 0;
    while (fp && fgets(line, sizeof line, fp)) {
        char *l = sx_trim(line), *eq = strchr(l, '=');
        if (!eq || *l == '#')
            continue;
        *eq = 0;
        char *k = sx_trim(l), *v = sx_trim(eq + 1);
        if (!strcmp(k, "look"))
            own = !strcmp(v, "own");
        else if (!strcmp(k, "theme") && *v && !strchr(v, '/'))
            snprintf(theme, sizeof theme, "%s", v);
    }
    if (fp)
        fclose(fp);
    if (own) {                          /* the theme into ~/.config/aicove/theme, and worn now */
        char dir[1024], file[1200];
        sx_themes_system_dir(dir, sizeof dir);
        snprintf(file, sizeof file, "%s/%s", dir, theme);
        if (!sx_theme_use_file(app, file)) {
            snprintf(msg, len, _("The theme “%s” isn't there."), theme);
            return 0;
        }
    } else {
        sx_theme_reload(app);           /* the desktop's look, read anew */
    }
    snprintf(msg, len, "%s", own ? _("AIcove wears its own theme now.") : _("AIcove follows the desktop now."));
    return 1;
}

const SysPage page_look = {
    .area = N_("Look"),
    /* TRANSLATORS: Settings → Look */
    .name = N_("Look"),
    .id = "look",
    .words = "theme colours colors font gtk kde dark light",
    .about = N_("Where AIcove's colours and font come from."),
    .build = build,
    .load = form_theme_load,
    .apply = apply,
};
