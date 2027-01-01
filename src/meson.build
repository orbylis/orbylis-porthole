native_dependencies = [
    dependency('gobject-2.0'),
    dependency('glib-2.0', version: '>= 2.80'),
    dependency('freerdp3'),
    dependency('freerdp-client3'),
    dependency('winpr3'),
    dependency('libvncclient'),
    # The video connection, all of it in the Platform
    dependency('gstreamer-1.0'),
    dependency('gstreamer-sdp-1.0'),
    dependency('gstreamer-video-1.0'),
    dependency('gstreamer-webrtc-1.0'),
    dependency('gio-unix-2.0'),
    dependency('json-glib-1.0'),
    dependency('libsoup-3.0'),
    meson.get_compiler('c').find_library('m', required: false),
    # Asking the compositor whether a screen shows HDR
    dependency('gtk4-wayland'),
    dependency('wayland-client'),
]

# The colour management protocol's client side
wayland_scanner = find_program('wayland-scanner')
color_xml = dependency('wayland-protocols', version: '>= 1.41').get_variable('pkgdatadir') / 'staging' / 'color-management' / 'color-management-v1.xml'
color_protocol = [
    custom_target('color-header', input: color_xml, output: 'color-management-v1-client-protocol.h',
                  command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@']),
    custom_target('color-code', input: color_xml, output: 'color-management-v1-protocol.c',
                  command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@']),
]

native = static_library(
    'porthole-native',
    color_protocol,
    'native/porthole-hdr.c',
    'native/porthole-session.c',
    'native/porthole-rdp.c',
    'native/porthole-stream.c',
    'native/porthole-vnc.c',
    dependencies: native_dependencies,
    c_args: ['-DGST_USE_UNSTABLE_API'],
)
native_dep = declare_dependency(
    link_with: native,
    include_directories: include_directories('native'),
    dependencies: native_dependencies,
)

# Everything but main (), which the tests build too
program_sources = files(
    'Agent.vala',
    'Application.vala',
    'ConnectionPage.vala',
    'Device.vala',
    'Dialogs.vala',
    'Discovery.vala',
    'FullscreenBar.vala',
    'MainWindow.vala',
    'Orbylis.vala',
    'RemoteView.vala',
    'Secrets.vala',
    'Store.vala',
)
program_dependencies = [
    native_dep,
    dependency('gio-2.0'),
    dependency('gtk4', version: '>= 4.16'),
    dependency('granite-9'),
    dependency('json-glib-1.0'),
    dependency('libsecret-1'),
    dependency('libsoup-3.0'),
]
program_vala_args = [
    '--vapidir', meson.project_source_root() / 'vapi',
    '--pkg', 'porthole-native',
    '--pkg', 'config',
]
program_c_args = ['-include', meson.project_build_root() / 'config.h']

executable(
    app_id,
    'main.vala',
    program_sources,
    dependencies: program_dependencies,
    vala_args: program_vala_args,
    c_args: program_c_args,
    include_directories: config_dir,
    install: true,
)
