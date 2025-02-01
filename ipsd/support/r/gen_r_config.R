quote_path <- function(path) {
    if (grepl("[\"\\\\]", path)) {
        stop("unsupported character in path: ", path)
    }

    paste0("\"", path, "\"")
}

arguments <- commandArgs(trailingOnly = TRUE)
library_path <- normalizePath(arguments[1], mustWork = TRUE)
runner_path <- arguments[2]
output <- arguments[3]

# The sandbox cannot follow links out of the library, into the renv cache.
if (any(nzchar(Sys.readlink(list.files(library_path, full.names = TRUE))))) {
    stop("the library holds symlinks, run renv::isolate() in the project first")
}

runner <- new.env()
sys.source(runner_path, envir = runner)

.libPaths(library_path, include.site = FALSE)
if (!nzchar(system.file(package = "jsonlite", lib.loc = library_path))) {
    stop("jsonlite is not installed in ", library_path)
}

source_bytes <- c(as.integer(readBin(runner_path, "raw", file.size(runner_path))), 0L)
rows <- split(source_bytes, ceiling(seq_along(source_bytes) / 20))

lines <- c(
    paste("#define IPSD_R_HOME", quote_path(normalizePath(R.home()))),
    paste("#define IPSD_R_LIBRARY", quote_path(library_path)),
    paste("#define IPSD_R_VERSION", quote_path(runner$r_version())),
    paste("#define IPSD_R_FINGERPRINT", quote_path(runner$fingerprint(library_path))),
    "",
    "static const unsigned char ipsd_runner_source[] = {",
    vapply(rows, function(row) paste0("    ", paste0(row, ",", collapse = "")), character(1)),
    "};"
)

# Leave the header alone when nothing changed, so that nothing is rebuilt.
if (!file.exists(output) || !identical(readLines(output), unname(lines))) {
    writeLines(lines, output)
}
