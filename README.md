# Switch Shell

A native SSH terminal for Nintendo Switch homebrew, designed for handheld use.
Connect to your servers using a password or an RSA private key, type with the
on-screen keyboard, and optionally route a connection through an HTTP proxy.

![SSH terminal running on Switch](docs/screenshots/terminal.png)

## Features

- Saved connection profiles with hostname/IP, SSH port, username, and authentication method.
- Password authentication or RSA PEM private keys, including encrypted keys.
- Private-key picker for files on the SD card.
- Optional HTTP CONNECT proxy with Basic authentication.
- SHA-256 server fingerprints, first-use confirmation, and `known_hosts` verification.
- Touch keyboard with Shift, Ctrl, Alt, Esc, Tab, arrows, and shell punctuation.
- Controller input, plus the system keyboard for profile fields, secrets, and longer text.
- UTF-8 terminal, 256 colors, true color, alternate screen, PTY resizing, and 2,000 lines of scrollback.
- One `.nro` with embedded fonts and resources; user data stays on the SD card.

Tested by the project owner on a Switch Lite running Horizon 21.2.0.
Other hardware and firmware combinations have not been verified.

## Screenshots

### Connections

![Saved server profiles](docs/screenshots/connections.png)

### Profile editor

![Password or SSH-key authentication and optional HTTP proxy](docs/screenshots/profile.png)

## Installation

Download the ready-to-use [switch-shell.nro](dist/switch-shell.nro?raw=true)
directly from this repository. No build is required. The `dist/` directory also
contains [SHA-256 checksums](dist/SHA256SUMS) and [build information](dist/build-info.txt).

Copy `switch-shell.nro` to `/switch/` on your SD card and launch it from hbmenu.
For title takeover, hold R while launching a game to open hbmenu with application memory.

```text
/switch/
├── switch-shell.nro
└── switch-shell/
    ├── profiles.ini
    ├── known_hosts
    └── keys/
        └── server_rsa
```

The application creates its data directories. Copy your private key into `keys/`
before selecting it in a profile. Keys are never embedded in the NRO. Updating the
application only requires replacing the NRO; keep the data directory.

Passwords and key passphrases are requested when connecting and are not saved to disk.
Profile changes and deletion do not modify key files.

## Add a connection

1. Select **+ New server**.
2. Enter a name, **Host / IP**, **SSH port** (default: 22), and **Login**.
3. Set **Authentication** to **Password** or **SSH key** using A or touch.
4. For key authentication, select **Private key file** and choose a file from
   `/switch/switch-shell/keys/`. Public `.pub` files are hidden.
5. Leave **HTTP proxy host** empty for a direct connection, or enter the proxy
   host, port, and optional login.
6. Select **Save profile**, then select the saved connection.

Leave the passphrase field empty for an unencrypted key. X edits a profile;
Y deletes it after confirmation.

On the first connection, compare the displayed SHA-256 fingerprint with the server
before accepting it. A changed server key blocks the connection. To display the
server's fingerprints, run this on the server:

```sh
for key in /etc/ssh/ssh_host_*_key.pub; do
    ssh-keygen -lf "$key" -E sha256
done
```

## SSH keys

This build supports RSA private keys in PEM format, starting with:

```text
-----BEGIN RSA PRIVATE KEY-----
```

A line beginning with `ssh-rsa AAAA…` is a public key. Install that public key in
`~/.ssh/authorized_keys` on the server; put the matching **private** key on the SD card.

To convert an existing RSA private key, make a copy first:

```sh
cp ~/.ssh/id_rsa ~/.ssh/switch_shell_rsa
ssh-keygen -p -m PEM -f ~/.ssh/switch_shell_rsa
```

The public key remains the same. Alternatively, generate a separate key:

```sh
ssh-keygen -t rsa -b 3072 -m PEM -f ~/.ssh/switch_shell_rsa
ssh-copy-id -i ~/.ssh/switch_shell_rsa.pub user@server.example
```

RSA authentication uses RSA-SHA2 signatures; enabling legacy `ssh-rsa` signatures
on the server is not required. Ed25519, hardware-backed keys, SSH agents,
keyboard-interactive authentication, and OpenSSH-format private keys are not supported.

## Controls

| Control | Action |
| --- | --- |
| Touch | Select a profile, edit a field, or press an on-screen key |
| Left stick | Select an on-screen key |
| A | Press the selected key; Enter when the keyboard is hidden |
| D-pad | Send terminal arrow keys |
| B | Backspace |
| X | Ctrl-C |
| Y | Show/hide the touch keyboard |
| ZL / ZR | Ctrl / Alt for the next on-screen key |
| L / R | Scroll local history up/down |
| + | Open the system keyboard to send text; press Enter separately |
| − | Disconnect after confirmation |

Shift toggles the symbol/case layer. Ctrl and Alt apply to the next on-screen key.
In the connection list, + exits the application. During connection setup, B cancels;
a pending DNS lookup may need to reach its system timeout before cancellation completes.

## Limitations

- One active SSH session; no automatic reconnect, SFTP, jump hosts, or port forwarding.
- HTTP proxies must support CONNECT to the SSH port. Basic authentication is supported;
  HTTPS proxies, SOCKS, and NTLM are not. The SSH session inside the tunnel is encrypted,
  but the connection to the HTTP proxy itself does not use TLS.
- Use `tmux` on the server to preserve work across disconnections.
- The terminal uses libvterm; compatibility with individual full-screen applications
  still depends on their escape sequences and the available fonts.
- Japanese glyphs use the Switch system font when available. Coverage is not guaranteed.

## Build

Requirements: Docker, a Linux x86-64 build machine, and enough disk space for the
SDK image. Application compilation uses two jobs. The Dockerfile updates the
pinned devkitPro base image and checks the resulting SDK against `toolchain.lock`.

```sh
docker build -t switch-shell-sdk:local .
docker run --rm --memory=1536m --memory-swap=3g --cpus=2 \
    -v "$PWD:/work" -w /work switch-shell-sdk:local \
    bash scripts/build-container.sh
```

Outputs: `dist/switch-shell.nro`, `dist/SHA256SUMS`, and `dist/build-info.txt`.

To build on a separate machine with SSH and Docker, use an SSH-config host alias
or set `SSH_IDENTITY` explicitly. The scripts copy source to
`/tmp/switch-shell-build`, build there, and download the NRO and metadata:

```sh
BUILD_HOST=builder ./scripts/build-remote.sh

# Optional explicit key:
BUILD_HOST=user@builder.example SSH_IDENTITY="$HOME/.ssh/build_key" \
    ./scripts/build-remote.sh
```

No SSH destination or private-key path is embedded in the repository.
If devkitPro publishes a newer SDK package, the lock check will fail rather than
silently change the build. Review the update, refresh `toolchain.lock`, and rebuild
the SDK image with `docker build --no-cache -t switch-shell-sdk:local .`.

## Tests

Run the checks on an SSH build host:

```sh
BUILD_HOST=builder ./scripts/test-remote.sh
```

The tests run sequentially in a resource-limited container. Its OpenSSH server and
HTTP proxy listen only inside that container; no ports are published and the host's
SSH configuration is untouched. Test credentials and keys are generated fixtures.

Checks cover profile updates under Switch-style rename semantics, rollback and
recovery, UTF-8 and terminal sequences, unsupported thread detachment, password/RSA
authentication, encrypted keys, host-key trust/mismatch/rejection, PTY resizing,
128 KiB transfer integrity, HTTP proxy authentication, and cancellation.
Host tests do not replace testing the NRO on an actual Switch.

## Dependencies

Audited on **2026-12-03**. libnx, libssh2, and libvterm match their latest stable
upstream releases. Other libraries use the latest packages available in the
**official devkitPro Switch repository**, which may lag upstream desktop releases.
In particular, this project uses the SDL2 API; it does not claim SDL3 compatibility.

| Dependency | Pinned version | Source |
| --- | --- | --- |
| devkitA64 | r30 | [devkitPro](https://devkitpro.org/) |
| GCC / binutils | 16.1.0 / 2.46.0 | devkitPro packages |
| libnx | 4.12.0 | [Releases](https://github.com/switchbrew/libnx/releases) |
| libssh2 | 1.11.1 + local RSA fixes | [Releases](https://github.com/libssh2/libssh2/releases) |
| libvterm | 0.3.3 | [Tags](https://github.com/neovim/libvterm/tags) |
| SDL2 / SDL2_ttf | 2.28.5 / 2.22.0 | devkitPro Switch ports |
| mbedTLS | 2.28.10 | devkitPro Switch port |
| FreeType / HarfBuzz | 2.13.3 / 10.0.1 | devkitPro Switch ports |
| libpng / zlib / bzip2 | 1.6.48 / 1.3.1 / 1.0.8 | devkitPro Switch ports |
| Mesa | 20.1.0 | devkitPro Switch port |

Full package revisions are recorded in `toolchain.lock` and build metadata.
Vendored source revisions and the libssh2 patch are documented in
[vendor/README.md](vendor/README.md).

## License

Switch Shell is licensed under the [BSD 3-Clause "New" or "Revised" License](LICENSE).
Third-party libraries and fonts retain their respective licenses.

### Third-party licenses

License notices are kept in `romfs/licenses/` and the vendored source directories.
The build adds the SDK libraries' license notices to the embedded RomFS.
The bundled DejaVu Sans Mono font has its own license; the Switch system font is
loaded at runtime and is not redistributed.
