# Configuring

To define a variable, define it as you would if you were declaring a *define* in
a GCC/Clang invocation (i.e.`-D${NAME}=${VALUE}`).

## Global Options

**Name**             |**Description**
:-------------------:|:----------:
`ipsd_language`      |The one language to build for.

## Python Options

These apply when `ipsd_language` is `python`, which requires `libpython`.

**Name**       |**Description**
:-------------:|:----------:
`ipsd_py_venv` |Absolute path of the virtual environment to build against.

The virtual environment must contain `cloudpickle` as well as any other packages you antipate users requiring.

## R Options

These apply when `ipsd_language` is `r`, which requires R built with `libR`.

**Name**         |**Description**
:---------------:|:----------:
`ipsd_rscript`   |`Rscript` of the R installation to build against.
`ipsd_r_library` |Absolute path of the `renv` library, as given by `renv::paths$library()`.

The library must contain `jsonlite` as well as any other packages you anticipate
users requiring. Its packages must be real directories, not links into the
`renv` cache (run `renv::isolate()` before doing anything).
