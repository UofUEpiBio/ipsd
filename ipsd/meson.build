ipsd_src = ['articulate.c', 'dispatch.c', 'ipsd.c', 'seatbelt/seatbelt.c', 'support/host.c']
ipsd_deps = [aux_dep, libmicrohttpd_dep]

# Each of these compiles to nothing unless `seatbelt.h` selects it.
seatbelt_src = [
  'seatbelt/none/none.c',
  'seatbelt/pledge/pledge.c',
  'seatbelt/sandbox_init/sandbox_init.c',
  'seatbelt/seccomp/seccomp.c',
]

ipsd_c_args = [
  '-DIPSD_LANGUAGE="' + ipsd_language + '"',
  '-DIPSD_HELPER_NAME="ipsd-' + ipsd_language + '"',
]

if ipsd_language == 'python'
  python_config = custom_target(
    'python_config',
    input: ['support/python/gen_python_config.py', 'support/python/runner.py'],
    output: 'python_config.h',
    command: [python, '-I', '@INPUT0@', ipsd_py_venv, '@INPUT1@', '@OUTPUT@'],
    build_always_stale: true,
  )

  executable(
    'ipsd-python',
    ['support/python/python_helper.c', seatbelt_src, python_config],
    dependencies: [aux_dep, python_dep],
    install: true,
  )
else
  r_config = custom_target(
    'r_config',
    input: ['support/r/gen_r_config.R', 'support/r/runner.R'],
    output: 'r_config.h',
    command: [rscript, '--vanilla', '@INPUT0@', ipsd_r_library, '@INPUT1@', '@OUTPUT@'],
    build_always_stale: true,
  )

  executable(
    'ipsd-r',
    ['support/r/r_helper.c', seatbelt_src, r_config],
    dependencies: [aux_dep, r_dep],
    build_rpath: r_libdir,
    install_rpath: r_libdir,
    install: true,
  )
endif

executable(
  'ipsd',
  ipsd_src,
  dependencies: ipsd_deps,
  c_args: ipsd_c_args,
  install: true,
)
