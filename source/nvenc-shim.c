// nvenc-shim: a stand-in for the NVIDIA encoder library (nvEncodeAPI64.dll)
// that lets an application built against the old NVENC API (SDK 8.0) run on
// drivers that no longer accept the retired preset GUIDs.
//
// For every client that loads it, the shim
//   * forwards NvEncodeAPICreateInstance and NvEncodeAPIGetMaxSupportedVersion
//     to the real library in the Windows system directory,
//   * replaces the table entry nvEncGetEncodePresetConfig by a hook that
//     translates the retired preset GUID (HQ, HP, LL, ...) into a current one
//     (P1..P7) and asks the driver through nvEncGetEncodePresetConfigEx, the
//     only form this driver accepts,
//   * names no preset in nvEncInitializeEncoder. The driver refuses a current
//     preset there without a tuning info, which SDK 8.0 structures cannot
//     carry. This is a compatibility workaround for this engine, not the
//     general migration: NVIDIA recommends naming the preset even with a
//     copied configuration, because it also sets hardware parameters the API
//     does not expose,
//   * switches off the lookahead that the current presets bring with them,
//     because a client written for the retired presets cannot keep that many
//     pictures in flight (see remove_lookahead),
//   * optionally replaces rate control per codec (nvenc-shim.ini), for
//     example constant QP for HEVC,
//   * writes a short log of every encoder session.
// The hooks go into a client's table only when the driver supplied every
// function they call; otherwise the client's table is left exactly as the
// driver filled it (see install_hooks).
// The client's structures are used exactly as the SDK 8.0 header defines them.

#include <windows.h>
#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include "nvEncodeAPI.h"

#define SHIM_VERSION "1.1"

/* Additions of SDK 10.0 and later, checked against the SDK 13.1 header and
   the 9.0 and 10.0 headers (the P1..P7 presets and the Ex query first appear
   in 10.0). The function table grew into the reserved2[] area of the 8.0
   table, so it has the same size in every SDK version and the newer entries
   have fixed indices. */
#define TUNING_HIGH_QUALITY      1
#define TUNING_LOW_LATENCY       2
#define TUNING_ULTRA_LOW_LATENCY 3
#define TUNING_LOSSLESS          4

typedef NVENCSTATUS (NVENCAPI* PNVENCGETENCODEPRESETCONFIGEX)(void* encoder, GUID encodeGUID, GUID presetGUID,
                                                              uint32_t tuningInfo, NV_ENC_PRESET_CONFIG* presetConfig);
typedef const char* (NVENCAPI* PNVENCGETLASTERRORSTRING)(void* encoder);

_Static_assert(sizeof(NV_ENCODE_API_FUNCTION_LIST) == 2552, "unexpected function table size");
_Static_assert(offsetof(NV_ENCODE_API_FUNCTION_LIST, nvEncGetEncodePresetConfig) == 0x58, "unexpected table layout");
_Static_assert(offsetof(NV_ENCODE_API_FUNCTION_LIST, reserved2) == 0x130, "unexpected table layout");
#define SLOT_GET_PRESET_CONFIG_EX 2   /* index inside reserved2[] */
#define SLOT_GET_LAST_ERROR_STRING 0  /* index inside reserved2[] */

/* The API versions whose function table this shim can read, newest first.
   Their NV_ENCODE_API_FUNCTION_LIST_VER is major | minor << 24 | 2 << 16 |
   0x7 << 28 in every SDK from 8.0 to 13.1 (checked in the 8.1, 9.0, 10.0,
   11.0, 12.0, 12.1 and 13.1 headers). A driver that does not know a version
   refuses it, and the next older one is asked for. */
static const unsigned char table_apis[][2] = {
    { 13, 1 }, { 13, 0 }, { 12, 2 }, { 12, 1 }, { 12, 0 }, { 11, 1 }, { 11, 0 }, { 10, 0 },
};

#define G(d1, d2, d3, a, b, c, d, e, f, g, h) { (d1), (d2), (d3), { a, b, c, d, e, f, g, h } }

/* Retired preset GUIDs (SDK 8.0). */
#define LEGACY_DEFAULT     G(0xb2dfb705, 0x4ebd, 0x4c49, 0x9b, 0x5f, 0x24, 0xa7, 0x77, 0xd3, 0xe5, 0x87)
#define LEGACY_HP          G(0x60e4c59f, 0xe846, 0x4484, 0xa5, 0x6d, 0xcd, 0x45, 0xbe, 0x9f, 0xdd, 0xf6)
#define LEGACY_HQ          G(0x34dba71d, 0xa77b, 0x4b8f, 0x9c, 0x3e, 0xb6, 0xd5, 0xda, 0x24, 0xc0, 0x12)
#define LEGACY_BD          G(0x82e3e450, 0xbdbb, 0x4e40, 0x98, 0x9c, 0x82, 0xa9, 0x0d, 0xf9, 0xef, 0x32)
#define LEGACY_LL          G(0x49df21c5, 0x6dfa, 0x4feb, 0x97, 0x87, 0x6a, 0xcc, 0x9e, 0xff, 0xb7, 0x26)
#define LEGACY_LLHQ        G(0xc5f733b9, 0xea97, 0x4cf9, 0xbe, 0xc2, 0xbf, 0x78, 0xa7, 0x4f, 0xd1, 0x05)
#define LEGACY_LLHP        G(0x67082a44, 0x4bad, 0x48fa, 0x98, 0xea, 0x93, 0x05, 0x6d, 0x15, 0x0a, 0x58)
#define LEGACY_LOSSLESS    G(0xd5bfb716, 0xc604, 0x44e7, 0x9b, 0xb8, 0xde, 0xa5, 0x51, 0x0f, 0xc3, 0xac)
#define LEGACY_LOSSLESS_HP G(0x149998e7, 0x2364, 0x411d, 0x82, 0xef, 0x17, 0x98, 0x88, 0x09, 0x34, 0x09)

/* Current preset GUIDs (SDK 10.0 and later). */
#define CURRENT_P1 G(0xfc0a8d3e, 0x45f8, 0x4cf8, 0x80, 0xc7, 0x29, 0x88, 0x71, 0x59, 0x0e, 0xbf)
#define CURRENT_P2 G(0xf581cfb8, 0x88d6, 0x4381, 0x93, 0xf0, 0xdf, 0x13, 0xf9, 0xc2, 0x7d, 0xab)
#define CURRENT_P3 G(0x36850110, 0x3a07, 0x441f, 0x94, 0xd5, 0x36, 0x70, 0x63, 0x1f, 0x91, 0xf6)
#define CURRENT_P4 G(0x90a7b826, 0xdf06, 0x4862, 0xb9, 0xd2, 0xcd, 0x6d, 0x73, 0xa0, 0x86, 0x81)
#define CURRENT_P5 G(0x21c6e6b4, 0x297a, 0x4cba, 0x99, 0x8f, 0xb6, 0xcb, 0xde, 0x72, 0xad, 0xe3)
#define CURRENT_P6 G(0x8e75c279, 0x6299, 0x4ab6, 0x83, 0x02, 0x0b, 0x21, 0x5a, 0x33, 0x5c, 0xf5)
#define CURRENT_P7 G(0x84848c12, 0x6f71, 0x4c13, 0x93, 0x1b, 0x53, 0xe2, 0x83, 0xf5, 0x79, 0x74)

static const GUID p_guids[7] = { CURRENT_P1, CURRENT_P2, CURRENT_P3, CURRENT_P4, CURRENT_P5, CURRENT_P6, CURRENT_P7 };
static const char* const p_names[7] = { "P1", "P2", "P3", "P4", "P5", "P6", "P7" };

typedef struct {
    const char* legacy_name;
    GUID legacy;
    GUID current;
    uint32_t tuning;
} Preset;

static Preset presets[] = {
    { "default",        LEGACY_DEFAULT,     CURRENT_P4, TUNING_HIGH_QUALITY },
    { "hp",             LEGACY_HP,          CURRENT_P1, TUNING_HIGH_QUALITY },
    { "hq",             LEGACY_HQ,          CURRENT_P7, TUNING_HIGH_QUALITY },
    { "bd",             LEGACY_BD,          CURRENT_P5, TUNING_HIGH_QUALITY },
    { "low_latency",    LEGACY_LL,          CURRENT_P4, TUNING_ULTRA_LOW_LATENCY },
    { "low_latency_hp", LEGACY_LLHP,        CURRENT_P1, TUNING_ULTRA_LOW_LATENCY },
    { "low_latency_hq", LEGACY_LLHQ,        CURRENT_P4, TUNING_ULTRA_LOW_LATENCY },
    { "lossless",       LEGACY_LOSSLESS,    CURRENT_P4, TUNING_LOSSLESS },
    { "lossless_hp",    LEGACY_LOSSLESS_HP, CURRENT_P1, TUNING_LOSSLESS },
};
#define PRESET_COUNT (sizeof presets / sizeof presets[0])

enum { RATE_KEEP = 0, RATE_CONSTQP, RATE_QUALITY };

typedef struct {
    int mode;
    int qp_set, quality_set;
    unsigned qp[3];        /* I, P, B */
    unsigned quality;
} RateControl;

static RateControl rate_h264, rate_h265;
static int keep_lookahead;   /* 0: the lookahead of the preset is switched off */

typedef NVENCSTATUS (NVENCAPI* PfnCreateInstance)(NV_ENCODE_API_FUNCTION_LIST* functionList);
typedef NVENCSTATUS (NVENCAPI* PfnGetMaxSupportedVersion)(uint32_t* version);

static HMODULE self_module;
static INIT_ONCE init_once = INIT_ONCE_STATIC_INIT;
static HMODULE real_module;
static PfnCreateInstance real_create_instance;
static PfnGetMaxSupportedVersion real_max_version;
static NV_ENCODE_API_FUNCTION_LIST real_table;      /* the driver's complete table */
static PNVENCGETENCODEPRESETCONFIGEX real_get_preset_config_ex;
static PNVENCGETLASTERRORSTRING real_get_last_error_string;
static int trace;           /* NVENC_SHIM_TRACE=1 logs every picture call */

/* ---------------------------------------------------------------- logging */

static HANDLE log_file = INVALID_HANDLE_VALUE;
static SRWLOCK log_lock = SRWLOCK_INIT;

static void logf(const char* format, ...)
{
    if (log_file == INVALID_HANDLE_VALUE) return;
    char text[1024];
    SYSTEMTIME now;
    GetLocalTime(&now);
    int n = snprintf(text, sizeof text, "[%02u:%02u:%02u.%03u %lu] ", now.wHour, now.wMinute, now.wSecond,
                     now.wMilliseconds, (unsigned long)GetCurrentProcessId());
    va_list args;
    va_start(args, format);
    int k = vsnprintf(text + n, sizeof text - n, format, args);
    va_end(args);
    int end = (k > 0) ? n + k : n;
    if (end >= (int)sizeof text) end = (int)sizeof text - 1;
    text[end] = 0;
    if (end + 1 < (int)sizeof text && text[end - 1] != '\n') {
        text[end] = '\n';
        text[end + 1] = 0;
        end++;
    }
    AcquireSRWLockExclusive(&log_lock);
    DWORD written;
    WriteFile(log_file, text, (DWORD)end, &written, NULL);
    FlushFileBuffers(log_file);
    ReleaseSRWLockExclusive(&log_lock);
}

static const char* narrow(const wchar_t* wide)
{
    static char text[2][MAX_PATH];
    static unsigned slot;
    char* out = text[slot++ & 1];
    WideCharToMultiByte(CP_UTF8, 0, wide, -1, out, MAX_PATH, NULL, NULL);
    return out;
}

/* NVENC_SHIM_LOG=<file> chooses the log; the default sits in the user's own
   profile, because the program folder is usually not writable. */
static void open_log(void)
{
    char path[MAX_PATH];
    DWORD n = GetEnvironmentVariableA("NVENC_SHIM_LOG", path, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) {
        char base[MAX_PATH];
        DWORD m = GetEnvironmentVariableA("LOCALAPPDATA", base, MAX_PATH);
        if (m == 0 || m >= MAX_PATH - 40) return;
        memcpy(base + m, "\\Insta360Stitcher", 18);
        CreateDirectoryA(base, NULL);
        snprintf(path, MAX_PATH, "%s\\nvenc-shim.log", base);
    }
    log_file = CreateFileA(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    /* A log that grew past 4 MiB is kept once as .old, then the log starts over. */
    LARGE_INTEGER size;
    if (log_file != INVALID_HANDLE_VALUE && GetFileSizeEx(log_file, &size) && size.QuadPart > 4 << 20) {
        char old[MAX_PATH];
        CloseHandle(log_file);
        snprintf(old, sizeof old, "%s.old", path);
        MoveFileExA(path, old, MOVEFILE_REPLACE_EXISTING);
        log_file = CreateFileA(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    }
    SYSTEMTIME now;
    GetLocalTime(&now);
    logf("---- %04u-%02u-%02u %02u:%02u:%02u, shim %s ----", now.wYear, now.wMonth, now.wDay, now.wHour,
         now.wMinute, now.wSecond, SHIM_VERSION);
}

/* ---------------------------------------------------------------- helpers */

static const char* status_name(NVENCSTATUS status)
{
    switch (status) {
    case NV_ENC_SUCCESS: return "SUCCESS";
    case NV_ENC_ERR_NO_ENCODE_DEVICE: return "NO_ENCODE_DEVICE";
    case NV_ENC_ERR_UNSUPPORTED_DEVICE: return "UNSUPPORTED_DEVICE";
    case NV_ENC_ERR_INVALID_ENCODERDEVICE: return "INVALID_ENCODERDEVICE";
    case NV_ENC_ERR_INVALID_DEVICE: return "INVALID_DEVICE";
    case NV_ENC_ERR_DEVICE_NOT_EXIST: return "DEVICE_NOT_EXIST";
    case NV_ENC_ERR_INVALID_PTR: return "INVALID_PTR";
    case NV_ENC_ERR_INVALID_EVENT: return "INVALID_EVENT";
    case NV_ENC_ERR_INVALID_PARAM: return "INVALID_PARAM";
    case NV_ENC_ERR_INVALID_CALL: return "INVALID_CALL";
    case NV_ENC_ERR_OUT_OF_MEMORY: return "OUT_OF_MEMORY";
    case NV_ENC_ERR_ENCODER_NOT_INITIALIZED: return "ENCODER_NOT_INITIALIZED";
    case NV_ENC_ERR_UNSUPPORTED_PARAM: return "UNSUPPORTED_PARAM";
    case NV_ENC_ERR_LOCK_BUSY: return "LOCK_BUSY";
    case NV_ENC_ERR_NOT_ENOUGH_BUFFER: return "NOT_ENOUGH_BUFFER";
    case NV_ENC_ERR_INVALID_VERSION: return "INVALID_VERSION";
    case NV_ENC_ERR_MAP_FAILED: return "MAP_FAILED";
    case NV_ENC_ERR_NEED_MORE_INPUT: return "NEED_MORE_INPUT";
    case NV_ENC_ERR_ENCODER_BUSY: return "ENCODER_BUSY";
    case NV_ENC_ERR_EVENT_NOT_REGISTERD: return "EVENT_NOT_REGISTERD";
    case NV_ENC_ERR_GENERIC: return "GENERIC";
    case NV_ENC_ERR_INCOMPATIBLE_CLIENT_KEY: return "INCOMPATIBLE_CLIENT_KEY";
    case NV_ENC_ERR_UNIMPLEMENTED: return "UNIMPLEMENTED";
    case NV_ENC_ERR_RESOURCE_REGISTER_FAILED: return "RESOURCE_REGISTER_FAILED";
    case NV_ENC_ERR_RESOURCE_NOT_REGISTERED: return "RESOURCE_NOT_REGISTERED";
    case NV_ENC_ERR_RESOURCE_NOT_MAPPED: return "RESOURCE_NOT_MAPPED";
    default: return "OTHER";
    }
}

static int guid_equal(const GUID* a, const GUID* b)
{
    return memcmp(a, b, sizeof *a) == 0;
}

/* Number of a current preset GUID, or -1. */
static int current_number(const GUID* guid)
{
    for (int i = 0; i < 7; i++)
        if (guid_equal(guid, &p_guids[i])) return i;
    return -1;
}

static const char* preset_name(const GUID* guid)
{
    int number = current_number(guid);
    return number >= 0 ? p_names[number] : "?";
}

static const Preset* find_legacy(const GUID* guid)
{
    for (size_t i = 0; i < PRESET_COUNT; i++)
        if (guid_equal(guid, &presets[i].legacy)) return &presets[i];
    return NULL;
}

static const char* tuning_name(uint32_t tuning)
{
    switch (tuning) {
    case TUNING_HIGH_QUALITY: return "high quality";
    case TUNING_LOW_LATENCY: return "low latency";
    case TUNING_ULTRA_LOW_LATENCY: return "ultra low latency";
    case TUNING_LOSSLESS: return "lossless";
    default: return "undefined";
    }
}

static char* trim(char* text)
{
    while (*text == ' ' || *text == '\t') text++;
    size_t n = strlen(text);
    while (n > 0 && (text[n - 1] == ' ' || text[n - 1] == '\t' || text[n - 1] == '\r' || text[n - 1] == '\n'))
        text[--n] = 0;
    return text;
}

static const char* codec_name(const GUID* encode_guid)
{
    if (guid_equal(encode_guid, &NV_ENC_CODEC_H264_GUID)) return "H.264";
    if (guid_equal(encode_guid, &NV_ENC_CODEC_HEVC_GUID)) return "HEVC";
    return "unknown";
}

/* ------------------------------------------------------------------ config */

/* nvenc-shim.ini next to this file, or the file named by NVENC_SHIM_INI:
       [presets]
       ; retired preset = current preset, tuning (hq | ll | ull | lossless)
       hq = P7, hq
       [h264], [h265]
       rc = constqp        ; constqp or quality
       qp = 10             ; quantizer for I, P, B; "10, 12, 14" sets them apart
                           ; 0..51 for H.264, 0..63 for H.265; whole numbers only
       quality = 18        ; target quality for rc = quality, 0..51
       A setting that is not a whole number inside these limits is ignored
       with a log line; the application's own rate control is then kept.
       [shim]
       lookahead = off     ; off (default) or keep, see remove_lookahead()
*/
static void parse_preset_line(const char* key, char* value)
{
    const GUID* target = NULL;
    uint32_t tuning = 0;
    for (char* token = strtok(value, " \t,"); token; token = strtok(NULL, " \t,")) {
        for (int i = 0; i < 7 && !target; i++)
            if (!strcmp(token, p_names[i])) target = &p_guids[i];
        if (!strcmp(token, "hq")) tuning = TUNING_HIGH_QUALITY;
        else if (!strcmp(token, "ll")) tuning = TUNING_LOW_LATENCY;
        else if (!strcmp(token, "ull")) tuning = TUNING_ULTRA_LOW_LATENCY;
        else if (!strcmp(token, "lossless")) tuning = TUNING_LOSSLESS;
    }
    int found = 0;
    for (size_t i = 0; i < PRESET_COUNT; i++) {
        if (strcmp(key, presets[i].legacy_name)) continue;
        found = 1;
        if (!target && !tuning) continue;
        if (target) presets[i].current = *target;
        if (tuning) presets[i].tuning = tuning;
        logf("config: preset %s -> %s, %s", key, preset_name(&presets[i].current), tuning_name(presets[i].tuning));
    }
    if (!found) logf("config: unknown preset '%s' ignored", key);
    else if (!target && !tuning) logf("config: nothing usable in '%s', preset left unchanged", key);
}

/* One unsigned decimal number that fills the whole token. A sign, a letter,
   trailing junk or a value beyond the range of the type is refused, so the
   caller can reject the setting instead of silently using 0 or a prefix. */
static int parse_number(const char* text, unsigned* value)
{
    if (!text[0]) return 0;
    unsigned long number = 0;
    for (const char* p = text; *p; p++) {
        if (*p < '0' || *p > '9') return 0;
        unsigned digit = (unsigned)(*p - '0');
        if (number > (ULONG_MAX - digit) / 10) return 0;
        number = number * 10 + digit;
    }
    *value = (unsigned)number;
    return 1;
}

static void parse_rate_line(const char* key, char* value, RateControl* rc)
{
    if (!strcmp(key, "rc")) {
        if (!strcmp(value, "constqp")) rc->mode = RATE_CONSTQP;
        else if (!strcmp(value, "quality")) rc->mode = RATE_QUALITY;
        else {
            rc->mode = RATE_KEEP;
            logf("config: unknown rate control '%s', the application's setting is kept", value);
        }
    } else if (!strcmp(key, "qp")) {
        /* One to three whole numbers (I, P, B). A malformed number or a fourth
           component refuses the whole line; nothing of it is applied, so a
           typo cannot turn into quantizer 0. */
        unsigned values[3] = { 0, 0, 0 };
        int count = 0;
        const char* refused = NULL;
        const char* reason = NULL;
        for (char* token = strtok(value, " \t,"); token; token = strtok(NULL, " \t,")) {
            if (count == 3) {
                refused = token;
                reason = "a fourth component";
                break;
            }
            if (!parse_number(token, &values[count])) {
                refused = token;
                reason = "not a whole number";
                break;
            }
            count++;
        }
        if (reason) {
            logf("config: qp value '%.40s' is %s, the line is ignored and an earlier qp stays", refused, reason);
        } else if (count == 0) {
            logf("config: qp without a number, the line is ignored");
        } else {
            for (int i = 0; i < 3; i++) rc->qp[i] = values[i < count ? i : count - 1];
            rc->qp_set = 1;
        }
    } else if (!strcmp(key, "quality")) {
        unsigned number;
        if (parse_number(value, &number)) {
            rc->quality = number;
            rc->quality_set = 1;
        } else {
            logf("config: quality value '%.40s' is not a whole number, the line is ignored and an earlier quality stays",
                 value);
        }
    }
}

/* qp_max is the largest quantizer the codec defines: 51 for H.264, whose
   encoder works with 8-bit samples only; 63 for HEVC, where the range extends
   with the sample depth (10-bit reaches 63). */
static void finish_rate_setting(RateControl* rc, const char* codec, unsigned qp_max)
{
    if (rc->mode == RATE_KEEP) return;
    if (rc->mode == RATE_CONSTQP && (!rc->qp_set || rc->qp[0] > qp_max || rc->qp[1] > qp_max || rc->qp[2] > qp_max)) {
        rc->mode = RATE_KEEP;
        logf("config: %s constant QP needs qp = 0..%u, the application's setting is kept", codec, qp_max);
    } else if (rc->mode == RATE_QUALITY && (!rc->quality_set || rc->quality > 51)) {
        rc->mode = RATE_KEEP;
        logf("config: %s constant quality needs quality = 0..51, the application's setting is kept", codec);
    } else if (rc->mode == RATE_CONSTQP) {
        logf("config: %s always encoded with quantizer I %u, P %u, B %u", codec, rc->qp[0], rc->qp[1], rc->qp[2]);
    } else {
        logf("config: %s always encoded at target quality %u", codec, rc->quality);
    }
}

static void parse_shim_line(const char* key, char* value)
{
    if (strcmp(key, "lookahead")) {
        logf("config: unknown shim setting '%s' ignored", key);
    } else if (!strcmp(value, "off")) {
        keep_lookahead = 0;
    } else if (!strcmp(value, "keep")) {
        keep_lookahead = 1;
    } else {
        logf("config: unknown lookahead value '%s', kept off", value);
    }
}

static void load_ini(void)
{
    wchar_t wpath[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"NVENC_SHIM_INI", wpath, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) {
        n = GetModuleFileNameW(self_module, wpath, MAX_PATH);
        if (n == 0 || n >= MAX_PATH) return;
        wchar_t* slash = wcsrchr(wpath, L'\\');
        if (!slash) return;
        wcscpy(slash + 1, L"nvenc-shim.ini");
    }
    HANDLE file = CreateFileW(wpath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        logf("config: %s not found, defaults and the application's own rate control are used", narrow(wpath));
        return;
    }
    static char text[16384];
    DWORD got = 0;
    ReadFile(file, text, sizeof text - 1, &got, NULL);
    CloseHandle(file);
    text[got] = 0;
    logf("config: reading %s", narrow(wpath));

    char section[32] = "";
    char* line = text;
    while (line && *line) {
        char* next = strchr(line, '\n');
        if (next) *next++ = 0;
        char* comment = strpbrk(line, ";#");
        if (comment) *comment = 0;
        char* s = trim(line);
        if (*s == '[') {
            char* close = strchr(s, ']');
            if (close) {
                *close = 0;
                snprintf(section, sizeof section, "%s", trim(s + 1));
            }
        } else if (*s) {
            char* equal = strchr(s, '=');
            if (equal) {
                *equal = 0;
                char* key = trim(s);
                char* value = trim(equal + 1);
                if (!strcmp(section, "presets")) parse_preset_line(key, value);
                else if (!strcmp(section, "h264")) parse_rate_line(key, value, &rate_h264);
                else if (!strcmp(section, "h265")) parse_rate_line(key, value, &rate_h265);
                else if (!strcmp(section, "shim")) parse_shim_line(key, value);
                else if (*section) logf("config: section '%s' ignored", section);
            } else {
                logf("config: line without a setting ignored: '%.60s'", s);
            }
        }
        line = next;
    }
    finish_rate_setting(&rate_h264, "H.264", 51);
    finish_rate_setting(&rate_h265, "HEVC", 63);
}

/* ------------------------------------------------------------------- setup */

static BOOL CALLBACK shim_init(PINIT_ONCE once, PVOID parameter, PVOID* context)
{
    (void)once;
    (void)parameter;
    (void)context;
    open_log();
    char value[4];
    trace = GetEnvironmentVariableA("NVENC_SHIM_TRACE", value, sizeof value) == 1 && value[0] == '1';

    wchar_t wpath[MAX_PATH];
    static const wchar_t name[] = L"\\nvEncodeAPI64.dll";
    UINT n = GetSystemDirectoryW(wpath, MAX_PATH - 20);
    if (n == 0 || n > MAX_PATH - 20) {
        logf("cannot determine the Windows directory (%lu), nothing is forwarded", GetLastError());
        return TRUE;
    }
    memcpy(wpath + n, name, sizeof name);
    real_module = LoadLibraryW(wpath);
    if (!real_module) {
        logf("cannot load %s (%lu), nothing is forwarded", narrow(wpath), GetLastError());
        return TRUE;
    }
    real_create_instance = (PfnCreateInstance)(void*)GetProcAddress(real_module, "NvEncodeAPICreateInstance");
    real_max_version = (PfnGetMaxSupportedVersion)(void*)GetProcAddress(real_module, "NvEncodeAPIGetMaxSupportedVersion");
    if (!real_create_instance) {
        logf("%s has no NvEncodeAPICreateInstance, nothing is forwarded", narrow(wpath));
        return TRUE;
    }

    /* The driver's function table for the newest API this shim was checked
       against, 13.1, or for the newest one the driver offers when that is
       older. The maximum arrives as major version shifted left by four bits.
       Every request starts from an empty table, so a refusal leaves nothing
       behind that a hook could call. nvEncGetEncodePresetConfigEx and the
       P1..P7 presets exist from API 10.0; for an older driver there is nothing
       to request and every client table is passed through unchanged. */
    char offered[24] = "not reported";
    unsigned newest = 0xffff;
    uint32_t maximum = 0;
    if (real_max_version && real_max_version(&maximum) == NV_ENC_SUCCESS) {
        newest = ((maximum >> 4) & 0xff) << 4 | (maximum & 0xf);
        snprintf(offered, sizeof offered, "%u.%u", (maximum >> 4) & 0xff, maximum & 0xf);
    }
    unsigned major = 0, minor = 0;
    int attempts = 0;
    NVENCSTATUS status = NV_ENC_ERR_GENERIC;
    for (size_t i = 0; i < sizeof table_apis / sizeof table_apis[0]; i++) {
        major = table_apis[i][0];
        minor = table_apis[i][1];
        if ((major << 4 | minor) > newest) continue;
        memset(&real_table, 0, sizeof real_table);
        real_table.version = major | (minor << 24) | (2u << 16) | (0x7u << 28);
        status = real_create_instance(&real_table);
        attempts++;
        if (status == NV_ENC_SUCCESS) break;
    }
    int obtained = attempts > 0 && status == NV_ENC_SUCCESS;
    if (obtained) {
        real_get_preset_config_ex = (PNVENCGETENCODEPRESETCONFIGEX)real_table.reserved2[SLOT_GET_PRESET_CONFIG_EX];
        real_get_last_error_string = (PNVENCGETLASTERRORSTRING)real_table.reserved2[SLOT_GET_LAST_ERROR_STRING];
    }
    if (!obtained) {
        logf("real library %s, driver API up to %s: %s, every client table is passed through unchanged", narrow(wpath),
             offered, attempts ? "no function table request was accepted" :
                                 "no function table with nvEncGetEncodePresetConfigEx, it needs API 10.0");
    } else if (!real_get_preset_config_ex) {
        logf("real library %s, driver API up to %s, function table %u.%u: %d %s; nvEncGetEncodePresetConfigEx missing, "
             "every client table is passed through unchanged", narrow(wpath), offered, major, minor, status,
             status_name(status));
    } else {
        logf("real library %s, driver API up to %s, function table %u.%u%s: %d %s; nvEncGetEncodePresetConfigEx available",
             narrow(wpath), offered, major, minor, attempts > 1 ? " (newest version the driver accepted)" : "", status,
             status_name(status));
    }
    load_ini();
    return TRUE;
}

/* ---------------------------------------------------------------- sessions */

typedef struct {
    void* encoder;
    const char* codec;
    char preset[16];
    unsigned accepted, delivered, held, failed, lock_failures;
    unsigned pictures[6];       /* P, B, I, IDR, BI, skipped */
    unsigned qp_low, qp_high, qp_frames;
    unsigned long long qp_sum, bytes;
} Session;

static Session sessions[16];
static SRWLOCK sessions_lock = SRWLOCK_INIT;

/* Returns the session of an encoder handle with the lock held, or NULL. */
static Session* lock_session(void* encoder)
{
    if (!encoder) return NULL;
    AcquireSRWLockExclusive(&sessions_lock);
    for (size_t i = 0; i < sizeof sessions / sizeof sessions[0]; i++) {
        if (sessions[i].encoder == encoder) return &sessions[i];
    }
    ReleaseSRWLockExclusive(&sessions_lock);
    return NULL;
}

static void unlock_session(Session* session)
{
    if (session) ReleaseSRWLockExclusive(&sessions_lock);
}

static Session* session_open(void* encoder)
{
    Session* result = NULL;
    AcquireSRWLockExclusive(&sessions_lock);
    for (size_t i = 0; i < sizeof sessions / sizeof sessions[0] && !result; i++) {
        if (sessions[i].encoder == encoder && encoder) result = &sessions[i];
    }
    for (size_t i = 0; i < sizeof sessions / sizeof sessions[0] && !result; i++) {
        if (!sessions[i].encoder) {
            memset(&sessions[i], 0, sizeof sessions[i]);
            sessions[i].encoder = encoder;
            result = &sessions[i];
        }
    }
    ReleaseSRWLockExclusive(&sessions_lock);
    return result;
}

static void session_close(Session* session)
{
    if (!session) return;
    AcquireSRWLockExclusive(&sessions_lock);
    session->encoder = NULL;
    ReleaseSRWLockExclusive(&sessions_lock);
}

/* ------------------------------------------------------------------- hooks */

static const char* profile_name(const GUID* profile, int hevc)
{
    if (guid_equal(profile, &NV_ENC_CODEC_PROFILE_AUTOSELECT_GUID)) return "auto";
    if (hevc) {
        if (guid_equal(profile, &NV_ENC_HEVC_PROFILE_MAIN_GUID)) return "main";
        if (guid_equal(profile, &NV_ENC_HEVC_PROFILE_MAIN10_GUID)) return "main 10";
        if (guid_equal(profile, &NV_ENC_HEVC_PROFILE_FREXT_GUID)) return "frext";
    } else {
        if (guid_equal(profile, &NV_ENC_H264_PROFILE_BASELINE_GUID)) return "baseline";
        if (guid_equal(profile, &NV_ENC_H264_PROFILE_MAIN_GUID)) return "main";
        if (guid_equal(profile, &NV_ENC_H264_PROFILE_HIGH_GUID)) return "high";
        if (guid_equal(profile, &NV_ENC_H264_PROFILE_HIGH_444_GUID)) return "high 4:4:4";
    }
    return "other";
}

/* Logs the driver's own explanation of a failed call, when it offers one. */
static void log_driver_explanation(void* encoder)
{
    if (!real_get_last_error_string) return;
    const char* detail = real_get_last_error_string(encoder);
    logf("    driver's explanation: %s", detail && detail[0] ? detail : "none given");
}

static const char* device_name(uint32_t device_type)
{
    switch (device_type) {
    case NV_ENC_DEVICE_TYPE_DIRECTX: return "DirectX";
    case NV_ENC_DEVICE_TYPE_CUDA: return "CUDA";
    case NV_ENC_DEVICE_TYPE_OPENGL: return "OpenGL";
    default: return "unknown";
    }
}

/* Only called for clients that use the SDK 8.0 or 8.1 structure layout. */
static void describe_encoder(const NV_ENC_INITIALIZE_PARAMS* params, const char* rate_note)
{
    const NV_ENC_CONFIG* config = params->encodeConfig;
    const NV_ENC_RC_PARAMS* rc = &config->rcParams;
    int hevc = guid_equal(&params->encodeGUID, &NV_ENC_CODEC_HEVC_GUID);
    const char* preset = current_number(&params->presetGUID) >= 0 ? preset_name(&params->presetGUID) :
                         "none (already taken from the preset query)";
    logf("    %ux%u (maximum %ux%u), %u/%u fps, preset %s, profile %s, gop %u, frameIntervalP %d", params->encodeWidth,
         params->encodeHeight, params->maxEncodeWidth, params->maxEncodeHeight, params->frameRateNum,
         params->frameRateDen, preset, profile_name(&config->profileGUID, hevc),
         config->gopLength, config->frameIntervalP);
    logf("    rate control 0x%x: %u bit/s average, %u bit/s maximum, vbv %u, qp I %u P %u B %u, target quality %u, "
         "spatial AQ %u, temporal AQ %u, lookahead %u (depth %u)", rc->rateControlMode, rc->averageBitRate,
         rc->maxBitRate, rc->vbvBufferSize, rc->constQP.qpIntra, rc->constQP.qpInterP, rc->constQP.qpInterB,
         rc->targetQuality, rc->enableAQ, rc->enableTemporalAQ, rc->enableLookahead, rc->lookaheadDepth);
    if (hevc)
        logf("    HEVC level %u, tier %u, %u-bit samples, idr period %u, reference frames %u, chroma format %u",
             config->encodeCodecConfig.hevcConfig.level, config->encodeCodecConfig.hevcConfig.tier,
             config->encodeCodecConfig.hevcConfig.pixelBitDepthMinus8 + 8, config->encodeCodecConfig.hevcConfig.idrPeriod,
             config->encodeCodecConfig.hevcConfig.maxNumRefFramesInDPB, config->encodeCodecConfig.hevcConfig.chromaFormatIDC);
    else
        logf("    H.264 level %u, idr period %u, reference frames %u, chroma format %u, slice mode %u, motion precision %u",
             config->encodeCodecConfig.h264Config.level, config->encodeCodecConfig.h264Config.idrPeriod,
             config->encodeCodecConfig.h264Config.maxNumRefFrames, config->encodeCodecConfig.h264Config.chromaFormatIDC,
             config->encodeCodecConfig.h264Config.sliceMode, config->mvPrecision);
    if (rate_note[0]) logf("    replaced by the configuration file: %s", rate_note);
}

/* Only called for clients that use the SDK 8.0 or 8.1 structure layout. */
static const char* apply_rate_control(NV_ENC_INITIALIZE_PARAMS* params, const RateControl* rc)
{
    NV_ENC_RC_PARAMS* r = &params->encodeConfig->rcParams;
    static char note[96];
    r->averageBitRate = 0;
    r->maxBitRate = 0;
    r->vbvBufferSize = 0;
    r->vbvInitialDelay = 0;
    if (rc->mode == RATE_CONSTQP) {
        r->rateControlMode = NV_ENC_PARAMS_RC_CONSTQP;
        r->constQP.qpIntra = rc->qp[0];
        r->constQP.qpInterP = rc->qp[1];
        r->constQP.qpInterB = rc->qp[2];
        r->targetQuality = 0;
        r->targetQualityLSB = 0;
        r->enableMinQP = 0;
        r->enableMaxQP = 0;
        r->enableInitialRCQP = 0;
        r->enableTemporalAQ = 0;   /* tied to a bitrate; a fixed quantizer has none */
        snprintf(note, sizeof note, "constant QP, I %u P %u B %u", rc->qp[0], rc->qp[1], rc->qp[2]);
    } else {
        r->rateControlMode = NV_ENC_PARAMS_RC_VBR;
        r->targetQuality = rc->quality;
        r->targetQualityLSB = 0;
        snprintf(note, sizeof note, "target quality %u", rc->quality);
    }
    return note;
}

static NVENCSTATUS NVENCAPI hook_get_preset_config(void* encoder, GUID encodeGUID, GUID presetGUID,
                                                   NV_ENC_PRESET_CONFIG* presetConfig)
{
    const Preset* mapped = find_legacy(&presetGUID);
    int number = current_number(&presetGUID);
    const char* source = mapped ? mapped->legacy_name : (number >= 0 ? p_names[number] : "an unknown GUID");
    GUID target = mapped ? mapped->current : (number >= 0 ? presetGUID : presets[0].current);
    uint32_t tuning = mapped ? mapped->tuning : TUNING_HIGH_QUALITY;

    NVENCSTATUS status = real_get_preset_config_ex(encoder, encodeGUID, target, tuning, presetConfig);
    logf("%s preset requested as %s, asked from the driver as %s with %s tuning: %d %s", codec_name(&encodeGUID),
         source, preset_name(&target), tuning_name(tuning), status, status_name(status));

    Session* session = lock_session(encoder);
    if (session) snprintf(session->preset, sizeof session->preset, "%s", preset_name(&target));
    unlock_session(session);
    return status;
}

static NVENCSTATUS NVENCAPI hook_open_session(NV_ENC_OPEN_ENCODE_SESSION_EX_PARAMS* params, void** encoder)
{
    NVENCSTATUS status = real_table.nvEncOpenEncodeSessionEx(params, encoder);
    uint32_t api = params->apiVersion;
    logf("open session: client API %u.%u, %s device: %d %s", api & 0xff, (api >> 24) & 0xf,
         device_name(params->deviceType), status, status_name(status));
    if (status == NV_ENC_SUCCESS) session_open(*encoder);
    return status;
}

/* This engine hands a frame to its encoder wrapper and expects the picture
   back within a few frames: it gives the encoder four frame slots. The
   current presets hold up to 28 pictures back for their lookahead, which
   leaves the wrapper without a free slot, and it cancels the stitch. The
   lookahead of the preset is therefore switched off for SDK 8.x clients
   unless the configuration keeps it. */
static void remove_lookahead(NV_ENC_INITIALIZE_PARAMS* params)
{
    NV_ENC_RC_PARAMS* r = &params->encodeConfig->rcParams;
    if (!r->enableLookahead && !r->lookaheadDepth) return;
    logf("    lookahead removed: the preset would hold %u pictures back, more than this engine's encoder can keep",
         r->lookaheadDepth);
    r->enableLookahead = 0;
    r->lookaheadDepth = 0;
}

/* Every SDK version starts this structure with version, encode GUID and preset GUID. */
typedef struct {
    uint32_t version;
    GUID encodeGUID;
    GUID presetGUID;
} InitializePrefix;

static NVENCSTATUS NVENCAPI hook_initialize_encoder(void* encoder, NV_ENC_INITIALIZE_PARAMS* params)
{
    /* Nothing is read from missing parameters; the driver's answer is passed on. */
    if (!params) {
        NVENCSTATUS status = real_table.nvEncInitializeEncoder(encoder, NULL);
        logf("initialize encoder without parameters: %d %s", status, status_name(status));
        return status;
    }
    InitializePrefix* prefix = (InitializePrefix*)params;
    uint32_t version = prefix->version;
    /* SDK 8.0 and 8.1 lay out this structure identically (checked by diff of the two
       headers); the fields used below also sit at the same positions in both. The
       minor version sits above the structure version, so each is masked on its own. */
    int old_layout = (version & 0xff) == 8 && ((version >> 24) & 0xf) <= 1 && ((version >> 16) & 0xff) == 5;
    const Preset* mapped = find_legacy(&prefix->presetGUID);
    /* API 8.0 allows encodeConfig to be NULL; the driver then takes the codec
       settings from presetGUID. The shim cannot adapt anything it was not
       given, and settings made up here would not be the client's, so such a
       call goes to the driver exactly as it came: a driver that still knows
       the preset handles it, this driver reports its own refusal. In
       particular the preset GUID must stay, it is all the driver has. */
    int from_preset = old_layout && !params->encodeConfig;
    if (old_layout) {
        /* The driver refuses a P1..P7 preset here unless the structure also carries a
           tuning info, which SDK 8.x structures lack. The settings obtained from the
           preset query are already in the client's configuration, so none is named. */
        if (!from_preset && (mapped || current_number(&prefix->presetGUID) >= 0)) memset(&prefix->presetGUID, 0, sizeof prefix->presetGUID);
    } else if (mapped) {
        prefix->presetGUID = mapped->current;
    }

    Session* session = lock_session(encoder);
    if (session) session->codec = codec_name(&prefix->encodeGUID);
    unlock_session(session);

    if (from_preset) {
        int hevc = guid_equal(&params->encodeGUID, &NV_ENC_CODEC_HEVC_GUID);
        int h264 = guid_equal(&params->encodeGUID, &NV_ENC_CODEC_H264_GUID);
        const RateControl* rc = hevc ? &rate_h265 : h264 ? &rate_h264 : NULL;
        logf("initialize %s encoder", codec_name(&params->encodeGUID));
        logf("    %ux%u (maximum %ux%u), no configuration given: the driver takes the settings from the preset, "
             "nothing is changed%s", params->encodeWidth, params->encodeHeight, params->maxEncodeWidth,
             params->maxEncodeHeight,
             rc && rc->mode != RATE_KEEP ? ", so the configuration file's rate control is not applied" : "");
    } else if (old_layout) {
        int hevc = guid_equal(&params->encodeGUID, &NV_ENC_CODEC_HEVC_GUID);
        int h264 = guid_equal(&params->encodeGUID, &NV_ENC_CODEC_H264_GUID);
        const RateControl* rc = hevc ? &rate_h265 : h264 ? &rate_h264 : NULL;
        const char* note = "";
        if (rc && rc->mode != RATE_KEEP) note = apply_rate_control(params, rc);
        if (!keep_lookahead) remove_lookahead(params);
        logf("initialize %s encoder", codec_name(&params->encodeGUID));
        describe_encoder(params, note);
    } else {
        logf("initialize %s encoder: API %u.%u structure %u, preset %s (other layout, left alone)",
             codec_name(&prefix->encodeGUID), version & 0xff, (version >> 24) & 0xf, (version >> 16) & 0xff,
             preset_name(&prefix->presetGUID));
    }

    NVENCSTATUS status = real_table.nvEncInitializeEncoder(encoder, params);
    logf("    -> %d %s", status, status_name(status));
    if (status != NV_ENC_SUCCESS) log_driver_explanation(encoder);
    return status;
}

static NVENCSTATUS NVENCAPI hook_encode_picture(void* encoder, NV_ENC_PIC_PARAMS* picParams)
{
    NVENCSTATUS status = real_table.nvEncEncodePicture(encoder, picParams);
    Session* session = lock_session(encoder);
    if (session) {
        if (status == NV_ENC_SUCCESS) session->accepted++;
        else if (status == NV_ENC_ERR_NEED_MORE_INPUT) session->held++;
        else if (++session->failed <= 5) {
            logf("encode picture: %d %s", status, status_name(status));
            log_driver_explanation(encoder);
        }
        if (trace)
            logf("picture %u: %s input, flags 0x%x, time stamp %llu -> %d %s",
                 session->accepted + session->held + session->failed, picParams->inputBuffer ? "frame" : "no (end of stream)",
                 picParams->encodePicFlags, (unsigned long long)picParams->inputTimeStamp, status, status_name(status));
    }
    unlock_session(session);
    return status;
}

static NVENCSTATUS NVENCAPI hook_lock_bitstream(void* encoder, NV_ENC_LOCK_BITSTREAM* lockBitstreamBufferParams)
{
    NVENCSTATUS status = real_table.nvEncLockBitstream(encoder, lockBitstreamBufferParams);
    Session* session = lock_session(encoder);
    if (session) {
        if (status == NV_ENC_SUCCESS) {
            unsigned type = lockBitstreamBufferParams->pictureType;
            unsigned qp = lockBitstreamBufferParams->frameAvgQP;
            session->delivered++;
            session->bytes += lockBitstreamBufferParams->bitstreamSizeInBytes;
            if (type < 6) session->pictures[type]++;
            if (!session->qp_frames || qp < session->qp_low) session->qp_low = qp;
            if (!session->qp_frames || qp > session->qp_high) session->qp_high = qp;
            session->qp_frames++;
            session->qp_sum += qp;
        } else {
            if (status != NV_ENC_ERR_NEED_MORE_INPUT && ++session->lock_failures <= 5) {
                logf("lock bitstream: %d %s", status, status_name(status));
                log_driver_explanation(encoder);
            }
        }
        if (trace)
            logf("bitstream lock (wait %u): %d %s, %u bytes, picture type %u, frame QP %u",
                 lockBitstreamBufferParams->doNotWait, status, status_name(status),
                 lockBitstreamBufferParams->bitstreamSizeInBytes, lockBitstreamBufferParams->pictureType,
                 lockBitstreamBufferParams->frameAvgQP);
    }
    unlock_session(session);
    return status;
}

/* Buffer and resource calls are passed on unchanged; the trace notes them. */
static NVENCSTATUS NVENCAPI hook_create_input_buffer(void* encoder, NV_ENC_CREATE_INPUT_BUFFER* createInputBufferParams)
{
    NVENCSTATUS status = real_table.nvEncCreateInputBuffer(encoder, createInputBufferParams);
    if (trace) logf("create input buffer: %d %s", status, status_name(status));
    return status;
}

static NVENCSTATUS NVENCAPI hook_create_bitstream_buffer(void* encoder, NV_ENC_CREATE_BITSTREAM_BUFFER* params)
{
    NVENCSTATUS status = real_table.nvEncCreateBitstreamBuffer(encoder, params);
    if (trace) logf("create bitstream buffer: %d %s", status, status_name(status));
    return status;
}

static NVENCSTATUS NVENCAPI hook_map_input_resource(void* encoder, NV_ENC_MAP_INPUT_RESOURCE* params)
{
    NVENCSTATUS status = real_table.nvEncMapInputResource(encoder, params);
    if (trace) logf("map input resource %p: %d %s", params->inputResource, status, status_name(status));
    return status;
}

static NVENCSTATUS NVENCAPI hook_unmap_input_resource(void* encoder, NV_ENC_INPUT_PTR mappedInputBuffer)
{
    NVENCSTATUS status = real_table.nvEncUnmapInputResource(encoder, mappedInputBuffer);
    if (trace) logf("unmap input resource %p: %d %s", mappedInputBuffer, status, status_name(status));
    return status;
}

static NVENCSTATUS NVENCAPI hook_register_resource(void* encoder, NV_ENC_REGISTER_RESOURCE* params)
{
    NVENCSTATUS status = real_table.nvEncRegisterResource(encoder, params);
    if (trace)
        logf("register resource %p (type %u, %ux%u): %d %s -> %p", params->resourceToRegister, params->resourceType,
             params->width, params->height, status, status_name(status), params->registeredResource);
    return status;
}

static NVENCSTATUS NVENCAPI hook_unregister_resource(void* encoder, NV_ENC_REGISTERED_PTR registeredResource)
{
    NVENCSTATUS status = real_table.nvEncUnregisterResource(encoder, registeredResource);
    if (trace) logf("unregister resource %p: %d %s", registeredResource, status, status_name(status));
    return status;
}

static NVENCSTATUS NVENCAPI hook_destroy_encoder(void* encoder)
{
    Session* session = lock_session(encoder);
    if (session) {
        unsigned average = session->delivered ? (unsigned)(session->qp_sum / session->delivered) : 0;
        unsigned remainder = session->delivered ? (unsigned)(session->qp_sum % session->delivered * 100 / session->delivered) : 0;
        logf("%s encoder closed (preset %s): %u pictures accepted, %u delivered, %u held back, %u failed; "
             "%llu bytes; IDR %u, I %u, P %u, B %u; average frame QP %u.%02u (lowest %u, highest %u)",
             session->codec ? session->codec : "unknown", session->preset, session->accepted, session->delivered,
             session->held, session->failed, session->bytes, session->pictures[3], session->pictures[2],
             session->pictures[0], session->pictures[1], average, remainder, session->qp_low, session->qp_high);
    }
    unlock_session(session);

    NVENCSTATUS status = real_table.nvEncDestroyEncoder(encoder);
    logf("destroy encoder: %d %s", status, status_name(status));
    session_close(session);
    return status;
}

/* ----------------------------------------------------------------- exports */

/* The client entries the shim replaces, and the hook that takes each. The
   entries have the same position in every SDK version. A hook calls the
   driver function of the same name from the table obtained in shim_init, so
   it may only go into a client's table when that function exists on both
   sides. The preset hook asks the driver through nvEncGetEncodePresetConfigEx
   instead, which is therefore required as well. */
static const struct {
    size_t offset;
    const char* name;
    void* hook;
} hooks[] = {
    { offsetof(NV_ENCODE_API_FUNCTION_LIST, nvEncGetEncodePresetConfig), "nvEncGetEncodePresetConfig", (void*)hook_get_preset_config },
    { offsetof(NV_ENCODE_API_FUNCTION_LIST, nvEncOpenEncodeSessionEx), "nvEncOpenEncodeSessionEx", (void*)hook_open_session },
    { offsetof(NV_ENCODE_API_FUNCTION_LIST, nvEncInitializeEncoder), "nvEncInitializeEncoder", (void*)hook_initialize_encoder },
    { offsetof(NV_ENCODE_API_FUNCTION_LIST, nvEncEncodePicture), "nvEncEncodePicture", (void*)hook_encode_picture },
    { offsetof(NV_ENCODE_API_FUNCTION_LIST, nvEncLockBitstream), "nvEncLockBitstream", (void*)hook_lock_bitstream },
    { offsetof(NV_ENCODE_API_FUNCTION_LIST, nvEncDestroyEncoder), "nvEncDestroyEncoder", (void*)hook_destroy_encoder },
    { offsetof(NV_ENCODE_API_FUNCTION_LIST, nvEncCreateInputBuffer), "nvEncCreateInputBuffer", (void*)hook_create_input_buffer },
    { offsetof(NV_ENCODE_API_FUNCTION_LIST, nvEncCreateBitstreamBuffer), "nvEncCreateBitstreamBuffer", (void*)hook_create_bitstream_buffer },
    { offsetof(NV_ENCODE_API_FUNCTION_LIST, nvEncMapInputResource), "nvEncMapInputResource", (void*)hook_map_input_resource },
    { offsetof(NV_ENCODE_API_FUNCTION_LIST, nvEncUnmapInputResource), "nvEncUnmapInputResource", (void*)hook_unmap_input_resource },
    { offsetof(NV_ENCODE_API_FUNCTION_LIST, nvEncRegisterResource), "nvEncRegisterResource", (void*)hook_register_resource },
    { offsetof(NV_ENCODE_API_FUNCTION_LIST, nvEncUnregisterResource), "nvEncUnregisterResource", (void*)hook_unregister_resource },
};
#define HOOK_COUNT (sizeof hooks / sizeof hooks[0])

/* All or nothing: the session hooks belong together (the bookkeeping of one
   needs the others), so the client's table is left exactly as the driver
   filled it unless every hook can be backed by a driver function. */
static void install_hooks(NV_ENCODE_API_FUNCTION_LIST* table)
{
    static const char unchanged[] = ", the client's table is left as the driver filled it";
    if (!real_get_preset_config_ex) {
        logf("create instance: the driver offers no nvEncGetEncodePresetConfigEx%s", unchanged);
        return;
    }
    for (size_t i = 0; i < HOOK_COUNT; i++) {
        if (!*(void* const*)((const char*)&real_table + hooks[i].offset)) {
            logf("create instance: the driver's function table has no %s%s", hooks[i].name, unchanged);
            return;
        }
    }
    for (size_t i = 0; i < HOOK_COUNT; i++) {
        if (!*(void* const*)((const char*)table + hooks[i].offset)) {
            logf("create instance: the driver left %s empty in the client's table%s", hooks[i].name, unchanged);
            return;
        }
    }
    for (size_t i = 0; i < HOOK_COUNT; i++) *(void**)((char*)table + hooks[i].offset) = hooks[i].hook;
}

NVENCSTATUS NVENCAPI NvEncodeAPICreateInstance(NV_ENCODE_API_FUNCTION_LIST* functionList)
{
    InitOnceExecuteOnce(&init_once, shim_init, NULL, NULL);
    if (!real_create_instance) return NV_ENC_ERR_GENERIC;
    if (!functionList) return NV_ENC_ERR_INVALID_PTR;

    NVENCSTATUS status = real_create_instance(functionList);
    if (status != NV_ENC_SUCCESS) {
        logf("create instance refused for function table version 0x%08x: %d %s", functionList->version, status,
             status_name(status));
        return status;
    }
    uint32_t version = functionList->version;
    logf("create instance: client function table 0x%08x (API %u.%u)", version, version & 0xff, (version >> 24) & 0xf);
    install_hooks(functionList);
    return status;
}

NVENCSTATUS NVENCAPI NvEncodeAPIGetMaxSupportedVersion(uint32_t* version)
{
    InitOnceExecuteOnce(&init_once, shim_init, NULL, NULL);
    if (!real_max_version) return NV_ENC_ERR_GENERIC;
    return real_max_version(version);
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        self_module = instance;
        DisableThreadLibraryCalls(instance);
    }
    return TRUE;
}
