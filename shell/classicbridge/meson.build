executable('zacos9-classic-bridge',
  'main.cpp',
  dependencies: [shell_common_dep, platinum_dep, qt6, wayland_client],
  install: true,
)

install_data('zacos9-classic-bridge.desktop',
  install_dir: get_option('sysconfdir') / 'xdg' / 'autostart')
