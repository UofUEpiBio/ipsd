project('ips', 'c', meson_version: '>1.1', version: '0.1.0')

cc = meson.get_compiler('c')

ipsd_language = get_option('ipsd_language')

if ipsd_language == 'python'
  ipsd_py_venv = get_option('ipsd_py_venv')
  if not ipsd_py_venv.startswith('/')
    error('`ipsd_py_venv` must be an absolute path to a virtual environment.')
  endif

  python = import('python').find_installation(ipsd_py_venv / 'bin' / 'python3')
  python_dep = python.dependency(embed: true)
else
  ipsd_r_library = get_option('ipsd_r_library')
  if not ipsd_r_library.startswith('/')
    error('`ipsd_r_library` must be the absolute path of an renv library.')
  endif

  rscript = find_program(get_option('ipsd_rscript'))
  r_include = run_command(rscript, '--vanilla', '-e', 'cat(R.home("include"))', check: true).stdout()
  r_libdir = run_command(rscript, '--vanilla', '-e', 'cat(R.home("lib"))', check: true).stdout()
  r_dep = declare_dependency(
    compile_args: ['-isystem', r_include],
    dependencies: cc.find_library('R', dirs: [r_libdir]),
  )
endif

libmicrohttpd_proj = subproject('libmicrohttpd')
libmicrohttpd_dep = libmicrohttpd_proj.get_variable('libmicrohttpd_dep')

subdir('aux')
subdir('ipsd')
