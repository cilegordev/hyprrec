project('hyprrec', 'c', version: '0.5.1',
        default_options: ['c_std=gnu11', 'warning_level=1', 'buildtype=release'])

wayland_client = dependency('wayland-client')
scanner = find_program('wayland-scanner')
xml = 'protocols/wlr-screencopy-unstable-v1.xml'

proto_h = custom_target('screencopy-header', input: xml,
  output: 'wlr-screencopy-client-protocol.h',
  command: [scanner, 'client-header', '@INPUT@', '@OUTPUT@'])
proto_c = custom_target('screencopy-code', input: xml,
  output: 'wlr-screencopy-protocol.c',
  command: [scanner, 'private-code', '@INPUT@', '@OUTPUT@'])

executable('hyprrec-capture', 'src/hyprrec-capture.c', proto_c, proto_h,
  dependencies: wayland_client, install: true)
install_data('data/hyprrec.desktop', install_dir: get_option('datadir') / 'applications')
install_data('src/hyprrec', 'src/hyprrec-ui', install_dir: get_option('bindir'), install_mode: 'rwxr-xr-x')
install_data('data/hyprrec.png', install_dir: get_option('datadir') / 'pixmaps')
install_data('data/hyprrec.svg',
  install_dir: get_option('datadir') / 'icons/hicolor/scalable/apps')
