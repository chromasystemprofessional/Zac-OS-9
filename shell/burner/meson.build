# Disc Burner: an image to a blank CD/DVD with xorriso or cdrdao, or to a
# USB disk through the disk helper.
executable('zacos9-burner',
  'main.cpp', 'burn.cpp', 'burnerwindow.cpp',
  include_directories: include_directories('../common', '../files', '../panels'),
  link_with: [panelkit],
  dependencies: [shell_files_dep, shell_common_dep, platinum_dep, qt6, wayland_client],
  install: true,
)

test('burner-command',
  executable('test-burner-command', '../../tests/burner/test_burn.cpp', 'burn.cpp',
    include_directories: include_directories('../common', '../files'),
    dependencies: [shell_files_dep, shell_common_dep, platinum_dep, qt6],
    build_by_default: false,
  ),
  env: ['QT_QPA_PLATFORM=offscreen'],
)

test('burner-window',
  executable('test-burner-window', '../../tests/burner/test_window.cpp',
    'burn.cpp', 'burnerwindow.cpp',
    include_directories: include_directories('../common', '../files', '../panels'),
    link_with: [panelkit],
    dependencies: [shell_files_dep, shell_common_dep, platinum_dep, qt6, wayland_client],
    build_by_default: false,
  ),
  env: ['QT_QPA_PLATFORM=offscreen'],
)
