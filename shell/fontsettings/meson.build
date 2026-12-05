# The Font Manager control panel, and at login the
# Fontconfig file of the fonts chosen there (zacos9-fontsettings --update).
fontsettings_fontconfig = dependency('fontconfig')
executable('zacos9-fontsettings',
  'main.cpp', 'fontchoice.cpp', 'fontsettings.cpp',
  dependencies: [shell_common_dep, platinum_dep, qt6, fontsettings_fontconfig],
  install: true,
)
install_data('zacos9-fontsettings.desktop', install_dir: get_option('datadir') / 'applications')
test('font-settings',
  executable('test-font-settings', '../../tests/fontsettings/test_fontchoice.cpp', 'fontchoice.cpp',
    include_directories: include_directories('.'),
    dependencies: [shell_common_dep, platinum_dep, qt6, fontsettings_fontconfig],
    build_by_default: false,
  ),
  args: [meson.project_source_root() / 'assets' / 'fonts'],
)
