# Ciel packages

Library and the `pkg` command are two entry points in the factory
`org.ciel.library` bundle. Both use libpkg and the same per-user settings,
cache and installation receipts. The kernel still discovers installed apps
through [the normal catalog](programs.md#manifest).

## Repository settings

The image ships one repository, `ciel`. Its [factory configuration](../rootfs/system/registry/pkg.conf)
pins an Ed25519 public key for `http://repo.ciel.sammwy.com`. Each additional
repository has its own URL and public key. Get the 64 hex digits of
`PUBLIC_KEY` from a trusted copy of the builder's configuration. A key read
from the same unauthenticated HTTP server cannot authenticate that server.
HTTP downloads are public and signatures do not prevent replay.

Use `pkg repos` or `pkg repo list` to see IDs, display names, URLs, scopes
and public keys. For example, to add a development server in QEMU, replace
`PUBLIC_KEY` with the key from that server's builder.

```sh
pkg repo add local http://10.0.2.2:8765 PUBLIC_KEY Development
pkg repos
pkg update local
pkg search
pkg info local:hello
pkg install local:hello
pkg repo remove local
```

Both the ID before the URL and the display name after the key are optional.
With no ID, `add` derives a stable `repo-...` ID from the URL. IDs contain up
to 40 lowercase letters, digits, underscores or hyphens and start with a
letter or digit. Use `pkg repo set ID URL PUBLIC_KEY [NAME]` to replace an
entry. The shorthand `pkg repo URL [PUBLIC_KEY]` changes only `ciel` and
keeps its current key if omitted.

Settings are merged by ID. A personal entry overrides the machine entry,
which overrides the image. Anyone can view the machine list with
`pkg repo --global list`. Only admins can change it. For example, use
`pkg repo --global add tools URL PUBLIC_KEY` to share a repository.

| Scope | Location | Restore inherited settings |
|---|---|---|
| Personal | `~/.config/repos/ID.conf` | `pkg repo reset ID` |
| Machine | `/config/repos/ID.conf` | `pkg repo --global reset ID` |
| Image | `/system/registry/pkg.conf` | Build another image |

For example, a personal `~/.config/repos/local.conf` for a mirror using
the factory public key contains the following fields.

```ini
url=http://10.0.2.2:8765
key=97071001a517c789025f500519370eaa574ff245bc50be3b740badd38748263d
name=Development
```

Removing an entry owned by the selected scope deletes its file. Removing
an inherited entry writes `enabled=false` in that scope. For example,
`pkg repo remove ciel` hides the default for the current user and
`pkg repo reset ciel` restores it. Installed packages stay on disk.
Older profiles can still supply `ciel` through `/config/pkg.conf` or
`~/.config/apps/org.ciel.library/repo`. An ID file wins within its scope.
Resetting `ciel` also clears the legacy override in that scope.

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
reaches it at http://10.0.2.2:8765. Run the printed `pkg repo add` and
`pkg update myrepo` commands in Ciel, or copy `myrepo/data/repos/myrepo.conf`
into the profile's repository directory and run `pkg update myrepo`.
Serve only `myrepo/build/` when moving to repo.ciel.sammwy.com. Keep the
signing key and sources under `data/` private. Each published index must
match the architecture and the key configured for that repository.

To override the image default at build time, pass the path to the trusted
public configuration explicitly. An ordinary build uses the checked-in
default even if an old `build/pkg.conf` is present.

```sh
make -j16 PKG_CONFIG=../../ciel/registry/myrepo/data/pkg.conf
```

## Using the catalog

Open Library from System. F5 refreshes all enabled repositories. Type to
filter by repository ID or name, package name, description, category, type
or target. Tab cycles through Discover, Installed and Updates.
Select a package with arrows and press Enter twice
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

`pkg update` refreshes all enabled repositories. `pkg update ID` refreshes
one. Each cache is keyed by URL and public key. Ciel verifies the Ed25519
signature over the SHA-256 digest of each architecture index before
replacing its cache and when reading it offline. A failed update keeps the
last verified index, continues with other repositories and returns a failure
status. Searches combine all available verified indexes.

For a new install, unqualified names select `ciel` first, then other
repositories in ID order. Use `pkg install ID:PACKAGE` to choose explicitly.
New dependencies prefer the parent repository, then the regular search
order. Receipts pin the repository ID and signing key for future upgrades.
To change the origin of an installed package, remove it and install it again.
Legacy receipts have only the implicit `ciel` ID until the next upgrade.

To install a previously downloaded archive, use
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
Each repository index is bounded at 512 KiB and parsed into dynamically
allocated records. A package can contain up to 1,023 payload files with
a 32 MiB limit on compressed and total uncompressed bytes.

## Integration tests

Register the registry project's examples/hello and examples/libgreeting,
then run `buildall`. From Ciel run the following with QEMU installed.

```sh
python3 tests/qemu/pkg_config_test.py build
python3 tests/qemu/pkg_repos_test.py build/ciel.iso
python3 tests/qemu/pkg_test.py build/ciel.iso ../../ciel/registry/myrepo/build
```

The first test boots a disposable EXT2 profile with two users and checks
permissions and persistence. The second uses Python's `cryptography`
package to create two independent signing keys and tests overlapping IDs,
cross-repository dependencies and upgrades. The third uses a disposable
Live session and a separate loopback HTTP server. It checks signature
and payload rejection, cached queries, automatic dependency resolution,
dynamic loading and uninstall at 8 MiB.
