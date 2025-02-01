MAX_OUTPUT <- 4 * 1024 * 1024
MAX_STATE <- 24 * 1024 * 1024

fingerprint <- function(library) {
    found <- utils::installed.packages(lib.loc = library, noCache = TRUE)
    listing <- tempfile()
    on.exit(unlink(listing))

    packages <- paste0(found[, "Package"], "==", found[, "Version"])
    writeLines(sort(packages, method = "radix"), listing)
    unname(tools::md5sum(listing))
}

r_version <- function() {
    paste(R.version$major, sub("\\..*", "", R.version$minor), sep = ".")
}

check <- function(built, version, library) {
    if (r_version() != version) {
        stop("ipsd was built for R ", version, ", rebuild against this installation")
    }

    loadNamespace("jsonlite", lib.loc = library)
    current <- fingerprint(library)
    if (current != built) {
        cat("[server] [warning] renv packages changed since ipsd was built\n", file = stderr())
    }

    current
}

read_request <- function() {
    input <- file("stdin", "rb")
    on.exit(close(input))

    chunks <- list()
    repeat {
        chunk <- readBin(input, "raw", 65536)
        if (length(chunk) == 0) {
            break
        }

        chunks[[length(chunks) + 1]] <- chunk
    }

    text <- rawToChar(as.raw(unlist(chunks)))
    Encoding(text) <- "UTF-8"
    jsonlite::fromJSON(text, simplifyVector = FALSE)
}

read_output <- function(path) {
    size <- min(file.size(path), MAX_OUTPUT)
    text <- readChar(path, size, useBytes = TRUE)
    if (length(text) == 0) {
        return("")
    }

    iconv(text, "UTF-8", "UTF-8", sub = "?")
}

describe <- function(error) {
    call <- conditionCall(error)
    where <- if (is.null(call)) "" else paste(" in", deparse(call)[1])

    list(
        type = class(error)[1],
        message = conditionMessage(error),
        traceback = paste0("Error", where, ": ", conditionMessage(error))
    )
}

open_figures <- function(directory) {
    count <- 0
    # Cairo on macOS needs XQuartz, and even asking about it loads those libraries.
    type <- if (startsWith(R.version$os, "darwin")) "quartz" else "cairo"

    options(device = function(...) {
        count <<- count + 1
        name <- sprintf("%03d-%%04d.png", count)
        grDevices::png(file.path(directory, name), width = 800, height = 600, type = type)
    })
}

collect_figures <- function(directory) {
    grDevices::graphics.off()

    lapply(sort(list.files(directory, full.names = TRUE), method = "radix"), function(path) {
        jsonlite::base64_enc(readBin(path, "raw", file.size(path)))
    })
}

load_state <- function(state, environment) {
    envelope <- unserialize(jsonlite::base64_dec(state))
    for (package in rev(envelope$packages)) {
        suppressPackageStartupMessages(library(package, character.only = TRUE))
    }

    list2env(envelope$bindings, globalenv())

    if (envelope$environment == environment) {
        list()
    } else {
        list("state was saved under a different set of packages")
    }
}

save_state <- function(environment, initial) {
    bindings <- mget(ls(globalenv()), envir = globalenv())
    lost <- vapply(
        bindings,
        function(value) typeof(value) == "externalptr" || inherits(value, "connection"),
        logical(1)
    )

    envelope <- list(
        environment = environment,
        packages = setdiff(.packages(), initial),
        bindings = bindings[!lost]
    )
    state <- jsonlite::base64_enc(serialize(envelope, NULL))
    state <- gsub("\n", "", state, fixed = TRUE)
    if (nchar(state) > MAX_STATE) {
        stop("state is ", nchar(state), " bytes, the limit is ", MAX_STATE)
    }

    list(state = state, dropped = as.list(names(bindings)[lost]))
}

# Quitting would end the process before it could respond.
refuse_to_quit <- function(...) {
    stop("quitting is not supported")
}

run_code <- function(code) {
    for (expression in parse(text = code, keep.source = FALSE)) {
        outcome <- withVisible(eval(expression, globalenv()))
        if (outcome$visible) {
            eval(quote(print(x)), list(x = outcome$value), globalenv())
        }
    }
}

warn <- function(warning) {
    message("Warning: ", conditionMessage(warning))
    invokeRestart("muffleWarning")
}

execute <- function(request, environment) {
    attach(list(quit = refuse_to_quit, q = refuse_to_quit), name = "ipsd", warn.conflicts = FALSE)
    initial <- .packages()
    figures <- tempfile("figures")
    dir.create(figures)
    open_figures(figures)

    out <- tempfile()
    err <- tempfile()
    out_stream <- file(out, "w")
    err_stream <- file(err, "w")
    sink(out_stream)
    sink(err_stream, type = "message")

    result <- list(
        error = NULL, figures = list(), state = NULL, dropped = list(), warnings = list()
    )
    attempt <- function(expression) {
        tryCatch(expression, error = function(error) {
            if (is.null(result$error)) {
                result$error <<- describe(error)
            }

            NULL
        })
    }

    loaded <- TRUE
    if (!is.null(request$state)) {
        notes <- attempt(load_state(request$state, environment))
        loaded <- !is.null(notes)
        if (loaded) {
            result$warnings <- notes
        } else {
            # Hand the state back so a failed load doesn't replace it with an empty one.
            result$state <- request$state
        }
    }

    if (loaded) {
        attempt(withCallingHandlers(run_code(request$code), warning = warn))
        collected <- attempt(collect_figures(figures))
        if (!is.null(collected)) {
            result$figures <- collected
        }

        saved <- attempt(save_state(environment, initial))
        if (!is.null(saved)) {
            result$state <- saved$state
            result$dropped <- saved$dropped
        }
    }

    while (sink.number() > 0) {
        sink()
    }
    sink(type = "message")
    close(out_stream)
    close(err_stream)

    result$success <- is.null(result$error)
    result$stdout <- read_output(out)
    result$stderr <- read_output(err)
    result
}

respond <- function(result) {
    charToRaw(enc2utf8(jsonlite::toJSON(result, auto_unbox = TRUE, null = "null")))
}

main <- function(checking, built, version, library) {
    .libPaths(library, include.site = FALSE)
    if (checking) {
        return(charToRaw(check(built, version, library)))
    }

    request <- tryCatch(read_request(), error = function(error) error)
    if (inherits(request, "error")) {
        return(respond(list(success = FALSE, error = describe(request))))
    }

    if (!is.character(request$code)) {
        error <- simpleError("`code` must be a string")
        return(respond(list(success = FALSE, error = describe(error))))
    }

    respond(execute(request, Sys.getenv("IPSD_ENVIRONMENT")))
}
