# wmkeys: roadmap (temporary)

Overview of the work toward Seahorse parity in C99 with libwings. Delete
this file once everything is checked.

## Base (done)

- [x] `WSecrets.h` in libwings: collections, items, attributes, lock/unlock,
      default (`WMSecretsSetDefault`), change password, watch
- [x] wmsecrets: sealed items, socket activation of the broker
- [x] wmkeys-broker (OpenSSL only here): grants, short-lived tokens,
      confirmation on screen, audit log
- [x] Generic OAuth: providers as data (`*.oauth`), Discovery, public
      clients (PKCE without a secret), client typed in or from a JSON file
- [x] CLI: token, request, import-client, authorize, test, revoke, list,
      providers
- [x] Tests: test_json, test_broker (with SaveProvider/Remove)
- [x] `.desktop`, man page, install

## Main window (Seahorse layout)

- [x] Sidebar by section (Passwords, Accounts, Keys, Certificates) with
      a padlock on locked keyrings
- [x] Rows: icon, title, subtitle, type at the right
- [x] Left header: + | "Passwords and Keys" | ☰
- [x] Right header: centered title, 🔍 (search on demand), ⋮ (place menu)
- [x] Filters (Show personal / trusted / any) inside the place's ⋮ menu
- [x] **⋮ button on each row** (direct access to the item's options)
- [x] Item menu as Seahorse's: Copy secret (passwords) / Export… /
      Delete | Properties / Configure Key for Secure Shell… (SSH)
- [x] Shortcuts: Ctrl+N, Ctrl+I, Ctrl+V (paste), Ctrl+F, Enter, Esc,
      typing in the list searches
- [x] ☰ menu: Find remote keys, Sync, Import, Paste, Preferences,
      Keyboard Shortcuts, About
- [x] Panels: ⋮ menu in the header, switches, choices, lists with a ⋮
      per row, text, warning, photo
- [x] Fix: segfault when opening GnuPG keys (keys freed during a redraw)
- [x] Fix: segfault in `_()` (objects not rebuilt when gui.h changed:
      the Makefile now depends on it)
- [x] Fix: refresh loop (gpg writes trustdb.gpg when listing)
- [x] Tested on screen: GnuPG, OpenSSH, Certificates, Default Trust
- [x] **Long windows in tabs** (libwings: a tab view measures its pages,
      so the window fits the largest; `panel_tab`): GnuPG key (Owner,
      Names and Signatures, Photos, Subkeys, Trust), SSH key (Key, Public
      Key, Remote Access), password (Key, Details), certificate (General,
      Details), OAuth provider (Addresses, Clients and sign in, Profiles),
      Preferences (Key Servers, Key Synchronization)

## Infrastructure

- [x] `tool_talk`: conversation with gpg (`--status-fd 3 --command-fd 0`),
      answering GET_LINE/GET_BOOL/GET_HIDDEN (as gpgme does)
- [x] gpg keywords checked in a scratch GNUPGHOME (sign, revkey, deluid,
      addphoto, revocation reason, passwd)
- [x] Per-keyword answers in pgp.c (Edit/step) + passphrase asked when
      gpg asks (wrong one asked again)
- [x] uid/subkey index taken from edit-key itself (findIndex)

## Passwords (keyrings)

- [x] One place per keyring; items; search
- [x] Keyring menu: Unlock/Lock, Set as Default, Change Password, Delete
- [x] New keyring, new password
- [x] Item menu: Copy secret, Delete
- [x] Keyring Properties: name (rename), created, lock state, default
- [x] Item panel like Seahorse: Use / Type / Server / Login, "Delete
      Secret" in ⋮

## GnuPG keys

- [x] Listing, filters, rows (name, email, type)
- [x] Item menu: Export…, Delete | Properties
- [x] Panel like Seahorse:
  - [x] names list (⋮: Make primary, Sign, Delete), Signatures of the
        chosen name (Only trusted), Add user ID
  - [x] Photo IDs: shown at the top, add / delete
  - [x] Key ID, fingerprint, type, created, expiry (Change…), comment,
        revoked / expired warning
  - [x] Owner trust (Unknown, Never, Marginal, Full, Ultimate)
  - [x] Signature trust switch, Sign key / Revoke signature
  - [x] Subkeys (⋮: Change expiration date, Revoke with reason, Delete),
        Add subkey
  - [x] ⋮: Change passphrase, Export public, Export secret, Copy,
        Publish, Update, Enable/Disable, Revoke key, Delete
  - [x] Refreshed live when gpg changes the key
- [x] New PGP Key dialog: name ≥ 5, email, comment, type (RSA / DSA
      ElGamal / DSA sign / RSA sign / ECC), strength, expiry, passphrase
- [x] Sign dialog: how carefully checked, local, revocable, signer
- [x] Revoke, Expiry, Add user ID, Add subkey dialogs
- [x] Import with preview ("Import Data", Import All); paste
- [x] Conversations tested on a scratch GNUPGHOME: make primary, delete a
      name (the right one), expiry, add subkey, sign (level, local), revoke
      a subkey with reason

## Keyservers

- [x] Servers are dirmngr's list, through gpgconf (its default until one
      is chosen; nothing hardcoded)
- [x] Preferences: servers (⋮ Remove), Add Key Server (type + URL),
      Publish keys to, automatic retrieve (gpg auto-key-retrieve),
      automatic sync of the person's changed keys
- [x] Find Remote Keys: terms + where to search; results with Import
- [x] Sync Keys: count, text by publish target, Key Servers button

## OpenSSH

- [x] Listing of ~/.ssh by events
- [x] Panel like Seahorse: name (comment editable), algorithm, size,
      location, fingerprint, public key (text, copy), "Allow access
      remotely" (authorized_keys), Configure remote
- [x] ⋮: Change Passphrase, Export, Export private, Add to the agent,
      Delete
- [x] Item menu: Export…, Delete | Properties, Configure Key for Secure
      Shell…
- [x] Generate dialog: description, type and strength, file name chosen,
      set up a remote computer afterwards

## Certificates

- [x] gpgsm certificates, private key + request (CSR)
- [x] Panel: Subject, Issuer, validity, SHA-256/SHA-1/MD5, key type,
      serial, usage (`gpgsm --dump-cert`)
- [x] Request Certificate for an existing private key (keygrip)
- [x] "Default Trust" place: system trust (`trust list`), details via
      `trust extract` + `gpgsm --show-certs`
- [x] Item menu: Export, Delete

## Accounts and agents (beyond Seahorse)

- [x] Accounts, Agents, Providers places; panels; grants
- [x] Agents item menu: Delete (revoke the access)
- [x] Accounts item menu: Delete (forget a client, revoke a profile)
- [x] Without the helper the places, the dialogs and `wmkeys request` say
      why: which keyring serves the session, or the broker not installed

## Closing

- [x] Its own icon (hicolor, installed; the .desktop and the window use it);
      panels fall back to it when the theme lacks theirs; dialogs show it
- [x] Checks line up: with the values when the page has labelled fields,
      else at its edge; in dialogs under the fields
- [x] Fields on cards (a lighter, rounded ground), as Seahorse's: the name at
      the left, the value at the right; names as wide as the longest of
      their card (a long one wraps), nothing cut; Trust as Seahorse's
      (owner trust; signature: trust, signed or not, Sign or Revoke)
- [x] A value read once shown grows its card and the window; empty places
      say why in the middle, wrapped
- [x] Build with no warnings, `make check`
- [x] Translate po/pt_BR (594 texts)
- [x] README of wmkeys
- [ ] Remove this ROADMAP.md
