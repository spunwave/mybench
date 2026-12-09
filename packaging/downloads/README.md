# Downloads on spunwave.com

mybench is distributed from spunwave.com only, never as GitHub releases (for any repository).
The Release workflow (`.github/workflows/release.yml`) builds, on a tag `v<version>`, four products
for every system and uploads them:

```
https://spunwave.com/downloads/
  mybench-full/<v>/mybench-full-<v>-macos-universal.dmg     the app with libmybench and both plugins:
                   mybench-full-<v>-linux-x86_64.AppImage    the download for users
                   mybench-full-<v>-linux-aarch64.AppImage
                   mybench-full-<v>-windows-x64.exe
  libmybench/<v>/libmybench-<v>-<os>-<arch>.tar.gz          library, headers, CMake package, lmb-tool (MPL-2.0)
  plugins/ppk2/<v>/ppk2-<v>-<os>-<arch>.tar.gz              the PPK2 plugin (MPL-2.0)
  plugins/mybench-ni/<v>/mybench-ni-<v>-<os>-<arch>.tar.gz  the myDAQ plugin, binary + licence (never source)
```

`<os>-<arch>` is one of macos-universal, linux-x86_64, linux-aarch64, windows-x64. Every
`<v>/` folder has a `SHA256SUMS` and a `VERSION`, and links each file under a name without the
version (`mybench-full-windows-x64.exe`). Every product folder has `latest -> <v>`, so the
stable links are

```
https://spunwave.com/downloads/mybench-full/latest/mybench-full-macos-universal.dmg
https://spunwave.com/downloads/plugins/mybench-ni/latest/mybench-ni-linux-x86_64.tar.gz
...
```

and the download page (mybench.spunwave.com/download/) uses only those. The plugin packages say
in their `PLUGIN.txt` which libmybench plugin ABI they need; they do not contain libmybench.

The app version is the tag's. libmybench and ppk2 carry libmybench's version, mybench-ni its own
(their `project(VERSION)`); a component version already on the server is kept, not uploaded again.
The files are built by `packaging/release/build-components.sh` (components) and the per-system
jobs (mybench-full, with the same plugin files), and checked by `packaging/release/check-dist.sh`.

## Server side (once, as root on the VPS)

Caddy already serves `/downloads/*` from `/var/www/downloads`. The upload uses its own user whose
key can only run `mybench-downloads` (this folder):

| command | does |
|---|---|
| `exists <product> <version>` | `yes` if published |
| `begin <product> <version>` | drops what an unfinished upload staged |
| `put <product> <version> <file>` | stages one file (stdin), name checked |
| `publish <product> <version>` | checks SHA256SUMS, swaps `<v>/` in, moves `latest` |

```sh
# on the VPS, as root (the script from this folder copied over first):
install -m 755 mybench-downloads /usr/local/bin/mybench-downloads
useradd --system --create-home --home-dir /var/lib/mybench-dl --shell /bin/sh mybench-dl
passwd -l mybench-dl
install -d -o mybench-dl -g mybench-dl -m 755 /var/www/downloads/mybench-full \
    /var/www/downloads/libmybench /var/www/downloads/plugins
install -d -o mybench-dl -g mybench-dl -m 700 /var/lib/mybench-dl/.ssh
```

Then a key for GitHub Actions, made on any machine with `gh` (the private half goes only into the
repository secret), and the two repository variables:

```sh
ssh-keygen -t ed25519 -N '' -C 'mybench release upload' -f mybench-dl
echo "restrict,command=\"/usr/local/bin/mybench-downloads\" $(cat mybench-dl.pub)" \
  | ssh root@<vps> 'cat > /var/lib/mybench-dl/.ssh/authorized_keys &&
      chown mybench-dl:mybench-dl /var/lib/mybench-dl/.ssh/authorized_keys &&
      chmod 600 /var/lib/mybench-dl/.ssh/authorized_keys'
for repo in spunwave/mybench spunwave/mybench-dev; do
  gh secret set DOWNLOADS_SSH_KEY -R $repo < mybench-dl
  gh variable set DOWNLOADS_SSH_TARGET -R $repo --body 'mybench-dl@<vps>'
  gh variable set DOWNLOADS_KNOWN_HOSTS -R $repo --body "$(ssh-keyscan -t ed25519 <vps> 2>/dev/null)"
done
rm mybench-dl mybench-dl.pub
```

Check it (refused, since `nothing` is not a command):
`ssh -i <key> mybench-dl@<vps> nothing mybench-full 1.0.0` prints `unknown command`.
