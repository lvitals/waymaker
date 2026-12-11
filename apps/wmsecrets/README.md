# wmsecrets

The keyring of Waymaker's session, on libwings: it keeps the passwords the
programs ask to keep, as the freedesktop.org **Secret Service** has it
(`org.freedesktop.secrets` on the session bus). Whatever speaks the
standard keeps its passwords here: libsecret and `secret-tool`, wmfiles
(the passwords of its servers), mail and chat programs... without a
keyring program of another desktop.

- **One file**, `~/.local/share/waymaker/keyring` (0600, its folder 0700):
  the items sealed by XChaCha20-Poly1305 with a key made from the
  keyring's password by Argon2id; only their attributes' hashes in the
  clear, so a locked keyring can still be searched (and then unlocked)
  without telling what it holds.
- **Opened by the login.** Signing in through wdm, the password checked
  by PAM is given to `wmsecrets --login` on a pipe (never in the
  environment, nor in a file), which opens the keyring with it (or makes
  it, the first time) before the session starts; the session's
  `wmsecrets` hands it the session bus and the display, then ends.
  Without wdm, or after an automatic login, the keyring is locked and its
  password asked the first time a program needs it.
- **The password of the account changed**: the former one is asked once,
  then the keyring is sealed with the login's.
- **Asked when it must**: a window of libwings, the keyring's password
  (typed twice for a new one), Cancel and Unlock; one at a time.
- The secrets are wiped from memory when the keyring is locked; the key
  lives in memory locked and guarded (libsodium's `sodium_malloc`); no
  core dumps.

```
make
make check
sudo make install PREFIX=/usr
```

Needs a C99 compiler, libc, libwings (Waymaker's, given by the top Makefile) and **libsodium**
(Arch: `libsodium`). D-Bus is spoken by libwings itself: nothing of
libdbus. Waymaker starts it with the session (found in `PATH`); other
sessions: `/etc/xdg/autostart/wmsecrets.desktop`, or the systemd user unit
(`systemctl --user enable wmsecrets`). Only one program can serve the
Secret Service of a session: with another keyring running (another
desktop's, or a password manager's integration) wmsecrets says so and
ends; turn that one off to use this one.

Both sessions of the standard are offered: the plain one, and the
encrypted one (`dh-ietf1024-sha256-aes128-cbc-pkcs7`: a key agreed by
Diffie-Hellman, each secret sealed by AES-128-CBC on the bus), which
libsecret and `secret-tool` open first. See
[ROADMAP-WMSECRETS.md](../../ROADMAP-WMSECRETS.md) for what is done and
what is planned.
