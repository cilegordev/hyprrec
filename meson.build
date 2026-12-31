project('hyprrec', 'c', 'cpp',
  version: '0.6.0',
  meson_version: '>=1.0.0',
  default_options: ['cpp_std=c++20', 'buildtype=release', 'warning_level=2'])

deps = [
  dependency('wayland-client'),
  dependency('wayland-cursor'),
  dependency('pangocairo'),
  dependency('libpulse-simple'),
  dependency('jsoncpp'),
  dependency('libsystemd'),
  dependency('hyprlang', version: '>=0.5.0'),
  dependency('threads'),
]

wp_dir = dependency('wayland-protocols').get_variable(pkgconfig: 'pkgdatadir')
scanner = find_program('wayland-scanner')

protocols = [
  'protocols/wlr-screencopy-unstable-v1.xml',
  'protocols/wlr-layer-shell-unstable-v1.xml',
  'protocols/wlr-foreign-toplevel-management-unstable-v1.xml',
  'protocols/hyprland-toplevel-export-v1.xml',
  wp_dir / 'stable/xdg-shell/xdg-shell.xml',
  wp_dir / 'stable/viewporter/viewporter.xml',
]

generated = []
foreach xml : protocols
  generated += custom_target(
    input: xml,
    output: '@BASENAME@-client-protocol.h',
    command: [scanner, 'client-header', '@INPUT@', '@OUTPUT@'])
  generated += custom_target(
    input: xml,
    output: '@BASENAME@-protocol.c',
    command: [scanner, 'private-code', '@INPUT@', '@OUTPUT@'])
endforeach

executable('hyprrec',
  'src/main.cpp', 'src/config.cpp', 'src/ipc.cpp', 'src/wayland.cpp', 'src/record.cpp', 'src/ui.cpp',
  generated,
  dependencies: deps,
  cpp_args: ['-Wno-missing-field-initializers', '-DVERSION="' + meson.project_version() + '"'],
  install: true)

install_data('data/hyprrec.desktop', install_dir: get_option('datadir') / 'applications')
install_data('data/hyprrec.png', install_dir: get_option('datadir') / 'pixmaps')
install_data('data/hyprrec.svg', install_dir: get_option('datadir') / 'icons/hicolor/scalable/apps')
install_data('config/hyprrec.conf', 'config/hyprland-snippet.conf',
  install_dir: get_option('datadir') / 'hyprrec')
