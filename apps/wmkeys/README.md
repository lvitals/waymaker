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

## Project secrets

Secrets of a project are kept sealed in the keyring; wmkeys never writes in a project's folder. What
it knows of each project (its name, its files, which variables are secrets, its environments) is in
`$XDG_CONFIG_HOME/wmkeys/projects`, by folder.

### Importing a project's variables

In the project's folder:

    wmkeys import-env                          # on a terminal: the .env files of the folder listed to choose,
                                               # what they hold listed, then a yes; the broker's window shows
                                               # what is new, changed and the same before it keeps anything
    wmkeys import-env --choose                 # the files chosen again
    wmkeys import-env --fill .env.example      # an example file: each secret it leaves empty asked for; not
                                               # kept as the project's file (no update from it later)
    wmkeys update-env                          # a project imported already, up to date with its files: new,
                                               # updated, the same and those no longer in the files are said
    wmkeys import-env --env test               # .env.test, as the environment "test"
    wmkeys import-env --secret 'DB_*' --secret API_KEY .env.local
                                               # those names secrets; the others stay in the file
    wmkeys set-secret NAME                     # one value, read without being shown
    wmkeys set-secret --show NAME              # one value that is no secret (an address), seen as typed
    wmkeys import-env --only NAME              # one variable of the files, the others left as kept

Once imported, the values need not be in `.env` any more: what is a secret comes from the keyring.
The values that are not secrets are read from the project's files when they are there.

    wmkeys vars                                # the names it gives, never the values

### Running with them

`run` finds the project by the folder it is run in (the deepest folder wmkeys knows), or by
`--folder DIR`, and gives the command its variables: the secrets once the person allows it on the
screen (this time, or for some hours for the same command in the same folder), and the other values
of its files. A variable already in the environment is not replaced by one of a file.

    wmkeys run -- composer serve
    wmkeys run --env test -- vendor/bin/phpunit
    wmkeys run --folder ~/projects/api -- make migrate
    wmkeys run --only 'DATABASE_*' --only APP_ENV -- bin/console doctrine:migrations:migrate

Run in a folder that holds several projects (one compose file for all of them), and the folder
being no project itself, `run` and `vars` take every project wmkeys knows under it, in the order of
their folders: each asks to be allowed on the screen, and a name two of them have is given once, the
first one's (wmkeys says which).

    cd ~/projects          # api/ and web/ imported, a compose.yaml for both
    wmkeys vars
    wmkeys run -- podman-compose up -d

### Containers

A container gets only the variables it is told the names of. `--pass FLAG` puts `FLAG NAME` in
place of the argument `{}` for each variable given, names only: the values go through the
environment, never on the command line.

    wmkeys run --pass -e -- podman run --rm {} my-image
    wmkeys run --pass -e -- docker run --rm {} my-image
    wmkeys run --only 'AWS_*' --pass -e -- podman run --rm {} my-image

With compose (`podman-compose`, `podman compose`, `docker compose`) there is no `{}`: the compose
file says which variables a service gets. Name them in its `environment`, with no value, and
compose takes each value from the environment `wmkeys run` gave it:

    services:
      app:
        environment:
          - APP_ENV
          - APP_SECRET
          - DATABASE_URL

    wmkeys run -- podman-compose up -d

`wmkeys vars --names` writes the names one a line, to make that list:

    wmkeys vars --names | sed 's/^/      - /'

A program that also reads `.env` files (Symfony, Laravel, Node's dotenv) takes the variables of the
environment over those of the files, so the values that came from the keyring are the ones used.

### Agents

An agent can use a secret without getting it:

    wmkeys proxy --secret NAME --to https://api.example.com --url-variable BASE_URL \
                 [--header 'Authorization: Bearer {}'] -- COMMAND

The command gets an address of the loopback; the broker puts the secret in each request and sends
it to that address only. The address ends with the command.

### In the window

In the window, Import a Project… (in the menu of Projects, or its button when there is none) asks
for the folder, then shows its `.env` files to choose and lists their variables, empty ones too: each
can be edited, kept in the keyring or not, and new ones added (an example file filled in there; its
"Update from these files later" off, so that its values never come back over the real ones); Update from Its Files…
(a project's menu) does the same for a project imported already.

Projects shows a place for each project, by its folder: its secrets' names; the value shown only
when allowed on the screen; Remove Project (its secrets and what wmkeys knows of it; the folder
itself untouched).

## Another program's keyring

    wmkeys import-keyring [FILE]          # by default $XDG_DATA_HOME/keyrings/login.keyring

The keyring file another secrets daemon kept (format version 0, AES) is opened by its password,
typed on the broker's window (often the login's when it was made); what it holds is compared with
this keyring (new, changed, the same) and shown there before anything is kept. The items keep their
labels and attributes, so the programs that look for them find them. The file is never changed. In the
window: + then Another Program's Keyring.

## Backups

    wmkeys backup [--keyring-only] [FILE]      # no FILE: wmkeys-backup-HOST-DATE_TIME.wmkb
    wmkeys backup --parts projects --project api      # one project's secrets alone
    wmkeys backup --parts passwords,accounts,ssh,gnupg # the parts listed
    wmkeys restore [--replace] FILE
    wmkeys receive [--port N]            # on the new computer
    wmkeys send [--keyring-only] HOST:PORT

A backup holds the keyring and the files of the keys (SSH, GnuPG, wmkeys' own), sealed by a
passphrase typed on the broker's window (Argon2id, XChaCha20-Poly1305). Without the passphrase
nothing can be restored. The window does the same from its menu: Back Up Passwords and Keys,
Restore from a Backup.
