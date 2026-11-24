#!/usr/bin/env bash
#
# Verify a LanChat update manifest and an artifact against it.
#
# Supported signature schemes:
#   openssl-detached  openssl dgst -sha256 -verify PUBKEY -signature SIG MANIFEST
#   minisign          minisign -Vm MANIFEST -x SIG -p PUBKEY
#
# A "PLACEHOLDER" or absent signature is reported as a warning unless
# --require-signature is used. The example manifest is intentionally unsigned.

set -euo pipefail
umask 022

MANIFEST=""
ARTIFACT=""
ARTIFACT_NAME=""
PUBKEY=""
SIGNATURE=""
REQUIRE_SIGNATURE=0
PRINT_SHA256=0
PRODUCT=""

log() { printf '[verify-manifest] %s\n' "$*" >&2; }
die() { printf '[verify-manifest] ERROR: %s\n' "$*" >&2; exit 1; }

usage() {
  cat <<'EOF'
Usage: ./verify-update-manifest.sh --manifest FILE --artifact FILE [options]

Verify the artifact SHA-256/size declared in an update manifest. Optionally
verify a detached OpenSSL/minisign signature over the manifest.

Required:
  --manifest FILE          update manifest JSON
  --artifact FILE          artifact file to check

Options:
  --artifact-name NAME     choose this artifact if the manifest has several
  --product NAME           require manifest.product to equal NAME
  --pubkey FILE            public key for signature verification
  --signature FILE         detached signature (default: manifest "file" field)
  --require-signature      fail on a missing/placeholder/unsupported signature
  --print-sha256           print only the verified SHA-256 to stdout
  -h, --help               show this help

Examples:
  ./verify-update-manifest.sh \
    --manifest update-manifest.json \
    --artifact lanchat-server-0.2.0 \
    --pubkey release.pub --require-signature

  expected=$(./verify-update-manifest.sh \
    --manifest update-manifest.json \
    --artifact lanchat-server-0.2.0 \
    --print-sha256)

Requirements: python3; openssl or minisign only when a signature is verified.
EOF
}

need_value() {
  [[ $# -ge 2 && -n $2 ]] || die "option $1 requires a value"
}

while (($#)); do
  case "$1" in
    --manifest)          need_value "$@"; MANIFEST="$2"; shift 2 ;;
    --artifact)          need_value "$@"; ARTIFACT="$2"; shift 2 ;;
    --artifact-name)     need_value "$@"; ARTIFACT_NAME="$2"; shift 2 ;;
    --pubkey)            need_value "$@"; PUBKEY="$2"; shift 2 ;;
    --signature)         need_value "$@"; SIGNATURE="$2"; shift 2 ;;
    --require-signature) REQUIRE_SIGNATURE=1; shift ;;
    --print-sha256)      PRINT_SHA256=1; shift ;;
    --product)           need_value "$@"; PRODUCT="$2"; shift 2 ;;
    -h|--help)           usage; exit 0 ;;
    *)                   die "unknown option: $1 (use --help)" ;;
  esac
done

[[ -n "$MANIFEST" ]] || die "--manifest is required"
[[ -n "$ARTIFACT" ]] || die "--artifact is required"
[[ -f "$MANIFEST" ]] || die "manifest not found: $MANIFEST"
[[ -f "$ARTIFACT" ]] || die "artifact not found: $ARTIFACT"
command -v python3 >/dev/null 2>&1 || die "python3 is required"

python3 - \
  "$MANIFEST" "$ARTIFACT" "$ARTIFACT_NAME" "$PRINT_SHA256" \
  "$REQUIRE_SIGNATURE" "$PUBKEY" "$SIGNATURE" "$PRODUCT" <<'PY'
import hashlib
import json
import os
import re
import subprocess
import sys

(
    manifest_path,
    artifact_path,
    artifact_name,
    print_sha,
    require_signature,
    pubkey,
    signature_arg,
    product,
) = sys.argv[1:9]

print_sha = print_sha == "1"
require_signature = require_signature == "1"


def fail(message):
    print(f"[verify-manifest] ERROR: {message}", file=sys.stderr)
    raise SystemExit(1)


def warn(message):
    print(f"[verify-manifest] WARNING: {message}", file=sys.stderr)


try:
    with open(manifest_path, "r", encoding="utf-8") as handle:
        manifest = json.load(handle)
except (OSError, json.JSONDecodeError) as exc:
    fail(f"cannot read manifest {manifest_path}: {exc}")

if not isinstance(manifest, dict):
    fail("manifest must be a JSON object")
if manifest.get("schema_version") != 1:
    fail(f"unsupported manifest schema_version: {manifest.get('schema_version')!r}")
if product and manifest.get("product") != product:
    fail(f"manifest product {manifest.get('product')!r} != requested {product!r}")

artifacts = manifest.get("artifacts")
if not isinstance(artifacts, list) or not artifacts:
    fail("manifest.artifacts must be a non-empty array")

if artifact_name:
    matches = [item for item in artifacts
               if isinstance(item, dict) and item.get("name") == artifact_name]
    if len(matches) != 1:
        fail(f"artifact name {artifact_name!r} matched {len(matches)} entries")
    artifact = matches[0]
else:
    if len(artifacts) != 1:
        fail("manifest has several artifacts; pass --artifact-name")
    artifact = artifacts[0]
    if not isinstance(artifact, dict):
        fail("manifest artifact entry must be an object")

expected_sha = str(artifact.get("sha256", "")).strip().lower()
if not re.fullmatch(r"[0-9a-f]{64}", expected_sha):
    fail("artifact.sha256 must be 64 lowercase/uppercase hex characters")

expected_size = artifact.get("size")
if expected_size is not None:
    if not isinstance(expected_size, int) or expected_size < 0:
        fail("artifact.size must be a non-negative integer")
    actual_size = os.path.getsize(artifact_path)
    if actual_size != expected_size:
        fail(f"size mismatch: manifest={expected_size}, file={actual_size}")

digest = hashlib.sha256()
with open(artifact_path, "rb") as handle:
    for chunk in iter(lambda: handle.read(1024 * 1024), b""):
        digest.update(chunk)
actual_sha = digest.hexdigest()
if actual_sha != expected_sha:
    fail(f"SHA-256 mismatch: manifest={expected_sha}, file={actual_sha}")

name = artifact.get("name", os.path.basename(artifact_path))
version = manifest.get("version", "?")
product_name = manifest.get("product", "?")
if not print_sha:
    print(f"[verify-manifest] OK: {product_name} {version} {name}")
    print(f"[verify-manifest] SHA-256: {actual_sha}")

signature = manifest.get("signature")
if signature is None:
    signature = {}
if not isinstance(signature, dict):
    fail("manifest.signature must be an object")

scheme = str(signature.get("scheme", "none")).strip().lower()
value = str(signature.get("value", "")).strip()
placeholder = "PLACEHOLDER" in value.upper()
signature_file = signature_arg or signature.get("file") or signature.get("signature_file")
if signature_file and not os.path.isabs(signature_file):
    signature_file = os.path.join(os.path.dirname(os.path.abspath(manifest_path)), signature_file)

verify_requested = require_signature or bool(pubkey) or bool(signature_arg)

if scheme in ("", "none"):
    if require_signature or verify_requested:
        fail("manifest has no usable signature (scheme=none)")
    warn("manifest is unsigned; use --require-signature for release checks")
elif placeholder and require_signature:
    fail("manifest signature is a PLACEHOLDER; produce a real signature")
elif placeholder:
    warn("manifest signature is a PLACEHOLDER; artifact hash was checked, signature was not")
elif require_signature and not signature_file:
    fail("manifest has no signature file field; pass --signature FILE")
elif require_signature and not pubkey:
    fail("--pubkey FILE is required to verify a signature")
elif verify_requested:
    if not signature_file:
        fail("signature requested but no --signature or manifest signature file was found")
    if not os.path.isfile(signature_file):
        fail(f"signature file not found: {signature_file}")
    if not pubkey:
        fail("--pubkey FILE is required to verify a signature")
    if not os.path.isfile(pubkey):
        fail(f"public key not found: {pubkey}")

    if scheme == "openssl-detached":
        command = [
            "openssl", "dgst", "-sha256", "-verify", pubkey,
            "-signature", signature_file, manifest_path,
        ]
    elif scheme == "minisign":
        command = ["minisign", "-Vm", manifest_path, "-x", signature_file, "-p", pubkey]
    else:
        fail(f"unsupported signature scheme: {scheme!r}")

    try:
        result = subprocess.run(command, capture_output=True, text=True, check=False)
    except FileNotFoundError:
        fail(f"signature tool not found for scheme {scheme!r}")
    if result.returncode != 0:
        detail = (result.stderr or result.stdout or "").strip()
        fail(f"signature verification failed: {detail}")
    if not print_sha:
        print(f"[verify-manifest] signature OK: {scheme}")
else:
    warn(f"manifest signature scheme {scheme!r} was not verified; pass --pubkey/--signature or --require-signature")

if print_sha:
    print(actual_sha)
PY
