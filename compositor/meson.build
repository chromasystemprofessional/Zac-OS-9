wayland_server = dependency('wayland-server')
wayland_protos = dependency('wayland-protocols')
wlroots = dependency('wlroots-0.18', 'wlroots-0.20', method: 'pkg-config')
libinput = dependency('libinput') # tablet.c: a tablet's handedness
# output.c: whether a frame has damage to draw.
pixman = dependency('pixman-1')
xkbcommon = dependency('xkbcommon')
xcb_icccm = dependency('xcb-icccm').partial_dependency(compile_args: true, includes: true)
xcb = dependency('xcb')
libdrm = dependency('libdrm').partial_dependency(compile_args: true, includes: true)

wayland_scanner = find_program(
  dependency('wayland-scanner', native: true).get_variable('wayland_scanner'),
  native: true,
)
wl_protocol_dir = wayland_protos.get_variable('pkgdatadir')

protocols = [
  wl_protocol_dir / 'stable/xdg-shell/xdg-shell.xml',
  wl_protocol_dir / 'unstable/xdg-decoration/xdg-decoration-unstable-v1.xml',
  wl_protocol_dir / 'staging/cursor-shape/cursor-shape-v1.xml',
  wl_protocol_dir / 'unstable/xdg-output/xdg-output-unstable-v1.xml',
  wl_protocol_dir / 'stable/tablet/tablet-v2.xml',
  wl_protocol_dir / 'unstable/pointer-constraints/pointer-constraints-unstable-v1.xml',
  meson.project_source_root() / 'protocols/input-method-unstable-v2.xml',
  meson.project_source_root() / 'protocols/wlr-layer-shell-unstable-v1.xml',
  meson.project_source_root() / 'protocols/platinum-shell-v1.xml',
  meson.project_source_root() / 'protocols/zacos-snapshot-v1.xml',
  meson.project_source_root() / 'protocols/gtk-shell.xml',
]
protocol_headers = []
foreach xml : protocols
  protocol_headers += custom_target(xml.underscorify() + '_h',
    input: xml,
    output: '@BASENAME@-protocol.h',
    command: [wayland_scanner, 'server-header', '@INPUT@', '@OUTPUT@'],
  )
endforeach
# Our own protocol also needs its interface code on the server side.
protocol_headers += custom_target('platinum_shell_v1_c',
  input: meson.project_source_root() / 'protocols/platinum-shell-v1.xml',
  output: '@BASENAME@-protocol.c',
  command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
)
protocol_headers += custom_target('zacos_snapshot_v1_c',
  input: meson.project_source_root() / 'protocols/zacos-snapshot-v1.xml',
  output: '@BASENAME@-protocol.c',
  command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
)
# Xwayland's own xdg-output manager (xwayland_output.c).
protocol_headers += custom_target('xdg_output_c',
  input: wl_protocol_dir / 'unstable/xdg-output/xdg-output-unstable-v1.xml',
  output: '@BASENAME@-protocol.c',
  command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
)
protocol_headers += custom_target('gtk_shell_c',
  input: meson.project_source_root() / 'protocols/gtk-shell.xml',
  output: '@BASENAME@-protocol.c',
  command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
)

# Pure frame-drawing code, shared with the unit tests.
decor_lib = static_library('platinum-decor',
  'src/decor.c',
  'src/window_layout.c',
  dependencies: [platinum_dep],
)
decor_dep = declare_dependency(
  link_with: decor_lib,
  include_directories: include_directories('src'),
  dependencies: [platinum_dep],
)

# The ZacOS9 cursor theme, built next to zacos9-wm (build tree) and
# installed with the icon themes.
python3 = find_program('python3')
cursor_theme = custom_target('cursor-theme',
  input: meson.project_source_root() / 'assets/cursors/platinum-cursors.pcur',
  output: 'cursors.stamp',
  command: [python3, meson.project_source_root() / 'tools/cursors/build_cursors.py',
    '@INPUT@', meson.current_build_dir()],
  depend_files: [meson.project_source_root() / 'tools/cursors/build_cursors.py',
    meson.project_source_root() / 'assets/cursors/dog-bone.svg'],
  build_by_default: true,
)
install_subdir(meson.current_build_dir() / 'ZacOS9',
  install_dir: get_option('datadir') / 'icons')

compositor_exe = executable('zacos9-wm',
  'src/main.c',
  'src/output.c',
  'src/snapshot.c',
  'src/input.c',
  'src/kblayout.c',
  'src/fkeys.c',
  'src/access.c',
  'src/tablet.c',
  'src/touch.c',
  'src/touch_tap.c',
  'src/osk.c',
  'src/input_method.c',
  'src/window_sounds.c',
  'src/launch.c',
  'src/startup.c',
  'src/prefs.c',
  'src/primarygpu.c',
  'src/linearalloc.c',
  'src/logfilter.c',
  'src/idle.c',
  'src/lock.c',
  'src/idle_policy.c',
  'src/hotkey.c',
  'src/view.c',
  'src/xdg.c',
  'src/xwayland.c',
  'src/xwayland_output.c',
  'src/layers.c',
  'src/platinum_shell.c',
  'src/gtk_shell.c',
  'src/frame.c',
  'src/outline.c',
  'src/tracks.c',
  'src/pixbuf.c',
  protocol_headers,
  dependencies: [decor_dep, wayland_server, wlroots, pixman, xkbcommon, libdrm, xcb_icccm, xcb, libinput,
    meson.get_compiler('c').find_library('m')],
  link_depends: cursor_theme,
  install: true,
)

test('decor',
  executable('test-decor',
    '../tests/compositor/test_decor.c',
    dependencies: [decor_dep],
    build_by_default: false,
  ),
  args: [meson.project_source_root() / 'tools/measure/figs'],
)

test('decor-geometry',
  executable('test-decor-geometry',
    '../tests/compositor/test_decor_geometry.c',
    dependencies: [decor_dep],
    build_by_default: false,
  ),
)

test('decor-chrome',
  executable('test-decor-chrome',
    '../tests/compositor/test_decor_chrome.c',
    dependencies: [decor_dep],
    build_by_default: false,
  ),
)

test('window-layout',
  executable('test-window-layout',
    '../tests/compositor/test_window_layout.c',
    dependencies: [decor_dep],
    build_by_default: false,
  ),
)

test('function-keys',
  executable('test-fkeys',
    '../tests/compositor/test_fkeys.c', 'src/fkeys.c',
    include_directories: include_directories('src'),
    dependencies: [platinum_dep, xkbcommon],
    build_by_default: false,
  ),
)

test('keyboard-layouts',
  executable('test-kblayout',
    '../tests/compositor/test_kblayout.c', 'src/kblayout.c',
    include_directories: include_directories('src'),
    dependencies: [platinum_dep, xkbcommon],
    build_by_default: false,
  ),
)

test('startup-displays',
  executable('test-startup',
    '../tests/compositor/test_startup.c', 'src/startup.c', 'src/pixbuf.c',
    include_directories: include_directories('src'),
    dependencies: [platinum_dep, wayland_server, wlroots],
    build_by_default: false,
  ),
  env: ['ZACOS9_STARTUP=1'],
)

# Screens start at the origin, a saved one not connected leaving no gap (Krita's tablet).
test('display-origin', python3,
  args: [files('../tests/compositor/test_display_origin.py'), compositor_exe],
  timeout: 60,
)
# The Monitors panel's one-screen scale stays on the screen it was chosen on.
test('display-scale', python3,
  args: [files('../tests/compositor/test_display_scale.py'), compositor_exe],
  timeout: 60,
)
# A screen's rotation is applied, and the layout uses its rotated size.
test('display-rotation', python3,
  args: [files('../tests/compositor/test_display_rotation.py'), compositor_exe],
  timeout: 60,
)
# The card with the largest connected screen renders (onboard HDMI makes the
# integrated GPU the boot VGA device, and wlroots renders on that).
test('primary-gpu',
  executable('test-primarygpu',
    '../tests/compositor/test_primarygpu.c', 'src/primarygpu.c',
    include_directories: include_directories('src'),
    build_by_default: false,
  ),
)
# The Vulkan multi-GPU fallback forces primary output buffers to LINEAR so the
# other card's Vulkan renderer can sample them.
test('linear-alloc',
  executable('test-linearalloc',
    '../tests/compositor/test_linearalloc.c', 'src/linearalloc.c',
    include_directories: include_directories('src'),
    dependencies: [wlroots, libdrm],
    build_by_default: false,
  ),
)
# One "Failed to pick cursor plane format" per pointer motion, printed once.
test('log-filter',
  executable('test-logfilter',
    '../tests/compositor/test_logfilter.c', 'src/logfilter.c',
    include_directories: include_directories('src'),
    dependencies: [wlroots],
    build_by_default: false,
  ),
)
test('cursor-theme', python3,
  args: [files('../tests/compositor/test_cursors.py'),
    meson.project_source_root() / 'tools/cursors/build_cursors.py',
    meson.project_source_root() / 'assets/cursors/platinum-cursors.pcur'],
)
test('launch-feedback',
  executable('test-launch',
    '../tests/compositor/test_launch.c', 'src/launch.c',
    include_directories: include_directories('src'),
    dependencies: [platinum_dep, wayland_server, wlroots],
    build_by_default: false,
  ),
  timeout: 20,
)
test('virtual-pointer-output',
  executable('test-virtual-pointer',
    '../tests/compositor/test_virtual_pointer.c',
    protocol_headers,
    include_directories: include_directories('src'),
    dependencies: [decor_dep, wayland_server, wlroots, pixman, xkbcommon, libinput],
    c_args: ['-ffunction-sections', '-fdata-sections'],
    link_args: ['-Wl,--gc-sections'],
    build_by_default: false,
  ),
)

test('implicit-grab',
  executable('test-implicit-grab',
    '../tests/compositor/test_implicit_grab.c',
    protocol_headers,
    include_directories: include_directories('src'),
    dependencies: [decor_dep, wayland_server, wlroots, pixman, xkbcommon, libinput],
    c_args: ['-ffunction-sections', '-fdata-sections'],
    link_args: ['-Wl,--gc-sections'],
    build_by_default: false,
  ),
)

test('access',
  executable('test-access',
    '../tests/compositor/test_access.c',
    protocol_headers,
    include_directories: include_directories('src', '../lib'),
    dependencies: [decor_dep, wayland_server, wlroots, pixman, xkbcommon, libinput, meson.get_compiler('c').find_library('m')],
    c_args: ['-ffunction-sections', '-fdata-sections'],
    link_args: ['-Wl,--gc-sections'],
    build_by_default: false,
  ),
)

test('window-sounds',
  executable('test-window-sounds',
    '../tests/compositor/test_window_sounds.c', 'src/window_sounds.c',
    include_directories: include_directories('src', '../lib'),
    build_by_default: false,
  ),
)

test('content-inset',
  executable('test-content-inset',
    '../tests/compositor/test_content_inset.c', 'src/view.c', 'src/frame.c', 'src/pixbuf.c',
    protocol_headers,
    include_directories: include_directories('src'),
    dependencies: [decor_dep, wayland_server, wlroots, libdrm],
    c_args: ['-ffunction-sections', '-fdata-sections'],
    link_args: ['-Wl,--gc-sections'],
    build_by_default: false,
  ),
)

test('default-window-place',
  executable('test-default-place',
    '../tests/compositor/test_default_place.c', 'src/view.c', 'src/frame.c', 'src/pixbuf.c',
    protocol_headers,
    include_directories: include_directories('src'),
    dependencies: [decor_dep, wayland_server, wlroots, libdrm],
    c_args: ['-ffunction-sections', '-fdata-sections'],
    link_args: ['-Wl,--gc-sections'],
    build_by_default: false,
  ),
)

test('xwayland-output',
  executable('test-xwayland-output',
    '../tests/compositor/test_xwayland_output.c', 'src/xwayland_output.c',
    protocol_headers,
    include_directories: include_directories('src'),
    dependencies: [decor_dep, wayland_server, wlroots, libdrm],
    c_args: ['-ffunction-sections', '-fdata-sections'],
    link_args: ['-Wl,--gc-sections'],
    build_by_default: false,
  ),
)

# X11 windows switching override-redirect (Tk's menus) once aborted the compositor.
test('override-redirect', find_program('python3'),
  args: [files('../tests/compositor/test_override_redirect.py'), compositor_exe,
    executable('override-redirect-client', '../tests/compositor/override_redirect_client.c',
      dependencies: xcb)],
  timeout: 60,
)

test('snapshot-output-state',
  executable('test-snapshot-state', '../tests/compositor/test_snapshot.c', 'src/pixbuf.c',
    protocol_headers,
    include_directories: include_directories('src'),
    dependencies: [decor_dep, wayland_server, wlroots, libdrm],
    link_args: ['-Wl,--wrap=wlr_output_from_resource',
      '-Wl,--wrap=wlr_output_layout_get_box'],
    build_by_default: false,
  ),
)

# The touchscreen's tap and two-finger tap (a right-click).
test('touch-tap',
  executable('test-touch-tap',
    '../tests/compositor/test_touch_tap.c', 'src/touch_tap.c',
    include_directories: include_directories('src'),
    build_by_default: false,
  ),
)

test('idle-policy',
  executable('test-idle-policy',
    '../tests/compositor/test_idle_policy.c', 'src/idle_policy.c',
    include_directories: include_directories('src'),
    build_by_default: false,
  ),
)

test('collar-hotkey',
  executable('test-hotkey',
    '../tests/compositor/test_hotkey.c', 'src/hotkey.c',
    include_directories: include_directories('src'),
    dependencies: [wlroots, xkbcommon],
    build_by_default: false,
  ),
)

test('frontdesk-shell', python3,
  args: [files('../tests/compositor/test_frontdesk_shell.py'), compositor_exe],
  timeout: 30,
)
