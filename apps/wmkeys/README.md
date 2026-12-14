# wmkeys

The passwords and keys of Waymaker's session, on libwings: the keyrings of
the Secret Service (served by [wmsecrets](../wmsecrets/README.md)), the
OpenSSH keys of `~/.ssh`, the GnuPG keys, the certificates and the
system's trust, in one window laid out as Seahorse's ("Passwords and
Keys"). It also keeps the OAuth accounts that agents (scripts, programs)
may use **without ever holding their keys**.

- **The window.** A sidebar by section (Passwords, Accounts and Agents,
  Keys, Certificates); the items of the place chosen, each with its ⋮;
  `+` to make or import anything, ☰ for Find Remote Keys, Sync and
  Publish Keys, Import, Paste, Preferences. A right click on an item
  gives Seahorse's menu: Copy secret, Export…, Delete, Properties,
  Configure Key for Secure Shell…; on a place, its filters (Show
  personal, trusted, any) and its own actions. Typing in the list
  searches; Ctrl+N, Ctrl+I, Ctrl+V, Ctrl+F, Enter, Escape.
- **Properties in tabs.** An item's window keeps its parts one click
  apart, as Seahorse's: a GnuPG key in Owner (fingerprint, expiry),
  Names and Signatures (each name's ⋮: make primary, sign, delete; the
  signatures, only trusted ones if asked), Photos, Subkeys (⋮: change
  expiry, revoke with a reason, delete), Trust (owner trust, signing);
  its ⋮ for the passphrase, export, publishing, revoking. An SSH key in
  Key, Public Key, Remote Access (its line in `authorized_keys`, a
  server set up with `ssh-copy-id`); a password in Key and Details; a
  certificate in General and Details.
- **GnuPG stays GnuPG's.** Keys are listed by `gpg --with-colons` and
  changed by gpg as a person would: its questions (`--status-fd`,
  `--command-fd`, as gpgme does) answered one by one, a passphrase asked
  in a window when gpg needs it. Certificates are gpgsm's (a request made
  for a new key or one there); the system's authorities are p11-kit's
  (`trust list`). The folders are watched: what another program changes
  shows at once.
- **Key servers are dirmngr's.** Read and changed through `gpgconf`, so
  every program that asks gpg sees the same; its default until the person
  chooses. Where the person's keys are published, and whether they are
  published again when they change, are wmkeys's own defaults; fetching
  missing keys is gpg's `auto-key-retrieve`.
- **Agents, short-lived.** An OAuth client and its refresh tokens are
  sealed in the keyring: only `wmkeys-broker` reads them. An agent asks
  for access (`wmkeys request`), the person allows it on screen, and the
  agent gets a grant that buys tokens lasting an hour
  (`WMKEYS_GRANT=... wmkeys token`); a grant is worth nothing outside
  this computer and is revoked at any time. Any provider of OAuth 2.0:
  its issuer fills its addresses (OpenID Connect Discovery), or they are
  written as its documentation gives them; public clients use PKCE with
  no secret.
  This needs wmsecrets to serve the session (it starts the broker, from
  `$(LIBEXECDIR)/wmkeys-broker`): with another keyring holding the
  Secret Service, wmkeys and `wmkeys request` say which one, and the
  Accounts and Agents places say why they are empty.

```
make
make check
sudo make install PREFIX=/usr
```

Needs a C99 compiler, libc and libwings (Waymaker's, given by the top
Makefile); OpenSSL for `wmkeys-broker` alone (its HTTPS). At run time:
`gpg`, `gpgsm`, `gpgconf` (GnuPG), `ssh-keygen`, `ssh-add`,
`ssh-copy-id` (OpenSSH) and `trust` (p11-kit) for what they serve; a
part whose program is missing says so when used. The commands are in
`wmkeys --help` and `man wmkeys`.
