#!/usr/bin/env bash
# Build firmware_v2/master once for a given label, then package flashable
# artifacts into dist/.
#
# App / OTA version (esp_app_desc_t.version + Trafyn latestVersion):
#   exactly the base string in firmware_v2/master/VERSION (e.g. "1.0.40").
#   CI does NOT bake -<label>.<N> into the app — that caused get-latest to
#   keep offering 1.0.40-dev.42 to devices still on plain 1.0.40.
#
# Artifact tag (dist/ folder + bin filenames only, for uniqueness):
#   <base>-<label>.<BITBUCKET_BUILD_NUMBER>
#   e.g. VERSION="1.0.40" + label=dev + build #42 -> "1.0.40-dev.42"
#
# BITBUCKET_BUILD_NUMBER increments on every pipeline run in this repo, so
# artifact names stay unique even when VERSION is unchanged.
#
# Called with label=dev for the independent dev build, and label=rel for
# the staging/prod release-candidate build — staging and prod deploy the
# exact same compiled dist/ output from that one "rel" build rather than
# each compiling their own (see bitbucket-pipelines.yml).
#
# Usage: build_firmware.sh <label>   (label: dev | rel)
set -euo pipefail

ENV_NAME="${1:?usage: build_firmware.sh <env>}"
BUILD_NUM="${BITBUCKET_BUILD_NUMBER:?BITBUCKET_BUILD_NUMBER not set}"

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
APP_DIR="${ROOT}/firmware_v2/master"
VERSION_FILE="${APP_DIR}/VERSION"

cd "$APP_DIR"

# Strip any accidental prior CI stamp so PROJECT_VER stays the product base.
BASE_VERSION="$(cut -d'-' -f1 "$VERSION_FILE" | tr -d '[:space:]')"
ARTIFACT_TAG="${BASE_VERSION}-${ENV_NAME}.${BUILD_NUM}"
echo "Building app version ${BASE_VERSION} (artifact ${ARTIFACT_TAG}) for ${ENV_NAME} in ${APP_DIR}"

# Ensure the file CMake reads is the base version only (never committed stamp).
echo "$BASE_VERSION" > "$VERSION_FILE"

# Pulls cmake/ninja/esptool (already in the espressif/idf image) onto
# PATH — needed because Bitbucket Pipelines runs step scripts directly,
# bypassing the image's entrypoint that would normally do this.
if [[ -n "${IDF_PATH:-}" && -f "${IDF_PATH}/export.sh" ]]; then
  # shellcheck disable=SC1091
  . "${IDF_PATH}/export.sh"
fi

idf.py set-target esp32c6
idf.py build

# idf.py merge-bin isn't a real subcommand on IDF v5.2.3 (it's passed
# through to CMake as an unknown target and accepts no options at all —
# confirmed via `idf.py merge-bin --help`), so call esptool's merge_bin
# directly instead. Offsets/flash args below match exactly what idf.py
# build itself prints as the "write_flash" command for this project.
python -m esptool --chip esp32c6 merge_bin \
  --flash_mode dio --flash_size 4MB --flash_freq 80m \
  -o build/fleet-telematics-node-merged.bin \
  0x0 build/bootloader/bootloader.bin \
  0x8000 build/partition_table/partition-table.bin \
  0xf000 build/ota_data_initial.bin \
  0x20000 build/fleet_v2_master.bin

DIST="${ROOT}/dist/${ARTIFACT_TAG}"
mkdir -p "$DIST"
# Publish step runs in another container and only sees dist/:
#   VERSION      -> Trafyn latestVersion / device fw string (base)
#   ARTIFACT_TAG -> folder + bin name (unique per pipeline run)
echo "$BASE_VERSION" > "${ROOT}/dist/VERSION"
echo "$ARTIFACT_TAG" > "${ROOT}/dist/ARTIFACT_TAG"
cp build/fleet_v2_master.bin "$DIST/fleet-telematics-node-${ARTIFACT_TAG}.bin"
cp build/fleet-telematics-node-merged.bin "$DIST/fleet-telematics-node-${ARTIFACT_TAG}-merged.bin"
cp build/bootloader/bootloader.bin "$DIST/bootloader-${ARTIFACT_TAG}.bin"
cp build/partition_table/partition-table.bin "$DIST/partition-table-${ARTIFACT_TAG}.bin"
( cd "$DIST" && sha256sum ./*.bin > SHA256SUMS )

echo "app=${BASE_VERSION} artifact=${ARTIFACT_TAG}"
