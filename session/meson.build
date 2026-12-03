# The login session: a wayland-sessions entry that runs zacos9-session.
install_data('zacos9-session', install_dir: get_option('bindir'),
  install_mode: 'rwxr-xr-x')
install_data('zacos9.desktop',
  install_dir: get_option('datadir') / 'wayland-sessions')
install_data('zacos9-desktop-places', install_dir: get_option('bindir'),
  install_mode: 'rwxr-xr-x')
install_data('zacos9-shutdown-items', install_dir: get_option('bindir'),
  install_mode: 'rwxr-xr-x')
install_data('zacos9-web-sharing', install_dir: get_option('bindir'),
  install_mode: 'rwxr-xr-x')
# Starts Fcitx 5 only in a Japanese session (the login item's command).
install_data('zacos9-fcitx-autostart', install_dir: get_option('bindir'),
  install_mode: 'rwxr-xr-x')
# Asks Fcitx to connect to X11 for its XIM once Xwayland has started (the
# compositor runs it): Fcitx starts without DISPLAY so it doesn't start
# Xwayland itself.
install_data('zacos9-xim-connect', install_dir: get_option('bindir'),
  install_mode: 'rwxr-xr-x')
# xdg-open for the session: opens through GIO and returns at once, instead
# of waiting for the browser to quit (zacos9-session puts its folder first
# on PATH).
install_data('xdg-open', install_dir: get_option('libexecdir') / 'zacos9' / 'bin',
  install_mode: 'rwxr-xr-x')
test('xdg-open', find_program('sh'),
  args: [files('../tests/session/test_xdg_open.sh'), files('xdg-open')])
# Starts the session's polkit agent only when another one is not running.
install_data('zacos9-polkit-agent', install_dir: get_option('bindir'),
  install_mode: 'rwxr-xr-x')
test('desktop-places', find_program('python3'),
  args: [files('../tests/finder/test_desktop_places.py'), files('zacos9-desktop-places')])
test('desktop-gtk', find_program('python3'),
  args: [files('../tests/finder/test_desktop_gtk.py'), compositor_exe.full_path(),
    files('zacos9-desktop-places')],
  depends: compositor_exe,
  timeout: 30)
test('shutdown-items', find_program('python3'),
  args: [files('../tests/session/test_shutdown_items.py'), files('zacos9-shutdown-items')],
  timeout: 15)
test('safe-mode-session', find_program('python3'),
  args: [files('../tests/session/test_safe_mode.py'), files('zacos9-session')],
  timeout: 15)
test('frontdesk-session', find_program('python3'),
  args: [files('../tests/session/test_frontdesk_session.py'), files('zacos9-session')],
  timeout: 20)
test('web-sharing', find_program('python3'),
  args: [files('../tests/session/test_web_sharing.py'), files('zacos9-web-sharing')],
  timeout: 30)
test('fcitx-autostart', find_program('sh'),
  args: [files('../tests/session/test_fcitx_autostart.sh'), files('zacos9-fcitx-autostart')],
  timeout: 30)
test('polkit-agent', find_program('sh'),
  args: [files('../tests/session/test_polkit_agent.sh'), files('zacos9-polkit-agent')],
  timeout: 15)
# The login screen's command (greetd's default_session).
install_data('zacos9-greeter', install_dir: get_option('libexecdir') / 'zacos9',
  install_mode: 'rwxr-xr-x')
