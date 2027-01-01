test(
    'porthole',
    executable(
        'porthole-test',
        'PortholeTest.vala',
        program_sources,
        dependencies: program_dependencies,
        vala_args: program_vala_args,
        c_args: program_c_args,
        include_directories: config_dir,
    ),
)

libvncserver = dependency('libvncserver', required: false)
if libvncserver.found()
    test('vnc', executable('vnc-test', 'vnc-test.c', dependencies: [native_dep, libvncserver]), timeout: 60)

    # The app itself, with a display
    test(
        'window',
        executable(
            'window-test',
            'WindowTest.vala',
            program_sources,
            dependencies: program_dependencies,
            vala_args: program_vala_args,
            c_args: program_c_args,
            include_directories: config_dir,
        ),
        args: [executable('vnc-server', 'vnc-server.c', dependencies: libvncserver)],
        timeout: 180,
    )
endif

test('rdp', executable('rdp-test', 'rdp-test.c', dependencies: native_dep), timeout: 120)

test('stream', executable('stream-test', 'stream-test.c', dependencies: [native_dep, dependency('gtk4')]), timeout: 120)
