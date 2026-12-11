# The root helpers: each a script the desktop's programs run as root
# through pkexec, its polkit policy and rules, and their tests (see
# shell/common/process.h, runHelper()).
subdir('sharing')
subdir('appstore')
subdir('antivirus')
subdir('accounts')
subdir('home')
subdir('startupdisk')
subdir('modules')
subdir('memory')
subdir('disks')
subdir('installer')
subdir('setup')

# No root helper uses a guessable name in /tmp.
test('helpers-temporary-files', find_program('sh'),
  args: [files('../tests/session/test_helpers_tmp.sh'),
    files('sharing/zacos9-sharing-helper', 'appstore/zacos9-appstore-helper',
      'antivirus/zacos9-av-helper',
      'accounts/zacos9-accounts-helper', 'startupdisk/zacos9-startupdisk-helper',
      'modules/zacos9-modules-helper', 'memory/zacos9-memory-helper',
      'disks/zacos9-disk-helper', 'disks/zacos9-mac-mount',
      'installer/zacos9-install', 'setup/zacos9-setup-helper')])
