# Home folders on another disk: the helper the Users control panel runs
# through pkexec, the login guard PAM runs, the polkit action, and the unit
# that finishes a scheduled move before the login window.
install_data('zacos9-home-helper',
  install_dir: get_option('libexecdir') / 'zacos9', install_mode: 'rwxr-xr-x')
install_data('zacos9-home-check',
  install_dir: get_option('libexecdir') / 'zacos9', install_mode: 'rwxr-xr-x')
install_data('zacos9-home-move.service',
  install_dir: get_option('prefix') / 'lib' / 'systemd' / 'system')
install_data('org.zacos9.home.policy',
  install_dir: get_option('datadir') / 'polkit-1' / 'actions')
install_data('zacos9-home',
  install_dir: get_option('datadir') / 'pam-configs')

test('home-helper', find_program('python3'),
  args: [files('../../tests/home/test_helper.py'), files('zacos9-home-helper')],
  timeout: 120)
