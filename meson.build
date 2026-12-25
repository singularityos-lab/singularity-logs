project('singularity-logs', 'c',
  version: '0.1.0',
  meson_version: '>= 0.59.0'
)

i18n = import('i18n')
add_project_arguments('-DGETTEXT_PACKAGE="singularity-logs"', language: 'c')
subdir('po')

foundation_binary = get_option('foundation_binary')

if get_option('legacy_vala')
  add_languages('vala', native: false)

  gtk_dep   = dependency('sit-1')
  gee_dep   = dependency('gee-0.8')
  json_dep  = dependency('json-glib-1.0')
  posix_dep = meson.get_compiler('vala').find_library('posix')

  systemd_dep = dependency('libsystemd', required: false)
  journal_deps = []
  if systemd_dep.found() and meson.get_compiler('c').has_function('sd_journal_open',
      dependencies: systemd_dep, prefix: '#include <systemd/sd-journal.h>')
    journal_deps = [systemd_dep]
    add_project_arguments('-D', 'HAVE_SD_JOURNAL', '--vapidir', meson.current_source_dir() / 'legacy' / 'vapi', language: 'vala')
  endif

  core_dep = dependency('sinty-system-1', required: false)
  core_deps = []
  if core_dep.found() and meson.get_compiler('c').has_function('sinty_logs_sealed',
      dependencies: core_dep, prefix: '#include <sinty-system/v1.h>')
    core_deps = [core_dep]
    add_project_arguments('-D', 'HAVE_SINTY_CORE', '--vapidir', meson.current_source_dir() / 'legacy' / 'vapi', '--pkg', 'sinty-system-1', language: 'vala')
  endif

  libsingularity_dep = dependency('singularity-1.0',
    fallback: ['libsingularity', 'libsingularity_dep']
  )

  if not meson.is_subproject() and libsingularity_dep.type_name() == 'internal'
    libsingularity_vapi_dir = join_paths(meson.project_build_root(), 'subprojects', 'libsingularity')
    add_project_arguments(['--vapidir=' + libsingularity_vapi_dir], language: 'vala')
  endif

  gnome = import('gnome')

  resources = gnome.compile_resources(
    'singularity-logs-resources',
    'resources/dev.sinty.logs.gresource.xml',
    source_dir: meson.current_source_dir() / 'data' / 'icons',
  )

  executable('singularity-logs',
    files('legacy/src/sources.vala', 'legacy/src/window.vala', 'legacy/src/search.vala', 'legacy/src/agent_intents.vala', 'legacy/src/app.vala') + [resources],
    dependencies: [gtk_dep, gee_dep, json_dep, posix_dep, libsingularity_dep] + journal_deps + core_deps,
    install: true
  )

  shared_module('singularity-logs-widget',
    files('legacy/src/sources.vala', 'legacy/widget/errors_widget.vala'),
    dependencies: [gtk_dep, gee_dep, json_dep, posix_dep, dependency('gio-unix-2.0'), libsingularity_dep] + journal_deps + core_deps,
    install: true,
    install_dir: get_option('libdir') / 'singularity' / 'widgets'
  )

  sources_test = executable('logs-test',
    files('legacy/src/sources.vala', 'legacy/sources_test.vala'),
    dependencies: [gee_dep, json_dep, posix_dep, dependency('gio-2.0')] + journal_deps + core_deps,
  )
  test('logs', sources_test, env: ['SEALED_DATA=' + meson.current_source_dir() / 'tests' / 'data' / 'sealed'])
elif foundation_binary == ''
  foundationc = find_program('foundationc')
  run_command('foundation', 'package', 'prepare', meson.current_source_dir() / 'singularity-logs', check: true)
  custom_target('singularity-logs',
    output: 'singularity-logs',
    command: [foundationc, 'build', meson.current_source_dir() / 'singularity-logs',
              '--backend', 'llvm', '-o', '@OUTPUT@'],
    build_always_stale: true,
    build_by_default: true,
    install: true,
    install_dir: get_option('bindir')
  )
else
  install_data(foundation_binary,
    rename: 'singularity-logs',
    install_mode: 'rwxr-xr-x',
    install_dir: get_option('bindir')
  )
endif

foundation_widget = get_option('foundation_widget')
if not get_option('legacy_vala') and foundation_widget == ''
  run_command('foundation', 'package', 'prepare', meson.current_source_dir() / 'widget', check: true)
  widget_bundle = custom_target('widget-bundle',
    output: 'widget-bundle',
    command: [find_program('foundationc'), 'build-library', meson.current_source_dir() / 'widget',
              '--backend', 'llvm', '--kind', 'shared', '-o', '@OUTPUT@'],
    build_always_stale: true
  )
  custom_target('widget-module',
    input: widget_bundle,
    output: 'libsingularity-logs-widget.so',
    command: ['cp', '@INPUT@' / 'lib' / 'libsingularity_logs_widget.so', '@OUTPUT@'],
    build_by_default: true,
    install: true,
    install_dir: get_option('libdir') / 'singularity' / 'widgets'
  )
elif not get_option('legacy_vala')
  install_data(foundation_widget,
    rename: 'libsingularity-logs-widget.so',
    install_mode: 'rwxr-xr-x',
    install_dir: get_option('libdir') / 'singularity' / 'widgets'
  )
endif

install_data('widget/dev.sinty.logs.recent-errors.widget',
  install_dir: get_option('datadir') / 'singularity' / 'widgets'
)

if not get_option('legacy_vala')
  install_data('data/icons/symbolic/logs-filter-symbolic.svg',
    install_dir: get_option('datadir') / 'singularity-logs' / 'icons' / 'hicolor' / 'scalable' / 'actions'
  )
endif

install_data('data/dev.sinty.logs.search-provider.ini',
  install_dir: get_option('datadir') / 'singularity' / 'search-providers',
  rename: 'dev.sinty.logs.ini'
)

service_conf = configuration_data()
service_conf.set('bindir', get_option('prefix') / get_option('bindir'))
configure_file(
  input: 'data/dev.sinty.logs.service.in',
  output: 'dev.sinty.logs.service',
  configuration: service_conf,
  install_dir: get_option('datadir') / 'dbus-1' / 'services'
)

install_data('data/dev.sinty.logs.desktop',
  install_dir: get_option('datadir') / 'applications'
)

install_data('data/icons/dev.sinty.logs.svg',
  install_dir: get_option('datadir') / 'icons' / 'hicolor' / 'scalable' / 'apps'
)

iride = find_program('iride', required: get_option('iride'))
if iride.found()
  custom_target('iride-icon',
    input: 'data/icons/iride/iride.json',
    output: 'dev.sinty.logs.iride',
    depend_files: files(
      'data/icons/iride/layers/000.svg',
      'data/icons/iride/layers/001.svg',
      'data/icons/iride/layers/002.svg',
      'data/icons/iride/layers/003.svg',
      'data/icons/iride/layers/004.svg',
      'data/icons/iride/layers/005.svg',
      'data/icons/iride/layers/006.svg',
      'data/icons/iride/layers/007.svg',
      'data/icons/iride/layers/008.svg',
      'data/icons/iride/layers/009.svg',
      'data/icons/iride/layers/010.svg',
      'data/icons/iride/layers/011.svg',
      'data/icons/iride/layers/012.svg',
      'data/icons/iride/layers/013.svg',
      'data/icons/iride/layers/014.svg',
      'data/icons/iride/layers/015.svg',
      'data/icons/iride/layers/016.svg',
      'data/icons/iride/layers/017.svg',
      'data/icons/iride/layers/018.svg',
      'data/icons/iride/layers/019.svg',
      'data/icons/iride/layers/020.svg',
      'data/icons/iride/layers/021.svg',
      'data/icons/iride/layers/022.svg',
      'data/icons/iride/layers/023.svg',
      'data/icons/iride/layers/024.svg',
      'data/icons/iride/layers/025.svg',
      'data/icons/iride/layers/026.svg',
      'data/icons/iride/layers/027.svg',
      'data/icons/iride/layers/028.svg',
    ),
    command: [iride, 'build', meson.current_source_dir() / 'data' / 'icons' / 'iride', '@OUTPUT@'],
    install: true,
    install_dir: get_option('datadir') / 'icons' / 'hicolor' / 'scalable' / 'apps'
  )
endif

install_subdir('guide/C',
  install_dir: get_option('datadir') / 'singularity' / 'help'
)
