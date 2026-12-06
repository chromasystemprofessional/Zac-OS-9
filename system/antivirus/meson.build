# The virus check's privileged helper (ClamAV installed from Debian's
# archive, freshclam's service), and the polkit action and rule that let
# administrators at the computer use it without a password.
install_data('zacos9-av-helper',
  install_dir: get_option('libexecdir') / 'zacos9', install_mode: 'rwxr-xr-x')
install_data('org.zacos9.antivirus.policy',
  install_dir: get_option('datadir') / 'polkit-1' / 'actions')
install_data('50-zacos9-antivirus.rules',
  install_dir: get_option('datadir') / 'polkit-1' / 'rules.d')
test('antivirus-authorization', find_program('python3'),
  args: [files('../../tests/antivirus/test_antivirus_rule.py'), files('50-zacos9-antivirus.rules')])
test('antivirus-helper', find_program('sh'),
  args: [files('../../tests/antivirus/test_av_helper.sh'), files('zacos9-av-helper')])
