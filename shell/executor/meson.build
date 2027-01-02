# The native classic Mac launcher (Executor 2000), beside Old Dog.
configure_file(input: 'zacos9-executor', output: 'zacos9-executor', copy: true)
install_data('zacos9-executor', install_dir: get_option('bindir'),
  install_mode: 'rwxr-xr-x')
test('executor-launch', find_program('python3'),
  args: [files('../../tests/executor/test_launcher.py'), files('zacos9-executor')],
  env: ['PYTHONDONTWRITEBYTECODE=1'],
)
test('executor-build-paths', find_program('sh'),
  args: [files('../../tests/emulation/test_build_executor.sh'),
         files('../../emulation/build-executor.sh')],
)
test('executor-package-version', find_program('sh'),
  args: [files('../../tests/emulation/test_executor_package_version.sh'),
         files('../../packaging/executor/build-deb.sh')],
)
# Optional end-to-end check (skips without an emulator binary/SimpleText):
# Mac windows as ZacOS-framed toplevels, menus in the menu bar, input.
test('executor-desktop', find_program('python3'),
  args: [files('../../tests/executor/test_desktop.py'),
         compositor_exe, menubar_exe, vptr_exe],
  timeout: 90,
)
