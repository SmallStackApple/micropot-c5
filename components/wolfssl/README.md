# wolfSSL ESP-IDF component

This directory adapts the pinned wolfSSL submodule at `third_party/wolfssl` to
the MicroPot-C5 build. It does not contain a second copy of the library.

Pinned commit: `3dcc8acc7da2b509b3b3bff609fd56bf708ab3d8`.

- `CMakeLists.txt` includes the upstream ESP-IDF adapter and selects the
  project-owned `user_settings.h`.
- `Kconfig` is copied from the same upstream ESP-IDF template, with the
  default `CUSTOM_SETTING_WOLFSSL_ROOT` changed to an empty value because the
  component supplies the path itself.
- `include/config.h` is the upstream dummy header.
- `include/user_settings.h` starts from the template configuration and keeps
  only the project-specific changes needed for wolfSSH.

## Project configuration

The project configuration differs from the pinned upstream template in three
places:

- `FP_MAX_BITS` is set to 8192 bits so the advertised FFDHE-4096 group works.
- RSA is enabled alongside ECC for SSH host keys.
- ESP32-C5 modular exponentiation hardware acceleration is disabled; the C5
  RSA engine times out during SSH Diffie-Hellman operations.

Keep wolfSSL and its consumers on the same feature defines. In particular,
`WOLFSSL_USER_SETTINGS` must be visible to every translation unit that includes
a wolfSSL header.

## Updating wolfSSL

1. Check out the new wolfSSL commit in `third_party/wolfssl`.
2. Review the upstream template's `CMakeLists.txt`, `Kconfig`,
   `include/config.h`, and `include/user_settings.h`.
3. Reapply only the project-specific changes listed above.
4. Update the pinned commit in this README and `docs/BUILD-WINDOWS.md`.
5. Rebuild from a clean `build/` directory and run the SSH handshake test.
