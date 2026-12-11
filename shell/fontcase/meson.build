# Font Case: reads the fonts on a Mac font disc, previews them, and
# installs them into the user's Fonts folder.
executable('zacos9-fontcase',
  'main.cpp', 'fontcase.cpp', 'catalog.cpp',
  include_directories: include_directories('../common', '../files', '../panels'),
  link_with: [panelkit],
  dependencies: [shell_files_dep, shell_common_dep, platinum_dep, qt6, wayland_client],
  install: true,
)

# A layout check that needs a font disc image; not part of the suite.
executable('test-fontcase-window',
  '../../tests/fontcase/test_window.cpp', 'fontcase.cpp', 'catalog.cpp',
  include_directories: include_directories('../common', '../files', '../panels'),
  link_with: [panelkit],
  dependencies: [shell_files_dep, shell_common_dep, platinum_dep, qt6, wayland_client],
  build_by_default: false,
)

test('font-case-model',
  executable('test-font-case',
    '../../tests/fontcase/test_catalog.cpp', 'catalog.cpp',
    include_directories: include_directories('../common', '../files'),
    dependencies: [shell_files_dep, shell_common_dep, platinum_dep, qt6],
    build_by_default: false,
  ),
  env: ['QT_QPA_PLATFORM=offscreen'],
)
