# LanChat server: restore and restore drill

This document describes a **full restore** of the LanChat server from a
backup produced by `deploy/backup.sh`, plus a non-destructive restore drill.
It is a production runbook skeleton: the commands are exact, but they have
**not been executed against a real LanChat deployment in this environment**
(see the last section).

## 1. What is in a backup

```
lanchat-backup-YYYYmmddTHHMMSSZ/
├── lanchat.db                 SQLite online backup (.backup)
├── blobs/                     original files, content-addressed by blob ID
├── tls/                       ca.crt, ca.key, server.crt, server.key
├── config/lanchat/            /etc/lanchat (lanchat.env, config.toml)
├── config/systemd/            lanchat.service, if present
├── manifest.json              schema version, settings, counts, hashes
└── SHA256SUMS                 checksums of every file above
```

`manifest.json` records whether the backup was consistent (`--quiesce`) or
hot (`--hot`), the SQLite schema version, `snapshot_seq`, `server_epoch`,
Q/E/C settings, message/blob counts, and the server binary SHA-256.

**The backup contains private TLS keys (`ca.key`, `server.key`) and all
message files.** It is as sensitive as the server disk. Store it encrypted
(LUKS/BitLocker/encrypted NAS), root-only, offline or on a separate
access-controlled disk. Never put it in Git, tickets, chat, or a public share.

## 2. Targets

| Metric | Target | Notes |
|---|---|---|
| RPO | **24 hours** | Nightly backup at 02:30; more frequent backups reduce RPO. |
| RTO | **1–2 hours** | Depends on data size, disk speed, and whether the host is rebuilt. |
| Backup retention | 14 daily copies | `--keep 14` is the default; adjust to policy. |
| Restore drill | **quarterly** and before every release | Must include service stop and a real health/login check. |

These are targets, not measured guarantees. Measure the actual restore time on
the real data volume and record it here before the pilot.

## 3. Full restore (production)

### 3.1 Prepare

1. Announce a maintenance window. Clients will fail to connect while the
   service is stopped.
2. If the host was rebuilt, first restore the matching server binary/unit and
   create the service account (for example,
   `deploy/install-lanchat-server.sh --binary ... --no-start --no-enable`).
   The restore below replaces data, not the binary.
3. Pick a backup and copy it to the server's local disk or attach the backup
   disk. Do **not** restore directly over a live data directory.
4. Check free space: backup size + current data directory size + 20%.

```bash
BACKUP=/mnt/backup/lanchat/lanchat-backup-20261124T023000Z
sudo test -d "$BACKUP"
sudo du -sh "$BACKUP" /var/lib/lanchat
sudo df -h /var/lib
```

### 3.2 Verify the backup before touching production

```bash
cd "$BACKUP"
sudo sha256sum -c SHA256SUMS
sudo sqlite3 lanchat.db 'PRAGMA integrity_check;'      # must print: ok
sudo sqlite3 lanchat.db 'SELECT MAX(version) FROM schema_migrations;'
sudo cat manifest.json
```

- `sha256sum -c` must report `OK` for every file.
- `integrity_check` must return `ok`; any other value means stop.
- `manifest.json` must show the expected schema version and a plausible
  `created_at`/counts. If `"consistent": false`, the backup was hot: blobs may
  be missing or extra. Prefer an older consistent backup for a restore.
- `SHA256SUMS` protects against accidental corruption, not against a malicious
  replacement of the backup. If the backup medium is untrusted, sign/encrypt
  the backup directory with your infrastructure tooling (GPG, restic/borg,
  encrypted NAS). `backup.sh` does not sign the manifest.

### 3.3 Stop the service and preserve the current state

```bash
sudo systemctl stop lanchat
sudo systemctl is-active lanchat || true

STAMP=$(date -u +%Y%m%dT%H%M%SZ)
sudo mv /var/lib/lanchat "/var/lib/lanchat.pre-restore-$STAMP"
sudo install -d -m 0700 -o lanchat -g lanchat /var/lib/lanchat
```

Do not delete `/var/lib/lanchat.pre-restore-*` until the restored server has
passed health, login, chat, and file-download checks. This directory is the
fast rollback path.

### 3.4 Restore data

```bash
sudo install -d -m 0700 -o lanchat -g lanchat /var/lib/lanchat/blobs
sudo cp -a "$BACKUP/blobs/." /var/lib/lanchat/blobs/
sudo install -m 0600 -o lanchat -g lanchat "$BACKUP/lanchat.db" /var/lib/lanchat/lanchat.db
sudo rm -f /var/lib/lanchat/lanchat.db-wal /var/lib/lanchat/lanchat.db-shm
```

If the backup has no `blobs/` (an old or broken backup), do not start the
server: users would see files that cannot be downloaded. Restore a complete
backup instead.

TLS material is part of the identity of the server. Restoring the same
`ca.key`/`server.key` keeps existing clients and pinned fingerprints working:

```bash
sudo install -d -m 0700 -o lanchat -g lanchat /var/lib/lanchat/tls
sudo cp -a "$BACKUP/tls/." /var/lib/lanchat/tls/
sudo chown -R lanchat:lanchat /var/lib/lanchat
sudo chmod 0700 /var/lib/lanchat /var/lib/lanchat/tls
sudo chmod 0600 /var/lib/lanchat/tls/ca.key /var/lib/lanchat/tls/server.key
sudo chmod 0644 /var/lib/lanchat/tls/ca.crt /var/lib/lanchat/tls/server.crt
```

If the TLS directory is missing from the backup, the server will generate a
new CA. That is a **security event** for clients: every client must re-import
the new CA/fingerprint, and Android pairings may need to be repeated. Prefer a
backup with TLS keys.

### 3.5 Restore configuration and unit (only if needed)

The database already contains users, quotas, settings, sessions and
`server_epoch`. `/etc/lanchat` only contains process-level settings.

```bash
sudo install -d -m 0750 -o root -g lanchat /etc/lanchat
if [ -f "$BACKUP/config/lanchat/lanchat.env" ]; then
  sudo cp -a "$BACKUP/config/lanchat/lanchat.env" /etc/lanchat/lanchat.env
  sudo chown root:lanchat /etc/lanchat/lanchat.env
  sudo chmod 0640 /etc/lanchat/lanchat.env
fi
if [ -f "$BACKUP/config/lanchat/config.toml" ]; then
  sudo cp -a "$BACKUP/config/lanchat/config.toml" /etc/lanchat/config.toml
  sudo chown root:lanchat /etc/lanchat/config.toml
  sudo chmod 0640 /etc/lanchat/config.toml
fi

# Optional: restore the unit recorded in the backup.
if [ -f "$BACKUP/config/systemd/lanchat.service" ]; then
  sudo install -m 0644 -o root -g root \
    "$BACKUP/config/systemd/lanchat.service" /etc/systemd/system/lanchat.service
  sudo systemctl daemon-reload
fi
```

Review the restored `lanchat.env` before starting. In particular, if it
contains `LANCHAT_BOOTSTRAP_TOKEN`, remove it after first-run bootstrap. A
restored database normally already has an administrator, so bootstrap is
disabled.

**Current-server caveat:** `lanchat-server` 0.1.x reads environment variables
only. `/etc/lanchat/config.toml` is informational and is not parsed. The
effective file is `/etc/lanchat/lanchat.env`.

### 3.6 Start and verify

```bash
sudo systemctl enable lanchat
sudo systemctl start lanchat
sudo systemctl --no-pager --full status lanchat
sudo journalctl -u lanchat -n 100 --no-pager

curl -fsS http://127.0.0.1:8080/api/v1/health
curl -fsS --cacert /var/lib/lanchat/tls/ca.crt \
  https://127.0.0.1:8443/api/v1/server/info
```

Then perform a real acceptance check:

1. Log in as a normal user (not the bootstrap token) and send a message.
2. Open an old chat and verify history is present.
3. Download an old attachment and compare its size; optionally verify the
   SHA-256 from the message/file metadata.
4. Check the admin storage page: used/reserved/disk values are plausible.
5. Verify the TLS fingerprint matches the pre-restore value.
6. Check `journalctl` for migration errors, TLS errors, `disk full`, or
   `QUOTA` errors.

If any check fails, stop and roll back.

After the restored server has passed all checks and the retention/backup job
has run once, remove the preserved directory explicitly:

```bash
sudo rm -rf "/var/lib/lanchat.pre-restore-$STAMP"
```

Do not remove it before the incident review; it is the fast rollback path.

### 3.7 Rollback

```bash
sudo systemctl stop lanchat
sudo mv /var/lib/lanchat "/var/lib/lanchat.failed-restore-$(date -u +%Y%m%dT%H%M%SZ)"
sudo mv /var/lib/lanchat.pre-restore-<STAMP> /var/lib/lanchat
sudo chown -R lanchat:lanchat /var/lib/lanchat
sudo chmod 0700 /var/lib/lanchat
sudo systemctl start lanchat
curl -fsS http://127.0.0.1:8080/api/v1/health
```

Keep the failed-restore directory until the incident review is complete; it
may contain evidence of data corruption.

## 4. Restore drill (non-destructive)

Run this on the real server or a copy. It must not use the production ports,
data directory, or systemd unit.

```bash
BACKUP=/mnt/backup/lanchat/lanchat-backup-20261124T023000Z
DRILL=/var/tmp/lanchat-restore-drill
sudo rm -rf "$DRILL"
sudo install -d -m 0700 -o lanchat -g lanchat "$DRILL"
sudo cp -a "$BACKUP/blobs/." "$DRILL/blobs/"
sudo cp -a "$BACKUP/tls/." "$DRILL/tls/"
sudo install -m 0600 -o lanchat -g lanchat "$BACKUP/lanchat.db" "$DRILL/lanchat.db"
sudo chown -R lanchat:lanchat "$DRILL"
sudo chmod 0700 "$DRILL" "$DRILL/tls"
sudo chmod 0600 "$DRILL/tls/ca.key" "$DRILL/tls/server.key"

sudo -u lanchat env \
  LANCHAT_DATA_DIR="$DRILL" \
  LANCHAT_TLS_DIR="$DRILL/tls" \
  LANCHAT_HTTP_ADDR=127.0.0.1:18080 \
  LANCHAT_HTTPS_ADDR=127.0.0.1:18443 \
  LANCHAT_TLS=on \
  LANCHAT_PUBLIC_HOST=127.0.0.1 \
  LANCHAT_SERVER_NAME="Restore drill" \
  LANCHAT_TIMEZONE=UTC \
  /opt/lanchat/bin/lanchat-server
```

In another terminal:

```bash
curl -fsS http://127.0.0.1:18080/api/v1/health
curl -fsS --cacert "$DRILL/tls/ca.crt" \
  https://127.0.0.1:18443/api/v1/server/info
sqlite3 "$DRILL/lanchat.db" 'PRAGMA integrity_check;'
sqlite3 "$DRILL/lanchat.db" 'SELECT COUNT(*) FROM users; SELECT COUNT(*) FROM messages;'
```

The drill passes only if:

- the server starts and stays up on alternate ports;
- `/health` and `/server/info` respond over HTTPS with the restored CA;
- `integrity_check` returns `ok`;
- user/message counts match the manifest;
- a known attachment exists and its size/SHA-256 matches;
- the log has no migration or TLS errors.

Stop the drill process with Ctrl-C, then remove the drill directory after
recording the result (it contains a full copy of messages and private keys):

```bash
sudo rm -rf "$DRILL"
```

Record the date, backup ID, restore duration, data size, and any failures in
the operations log. A backup that has never been restored is not a backup.

## 5. Security and operational cautions

- Backup media: encrypted, separate from `/var/lib/lanchat`, access-controlled.
  `backup.sh` refuses the same filesystem unless explicitly overridden.
- `ca.key` + `server.key` in a backup allow impersonating the server. Treat the
  backup as a root credential.
- Do not restore a backup from an untrusted source. A malicious database can
  contain users/sessions and a malicious blob store.
- Do not run two server processes against the same SQLite database. Stop the
  service before swapping the data directory.
- SQLite `.backup` is consistent, but blobs are ordinary files. Only
  `--quiesce` guarantees a matching DB/blob snapshot; `--hot` is a deliberate
  compromise with `consistent: false` in the manifest.
- The restore process does not rotate passwords, sessions, CA keys, or
  `server_epoch`. After a suspected compromise, rotate them deliberately:
  revoke sessions, reset admin passwords, replace the CA, and re-pair clients.
- If `server_epoch` changes, clients must take a fresh `/snapshot`; the restored
  value is preserved for compatibility, but a manual epoch change forces
  resynchronization.

## 6. What is not tested here

- No real restore has been executed against a production-sized LanChat
  database in this environment.
- The SQLite `.backup`/integrity commands and the drill harness are standard,
  but the exact LanChat version/ports must be validated on the target host.
- RPO/RTO numbers are targets, not measured results.
- Encryption of the backup medium is an infrastructure responsibility and is
  not implemented by `backup.sh`.
- Windows/Linux client behavior after a CA replacement is not exercised here.
