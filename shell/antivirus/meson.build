# The virus check (ClamAV): the Downloads watch, the Scan and Quarantine
# windows; the Security control panel turns it on (system/antivirus).
executable('zacos9-antivirus',
  'main.cpp', 'avcore.cpp', 'avwindows.cpp',
  dependencies: [shell_common_dep, platinum_dep, qt6],
  install: true,
)
# Its name in the menu bar (the windows' app id).
install_data('zacos9-antivirus.desktop', install_dir: get_option('datadir') / 'applications')
# The watch starts at login, and does nothing unless the check is on.
install_data('zacos9-antivirus-watch.desktop',
  install_dir: get_option('sysconfdir') / 'xdg' / 'autostart')
test('antivirus-core',
  executable('test-antivirus-core', '../../tests/antivirus/test_avcore.cpp', 'avcore.cpp',
    include_directories: include_directories('.'),
    dependencies: [shell_common_dep, platinum_dep, qt6],
    build_by_default: false,
  ),
)
