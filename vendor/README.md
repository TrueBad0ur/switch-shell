Vendored source versions:

- libvterm v0.3.3, https://github.com/neovim/libvterm,
  commit 9d6d2112335080312ef8c36667fa717ded4f7daf (MIT).
  Local hardening: discard CSI sequences with excess arguments or oversized
  numeric values (including fragmented input), saturate OSC command numbers,
  clamp saved cursors and invalid scroll margins after resize, and ignore REP
  before a printable glyph establishes a positive repeat width.
  Regression coverage: `tests/terminal_security_test.cpp`, also exercised with
  AddressSanitizer and UndefinedBehaviorSanitizer on the host.
  `src/encoding/*.inc` generated with `perl -CSD tbl2inc_c.pl <table>`.
- libssh2 libssh2-1.11.1, https://github.com/libssh2/libssh2,
  commit a312b43325e3383c865a87bb1d26cb52e3292641 (BSD).
  Local fix: initialize `ret = 0` in `_libssh2_mbedtls_pub_priv_key` in
  `src/mbedtls.c`; upstream leaves the success return value uninitialized.
  In `gen_publickey_from_rsa`, advance the output pointer past both mpints
  and add their leading sign bytes. Without this, deriving the public key
  produces a truncated/invalid SSH key blob.
  These historical mbedTLS fixes remain in the snapshot; the active build now
  uses the OpenSSL backend, so this code is not used by the application.
  The applied changes are also recorded in `libssh2-mbedtls-rsa.patch`.
  Security fix: backport of upstream commit 42e33d8 for CVE-2026-66035
  (GHSA-6c79-444r-wx26), a pre-authentication heap buffer overflow in the
  Encrypt-then-MAC path of `fullpacket` in `src/transport.c`. A malicious
  server can send a packet whose `packet_length` is smaller than the cipher
  block size; the ETM path then copies `blocksize - 1` bytes into a buffer
  allocated from that tiny length, overflowing the heap during the handshake
  before authentication. The fix rejects such packets up front (and frees the
  collected payload) before decrypting the first block. The upstream patch was
  written against the post-1.11.1 `transport_fullpacket` refactor, so it is
  adapted to the `fullpacket` function in this snapshot. Recorded in
  `libssh2-cve-2026-66035-transport-etm.patch`.

No Lorealis or DSSH code is included.

OpenSSL 3.5.10 LTS is downloaded and checksum-verified by
`scripts/build-openssl.sh` during the SDK image build. It is not vendored here.
`scripts/openssl-switch.patch` supplies entropy from the Switch CSRNG service,
uses OpenSSL's portable aligned-allocation fallback, and disables Unix UID checks
on Horizon (which has no Unix user IDs). The build disables dynamic modules,
assembly, sockets, and unsupported system logging. Its Apache-2.0 license is
embedded in the NRO alongside the other third-party notices.
