project('aicove', 'c',
  version : '1.41',
  license : 'GPL-3.0-or-later',
  meson_version : '>= 0.60',
  default_options : ['c_std=gnu11', 'warning_level=2', 'b_pie=true'])

# AIcove: personas, chats, stories and agents on your own models, in C on X11. Its toolkit is a copy
# of slynx's (lib/, linked in: nothing else to install); its settings (models, pictures, voice,
# search) are its own window (src/settings). Needs X11, Xft, libpng/jpeg/webp and D-Bus, nothing else.
x11 = dependency('x11')
xi = dependency('xi')
xft = dependency('xft')
xrender = dependency('xrender')
fontconfig = dependency('fontconfig')
xcomposite = dependency('xcomposite')
libpng = dependency('libpng')
dbus = dependency('dbus-1')
cc = meson.get_compiler('c')
m = cc.find_library('m', required : false)

add_project_arguments(cc.get_supported_arguments('-fstack-protector-strong'), language : 'c')
if get_option('optimization') != '0' and not ' '.join(get_option('c_args')).contains('_FORTIFY_SOURCE')
  add_project_arguments('-D_FORTIFY_SOURCE=2', language : 'c')
endif
add_project_link_arguments(cc.get_supported_link_arguments('-Wl,-z,relro', '-Wl,-z,now'), language : 'c')

datadir = get_option('prefix') / get_option('datadir') / 'aicove'
# the toolkit's names stay (SLYNX_*): where AIcove's own files are
add_project_arguments('-DSLYNX_DATADIR="' + datadir + '"', language : 'c')
add_project_arguments('-DSLYNX_SOURCE_THEMES="' + (meson.project_source_root() / 'data' / 'themes') + '"',
  language : 'c')
add_project_arguments('-DSLYNX_LOCALEDIR="' + (get_option('prefix') / get_option('localedir')) + '"',
  language : 'c')
add_project_arguments('-DAICOVE_STANDALONE', '-DAICOVE_SOURCE="' + meson.project_source_root() + '"', language : 'c')
add_project_link_arguments('-rdynamic', language : 'c')

inc = include_directories('lib', 'src/settings')
toolkit = static_library('aicove-toolkit',
  'lib/app.c', 'lib/theme.c', 'lib/window.c', 'lib/draw.c', 'lib/widget.c',
  'lib/w_basic.c', 'lib/w_input.c', 'lib/w_wheel.c', 'lib/w_text.c', 'lib/w_code.c', 'lib/clip.c', 'lib/dnd.c',
  'lib/apps.c', 'lib/spawn.c', 'lib/run.c', 'lib/str.c', 'lib/json.c', 'lib/dbus.c', 'lib/settings.c', 'lib/w_list.c',
  'lib/menu.c', 'lib/w_fold.c', 'lib/w_sidebar.c', 'lib/scroll.c', 'lib/w_suggest.c', 'lib/w_font.c', 'lib/w_color.c',
  'lib/w_colorpick.c', 'lib/palette.c', 'lib/w_preview.c', 'lib/w_tabs.c', 'lib/ask.c', 'lib/trash.c', 'lib/w_thumb.c',
  'lib/image.c', 'lib/icon.c', 'lib/text.c', 'lib/pic.c', 'lib/crash.c', 'lib/w_tree.c', 'lib/tip.c', 'lib/touch.c',
  'lib/sysinfo.c', 'lib/gpu.c', 'lib/secret.c', 'lib/servers.c', 'lib/desktop.c',
  include_directories : inc,
  dependencies : [x11, xi, xft, xrender, fontconfig, xcomposite, libpng, dependency('libjpeg'),
                  dependency('libwebp'), m, dbus])
toolkit_dep = declare_dependency(link_with : toolkit, include_directories : inc,
  dependencies : [x11, xi, xft, xrender, fontconfig, xcomposite, libpng, dependency('libjpeg'),
                  dependency('libwebp'), m, dbus])

aicove_sources = [
  'src/aicove/main.c', 'src/aicove/persona.c', 'src/aicove/stream.c', 'src/aicove/chat.c', 'src/aicove/editor.c',
  'src/aicove/face.c', 'src/aicove/history.c', 'src/aicove/log.c', 'src/aicove/jobs.c', 'src/aicove/jobwin.c',
  'src/aicove/aitools.c', 'src/aicove/picwin.c', 'src/aicove/plist.c', 'src/aicove/notice.c', 'src/aicove/md.c',
  'src/aicove/voice.c', 'src/aicove/listen.c', 'src/aicove/longchat.c', 'src/aicove/knowledge.c', 'src/aicove/knowwin.c', 'src/aicove/files.c', 'src/aicove/machines.c',
  'src/aicove/writing.c', 'src/aicove/writewin.c', 'src/aicove/never.c', 'src/aicove/export.c',
  'src/aicove/talk.c', 'src/aicove/suggest.c', 'src/aicove/memory.c', 'src/aicove/memwin.c', 'src/aicove/chooser.c', 'src/aicove/askpass.c',
  'src/settings/form.c', 'src/settings/dialog.c', 'src/settings/llama.c', 'src/settings/tools.c',
  'src/settings/remote.c', 'src/settings/ports.c', 'src/settings/tooldlg.c',
  'src/settings/pages/models.c', 'src/settings/pages/aihelp.c', 'src/settings/pages/machines.c',
  'src/settings/window.c', 'src/settings/bind.c',
]
executable('aicove', aicove_sources, dependencies : toolkit_dep, install : true)

install_subdir('data/personas', install_dir : datadir)
install_subdir('data/icons/slynx', install_dir : datadir / 'icons')
install_data('data/applications/aicove.desktop', install_dir : get_option('datadir') / 'applications')
# its icon for menus everywhere (hicolor: the theme every icon theme falls back to)
install_data('data/aicove.svg', install_dir : get_option('datadir') / 'icons' / 'hicolor' / 'scalable' / 'apps')
install_man('data/aicove.1')
