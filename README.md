<h1 align="center">Switch Shell</h1>

<p align="center">
  <img src="assets/icon.jpg" alt="Switch Shell icon" width="256" height="256">
</p>

**Why does this exist? Because we can :)**

A native SSH terminal for Nintendo Switch homebrew, designed for handheld use.
Connect to your servers using a password or an SSH private key, type with the
on-screen keyboard, and optionally route a connection through an HTTP proxy.

![SSH terminal running on Switch](docs/screenshots/terminal.png)

## Features

- Saved connection profiles with hostname/IP, SSH port, username, and authentication method.
- Password authentication or RSA/Ed25519 OpenSSH keys, including encrypted keys.
- Up to eight independent terminal sessions with a touch tab bar.
- Per-session font zoom (12–36 px), with the latest size remembered for new sessions.
- Frozen-viewport touch selection and an in-app clipboard shared between sessions.
- Two-pane SFTP browsing, uploads/downloads, progress, cancellation, and safe overwrite prompts.
- Private-key picker for files on the SD card.
- Optional HTTP CONNECT proxy with Basic authentication.
- SHA-256 server fingerprints, first-use confirmation, and `known_hosts` verification.
- Touch keyboard with Shift, Ctrl, Alt, Esc, Tab, arrows, and shell punctuation.
- Controller input, plus the system keyboard for profile fields, secrets, and longer text.
- UTF-8 terminal, 256 colors, true color, alternate screen, PTY resizing, and 2,000 lines of scrollback.
- One `.nro` with embedded fonts and resources; user data stays on the SD card.

Version 0.2.0 was tested by the project owner on a Switch Lite running Horizon 21.2.0.
The screenshots show its updated interface. Version 0.2.1 adds clearer clipboard and
SFTP cancellation feedback. Version 0.2.2 hardens terminal parsing and input
handling, separates UI and network responsibilities, and adds a custom hbmenu icon.
Version 0.2.3 fixes CVE-2026-66035 in libssh2. Version 0.2.4 allows updating a
changed server host key after confirming its new SHA-256 fingerprint.

## Screenshots

### Connections

![Saved server profiles](docs/screenshots/connections.png)

### Profile editor

![Password or SSH-key authentication and optional HTTP proxy](docs/screenshots/profile.png)

## Installation

Download `switch-shell.nro` from [Releases](https://github.com/TrueBad0ur/switch-shell/releases)
when a release is published. Release assets can also include `SHA256SUMS` and
`build-info.txt`. The `dist/` directory is an ignored local build output and is
not committed to the repository.

Copy `switch-shell.nro` to `/switch/` on your SD card and launch it from hbmenu.
For title takeover, hold R while launching a game to open hbmenu with application memory.

```text
/switch/
├── switch-shell.nro
└── switch-shell/
    ├── profiles.ini
    ├── known_hosts
    ├── settings.ini
    ├── downloads/
    └── keys/
        └── server_rsa
```

The application creates its data directories. Copy your private key into `keys/`
before selecting it in a profile. Keys are never embedded in the NRO. Updating the
application only requires replacing the NRO; keep the data directory.

Passwords and key passphrases are not saved to disk. While a tab is open, its credentials
remain in memory so its independent SFTP connection can authenticate without another prompt.
Closing the tab clears those credential buffers.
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

For an unencrypted key, set **Key passphrase** to **None**. Confirming an empty
passphrase when connecting also saves that choice, so future connections skip the prompt.
Set it back to **Ask** to request a passphrase again. Choosing a different key resets this setting.
X edits a profile; Y deletes it after confirmation.

On the first connection, compare the displayed SHA-256 fingerprint with the server
before accepting it. If a saved server key changed, compare the new fingerprint
and choose **Update and continue** to replace the saved key, or **Reject** to
cancel. To display the server's fingerprints, run this on the server:

```sh
for key in /etc/ssh/ssh_host_*_key.pub; do
    ssh-keygen -lf "$key" -E sha256
done
```

## SSH keys

Version 0.2.0 uses OpenSSL and accepts ordinary RSA and Ed25519 OpenSSH private
keys, with or without a passphrase. Existing RSA PEM keys continue to work; no
conversion is required for OpenSSH keys.

Copy the private file (for example `id_ed25519` or `id_rsa`) into
`/switch/switch-shell/keys/`. A line beginning with `ssh-rsa AAAA…` or
`ssh-ed25519 AAAA…` is a public key; the matching private file belongs on the SD card.

To generate a separate key on your computer and install its public part:

```sh
ssh-keygen -t ed25519 -f ~/.ssh/switch_shell_ed25519
ssh-copy-id -i ~/.ssh/switch_shell_ed25519.pub user@server.example
```

RSA authentication uses RSA-SHA2 signatures; enabling legacy `ssh-rsa` signatures
on the server is not required. Hardware-backed keys, SSH agents, and
keyboard-interactive authentication are not supported.

## Sessions, zoom, and clipboard

- **Servers** returns to the profile list without disconnecting existing tabs.
  Select a server again to open another session; tap a tab at the top to switch.
  From the profile list, tap the live-session banner or press − to resume.
- **A− / A+** decreases/increases the active terminal font size. Its PTY dimensions
  change accordingly. Other tabs keep their own size. The last chosen size is saved
  for the next launch and new tabs.
- **Select** freezes the visible viewport while SSH output continues to be processed
  in the background. Drag across the text and tap **Copy**: the button briefly shows
  **Copied**, and live output resumes automatically. **Done** exits without copying.
  Scroll to older output before entering Select mode.
- **Paste** previews the in-app clipboard before sending it to the active session.
  Bracketed paste is used when the remote application enables it. The clipboard
  stays in memory and works across tabs; it is not an operating-system clipboard.
- **Close** or − closes only the active tab after confirmation. Other tabs keep running.

## SFTP

Tap **Files** in a connected terminal. SFTP uses an independent SSH connection to
that profile, including the same HTTP proxy and host-key verification. Transfers do
not block the shell or other tabs. The server must provide an SFTP subsystem.

The left pane browses the SD card (initially `downloads/`); the right pane browses the
remote account's home directory. Tap a row to select it; tap an already selected
directory again to open it. Use **Local up** / **Remote up** to navigate parents.

**Download selected** copies the selected remote file to the current local directory.
**Upload selected** copies the selected local file to the current remote directory.
Existing destinations require confirmation. Transfers use unique temporary files and
replace the destination only after completion. Safe remote overwrite requires the
OpenSSH `posix-rename` extension; a server without it returns an error instead.

**Cancel operation** is enabled only while an SFTP operation is running. It shows
**Cancelling...** until the current protocol request is drained. A broken
network may delay cancellation until timeout. **Refresh** reloads the listings or
reconnects a failed file connection. **Terminal** / B returns to the shell while an
ongoing transfer continues in the background.

In Files: A opens a directory, X transfers the selected file, Y switches the active
pane, L/R navigate local/remote parents, and B returns to the terminal. File transfers
are single-file operations; recursive directory transfer and remote delete are not included.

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

- At most eight terminal tabs; no automatic shell reconnect, jump hosts, or port forwarding.
- Custom controller button bindings are deferred to a separate update.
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
It also builds a SHA-256-pinned OpenSSL 3.5.10 LTS with a small Switch platform patch
using the system CSRNG for entropy. This initial SDK build takes longer than application builds.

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
128 KiB transfer integrity, HTTP proxy authentication, and cancellation. Additional checks
cover malformed/fragmented terminal sequences, resize/cursor recovery, UI file-refresh
transitions and SD-root navigation, rejected oversized input, wide-character selection, bracketed paste, OpenSSH/Ed25519 keys, concurrent
terminal sessions, binary SFTP roundtrips, no-clobber/overwrite, and cancellation recovery.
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
| libssh2 | 1.11.1 + CVE-2026-66035 fix, OpenSSL backend | [Releases](https://github.com/libssh2/libssh2/releases) |
| libvterm | 0.3.3 | [Tags](https://github.com/neovim/libvterm/tags) |
| SDL2 / SDL2_ttf | 2.28.5 / 2.22.0 | devkitPro Switch ports |
| OpenSSL | 3.5.10 LTS + Switch platform patch | [Release](https://github.com/openssl/openssl/releases/tag/openssl-3.5.10) |
| FreeType / HarfBuzz | 2.13.3 / 10.0.1 | devkitPro Switch ports |
| libpng / zlib / bzip2 | 1.6.48 / 1.3.1 / 1.0.8 | devkitPro Switch ports |
| Mesa | 20.1.0 | devkitPro Switch port |

Full package revisions are recorded in `toolchain.lock` and build metadata.
Vendored source revisions and the applied libssh2 patches (the mbedTLS RSA
backport and the CVE-2026-66035 ETM overflow fix) are documented in
[vendor/README.md](vendor/README.md).

## TODO

- [ ] Customizable button bindings.

## License

Switch Shell is licensed under the [BSD 3-Clause "New" or "Revised" License](LICENSE).
Third-party libraries and fonts retain their respective licenses.

### Third-party licenses

License notices are kept in `romfs/licenses/` and the vendored source directories.
The build adds the SDK libraries' license notices to the embedded RomFS.
The bundled DejaVu Sans Mono font has its own license; the Switch system font is
loaded at runtime and is not redistributed.
