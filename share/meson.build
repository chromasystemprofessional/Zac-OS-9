subdir('applications')
subdir('themes')
subdir('xdg')
subdir('polkit')
# The lock screen's own PAM service (zacos9-lock falls back to "login").
install_data('pam.d/zacos9-lock', install_dir: get_option('sysconfdir') / 'pam.d')
# Screen Sharing's sound (zacos9-screenshare-host; also falls back to "login").
install_data('pam.d/zacos9-screenshare', install_dir: get_option('sysconfdir') / 'pam.d')
# The Help Center's books (zacos9-help).
install_subdir('zacos9/help', install_dir: get_option('datadir') / 'zacos9')
# xkb variants Debian has symbols for but leaves out of its rules XML
# (br(abnt2)); the Keyboard panel reads this after the system's list.
install_data('zacos9/xkb/rules/zacos9.xml',
  install_dir: get_option('datadir') / 'zacos9' / 'xkb' / 'rules')
# Fcitx 5's Japanese defaults (keyboard-jp, Mozc, active by default); the
# login item's command puts this directory on its XDG_CONFIG_DIRS only.
install_data('zacos9/japanese/xdg/fcitx5/profile', 'zacos9/japanese/xdg/fcitx5/config',
  install_dir: get_option('datadir') / 'zacos9' / 'japanese' / 'xdg' / 'fcitx5')
# ZacOS 9's own fonts as TrueType, for programs and the Fonts folder; built
# from the .pfont sources by tools/fonts/build_ttf.py (test fonts-ttf-current
# in lib/ checks they're current). Cloecoal is a contributed outline UI font
# offered beside them.
install_data('../assets/fonts/ZacOS9System-Regular.ttf', '../assets/fonts/ZacOS9Views-Regular.ttf',
  '../assets/fonts/ZacOS9Views-Italic.ttf', '../assets/fonts/Cloecoal-Regular.ttf',
  '../assets/fonts/Cloecoal-Italic.ttf',
  install_dir: get_option('datadir') / 'fonts' / 'truetype' / 'zacos9')
# The fonts programs see in a ZacOS session (zacos9-session sets FONTCONFIG_FILE).
install_data('fontconfig/zacos9-fonts.conf', install_dir: get_option('datadir') / 'zacos9' / 'fontconfig')
# CUPS: convert Adobe Reader/Acrobat PostScript to PDF, the format a
# driverless IPP printer can actually consume; see the file.
install_data('cups/mime/60-zacos9.convs',
  install_dir: get_option('datadir') / 'cups' / 'mime')
test('printing-postscript', find_program('python3'),
  args: [files('../tests/print/test_mime_convs.py'),
    files('cups/mime/60-zacos9.convs')])
test('fonts-for-programs', find_program('python3'),
  args: [files('../tests/fonts/test_fonts_for_programs.py'), files('fontconfig/zacos9-fonts.conf'),
    files('../shell/files/fonts.cpp'), files('../shell/fontsettings/fontchoice.cpp')],
  timeout: 180)
test('cloecoal-font', find_program('python3'),
  args: [files('../tests/fonts/test_cloecoal.py'),
    meson.project_source_root() / 'assets' / 'fonts'],
  timeout: 60)

# WhiteGate's first rules for the apps ZacOS ships, read at its first
# start once the Security control panel has installed it (harmless
# without it).
install_data('whitegate/50-zacos9.json',
  install_dir: get_option('datadir') / 'whitegate' / 'defaults.d')
