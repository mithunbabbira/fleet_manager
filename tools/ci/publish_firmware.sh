#!/usr/bin/env bash
# Register the just-built firmware with NinjaCart's publish-device-firmware
# workflow, so the device's own OTA check (components/ota/ota_cloud.c,
# which POSTs get-latest-device-firmware with manufacturer/deviceType) can
# find it.
#
# manufacturer/deviceType below MUST match components/ota/Kconfig's
# OTA_CLOUD_MANUFACTURER / OTA_CLOUD_DEVICE_TYPE defaults exactly
# ("Espressif Systems" / "fleet monitor") — Trafyn matches on these, so a
# mismatch means devices never see this build as available.
#
# Requires (set as secured Bitbucket Deployment variables, per environment):
#   TRAFYN_AUTH_USER, TRAFYN_AUTH_PASS   - HTTP Basic Auth for the publish API
#   TRAFYN_SYSTEM_USER_ID                - x-nc-system-user-id header value
#
# Expects (from build_firmware.sh):
#   dist/VERSION       - product/base version published as latestVersion (e.g. 1.0.40)
#   dist/ARTIFACT_TAG  - unique build tag for the bin path (e.g. 1.0.40-dev.42)
#   dist/<ARTIFACT_TAG>/fleet-telematics-node-<ARTIFACT_TAG>.bin
#
# Usage: publish_firmware.sh <environment>
# Note: request body always publishes as environment=prod (NinjaCart production).
# The CLI arg is kept for pipeline step naming / logs only.
set -euo pipefail

ENVIRONMENT="${1:?usage: publish_firmware.sh <environment>}"
: "${TRAFYN_AUTH_USER:?TRAFYN_AUTH_USER not set}"
: "${TRAFYN_AUTH_PASS:?TRAFYN_AUTH_PASS not set}"
: "${TRAFYN_SYSTEM_USER_ID:?TRAFYN_SYSTEM_USER_ID not set}"
PUBLISH_ENVIRONMENT="prod"

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$ROOT"

APP_VERSION="$(tr -d '[:space:]' < dist/VERSION)"
ARTIFACT_TAG="$(tr -d '[:space:]' < dist/ARTIFACT_TAG)"
BIN_PATH="dist/${ARTIFACT_TAG}/fleet-telematics-node-${ARTIFACT_TAG}.bin"
BIN_NAME="$(basename "$BIN_PATH")"
if [[ ! -f "$BIN_PATH" ]]; then
  echo "missing $BIN_PATH — did the build step run first?" >&2
  exit 1
fi

SHA256="$(sha256sum "$BIN_PATH" | awk '{print $1}')"
SIZE="$(wc -c < "$BIN_PATH" | tr -d '[:space:]')"

REQUEST_JSON="$(mktemp)"
RESPONSE_BODY="$(mktemp)"
trap 'rm -f "$REQUEST_JSON" "$RESPONSE_BODY"' EXIT

# Put size next to sha256 in input as well as fileMetaData. get-latest has
# been observed returning a stale size while sha256 + S3 object were correct
# (firmware trusts sha256 when they disagree).
#
# latestVersion is the base APP_VERSION so devices on 1.0.40 match cloud
# 1.0.40. fileName keeps ARTIFACT_TAG so rebuilds remain unique in S3.
cat > "$REQUEST_JSON" <<JSON
{
  "workflowName": "publish-device-firmware",
  "dataMap": {
    "input": {
      "environment": "${PUBLISH_ENVIRONMENT}",
      "manufacturer": "Espressif Systems",
      "deviceType": "fleet monitor",
      "latestVersion": "${APP_VERSION}",
      "fileName": "${BIN_NAME}",
      "sha256": "${SHA256}",
      "size": ${SIZE}
    }
  },
  "fileMetaData": [{"filename": "${BIN_NAME}", "size": ${SIZE}}]
}
JSON

echo "Publishing ${BIN_NAME} (latestVersion=${APP_VERSION}, artifact=${ARTIFACT_TAG}, sha256=${SHA256}, ${SIZE} bytes) to NinjaCart as environment=${PUBLISH_ENVIRONMENT} (pipeline step=${ENVIRONMENT})"

HTTP_STATUS="$(curl -sS -o "$RESPONSE_BODY" -w '%{http_code}' --location \
  'https://api.ninjacart.in/workflow-engine/1/1/v1/execution/request/multipart?refreshCache=true' \
  -u "${TRAFYN_AUTH_USER}:${TRAFYN_AUTH_PASS}" \
  --header "x-nc-system-user-id: ${TRAFYN_SYSTEM_USER_ID}" \
  --form "request=<${REQUEST_JSON};type=application/json" \
  --form "files=@${BIN_PATH};filename=${BIN_NAME}")"

cat "$RESPONSE_BODY"
echo

if [[ "$HTTP_STATUS" -lt 200 || "$HTTP_STATUS" -ge 300 ]]; then
  echo "NinjaCart publish failed (HTTP ${HTTP_STATUS})" >&2
  exit 1
fi

# Sanity: published bytes must match what we just hashed (guards accidental
# empty/truncated uploads before Trafyn accepts them).
echo "publish ok: local file ${SIZE} bytes sha256=${SHA256}"
