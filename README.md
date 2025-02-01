# IPSD

> IPSD is unfinished software; see `TODO.md`.

IPSD (or interpreter passthrough server daemon) is software that enables clients
to run script code remotely over an HTTP connection, without putting the server
(and its stewards) in grave peril. The server daemon allows access to a
*pre-provisioned* environment over a network. This is ideal for workshops,
hackathons, or technical product showcases.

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

Finally, you can compile.

```bash
# Get
git clone https://github.com/UofUEpiBio/ipsd.git
cd ipsd

# Compile
meson setup build ${YOUR_CONFIGURATION_STRING}
cd build
ninja

# Install, optional
sudo ninja install
```

## Usage

Using IPSD is easy; you just start the daemon:

```
ipsd --address 127.0.0.1 --port 8080 --timeout 30
```

Up to one request per CPU runs at once. Use `-t` (`--threads`) to change that.
Each running request has its own interpreter process, so lower it if memory is
tight.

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

## Disclaimer

The authors of this software, nor any organization they are associated with,
may be held responsible--legally and morally--for any damages caused by this
software.
