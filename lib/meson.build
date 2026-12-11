# Pure drawing code shared by the compositor, the shell and the tests.
cairo = dependency('cairo')
fontconfig = dependency('fontconfig')
threads = dependency('threads')
harfbuzz = dependency('harfbuzz')
freetype = dependency('freetype2')
fribidi = dependency('fribidi')

platinum_inc = include_directories('.')
# The source path is only the fallback for running from a build tree (see
# pl_source_dir()). A package build sets -Dsource-dir to a fixed installed
# path, so the checkout's own path is not compiled into every binary.
source_dir = get_option('source-dir')
if source_dir == ''
  source_dir = meson.project_source_root()
endif
platinum_lib = static_library('platinum',
  'draw.c',
  'text.c',
  'pfont.c',
  'chrome.c',
  'menudraw.c',
  'widgets.c',
  'icons.c',
  'flags.c',
  'shaping.c',
  'logo.c',
  'welcome.c',
  'extensions.c',
  'patterns.c',
  'savers.c',
  'settings.c',
  'theme.c',
  'electron.c',
  # Where the desktop's other programs are, installed or in a build tree.
  'locate.c',
  # Message catalogs (po/, docs/i18n.md).
  'i18n.c',
  # Shared-memory buffers for the C Wayland programs. Only their headers
  # here: the programs link libwayland-client themselves, and the
  # compositor, which never uses these, doesn't.
  'wlclient.c',
  include_directories: platinum_inc,
  dependencies: [cairo, fontconfig, threads, harfbuzz, freetype, fribidi,
    dependency('wayland-client').partial_dependency(compile_args: true, includes: true)],
  c_args: [
    '-DZACOS9_DATA_DIR="@0@"'.format(get_option('prefix') / get_option('datadir') / 'zacos9'),
    '-DZACOS9_SOURCE_DIR="@0@"'.format(source_dir),
    '-DZACOS9_LOCALEDIR="@0@"'.format(get_option('prefix') / get_option('datadir') / 'locale'),
  ],
)

install_data(
  files(
    '../assets/sounds/platinum.wav', '../assets/sounds/glass.wav',
    '../assets/sounds/droplet.wav', '../assets/sounds/pluck.wav',
    '../assets/sounds/woodblock.wav', '../assets/sounds/chirp.wav',
  ),
  install_dir: get_option('datadir') / 'zacos9' / 'sounds',
)
# The Software window's catalog (shell/store).
install_data('../assets/store/catalog.json',
  install_dir: get_option('datadir') / 'zacos9' / 'store',
)
# Internet Search Sites: the system's read-only search sites (Bloodhound).
install_data(
  '../assets/Internet Search Sites/Amazon.searchsite',
  '../assets/Internet Search Sites/BBC News.searchsite',
  '../assets/Internet Search Sites/Bing.searchsite',
  '../assets/Internet Search Sites/DuckDuckGo.searchsite',
  '../assets/Internet Search Sites/eBay.searchsite',
  '../assets/Internet Search Sites/Google.searchsite',
  '../assets/Internet Search Sites/NPR.searchsite',
  '../assets/Internet Search Sites/Wikipedia.searchsite',
  '../assets/Internet Search Sites/Wiktionary.searchsite',
  install_dir: get_option('datadir') / 'zacos9' / 'Internet Search Sites',
)
# Default theme bundle.
install_data('../share/zacos9/themes/Default/theme.conf',
  install_dir: get_option('datadir') / 'zacos9' / 'themes' / 'Default',
)
# The built-in dark appearance bundle.
install_data('../share/zacos9/themes/Silver Coat Dark/theme.conf',
  install_dir: get_option('datadir') / 'zacos9' / 'themes' / 'Silver Coat Dark',
)
platinum_dep = declare_dependency(
  link_with: platinum_lib,
  include_directories: platinum_inc,
  dependencies: [cairo, fontconfig, threads, harfbuzz, freetype, fribidi],
)

# Pixel tests against the Apple HIG figures (tools/measure/fetch.sh).
figs_dir = meson.project_source_root() / 'tools/measure/figs'
# Limited accounts' program filter (malcontent, over accountsservice).
appfilter_lib = static_library('appfilter', 'appfilter.c',
  dependencies: dependency('gio-unix-2.0'))
appfilter_dep = declare_dependency(link_with: appfilter_lib,
  include_directories: include_directories('.'),
  dependencies: dependency('gio-unix-2.0'))
test('appfilter', executable('test-appfilter', '../tests/lib/test_appfilter.c',
  dependencies: [appfilter_dep],
  build_by_default: false,
))
# The control panels, from their desktop entries: the Control Panels folder
# and the Zac menu's (lib/controlpanels.h).
controlpanels_lib = static_library('controlpanels', 'controlpanels.c',
  dependencies: [platinum_dep, dependency('glib-2.0')])
controlpanels_dep = declare_dependency(link_with: controlpanels_lib,
  include_directories: include_directories('.'),
  dependencies: [platinum_dep, dependency('glib-2.0')])
test('control-panels', executable('test-control-panels', '../tests/lib/test_controlpanels.c',
  dependencies: [controlpanels_dep],
  build_by_default: false,
))

# The Collar modules, from their desktop entries: the Collar Modules folder.
collarmodules_lib = static_library('collarmodules', 'collarmodules.c',
  dependencies: [platinum_dep, dependency('glib-2.0')])
collarmodules_dep = declare_dependency(link_with: collarmodules_lib,
  include_directories: include_directories('.'),
  dependencies: [platinum_dep, dependency('glib-2.0')])

figcompare_dep = declare_dependency(
  sources: '../tests/lib/figcompare.c',
  include_directories: include_directories('../tests/lib'),
  dependencies: [platinum_dep],
)
test('menudraw',
  executable('test-menudraw', '../tests/lib/test_menudraw.c',
    dependencies: [figcompare_dep],
    build_by_default: false,
  ),
  args: [figs_dir],
)
test('text', executable('test-text', '../tests/lib/test_text.c', dependencies: [platinum_dep],
  build_by_default: false,
))
test('theme-fonts', executable('test-theme-fonts', '../tests/lib/test_theme_fonts.c',
    dependencies: [platinum_dep],
    build_by_default: false,
  ),
  timeout: 10,
)
test('draw', executable('test-draw', '../tests/lib/test_draw.c', dependencies: [platinum_dep],
  build_by_default: false,
))
# ui-text=outline: off by default; on, outline letters redrawn at every scale.
test('text-outline', executable('test-text-outline', '../tests/lib/test_text_outline.c', dependencies: [platinum_dep],
  build_by_default: false,
))
test('welcome', executable('test-welcome', '../tests/lib/test_welcome.c', dependencies: [platinum_dep],
  build_by_default: false,
))
test('settings', executable('test-settings', '../tests/lib/test_settings.c', dependencies: [platinum_dep],
  build_by_default: false,
))
test('theme', executable('test-theme', '../tests/lib/test_theme.c', dependencies: [platinum_dep],
  build_by_default: false,
))
test('pfont', executable('test-pfont', '../tests/lib/test_pfont.c', dependencies: [platinum_dep],
  build_by_default: false,
))
test('flags', executable('test-flags', '../tests/lib/test_flags.c', dependencies: [platinum_dep],
  build_by_default: false,
))
test('arabic', executable('test-arabic', '../tests/lib/test_arabic.c', dependencies: [platinum_dep],
  build_by_default: false,
),
  env: ['FONTCONFIG_FILE=' + meson.project_source_root() / 'share/fontconfig/zacos9-fonts.conf'])
test('savers', executable('test-savers', '../tests/lib/test_savers.c', dependencies: [platinum_dep],
  build_by_default: false,
))
test('electron', executable('test-electron', '../tests/lib/test_electron.c', dependencies: [platinum_dep],
  build_by_default: false,
))
test('locate', executable('test-locate', '../tests/lib/test_locate.c', dependencies: [platinum_dep],
  build_by_default: false,
))
test('widgets',
  executable('test-widgets', '../tests/lib/test_widgets.c',
    dependencies: [figcompare_dep],
    build_by_default: false,
  ),
  args: [figs_dir],
)

# The compiled font table must match the .pfont sources.
python3 = find_program('python3', required: false)
if python3.found()
  sound_driver = executable('test-sound-driver', '../tests/lib/sound_driver.c',
    dependencies: [platinum_dep],
    build_by_default: false,
  )
  test('sound-playback', python3,
    args: [files('../tests/lib/test_sound.py'), sound_driver,
      meson.project_source_root() / 'assets'],
    timeout: 60)
  test('fonts-current', python3,
    args: [meson.project_source_root() / 'tools/fonts/build_fonts.py', '--check'])
  # The TrueType copies too (skipped without python3-fonttools).
  test('fonts-ttf-current', python3,
    args: [meson.project_source_root() / 'tools/fonts/build_ttf.py', '--check'])
  # Their outlines trace each glyph's ink as one contour per piece, so
  # fractional sizes cannot show seams between the old per-run rectangles.
  test('fonts-ttf-contours', python3,
    args: [files('../tests/tools/test_ttf_contours.py'),
      meson.project_source_root() / 'assets' / 'fonts'],
    timeout: 60)
  # The gettext pipeline, end to end: a pseudo-locale from the strings
  # marked in po/POTFILES.in, then the strict text-fit warning.
  i18n_test = executable('test-i18n', '../tests/lib/test_i18n.c',
    dependencies: [platinum_dep],
    build_by_default: false,
  )
  test('i18n', python3,
    args: [files('../tests/lib/test_i18n.py'), meson.project_source_root(), i18n_test],
    timeout: 60)
endif
if python3.found()
  test('icons-current', python3,
    args: [meson.project_source_root() / 'tools/icons/build_icons.py', '--check'])
endif
if python3.found()
  test('patterns-current', python3,
    args: [meson.project_source_root() / 'tools/patterns/make_patterns.py', '--check'])
endif
