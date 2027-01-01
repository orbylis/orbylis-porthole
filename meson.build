project(
    'org.orbylis.Porthole',
    'vala', 'c',
    version: '27.0',
    license: 'GPL-3.0-or-later',
    meson_version: '>= 1.1',
)

app_id = meson.project_name()

config_dir = include_directories('.')
config = configuration_data()
config.set_quoted('GETTEXT_PACKAGE', app_id)
config.set_quoted('LOCALEDIR', get_option('prefix') / get_option('localedir'))
configure_file(output: 'config.h', configuration: config)

add_project_arguments('-DG_LOG_DOMAIN="porthole"', '-D_GNU_SOURCE', language: 'c')

subdir('data')
subdir('src')
subdir('tests')
