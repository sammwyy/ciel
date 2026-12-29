# Ciel packages

Library and the `pkg` command are two entry points in the factory
`org.ciel.library` bundle. Both use libpkg and the same per-user settings,
cache and installation receipts. The kernel still discovers installed apps
through [the normal catalog](programs.md#manifest).

## Repository settings

The default image reads [pkg.conf](../rootfs/system/registry/pkg.conf) from
`/system/registry/`. It points to `http://repo.ciel.sammwy.com` and pins an
Ed25519 public key. The repository must serve an index signed with the
matching key. HTTP downloads are public and signatures do not prevent replay.

Use `pkg repo` to see the effective URL, source and public key. To switch
to a local mirror that uses the same signing key, run these commands in Ciel.

```sh
pkg repo http://10.0.2.2:8765
pkg update
pkg search
```

A different signing key requires `pkg repo URL PUBLIC_KEY`. Use the 64 hex
digits from the trusted builder's output. Do not copy a key from an
unauthenticated HTTP response. Cache entries are separate for each URL and
key. After switching, use `pkg update` or Refresh in Library.

| Priority | Setting | Location | Reset |
|---|---|---|---|
| 1 | Personal | `~/.config/apps/org.ciel.library/repo` | `pkg repo reset` |
| 2 | Machine | `/config/pkg.conf` | `pkg repo --global reset` |
| 3 | Image | `/system/registry/pkg.conf` | Build another image |

Only admins can change the machine default with
`pkg repo --global URL [PUBLIC_KEY]`. Anyone can inspect it with
`pkg repo --global`. Without a key, the command keeps the signing key at the
selected scope or inherits it from the next lower priority. Each override
stores the URL and key together, separated by a space. Invalid settings
stop the lookup. Reset the affected scope or supply a valid URL and key.

Packages always install in the current user's home. Settings and installed
packages survive reboot on a persistent profile. The Live ISO alone uses
RAM. The default `make run` disk is disposable.

## Local test

Build the SDK with `make -j16 sdk`. In the separate Ciel registry project
use `creg.py -r myrepo init --sdk x86=/absolute/path/to/ciel/sdk/i686-ciel-gcc`
once. Register projects containing a ciel.toml recipe using
`creg.py -r myrepo art create NAME GIT_URL`. Use `--local DIRECTORY` in place
of GIT_URL for a working tree outside the OS repository.
Then run the following in the registry directory.

```sh
./creg.py -r myrepo buildall
./creg.py -r myrepo serve
```

The development listener binds to 127.0.0.1 port 8765. QEMU user networking
reaches it at http://10.0.2.2:8765. Serve only myrepo/build/ when moving to
repo.ciel.sammwy.com. Keep the signing key and sources under data/ private.
The published index must match the architecture and signing key in the ISO.

To override the image default at build time, pass the path to the trusted
public configuration explicitly. An ordinary build uses the checked-in
default even if an old `build/pkg.conf` is present.

```sh
make -j16 PKG_CONFIG=../../ciel/registry/myrepo/data/pkg.conf
```

## Using the catalog

Open Library from System. F5 updates the index. Type to filter by package
name, description, category, type or target. Tab cycles through Discover,
Installed and Updates. Select a package with arrows and press Enter twice
to install, upgrade or remove it. Installed graphical apps can be opened
directly. Use Terminal to run commands.

```sh
pkg update
pkg search
pkg category development
pkg info hello
pkg install hello
pkg list
pkg verify hello
pkg upgrade
pkg remove hello
pkg autoremove
```

`pkg update` verifies the Ed25519 signature over the SHA-256 digest of the
compact architecture index before replacing the cache. Queries then work
offline. To install a previously downloaded archive, use
`pkg install ./file.cpkg`. Its hash must match a package in the trusted
index. Any missing dependencies still require network access.

An app may export a graphical entry, commands or both. Install app bundles in
`~/.apps/NAME.app`, versioned shared objects in `~/.lib/` and data in
`~/.data/packages/NAME/`. Meta packages group dependencies. Runtime names
reserved by Ciel always come from the system. Driver packages remain for
offline image builders. User sessions cannot change the boot trust policy.

Each package commits separately. The resolver checks the dependency graph
before downloading. A failed top-level install can leave automatic packages
that `pkg autoremove` can reclaim. Close running programs before changes.
A transaction record supports recovery on the next command. Avoid manually
editing managed files. Verification checks file counts and SHA-256 digests,
and removal refuses modified trees. Keep mutable app state outside bundles.

The standard Live ISO uses RAM. An installation temporarily needs space for
the compressed download and the extracted files. Choose a writable profile
for persistence.
The repository index is bounded at 512 KiB and parsed into dynamically
allocated records. A package can contain up to 1,023 payload files with
a 32 MiB limit on compressed and total uncompressed bytes.

## Integration tests

Register the registry project's examples/hello and examples/libgreeting,
then run `buildall`. From Ciel run the following with QEMU installed.

```sh
python3 tests/qemu/pkg_config_test.py build
python3 tests/qemu/pkg_test.py build/ciel.iso ../../ciel/registry/myrepo/build
```

The first test boots a disposable EXT2 profile with two users and checks
permissions and persistence. The second uses a disposable Live session and a separate loopback HTTP server.
It checks signature and payload rejection, cached queries, automatic
dependency resolution, dynamic loading and uninstall at 8 MiB.
