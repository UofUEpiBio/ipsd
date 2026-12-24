# IPSD

> IPSD has been superceeded in our organization by Posit Cloud. It is
> in maintenance mode and not to be used, but is kept for providence.

IPSD (or interpreter passthrough server daemon) is software that enables clients
to run script code remotely over an HTTP connection, without putting the server
(and its stewards) in peril. The server daemon allows access to a
_pre-provisioned_ environment over a network. This is ideal for workshops,
hackathons, or technical product showcases.

With each interpreter instance running in a lightweight sandbox, as well as a
client-managed state architecture, IPSD is able to handle client populations
that may be much higher than would otherwise be possible with a conventional
container based aproach. This enables things like workshops to be easily hosted
on-prem on a consumer-grade laptop, without having to bother with cloud providers.

IPSD is written in C, and provides various security features.

- Syscall Restriction
- I/O Timeouts
- Resource Utilization Restrictions

## Installation

### Prelude

The server this is running on should be a Unix. Preferably, your platform should
be compatible with one of the syscall restriction mechanisms that IPSD supports.
See the below table.

##### Syscall Restriction Mechanisms

| **Method**                  | **Strength** | **Platform**                 |
| :-------------------------- | :----------- | :--------------------------- |
| `sandbox_init(3)`           | Strong       | macOS                        |
| `seccomp(2)` and Landlock   | Strong       | Linux 6.2+ (x86-64, AArch64) |
| `pledge(2)` and `unveil(2)` | Strong       | OpenBSD                      |

### Compilation

Please see `CONFIGURING.md`, as special care must be taken as to language virtual environments.

```bash
meson setup build ${YOUR_CONFIGURATION_STRING}
cd build
ninja
```

## Usage

Using IPSD is easy; you just start the daemon:

```
ipsd --address 127.0.0.1 --port 8080 --timeout 30 --memory 1024
```

Up to one request per CPU runs at once. Use `-t` (`--threads`) to change that.
Each running request has its own interpreter process, so lower it if memory is
tight.

Each request may use up to 1024 MiB of memory. Use `-m` (`--memory`, in MiB) to
change that.

Send code, along with the `state` from your previous response if you have one:

```bash
curl -X POST localhost:8080/execute/python -d '{"code": "x = 1", "state": null}'
```

The response holds `success`, `stdout`, `stderr`, `error`, `figures` (base64
PNGs), `state`, `dropped` (names that could not be saved) and `warnings`.

Treat `state` as opaque (e.x., on Python, this is a pickle).

If you want to daemonize it, you can use your operating system's provided
facility to do that.

It is recommended to place IPSD behind a reverse proxy, and run all
communication over HTTPS/TLS. You can use [Nginx](https://nginx.org/) or
[Caddy](https://caddyserver.com/) for this.
