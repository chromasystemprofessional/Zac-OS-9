# The Mac Classic App Installer: a 68K Mac installer into Applications >
# Mac Classic Apps (Executor 2000).
executable('zacos9-macinstall',
  'main.cpp',
  'macinstall.cpp',
  include_directories: include_directories('../common', '../files', '../panels'),
  link_with: [panelkit],
  dependencies: [shell_files_dep, shell_common_dep, platinum_dep, qt6, wayland_client],
  install: true,
)
