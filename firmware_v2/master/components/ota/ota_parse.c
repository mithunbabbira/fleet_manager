#include "ota_parse.h"

#include "cJSON.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

/** @brief True if exactly 64 hex chars. */
static bool sha256_valid(const char *s)
{
    if (!s) {
        return false;
    }
    if (strlen(s) != 64) {
        return false;
    }
    for (int i = 0; i < 64; ++i) {
        if (!isxdigit((unsigned char)s[i])) {
            return false;
        }
    }
    return true;
}

/** @brief Mark FAIL with truncated message. */
static void set_fail(ota_check_result_t *out, const char *msg)
{
    out->kind = OTA_CHECK_FAIL;
    strncpy(out->error, msg, sizeof(out->error) - 1);
    out->error[sizeof(out->error) - 1] = '\0';
}

typedef struct {
    int major;
    int minor;
    int patch;
    int build;     /* trailing N after last '.' when a '-channel.N' suffix exists */
    bool has_build;
} ota_ver_parts_t;

/**
 * @brief Parse "X.Y.Z" or "X.Y.Z-channel.N" into numeric parts.
 * @note Non-matching strings yield zeros; caller still gets a deterministic compare.
 */
static void ota_parse_version_parts(const char *s, ota_ver_parts_t *out)
{
    memset(out, 0, sizeof(*out));
    if (s == NULL || s[0] == '\0') {
        return;
    }
    char *end = NULL;
    out->major = (int)strtol(s, &end, 10);
    if (end == NULL || *end != '.') {
        return;
    }
    out->minor = (int)strtol(end + 1, &end, 10);
    if (end == NULL || *end != '.') {
        return;
    }
    out->patch = (int)strtol(end + 1, &end, 10);
    if (end != NULL && *end == '-') {
        const char *dot = strrchr(end, '.');
        if (dot != NULL && isdigit((unsigned char)dot[1])) {
            out->build = (int)strtol(dot + 1, NULL, 10);
            out->has_build = true;
        }
    }
}

/**
 * @brief True if @p latest is strictly newer than @p current (blocks downgrades).
 *
 * Order: major → minor → patch → optional -channel.N build.
 * Same X.Y.Z with latest carrying a CI/build suffix and current plain → newer
 * (republish of that base). Same X.Y.Z with current carrying a suffix and
 * latest plain → not newer.
 */
static bool ota_version_is_newer(const char *latest, const char *current)
{
    if (latest == NULL || current == NULL) {
        return false;
    }
    if (strcmp(latest, current) == 0) {
        return false;
    }

    ota_ver_parts_t L;
    ota_ver_parts_t C;
    ota_parse_version_parts(latest, &L);
    ota_parse_version_parts(current, &C);

    if (L.major != C.major) {
        return L.major > C.major;
    }
    if (L.minor != C.minor) {
        return L.minor > C.minor;
    }
    if (L.patch != C.patch) {
        return L.patch > C.patch;
    }

    if (L.has_build && C.has_build) {
        return L.build > C.build;
    }
    if (L.has_build && !C.has_build) {
        return true;
    }
    return false;
}

/**
 * @brief Parse Trafyn check JSON → UPDATE / NO_UPDATE / FAIL.
 * @param current_version Full, unmodified running app version; must be
 *        non-NULL (else UB on strcmp).
 * @note UPDATE needs updateAvailable, latest strictly newer than current,
 *       URL, 64-hex sha256, size>0. Downgrades (e.g. cloud 1.0.41 while
 *       device runs 1.0.42) are NO_UPDATE.
 */
int ota_parse_check_json(const char *json, const char *current_version,
                            ota_check_result_t *out)
{
    if (!json || !out) {
        return -1;
    }

    memset(out, 0, sizeof(*out));

    cJSON *root = cJSON_Parse(json);
    if (!root) {
        const char *start = strchr(json, '{');
        if (start) {
            root = cJSON_Parse(start);
        }
    }
    if (!root) {
        set_fail(out, "parse_error");
        return 0;
    }

    cJSON *success = cJSON_GetObjectItem(root, "success");
    if (!cJSON_IsTrue(success)) {
        cJSON *err = cJSON_GetObjectItem(root, "errorMessage");
        if (cJSON_IsString(err) && err->valuestring) {
            set_fail(out, err->valuestring);
        } else {
            set_fail(out, "success_false");
        }
        cJSON_Delete(root);
        return 0;
    }

    cJSON *data = cJSON_GetObjectItem(root, "data");
    if (!cJSON_IsObject(data)) {
        set_fail(out, "missing_data");
        cJSON_Delete(root);
        return 0;
    }

    cJSON *update_avail = cJSON_GetObjectItem(data, "updateAvailable");
    cJSON *latest = cJSON_GetObjectItem(data, "latestVersion");
    cJSON *url = cJSON_GetObjectItem(data, "presignedUrl");
    cJSON *sha = cJSON_GetObjectItem(data, "sha256");
    cJSON *size_item = cJSON_GetObjectItem(data, "size");

    bool update_available = cJSON_IsTrue(update_avail);
    const char *latest_version = cJSON_IsString(latest) ? latest->valuestring : "";
    const char *presigned_url = cJSON_IsString(url) ? url->valuestring : "";
    const char *sha256 = cJSON_IsString(sha) ? sha->valuestring : NULL;
    size_t size = 0;
    if (cJSON_IsNumber(size_item) && size_item->valuedouble > 0) {
        size = (size_t)size_item->valuedouble;
    }

    out->update_available = update_available;

    if (!update_available || !ota_version_is_newer(latest_version, current_version) ||
        presigned_url[0] == '\0') {
        out->kind = OTA_CHECK_NO_UPDATE;
        strncpy(out->latest_version, latest_version, sizeof(out->latest_version) - 1);
        out->latest_version[sizeof(out->latest_version) - 1] = '\0';
        cJSON_Delete(root);
        return 0;
    }

    if (!sha256_valid(sha256) || size <= 0) {
        set_fail(out, "missing_sha_size");
        cJSON_Delete(root);
        return 0;
    }

    out->kind = OTA_CHECK_UPDATE;
    strncpy(out->latest_version, latest_version, sizeof(out->latest_version) - 1);
    out->latest_version[sizeof(out->latest_version) - 1] = '\0';
    strncpy(out->presigned_url, presigned_url, sizeof(out->presigned_url) - 1);
    out->presigned_url[sizeof(out->presigned_url) - 1] = '\0';
    strncpy(out->sha256, sha256, sizeof(out->sha256) - 1);
    out->sha256[sizeof(out->sha256) - 1] = '\0';
    out->size = size;

    cJSON_Delete(root);
    return 0;
}
