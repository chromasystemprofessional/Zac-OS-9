# Software Update (Apple menu): ZacOS 9 releases from GitHub, Debian's
# updates through apt; installs through zacos9-appstore-helper.

# Software Update's checks: reading a GitHub release and apt's simulation,
# and Debian version order (dpkg's own); no network, nothing installed.
test('update-check',
  executable('test-update-check',
    '../../tests/update/test_updatecheck.cpp',
    'updatecheck.cpp',
    dependencies: [shell_common_dep, qt6],
    build_by_default: false,
  ),
  timeout: 60,
)

# WhiteGate's pinned release (whitegate.cpp): the package for each
# architecture, its checksum, and reading the release's SHA256SUMS.
test('whitegate-release',
  executable('test-whitegate-release',
    '../../tests/update/test_whitegate.cpp',
    'whitegate.cpp',
    include_directories: include_directories('.'),
    dependencies: [qt6],
    build_by_default: false,
  ),
)

# Software Update's daily check (a user timer; Check daily turns it off).
install_data('zacos9-update-check.service', 'zacos9-update-check.timer',
  install_dir: get_option('prefix') / 'lib' / 'systemd' / 'user')

# What's New after a restart: shown once per version at login (a system
# autostart entry; turning it off in Startup Items turns the popup off).
# The notes for each version ship in the package; the seen version is
# remembered in ~/.config/zacos9/whatsnew-seen.
install_data('zacos9-whatsnew.desktop',
  install_dir: get_option('sysconfdir') / 'xdg' / 'autostart')
# Every note is listed: a new release adds its file here, and the
# release-truth test fails if the changelog names a version that is missing
# from this list, so an upgrade cannot silently lose its What's New window.
install_data(
  'whatsnew/1.7.0.txt',
  'whatsnew/1.7.1.txt',
  'whatsnew/1.7.2.txt',
  'whatsnew/1.7.3.txt',
  'whatsnew/1.7.4.txt',
  'whatsnew/1.7.5.txt',
  'whatsnew/1.7.6.txt',
  'whatsnew/1.8.0.txt',
  'whatsnew/1.11.0.txt',
  'whatsnew/1.12.0.txt',
  'whatsnew/1.13.0.txt',
  'whatsnew/1.14.0.txt',
  'whatsnew/1.14.1.txt',
  'whatsnew/1.14.2.txt',
  'whatsnew/1.14.3.txt',
  'whatsnew/1.18.0.txt',
  'whatsnew/1.18.1.txt',
  'whatsnew/1.18.2.txt',
  'whatsnew/1.18.3.txt',
  'whatsnew/1.18.4.txt',
  'whatsnew/1.18.5.txt',
  'whatsnew/1.18.6.txt',
  'whatsnew/1.18.7.txt',
  'whatsnew/1.18.8.txt',
  'whatsnew/1.18.9.txt',
  'whatsnew/1.18.10.txt',
  'whatsnew/1.18.11.txt',
  'whatsnew/1.18.12.txt',
  'whatsnew/1.18.13.txt',
  'whatsnew/1.18.14.txt',
  'whatsnew/1.18.15.txt',
  'whatsnew/1.18.16.txt',
  'whatsnew/1.18.17.txt',
  'whatsnew/1.18.18.txt',
  'whatsnew/1.18.19.txt',
  'whatsnew/1.18.20.txt',
  'whatsnew/1.18.21.txt',
  'whatsnew/1.18.22.txt',
  'whatsnew/1.18.23.txt',
  'whatsnew/1.18.24.txt',
  'whatsnew/1.18.25.txt',
  'whatsnew/1.18.26.txt',
  'whatsnew/1.18.27.txt',
  'whatsnew/1.18.28.txt',
  'whatsnew/1.18.29.txt',
  'whatsnew/1.18.30.txt',
  'whatsnew/1.18.31.txt',
  'whatsnew/1.18.32.txt',
  'whatsnew/1.18.33.txt',
  'whatsnew/1.18.34.txt',
  'whatsnew/1.18.35.txt',
  'whatsnew/1.18.36.txt',
  'whatsnew/1.18.37.txt',
  'whatsnew/1.18.38.txt',
  'whatsnew/1.18.39.txt',
  'whatsnew/1.18.40.txt',
  'whatsnew/1.18.41.txt',
  'whatsnew/1.18.42.txt',
  'whatsnew/1.18.43.txt',
  'whatsnew/1.18.44.txt',
  'whatsnew/1.18.45.txt',
  'whatsnew/1.18.46.txt',
  'whatsnew/1.18.47.txt',
  'whatsnew/1.18.48.txt',
  'whatsnew/1.18.49.txt',
  'whatsnew/1.18.50.txt',
  'whatsnew/1.18.51.txt',
  'whatsnew/1.18.52.txt',
  'whatsnew/1.18.53.txt',
  'whatsnew/1.18.54.txt',
  'whatsnew/1.18.55.txt',
  'whatsnew/1.18.56.txt',
  'whatsnew/1.18.57.txt',
  'whatsnew/1.18.58.txt',
  'whatsnew/1.18.59.txt',
  'whatsnew/1.18.60.txt',
  install_dir: get_option('datadir') / 'zacos9' / 'whatsnew')

executable('zacos9-update',
  'main.cpp',
  'update.cpp',
  'updatecheck.cpp',
  'whitegate.cpp',
  link_with: [panelkit, storeclient_lib],
  include_directories: include_directories('../finder', '../print', '../panels', '../store'),
  dependencies: [shell_common_dep, platinum_dep, qt6, wayland_client],
  install: true,
)
