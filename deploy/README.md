# LanChat server: build, install, backup, update

Production-oriented deployment stubs for the Go server on **Linux + systemd**.
They are intentionally not automatic: they never generate certificates by
hand, never put secrets in the repository, and never publish anything.

> **Status:** scripts are syntactically checked (`bash -n`) but have **not been
> executed against a real LanChat deployment or a production-sized data set**
> in this environment. Validate on a test VM before the pilot. Packaging is not
> a security review: see the root `README.md` and
> `docs/12-implementation-status.md` for the current hardening gaps.

## 1. Files

| File | Purpose |
|---|---|
| `install-lanchat-server.sh` | idempotent install/update of binary, user, dirs, config, unit |
| `lanchat-server.service` | hardened systemd unit for `/opt/lanchat` |
| `backup.sh` | SQLite `.backup` + blobs + TLS + config + manifest + SHA-256 |
| `restore.md` | full restore runbook, rollback, restore drill, RPO/RTO |
| `update-server.sh` | backup → verified binary → start/migrate → health → rollback |
| `update-manifest.example.json` | release manifest template (not a real release) |
| `verify-update-manifest.sh` | SHA-256/size check plus OpenSSL/minisign signature check |

`server/deploy/lanchat.service` is the older example shipped with the server.
The canonical unit for this install is `deploy/lanchat-server.service`; the
installer copies it to `/etc/systemd/system/lanchat.service`.

## 2. Layout

```
/opt/lanchat/bin/lanchat-server          root:root 0755
/opt/lanchat/README.md                   operator runbook copy
/opt/lanchat/deploy/                     backup/update/restore/verify scripts
/var/lib/lanchat/                        lanchat:lanchat 0700
  lanchat.db                             SQLite (WAL, synchronous=FULL)
  blobs/ab/cd/<id>                       original files
  tmp/uploads/                           incomplete uploads (not backed up)
  tls/ca.crt ca.key server.crt server.key
/etc/lanchat/lanchat.env                 root:lanchat 0640  (effective)
/etc/lanchat/config.toml                 root:lanchat 0640  (reserved, see below)
/etc/systemd/system/lanchat.service      root:root 0644
```

### Important: config.toml is not parsed yet

The current `lanchat-server` (0.1.x) reads **environment variables only**
(`server/internal/config/config.go`). `docs/05-platforms.md` names
`/etc/lanchat/config.toml`, so the installer writes that file as a documented,
forward-looking layout, but **it has no effect**. The effective configuration
is `/etc/lanchat/lanchat.env`, loaded by systemd via `EnvironmentFile=`.

Do not "fix" a problem by editing `config.toml` and restarting. Edit
`lanchat.env`:

```bash
sudoedit /etc/lanchat/lanchat.env
sudo systemctl restart lanchat
```

## 3. Prerequisites

- Debian 11/12, Ubuntu 20.04/22.04 or another systemd distribution.
- Go 1.27 only for building; the server binary itself is static (pure-Go
  SQLite, no CGO).
- `sqlite3` on the host for backups/restores.
- `python3` for `verify-update-manifest.sh` (manifest JSON + signatures).
- `curl`, `openssl`, `sha256sum`, `flock` (usually installed).
- A DNS name or static DHCP reservation for the server; clients need a stable
  address. mDNS is not implemented in the server.
- Firewall: only **TCP 8443** from the LAN. Keep HTTP 8080 on loopback.
- Do not expose the server to the internet. There is no public-CA support;
  the server creates its own CA and clients pin/trust it.

## 4. Build the server

```bash
cd server
go test ./...
go vet ./...
go build -trimpath -ldflags "-s -w -X lanchat/server/internal/version.Version=0.2.0" \
  -o bin/lanchat-server ./cmd/lanchat-server

sha256sum bin/lanchat-server
file bin/lanchat-server
```

`go build` without CGO produces a Linux binary for the current `GOOS/GOARCH`.
For an explicit target:

```bash
CGO_ENABLED=0 GOOS=linux GOARCH=amd64 \
  go build -trimpath -ldflags "-s -w -X lanchat/server/internal/version.Version=0.2.0" \
  -o bin/lanchat-server-linux-amd64 ./cmd/lanchat-server
```

The version string appears in `/api/v1/server/info`. There is **no
`--version` flag** in the current binary, despite the roadmap text; use
`/server/info` for the running version.

## 5. Install on the server

Copy the repository (or at least `deploy/` and the binary) to the host, then:

```bash
cd /path/to/Месенджер
chmod +x deploy/*.sh

sudo deploy/install-lanchat-server.sh \
  --binary server/bin/lanchat-server \
  --sha256 "$(sha256sum server/bin/lanchat-server | cut -d' ' -f1)" \
  --public-host lanchat.office.local \
  --server-name "Офис" \
  --timezone Europe/Moscow \
  --tls-hosts "192.168.1.5,lanchat.office.local"
```

What it does:

1. Requires root and checks the binary is a Linux ELF; optional SHA-256 check.
2. Creates the system user/group `lanchat` if missing (does not modify an
   existing account).
3. Creates `/opt/lanchat/bin`, `/var/lib/lanchat` (0700) and `/etc/lanchat`.
4. Writes `/etc/lanchat/lanchat.env` and the informational `config.toml` only
   if they do not exist; `--force-config` makes timestamped `.bak` copies
   before rewriting. **Data, `lanchat.db`, blobs and TLS keys are never
   overwritten or regenerated.**
5. Atomically installs the binary and the unit, runs `systemctl daemon-reload`,
   enables and starts/restarts `lanchat`.
6. Polls `http://127.0.0.1:8080/api/v1/health` (loopback) and, when TLS is on,
   `https://127.0.0.1:8443/api/v1/health` with the generated CA.
7. Prints the HTTPS port, CA path, leaf fingerprint and the one-time bootstrap
   token from the journal (unless `--no-print-token`).

Useful variants:

```bash
# Install files only (image build, chroot); do not start or enable
sudo deploy/install-lanchat-server.sh --binary server/bin/lanchat-server \
  --no-start --no-enable

# Reinstall binary/unit but keep the existing env and data
sudo deploy/install-lanchat-server.sh --binary new/lanchat-server --sha256 <hash>

# Rewrite env/config from flags, keeping .bak copies
sudo deploy/install-lanchat-server.sh --binary server/bin/lanchat-server \
  --force-config --public-host 192.168.1.5
```

`--help` lists all flags.

### First administrator

The server prints a one-time token on first start. The installer tries to show
it; otherwise:

```bash
sudo journalctl -u lanchat -o cat | grep -A2 'BOOTSTRAP TOKEN'
```

Create the admin over loopback HTTP (do not send the token over the LAN):

```bash
curl -sS -X POST http://127.0.0.1:8080/api/v1/setup/bootstrap \
  -H 'Content-Type: application/json' \
  -d '{
    "token": "<token>",
    "username": "admin",
    "password": "CHANGE-ME-10+",
    "full_name": "Администратор Системы"
  }'
```

The token is invalidated after success; a repeated request returns `409`.
The generated token is also in the journal, so treat the journal as sensitive
until it is rotated/vacuumed.

### CA for clients

```bash
# Download from the server after the first start (no auth, public CA):
curl -k https://192.168.1.5:8443/api/v1/server/ca -o lanchat-ca.crt
# Compare the fingerprint printed by the installer with /server/info.
```

Never copy `ca.key` or `server.key` to clients or backups on user-accessible
storage. A client only needs `ca.crt` (or the leaf SHA-256 fingerprint for
initial pairing).

### Firewall

```bash
# ufw example: allow only the LAN, not the internet
sudo ufw allow from 192.168.0.0/16 to any port 8443 proto tcp
sudo ufw deny 8443/tcp

# firewalld example
sudo firewall-cmd --permanent --add-port=8443/tcp
sudo firewall-cmd --reload
```

Do not open `8080`; it is plain HTTP. The unit binds it to `127.0.0.1` by
default. If you change `LANCHAT_HTTP_ADDR` to a LAN address, you are exposing
passwords/tokens without TLS.

## 6. systemd hardening

`lanchat-server.service` sets:

- `NoNewPrivileges=true`, empty `CapabilityBoundingSet=`;
- `ProtectSystem=strict`, `ProtectHome=true`, `ReadWritePaths=/var/lib/lanchat`;
- `PrivateTmp=true`, `PrivateDevices=true`, `ProtectKernel*`, `ProtectClock`,
  `ProtectHostname`, `RestrictNamespaces`, `LockPersonality`;
- `RestrictAddressFamilies=AF_INET AF_INET6 AF_UNIX AF_NETLINK` (netlink is
  needed to enumerate interface addresses for the TLS SAN);
- `StateDirectory=lanchat`, `UMask=0077`, `LimitNOFILE=65536`;
- `Restart=on-failure`, `RestartSec=3`, `TimeoutStopSec=20`, SIGTERM.

`SystemCallFilter=@system-service` is a broad allowlist. If a future server
release needs a syscall outside it, the unit will fail with `EPERM`; test
`systemd-analyze verify` and a real start on the target distribution. To
diagnose:

```bash
sudo systemctl status lanchat
sudo journalctl -u lanchat -n 100 --no-pager
sudo systemd-analyze verify /etc/systemd/system/lanchat.service
```

## 7. Backup

`backup.sh` writes a self-contained directory:

```
lanchat-backup-<UTC timestamp>/
  lanchat.db, blobs/, tls/, config/, manifest.json, SHA256SUMS
```

Why `--quiesce` is the default recommendation: SQLite `.backup` gives a
consistent database, but blobs are ordinary files. If the service deletes a
blob while the copy is running, the hot backup can reference a missing file.
`--quiesce` stops the service for the duration of the copy and restarts it in
a trap (even on failure). `--hot` is allowed only explicitly and records
`"consistent": false`.

```bash
sudo deploy/backup.sh --quiesce --dest /mnt/backup/lanchat --keep 14
```

Safety checks:

- refuses a destination inside `/var/lib/lanchat`;
- refuses the same filesystem as the data directory unless
  `--allow-same-filesystem` is given (lab only);
- refuses an active service without `--quiesce` or `--hot`;
- checks free space, runs `PRAGMA integrity_check` on the backup, and verifies
  `SHA256SUMS` before publishing the directory;
- retention removes old `lanchat-backup-*` directories inside `--dest` only.

Cron example (02:30, consistent):

```cron
30 2 * * * root /opt/lanchat/deploy/backup.sh --quiesce --dest /mnt/backup/lanchat >>/var/log/lanchat-backup.log 2>&1
```

The backup contains private TLS keys and all message files. Use an encrypted,
access-controlled disk/NAS, keep it offline or snapshot-protected, and never
publish it. See `restore.md` for the full restore runbook, rollback, restore
drill, and **RPO 24 h / RTO 1–2 h** targets.

## 8. Update

`update-server.sh` implements the required sequence: backup → replace binary →
start (migrations) → health → rollback.

```bash
# 1. Verify a signed manifest (recommended, separate step).
deploy/verify-update-manifest.sh \
  --manifest update-manifest.json \
  --artifact lanchat-server-linux-amd64 \
  --pubkey release.pub \
  --require-signature

# 2. Update; the script verifies the manifest again and makes a backup.
sudo deploy/update-server.sh \
  --binary ./lanchat-server-linux-amd64 \
  --manifest ./update-manifest.json \
  --pubkey ./release.pub \
  --require-signature \
  --backup-dir /mnt/backup/lanchat
```

Or with a bare checksum (less release discipline, still integrity-checked):

```bash
sudo deploy/update-server.sh \
  --binary ./lanchat-server-linux-amd64 \
  --sha256 "$(sha256sum ./lanchat-server-linux-amd64 | cut -d' ' -f1)" \
  --backup-dir /mnt/backup/lanchat
```

Details:

- refuses to run without a pre-update backup unless `--skip-backup` is explicit;
- keeps the previous binary under `/var/backups/lanchat/bin/`;
- health checks HTTPS with `/var/lib/lanchat/tls/ca.crt` by default; override
  with `--ca-file`, `--health-url`, or (lab only) `--insecure-health`;
- on failure, restores the previous binary and restarts the service, then
  prints the journal. **Database migrations may already have run and are not
  rolled back.** If the old binary cannot read the new schema, restore the
  backup per `restore.md`.
- updates only the binary; unit/config changes are installed by
  `install-lanchat-server.sh`.

There is no server auto-update and no `--version` flag. Publish updates on a
LAN share; clients are updated separately.

## 9. Update manifest and signing

`update-manifest.example.json` is a template only: its SHA-256 is all zeroes
and its signature is `PLACEHOLDER`. Do not ship it.

Real release process:

```bash
# 1. Build the artifact and compute its hash/size.
sha256sum lanchat-server-linux-amd64
stat -c %s lanchat-server-linux-amd64

# 2. Put the real SHA-256, size and URL into lanchat-update-manifest.json.
#    Keep schema_version=1, product=lanchat-server, version, protocol.

# 3. Sign the manifest (detached, SHA-256).
openssl dgst -sha256 -sign release-private.pem \
  -out lanchat-update-manifest.json.sig \
  lanchat-update-manifest.json

# 4. Publish only the public key and the .sig; verify before distribution.
openssl dgst -sha256 -verify release-public.pem \
  -signature lanchat-update-manifest.json.sig \
  lanchat-update-manifest.json
```

`verify-update-manifest.sh` supports:

- `openssl-detached` — `openssl dgst -sha256 -verify PUBKEY -signature SIG MANIFEST`;
- `minisign` — `minisign -Vm MANIFEST -x SIG -p PUBKEY`;
- no signature — hash/size only, with a warning; `--require-signature` makes
  it fail.

`--print-sha256` prints only the verified hash (used by the update script).

**Secrets/signing cautions:**

- Private keys, PFX files, passwords and the CA `ca.key` never belong in Git,
  tickets, chat, build logs, or this directory. Use a CI secret store.
- The example signature is not a signature. `--require-signature` must be used
  for real releases; without it, an attacker who can replace both the binary
  and the manifest can replace the hash too.
- SHA-256 is integrity, not authenticity. A checksum alone does not protect
  against a compromised update share.
- Protect the update share with the same access control as the server; clients
  and admins should verify hashes/signatures manually until an updater exists.
- Windows code signing is separate (see `desktop/packaging/README.md`); do not
  reuse the Windows code-signing key for Linux manifests without a policy.

## 10. What is not tested / known gaps

- The scripts were **not executed on a real systemd host or VM**. `backup.sh`
  and `update-server.sh` were exercised in a disposable user/mount namespace
  with a fake `systemctl`, a temporary SQLite database, blobs, TLS files and a
  local health endpoint (including update success and rollback). The installer
  was only syntax-checked and reviewed, not run end-to-end; all scripts pass
  `bash -n`.
- No production-sized backup/restore, no disk-full test, no power-loss test.
- `sqlite3 .backup` + blob copy is not protected by a server-side storage
  lock; `--quiesce` is the workaround until the server implements one.
- Server-side rate limiting, bootstrap TTL, audit retention and mDNS are
  hardening items outside packaging; verify their current status in
  `docs/12-implementation-status.md` before exposing the server.
- `config.toml` is not parsed by the current binary; `lanchat.env` is the only
  effective config.
- There is no `--version` CLI flag; use `/api/v1/server/info`.
- The systemd syscall allowlist and the `AF_NETLINK` requirement must be
  validated on Debian 11/12 and Ubuntu 20.04/22.04.
- The installer assumes `/opt/lanchat`, `/var/lib/lanchat`, `/etc/lanchat` and
  the `lanchat` user. Relocating them requires editing the unit and scripts.
- No SELinux/AppArmor policy is provided. ProtectSystem/NoNewPrivileges are
  not a replacement for a distribution MAC policy.
- Backup encryption, off-site replication, monitoring/alerting and NTP/UPS are
  infrastructure responsibilities and are not implemented here.
