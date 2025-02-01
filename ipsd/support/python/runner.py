import base64
import contextlib
import hashlib
import importlib.metadata
import io
import json
import os
import pickle
import shutil
import sys
import traceback
import types
import warnings

import cloudpickle

RESPONSE_FD = 3
MAX_OUTPUT = 4 * 1024 * 1024
MAX_STATE = 24 * 1024 * 1024


class CappedOutput(io.StringIO):
    def write(self, text):
        super().write(text[: max(MAX_OUTPUT - self.tell(), 0)])
        return len(text)


def fingerprint():
    packages = sorted(
        {f"{d.metadata['Name']}=={d.version}" for d in importlib.metadata.distributions()}
    )
    return hashlib.sha256("\n".join(packages).encode()).hexdigest()


def respond(payload):
    with os.fdopen(RESPONSE_FD, "wb") as stream:
        stream.write(payload)


def check(built):
    current = fingerprint()
    if current != built:
        print("[server] [warning] venv packages changed since ipsd was built", file=sys.stderr)

    with contextlib.suppress(ImportError):
        import matplotlib.pyplot  # noqa: F401

    respond(current.encode())


def rebind(value, namespace, seen):
    """Point restored functions at the live namespace instead of their private copy of it."""
    if id(value) in seen:
        return seen[id(value)]

    if isinstance(value, types.FunctionType) and value.__module__ == "__main__":
        function = types.FunctionType(
            value.__code__, namespace, value.__name__, value.__defaults__, value.__closure__
        )
        function.__kwdefaults__ = value.__kwdefaults__
        function.__dict__.update(value.__dict__)
        function.__qualname__ = value.__qualname__
        function.__doc__ = value.__doc__
        function.__annotations__ = value.__annotations__
        seen[id(value)] = function
        return function

    seen[id(value)] = value
    if isinstance(value, type) and value.__module__ == "__main__":
        for name, member in list(vars(value).items()):
            if isinstance(member, types.FunctionType):
                setattr(value, name, rebind(member, namespace, seen))

    return value


def load_state(state, namespace, environment, notes):
    envelope = pickle.loads(base64.b64decode(state))
    if envelope["environment"] != environment:
        notes.append("state was saved under a different set of packages")

    seen = {}
    for name, value in cloudpickle.loads(envelope["bindings"]).items():
        namespace[name] = rebind(value, namespace, seen)


def save_state(namespace, environment):
    bindings = {k: v for k, v in namespace.items() if not k.startswith("__")}
    dropped = []
    try:
        blob = cloudpickle.dumps(bindings)
    except Exception:
        for name, value in list(bindings.items()):
            try:
                cloudpickle.dumps(value)
            except Exception:
                dropped.append(name)
                del bindings[name]

        blob = cloudpickle.dumps(bindings)

    state = base64.b64encode(pickle.dumps({"environment": environment, "bindings": blob}))
    if len(state) > MAX_STATE:
        raise ValueError(f"state is {len(state)} bytes, the limit is {MAX_STATE}")

    return state.decode(), dropped


def collect_figures():
    pyplot = sys.modules.get("matplotlib.pyplot")
    if pyplot is None:
        return []

    figures = []
    for number in pyplot.get_fignums():
        buffer = io.BytesIO()
        pyplot.figure(number).savefig(buffer, format="png", dpi=100)
        figures.append(base64.b64encode(buffer.getvalue()).decode())

    pyplot.close("all")
    return figures


def describe(error):
    return {
        "type": type(error).__name__,
        "message": str(error),
        "traceback": "".join(traceback.format_exception(error)),
    }


def execute(request, environment):
    module = types.ModuleType("__main__")
    sys.modules["__main__"] = module
    namespace = module.__dict__

    out, err = CappedOutput(), CappedOutput()
    result = {"error": None, "figures": [], "state": None, "dropped": [], "warnings": []}
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        try:
            if request.get("state"):
                load_state(request["state"], namespace, environment, result["warnings"])
        except BaseException as error:
            # Hand the state back so a failed load doesn't replace it with an empty one.
            result.update(error=describe(error), state=request["state"], success=False)
            return result

        try:
            exec(compile(request["code"], "<request>", "exec"), namespace)
        except BaseException as error:
            result["error"] = describe(error)

        try:
            result["figures"] = collect_figures()
            result["state"], result["dropped"] = save_state(namespace, environment)
        except BaseException as error:
            result["error"] = result["error"] or describe(error)

    result["success"] = result["error"] is None
    result["stdout"] = out.getvalue()
    result["stderr"] = err.getvalue()
    return result


def main(checking, built):
    if checking:
        check(built)
        return

    cache = os.environ["IPSD_CACHE"]
    # Copy contents only: the sandbox forbids changing file metadata.
    for entry in os.scandir(cache):
        if entry.is_file():
            shutil.copyfile(entry.path, os.path.join(os.environ["MPLCONFIGDIR"], entry.name))
    warnings.filterwarnings("ignore", message=".*non-interactive.*")

    try:
        request = json.load(sys.stdin.buffer)
        if not isinstance(request.get("code"), str):
            raise ValueError("`code` must be a string")
    except (ValueError, AttributeError) as error:
        result = {"success": False, "error": describe(error)}
    else:
        result = execute(request, os.environ["IPSD_ENVIRONMENT"])

    respond(json.dumps(result).encode())
