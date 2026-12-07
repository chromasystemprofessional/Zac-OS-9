# The boot screens. The boot splash: a plymouth theme with Happy Zac on
# white, then the Mac OS 9-style startup panel over the desktop pattern (and
# a progress bar when shutting down); zacos9-wm takes over with Happy Zac in
# the same place (compositor/src/startup.c). Before it, GRUB shows Happy Zac
# too: on the live medium from iso/config/bootloaders; on an installed system
# from a picture made for the screen by zacos9-bootlogo (run by
# zacos9-install) and shown by 09_zacos9. The pictures, one per scale
# (lib/welcome.h), are made by tools/boot/make-boot-art.py.
boot_art_dir = meson.project_source_root() / 'assets' / 'boot'
happy_zac = []
boot_art = []
foreach n : ['1', '2', '3', '4', '5', '6']
  happy_zac += boot_art_dir / ('happy-zac-' + n + 'x.png')
  boot_art += [boot_art_dir / ('happy-zac-' + n + 'x.png'),
    boot_art_dir / ('zacos-logo-' + n + 'x.png'),
    boot_art_dir / ('zacos-wordmark-' + n + 'x.png')]
endforeach
install_data('plymouth/zacos9.plymouth', 'plymouth/zacos9.script',
  'plymouth/progress-box.png', 'plymouth/progress-fill.png', happy_zac,
  install_dir: get_option('datadir') / 'plymouth' / 'themes' / 'zacos9')
# For zacos9-wm and zacos9-bootlogo (lib/welcome.c's pl_boot_art).
install_data(boot_art, install_dir: get_option('datadir') / 'zacos9' / 'boot')

# The splash's startup panel, drawn now by the compositor's own code
# (boot/make-splash.c), so the two match when one hands over to the other.
make_splash = executable('make-splash', 'make-splash.c', dependencies: [platinum_dep])
custom_target('splash-art',
  output: ['startup-1x.png', 'startup-2x.png', 'startup-3x.png', 'startup-4x.png',
    'startup-5x.png', 'startup-6x.png', 'startup-fill-1x.png', 'startup-fill-2x.png',
    'startup-fill-3x.png', 'startup-fill-4x.png', 'startup-fill-5x.png',
    'startup-fill-6x.png', 'pattern.png', 'parade-1x.png', 'parade-2x.png',
    'parade-3x.png', 'parade-4x.png', 'parade-5x.png', 'parade-6x.png'],
  command: [make_splash, '@OUTDIR@', boot_art_dir],
  depend_files: boot_art,
  install: true,
  install_dir: get_option('datadir') / 'plymouth' / 'themes' / 'zacos9')

# The live extension parade at boot (boot/zacos9-parade.c); debhelper
# enables the unit.
parade = executable('zacos9-parade', 'zacos9-parade.c', dependencies: [platinum_dep],
  install: true, install_dir: get_option('libexecdir') / 'zacos9')
install_data('zacos9-parade.service',
  install_dir: get_option('prefix') / 'lib' / 'systemd' / 'system')
test('boot-parade', find_program('python3'),
  args: [files('../tests/boot/test_parade.py'), parade, files('../lib/extensions.c')])

# Handing the startup screen from the splash to the compositor.
install_data('zacos9-boot-handoff',
  install_dir: get_option('libexecdir') / 'zacos9', install_mode: 'rwxr-xr-x')
install_data('zacos9-boot-handoff.service',
  install_dir: get_option('prefix') / 'lib' / 'systemd' / 'system')
install_data('plymouth-quit.service.d/zacos9.conf',
  install_dir: get_option('prefix') / 'lib' / 'systemd' / 'system' / 'plymouth-quit.service.d')
install_data('plymouth-quit-wait.service.d/zacos9.conf',
  install_dir: get_option('prefix') / 'lib' / 'systemd' / 'system' / 'plymouth-quit-wait.service.d')
test('boot-handoff', find_program('python3'),
  args: [files('../tests/boot/test_handoff.py'), files('zacos9-boot-handoff')])

install_data('zacos9-bootlogo',
  install_dir: get_option('libexecdir') / 'zacos9', install_mode: 'rwxr-xr-x')
install_data('zacos9-rotate-boot',
  install_dir: get_option('libexecdir') / 'zacos9', install_mode: 'rwxr-xr-x')
install_data('09_zacos9', '31_zacos9_haiku',
  install_dir: get_option('sysconfdir') / 'grub.d', install_mode: 'rwxr-xr-x')
test('grub-haiku', find_program('sh'),
  args: [files('../tests/boot/test_grub_haiku.sh'), files('31_zacos9_haiku')])
test('rotate-boot', find_program('sh'),
  args: [files('../tests/boot/test_rotate_boot.sh'), files('zacos9-rotate-boot')])

test('boot-splash-displays', find_program('python3'),
  args: [files('../tests/boot/test_splash.py'), files('plymouth/zacos9.script')])
test('boot-splash-startup', find_program('python3'),
  args: [files('../tests/boot/test_splash.py'), files('plymouth/zacos9.script'), 'boot'])
