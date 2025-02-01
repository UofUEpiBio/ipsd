import hashlib
import importlib.metadata
import importlib.util
import os
import sys


def quote(text):
    if '"' in text or "\\" in text:
        sys.exit(f"unsupported character in path: {text}")

    return f'"{text}"'


def main(venv, runner, output):
    if importlib.util.find_spec("cloudpickle") is None:
        sys.exit(f"cloudpickle is not installed in {venv}")

    packages = sorted(
        {f"{d.metadata['Name']}=={d.version}" for d in importlib.metadata.distributions()}
    )
    with open(runner, "rb") as stream:
        source = stream.read() + b"\0"

    lines = [
        f"#define IPSD_PY_VENV {quote(os.path.realpath(venv))}",
        f"#define IPSD_PY_BASE_PREFIX {quote(os.path.realpath(sys.base_prefix))}",
        f'#define IPSD_PY_VERSION "{sys.version_info.major}.{sys.version_info.minor}"',
        f'#define IPSD_PY_FINGERPRINT "{hashlib.sha256(chr(10).join(packages).encode()).hexdigest()}"',
        "",
        "static const unsigned char ipsd_runner_source[] = {",
        *(
            "    " + "".join(f"{byte}," for byte in source[i : i + 20])
            for i in range(0, len(source), 20)
        ),
        "};",
        "",
    ]
    text = "\n".join(lines)

    if os.path.exists(output):
        with open(output) as stream:
            if stream.read() == text:
                return

    with open(output, "w") as stream:
        stream.write(text)


if __name__ == "__main__":
    main(*sys.argv[1:])
