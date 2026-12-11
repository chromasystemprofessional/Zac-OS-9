project('zacos9', 'c',
  version: '0.0.1',
  license: 'GPL-3.0-or-later',
  meson_version: '>=1.0.0',
  default_options: ['c_std=c11', 'cpp_std=c++17', 'warning_level=2', 'werror=false'],
)

add_project_arguments(
  '-DWLR_USE_UNSTABLE',
  '-D_POSIX_C_SOURCE=200809L',
  '-Wno-unused-parameter',
  language: 'c',
)

# Tests must never draw on the desktop they are built from: a test that opened
# windows on the live compositor once crashed it and logged the user out. Tests
# that need a display start their own headless zacos9-wm and override these.
add_test_setup('isolated',
  env: {'WAYLAND_DISPLAY': 'zacos9-test-no-display', 'DISPLAY': '',
    # No live desktop state: with a theme installed, window text renders
    # in the theme's faces, so metric assertions need the built-ins.
    'XDG_CONFIG_HOME': meson.project_build_root() / 'test-home',
    # No host disks: otherwise a developer's USB drive makes the Finder
    # offer to erase it over the test window.
    'ZACOS9_DISK_HELPER': '',
    # The Python tests' shared helpers (tests/harness/zacos9test.py).
    'PYTHONPATH': meson.project_source_root() / 'tests/harness'},
  is_default: true,
)

subdir('lib')
subdir('compositor')
subdir('shell')
subdir('share')
subdir('session')
subdir('boot')
subdir('hardware')
subdir('system')
subdir('network')
subdir('po')

# Everything the package installs, against tests/baseline/installed-files.txt
# (the restructuring's safety net: a file that drops out of the package fails).
test('installed-files', find_program('python3'),
  args: [files('tests/baseline/test_installed_files.py'), meson.project_build_root(),
    files('tests/baseline/installed-files.txt')])

# The signed package repository: layout, signatures, APT update and download,
# and keeping the previous release's package.
test('repo', find_program('python3'),
  args: [files('tests/repo/test_repo.py'), files('scripts/build-repo.sh')],
  timeout: 180)

# The three binary packages partition what the build installs.
test('package-split', find_program('python3'),
  args: [files('tests/baseline/test_package_split.py'),
    meson.project_source_root()])

# Static units (no [Install]) are on demand, not started by the package
# scripts, and the login window's compositor has seatd for its seat.
test('packaging', find_program('python3'),
  args: [files('tests/baseline/test_packaging.py'), meson.project_source_root()])

# ZacOS 9 does not track its users: no known tracker endpoint in shipped
# source, and the update, Software and web-search code only contact the hosts
# PRIVACY.md lists. A new network feature must be added to both.
test('privacy', find_program('python3'),
  args: [files('tests/privacy/test_no_tracking.py'), meson.project_source_root()])

# The Mac OS 9 theme extractor (theming step 3).
test('theme-extractor', find_program('python3'),
  args: [files('tests/tools/test_extract_macos9.py'),
    meson.project_source_root() / 'tools' / 'extract-macos9-theme.py'])

# The HFS/HFS+ reader behind the Theme Installer's System Folder copy.
test('mac-hfs', find_program('python3'),
  args: [files('tests/tools/test_mac_hfs.py'),
    meson.project_source_root() / 'tools' / 'mac-hfs.py'])

# The Classic application catalog offers installer archives as well as
# extracted applications.
test('classic-apps', find_program('python3'),
  args: [files('tests/tools/test_classic_apps.py'),
    meson.project_source_root() / 'tools' / 'classic' / 'classic-apps.py'])

# The AppleWorks converter's input discovery and target naming.
test('convert-appleworks', find_program('python3'),
  args: [files('tests/tools/test_convert_appleworks.py'),
    meson.project_source_root() / 'tools' / 'appleworks' / 'convert-appleworks.py'])

# The AppleWorks LibreOffice interface settings merge without losing others.
test('configure-profile', find_program('python3'),
  args: [files('tests/tools/test_configure_profile.py'),
    meson.project_source_root() / 'tools' / 'appleworks' / 'configure-profile.py'])

# The font reader behind Font Case: Type 1 POST resources to PFB.
test('mac-fonts', find_program('python3'),
  args: [files('tests/tools/test_mac_fonts.py'),
    meson.project_source_root() / 'tools' / 'mac-fonts.py'])

# The cursor repair, with only the generated Pen/Pencil/Measure images replaced.
test('ai9-cursors', find_program('python3'),
  args: [files('tests/ai9/test_cursors.py'),
    meson.project_source_root() / 'tools' / 'ai9' / 'ai9-cursors.py'])

# The AI9 keymap reader, and the workspace's Illustrator keymap.
test('ai9-shortcuts', find_program('python3'),
  args: [files('tests/ai9/test_shortcuts.py'),
    meson.project_source_root() / 'tools' / 'ai9' / 'ai9-shortcuts.py',
    meson.project_source_root() / 'tools' / 'ai9' / 'adobe-illustrator-ai9.xml'])

# The Photoshop 6 tool shortcuts, and the workspace keymap.
test('ps6-shortcuts', find_program('python3'),
  args: [files('tests/tools/test_ps6_shortcuts.py'),
    meson.project_source_root() / 'tools' / 'photoshop6' / 'ps6-shortcuts.py'])

# Each Photoshop 6 tool key in a live GIMP workspace, when GIMP, Xvfb and
# the user's Photoshop 6 profile are installed.
test('ps6-tool-keys', find_program('python3'),
  args: [files('tools/photoshop6/ps6-live-check.py'),
    '--template',
    meson.project_source_root() / 'tools' / 'photoshop6' / 'shortcutsrc-template'],
  is_parallel: false,
  timeout: 240)

# Each AI9 tool key in a live workspace, when the app and Xvfb are installed.
test('ai9-tool-keys', find_program('python3'),
  args: [files('tests/ai9/test_tool_shortcuts.py')],
  is_parallel: false,
  timeout: 180)

# What the drawing, node, paint, mesh, pages and view tools produce.
test('ai9-tool-behavior', find_program('python3'),
  args: [files('tests/ai9/test_tool_behavior.py')],
  is_parallel: false,
  timeout: 240)

# The extractor the Theme Installer runs, and its decoder modules.
install_data(
  'tools/extract-macos9-theme.py',
  'tools/mac-hfs.py',
  'tools/mac-fonts.py',
  'tools/macicons.py',
  'tools/cursors/build_cursors.py',
  'tools/macfont.py',
  'tools/macpict.py',
  'tools/macsnd.py',
  'tools/macpat.py',
  'tools/macfont.py',
  'tools/pngwrite.py',
  'tools/fonts/t1_to_ttf.py',
  install_dir: get_option('datadir') / 'zacos9' / 'tools')

install_data('tools/fonts/zacos9-type1-to-ttf',
  install_dir: get_option('datadir') / 'zacos9' / 'tools',
  install_mode: 'rwxr-xr-x')

install_data(
  'tools/ai9/ai9-assets.py',
  'tools/ai9/ai9-cursors.py',
  'tools/ai9/ai9-shortcuts.py',
  'tools/ai9/adobe-illustrator-ai9.xml',
  'tools/ai9/preferences-template.xml',
  'tools/ai9/dialogs-state-ai9.ini',
  'tools/ai9/illustrator9.png',
  install_dir: get_option('datadir') / 'zacos9' / 'tools' / 'ai9')

install_data('share/zacos9/classic-apps.json',
  install_dir: get_option('datadir') / 'zacos9')

install_data('tools/classic/classic-apps.py',
  install_dir: get_option('datadir') / 'zacos9' / 'tools' / 'classic',
  install_mode: 'rwxr-xr-x')

install_data('tools/ai9/install-illustrator9.sh',
  install_dir: get_option('datadir') / 'zacos9' / 'tools' / 'ai9',
  install_mode: 'rwxr-xr-x')

install_data(
  'tools/photoshop6/ps6-assets.py',
  'tools/photoshop6/ps6-shortcuts.py',
  'tools/photoshop6/gimprc-template',
  'tools/photoshop6/sessionrc-template',
  'tools/photoshop6/toolrc-template',
  'tools/photoshop6/shortcutsrc-template',
  install_dir: get_option('datadir') / 'zacos9' / 'tools' / 'photoshop6')

install_data(
  'tools/photoshop6/themes/Photoshop6/gimp-light.css',
  install_dir: get_option('datadir') / 'zacos9' / 'tools' / 'photoshop6' / 'themes' / 'Photoshop6')

install_data('tools/photoshop6/install-photoshop6.sh',
  install_dir: get_option('datadir') / 'zacos9' / 'tools' / 'photoshop6',
  install_mode: 'rwxr-xr-x')

install_data('tools/appleworks/aw-assets.py',
  install_dir: get_option('datadir') / 'zacos9' / 'tools' / 'appleworks')

install_data('tools/appleworks/install-appleworks.sh',
  install_dir: get_option('datadir') / 'zacos9' / 'tools' / 'appleworks',
  install_mode: 'rwxr-xr-x')

install_data('tools/appleworks/appleworks-starting-points.py',
  install_dir: get_option('datadir') / 'zacos9' / 'tools' / 'appleworks',
  install_mode: 'rwxr-xr-x')

install_data('tools/appleworks/convert-appleworks.py',
  'tools/appleworks/configure-profile.py',
  'tools/appleworks/make-default-template.py',
  'tools/appleworks/make-document-template.py',
  install_dir: get_option('datadir') / 'zacos9' / 'tools' / 'appleworks',
  install_mode: 'rwxr-xr-x')

# Mac OS 9 icon decoder (theming, phase A).
test('macicons', find_program('python3'),
  args: [files('tests/tools/test_macicons.py'),
    meson.project_source_root() / 'tools' / 'macicons.py'])

# Mac OS 9 PICT decoder (theming, phase A).
test('macpict', find_program('python3'),
  args: [files('tests/tools/test_macpict.py'),
    meson.project_source_root() / 'tools' / 'macpict.py'])

# Mac OS 9 sound decoder (theming, phase A).
test('macsnd', find_program('python3'),
  args: [files('tests/tools/test_macsnd.py'),
    meson.project_source_root() / 'tools' / 'macsnd.py'])

# Mac OS 9 bitmap font reader (theming, fonts).
test('macfont', find_program('python3'),
  args: [files('tests/tools/test_macfont.py'),
    meson.project_source_root() / 'tools' / 'macfont.py'])

# Mac OS 9 pattern decoder (theming, phase A).
test('macpat', find_program('python3'),
  args: [files('tests/tools/test_macpat.py'),
    meson.project_source_root() / 'tools' / 'macpat.py'])

# Mac OS 9 font decoder (theming, phase D).
test('macfont', find_program('python3'),
  args: [files('tests/tools/test_macfont.py'),
    meson.project_source_root() / 'tools' / 'macfont.py'])

# PNG writer and scaling used by the theme extractor.
test('pngwrite', find_program('python3'),
  args: [files('tests/tools/test_pngwrite.py'),
    meson.project_source_root() / 'tools' / 'pngwrite.py'])
