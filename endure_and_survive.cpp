#include <windows.h>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstddef>
#include <cerrno>
#include <cwchar>
#include <io.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <tlhelp32.h>
#include <psapi.h>
#include <intrin.h>

#undef near
#undef far

#include "tlou_plugin_sdk.h"
#include "hook_finder.h"

#pragma comment(lib, "version.lib")
#pragma comment(lib, "user32.lib")

#define LOADER_VERSION "v2.0.0"

#define LOADER_BETA_LINES 0

#define LOADER_ARCHIVE_BETA_LINES 0

#define LOADER_OTHER_MODS_BETA_LINES 0

#define LOADER_HOSTING_BETA_LINES 0

#define LOADER_REDIRECT_BETA_LINES 0

#define LOADER_LOOSE_FILES_BETA_LINES 0

#define LOADER_SHARED_EDITS_BETA_LINES 0

#define LOADER_LIVE_EDITS_BETA_LINES 0

#define LOADER_VERSION_TEXT_BETA_LINES 0

#define LOADER_RELOAD_MODULE_TEST 1

#define LOADER_TAG_HOSTED       "HOSTED "
#define LOADER_TAG_REDIRECT     "REDIRECT "
#define LOADER_TAG_LOOSE_FILES  "LOOSE FILES "
#define LOADER_TAG_SHARED_EDITS "SHARED EDITS "
#define LOADER_TAG_LIVE_EDITS   "LIVE EDITS "
#define LOADER_TAG_VERSION_TEXT "VERSION TEXT "

#if defined(_MSC_VER)
#define LOADER_GUARD_TRY    __try
#define LOADER_GUARD_EXCEPT __except (EXCEPTION_EXECUTE_HANDLER)
#else
#define LOADER_GUARD_TRY    if (1)
#define LOADER_GUARD_EXCEPT else
#endif

static const char ownFolderName[] = "Endure and Survive - Universal Mod Loader";
static const char oldOwnFolderName[] = "Plugin Loader";
static const wchar_t ownFolderNameWide[] = L"Endure and Survive - Universal Mod Loader";
static const wchar_t oldOwnFolderNameWide[] = L"Plugin Loader";
static const wchar_t looseFilesName[] = L"Loose Files";
static const wchar_t sharedEditsName[] = L"Shared Edits";
static const char    sharedEditsLine[] = "Shared Edits";

static char global_gameDir[MAX_PATH];
static char global_modsDir[MAX_PATH];
static char global_ownFolder[MAX_PATH];
static char global_oldOwnFolder[MAX_PATH];
static char global_logPath[MAX_PATH];
static char global_iniPath[MAX_PATH];
static char global_loadorderPath[MAX_PATH];
static char global_exeName[64];

static wchar_t global_modsFolderWide[MAX_PATH];

static HMODULE  global_selfModule = nullptr;
static uint64_t global_gameModuleBase = 0;
static uint64_t global_gameModuleSize = 0;
static uint64_t global_gameTextBase = 0;
static uint64_t global_gameTextSize = 0;
static uint32_t global_gameTimeDateStamp = 0;
static uint32_t global_gameCheckSum = 0;
static uint32_t global_gameFileVersion[4] = { 0, 0, 0, 0 };

static CRITICAL_SECTION global_logLock;
static bool global_logLockReady = false;

#define LOADER_LOG_MOST_BYTES (1024u * 1024u)
#define LOADER_LOG_LINE_MOST  4096
#define LOADER_LOG_STAMP_MOST 40

static char global_logBuffer[LOADER_LOG_MOST_BYTES];
static char global_logEarlier[LOADER_LOG_MOST_BYTES];

static void stampNow(char* out, size_t room) {
    SYSTEMTIME st; GetLocalTime(&st);
    _snprintf_s(out, room, _TRUNCATE, "[%04d-%02d-%02d %02d:%02d:%02d.%03d] ",
                st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute,
                st.wSecond, st.wMilliseconds);
}

static void logWrite(const char* block, size_t length, const char* below,
                     size_t belowLength) {
    if (!global_logPath[0] || !length) return;
    if (length > LOADER_LOG_MOST_BYTES) length = LOADER_LOG_MOST_BYTES;
    if (global_logLockReady) EnterCriticalSection(&global_logLock);
    size_t earlier = 0;
    const HANDLE old = CreateFileA(global_logPath, GENERIC_READ,
                                   FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                   FILE_ATTRIBUTE_NORMAL, nullptr);
    if (old != INVALID_HANDLE_VALUE) {
        DWORD got = 0;
        if (ReadFile(old, global_logEarlier, LOADER_LOG_MOST_BYTES, &got,
                     nullptr)) {
            LARGE_INTEGER size;
            if (GetFileSizeEx(old, &size) && size.QuadPart > (LONGLONG)got)
                while (got > 0 && global_logEarlier[got - 1] != '\n') --got;
            earlier = got;
        }
        CloseHandle(old);
    }
    size_t at = 0;
    if (below && belowLength) {
        for (size_t line = 0; line + belowLength <= earlier;) {
            if (memcmp(global_logEarlier + line, below, belowLength) == 0) {
                at = line + belowLength;
                break;
            }
            const char* end = (const char*)memchr(global_logEarlier + line, '\n',
                                                  earlier - line);
            if (!end) break;
            line = (size_t)(end - global_logEarlier) + 1;
        }
    }
    char* out = global_logBuffer;
    memcpy(out, global_logEarlier, at);
    size_t total = at;
    const size_t taken = length < LOADER_LOG_MOST_BYTES - total
                       ? length : LOADER_LOG_MOST_BYTES - total;
    memcpy(out + total, block, taken);
    total += taken;
    size_t rest = earlier - at;
    if (rest > LOADER_LOG_MOST_BYTES - total) {
        rest = LOADER_LOG_MOST_BYTES - total;
        while (rest > 0 && global_logEarlier[at + rest - 1] != '\n') --rest;
    }
    memcpy(out + total, global_logEarlier + at, rest);
    total += rest;
    char fresh[MAX_PATH];
    if (sprintf_s(fresh, "%s.new", global_logPath) > 0) {
        const HANDLE file = CreateFileA(fresh, GENERIC_WRITE, 0, nullptr,
                                        CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                                        nullptr);
        if (file != INVALID_HANDLE_VALUE) {
            DWORD wrote = 0;
            const BOOL ok = WriteFile(file, out, (DWORD)total, &wrote, nullptr)
                         && wrote == (DWORD)total;
            CloseHandle(file);
            if (ok) MoveFileExA(fresh, global_logPath, MOVEFILE_REPLACE_EXISTING);
            else DeleteFileA(fresh);
        }
    }
    if (global_logLockReady) LeaveCriticalSection(&global_logLock);
}

static void logRaw(const char* plugin, const char* fmt, va_list ap) {
    if (!global_logPath[0]) return;
    char line[LOADER_LOG_LINE_MOST];
    char stamp[LOADER_LOG_STAMP_MOST];
    stampNow(stamp, sizeof(stamp));
    int used = sprintf_s(line, "%s", stamp);
    if (used < 0) return;
    if (plugin && *plugin) {
        const int named = sprintf_s(line + used, sizeof(line) - used, "%-20s ",
                                    plugin);
        if (named > 0) used += named;
    }
    const int text = _vsnprintf_s(line + used, sizeof(line) - used - 1,
                                  _TRUNCATE, fmt, ap);
    used = text < 0 ? (int)strlen(line) : used + text;
    line[used++] = '\n';
    logWrite(line, (size_t)used, nullptr, 0);
}

static void writeLog(const char* fmt, ...) {
    va_list ap; va_start(ap, fmt); logRaw(nullptr, fmt, ap); va_end(ap);
}

static int formatInto(char* out, size_t room, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    const int written = _vsnprintf_s(out, room, _TRUNCATE, fmt, ap);
    va_end(ap);
    if (written >= 0) return 1;
    out[0] = 0;
    return 0;
}

static int moduleFolder(HMODULE module, char* out, size_t room) {
    const DWORD length = GetModuleFileNameA(module, out, (DWORD)room);
    if (length == 0 || length >= room) { out[0] = 0; return 0; }
    char* slash = strrchr(out, '\\');
    if (slash) *slash = 0;
    return 1;
}



extern "C" IMAGE_DOS_HEADER __ImageBase;

static const char utf8ByteOrderMark[] = "\xEF\xBB\xBF";

static const char missingSettingMark[] = "\x01missing\x01";

static const char* defaultSettingsText(HMODULE module, DWORD* length) {
    *length = 0;
    const HRSRC found = FindResourceA(module, "DEFAULT_SETTINGS",
                                      (LPCSTR)RT_RCDATA);
    const HGLOBAL loaded = found ? LoadResource(module, found) : nullptr;
    const char* text = loaded ? (const char*)LockResource(loaded) : nullptr;
    if (!text) return nullptr;
    DWORD size = SizeofResource(module, found);
    if (size >= 3 && memcmp(text, utf8ByteOrderMark, 3) == 0) {
        text += 3;
        size -= 3;
    }
    if (!size) return nullptr;
    *length = size;
    return text;
}

static int settingIsPresent(const char* path, const char* section,
                            const char* key) {
    char held[sizeof(missingSettingMark) + 1];
    SetLastError(0);
    GetPrivateProfileStringA(section, key, missingSettingMark, held,
                             (DWORD)sizeof(held), path);
    const DWORD error = GetLastError();
    if (strcmp(held, missingSettingMark) != 0) return 1;
    if (error == ERROR_FILE_NOT_FOUND) return 0;
    SetLastError(error);
    return -1;
}

struct DefaultSetting {
    char section[256];
    char key[256];
    char value[512];
};

static int copyTrimmed(char* out, size_t room, const char* first,
                       const char* last) {
    while (first < last && (*first == ' ' || *first == '\t')) ++first;
    while (last > first && (last[-1] == ' ' || last[-1] == '\t')) --last;
    out[0] = 0;
    if ((size_t)(last - first) >= room) return 0;
    memcpy(out, first, (size_t)(last - first));
    out[last - first] = 0;
    return 1;
}

static int nextDefaultSetting(const char** at, const char* end,
                              DefaultSetting* setting) {
    while (*at < end) {
        const char* first = *at;
        const char* last = first;
        while (last < end && *last != '\r' && *last != '\n') ++last;
        *at = last;
        while (*at < end && (**at == '\r' || **at == '\n')) ++*at;

        while (first < last && (*first == ' ' || *first == '\t')) ++first;
        if (first == last || *first == ';') continue;
        if (*first == '[') {
            const char* close = (const char*)memchr(first, ']',
                                                    (size_t)(last - first));
            if (!close
                || !copyTrimmed(setting->section, sizeof(setting->section),
                                first + 1, close))
                setting->section[0] = 0;
            continue;
        }
        const char* equals = (const char*)memchr(first, '=',
                                                 (size_t)(last - first));
        if (!setting->section[0] || !equals
            || !copyTrimmed(setting->key, sizeof(setting->key), first, equals)
            || !setting->key[0]
            || !copyTrimmed(setting->value, sizeof(setting->value), equals + 1,
                            last))
            continue;
        return 1;
    }
    return 0;
}

static void addMissingSettings(const char* path, const char* text,
                               DWORD length) {
    const char* at = text;
    DefaultSetting setting = {};
    while (nextDefaultSetting(&at, text + length, &setting)) {
        const int present = settingIsPresent(path, setting.section,
                                             setting.key);
        if (present > 0) continue;
        if (present < 0) {
            const DWORD error = GetLastError();
            writeLog("SETTINGS %s could not be read (Windows error %lu), so "
                     "[%s] %s and the settings after it were not looked up, "
                     "and those it lacks take their default values", path,
                     error, setting.section, setting.key);
            return;
        }
        if (!WritePrivateProfileStringA(setting.section, setting.key,
                                        setting.value, path)) {
            const DWORD error = GetLastError();
            writeLog("SETTINGS [%s] %s could not be added to %s (Windows error "
                     "%lu), so it and the settings after it that the file "
                     "lacks take their default values", setting.section,
                     setting.key, path, error);
            return;
        }
    }
}

static void writeDefaultSettings(HMODULE module, const char* path) {
    if (!path || !path[0]) return;
    DWORD length = 0;
    const char* const text = defaultSettingsText(module, &length);
    if (!text) {
        writeLog("SETTINGS the default settings are not built into this DLL, "
                 "so none were written to %s", path);
        return;
    }

    int empty = 0;
    const HANDLE file = CreateFileA(path, GENERIC_READ,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE
                                        | FILE_SHARE_DELETE,
                                    nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND) {
            writeLog("SETTINGS %s could not be read (Windows error %lu), so "
                     "no settings were added to it, and those it lacks take "
                     "their default values", path, error);
            return;
        }
    } else {
        OVERLAPPED whole = {};
        LARGE_INTEGER size = {};
        char first[3] = {};
        DWORD got = 0;
        const BOOL locked = LockFileEx(file, 0, 0, MAXDWORD, MAXDWORD, &whole);
        const BOOL looked = locked && GetFileSizeEx(file, &size)
                            && ReadFile(file, first, (DWORD)sizeof(first),
                                        &got, nullptr);
        const DWORD error = looked ? ERROR_SUCCESS : GetLastError();
        if (locked) UnlockFileEx(file, 0, MAXDWORD, MAXDWORD, &whole);
        CloseHandle(file);
        if (!looked) {
            writeLog("SETTINGS %s could not be read (Windows error %lu), so "
                     "no settings were added to it, and those it lacks take "
                     "their default values", path, error);
            return;
        }
        if (size.QuadPart > 0) {
            if (got == sizeof(first)
                && memcmp(first, utf8ByteOrderMark, sizeof(first)) == 0)
                writeLog("SETTINGS %s starts with a UTF-8 byte-order mark, "
                         "which Windows reads as part of its first line, so no "
                         "settings were added to it", path);
            else
                addMissingSettings(path, text, length);
            return;
        }
        empty = 1;
    }

    char newPath[MAX_PATH];
    if (_snprintf_s(newPath, sizeof(newPath), _TRUNCATE, "%s.new", path) < 0) {
        writeLog("SETTINGS %s is too long a path to write the default "
                 "settings beside it", path);
        return;
    }
    const HANDLE out = CreateFileA(newPath, GENERIC_WRITE, 0, nullptr,
                                   CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                                   nullptr);
    if (out == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        writeLog("SETTINGS %s could not be made (Windows error %lu), so the "
                 "default settings were not written to %s", newPath, error,
                 path);
        return;
    }
    DWORD written = 0;
    DWORD error = ERROR_SUCCESS;
    if (!WriteFile(out, text, length, &written, nullptr)) error = GetLastError();
    else if (written != length) error = ERROR_WRITE_FAULT;
    else if (!FlushFileBuffers(out)) error = GetLastError();
    if (!CloseHandle(out) && error == ERROR_SUCCESS) error = GetLastError();

    if (error == ERROR_SUCCESS) {
        DWORD kept = ERROR_SUCCESS;
        if (empty) {
            const HANDLE old = CreateFileA(path, DELETE | FILE_READ_ATTRIBUTES,
                                           0, nullptr, OPEN_EXISTING,
                                           FILE_ATTRIBUTE_NORMAL, nullptr);
            if (old == INVALID_HANDLE_VALUE) {
                if (GetLastError() != ERROR_FILE_NOT_FOUND) kept = GetLastError();
            } else {
                LARGE_INTEGER size = {};
                FILE_DISPOSITION_INFO gone = { TRUE };
                if (GetFileSizeEx(old, &size) && size.QuadPart == 0
                    && !SetFileInformationByHandle(old, FileDispositionInfo,
                                                   &gone, (DWORD)sizeof(gone)))
                    kept = GetLastError();
                CloseHandle(old);
            }
        }
        if (kept != ERROR_SUCCESS) {
            DeleteFileA(newPath);
            writeLog("SETTINGS %s is empty and could not be replaced (Windows "
                     "error %lu), so the default settings were not written to "
                     "it, and the settings take their default values", path,
                     kept);
            return;
        }
        if (MoveFileExA(newPath, path, 0)) return;
        error = GetLastError();
    }
    DeleteFileA(newPath);
    if (error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS) {
        addMissingSettings(path, text, length);
        return;
    }
    writeLog("SETTINGS the default settings could not be written to %s "
             "(Windows error %lu), so the settings take their default values",
             path, error);
}

static int holdsOnlyBlanks(HANDLE file, DWORD* error) {
    char buffer[4096];
    for (;;) {
        DWORD got = 0;
        if (!ReadFile(file, buffer, sizeof(buffer), &got, nullptr)) {
            *error = GetLastError();
            return -1;
        }
        if (!got) return 1;
        for (DWORD i = 0; i < got; ++i)
            if (buffer[i] != ' ' && buffer[i] != '\t' && buffer[i] != '\r'
                && buffer[i] != '\n')
                return 0;
    }
}

static int loadOrderIsEmpty(const char* path, DWORD* error) {
    const HANDLE file = CreateFileA(path, GENERIC_READ,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE
                                        | FILE_SHARE_DELETE,
                                    nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        *error = GetLastError();
        return -1;
    }
    const int empty = holdsOnlyBlanks(file, error);
    CloseHandle(file);
    return empty;
}


static void writeDefaultOrderFile(HMODULE module, const char* resource,
                                  const char* path, const char* what,
                                  const char* otherwise) {
    const HRSRC found = FindResourceA(module, resource, (LPCSTR)RT_RCDATA);
    const HGLOBAL loaded = found ? LoadResource(module, found) : nullptr;
    const char* text = loaded ? (const char*)LockResource(loaded) : nullptr;
    DWORD length = text ? SizeofResource(module, found) : 0;
    if (length >= 3 && memcmp(text, utf8ByteOrderMark, 3) == 0) {
        text += 3;
        length -= 3;
    }
    if (!length) {
        writeLog("the default %s is not built into this DLL, so none was "
                 "written to %s", what, path);
        return;
    }

    DWORD error = ERROR_SUCCESS;
    const int empty = loadOrderIsEmpty(path, &error);
    if (empty == 0) return;
    if (empty < 0 && error != ERROR_FILE_NOT_FOUND) {
        writeLog("%s could not be read (Windows error %lu), so the default "
                 "%s was not written to it", path, error, what);
        return;
    }

    char newPath[MAX_PATH];
    if (_snprintf_s(newPath, sizeof(newPath), _TRUNCATE, "%s.new", path) < 0) {
        writeLog("%s is too long a path to write the default %s beside it",
                 path, what);
        return;
    }
    const HANDLE out = CreateFileA(newPath, GENERIC_WRITE, 0, nullptr,
                                   CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                                   nullptr);
    if (out == INVALID_HANDLE_VALUE) {
        error = GetLastError();
        writeLog("%s could not be made (Windows error %lu), so the default "
                 "%s was not written to %s", newPath, error, what, path);
        return;
    }
    DWORD written = 0;
    error = ERROR_SUCCESS;
    if (!WriteFile(out, text, length, &written, nullptr))
        error = GetLastError();
    else if (written != length) error = ERROR_WRITE_FAULT;
    else if (!FlushFileBuffers(out)) error = GetLastError();
    if (!CloseHandle(out) && error == ERROR_SUCCESS) error = GetLastError();

    if (error == ERROR_SUCCESS && empty == 1) {
        const HANDLE old = CreateFileA(path, GENERIC_READ | DELETE, 0, nullptr,
                                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
                                       nullptr);
        if (old == INVALID_HANDLE_VALUE) {
            if (GetLastError() != ERROR_FILE_NOT_FOUND) error = GetLastError();
        } else {
            FILE_DISPOSITION_INFO gone = { TRUE };
            const int stillEmpty = holdsOnlyBlanks(old, &error);
            if (stillEmpty == 0) error = ERROR_ALREADY_EXISTS;
            else if (stillEmpty == 1
                     && !SetFileInformationByHandle(old, FileDispositionInfo,
                                                    &gone, (DWORD)sizeof(gone)))
                error = GetLastError();
            CloseHandle(old);
        }
    }
    if (error == ERROR_SUCCESS) {
        if (MoveFileExA(newPath, path, 0)) return;
        error = GetLastError();
    }
    DeleteFileA(newPath);
    if (error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS) return;
    writeLog("the default %s could not be written to %s (Windows error %lu), "
             "so %s", what, path, error, otherwise);
}

static void moveOldLoadOrder(const char* oldPath, const char* path) {
    DWORD error = ERROR_SUCCESS;
    const int empty = loadOrderIsEmpty(path, &error);
    if (empty == 0 || (empty < 0 && error != ERROR_FILE_NOT_FOUND)) return;
    const int oldEmpty = loadOrderIsEmpty(oldPath, &error);
    if (oldEmpty == 1
        || (oldEmpty < 0
            && (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)))
        return;
    if (MoveFileExA(oldPath, path, empty == 1 ? MOVEFILE_REPLACE_EXISTING : 0))
        return;
    error = GetLastError();
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return;
    writeLog("the load order %s could not be moved to %s (Windows error %lu), "
             "so the order it gives is not used", oldPath, path, error);
}

static void wideToUtf8(const wchar_t* text, char* out, size_t room);
static void windowsErrorTextUtf8(DWORD error, char* out, size_t room);

static int moveOldFile(const wchar_t* oldName, const wchar_t* newName) {
    wchar_t oldPath[MAX_PATH], newPath[MAX_PATH];
    if (_snwprintf_s(oldPath, MAX_PATH, _TRUNCATE, L"%s\\%s\\%s", global_modsFolderWide,
                     oldOwnFolderNameWide, oldName) < 0
        || _snwprintf_s(newPath, MAX_PATH, _TRUNCATE, L"%s\\%s\\%s", global_modsFolderWide,
                        ownFolderNameWide, newName) < 0)
        return 0;
    if (MoveFileExW(oldPath, newPath, 0)) return 1;
    const DWORD error = GetLastError();
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND
        || error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS)
        return 0;
    char oldText[MAX_PATH * 3], newText[MAX_PATH * 3], words[768];
    wideToUtf8(oldPath, oldText, sizeof(oldText));
    wideToUtf8(newPath, newText, sizeof(newText));
    windowsErrorTextUtf8(error, words, sizeof(words));
    writeLog("%s could not be moved to %s (Windows error %lu: %s), so it stays "
             "where it is", oldText, newText, error, words);
    return 0;
}

static void renameOverrideKeys();
static void replaceOldSettingsHeader();

static void moveOldFiles() {
    char oldPath[MAX_PATH];
    if (formatInto(oldPath, sizeof(oldPath), "%s\\loadorder.txt",
                   global_oldOwnFolder))
        moveOldLoadOrder(oldPath, global_loadorderPath);
    if (formatInto(oldPath, sizeof(oldPath), "%s\\loadorder.txt",
                   global_modsDir))
        moveOldLoadOrder(oldPath, global_loadorderPath);
    moveOldFile(L"archiveorder.txt", L"archiveorder.txt");
    moveOldFile(L"hook_cache.ini", L"hook_cache.ini");
    if (moveOldFile(L"tlou_plugin_loader.ini", L"endure_and_survive.ini"))
        renameOverrideKeys();
    replaceOldSettingsHeader();
}

static int parsePattern(const char* p, uint8_t* bytes, bool* mask, int maxLen) {
    int n = 0;
    while (*p && n < maxLen) {
        while (*p == ' ' || *p == '\t') ++p;
        if (!*p) break;
        if (p[0] == '?') {
            bytes[n] = 0; mask[n] = false; ++n;
            p += (p[1] == '?') ? 2 : 1;
        } else {
            char* end = nullptr;
            long v = strtol(p, &end, 16);
            if (end == p || end - p > 2 || v < 0 || v > 255) return -1;
            bytes[n] = (uint8_t)v; mask[n] = true; ++n;
            p = end;
        }
    }
    return n ? n : -1;
}


#define LOADER_EXPORT extern "C" __declspec(dllexport)

static int moduleOf(uint64_t address, char* name, size_t room, uint64_t* base);
static void frameRawName(uint64_t address, char* out, size_t room);

static void pluginOf(const void* from, char* out, size_t room) {
    uint64_t base = 0;
    if (!from || !moduleOf((uint64_t)from, out, room, &base))
        formatInto(out, room, "%s", "a plugin");
}

static void writeCallerFailure(const void* caller, uint64_t place,
                               const char* fmt, ...) {
    char plugin[MAX_PATH];
    pluginOf(caller, plugin, sizeof(plugin));
    char text[LOADER_LOG_LINE_MOST / 2];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(text, sizeof(text), _TRUNCATE, fmt, ap);
    va_end(ap);
    char from[MAX_PATH + 128];
    frameRawName((uint64_t)caller, from, sizeof(from));
    char at[MAX_PATH + 128];
    at[0] = 0;
    if (place) frameRawName(place, at, sizeof(at));
    char stamp[LOADER_LOG_STAMP_MOST];
    stampNow(stamp, sizeof(stamp));
    char block[LOADER_LOG_LINE_MOST * 2];
    const int used = _snprintf_s(block, sizeof(block), _TRUNCATE,
                                 "%s%-20s %s\n%s%-20s raw called from %s%s%s\n",
                                 stamp, plugin, text, stamp, plugin, from,
                                 place ? ", place " : "", at);
    if (used > 0) logWrite(block, (size_t)used, nullptr, 0);
}

LOADER_EXPORT void LoaderLog(LoaderHandle, const char* plugin,
                             const char* fmt, ...) {
    va_list ap; va_start(ap, fmt); logRaw(plugin, fmt, ap); va_end(ap);
}

LOADER_EXPORT void* LoaderFindPattern(LoaderHandle, const char* pattern) {
    uint8_t bytes[256]; bool mask[256];
    int n = pattern ? parsePattern(pattern, bytes, mask, 256) : -1;
    if (n <= 0) {
        writeCallerFailure(_ReturnAddress(), 0, "LoaderFindPattern was given a "
                           "pattern it cannot read, so it found nothing");
        return nullptr;
    }
    uint8_t* base = (uint8_t*)global_gameTextBase;
    size_t size = (size_t)global_gameTextSize;
    if (size < (size_t)n) return nullptr;
    for (size_t i = 0; i + n <= size; ++i) {
        bool ok = true;
        for (int j = 0; j < n; ++j)
            if (mask[j] && base[i + j] != bytes[j]) { ok = false; break; }
        if (ok) return base + i;
    }
    return nullptr;
}

LOADER_EXPORT void* LoaderAllocNearGame(LoaderHandle, size_t size) {
    SYSTEM_INFO si; GetSystemInfo(&si);
    const uintptr_t gran = si.dwAllocationGranularity;
    uintptr_t start = (uintptr_t)global_gameModuleBase;
    for (int dir = 0; dir < 2; ++dir)
        for (uintptr_t off = gran; off < 0x70000000ull; off += gran) {
            if (dir == 0 && off > start) break;
            uintptr_t addr = dir == 0 ? start - off : start + off;
            void* p = VirtualAlloc((void*)(addr & ~(gran - 1)), size,
                                   MEM_RESERVE | MEM_COMMIT,
                                   PAGE_EXECUTE_READWRITE);
            if (p) return p;
        }
    return nullptr;
}

LOADER_EXPORT uint64_t LoaderGameModuleBase(LoaderHandle) { return global_gameModuleBase; }
LOADER_EXPORT uint64_t LoaderGameModuleSize(LoaderHandle) { return global_gameModuleSize; }
LOADER_EXPORT uint64_t LoaderGameTextBase(LoaderHandle)   { return global_gameTextBase; }
LOADER_EXPORT uint64_t LoaderGameTextSize(LoaderHandle)   { return global_gameTextSize; }
LOADER_EXPORT uint32_t LoaderGameTimeDateStamp(LoaderHandle) { return global_gameTimeDateStamp; }
LOADER_EXPORT uint32_t LoaderGameCheckSum(LoaderHandle)   { return global_gameCheckSum; }
LOADER_EXPORT const char* LoaderGameExeName(LoaderHandle) { return global_exeName; }

LOADER_EXPORT uint32_t LoaderGameFileVersion(LoaderHandle, int index) {
    return (index >= 0 && index < 4) ? global_gameFileVersion[index] : 0;
}



static char global_modFolder[MAX_PATH];

LOADER_EXPORT const char* LoaderGameFolder(LoaderHandle)    { return global_gameDir; }
LOADER_EXPORT const char* LoaderPluginsFolder(LoaderHandle) { return global_modsDir; }
LOADER_EXPORT const char* LoaderModFolder(LoaderHandle)     { return global_modFolder; }
LOADER_EXPORT const char* LoaderLogsFolder(LoaderHandle)    { return global_modFolder; }
LOADER_EXPORT const char* LoaderConfigFolder(LoaderHandle)  { return global_modFolder; }
LOADER_EXPORT const char* LoaderCacheFolder(LoaderHandle)   { return global_modFolder; }





struct SavedRegisters {
    uint64_t rax, rcx, rdx, rbx, rbp, rsi, rdi;
    uint64_t r8, r9, r10, r11, r12, r13, r14, r15;
};
static_assert(sizeof(SavedRegisters) == 15 * 8, "must match the 15 pushes");

#define LOADER_HOOK_SLOT_COUNT   256
#define LOADER_MAX_DISPLACED     16
#define LOADER_MAX_SUBSCRIBERS   128
#define LOADER_SMALLEST_POINTER  0x10000ull

#define LOADER_HOOK_STUB_LIST LOADER_X(00,0) LOADER_X(01,1) LOADER_X(02,2) LOADER_X(03,3) LOADER_X(04,4) LOADER_X(05,5) \
   LOADER_X(06,6) LOADER_X(07,7) LOADER_X(08,8) LOADER_X(09,9) LOADER_X(10,10) LOADER_X(11,11) LOADER_X(12,12) LOADER_X(13,13) \
   LOADER_X(14,14) LOADER_X(15,15) LOADER_X(16,16) LOADER_X(17,17) LOADER_X(18,18) LOADER_X(19,19) LOADER_X(20,20) LOADER_X(21,21) \
   LOADER_X(22,22) LOADER_X(23,23) LOADER_X(24,24) LOADER_X(25,25) LOADER_X(26,26) LOADER_X(27,27) LOADER_X(28,28) LOADER_X(29,29) \
   LOADER_X(30,30) LOADER_X(31,31) LOADER_X(32,32) LOADER_X(33,33) LOADER_X(34,34) LOADER_X(35,35) LOADER_X(36,36) LOADER_X(37,37) \
   LOADER_X(38,38) LOADER_X(39,39) LOADER_X(40,40) LOADER_X(41,41) LOADER_X(42,42) LOADER_X(43,43) LOADER_X(44,44) LOADER_X(45,45) \
   LOADER_X(46,46) LOADER_X(47,47) LOADER_X(48,48) LOADER_X(49,49) LOADER_X(50,50) LOADER_X(51,51) LOADER_X(52,52) LOADER_X(53,53) \
   LOADER_X(54,54) LOADER_X(55,55) LOADER_X(56,56) LOADER_X(57,57) LOADER_X(58,58) LOADER_X(59,59) LOADER_X(60,60) LOADER_X(61,61) \
   LOADER_X(62,62) LOADER_X(63,63) LOADER_X(64,64) LOADER_X(65,65) LOADER_X(66,66) LOADER_X(67,67) LOADER_X(68,68) LOADER_X(69,69) \
   LOADER_X(70,70) LOADER_X(71,71) LOADER_X(72,72) LOADER_X(73,73) LOADER_X(74,74) LOADER_X(75,75) LOADER_X(76,76) LOADER_X(77,77) \
   LOADER_X(78,78) LOADER_X(79,79) LOADER_X(80,80) LOADER_X(81,81) LOADER_X(82,82) LOADER_X(83,83) LOADER_X(84,84) LOADER_X(85,85) \
   LOADER_X(86,86) LOADER_X(87,87) LOADER_X(88,88) LOADER_X(89,89) LOADER_X(90,90) LOADER_X(91,91) LOADER_X(92,92) LOADER_X(93,93) \
   LOADER_X(94,94) LOADER_X(95,95) LOADER_X(96,96) LOADER_X(97,97) LOADER_X(98,98) LOADER_X(99,99) LOADER_X(100,100) \
   LOADER_X(101,101) LOADER_X(102,102) LOADER_X(103,103) LOADER_X(104,104) LOADER_X(105,105) LOADER_X(106,106) \
   LOADER_X(107,107) LOADER_X(108,108) LOADER_X(109,109) LOADER_X(110,110) LOADER_X(111,111) LOADER_X(112,112) \
   LOADER_X(113,113) LOADER_X(114,114) LOADER_X(115,115) LOADER_X(116,116) LOADER_X(117,117) LOADER_X(118,118) \
   LOADER_X(119,119) LOADER_X(120,120) LOADER_X(121,121) LOADER_X(122,122) LOADER_X(123,123) LOADER_X(124,124) \
   LOADER_X(125,125) LOADER_X(126,126) LOADER_X(127,127) LOADER_X(128,128) LOADER_X(129,129) LOADER_X(130,130) \
   LOADER_X(131,131) LOADER_X(132,132) LOADER_X(133,133) LOADER_X(134,134) LOADER_X(135,135) LOADER_X(136,136) \
   LOADER_X(137,137) LOADER_X(138,138) LOADER_X(139,139) LOADER_X(140,140) LOADER_X(141,141) LOADER_X(142,142) \
   LOADER_X(143,143) LOADER_X(144,144) LOADER_X(145,145) LOADER_X(146,146) LOADER_X(147,147) LOADER_X(148,148) \
   LOADER_X(149,149) LOADER_X(150,150) LOADER_X(151,151) LOADER_X(152,152) LOADER_X(153,153) LOADER_X(154,154) \
   LOADER_X(155,155) LOADER_X(156,156) LOADER_X(157,157) LOADER_X(158,158) LOADER_X(159,159) LOADER_X(160,160) \
   LOADER_X(161,161) LOADER_X(162,162) LOADER_X(163,163) LOADER_X(164,164) LOADER_X(165,165) LOADER_X(166,166) \
   LOADER_X(167,167) LOADER_X(168,168) LOADER_X(169,169) LOADER_X(170,170) LOADER_X(171,171) LOADER_X(172,172) \
   LOADER_X(173,173) LOADER_X(174,174) LOADER_X(175,175) LOADER_X(176,176) LOADER_X(177,177) LOADER_X(178,178) \
   LOADER_X(179,179) LOADER_X(180,180) LOADER_X(181,181) LOADER_X(182,182) LOADER_X(183,183) LOADER_X(184,184) \
   LOADER_X(185,185) LOADER_X(186,186) LOADER_X(187,187) LOADER_X(188,188) LOADER_X(189,189) LOADER_X(190,190) \
   LOADER_X(191,191) LOADER_X(192,192) LOADER_X(193,193) LOADER_X(194,194) LOADER_X(195,195) LOADER_X(196,196) \
   LOADER_X(197,197) LOADER_X(198,198) LOADER_X(199,199) LOADER_X(200,200) LOADER_X(201,201) LOADER_X(202,202) \
   LOADER_X(203,203) LOADER_X(204,204) LOADER_X(205,205) LOADER_X(206,206) LOADER_X(207,207) LOADER_X(208,208) \
   LOADER_X(209,209) LOADER_X(210,210) LOADER_X(211,211) LOADER_X(212,212) LOADER_X(213,213) LOADER_X(214,214) \
   LOADER_X(215,215) LOADER_X(216,216) LOADER_X(217,217) LOADER_X(218,218) LOADER_X(219,219) LOADER_X(220,220) \
   LOADER_X(221,221) LOADER_X(222,222) LOADER_X(223,223) LOADER_X(224,224) LOADER_X(225,225) LOADER_X(226,226) \
   LOADER_X(227,227) LOADER_X(228,228) LOADER_X(229,229) LOADER_X(230,230) LOADER_X(231,231) LOADER_X(232,232) \
   LOADER_X(233,233) LOADER_X(234,234) LOADER_X(235,235) LOADER_X(236,236) LOADER_X(237,237) LOADER_X(238,238) \
   LOADER_X(239,239) LOADER_X(240,240) LOADER_X(241,241) LOADER_X(242,242) LOADER_X(243,243) LOADER_X(244,244) \
   LOADER_X(245,245) LOADER_X(246,246) LOADER_X(247,247) LOADER_X(248,248) LOADER_X(249,249) LOADER_X(250,250) \
   LOADER_X(251,251) LOADER_X(252,252) LOADER_X(253,253) LOADER_X(254,254) LOADER_X(255,255)

extern "C" {
#define LOADER_X(tag, n)                               \
    void hookStub##tag();                       \
    extern void*    global_hookCallback##tag;   \
    extern uint64_t global_returnAddress##tag;
LOADER_HOOK_STUB_LIST
#undef LOADER_X
}

struct HookSubscriber {
    LoaderHookCallback callback;
    void*              user;
    const char*        name;
    const void*        from;
};

struct HookSlot {
    uint64_t           stub;
    void**             callback;
    uint64_t*          returnAddress;
    const char*        name;
    uint8_t*           patchedAt;
    uint8_t            originalBytes[LOADER_MAX_DISPLACED];
    uint8_t            patchBytes[LOADER_MAX_DISPLACED];
    int                originalLength;
    HookSubscriber     subscriber[LOADER_MAX_SUBSCRIBERS];
    volatile LONG      subscribers;
    RUNTIME_FUNCTION*  unwindTable;
};

static HookSlot global_hookSlots[LOADER_HOOK_SLOT_COUNT];
static int      global_hookSlotsReady = 0;
static CRITICAL_SECTION global_hookLock;

static __forceinline void dispatchSlot(int slot, SavedRegisters* regs) {
    HookSlot* s = &global_hookSlots[slot];
    const LONG count = s->subscribers;
    for (LONG i = 0; i < count; ++i)
        if (s->subscriber[i].callback)
            s->subscriber[i].callback(regs, s->subscriber[i].user);
}

#define LOADER_X(tag, n) \
    static void dispatch##tag(SavedRegisters* r) { dispatchSlot(n, r); }
LOADER_HOOK_STUB_LIST
#undef LOADER_X

static uint64_t global_dispatchers[LOADER_HOOK_SLOT_COUNT];

static void prepareHookSlots() {
    if (global_hookSlotsReady) return;
    memset(global_hookSlots, 0, sizeof(global_hookSlots));
#define LOADER_X(tag, n)                                                    \
    global_hookSlots[n].stub = (uint64_t)&hookStub##tag;             \
    global_hookSlots[n].callback = &global_hookCallback##tag;        \
    global_hookSlots[n].returnAddress = &global_returnAddress##tag;  \
    global_dispatchers[n] = (uint64_t)&dispatch##tag;                \
    *global_hookSlots[n].callback = (void*)&dispatch##tag;
LOADER_HOOK_STUB_LIST
#undef LOADER_X
    InitializeCriticalSection(&global_hookLock);
    global_hookSlotsReady = 1;
}

static int slotForFunction(const char* name) {
    for (int i = 0; i < LOADER_HOOK_SLOT_COUNT; ++i) {
        const HookSlot* s = &global_hookSlots[i];
        if (!s->patchedAt) continue;
        if (s->name && strcmp(s->name, name) == 0) return i;
        const LONG count = s->subscribers;
        for (LONG k = 0; k < count; ++k)
            if (s->subscriber[k].name && strcmp(s->subscriber[k].name, name) == 0)
                return i;
    }
    return -1;
}

static int slotForAddress(const uint8_t* address) {
    for (int i = 0; i < LOADER_HOOK_SLOT_COUNT; ++i)
        if (global_hookSlots[i].patchedAt == address) return i;
    return -1;
}

static int slotOverlapping(const uint8_t* address, size_t length) {
    for (int i = 0; i < LOADER_HOOK_SLOT_COUNT; ++i) {
        const HookSlot* s = &global_hookSlots[i];
        if (s->patchedAt && s->patchedAt < address + length
            && address < s->patchedAt + s->originalLength)
            return i;
    }
    return -1;
}

static void hookPlugins(int slot, char* out, size_t room) {
    const HookSlot* s = &global_hookSlots[slot];
    uint64_t bases[LOADER_MAX_SUBSCRIBERS];
    int count = 0;
    const LONG subscribers = s->subscribers;
    for (LONG i = 0; i < subscribers && i < LOADER_MAX_SUBSCRIBERS; ++i) {
        char one[MAX_PATH];
        uint64_t base = 0;
        if (!s->subscriber[i].from
            || !moduleOf((uint64_t)s->subscriber[i].from, one, sizeof(one), &base))
            formatInto(one, sizeof(one), "%s", "a plugin");
        int seen = 0;
        for (int k = 0; k < count && !seen; ++k)
            seen = bases[k] == base;
        if (seen) continue;
        bases[count] = base;
        if (count == 0) {
            formatInto(out, room, "placed by %s", one);
        } else {
            const size_t used = strlen(out);
            _snprintf_s(out + used, room - used, _TRUNCATE, "%s%s",
                        count == 1 ? ", joined by " : ", ", one);
        }
        ++count;
    }
    if (!count) formatInto(out, room, "%s", "with no subscriber");
}

static void writeHookLine(const void* from, const char* fmt, ...) {
    char plugin[MAX_PATH];
    pluginOf(from, plugin, sizeof(plugin));
    va_list ap;
    va_start(ap, fmt);
    logRaw(plugin, fmt, ap);
    va_end(ap);
}

static int refuseOverlap(const char* name, const uint8_t* address,
                         int length, const void* from) {
    const int overlapped = slotOverlapping(address, (size_t)length);
    if (overlapped < 0) return 0;
    char plugins[LOADER_LOG_LINE_MOST / 2];
    hookPlugins(overlapped, plugins, sizeof(plugins));
    writeHookLine(from, "hook refused for %s: the %d byte(s) its jump would "
                  "replace overlap the loader's own jump for %s (%s)", name,
                  length, global_hookSlots[overlapped].name, plugins);
    return 1;
}

static int freeSlot() {
    for (int i = 0; i < LOADER_HOOK_SLOT_COUNT; ++i)
        if (!global_hookSlots[i].patchedAt) return i;
    return -1;
}

static uint8_t* allocNear(uint8_t* anchor, size_t size) {
    SYSTEM_INFO si; GetSystemInfo(&si);
    const uintptr_t gran = si.dwAllocationGranularity;
    uintptr_t start = (uintptr_t)anchor;
    for (int dir = 0; dir < 2; ++dir)
        for (uintptr_t off = gran; off < 0x70000000ull; off += gran) {
            if (dir == 0 && off > start) break;
            uintptr_t addr = dir == 0 ? start - off : start + off;
            void* p = VirtualAlloc((void*)(addr & ~(gran - 1)), size,
                                   MEM_RESERVE | MEM_COMMIT,
                                   PAGE_EXECUTE_READWRITE);
            if (p) return (uint8_t*)p;
        }
    return nullptr;
}

static size_t writeAbsoluteJump(uint8_t* at, uint64_t target) {
    size_t n = 0;
    at[n++] = 0x50;
    at[n++] = 0x48; at[n++] = 0xB8;
    memcpy(at + n, &target, 8); n += 8;
    at[n++] = 0x48; at[n++] = 0x87; at[n++] = 0x04; at[n++] = 0x24;
    at[n++] = 0xC3;
    return n;
}

struct MovedInstruction {
    int length;
    int ripDisplacement;
    int endsFlow;
};

static int measureOperands(const uint8_t* p, int i, int immediate,
                           MovedInstruction* out) {
    const uint8_t modrm = p[i++];
    const int mod = (modrm >> 6) & 3;
    const int rm  = modrm & 7;

    if (mod != 3) {
        if (rm == 4) {
            const uint8_t sib = p[i++];
            if (mod == 0 && (sib & 7) == 5) i += 4;
        } else if (mod == 0 && rm == 5) {
            out->ripDisplacement = i;
            i += 4;
        }
        if (mod == 1) i += 1;
        else if (mod == 2) i += 4;
    }
    i += immediate;
    out->length = i;
    return 1;
}

struct VexOpcodeRange {
    uint8_t map;
    uint8_t first;
    uint8_t last;
    uint8_t prefixes;
    uint8_t immediate;
};

static const uint8_t vexPrefixNone = 1;
static const uint8_t vexPrefix66   = 2;
static const uint8_t vexPrefixF3   = 4;
static const uint8_t vexPrefixF2   = 8;
static const uint8_t vexPrefixAny  = 15;

static const VexOpcodeRange vexOpcodes[] = {
    { 1, 0x10, 0x12, vexPrefixAny, 0 },
    { 1, 0x13, 0x15, vexPrefixNone | vexPrefix66, 0 },
    { 1, 0x16, 0x16, vexPrefixNone | vexPrefix66 | vexPrefixF3, 0 },
    { 1, 0x17, 0x17, vexPrefixNone | vexPrefix66, 0 },
    { 1, 0x28, 0x29, vexPrefixNone | vexPrefix66, 0 },
    { 1, 0x2A, 0x2A, vexPrefixF3 | vexPrefixF2, 0 },
    { 1, 0x2B, 0x2B, vexPrefixNone | vexPrefix66, 0 },
    { 1, 0x2C, 0x2D, vexPrefixF3 | vexPrefixF2, 0 },
    { 1, 0x2E, 0x2F, vexPrefixNone | vexPrefix66, 0 },
    { 1, 0x50, 0x50, vexPrefixNone | vexPrefix66, 0 },
    { 1, 0x51, 0x51, vexPrefixAny, 0 },
    { 1, 0x52, 0x53, vexPrefixNone | vexPrefixF3, 0 },
    { 1, 0x54, 0x57, vexPrefixNone | vexPrefix66, 0 },
    { 1, 0x58, 0x5A, vexPrefixAny, 0 },
    { 1, 0x5B, 0x5B, vexPrefixNone | vexPrefix66 | vexPrefixF3, 0 },
    { 1, 0x5C, 0x5F, vexPrefixAny, 0 },
    { 1, 0x60, 0x6E, vexPrefix66, 0 },
    { 1, 0x6F, 0x6F, vexPrefix66 | vexPrefixF3, 0 },
    { 1, 0x70, 0x70, vexPrefix66 | vexPrefixF3 | vexPrefixF2, 1 },
    { 1, 0x71, 0x73, vexPrefix66, 1 },
    { 1, 0x74, 0x76, vexPrefix66, 0 },
    { 1, 0x77, 0x77, vexPrefixNone, 0 },
    { 1, 0x7C, 0x7D, vexPrefix66 | vexPrefixF2, 0 },
    { 1, 0x7E, 0x7F, vexPrefix66 | vexPrefixF3, 0 },
    { 1, 0xAE, 0xAE, vexPrefixNone, 0 },
    { 1, 0xC2, 0xC2, vexPrefixAny, 1 },
    { 1, 0xC4, 0xC5, vexPrefix66, 1 },
    { 1, 0xC6, 0xC6, vexPrefixNone | vexPrefix66, 1 },
    { 1, 0xD0, 0xD0, vexPrefix66 | vexPrefixF2, 0 },
    { 1, 0xD1, 0xE5, vexPrefix66, 0 },
    { 1, 0xE6, 0xE6, vexPrefix66 | vexPrefixF3 | vexPrefixF2, 0 },
    { 1, 0xE7, 0xEF, vexPrefix66, 0 },
    { 1, 0xF0, 0xF0, vexPrefixF2, 0 },
    { 1, 0xF1, 0xFE, vexPrefix66, 0 },
    { 2, 0x00, 0x0F, vexPrefix66, 0 },
    { 2, 0x13, 0x13, vexPrefix66, 0 },
    { 2, 0x16, 0x1A, vexPrefix66, 0 },
    { 2, 0x1C, 0x1E, vexPrefix66, 0 },
    { 2, 0x20, 0x25, vexPrefix66, 0 },
    { 2, 0x28, 0x2F, vexPrefix66, 0 },
    { 2, 0x30, 0x41, vexPrefix66, 0 },
    { 2, 0x45, 0x47, vexPrefix66, 0 },
    { 2, 0x50, 0x53, vexPrefix66, 0 },
    { 2, 0x58, 0x5A, vexPrefix66, 0 },
    { 2, 0x78, 0x79, vexPrefix66, 0 },
    { 2, 0x8C, 0x8C, vexPrefix66, 0 },
    { 2, 0x8E, 0x8E, vexPrefix66, 0 },
    { 2, 0x90, 0x93, vexPrefix66, 0 },
    { 2, 0x96, 0x9F, vexPrefix66, 0 },
    { 2, 0xA6, 0xAF, vexPrefix66, 0 },
    { 2, 0xB6, 0xBF, vexPrefix66, 0 },
    { 2, 0xCF, 0xCF, vexPrefix66, 0 },
    { 2, 0xDB, 0xDF, vexPrefix66, 0 },
    { 2, 0xF2, 0xF3, vexPrefixNone, 0 },
    { 2, 0xF5, 0xF5, vexPrefixNone | vexPrefixF3 | vexPrefixF2, 0 },
    { 2, 0xF6, 0xF6, vexPrefixF2, 0 },
    { 2, 0xF7, 0xF7, vexPrefixAny, 0 },
    { 3, 0x00, 0x02, vexPrefix66, 1 },
    { 3, 0x04, 0x06, vexPrefix66, 1 },
    { 3, 0x08, 0x0F, vexPrefix66, 1 },
    { 3, 0x14, 0x19, vexPrefix66, 1 },
    { 3, 0x1D, 0x1D, vexPrefix66, 1 },
    { 3, 0x20, 0x22, vexPrefix66, 1 },
    { 3, 0x38, 0x39, vexPrefix66, 1 },
    { 3, 0x40, 0x42, vexPrefix66, 1 },
    { 3, 0x44, 0x44, vexPrefix66, 1 },
    { 3, 0x46, 0x46, vexPrefix66, 1 },
    { 3, 0x4A, 0x4C, vexPrefix66, 1 },
    { 3, 0x60, 0x63, vexPrefix66, 1 },
    { 3, 0xCE, 0xCF, vexPrefix66, 1 },
    { 3, 0xDF, 0xDF, vexPrefix66, 1 },
    { 3, 0xF0, 0xF0, vexPrefixF2, 1 },
};

static int decodeVexInstruction(const uint8_t* p, int i,
                                MovedInstruction* out) {
    int map = 1;
    int pp = 0;
    if (p[i] == 0xC4) {
        map = p[i + 1] & 0x1F;
        pp = p[i + 2] & 3;
        i += 3;
    } else {
        pp = p[i + 1] & 3;
        i += 2;
    }
    const uint8_t op = p[i++];

    for (size_t k = 0; k < sizeof(vexOpcodes) / sizeof(vexOpcodes[0]); ++k) {
        const VexOpcodeRange* range = &vexOpcodes[k];
        if (range->map != map || op < range->first || op > range->last)
            continue;
        if (!(range->prefixes & (1 << pp))) return 0;
        if (map == 1 && op == 0x77) {
            out->length = i;
            return 1;
        }
        return measureOperands(p, i, range->immediate, out);
    }
    return 0;
}


static int decodeInstruction(const uint8_t* p, MovedInstruction* out) {
    int i = 0;
    out->length = 0;
    out->ripDisplacement = -1;
    out->endsFlow = 0;

    int operandSize32 = 1;
    int operandSize64 = 0;
    int vexAllowed = 1;
    for (;;) {
        const uint8_t prefix = p[i];
        if (prefix == 0x66) { operandSize32 = 0; vexAllowed = 0; ++i; continue; }
        if (prefix == 0xF2 || prefix == 0xF3) { vexAllowed = 0; ++i; continue; }
        if (prefix == 0x67
            || prefix == 0x2E || prefix == 0x36 || prefix == 0x3E
            || prefix == 0x26 || prefix == 0x64 || prefix == 0x65) {
            ++i; continue;
        }
        break;
    }
    if (p[i] == 0xC4 || p[i] == 0xC5)
        return vexAllowed ? decodeVexInstruction(p, i, out) : 0;
    if ((p[i] & 0xF0) == 0x40) {
        if (p[i] & 0x08) {
            operandSize32 = 1;
            operandSize64 = 1;
        }
        ++i;
    }

    uint8_t op = p[i++];

    if ((op >= 0x50 && op <= 0x5F) || op == 0x90 || op == 0x99 || op == 0x98) {
        out->length = i;
        return 1;
    }
    if (op == 0x6A) { out->length = i + 1; return 1; }
    if (op == 0x68) { out->length = i + (operandSize32 ? 4 : 2); return 1; }
    if (op >= 0xB0 && op <= 0xB7) { out->length = i + 1; return 1; }
    if (op >= 0xB8 && op <= 0xBF) {
        out->length = i + (operandSize64 ? 8 : operandSize32 ? 4 : 2);
        return 1;
    }
    if (op == 0xE9) {
        if (!operandSize32) return 0;
        out->ripDisplacement = i;
        out->length = i + 4;
        out->endsFlow = 1;
        return 1;
    }

    int immediate = 0;

    if (op == 0x0F) {
        const uint8_t second = p[i++];
        switch (second) {
            case 0xAF:
            case 0xB6: case 0xB7:
            case 0xBE: case 0xBF:
            case 0xA3: case 0xAB: case 0xB3: case 0xBB:
                break;
            default:
                if (second >= 0x40 && second <= 0x4F) break;
                if (second >= 0x90 && second <= 0x9F) break;
                return 0;
        }
    } else {
        switch (op) {
            case 0x00: case 0x01: case 0x02: case 0x03:
            case 0x08: case 0x09: case 0x0A: case 0x0B:
            case 0x10: case 0x11: case 0x12: case 0x13:
            case 0x18: case 0x19: case 0x1A: case 0x1B:
            case 0x20: case 0x21: case 0x22: case 0x23:
            case 0x28: case 0x29: case 0x2A: case 0x2B:
            case 0x30: case 0x31: case 0x32: case 0x33:
            case 0x38: case 0x39: case 0x3A: case 0x3B:
            case 0x63:
            case 0x84: case 0x85:
            case 0x86: case 0x87:
            case 0x88: case 0x89: case 0x8A: case 0x8B:
            case 0x8D:
            case 0xD0: case 0xD1: case 0xD2: case 0xD3:
            case 0xFE:
                break;
            case 0xFF:
                if (((p[i] >> 3) & 7) == 2 || ((p[i] >> 3) & 7) == 3)
                    return 0;
                if (((p[i] >> 3) & 7) == 4 || ((p[i] >> 3) & 7) == 5)
                    out->endsFlow = 1;
                break;
            case 0x80: case 0x83:
            case 0xC0: case 0xC1:
            case 0xC6:
                immediate = 1;
                break;
            case 0x81:
            case 0xC7:
                immediate = operandSize32 ? 4 : 2;
                break;
            case 0xF6:
                immediate = ((p[i] >> 3) & 7) <= 1 ? 1 : 0;
                break;
            case 0xF7:
                immediate = ((p[i] >> 3) & 7) <= 1
                          ? (operandSize32 ? 4 : 2) : 0;
                break;
            default:
                return 0;
        }
    }

    return measureOperands(p, i, immediate, out);
}

#define LOADER_MAX_MOVED 8

struct MovedPrologue {
    int              total;
    int              count;
    int              offset[LOADER_MAX_MOVED];
    MovedInstruction part[LOADER_MAX_MOVED];
};

static int movablePrologue(const uint8_t* p, MovedPrologue* out) {
    out->total = 0;
    out->count = 0;
    while (out->total < 5) {
        if (out->count >= LOADER_MAX_MOVED) return 0;
        if (out->count && out->part[out->count - 1].endsFlow) return 0;
        MovedInstruction one;
        if (!decodeInstruction(p + out->total, &one) || one.length <= 0) return 0;
        out->offset[out->count] = out->total;
        out->part[out->count] = one;
        out->total += one.length;
        ++out->count;
    }
    return out->total;
}

static int firstInstructionLength(const uint8_t* p) {
    MovedPrologue moved;
    return movablePrologue(p, &moved);
}

#define LOADER_MAX_HELD_THREADS 256

struct HeldThreads {
    HANDLE handle[LOADER_MAX_HELD_THREADS];
    int    count;
};

static void releaseThreads(HeldThreads* held) {
    for (int i = 0; i < held->count; ++i) {
        ResumeThread(held->handle[i]);
        CloseHandle(held->handle[i]);
    }
    held->count = 0;
}

static int holdThreads(HeldThreads* held, const uint8_t* span, int length) {
    held->count = 0;
    const DWORD mine = GetCurrentThreadId();
    const DWORD process = GetCurrentProcessId();

    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return 0;

    THREADENTRY32 entry;
    entry.dwSize = sizeof(entry);
    int inTheWay = 0;
    if (Thread32First(snapshot, &entry)) {
        do {
            if (entry.th32OwnerProcessID != process) continue;
            if (entry.th32ThreadID == mine) continue;
            if (held->count >= LOADER_MAX_HELD_THREADS) break;
            HANDLE one = OpenThread(
                THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION,
                FALSE, entry.th32ThreadID);
            if (!one) continue;
            if (SuspendThread(one) == (DWORD)-1) { CloseHandle(one); continue; }
            held->handle[held->count++] = one;

            CONTEXT where;
            memset(&where, 0, sizeof(where));
            where.ContextFlags = CONTEXT_CONTROL;
            if (GetThreadContext(one, &where)) {
                const uint8_t* at = (const uint8_t*)where.Rip;
                if (at >= span && at < span + length) inTheWay = 1;
            }
        } while (Thread32Next(snapshot, &entry));
    }
    CloseHandle(snapshot);

    if (inTheWay) { releaseThreads(held); return 0; }
    return 1;
}






#define LOADER_HOOK_PAGE_BYTES     0x1000
#define LOADER_RESUME_AT           0x20
#define LOADER_FUNCTION_TABLE_AT   0x40
#define LOADER_UNWIND_DATA_AT      (LOADER_FUNCTION_TABLE_AT \
                                    + LOADER_MAX_MOVED * sizeof(RUNTIME_FUNCTION))
#define LOADER_UNWIND_VERSION      1
#define LOADER_UNWIND_CHAIN_MOST   8
#define LOADER_UNWIND_SLOTS_MOST   255
#define LOADER_EPILOGUE_BYTES      64
#define LOADER_EPILOGUE_POPS_MOST  16

static_assert(LOADER_UNWIND_DATA_AT <= 0xA0, "the function table must end by +0A0h");

enum UnwindOperation {
    LOADER_UNWIND_PUSH_NONVOLATILE = 0,
    LOADER_UNWIND_ALLOCATE_LARGE   = 1,
    LOADER_UNWIND_ALLOCATE_SMALL   = 2,
    LOADER_UNWIND_SET_FRAME        = 3,
    LOADER_UNWIND_SAVE_NONVOLATILE = 4,
    LOADER_UNWIND_SAVE_FAR         = 5,
    LOADER_UNWIND_SAVE_XMM         = 8,
    LOADER_UNWIND_SAVE_XMM_FAR     = 9,
    LOADER_UNWIND_MACHINE_FRAME    = 10
};

static int bytesBeforeLoader(const unsigned char* address, size_t length,
                             unsigned char* out, int patchesToo);
static int copyReadable(uint64_t address, void* out, size_t size);
static int canRead(const unsigned char* first, size_t size);

static int unwindCodeSlots(int operation, int information) {
    switch (operation) {
        case LOADER_UNWIND_PUSH_NONVOLATILE:
        case LOADER_UNWIND_ALLOCATE_SMALL:
        case LOADER_UNWIND_SET_FRAME:
        case LOADER_UNWIND_MACHINE_FRAME:    return 1;
        case LOADER_UNWIND_ALLOCATE_LARGE:   return information ? 3 : 2;
        case LOADER_UNWIND_SAVE_NONVOLATILE:
        case LOADER_UNWIND_SAVE_XMM:         return 2;
        case LOADER_UNWIND_SAVE_FAR:
        case LOADER_UNWIND_SAVE_XMM_FAR:     return 3;
        default:                             return 0;
    }
}

static uint16_t unwindSlot(int offset, int operation, int information) {
    return (uint16_t)(offset | (operation << 8) | (information << 12));
}

static int allocationSlots(uint64_t size, uint16_t* slots) {
    if (size % 8 == 0 && size >= 8 && size <= 128) {
        slots[0] = unwindSlot(0, LOADER_UNWIND_ALLOCATE_SMALL, (int)(size / 8 - 1));
        return 1;
    }
    if (size % 8 == 0 && size / 8 <= 0xFFFF) {
        slots[0] = unwindSlot(0, LOADER_UNWIND_ALLOCATE_LARGE, 0);
        slots[1] = (uint16_t)(size / 8);
        return 2;
    }
    if (size > 0xFFFFFFFFull) return 0;
    slots[0] = unwindSlot(0, LOADER_UNWIND_ALLOCATE_LARGE, 1);
    slots[1] = (uint16_t)(size & 0xFFFF);
    slots[2] = (uint16_t)(size >> 16);
    return 3;
}

static const RUNTIME_FUNCTION* directEntry(uint64_t imageBase,
                                           const RUNTIME_FUNCTION* entry) {
    for (int step = 0; entry && (entry->UnwindData & 1u); ++step) {
        if (step >= LOADER_UNWIND_CHAIN_MOST) return nullptr;
        entry = (const RUNTIME_FUNCTION*)(imageBase + (entry->UnwindData & ~1u));
    }
    return entry;
}

static const uint8_t* unwindInfoOf(uint64_t imageBase,
                                   const RUNTIME_FUNCTION* entry) {
    const uint8_t* info = (const uint8_t*)(imageBase + entry->UnwindData);
    return (info[0] & 7) == LOADER_UNWIND_VERSION ? info : nullptr;
}

static const RUNTIME_FUNCTION* chainedEntry(const uint8_t* info) {
    return (const RUNTIME_FUNCTION*)(info + 4 + ((info[2] + 1) & ~1) * 2);
}

static const RUNTIME_FUNCTION* firstEntryOf(uint64_t imageBase,
                                            const RUNTIME_FUNCTION* entry) {
    for (int step = 0; entry; ++step) {
        if (step >= LOADER_UNWIND_CHAIN_MOST) return nullptr;
        entry = directEntry(imageBase, entry);
        if (!entry) return nullptr;
        const uint8_t* info = (const uint8_t*)(imageBase + entry->UnwindData);
        if (!(((info[0] >> 3) & UNW_FLAG_CHAININFO))) return entry;
        entry = chainedEntry(info);
    }
    return nullptr;
}

struct UnwindSpace {
    uint8_t* page;
    uint32_t used;
    uint32_t end;
};

static uint8_t* unwindRoom(UnwindSpace* space, uint32_t size) {
    const uint32_t at = (space->used + 3u) & ~3u;
    if (at > space->end || space->end - at < size) return nullptr;
    space->used = at + size;
    return space->page + at;
}

static uint32_t writeUnwindInfo(UnwindSpace* space, int flags, uint8_t frame,
                                const uint16_t* slots, int count,
                                uint32_t chain) {
    const uint32_t codeBytes = (uint32_t)((count + 1) & ~1) * 2;
    const int chained = (flags & UNW_FLAG_CHAININFO) != 0;
    uint8_t* info = unwindRoom(space, 4 + codeBytes
                                      + (chained ? sizeof(RUNTIME_FUNCTION) : 0));
    if (!info) return 0;
    info[0] = (uint8_t)(LOADER_UNWIND_VERSION | (flags << 3));
    info[1] = 0;
    info[2] = (uint8_t)count;
    info[3] = frame;
    memset(info + 4, 0, codeBytes);
    memcpy(info + 4, slots, (size_t)count * 2);
    if (chained) {
        RUNTIME_FUNCTION link;
        link.BeginAddress = 0;
        link.EndAddress = space->end;
        link.UnwindData = chain;
        memcpy(info + 4 + codeBytes, &link, sizeof(link));
    }
    return (uint32_t)(info - space->page);
}

static uint32_t copyUnwindChain(UnwindSpace* space, uint64_t imageBase,
                                const RUNTIME_FUNCTION* entry, int depth) {
    if (depth >= LOADER_UNWIND_CHAIN_MOST) return 0;
    entry = directEntry(imageBase, entry);
    const uint8_t* info = entry ? unwindInfoOf(imageBase, entry) : nullptr;
    if (!info) return 0;
    const int count = info[2];
    const int chained = (info[0] >> 3) & UNW_FLAG_CHAININFO;
    uint32_t parent = 0;
    if (chained) {
        parent = copyUnwindChain(space, imageBase, chainedEntry(info), depth + 1);
        if (!parent) return 0;
    }
    uint16_t slots[LOADER_UNWIND_SLOTS_MOST];
    memcpy(slots, info + 4, (size_t)count * 2);
    for (int k = 0; k < count;) {
        const int taken = unwindCodeSlots(info[5 + 2 * k] & 15, info[5 + 2 * k] >> 4);
        if (!taken || k + taken > count) return 0;
        slots[k] &= 0xFF00;
        k += taken;
    }
    return writeUnwindInfo(space, chained ? UNW_FLAG_CHAININFO : 0, info[3],
                           slots, count, parent);
}

static int jumpLeavesFunction(uint64_t target, uint64_t imageBase,
                              const RUNTIME_FUNCTION* entry,
                              const uint8_t* info) {
    const uint64_t begin = imageBase + entry->BeginAddress;
    const uint64_t end = imageBase + entry->EndAddress;
    if (target >= begin && target < end)
        return target == begin && !((info[0] >> 3) & UNW_FLAG_CHAININFO);
    const RUNTIME_FUNCTION* first = firstEntryOf(imageBase, entry);
    DWORD64 targetBase = 0;
    const RUNTIME_FUNCTION* there = RtlLookupFunctionEntry(target, &targetBase,
                                                           nullptr);
    const RUNTIME_FUNCTION* targetFirst = there ? firstEntryOf(targetBase, there)
                                                : nullptr;
    if (!first || !targetFirst || targetBase != imageBase
        || targetFirst->BeginAddress != first->BeginAddress)
        return 1;
    return target == imageBase + first->BeginAddress;
}

static int epilogueSlots(const uint8_t* code, uint64_t address,
                         uint64_t imageBase, const RUNTIME_FUNCTION* entry,
                         const uint8_t* info, uint16_t* slots, int* count,
                         uint8_t* frame) {
    const size_t length = LOADER_EPILOGUE_BYTES;
    const int frameRegister = info[3] & 15;
    size_t at = 0;
    int64_t added = 0;
    int leaRegister = -1;
    int64_t leaDisplacement = 0;
    if (code[0] == 0x48 && code[1] == 0x83 && code[2] == 0xC4) {
        added = (int8_t)code[3];
        at = 4;
    } else if (code[0] == 0x48 && code[1] == 0x81 && code[2] == 0xC4) {
        int32_t value = 0;
        memcpy(&value, code + 3, 4);
        added = value;
        at = 7;
    } else if ((code[0] & 0xFE) == 0x48 && code[1] == 0x8D) {
        const int base = ((code[0] & 1) << 3) | (code[2] & 7);
        if (base != 0 && base == frameRegister) {
            if ((code[2] & 0xF8) == 0x60) {
                leaRegister = base;
                leaDisplacement = (int8_t)code[3];
                at = 4;
            } else if ((code[2] & 0xF8) == 0xA0) {
                int32_t value = 0;
                memcpy(&value, code + 3, 4);
                leaRegister = base;
                leaDisplacement = value;
                at = 7;
            }
        }
    }
    int pops[LOADER_EPILOGUE_POPS_MOST];
    int popCount = 0;
    for (;;) {
        int popped = -1;
        if (at < length && (code[at] & 0xF8) == 0x58) {
            popped = code[at] & 7;
            at += 1;
        } else if (at + 1 < length && (code[at] & 0xF0) == 0x40
                   && (code[at + 1] & 0xF8) == 0x58) {
            popped = ((code[at] & 1) << 3) | (code[at + 1] & 7);
            at += 2;
        }
        if (popped < 0) break;
        if (popCount >= LOADER_EPILOGUE_POPS_MOST) return 0;
        pops[popCount++] = popped;
    }
    int ends = 0;
    if (at + 7 > length) return 0;
    if (code[at] == 0xC3 || code[at] == 0xC2) ends = 1;
    else if (code[at] == 0xF3 && code[at + 1] == 0xC3) ends = 1;
    else if (code[at] == 0xEB || code[at] == 0xE9) {
        int64_t distance = 0;
        if (code[at] == 0xEB) {
            distance = 2 + (int8_t)code[at + 1];
        } else {
            int32_t value = 0;
            memcpy(&value, code + at + 1, 4);
            distance = 5 + (int64_t)value;
        }
        ends = jumpLeavesFunction(address + at + (uint64_t)distance, imageBase,
                                  entry, info);
    } else if (code[at] == 0xFF && code[at + 1] == 0x25) ends = 1;
    else if ((code[at] & 0xF0) == 0x40 && code[at + 1] == 0xFF
             && (code[at + 2] & 0x38) == 0x20) ends = 1;
    if (!ends) return 0;

    int used = 0;
    *frame = 0;
    if (leaRegister >= 0) {
        int sixteens = 0;
        if (leaDisplacement < 0) sixteens = (int)((-leaDisplacement + 15) / 16);
        if (sixteens > 15) return -1;
        *frame = (uint8_t)(leaRegister | (sixteens << 4));
        slots[used++] = unwindSlot(0, LOADER_UNWIND_SET_FRAME, 0);
        const int64_t rest = leaDisplacement + 16 * sixteens;
        if (rest > 0) {
            const int taken = allocationSlots((uint64_t)rest, slots + used);
            if (!taken) return -1;
            used += taken;
        }
    } else if (added < 0) {
        return -1;
    } else if (added > 0) {
        const int taken = allocationSlots((uint64_t)added, slots + used);
        if (!taken) return -1;
        used += taken;
    }
    for (int i = 0; i < popCount; ++i)
        slots[used++] = unwindSlot(0, LOADER_UNWIND_PUSH_NONVOLATILE, pops[i]);
    *count = used;
    return 1;
}

static uint32_t describeMovedInstruction(UnwindSpace* space, uint64_t imageBase,
                                         const RUNTIME_FUNCTION* entry,
                                         const uint8_t* info, uint32_t chain,
                                         uint64_t address, const uint8_t* code) {
    uint16_t slots[LOADER_UNWIND_SLOTS_MOST];
    int count = 0;
    uint8_t frame = 0;
    const int epilogue = epilogueSlots(code, address, imageBase, entry, info,
                                       slots, &count, &frame);
    if (epilogue < 0) return 0;
    if (epilogue > 0) return writeUnwindInfo(space, 0, frame, slots, count, 0);

    const uint64_t offset = address - (imageBase + entry->BeginAddress);
    const int chained = (info[0] >> 3) & UNW_FLAG_CHAININFO;
    int frameSet = 0;
    for (int k = 0; k < info[2];) {
        const int at = info[4 + 2 * k];
        const int operation = info[5 + 2 * k] & 15;
        const int taken = unwindCodeSlots(operation, info[5 + 2 * k] >> 4);
        if (!taken || k + taken > info[2]) return 0;
        if ((uint64_t)at <= offset) {
            memcpy(slots + count, info + 4 + 2 * k, (size_t)taken * 2);
            slots[count] &= 0xFF00;
            if (operation == LOADER_UNWIND_SET_FRAME) frameSet = 1;
            count += taken;
        }
        k += taken;
    }
    if (frameSet || chained || offset >= info[1]) frame = info[3];
    if (!(frame & 15)) frame = 0;
    return writeUnwindInfo(space, chained ? UNW_FLAG_CHAININFO : 0, frame,
                           slots, count, chain);
}

static int describeResumeBuffer(uint8_t* page, const uint8_t* site,
                                const MovedPrologue* moved,
                                RUNTIME_FUNCTION** table, const char** reason) {
    *table = nullptr;
    DWORD64 imageBase = 0;
    const RUNTIME_FUNCTION* entry =
        RtlLookupFunctionEntry((DWORD64)site, &imageBase, nullptr);
    if (!entry) return 1;
    entry = directEntry(imageBase, entry);
    const uint8_t* info = entry ? unwindInfoOf(imageBase, entry) : nullptr;
    if (!info) {
        *reason = "its function's unwind information is not of version 1";
        return 0;
    }
    UnwindSpace space = { page, (uint32_t)LOADER_UNWIND_DATA_AT,
                          LOADER_HOOK_PAGE_BYTES };
    uint32_t chain = 0;
    if ((info[0] >> 3) & UNW_FLAG_CHAININFO) {
        chain = copyUnwindChain(&space, imageBase, chainedEntry(info), 1);
        if (!chain) {
            *reason = "its function's chained unwind information could not be "
                      "copied";
            return 0;
        }
    }
    RUNTIME_FUNCTION* entries = (RUNTIME_FUNCTION*)(page + LOADER_FUNCTION_TABLE_AT);
    int made = 0;
    for (int i = 0; i < moved->count; ++i) {
        const uint8_t* from = site + moved->offset[i];
        uint8_t code[LOADER_EPILOGUE_BYTES];
        const int readable = bytesBeforeLoader(from, sizeof(code), code, 0);
        const uint32_t data = readable
            ? describeMovedInstruction(&space, imageBase, entry, info, chain,
                                       (uint64_t)from, code)
            : 0;
        if (!data) {
            if (i == 0) {
                *reason = "its first moved instruction's unwind state could not "
                          "be written";
                return 0;
            }
            continue;
        }
        entries[made].BeginAddress = LOADER_RESUME_AT + (DWORD)moved->offset[i];
        entries[made].EndAddress = LOADER_RESUME_AT
            + (DWORD)(i + 1 < moved->count ? moved->offset[i + 1] : moved->total);
        entries[made].UnwindData = data;
        ++made;
    }
    if (!RtlAddFunctionTable(entries, (DWORD)made, (DWORD64)page)) {
        *reason = "Windows did not take its function table";
        return 0;
    }
    *table = entries;
    return 1;
}

static void abandonHook(HookSlot* s, uint8_t* page) {
    if (s->unwindTable) RtlDeleteFunctionTable(s->unwindTable);
    s->unwindTable = nullptr;
    VirtualFree(page, 0, MEM_RELEASE);
    *s->returnAddress = 0;
    memset(s->originalBytes, 0, sizeof(s->originalBytes));
    s->originalLength = 0;
}


static int installEntryHook(int slot, const char* name,
                            const FunctionSite* site, int displacedLength,
                            int holdOthers, const void* from) {
    HookSlot* s = &global_hookSlots[slot];

    if (refuseOverlap(name, site->address, displacedLength, from)) return 0;
    if (displacedLength < 5 || displacedLength > LOADER_MAX_DISPLACED) {
        writeHookLine(from, "hook refused for %s: %d displaced byte(s); a jump "
                      "needs at least 5 and the slot holds at most %d", name,
                      displacedLength, LOADER_MAX_DISPLACED);
        return 0;
    }
    MovedPrologue moved;
    if (movablePrologue(site->address, &moved) != displacedLength) {
        writeHookLine(from, "hook refused for %s: the instructions where its "
                      "jump would go cannot be moved", name);
        return 0;
    }
    uint8_t* page = allocNear(site->address, LOADER_HOOK_PAGE_BYTES);
    if (!page) {
        writeHookLine(from, "hook refused for %s: no executable memory within "
                      "2GB of it", name);
        return 0;
    }
    uint8_t* thunk  = page;
    uint8_t* resume = page + LOADER_RESUME_AT;
    const int64_t reach = (int64_t)(thunk - (site->address + 5));
    if (reach < INT32_MIN || reach > INT32_MAX) {
        writeHookLine(from, "hook refused for %s: no executable memory within "
                      "2GB of it", name);
        VirtualFree(page, 0, MEM_RELEASE);
        return 0;
    }

    writeAbsoluteJump(thunk, s->stub);
    memcpy(resume, site->address, (size_t)displacedLength);

    const int64_t shift = (int64_t)(site->address - resume);
    for (int i = 0; i < moved.count; ++i) {
        const int at = moved.part[i].ripDisplacement;
        if (at < 0) continue;
        if (moved.offset[i] + at + 4 > displacedLength) continue;
        int32_t displacement = 0;
        memcpy(&displacement, resume + moved.offset[i] + at, 4);
        const int64_t wanted = (int64_t)displacement + shift;
        if (wanted < INT32_MIN || wanted > INT32_MAX) {
            writeHookLine(from, "hook refused for %s: a rip relative operand "
                          "cannot reach from the resume buffer", name);
            abandonHook(s, page);
            return 0;
        }
        displacement = (int32_t)wanted;
        memcpy(resume + moved.offset[i] + at, &displacement, 4);
    }

    writeAbsoluteJump(resume + displacedLength,
                      (uint64_t)(site->address + displacedLength));
    *s->returnAddress = (uint64_t)resume;

    memcpy(s->originalBytes, site->address, (size_t)displacedLength);
    s->originalLength = displacedLength;

    const char* noUnwind = nullptr;
    if (!describeResumeBuffer(page, site->address, &moved, &s->unwindTable,
                              &noUnwind))
        writeHookLine(from, "hook for %s has no unwind information: %s, so a "
                      "fault while its subscribers run may not reach the "
                      "game's crash report", name, noUnwind);

#if LOADER_OTHER_MODS_BETA_LINES
    const uint64_t gameBase = (uint64_t)GetModuleHandleW(nullptr);
    uint8_t onDisk[LOADER_MAX_DISPLACED];
    uint8_t beforeLoader[LOADER_MAX_DISPLACED];
    if ((uint64_t)site->address > gameBase
        && ReadGameFileBytes((unsigned int)((uint64_t)site->address - gameBase),
                             onDisk, (size_t)displacedLength)
        && bytesBeforeLoader(site->address, (size_t)displacedLength,
                             beforeLoader, 1)
        && memcmp(onDisk, beforeLoader, (size_t)displacedLength) != 0)
        writeHookLine(from, "hook for %s goes over bytes another mod changed; "
                      "both run, the loader's subscribers first", name);
#endif

    uint8_t patch[LOADER_MAX_DISPLACED];
    patch[0] = 0xE9;
    int32_t rel = (int32_t)reach;
    memcpy(patch + 1, &rel, 4);
    for (int i = 5; i < displacedLength; ++i) patch[i] = 0x90;

    const SIZE_T span = (SIZE_T)displacedLength;
    DWORD old;
    if (!VirtualProtect(site->address, span, PAGE_EXECUTE_READWRITE, &old)) {
        writeHookLine(from, "hook refused for %s: VirtualProtect failed with "
                      "error %lu", name, GetLastError());
        abandonHook(s, page);
        return 0;
    }

    HeldThreads held;
    held.count = 0;
    if (holdOthers && !holdThreads(&held, site->address, displacedLength)) {
        VirtualProtect(site->address, span, old, &old);
        writeHookLine(from, "hook refused for %s: a thread is stopped inside "
                      "the bytes the jump would replace", name);
        abandonHook(s, page);
        return 0;
    }
    memcpy(site->address, patch, span);
    FlushInstructionCache(GetCurrentProcess(), site->address, span);
    releaseThreads(&held);

    VirtualProtect(site->address, span, old, &old);
    memcpy(s->patchBytes, patch, span);
    s->patchedAt = site->address;
    const char* kept = _strdup(name);
    s->name = kept ? kept : name;
    return 1;
}

static void hookFinderLogSink(const char* text) { writeLog("%s", text); }

static int addSubscriber(int slot, const char* name,
                         LoaderHookCallback callback, void* user,
                         const void* from) {
    HookSlot* s = &global_hookSlots[slot];
    if (s->subscribers >= LOADER_MAX_SUBSCRIBERS) {
        char plugins[LOADER_LOG_LINE_MOST / 2];
        hookPlugins(slot, plugins, sizeof(plugins));
        writeHookLine(from, "hook refused for %s: the loader's jump for %s "
                      "already has %d subscriber(s) (%s)", name, s->name,
                      LOADER_MAX_SUBSCRIBERS, plugins);
        return 0;
    }
    const LONG at = s->subscribers;
    const char* kept = _strdup(name);
    s->subscriber[at].callback = callback;
    s->subscriber[at].user = user;
    s->subscriber[at].name = kept ? kept : name;
    s->subscriber[at].from = from;
    InterlockedExchange(&s->subscribers, at + 1);
    return 1;
}



struct PatchedByte {
    uint8_t* at;
    uint8_t  original;
    uint8_t  written;
};

#define LOADER_PATCHED_BYTES_MOST ((10u * 1024u * 1024u) / sizeof(PatchedByte))

static PatchedByte* global_patchedBytes = nullptr;
static size_t       global_patchedCount = 0;
static size_t       global_patchedRoom = 0;

static size_t firstPatchedFrom(const uint8_t* at) {
    size_t low = 0;
    size_t high = global_patchedCount;
    while (low < high) {
        const size_t middle = low + (high - low) / 2;
        if (global_patchedBytes[middle].at < at) low = middle + 1;
        else high = middle;
    }
    return low;
}

static int recordPatch(uint8_t* address, const uint8_t* bytes, size_t size) {
    size_t known = 0;
    for (size_t i = firstPatchedFrom(address);
         i < global_patchedCount && global_patchedBytes[i].at < address + size;
         ++i)
        ++known;
    const size_t added = size - known;
    if (added > LOADER_PATCHED_BYTES_MOST - global_patchedCount) return 0;
    const size_t total = global_patchedCount + added;
    if (total > global_patchedRoom) {
        size_t room = global_patchedRoom ? global_patchedRoom : 4096;
        while (room < total) room *= 2;
        if (room > LOADER_PATCHED_BYTES_MOST) room = LOADER_PATCHED_BYTES_MOST;
        PatchedByte* more = (PatchedByte*)realloc(global_patchedBytes,
                                                  room * sizeof(PatchedByte));
        if (!more) return 0;
        global_patchedBytes = more;
        global_patchedRoom = room;
    }
    size_t older = global_patchedCount;
    size_t place = total;
    size_t byte = size;
    while (byte > 0) {
        uint8_t* at = address + (byte - 1);
        if (older > 0 && global_patchedBytes[older - 1].at > at) {
            --older;
            --place;
            global_patchedBytes[place] = global_patchedBytes[older];
            continue;
        }
        PatchedByte entry = { at, *at, bytes[byte - 1] };
        if (older > 0 && global_patchedBytes[older - 1].at == at) {
            --older;
            entry.original = global_patchedBytes[older].original;
        }
        --place;
        global_patchedBytes[place] = entry;
        --byte;
    }
    global_patchedCount = total;
    return 1;
}

static int bytesBeforeLoader(const unsigned char* address, size_t length,
                             unsigned char* out, int patchesToo) {
    EnterCriticalSection(&global_hookLock);
    const int readable = copyReadable((uint64_t)address, out, length);
    const uint8_t* end = address + length;
    for (int i = 0; readable && i < LOADER_HOOK_SLOT_COUNT; ++i) {
        const HookSlot* s = &global_hookSlots[i];
        if (!s->patchedAt) continue;
        const uint8_t* from = s->patchedAt > address ? s->patchedAt : address;
        const uint8_t* to = s->patchedAt + s->originalLength;
        if (to > end) to = end;
        if (from >= to) continue;
        if (memcmp(s->patchedAt, s->patchBytes, (size_t)s->originalLength) != 0)
            continue;
        for (const uint8_t* p = from; p < to; ++p)
            out[p - address] = s->originalBytes[p - s->patchedAt];
    }
    if (readable && patchesToo)
        for (size_t i = firstPatchedFrom(address);
             i < global_patchedCount && global_patchedBytes[i].at < end; ++i) {
            const PatchedByte* b = &global_patchedBytes[i];
            unsigned char* held = out + (b->at - address);
            if (*held == b->written) *held = b->original;
        }
    LeaveCriticalSection(&global_hookLock);
    return readable;
}

static void originalBytesAt(const unsigned char* address, size_t length,
                            unsigned char* out) {
    if (!bytesBeforeLoader(address, length, out, 1)) memset(out, 0, length);
}



LOADER_EXPORT int LoaderPatch(LoaderHandle, void* address, const void* bytes,
                              size_t size, const void* expect) {
    if (!address || !bytes || !size) return 0;
    prepareHookSlots();
    EnterCriticalSection(&global_hookLock);
    const int moved = slotOverlapping((const uint8_t*)address, size);
    if (moved >= 0) {
        char plugins[LOADER_LOG_LINE_MOST / 2];
        hookPlugins(moved, plugins, sizeof(plugins));
        writeCallerFailure(_ReturnAddress(), (uint64_t)address, "LoaderPatch "
                           "refused: the %zu byte(s) at the place it was given "
                           "overlap the bytes the loader's jump for %s moved "
                           "(%s)", size, global_hookSlots[moved].name, plugins);
        LeaveCriticalSection(&global_hookLock);
        return 0;
    }
    if (!canRead((const unsigned char*)bytes, size)
        || (expect && (!canRead((const unsigned char*)expect, size)
                       || !canRead((const unsigned char*)address, size)))) {
        writeCallerFailure(_ReturnAddress(), (uint64_t)address, "LoaderPatch "
                           "refused: the bytes it was given to write or to "
                           "expect, or those at the place it was given, "
                           "cannot be read");
        LeaveCriticalSection(&global_hookLock);
        return 0;
    }
    if (expect && memcmp(address, expect, size) != 0) {
        writeCallerFailure(_ReturnAddress(), (uint64_t)address, "LoaderPatch "
                           "refused: the bytes at the place it was given are "
                           "not the ones expected");
        LeaveCriticalSection(&global_hookLock);
        return 0;
    }
    DWORD old;
    if (!VirtualProtect(address, size, PAGE_EXECUTE_READWRITE, &old)) {
        const DWORD error = GetLastError();
        writeCallerFailure(_ReturnAddress(), (uint64_t)address, "LoaderPatch "
                           "failed: the place it was given could not be made "
                           "writable (Windows error %lu)", error);
        LeaveCriticalSection(&global_hookLock);
        return 0;
    }
    if (!recordPatch((uint8_t*)address, (const uint8_t*)bytes, size)) {
        VirtualProtect(address, size, old, &old);
        writeCallerFailure(_ReturnAddress(), (uint64_t)address, "LoaderPatch "
                           "refused: the loader has no room left to keep the "
                           "%zu byte(s) it would replace", size);
        LeaveCriticalSection(&global_hookLock);
        return 0;
    }
    memcpy(address, bytes, size);
    VirtualProtect(address, size, old, &old);
    FlushInstructionCache(GetCurrentProcess(), address, size);
    LeaveCriticalSection(&global_hookLock);
    return 1;
}



LOADER_EXPORT int LoaderOriginalBytes(LoaderHandle, const void* address,
                                      size_t length, void* out) {
    if (!address || !length || !out
        || (uint64_t)address < LOADER_SMALLEST_POINTER)
        return 0;
    prepareHookSlots();
    return bytesBeforeLoader((const unsigned char*)address, length,
                             (unsigned char*)out, 1);
}



LOADER_EXPORT int LoaderHookFunction(LoaderHandle, const char* name,
                                     const char* signature,
                                     LoaderHookCallback callback, void* user) {
    if (!name || !signature || !callback) return 0;
    const void* from = _ReturnAddress();
    prepareHookSlots();
    EnterCriticalSection(&global_hookLock);

    int slot = slotForFunction(name);
    if (slot < 0) {
        FunctionSite site;
        if (!FindFunctionByName(name, signature, &site)) {
            writeHookLine(from, "hook refused for %s: the function was not "
                          "found", name);
            LeaveCriticalSection(&global_hookLock);
            return 0;
        }
        MarkFunctionVerified(name, &site);
        slot = slotForAddress(site.address);
        if (slot < 0) {
            if (refuseOverlap(name, site.address, 5, from)) {
                LeaveCriticalSection(&global_hookLock);
                return 0;
            }
            const int length = firstInstructionLength(site.address);
            if (!length) {
                writeHookLine(from, "hook refused for %s: the opening "
                              "instructions cannot be moved", name);
                LeaveCriticalSection(&global_hookLock);
                return 0;
            }
            slot = freeSlot();
            if (slot < 0) {
                writeHookLine(from, "hook refused for %s: all %d slot(s) are "
                              "in use", name, LOADER_HOOK_SLOT_COUNT);
                LeaveCriticalSection(&global_hookLock);
                return 0;
            }
            if (!installEntryHook(slot, name, &site, length, 1, from)) {
                LeaveCriticalSection(&global_hookLock);
                return 0;
            }
        }
    }

    const int answer = addSubscriber(slot, name, callback, user, from);
    LeaveCriticalSection(&global_hookLock);
    return answer;
}




LOADER_EXPORT int LoaderHookAddress(LoaderHandle, const char* name,
                                    uint64_t address,
                                    LoaderHookCallback callback, void* user) {
    if (!name || address < LOADER_SMALLEST_POINTER || !callback) return 0;
    const void* from = _ReturnAddress();
    prepareHookSlots();
    EnterCriticalSection(&global_hookLock);

    int slot = slotForAddress((const uint8_t*)address);
    if (slot < 0) {
        FunctionSite site;
        memset(&site, 0, sizeof(site));
        site.address = (unsigned char*)address;
        const uint64_t base = (uint64_t)GetModuleHandleW(nullptr);
        site.rva = (unsigned int)(address - base);

        if (refuseOverlap(name, site.address, 5, from)) {
            LeaveCriticalSection(&global_hookLock);
            return 0;
        }
        const int length = firstInstructionLength(site.address);
        if (!length) {
            writeHookLine(from, "hook refused for %s: the instructions at the "
                          "address it was given cannot be moved", name);
            LeaveCriticalSection(&global_hookLock);
            return 0;
        }
        slot = freeSlot();
        if (slot < 0) {
            writeHookLine(from, "hook refused for %s: all %d slot(s) are in "
                          "use", name, LOADER_HOOK_SLOT_COUNT);
            LeaveCriticalSection(&global_hookLock);
            return 0;
        }
        if (!installEntryHook(slot, name, &site, length, 1, from)) {
            LeaveCriticalSection(&global_hookLock);
            return 0;
        }
    }

    const int answer = addSubscriber(slot, name, callback, user, from);
    LeaveCriticalSection(&global_hookLock);
    return answer;
}

LOADER_EXPORT uint64_t LoaderHookRegister(LoaderHandle, void* registers,
                                          int which) {
    if (!registers || which < 0 || which >= LOADER_REGISTER_COUNT) return 0;
    return ((const uint64_t*)registers)[which];
}




LOADER_EXPORT int LoaderHookSetRegister(LoaderHandle, void* registers,
                                        int which, uint64_t value) {
    if (!registers || which < 0 || which >= LOADER_REGISTER_COUNT) return 0;
    ((uint64_t*)registers)[which] = value;
    return 1;
}



LOADER_EXPORT uint64_t LoaderHookTrampoline(LoaderHandle, const char* name) {
    if (!name) return 0;
    prepareHookSlots();
    EnterCriticalSection(&global_hookLock);
    const int slot = slotForFunction(name);
    const uint64_t answer = slot < 0 ? 0 : *global_hookSlots[slot].returnAddress;
    LeaveCriticalSection(&global_hookLock);
    return answer;
}

LOADER_EXPORT uint64_t LoaderFindFunction(LoaderHandle, const char* name,
                                          const char* signature) {
    if (!name || !signature) return 0;
    prepareHookSlots();
    EnterCriticalSection(&global_hookLock);
    FunctionSite site;
    if (!FindFunctionByName(name, signature, &site)) {
        writeLog("%s was not found", name);
        LeaveCriticalSection(&global_hookLock);
        return 0;
    }
    MarkFunctionVerified(name, &site);
    LeaveCriticalSection(&global_hookLock);
    return (uint64_t)site.address;
}





#define LOADER_REPORT_MOST_BYTES   (256u * 1024u)
#define LOADER_CHAIN_FRAMES_MOST   64
#define LOADER_CHAIN_GUESSES_MOST  16
#define LOADER_CHAIN_SCAN_QWORDS   256
#define LOADER_FRAMES_PER_LINE     6
#define LOADER_SCOPE_RECORDS_MOST  256
#define LOADER_STACK_QWORDS_SHOWN  32
#define LOADER_MEMORY_BYTES_SHOWN  64
#define LOADER_FAULTS_HELD         64
#define LOADER_RECENT_FAULTS       16
#define LOADER_STOP_STACK_LEAST    (32u * 1024u)

static int canRead(const unsigned char* first, size_t size);

static uint8_t* global_returnThunk = nullptr;
static const uint64_t returnThunkBytes = 0x1000;

static int readQwordGuarded(uint64_t address, uint64_t* out) {
    if (address < LOADER_SMALLEST_POINTER) return 0;
    int ok = 0;
    LOADER_GUARD_TRY { *out = *(const uint64_t*)address; ok = 1; }
    LOADER_GUARD_EXCEPT { ok = 0; }
    return ok;
}

static int copyReadable(uint64_t address, void* out, size_t size) {
    if (address < LOADER_SMALLEST_POINTER
        || !canRead((const unsigned char*)address, size))
        return 0;
    int ok = 0;
    LOADER_GUARD_TRY { memcpy(out, (const void*)address, size); ok = 1; }
    LOADER_GUARD_EXCEPT { ok = 0; }
    return ok;
}

static int moduleOf(uint64_t address, char* name, size_t room, uint64_t* base) {
    name[0] = 0;
    *base = 0;
    HMODULE holder = nullptr;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS
                            | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCSTR)address, &holder) || !holder)
        return 0;
    char path[MAX_PATH] = {0};
    GetModuleFileNameA(holder, path, MAX_PATH);
    const char* leaf = strrchr(path, '\\');
    formatInto(name, room, "%s", leaf ? leaf + 1 : path);
    *base = (uint64_t)holder;
    return 1;
}

static int addressIsCode(uint64_t address) {
    HMODULE holder = nullptr;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS
                            | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCSTR)address, &holder) || !holder) return 0;

    auto* dos = (IMAGE_DOS_HEADER*)holder;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
    auto* nt = (IMAGE_NT_HEADERS64*)((uint8_t*)holder + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return 0;

    auto* sec = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec) {
        if (!(sec->Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        const uint64_t base = (uint64_t)holder + sec->VirtualAddress;
        if (address >= base && address < base + sec->Misc.VirtualSize) return 1;
    }
    return 0;
}

static int isOurModule(uint64_t address) {
    HMODULE holder = nullptr;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS
                            | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCSTR)address, &holder) || !holder)
        return 0;
    if (holder == global_selfModule) return 1;
    char path[MAX_PATH];
    const DWORD length = GetModuleFileNameA(holder, path, MAX_PATH);
    const size_t mods = strlen(global_modsDir);
    return length > mods && length < MAX_PATH
        && _strnicmp(path, global_modsDir, mods) == 0 && path[mods] == '\\';
}

static int isWindowsStart(uint64_t base) {
    return base
        && (base == (uint64_t)GetModuleHandleW(L"ntdll.dll")
            || base == (uint64_t)GetModuleHandleW(L"kernelbase.dll")
            || base == (uint64_t)GetModuleHandleW(L"kernel32.dll"));
}

enum HookPart {
    LOADER_HOOK_PART_NONE,
    LOADER_HOOK_PART_JUMP,
    LOADER_HOOK_PART_OPENING,
    LOADER_HOOK_PART_LOADER
};

static const char* hookAt(uint64_t address, int* part, uint64_t* page,
                          uint64_t* moved) {
    *part = LOADER_HOOK_PART_NONE;
    *page = 0;
    *moved = 0;
    if (!global_hookSlotsReady) return nullptr;
    for (int i = 0; i < LOADER_HOOK_SLOT_COUNT; ++i) {
        const HookSlot* s = &global_hookSlots[i];
        if (!s->patchedAt || !s->name) continue;
        const uint64_t resume = *s->returnAddress;
        if (resume < LOADER_RESUME_AT) continue;
        const uint64_t first = resume - LOADER_RESUME_AT;
        if (address < first || address >= first + LOADER_HOOK_PAGE_BYTES)
            continue;
        *page = first;
        if (address >= resume && address < resume + (uint64_t)s->originalLength) {
            *part = LOADER_HOOK_PART_OPENING;
            *moved = (uint64_t)s->patchedAt + (address - resume);
        } else {
            *part = LOADER_HOOK_PART_JUMP;
        }
        return s->name;
    }
    if (!global_selfModule) return nullptr;
    DWORD64 imageBase = 0;
    const RUNTIME_FUNCTION* entry = RtlLookupFunctionEntry(address, &imageBase,
                                                           nullptr);
    if (!entry || imageBase != (DWORD64)global_selfModule) return nullptr;
    entry = firstEntryOf(imageBase, entry);
    if (!entry) return nullptr;
    const uint64_t begin = imageBase + entry->BeginAddress;
    for (int i = 0; i < LOADER_HOOK_SLOT_COUNT; ++i) {
        const HookSlot* s = &global_hookSlots[i];
        if (!s->patchedAt || !s->name) continue;
        if (begin != s->stub && begin != global_dispatchers[i]) continue;
        *part = LOADER_HOOK_PART_LOADER;
        return s->name;
    }
    return nullptr;
}

static void framePlainName(uint64_t address, char* out, size_t room) {
    int part = 0;
    uint64_t page = 0, moved = 0;
    const char* hook = hookAt(address, &part, &page, &moved);
    if (hook && part == LOADER_HOOK_PART_OPENING) {
        formatInto(out, room, "the opening of %s, moved by the loader's hook",
                   hook);
        return;
    }
    if (hook) {
        formatInto(out, room, "the loader's hook on %s", hook);
        return;
    }
    if (global_returnThunk && address >= (uint64_t)global_returnThunk
        && address < (uint64_t)global_returnThunk + returnThunkBytes) {
        formatInto(out, room, "%s", "the loader's mounting of the archives in "
                   "Mods");
        return;
    }
    char module[MAX_PATH];
    uint64_t base = 0;
    if (moduleOf(address, module, sizeof(module), &base))
        formatInto(out, room, "%s", module);
    else
        formatInto(out, room, "%s", "memory no module holds");
}

static void frameRawName(uint64_t address, char* out, size_t room) {
    int part = 0;
    uint64_t page = 0, moved = 0;
    const char* hook = hookAt(address, &part, &page, &moved);
    char module[MAX_PATH];
    uint64_t base = 0;
    if (hook && part == LOADER_HOOK_PART_OPENING
        && moduleOf(moved, module, sizeof(module), &base)) {
        formatInto(out, room, "%s +%08llX moved into the hook page of %s",
                   module, (unsigned long long)(moved - base), hook);
        return;
    }
    if (hook && part != LOADER_HOOK_PART_LOADER) {
        formatInto(out, room, "the hook page of %s +%03llX", hook,
                   (unsigned long long)(address - page));
        return;
    }
    if (global_returnThunk && address >= (uint64_t)global_returnThunk
        && address < (uint64_t)global_returnThunk + returnThunkBytes) {
        formatInto(out, room, "the loader's return thunk +%03llX",
                   (unsigned long long)(address - (uint64_t)global_returnThunk));
        return;
    }
    if (moduleOf(address, module, sizeof(module), &base)) {
        if (hook)
            formatInto(out, room, "%s +%08llX (the hook on %s)", module,
                       (unsigned long long)(address - base), hook);
        else
            formatInto(out, room, "%s +%08llX", module,
                       (unsigned long long)(address - base));
        return;
    }
    formatInto(out, room, "%016llX in no module", (unsigned long long)address);
}

static uint32_t imageSizeAt(uint64_t imageBase) {
    IMAGE_DOS_HEADER dos;
    if (!copyReadable(imageBase, &dos, sizeof(dos))
        || dos.e_magic != IMAGE_DOS_SIGNATURE)
        return 0;
    IMAGE_NT_HEADERS64 nt;
    if (!copyReadable(imageBase + (uint64_t)dos.e_lfanew, &nt, sizeof(nt))
        || nt.Signature != IMAGE_NT_SIGNATURE)
        return 0;
    return nt.OptionalHeader.SizeOfImage;
}


struct ScopeRecord {
    uint32_t begin;
    uint32_t end;
    uint32_t filter;
    uint32_t target;
};

static int guardCovering(uint64_t imageBase, uint64_t place,
                         const void* handlerData) {
    const uint32_t size = imageSizeAt(imageBase);
    if (!size || !handlerData || place < imageBase || place - imageBase >= size)
        return 0;
    uint32_t count = 0;
    const uint64_t data = (uint64_t)handlerData;
    if (!copyReadable(data, &count, sizeof(count)) || !count
        || count > LOADER_SCOPE_RECORDS_MOST)
        return 0;
    static ScopeRecord records[LOADER_SCOPE_RECORDS_MOST];
    if (!copyReadable(data + sizeof(count), records,
                      sizeof(ScopeRecord) * (size_t)count))
        return 0;
    const uint32_t at = (uint32_t)(place - imageBase);
    int covering = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const ScopeRecord* r = &records[i];
        if (r->begin >= r->end || r->end > size || !r->filter
            || (r->filter != 1 && r->filter >= size) || r->target >= size)
            return 0;
        if (!covering && r->target && at >= r->begin && at < r->end)
            covering = r->filter == 1 ? 1 : 2;
    }
    return covering;
}


struct CallChain {
    uint64_t frame[LOADER_CHAIN_FRAMES_MOST];
    int      count;
    int      ended;
    int      cut;
    int      catcher;
    int      catcherFilter;
    uint64_t guess[LOADER_CHAIN_GUESSES_MOST];
    int      guessCount;
};

static void guessCallers(uint64_t rsp, CallChain* chain) {
    for (int i = 0; i < LOADER_CHAIN_SCAN_QWORDS
                    && chain->guessCount < LOADER_CHAIN_GUESSES_MOST; ++i) {
        uint64_t value = 0;
        if (!copyReadable(rsp + 8ull * (uint64_t)i, &value, sizeof(value))) break;
        if (value < LOADER_SMALLEST_POINTER || !addressIsCode(value)) continue;
        DWORD64 imageBase = 0;
        const RUNTIME_FUNCTION* entry = RtlLookupFunctionEntry(value, &imageBase,
                                                               nullptr);
        if (entry && imageBase + entry->BeginAddress == value) continue;
        int known = 0;
        for (int k = 0; k < chain->count && !known; ++k)
            known = chain->frame[k] == value;
        if (!known) chain->guess[chain->guessCount++] = value;
    }
}

static CONTEXT global_walkContext;

static void followCallChain(const CONTEXT* start, int withinStack,
                            CallChain* chain) {
    memset(chain, 0, sizeof(*chain));
    chain->catcher = -1;
    if (!start) return;
    CONTEXT* context = &global_walkContext;
    memcpy(context, start, sizeof(*context));
    ULONG_PTR low = 0, high = (ULONG_PTR)-1;
    if (withinStack) GetCurrentThreadStackLimits(&low, &high);
    uint64_t lastRsp = 0;
    LOADER_GUARD_TRY {
        while (chain->count < LOADER_CHAIN_FRAMES_MOST) {
            const uint64_t place = context->Rip;
            if (place < LOADER_SMALLEST_POINTER) {
                chain->ended = 1;
                break;
            }
            if (chain->count && context->Rsp <= lastRsp) {
                chain->cut = 1;
                break;
            }
            lastRsp = context->Rsp;
            chain->frame[chain->count++] = place;
            DWORD64 imageBase = 0;
            PRUNTIME_FUNCTION entry = RtlLookupFunctionEntry(place, &imageBase,
                                                             nullptr);
            if (!entry) {
                uint64_t next = 0;
                if (context->Rsp < low || context->Rsp > high - 8
                    || !copyReadable(context->Rsp, &next, sizeof(next))
                    || next == place) {
                    chain->cut = 1;
                    break;
                }
                context->Rip = next;
                context->Rsp += 8;
                continue;
            }
            void* handlerData = nullptr;
            DWORD64 establisher = 0;
            const PEXCEPTION_ROUTINE routine =
                RtlVirtualUnwind(UNW_FLAG_EHANDLER, imageBase, place, entry,
                                 context, &handlerData, &establisher, nullptr);
            if (establisher < low || establisher > high || (establisher & 7)) {
                chain->cut = 1;
                break;
            }
            if (routine && chain->catcher < 0) {
                const int covering = guardCovering(imageBase, place, handlerData);
                if (covering) {
                    chain->catcher = chain->count - 1;
                    chain->catcherFilter = covering == 2;
                }
            }
        }
    } LOADER_GUARD_EXCEPT { chain->cut = 1; }
    if (chain->cut) guessCallers(context->Rsp, chain);
}

enum FaultVerdict {
    LOADER_FAULT_CAUGHT,
    LOADER_FAULT_MAYBE_CAUGHT,
    LOADER_FAULT_NOT_CAUGHT
};

static int isAtThreadStart(const CallChain* chain, int frame) {
    if (!chain->ended || frame < 0) return 0;
    for (int i = frame; i < chain->count; ++i) {
        char module[MAX_PATH];
        uint64_t base = 0;
        if (!moduleOf(chain->frame[i], module, sizeof(module), &base)
            || !isWindowsStart(base))
            return 0;
    }
    return 1;
}

static int faultVerdict(const CallChain* chain, char* catcher, size_t room) {
    catcher[0] = 0;
    if (chain->catcher < 0) return LOADER_FAULT_NOT_CAUGHT;
    const uint64_t place = chain->frame[chain->catcher];
    uint64_t base = 0;
    if (!moduleOf(place, catcher, room, &base))
        formatInto(catcher, room, "%s", "memory no module holds");
    if (!chain->catcherFilter) return LOADER_FAULT_CAUGHT;
    if (isAtThreadStart(chain, chain->catcher)) {
        catcher[0] = 0;
        return LOADER_FAULT_NOT_CAUGHT;
    }
    if (isOurModule(place)) return LOADER_FAULT_CAUGHT;
    return LOADER_FAULT_MAYBE_CAUGHT;
}

static int callingModOf(const CallChain* chain, char* mod, size_t room) {
    mod[0] = 0;
    for (int i = 0; i < chain->count; ++i) {
        if (!isOurModule(chain->frame[i])) continue;
        uint64_t base = 0;
        return moduleOf(chain->frame[i], mod, room, &base);
    }
    return 0;
}

static void plainFrames(const uint64_t* frames, int count, char* out,
                        size_t room) {
    out[0] = 0;
    size_t used = 0;
    char last[MAX_PATH + 128];
    last[0] = 0;
    for (int i = 0; i < count; ++i) {
        char name[MAX_PATH + 128];
        framePlainName(frames[i], name, sizeof(name));
        if (strcmp(name, last) == 0) continue;
        formatInto(last, sizeof(last), "%s", name);
        const int wrote = _snprintf_s(out + used, room - used, _TRUNCATE, "%s%s",
                                      used ? ", " : "", name);
        if (wrote < 0) break;
        used += (size_t)wrote;
    }
}

static const char* faultCodeName(DWORD code) {
    switch (code) {
        case EXCEPTION_ACCESS_VIOLATION:      return "an access violation";
        case EXCEPTION_STACK_OVERFLOW:        return "a stack overflow";
        case EXCEPTION_ILLEGAL_INSTRUCTION:   return "an illegal instruction";
        case EXCEPTION_INT_DIVIDE_BY_ZERO:    return "a divide by zero";
        case EXCEPTION_PRIV_INSTRUCTION:      return "a privileged instruction";
        case EXCEPTION_IN_PAGE_ERROR:         return "a page that could not be read";
        case EXCEPTION_BREAKPOINT:            return "a breakpoint";
        case 0xC0000409:                      return "a stack buffer overrun";
        case 0xE06D7363:                      return "an uncaught C++ exception";
        default:                              return "a fault";
    }
}

static void faultInWords(const EXCEPTION_RECORD* record, char* out, size_t room) {
    const char* name = faultCodeName(record->ExceptionCode);
    if ((record->ExceptionCode == EXCEPTION_ACCESS_VIOLATION
         || record->ExceptionCode == EXCEPTION_IN_PAGE_ERROR)
        && record->NumberParameters >= 2) {
        const ULONG_PTR kind = record->ExceptionInformation[0];
        formatInto(out, room, "%s while %s", name,
                   kind == 1 ? "writing memory"
                   : kind == 8 ? "running memory that holds no code"
                   : "reading memory");
        return;
    }
    formatInto(out, room, "%s", name);
}

struct Report {
    const char* tag;
    char        stamp[LOADER_LOG_STAMP_MOST];
    char        first[LOADER_LOG_LINE_MOST];
    size_t      firstLength;
    size_t      used;
};

static Report           global_report;
static char             global_reportText[LOADER_REPORT_MOST_BYTES];
static char             global_reportLine[LOADER_LOG_LINE_MOST];
static CallChain        global_chain;
static CRITICAL_SECTION global_reportLock;
static bool             global_reportLockReady = false;
static volatile DWORD   global_reportThread = 0;

static void reportBegin(Report* report, const char* tag, const char* fmt, ...) {
    report->tag = tag;
    report->used = 0;
    stampNow(report->stamp, sizeof(report->stamp));
    int used = _snprintf_s(report->first, sizeof(report->first), _TRUNCATE,
                           "%s%s ", report->stamp, tag);
    if (used < 0) used = 0;
    va_list ap;
    va_start(ap, fmt);
    const int text = _vsnprintf_s(report->first + used,
                                  sizeof(report->first) - used - 1, _TRUNCATE,
                                  fmt, ap);
    va_end(ap);
    used = text < 0 ? (int)strlen(report->first) : used + text;
    report->first[used++] = '\n';
    report->firstLength = (size_t)used;
    logWrite(report->first, report->firstLength, nullptr, 0);
}

static void reportLine(Report* report, const char* fmt, ...) {
    char* line = global_reportLine;
    int used = _snprintf_s(line, LOADER_LOG_LINE_MOST, _TRUNCATE, "%s%s   ",
                           report->stamp, report->tag);
    if (used < 0) return;
    va_list ap;
    va_start(ap, fmt);
    const int text = _vsnprintf_s(line + used, LOADER_LOG_LINE_MOST - used - 1,
                                  _TRUNCATE, fmt, ap);
    va_end(ap);
    used = text < 0 ? (int)strlen(line) : used + text;
    line[used++] = '\n';
    if (report->used + (size_t)used > LOADER_REPORT_MOST_BYTES) return;
    memcpy(global_reportText + report->used, line, (size_t)used);
    report->used += (size_t)used;
}

static void reportEnd(Report* report) {
    logWrite(global_reportText, report->used, report->first,
             report->firstLength);
    report->used = 0;
}

static void rawFrames(Report* report, const char* label, const uint64_t* frames,
                      int count) {
    char line[LOADER_LOG_LINE_MOST - 256];
    size_t used = 0;
    line[0] = 0;
    for (int i = 0; i < count; ++i) {
        char one[MAX_PATH + 128];
        frameRawName(frames[i], one, sizeof(one));
        const int wrote = _snprintf_s(line + used, sizeof(line) - used, _TRUNCATE,
                                      "%s%s", used ? ", " : "", one);
        if (wrote > 0) used += (size_t)wrote;
        if ((i + 1) % LOADER_FRAMES_PER_LINE == 0 || i + 1 == count) {
            reportLine(report, "raw %s: %s", label, line);
            used = 0;
            line[0] = 0;
        }
    }
}

static void hexBytes(const uint8_t* bytes, size_t count, char* out, size_t room) {
    static const char digits[] = "0123456789abcdef";
    size_t at = 0;
    for (size_t i = 0; i < count && at + 4 <= room; ++i) {
        if (i) out[at++] = ' ';
        out[at++] = digits[bytes[i] >> 4];
        out[at++] = digits[bytes[i] & 15];
    }
    out[at] = 0;
}

static void rawDump(Report* report, const CONTEXT* c, const CallChain* chain,
                    int full) {
    if (c) {
        reportLine(report, "raw rax %016llx rcx %016llx rdx %016llx rbx %016llx",
                   (unsigned long long)c->Rax, (unsigned long long)c->Rcx,
                   (unsigned long long)c->Rdx, (unsigned long long)c->Rbx);
        reportLine(report, "raw rsp %016llx rbp %016llx rsi %016llx rdi %016llx",
                   (unsigned long long)c->Rsp, (unsigned long long)c->Rbp,
                   (unsigned long long)c->Rsi, (unsigned long long)c->Rdi);
        reportLine(report, "raw r8  %016llx r9  %016llx r10 %016llx r11 %016llx",
                   (unsigned long long)c->R8, (unsigned long long)c->R9,
                   (unsigned long long)c->R10, (unsigned long long)c->R11);
        reportLine(report, "raw r12 %016llx r13 %016llx r14 %016llx r15 %016llx",
                   (unsigned long long)c->R12, (unsigned long long)c->R13,
                   (unsigned long long)c->R14, (unsigned long long)c->R15);
    }
    rawFrames(report, chain->ended ? "frames, to the thread's start" : "frames",
              chain->frame, chain->count);
    if (chain->guessCount)
        rawFrames(report, "frames guessed from loose values on the stack",
                  chain->guess, chain->guessCount);
    if (!c) return;

    uint64_t values[LOADER_STACK_QWORDS_SHOWN];
    int shown = 0;
    for (; shown < LOADER_STACK_QWORDS_SHOWN; ++shown)
        if (!copyReadable(c->Rsp + 8ull * (uint64_t)shown, &values[shown], 8))
            break;
    if (!full) {
        for (int i = 0; i < shown; i += 4) {
            char line[160];
            size_t used = 0;
            line[0] = 0;
            for (int k = i; k < shown && k < i + 4; ++k) {
                const int wrote = _snprintf_s(line + used, sizeof(line) - used,
                                              _TRUNCATE, "%s%016llx",
                                              used ? " " : "",
                                              (unsigned long long)values[k]);
                if (wrote > 0) used += (size_t)wrote;
            }
            reportLine(report, "raw rsp+%03X %s", (unsigned)(8 * i), line);
        }
        return;
    }
    char bytesText[LOADER_MEMORY_BYTES_SHOWN * 3 + 1];
    uint8_t bytes[LOADER_MEMORY_BYTES_SHOWN];
    for (int i = 0; i < shown; ++i) {
        if (copyReadable(values[i], bytes, sizeof(bytes))) {
            hexBytes(bytes, sizeof(bytes), bytesText, sizeof(bytesText));
            reportLine(report, "raw rsp+%03X %016llx: %s", (unsigned)(8 * i),
                       (unsigned long long)values[i], bytesText);
        } else {
            reportLine(report, "raw rsp+%03X %016llx", (unsigned)(8 * i),
                       (unsigned long long)values[i]);
        }
    }
    if (shown < LOADER_STACK_QWORDS_SHOWN)
        reportLine(report, "raw rsp+%03X cannot be read", (unsigned)(8 * shown));
    const char* const names[] = { "rax", "rcx", "rdx", "rbx", "rbp", "rsi",
                                  "rdi", "r8", "r9", "r10", "r11", "r12",
                                  "r13", "r14", "r15" };
    const uint64_t registers[] = { c->Rax, c->Rcx, c->Rdx, c->Rbx, c->Rbp,
                                   c->Rsi, c->Rdi, c->R8, c->R9, c->R10,
                                   c->R11, c->R12, c->R13, c->R14, c->R15 };
    for (int i = 0; i < 15; ++i) {
        if (!copyReadable(registers[i], bytes, sizeof(bytes))) continue;
        hexBytes(bytes, sizeof(bytes), bytesText, sizeof(bytesText));
        reportLine(report, "raw at %s: %s", names[i], bytesText);
    }
}

static void writeFaultReport(const EXCEPTION_POINTERS* info,
                             const CallChain* chain, int verdict,
                             const char* catcher, const char* plugin,
                             const char* during, const char* madeBy,
                             DWORD thread) {
    const EXCEPTION_RECORD* record = info->ExceptionRecord;
    const uint64_t at = (uint64_t)record->ExceptionAddress;
    char where[MAX_PATH + 128];
    framePlainName(at, where, sizeof(where));
    char what[160 + MAX_PATH];
    faultInWords(record, what, sizeof(what));
    if (madeBy && *madeBy) {
        const size_t length = strlen(what);
        formatInto(what + length, sizeof(what) - length, " in a call made by %s",
                   madeBy);
    }
    char doing[600];
    doing[0] = 0;
    if (during && *during) formatInto(doing, sizeof(doing), " while %s", during);
    Report* report = &global_report;
    if (verdict == LOADER_FAULT_CAUGHT && plugin)
        reportBegin(report, "ERROR", "a fault caught by %s's guard%s, so the "
                    "game runs on: %s, in %s", plugin, doing, what, where);
    else if (verdict == LOADER_FAULT_CAUGHT)
        reportBegin(report, "ERROR", "a fault caught by a guard in %s, so the "
                    "game runs on: %s, in %s", catcher, what, where);
    else if (verdict == LOADER_FAULT_MAYBE_CAUGHT)
        reportBegin(report, "CRASH", "a fault that stops the game unless a "
                    "guard in %s catches it: %s, in %s", catcher, what, where);
    else
        reportBegin(report, "CRASH", "a fault no guard catches, so the game "
                    "stops: %s, in %s", what, where);

    char callers[2048];
    plainFrames(chain->frame + 1, chain->count > 1 ? chain->count - 1 : 0,
                callers, sizeof(callers));
    if (callers[0])
        reportLine(report, "on thread %lu, called from %s", thread, callers);
    else
        reportLine(report, "on thread %lu", thread);
    if (chain->cut) {
        char guessed[2048];
        plainFrames(chain->guess, chain->guessCount, guessed, sizeof(guessed));
        reportLine(report, "Windows cannot follow the chain of calls further, "
                   "so no guard beyond that point is reached%s%s",
                   guessed[0] ? "; loose values on the stack after it point "
                   "into " : "", guessed);
    }
    reportLine(report, "%s", "the lines below are the raw dump, for reading "
               "with the map files");
    char place[MAX_PATH + 128];
    frameRawName(at, place, sizeof(place));
    if ((record->ExceptionCode == EXCEPTION_ACCESS_VIOLATION
         || record->ExceptionCode == EXCEPTION_IN_PAGE_ERROR)
        && record->NumberParameters >= 2) {
        const ULONG_PTR kind = record->ExceptionInformation[0];
        reportLine(report, "raw code %08lX at %s, %s %016llx",
                   (unsigned long)record->ExceptionCode, place,
                   kind == 1 ? "writing" : kind == 8 ? "executing" : "reading",
                   (unsigned long long)record->ExceptionInformation[1]);
    } else {
        reportLine(report, "raw code %08lX at %s",
                   (unsigned long)record->ExceptionCode, place);
    }
    rawDump(report, info->ContextRecord, chain,
            verdict != LOADER_FAULT_CAUGHT);
    reportEnd(report);
}

struct FaultSeen {
    uint64_t address;
    int      caught;
    LONG     count;
    char     firstAt[LOADER_LOG_STAMP_MOST];
    char     catcher[MAX_PATH];
};

static FaultSeen global_faultsSeen[LOADER_FAULTS_HELD];
static int       global_faultsSeenCount = 0;

struct RecentFault {
    DWORD       thread;
    const void* record;
    uint64_t    address;
    int         caught;
    int         reported;
    char        stamp[LOADER_LOG_STAMP_MOST];
};

static RecentFault global_recentFaults[LOADER_RECENT_FAULTS];
static int         global_recentNext = 0;

static const RecentFault* recentFault(DWORD thread,
                                      const EXCEPTION_RECORD* record) {
    for (int back = 1; back <= LOADER_RECENT_FAULTS; ++back) {
        const RecentFault* r = &global_recentFaults[(global_recentNext - back
                                                     + LOADER_RECENT_FAULTS)
                                                    % LOADER_RECENT_FAULTS];
        if (r->thread == thread && r->record == record
            && r->address == (uint64_t)record->ExceptionAddress)
            return r;
    }
    return nullptr;
}

static int isTenfold(LONG count) {
    if (count < 10) return 0;
    while (count % 10 == 0) count /= 10;
    return count == 1;
}

static void stampText(const char* stamp, char* out, size_t room) {
    const char* first = stamp[0] == '[' ? stamp + 1 : stamp;
    const char* close = strchr(first, ']');
    const size_t length = close ? (size_t)(close - first) : strlen(first);
    formatInto(out, room, "%.*s", (int)length, first);
}

static void handleFault(EXCEPTION_POINTERS* info, const char* plugin,
                        const char* during, const char* madeBy, int notCaught,
                        int withinStack, DWORD thread) {
    const EXCEPTION_RECORD* record = info->ExceptionRecord;
    const uint64_t at = (uint64_t)record->ExceptionAddress;
    CallChain* chain = &global_chain;
    followCallChain(info->ContextRecord, withinStack, chain);
    char catcher[MAX_PATH];
    int verdict = LOADER_FAULT_NOT_CAUGHT;
    catcher[0] = 0;
    if (plugin) {
        verdict = LOADER_FAULT_CAUGHT;
        formatInto(catcher, sizeof(catcher), "%s", plugin);
    } else if (!notCaught) {
        verdict = faultVerdict(chain, catcher, sizeof(catcher));
    }
    const int caught = verdict == LOADER_FAULT_CAUGHT;

    RecentFault* recent = &global_recentFaults[global_recentNext];
    global_recentNext = (global_recentNext + 1) % LOADER_RECENT_FAULTS;
    memset(recent, 0, sizeof(*recent));
    recent->thread = thread;
    recent->record = record;
    recent->address = at;
    recent->caught = caught;

    FaultSeen* seen = nullptr;
    for (int i = 0; i < global_faultsSeenCount && !seen; ++i)
        if (global_faultsSeen[i].address == at
            && global_faultsSeen[i].caught == caught)
            seen = &global_faultsSeen[i];
    if (seen) {
        formatInto(recent->stamp, sizeof(recent->stamp), "%s", seen->firstAt);
        const LONG count = ++seen->count;
        if (!isTenfold(count)) return;
        if (caught)
            writeLog("ERROR the fault caught by %s, first written at %s, has "
                     "been caught %ld times", seen->catcher, seen->firstAt,
                     count);
        else
            writeLog("CRASH the fault first written at %s has happened %ld "
                     "times", seen->firstAt, count);
        return;
    }
    if (global_faultsSeenCount >= LOADER_FAULTS_HELD && caught) return;

    writeFaultReport(info, chain, verdict, catcher, plugin, during, madeBy, thread);
    recent->reported = 1;
    stampText(global_report.stamp, recent->stamp, sizeof(recent->stamp));
    if (global_faultsSeenCount < LOADER_FAULTS_HELD) {
        FaultSeen* added = &global_faultsSeen[global_faultsSeenCount++];
        added->address = at;
        added->caught = caught;
        added->count = 1;
        formatInto(added->firstAt, sizeof(added->firstAt), "%s", recent->stamp);
        if (plugin)
            formatInto(added->catcher, sizeof(added->catcher), "%s's guard",
                       plugin);
        else
            formatInto(added->catcher, sizeof(added->catcher),
                       "a guard in %s", catcher);
    }
}

static int takeReportLock() {
    const DWORD me = GetCurrentThreadId();
    if (!global_reportLockReady || global_reportThread == me) return 0;
    EnterCriticalSection(&global_reportLock);
    global_reportThread = me;
    return 1;
}

static void giveReportLock() {
    global_reportThread = 0;
    LeaveCriticalSection(&global_reportLock);
}

#define LOADER_OVERFLOW_WAIT_MS 3000

static HANDLE           global_overflowAsked = nullptr;
static HANDLE           global_overflowWritten = nullptr;
static DWORD            global_crashWriterId = 0;
static DWORD            global_overflowThread = 0;
static volatile LONG    global_overflowHanded = 0;
static int              global_overflowHasContext = 0;
static EXCEPTION_RECORD global_overflowRecord;
static CONTEXT          global_overflowContext;

static DWORD WINAPI crashWriter(LPVOID) {
    WaitForSingleObject(global_overflowAsked, INFINITE);
    EXCEPTION_POINTERS info;
    info.ExceptionRecord = &global_overflowRecord;
    info.ContextRecord = global_overflowHasContext ? &global_overflowContext
                                                   : nullptr;
    if (takeReportLock()) {
        LOADER_GUARD_TRY {
            handleFault(&info, nullptr, nullptr, nullptr, 1, 0, global_overflowThread);
        } LOADER_GUARD_EXCEPT { }
        giveReportLock();
    }
    SetEvent(global_overflowWritten);
    return 0;
}

static void handOverOverflow(const EXCEPTION_POINTERS* info) {
    if (!global_overflowAsked || GetCurrentThreadId() == global_crashWriterId)
        return;
    if (InterlockedCompareExchange(&global_overflowHanded, 1, 0) != 0) return;
    memcpy(&global_overflowRecord, info->ExceptionRecord,
           sizeof(global_overflowRecord));
    if (info->ContextRecord) {
        memcpy(&global_overflowContext, info->ContextRecord,
               sizeof(global_overflowContext));
        global_overflowHasContext = 1;
    }
    global_overflowThread = GetCurrentThreadId();
    SetEvent(global_overflowAsked);
    WaitForSingleObject(global_overflowWritten, LOADER_OVERFLOW_WAIT_MS);
}

static int stackIsLow() {
    ULONG_PTR low = 0, high = 0;
    GetCurrentThreadStackLimits(&low, &high);
    const ULONG_PTR here = (ULONG_PTR)&low;
    return here > low && here < high && here - low < LOADER_STOP_STACK_LEAST;
}

static LONG WINAPI reportCrash(EXCEPTION_POINTERS* info) {
    if (!info || !info->ExceptionRecord) return EXCEPTION_CONTINUE_SEARCH;
    if (info->ExceptionRecord->ExceptionCode == EXCEPTION_STACK_OVERFLOW) {
        handOverOverflow(info);
        return EXCEPTION_CONTINUE_SEARCH;
    }
    if (stackIsLow() || !takeReportLock()) return EXCEPTION_CONTINUE_SEARCH;
    LOADER_GUARD_TRY {
        const RecentFault* recent = recentFault(GetCurrentThreadId(),
                                                info->ExceptionRecord);
        if (!recent) {
            handleFault(info, nullptr, nullptr, nullptr, 1, 1, GetCurrentThreadId());
        } else if (recent->caught && recent->reported) {
            writeLog("CRASH the fault written at %s as caught was not caught "
                     "after all, so the game stops", recent->stamp);
        } else if (recent->caught && recent->stamp[0]) {
            writeLog("CRASH a repeat of the fault first written at %s as caught "
                     "was not caught after all, so the game stops",
                     recent->stamp);
        } else if (recent->caught) {
            char what[160];
            faultInWords(info->ExceptionRecord, what, sizeof(what));
            char where[MAX_PATH + 128];
            framePlainName((uint64_t)info->ExceptionRecord->ExceptionAddress,
                           where, sizeof(where));
            writeLog("CRASH a fault judged caught, and not written, was not "
                     "caught after all, so the game stops: %s, in %s", what,
                     where);
        }
    } LOADER_GUARD_EXCEPT { }
    giveReportLock();
    return EXCEPTION_CONTINUE_SEARCH;
}

struct HaltSeen {
    DWORD    thread;
    LONG     sequence;
    uint64_t returnAddress;
    int      caught;
    int      reported;
    char     stamp[LOADER_LOG_STAMP_MOST];
};

static HaltSeen      global_haltsSeen[LOADER_RECENT_FAULTS];
static volatile LONG global_haltNext = 0;

static HaltSeen* noteHalt(uint64_t returnAddress) {
    const LONG next = InterlockedIncrement(&global_haltNext);
    HaltSeen* halt = &global_haltsSeen[(next - 1) % LOADER_RECENT_FAULTS];
    halt->thread = 0;
    halt->sequence = next;
    halt->caught = 0;
    halt->reported = 0;
    halt->stamp[0] = 0;
    halt->returnAddress = returnAddress;
    halt->thread = GetCurrentThreadId();
    return halt;
}

static HaltSeen* haltBefore(DWORD thread, uint64_t address) {
    HaltSeen* newest = nullptr;
    for (int i = 0; i < LOADER_RECENT_FAULTS; ++i) {
        HaltSeen* halt = &global_haltsSeen[i];
        if (halt->thread == thread && address >= halt->returnAddress
            && address - halt->returnAddress <= 1
            && (!newest || halt->sequence - newest->sequence > 0))
            newest = halt;
    }
    return newest;
}

static void watchBreakpoint(EXCEPTION_POINTERS* info) {
    const DWORD thread = GetCurrentThreadId();
    const uint64_t at = (uint64_t)info->ExceptionRecord->ExceptionAddress;
    HaltSeen* halt = haltBefore(thread, at);
    if (halt && !halt->reported) {
        halt->thread = 0;
    } else if (halt) {
        RecentFault* recent = &global_recentFaults[global_recentNext];
        global_recentNext = (global_recentNext + 1) % LOADER_RECENT_FAULTS;
        memset(recent, 0, sizeof(*recent));
        recent->thread = thread;
        recent->record = info->ExceptionRecord;
        recent->address = at;
        recent->caught = halt->caught;
        recent->reported = halt->reported;
        formatInto(recent->stamp, sizeof(recent->stamp), "%s", halt->stamp);
        halt->thread = 0;
        return;
    }
    CallChain* chain = &global_chain;
    followCallChain(info->ContextRecord, 1, chain);
    char mod[MAX_PATH];
    if (!callingModOf(chain, mod, sizeof(mod))) return;
    handleFault(info, nullptr, nullptr, mod, 0, 1, thread);
}

static LONG CALLBACK watchExceptions(EXCEPTION_POINTERS* info) {
    if (!info || !info->ExceptionRecord) return EXCEPTION_CONTINUE_SEARCH;
    const DWORD code = info->ExceptionRecord->ExceptionCode;
    if (code == EXCEPTION_BREAKPOINT) {
        if (stackIsLow() || !takeReportLock()) return EXCEPTION_CONTINUE_SEARCH;
        LOADER_GUARD_TRY {
            watchBreakpoint(info);
        } LOADER_GUARD_EXCEPT { }
        giveReportLock();
        return EXCEPTION_CONTINUE_SEARCH;
    }
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_STACK_OVERFLOW
        && code != EXCEPTION_ILLEGAL_INSTRUCTION && code != 0xC0000409
        && code != EXCEPTION_IN_PAGE_ERROR
        && code != EXCEPTION_INT_DIVIDE_BY_ZERO)
        return EXCEPTION_CONTINUE_SEARCH;
    if (code == EXCEPTION_STACK_OVERFLOW) {
        handOverOverflow(info);
        return EXCEPTION_CONTINUE_SEARCH;
    }
    if (stackIsLow() || !takeReportLock()) return EXCEPTION_CONTINUE_SEARCH;
    LOADER_GUARD_TRY {
        handleFault(info, nullptr, nullptr, nullptr, 0, 1, GetCurrentThreadId());
    } LOADER_GUARD_EXCEPT { }
    giveReportLock();
    return EXCEPTION_CONTINUE_SEARCH;
}

static void narrowText(char* out, size_t room, const wchar_t* text) {
    size_t at = 0;
    if (text) for (; text[at] && at + 1 < room; ++at) out[at] = (char)text[at];
    out[at] = 0;
}

static void reportBadArgument(const wchar_t* expression, const wchar_t* function,
                              const wchar_t* file, unsigned int line,
                              uintptr_t reserved) {
    (void)reserved;
    char saidWhat[256], inWhat[128], whichFile[MAX_PATH];
    narrowText(saidWhat, sizeof(saidWhat), expression);
    narrowText(inWhat, sizeof(inWhat), function);
    narrowText(whichFile, sizeof(whichFile), file);
    writeLog("ERROR a bounded call refused its arguments: %s in %s, %s line %u",
             saidWhat[0] ? saidWhat : "no expression given",
             inWhat[0] ? inWhat : "an unnamed function",
             whichFile[0] ? whichFile : "no file", line);
}



LOADER_EXPORT void LoaderReportBadArgument(LoaderHandle, const char* plugin,
                                           const char* saidWhat,
                                           const char* inWhat,
                                           const char* whichFile,
                                           unsigned int line) {
    writeLog("ERROR %s handed a bounded call more than it could hold: %s in "
             "%s, %s line %u. The call was refused rather than allowed to end "
             "the process, so what it was writing is empty or cut short",
             plugin && *plugin ? plugin : "a plugin",
             saidWhat && *saidWhat ? saidWhat : "no expression given",
             inWhat && *inWhat ? inWhat : "an unnamed function",
             whichFile && *whichFile ? whichFile : "no file", line);
}

static void watchForCrashes() {
    InitializeCriticalSection(&global_reportLock);
    global_reportLockReady = true;
    global_overflowAsked = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    global_overflowWritten = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE writer = nullptr;
    if (global_overflowAsked && global_overflowWritten)
        writer = CreateThread(nullptr, 0, crashWriter, nullptr, 0,
                              &global_crashWriterId);
    if (writer) {
        CloseHandle(writer);
    } else {
        if (global_overflowAsked) CloseHandle(global_overflowAsked);
        if (global_overflowWritten) CloseHandle(global_overflowWritten);
        global_overflowAsked = nullptr;
        global_overflowWritten = nullptr;
    }
    SetUnhandledExceptionFilter(reportCrash);
    AddVectoredExceptionHandler(1, watchExceptions);
    _set_invalid_parameter_handler(reportBadArgument);
}




LOADER_EXPORT int LoaderDescribeFault(LoaderHandle, void* pointers,
                                      const char* plugin, const char* during) {
    EXCEPTION_POINTERS* info = (EXCEPTION_POINTERS*)pointers;
    if (!info || !info->ExceptionRecord || stackIsLow() || !takeReportLock())
        return EXCEPTION_EXECUTE_HANDLER;
    const char* who = plugin && *plugin ? plugin : "a plugin";
    LOADER_GUARD_TRY {
        const RecentFault* recent = recentFault(GetCurrentThreadId(),
                                                info->ExceptionRecord);
        if (!recent) {
            handleFault(info, who, during, nullptr, 0, 1, GetCurrentThreadId());
        } else if (recent->reported && during && *during) {
            writeLog("ERROR the fault written at %s was caught by %s's guard "
                     "while %s", recent->stamp, who, during);
        }
    } LOADER_GUARD_EXCEPT { }
    giveReportLock();
    return EXCEPTION_EXECUTE_HANDLER;
}




#define LOADER_HALT_CALLS_FEWEST     1000
#define LOADER_HALT_TABLE_SLOTS      65536
#define LOADER_ASSERT_LABEL_REACH    24
#define LOADER_ASSERT_RECORD_SPAN    0x40
#define LOADER_STOP_TEXT_MOST        384
#define LOADER_STOP_LINES_MOST       4

enum AssertField {
    ASSERT_MESSAGE, ASSERT_EXPRESSION, ASSERT_FUNCTION, ASSERT_FILE,
    ASSERT_LINE, ASSERT_FIELDS
};

static const char* const assertLabels[ASSERT_FIELDS] = {
    "assert-msg", "assert-expr", "assert-func", "assert-file", "assert-line"
};

static const char haltHookName[] = "the game's halt function";

static uint64_t      global_assertField[ASSERT_FIELDS];
static volatile LONG global_stopLines = 0;

static int gameSection(const char* name, uint8_t** first, size_t* size) {
    uint8_t* base = (uint8_t*)GetModuleHandleW(nullptr);
    auto* dos = (IMAGE_DOS_HEADER*)base;
    auto* nt = (IMAGE_NT_HEADERS64*)(base + dos->e_lfanew);
    auto* sec = IMAGE_FIRST_SECTION(nt);
    const size_t length = strlen(name);
    if (length > 8) return 0;
    for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec)
        if (memcmp(sec->Name, name, length) == 0
            && (length == 8 || sec->Name[length] == 0)) {
            *first = base + sec->VirtualAddress;
            *size = sec->Misc.VirtualSize;
            return 1;
        }
    return 0;
}

struct CallCount {
    uint64_t target;
    uint32_t count;
};

static uint64_t findHaltFunction(const char** reason) {
    uint8_t* text = nullptr;
    size_t size = 0;
    if (!gameSection(".text", &text, &size)) {
        *reason = "the game has no .text section";
        return 0;
    }
    auto* table = (CallCount*)VirtualAlloc(nullptr,
                                           sizeof(CallCount) * LOADER_HALT_TABLE_SLOTS,
                                           MEM_COMMIT | MEM_RESERVE,
                                           PAGE_READWRITE);
    if (!table) {
        *reason = "Windows gave no memory to count the game's calls";
        return 0;
    }
    uint64_t best = 0;
    uint32_t bestCount = 0;
    int readable = 1;
    LOADER_GUARD_TRY {
        for (size_t at = 0; at + 6 <= size; ++at) {
            if (text[at] != 0xE8 || text[at + 5] != 0xCC) continue;
            int32_t rel = 0;
            memcpy(&rel, text + at + 1, 4);
            const int64_t to = (int64_t)at + 5 + rel;
            if (to < 0 || (uint64_t)to >= size) continue;
            const uint64_t target = (uint64_t)(text + to);
            uint32_t slot = (uint32_t)((target * 0x9E3779B97F4A7C15ull) >> 48)
                          & (LOADER_HALT_TABLE_SLOTS - 1);
            for (uint32_t probe = 0; probe < LOADER_HALT_TABLE_SLOTS; ++probe) {
                CallCount* entry = &table[slot];
                if (entry->target == 0) entry->target = target;
                if (entry->target == target) {
                    if (++entry->count > bestCount) {
                        bestCount = entry->count;
                        best = target;
                    }
                    break;
                }
                slot = (slot + 1) & (LOADER_HALT_TABLE_SLOTS - 1);
            }
        }
    } LOADER_GUARD_EXCEPT { readable = 0; }
    VirtualFree(table, 0, MEM_RELEASE);
    if (!readable) {
        *reason = "the game's code could not be read";
        return 0;
    }
    if (bestCount < LOADER_HALT_CALLS_FEWEST) {
        *reason = "no function of the game is called often enough just before "
                  "an int3 to be its halt function";
        return 0;
    }
    return best;
}

static int findAssertRecord(const char** reason) {
    uint8_t *text = nullptr, *rdata = nullptr, *data = nullptr;
    size_t textSize = 0, rdataSize = 0, dataSize = 0;
    memset(global_assertField, 0, sizeof(global_assertField));
    if (!gameSection(".text", &text, &textSize)
        || !gameSection(".rdata", &rdata, &rdataSize)
        || !gameSection(".data", &data, &dataSize)) {
        *reason = "the game lacks a .text, .rdata or .data section";
        return 0;
    }
    uint64_t label[ASSERT_FIELDS] = { 0 };
    size_t lea[ASSERT_FIELDS] = { 0 };
    uint64_t field[ASSERT_FIELDS] = { 0 };
    int found = 1;
    LOADER_GUARD_TRY {
        for (int k = 0; k < ASSERT_FIELDS && found; ++k) {
            const char* name = assertLabels[k];
            const size_t length = strlen(name) + 1;
            int copies = 0;
            for (size_t at = 0; at + length <= rdataSize; ++at)
                if (rdata[at] == (uint8_t)name[0]
                    && (at == 0 || rdata[at - 1] == 0)
                    && memcmp(rdata + at, name, length) == 0) {
                    label[k] = (uint64_t)(rdata + at);
                    ++copies;
                }
            if (copies != 1) {
                *reason = "a label of the game's crash report does not stand "
                          "once in its read-only data";
                found = 0;
            }
            lea[k] = SIZE_MAX;
        }
        for (size_t i = 3; found && i + 4 <= textSize; ++i) {
            if (text[i - 2] != 0x8D || (text[i - 1] & 0xC7) != 0x05) continue;
            int32_t displacement = 0;
            memcpy(&displacement, text + i, 4);
            const uint64_t target = (uint64_t)(text + i + 4) + (int64_t)displacement;
            for (int k = 0; k < ASSERT_FIELDS; ++k)
                if (lea[k] == SIZE_MAX && target == label[k])
                    lea[k] = (text[i - 3] >= 0x40 && text[i - 3] <= 0x4F) ? i - 3
                                                                          : i - 2;
        }
        for (int k = 0; k < ASSERT_FIELDS && found; ++k) {
            if (lea[k] == SIZE_MAX) {
                *reason = "a label of the game's crash report is named by no "
                          "instruction";
                found = 0;
                break;
            }
            field[k] = 0;
            for (size_t back = 1; back <= LOADER_ASSERT_LABEL_REACH && back <= lea[k]
                                  && !field[k]; ++back) {
                const size_t q = lea[k] - back;
                const size_t opcode = (text[q] >= 0x40 && text[q] <= 0x4F) ? q + 1
                                                                           : q;
                if (text[opcode] != 0x8B || (text[opcode + 1] & 0xC7) != 0x05)
                    continue;
                const size_t end = opcode + 6;
                if (end > lea[k]) continue;
                int32_t displacement = 0;
                memcpy(&displacement, text + opcode + 2, 4);
                const uint64_t target = (uint64_t)(text + end)
                                      + (int64_t)displacement;
                if (target >= (uint64_t)data && target < (uint64_t)data + dataSize)
                    field[k] = target;
            }
            if (!field[k]) {
                *reason = "a field of the game's check record is loaded by no "
                          "instruction before its label";
                found = 0;
            }
        }
    } LOADER_GUARD_EXCEPT {
        *reason = "the game's code could not be read";
        found = 0;
    }
    if (!found) return 0;

    uint64_t lowest = field[0], highest = field[0];
    for (int k = 0; k < ASSERT_FIELDS; ++k) {
        for (int j = 0; j < k; ++j)
            if (field[j] == field[k]) {
                *reason = "two fields of the game's check record are one";
                return 0;
            }
        if (field[k] < lowest) lowest = field[k];
        if (field[k] > highest) highest = field[k];
    }
    if (highest - lowest >= LOADER_ASSERT_RECORD_SPAN) {
        *reason = "the fields found for the game's check record are too far "
                  "apart to be one record";
        return 0;
    }
    memcpy(global_assertField, field, sizeof(global_assertField));
    return 1;
}

static void readStopText(int which, char* out, size_t room) {
    out[0] = 0;
    if (!global_assertField[which]) return;
    const uint64_t imageEnd = global_gameModuleBase + global_gameModuleSize;
    LOADER_GUARD_TRY {
        const uint64_t text = *(const uint64_t*)global_assertField[which];
        if (text >= global_gameModuleBase && text < imageEnd) {
            const char* from = (const char*)text;
            size_t at = 0;
            while (at + 1 < room && text + at < imageEnd && from[at]) {
                const unsigned char c = (unsigned char)from[at];
                out[at] = (c < 0x20 || c == 0x7F) ? ' ' : (char)c;
                ++at;
            }
            out[at] = 0;
        }
    } LOADER_GUARD_EXCEPT { out[0] = 0; }
}

static uint32_t readStopLine() {
    uint32_t line = 0;
    if (!global_assertField[ASSERT_LINE]) return 0;
    LOADER_GUARD_TRY { line = *(const uint32_t*)global_assertField[ASSERT_LINE]; }
    LOADER_GUARD_EXCEPT { line = 0; }
    return line;
}

static CONTEXT global_stopContext;

static int inPartOne();

static int writeStopReport(const SavedRegisters* saved, uint64_t gameStack,
                           uint64_t returnAddress, const char* check) {
    CONTEXT* context = &global_stopContext;
    memset(context, 0, sizeof(*context));
    context->ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
    context->Rip = returnAddress;
    context->Rsp = gameStack + 8;
    context->Rax = saved->rax; context->Rcx = saved->rcx; context->Rdx = saved->rdx;
    context->Rbx = saved->rbx; context->Rbp = saved->rbp; context->Rsi = saved->rsi;
    context->Rdi = saved->rdi; context->R8 = saved->r8;   context->R9 = saved->r9;
    context->R10 = saved->r10; context->R11 = saved->r11; context->R12 = saved->r12;
    context->R13 = saved->r13; context->R14 = saved->r14; context->R15 = saved->r15;
    CallChain* chain = &global_chain;
    followCallChain(context, 1, chain);

    char where[MAX_PATH + 128];
    framePlainName(returnAddress, where, sizeof(where));
    char catcher[MAX_PATH];
    catcher[0] = 0;
    const int caught = inPartOne()
        && faultVerdict(chain, catcher, sizeof(catcher)) == LOADER_FAULT_CAUGHT
        && isOurModule(chain->frame[chain->catcher]);
    char mod[MAX_PATH];
    char madeBy[MAX_PATH + 32];
    madeBy[0] = 0;
    if (caught && callingModOf(chain, mod, sizeof(mod)))
        formatInto(madeBy, sizeof(madeBy), ", in a call made by %s", mod);
    Report* report = &global_report;
    if (caught)
        reportBegin(report, "ERROR", "the game stopped itself on its own check%s, "
                    "in %s on thread %lu%s, and a guard in %s caught the stop, so the "
                    "game runs on, but the game's check lock stays taken, so a later "
                    "failed check can hang the game", check, where,
                    GetCurrentThreadId(), madeBy, catcher);
    else
        reportBegin(report, "CRASH", "the game stopped itself on its own check%s, "
                    "in %s on thread %lu", check, where, GetCurrentThreadId());
    char callers[2048];
    plainFrames(chain->frame + 1, chain->count > 1 ? chain->count - 1 : 0,
                callers, sizeof(callers));
    if (callers[0]) reportLine(report, "called from %s", callers);
    if (chain->cut) {
        char guessed[2048];
        plainFrames(chain->guess, chain->guessCount, guessed, sizeof(guessed));
        reportLine(report, "the chain of calls cannot be followed further%s%s",
                   guessed[0] ? "; loose values on the stack after it point "
                   "into " : "", guessed);
    }
    reportLine(report, "%s", "the lines below are the raw dump, for reading "
               "with the map files");
    char place[MAX_PATH + 128];
    frameRawName(returnAddress, place, sizeof(place));
    reportLine(report, "raw the stop at %s", place);
    rawDump(report, context, chain, !caught);
    reportEnd(report);
    return caught;
}

static void onGameHalt(void* registers, void*) {
    if (stackIsLow()) return;

    const SavedRegisters* saved = (const SavedRegisters*)registers;
    const uint64_t gameStack = (uint64_t)registers + 0x78;
    uint64_t returnAddress = 0;
    if (!readQwordGuarded(gameStack, &returnAddress)) return;
    HaltSeen* halt = noteHalt(returnAddress);
    if (InterlockedIncrement(&global_stopLines) > LOADER_STOP_LINES_MOST) return;

    char message[LOADER_STOP_TEXT_MOST], expression[LOADER_STOP_TEXT_MOST];
    char function[LOADER_STOP_TEXT_MOST], file[LOADER_STOP_TEXT_MOST];
    readStopText(ASSERT_MESSAGE, message, sizeof(message));
    readStopText(ASSERT_EXPRESSION, expression, sizeof(expression));
    readStopText(ASSERT_FUNCTION, function, sizeof(function));
    readStopText(ASSERT_FILE, file, sizeof(file));
    const uint32_t lineNumber = readStopLine();

    char check[LOADER_STOP_TEXT_MOST * 4 + 128];
    if (!message[0] && !function[0] && !file[0]) {
        formatInto(check, sizeof(check), "%s", ", with no text recorded");
    } else {
        char what[LOADER_STOP_TEXT_MOST + 32];
        if (!expression[0] || strcmp(expression, "HALT") == 0)
            formatInto(what, sizeof(what), "%s", "a halt");
        else
            formatInto(what, sizeof(what), "the check \"%s\" failed", expression);
        formatInto(check, sizeof(check), ": \"%s\" (%s in %s, %s line %u)",
                   message[0] ? message : "no message", what,
                   function[0] ? function : "an unnamed function",
                   file[0] ? file : "no file", lineNumber);
    }

    if (!takeReportLock()) return;
    LOADER_GUARD_TRY {
        halt->caught = writeStopReport(saved, gameStack, returnAddress, check);
        halt->reported = 1;
        stampText(global_report.stamp, halt->stamp, sizeof(halt->stamp));
    } LOADER_GUARD_EXCEPT { }
    giveReportLock();
}

static void watchGameStops() {
    const char* reason = "";
    const uint64_t halt = findHaltFunction(&reason);
    if (!halt) {
        writeLog("CRASH lines for the game's own failed checks will not be "
                 "written: %s", reason);
        return;
    }
    if (!findAssertRecord(&reason))
        writeLog("CRASH lines for the game's own failed checks will carry no "
                 "text from the game: %s", reason);
    if (!LoaderHookAddress(nullptr, haltHookName, halt, onGameHalt, nullptr))
        writeLog("CRASH lines for the game's own failed checks will not be "
                 "written: the game's halt function could not be hooked");
}


static bool describeGame() {
    HMODULE mod = GetModuleHandleW(nullptr);
    char path[MAX_PATH];
    const DWORD length = GetModuleFileNameA(mod, path, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return false;
    const char* slash = strrchr(path, '\\');
    formatInto(global_exeName, sizeof(global_exeName), "%s",
               slash ? slash + 1 : path);

    auto* dos = (IMAGE_DOS_HEADER*)mod;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    auto* nt = (IMAGE_NT_HEADERS64*)((uint8_t*)mod + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return false;

    global_gameModuleBase = (uint64_t)mod;
    global_gameModuleSize = nt->OptionalHeader.SizeOfImage;
    global_gameTimeDateStamp = nt->FileHeader.TimeDateStamp;
    global_gameCheckSum = nt->OptionalHeader.CheckSum;

    auto* sec = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec)
        if (memcmp(sec->Name, ".text", 5) == 0) {
            global_gameTextBase = (uint64_t)mod + sec->VirtualAddress;
            global_gameTextSize = sec->Misc.VirtualSize;
        }
    if (!global_gameTextBase) return false;

    DWORD dummy = 0;
    DWORD sz = GetFileVersionInfoSizeA(path, &dummy);
    if (sz) {
        void* buf = malloc(sz);
        if (buf && GetFileVersionInfoA(path, 0, sz, buf)) {
            VS_FIXEDFILEINFO* ffi = nullptr; UINT len = 0;
            if (VerQueryValueA(buf, "\\", (LPVOID*)&ffi, &len) && ffi) {
                global_gameFileVersion[0] = HIWORD(ffi->dwFileVersionMS);
                global_gameFileVersion[1] = LOWORD(ffi->dwFileVersionMS);
                global_gameFileVersion[2] = HIWORD(ffi->dwFileVersionLS);
                global_gameFileVersion[3] = LOWORD(ffi->dwFileVersionLS);
            }
        }
        free(buf);
    }
    return true;
}




static const DWORD loadOrderReadMostBytes = 10u * 1024u * 1024u;

static CRITICAL_SECTION global_orderLock;
static bool             global_orderLockReady = false;

static const char matchedLine[] = "; Last matched with MountOrder in modloader.ini:";
static const char matchedMadeLine[] = "; That modloader.ini was made:";
static const char oldLoadOrderFirstLine[] =
    "; loadorder.txt - the order plugins load in";


struct NameList {
    char*  text;
    char** names;
    int    count;
};

static void freeNameList(NameList* list) {
    free(list->names);
    free(list->text);
    memset(list, 0, sizeof(*list));
}

static int namesAtCommas(char* text, NameList* list);

static const int loadOrderComment     = 0;
static const int loadOrderEntry       = 1;
static const int loadOrderMatched     = 2;
static const int loadOrderMatchedMade = 3;


struct LoadOrderLine {
    const char* start;
    const char* end;
    const char* first;
    const char* last;
    int         kind;
    int         ended;
};

static int nextLoadOrderLine(const char** at, const char* end,
                             LoadOrderLine* line) {
    if (!*at || *at >= end) return 0;
    const char* first = *at;
    const char* last = first;
    while (last < end && *last != '\r' && *last != '\n') ++last;
    const char* after = last;
    if (after < end && *after == '\r') ++after;
    if (after < end && *after == '\n') ++after;
    line->start = *at;
    line->end = after;
    line->ended = after > last;
    while (first < last && (*first == ' ' || *first == '\t')) ++first;
    while (last > first && (last[-1] == ' ' || last[-1] == '\t')) --last;
    line->first = first;
    line->last = last;
    const size_t length = (size_t)(last - first);
    const size_t matchedLength = sizeof(matchedLine) - 1;
    const size_t madeLength = sizeof(matchedMadeLine) - 1;
    if (length >= madeLength && memcmp(first, matchedMadeLine, madeLength) == 0)
        line->kind = loadOrderMatchedMade;
    else if (length >= matchedLength
             && memcmp(first, matchedLine, matchedLength) == 0)
        line->kind = loadOrderMatched;
    else if (!length || *first == ';' || *first == '#')
        line->kind = loadOrderComment;
    else
        line->kind = loadOrderEntry;
    *at = after;
    return 1;
}

static int entryIsArchive(const char* first, const char* last) {
    static const char extension[] = ".psarc";
    const size_t length = sizeof(extension) - 1;
    return (size_t)(last - first) >= length
        && memcmp(last - length, extension, length) == 0;
}

static int sameFileName(const char* a, const char* b) {
    if (strcmp(a, b) == 0) return 1;
    wchar_t wideA[MAX_PATH], wideB[MAX_PATH];
    return MultiByteToWideChar(CP_UTF8, 0, a, -1, wideA, MAX_PATH)
        && MultiByteToWideChar(CP_UTF8, 0, b, -1, wideB, MAX_PATH)
        && CompareStringOrdinal(wideA, -1, wideB, -1, TRUE) == CSTR_EQUAL;
}

static int compareFileNames(const wchar_t* a, const wchar_t* b) {
    const int compared = CompareStringOrdinal(a, -1, b, -1, TRUE);
    if (compared == CSTR_LESS_THAN) return -1;
    if (compared == CSTR_GREATER_THAN) return 1;
    return wcscmp(a, b);
}

static int compareUtf8Names(const void* pa, const void* pb) {
    const char* a = *(const char* const*)pa;
    const char* b = *(const char* const*)pb;
    wchar_t wideA[MAX_PATH], wideB[MAX_PATH];
    if (!MultiByteToWideChar(CP_UTF8, 0, a, -1, wideA, MAX_PATH)
        || !MultiByteToWideChar(CP_UTF8, 0, b, -1, wideB, MAX_PATH))
        return strcmp(a, b);
    return compareFileNames(wideA, wideB);
}

static int compareAnsiNames(const char* a, const char* b) {
    wchar_t wideA[MAX_PATH], wideB[MAX_PATH];
    if (!MultiByteToWideChar(CP_ACP, 0, a, -1, wideA, MAX_PATH)
        || !MultiByteToWideChar(CP_ACP, 0, b, -1, wideB, MAX_PATH))
        return _stricmp(a, b);
    return compareFileNames(wideA, wideB);
}

static int compareFoundFiles(const void* pa, const void* pb) {
    return compareAnsiNames((const char*)pa, (const char*)pb);
}

static int entryNames(const char* first, const char* last, const char* name,
                      int exact) {
    const size_t length = (size_t)(last - first);
    if (exact) return length == strlen(name) && memcmp(first, name, length) == 0;
    char entry[MAX_PATH * 3];
    if (length >= sizeof(entry)) return 0;
    memcpy(entry, first, length);
    entry[length] = 0;
    return sameFileName(entry, name);
}

static int32_t placeInLoadOrder(const NameList* list, const char* name,
                                int exact) {
    for (int i = 0; i < list->count; ++i)
        if (exact ? strcmp(list->names[i], name) == 0
                  : sameFileName(list->names[i], name))
            return i;
    return INT32_MAX;
}

static char* readOpenFile(HANDLE file, DWORD* length, DWORD* error) {
    LARGE_INTEGER size = {};
    char* text = nullptr;
    DWORD got = 0;
    if (!GetFileSizeEx(file, &size)) *error = GetLastError();
    else if (size.QuadPart > (LONGLONG)loadOrderReadMostBytes)
        *error = ERROR_FILE_TOO_LARGE;
    if (*error == ERROR_SUCCESS) {
        text = (char*)malloc((size_t)size.QuadPart + 1);
        if (!text) *error = ERROR_NOT_ENOUGH_MEMORY;
        else if (!ReadFile(file, text, (DWORD)size.QuadPart, &got, nullptr))
            *error = GetLastError();
    }
    CloseHandle(file);
    if (*error != ERROR_SUCCESS) {
        free(text);
        return nullptr;
    }
    text[got] = 0;
    *length = got;
    return text;
}

static char* readFileText(const char* path, DWORD* length, DWORD* error) {
    *length = 0;
    *error = ERROR_SUCCESS;
    const HANDLE file = CreateFileA(path, GENERIC_READ,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE
                                        | FILE_SHARE_DELETE,
                                    nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        *error = GetLastError();
        return nullptr;
    }
    return readOpenFile(file, length, error);
}

static char* readFileTextWide(const wchar_t* path, DWORD* length, DWORD* error) {
    *length = 0;
    *error = ERROR_SUCCESS;
    const HANDLE file = CreateFileW(path, GENERIC_READ,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE
                                        | FILE_SHARE_DELETE,
                                    nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        *error = GetLastError();
        return nullptr;
    }
    return readOpenFile(file, length, error);
}

static char* readLoadOrderText(DWORD* length, DWORD* error) {
    return readFileText(global_loadorderPath, length, error);
}

static int readLoadOrder(NameList* list, int archivesOnly, NameList* matched,
                         int* hasMatched, char* matchedMade, size_t madeRoom,
                         const char* otherwise) {
    memset(list, 0, sizeof(*list));
    if (matched) memset(matched, 0, sizeof(*matched));
    if (hasMatched) *hasMatched = 0;
    if (matchedMade && madeRoom) matchedMade[0] = 0;
    DWORD length = 0, error = ERROR_SUCCESS;
    EnterCriticalSection(&global_orderLock);
    char* text = readLoadOrderText(&length, &error);
    LeaveCriticalSection(&global_orderLock);
    if (!text) {
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
            return 1;
        writeLog("LOAD ORDER %s could not be read (Windows error %lu), so %s",
                 global_loadorderPath, error, otherwise);
        return 0;
    }
    int lines = 1;
    for (DWORD i = 0; i < length; ++i)
        if (text[i] == '\n' || text[i] == '\r') ++lines;
    char** names = (char**)malloc(sizeof(char*) * (size_t)lines);
    if (!names) {
        free(text);
        writeLog("LOAD ORDER %s could not be read: no memory was left, so %s",
                 global_loadorderPath, otherwise);
        return 0;
    }
    const size_t matchedLength = sizeof(matchedLine) - 1;
    const size_t madeLength = sizeof(matchedMadeLine) - 1;
    int count = 0;
    const char* at = text;
    if (length >= 3 && memcmp(at, utf8ByteOrderMark, 3) == 0) at += 3;
    LoadOrderLine line;
    while (nextLoadOrderLine(&at, text + length, &line)) {
        if (line.kind == loadOrderMatchedMade) {
            if (matchedMade && madeRoom)
                copyTrimmed(matchedMade, madeRoom, line.first + madeLength,
                            line.last);
            continue;
        }
        if (line.kind == loadOrderMatched) {
            if (!matched) continue;
            const size_t named = (size_t)(line.last - line.first) - matchedLength;
            char* copy = (char*)malloc(named + 1);
            if (copy) {
                memcpy(copy, line.first + matchedLength, named);
                copy[named] = 0;
                freeNameList(matched);
                if (namesAtCommas(copy, matched) && hasMatched) *hasMatched = 1;
            }
            continue;
        }
        if (line.kind != loadOrderEntry) continue;
        if (archivesOnly && !entryIsArchive(line.first, line.last)) continue;
        char* name = text + (line.first - text);
        name[line.last - line.first] = 0;
        names[count++] = name;
    }
    list->text = text;
    list->names = names;
    list->count = count;
    return 1;
}

static const char* defaultLoadOrderText(DWORD* length) {
    *length = 0;
    const HRSRC found = FindResourceA(global_selfModule, "DEFAULT_LOAD_ORDER",
                                      (LPCSTR)RT_RCDATA);
    const HGLOBAL loaded = found ? LoadResource(global_selfModule, found)
                                 : nullptr;
    const char* text = loaded ? (const char*)LockResource(loaded) : nullptr;
    if (!text) return nullptr;
    DWORD size = SizeofResource(global_selfModule, found);
    if (size >= 3 && memcmp(text, utf8ByteOrderMark, 3) == 0) {
        text += 3;
        size -= 3;
    }
    *length = size;
    return size ? text : nullptr;
}

static int textIsBlank(const char* text, size_t length) {
    for (size_t i = 0; i < length; ++i)
        if (text[i] != ' ' && text[i] != '\t' && text[i] != '\r'
            && text[i] != '\n')
            return 0;
    return 1;
}

static size_t beginLoadOrderText(char* out, const char** from,
                                 const char* end) {
    size_t used = 0;
    if (*from && end - *from >= 3 && memcmp(*from, utf8ByteOrderMark, 3) == 0) {
        memcpy(out, *from, 3);
        used = 3;
        *from += 3;
    }
    if (*from && !textIsBlank(*from, (size_t)(end - *from))) return used;
    DWORD length = 0;
    const char* text = defaultLoadOrderText(&length);
    if (text) {
        memcpy(out + used, text, length);
        used += length;
        if (out[used - 1] != '\n' && out[used - 1] != '\r') {
            out[used++] = '\r';
            out[used++] = '\n';
        }
    }
    *from = end;
    return used;
}

static DWORD writeFileText(const char* path, const char* text, size_t length) {
    char newPath[MAX_PATH];
    if (!formatInto(newPath, sizeof(newPath), "%s.new", path))
        return ERROR_FILENAME_EXCED_RANGE;
    const HANDLE out = CreateFileA(newPath, GENERIC_WRITE, 0, nullptr,
                                   CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                                   nullptr);
    if (out == INVALID_HANDLE_VALUE) return GetLastError();
    DWORD error = ERROR_SUCCESS;
    DWORD written = 0;
    if (!WriteFile(out, text, (DWORD)length, &written, nullptr))
        error = GetLastError();
    else if (written != (DWORD)length) error = ERROR_WRITE_FAULT;
    else if (!FlushFileBuffers(out)) error = GetLastError();
    CloseHandle(out);
    if (error == ERROR_SUCCESS
        && !MoveFileExA(newPath, path, MOVEFILE_REPLACE_EXISTING))
        error = GetLastError();
    if (error != ERROR_SUCCESS) DeleteFileA(newPath);
    return error;
}

static DWORD writeLoadOrderText(const char* text, size_t length) {
    return writeFileText(global_loadorderPath, text, length);
}

static int fitsLoadOrderLine(const char* name) {
    const size_t length = strlen(name);
    return length && name[0] != ';' && name[0] != '#' && name[0] != ' '
        && name[0] != '\t' && name[length - 1] != ' '
        && name[length - 1] != '\t' && !strpbrk(name, "\r\n");
}

static void addToLoadOrder(const char* const* names, int count, int exact,
                           const char* what) {
    if (count <= 0) return;
    EnterCriticalSection(&global_orderLock);
    DWORD oldLength = 0, error = ERROR_SUCCESS;
    char* old = readLoadOrderText(&oldLength, &error);
    if (!old && error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) {
        writeLog("LOAD ORDER %s could not be read (Windows error %lu), so the "
                 "%s(s) it does not name were not added to it",
                 global_loadorderPath, error, what);
        LeaveCriticalSection(&global_orderLock);
        return;
    }
    const char* end = old ? old + oldLength : nullptr;
    const char* entries = old;
    if (old && oldLength >= 3 && memcmp(old, utf8ByteOrderMark, 3) == 0)
        entries += 3;
    const char** adding = (const char**)malloc(sizeof(char*) * (size_t)count);
    int addingCount = 0;
    size_t room = (size_t)oldLength + 16;
    for (int i = 0; adding && i < count; ++i) {
        const char* name = names[i];
        int named = 0;
        for (int k = 0; k < addingCount && !named; ++k)
            named = exact ? strcmp(adding[k], name) == 0
                          : sameFileName(adding[k], name);
        const char* at = entries;
        LoadOrderLine line;
        while (!named && nextLoadOrderLine(&at, end, &line))
            named = line.kind == loadOrderEntry
                 && entryNames(line.first, line.last, name, exact);
        if (named) continue;
        if (!fitsLoadOrderLine(name)) {
            writeLog("LOAD ORDER the %s %s is not added to %s: a name that "
                     "begins with ; or #, or has a blank or tab at either end, "
                     "cannot be written there", what, name,
                     global_loadorderPath);
            continue;
        }
        adding[addingCount++] = name;
        room += strlen(name) + 2;
    }
    DWORD defaultLength = 0;
    defaultLoadOrderText(&defaultLength);
    room += defaultLength;
    char* text = adding && addingCount ? (char*)malloc(room) : nullptr;
    if (!adding || (addingCount && !text)) {
        writeLog("LOAD ORDER the %s(s) %s does not name were not added to it: "
                 "no memory was left", what, global_loadorderPath);
    } else if (addingCount) {
        const char* from = old;
        size_t used = beginLoadOrderText(text, &from, end);
        const char* at = from;
        LoadOrderLine line;
        int ended = 1;
        while (nextLoadOrderLine(&at, end, &line)) {
            if (line.kind == loadOrderMatched || line.kind == loadOrderMatchedMade)
                continue;
            memcpy(text + used, line.start, (size_t)(line.end - line.start));
            used += (size_t)(line.end - line.start);
            ended = line.ended;
        }
        if (!ended) {
            text[used++] = '\r';
            text[used++] = '\n';
        }
        for (int i = 0; i < addingCount; ++i) {
            const size_t length = strlen(adding[i]);
            memcpy(text + used, adding[i], length);
            used += length;
            text[used++] = '\r';
            text[used++] = '\n';
        }
        at = from;
        while (nextLoadOrderLine(&at, end, &line)) {
            if (line.kind != loadOrderMatched && line.kind != loadOrderMatchedMade)
                continue;
            memcpy(text + used, line.start, (size_t)(line.end - line.start));
            used += (size_t)(line.end - line.start);
            if (!line.ended) {
                text[used++] = '\r';
                text[used++] = '\n';
            }
        }
        error = writeLoadOrderText(text, used);
        if (error != ERROR_SUCCESS)
            writeLog("LOAD ORDER %d %s(s) it does not name could not be added "
                     "to %s (Windows error %lu)", addingCount, what,
                     global_loadorderPath, error);
    }
    free(text);
    free(adding);
    free(old);
    LeaveCriticalSection(&global_orderLock);
}

static int ansiToUtf8(const char* text, char* out, size_t room) {
    wchar_t wide[MAX_PATH];
    out[0] = 0;
    if (!MultiByteToWideChar(CP_ACP, 0, text, -1, wide, MAX_PATH)) return 0;
    if (!WideCharToMultiByte(CP_UTF8, 0, wide, -1, out, (int)room, nullptr,
                             nullptr)) {
        out[0] = 0;
        return 0;
    }
    return 1;
}

#define LOADER_MAX_PLUGINS 128


struct Candidate {
    char     file[MAX_PATH];
    char     name[64];
    char     folder[MAX_PATH];
    int32_t  orderKey;
};

static Candidate global_cand[LOADER_MAX_PLUGINS];
static int global_candCount = 0;

static const char loaderDllName[] = "tlou_plugin_loader.dll";
static const char loaderAsiName[] = "tlou_plugin_loader.asi";
static const char ownAsiName[] = "endure_and_survive.asi";

struct RenamedPlugin {
    const char* oldFolderName;
    const char* oldFileName;
    const char* newFileName;
    const char* oldPagePattern;
};

static const RenamedPlugin renamedPlugins[] = {
    { "Scene Skipper", "scene_skipper.dll", "lets_get_on_with_it.dll",
      "scene_skipper.menupage" },
    { "Inventory and Pickups Modifier", "inventory_and_pickups_modifier.dll",
      "it_was_all_just_lying_there.dll",
      "inventory_and_pickups_modifier*.menupage" },
    { "Better HUD and effects", "better_hud_and_effects.dll",
      "cant_deny_that_view.dll", nullptr },
    { "Grounded Unbounded", "grounded_unbounded.dll", "you_cant_stop_this.dll",
      nullptr },
};

static const char modMenusFolderName[] = "Mod Menu Framework\\Mod Menus";

static bool sameName(const char* a, const char* b) {
    return _stricmp(a, b) == 0;
}

static int32_t candidatePlace(const Candidate* c, const NameList* list) {
    char name[MAX_PATH * 3];
    int32_t place = INT32_MAX;
    if (ansiToUtf8(c->name, name, sizeof(name)))
        place = placeInLoadOrder(list, name, 0);
    const char* slash = strrchr(c->folder, '\\');
    if (place == INT32_MAX && slash && ansiToUtf8(slash + 1, name, sizeof(name)))
        place = placeInLoadOrder(list, name, 0);
    return place;
}

static int candidateNamed(const char* name) {
    for (int i = 0; i < global_candCount; ++i)
        if (sameName(global_cand[i].name, name)) return i;
    return -1;
}

static int folderIsShared(int index);

static void passOverOldCopies() {
    for (const RenamedPlugin& renamed : renamedPlugins) {
        if (candidateNamed(renamed.newFileName) < 0) continue;
        for (int i = 0; i < global_candCount;) {
            const Candidate* c = &global_cand[i];
            if (!sameName(c->name, renamed.oldFileName)) {
                ++i;
                continue;
            }
            writeLog("%-20s NOT LOADED: it is the old copy of %s, which is "
                     "loaded in its place; %s can be removed", c->name,
                     renamed.newFileName,
                     folderIsShared(i) ? c->file : c->folder);
            memmove(&global_cand[i], &global_cand[i + 1],
                    sizeof(Candidate) * (size_t)(global_candCount - i - 1));
            --global_candCount;
        }
    }
}

static void keepRenamedPlaces() {
    const size_t count = _countof(renamedPlugins);
    char newFolders[_countof(renamedPlugins)][MAX_PATH * 3];
    const char* oldFirst[_countof(renamedPlugins)] = {};
    int present[_countof(renamedPlugins)] = {};
    int anyPresent = 0;
    for (size_t k = 0; k < count; ++k) {
        newFolders[k][0] = 0;
        const int index = candidateNamed(renamedPlugins[k].newFileName);
        if (index < 0) continue;
        present[k] = 1;
        anyPresent = 1;
        const char* slash = strrchr(global_cand[index].folder, '\\');
        if (slash) ansiToUtf8(slash + 1, newFolders[k], sizeof(newFolders[k]));
    }
    if (!anyPresent) return;

    EnterCriticalSection(&global_orderLock);
    DWORD length = 0, error = ERROR_SUCCESS;
    char* text = readLoadOrderText(&length, &error);
    if (!text) {
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) {
            char words[768];
            windowsErrorTextUtf8(error, words, sizeof(words));
            writeLog("LOAD ORDER %s could not be read (Windows error %lu: %s), so "
                     "the renamed plugins do not take the places of their old "
                     "names in it", global_loadorderPath, error, words);
        }
        LeaveCriticalSection(&global_orderLock);
        return;
    }
    const char* end = text + length;
    const char* entries = text;
    if (length >= 3 && memcmp(text, utf8ByteOrderMark, 3) == 0) entries += 3;
    size_t room = (size_t)length + 1;
    int changes = 0;
    for (size_t k = 0; k < count; ++k) {
        if (!present[k]) continue;
        const RenamedPlugin& renamed = renamedPlugins[k];
        const char* first = nullptr;
        int named = 0;
        const char* at = entries;
        LoadOrderLine line;
        while (!named && nextLoadOrderLine(&at, end, &line)) {
            if (line.kind != loadOrderEntry) continue;
            if (entryNames(line.first, line.last, renamed.newFileName, 0)
                || (newFolders[k][0]
                    && entryNames(line.first, line.last, newFolders[k], 0)))
                named = 1;
            else if (!first
                     && (entryNames(line.first, line.last, renamed.oldFileName, 0)
                         || entryNames(line.first, line.last,
                                       renamed.oldFolderName, 0)))
                first = line.first;
        }
        if (named || !first) continue;
        oldFirst[k] = first;
        room += strlen(renamed.newFileName);
        ++changes;
    }

    char* out = changes ? (char*)malloc(room) : nullptr;
    if (changes && !out) {
        writeLog("LOAD ORDER the renamed plugins do not take the places of "
                 "their old names in %s: no memory was left",
                 global_loadorderPath);
    } else if (changes) {
        size_t used = (size_t)(entries - text);
        memcpy(out, text, used);
        const char* at = entries;
        LoadOrderLine line;
        while (nextLoadOrderLine(&at, end, &line)) {
            const char* newName = nullptr;
            for (size_t k = 0; k < count && !newName; ++k)
                if (oldFirst[k] && oldFirst[k] == line.first)
                    newName = renamedPlugins[k].newFileName;
            if (!newName) {
                memcpy(out + used, line.start, (size_t)(line.end - line.start));
                used += (size_t)(line.end - line.start);
                continue;
            }
            const size_t before = (size_t)(line.first - line.start);
            const size_t nameLength = strlen(newName);
            const size_t after = (size_t)(line.end - line.last);
            memcpy(out + used, line.start, before);
            used += before;
            memcpy(out + used, newName, nameLength);
            used += nameLength;
            memcpy(out + used, line.last, after);
            used += after;
        }
        error = writeLoadOrderText(out, used);
        if (error != ERROR_SUCCESS) {
            char words[768];
            windowsErrorTextUtf8(error, words, sizeof(words));
            writeLog("LOAD ORDER %s could not be written (Windows error %lu: %s), "
                     "so the renamed plugins do not take the places of their "
                     "old names in it", global_loadorderPath, error, words);
        }
    }
    free(out);
    free(text);
    LeaveCriticalSection(&global_orderLock);
}

static void moveOldPages() {
    wchar_t pagesFolder[MAX_PATH];
    if (_snwprintf_s(pagesFolder, MAX_PATH, _TRUNCATE, L"%s\\%hs", global_modsFolderWide,
                     modMenusFolderName) < 0)
        return;
    for (const RenamedPlugin& renamed : renamedPlugins) {
        if (!renamed.oldPagePattern || candidateNamed(renamed.newFileName) < 0)
            continue;
        wchar_t pattern[MAX_PATH], oldFolder[MAX_PATH];
        if (_snwprintf_s(pattern, MAX_PATH, _TRUNCATE, L"%s\\%hs", pagesFolder,
                         renamed.oldPagePattern) < 0)
            continue;
        const int folderFits = _snwprintf_s(oldFolder, MAX_PATH, _TRUNCATE, L"%s\\%hs",
                                            global_modsFolderWide, renamed.oldFolderName) >= 0;
        WIN32_FIND_DATAW found;
        const HANDLE search = FindFirstFileExW(pattern, FindExInfoBasic, &found,
                                               FindExSearchNameMatch, nullptr, 0);
        if (search == INVALID_HANDLE_VALUE) continue;
        char foldersText[MAX_PATH * 3], foundText[MAX_PATH * 3];
        wideToUtf8(pagesFolder, foldersText, sizeof(foldersText));
        int folderMade = 0;
        do {
            if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            wchar_t page[MAX_PATH], moved[MAX_PATH];
            wideToUtf8(found.cFileName, foundText, sizeof(foundText));
            if (!folderFits
                || _snwprintf_s(page, MAX_PATH, _TRUNCATE, L"%s\\%s", pagesFolder,
                                found.cFileName) < 0
                || _snwprintf_s(moved, MAX_PATH, _TRUNCATE, L"%s\\%s", oldFolder,
                                found.cFileName) < 0) {
                writeLog("%s in %s could not be moved to Mods\\%s: the path "
                         "would be longer than %u character(s), so it stays "
                         "where it is", foundText, foldersText,
                         renamed.oldFolderName, (unsigned)(MAX_PATH - 1));
                continue;
            }
            if (!folderMade) {
                CreateDirectoryW(oldFolder, nullptr);
                folderMade = 1;
            }
            if (MoveFileExW(page, moved, 0)) continue;
            const DWORD error = GetLastError();
            if (error == ERROR_FILE_NOT_FOUND) continue;
            char pageText[MAX_PATH * 3], movedText[MAX_PATH * 3];
            wideToUtf8(page, pageText, sizeof(pageText));
            wideToUtf8(moved, movedText, sizeof(movedText));
            if (error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS) {
                char oldFolderText[MAX_PATH * 3];
                wideToUtf8(oldFolder, oldFolderText, sizeof(oldFolderText));
                writeLog("%s stays where it is: %s already holds a file of that "
                         "name", pageText, oldFolderText);
            } else {
                char words[768];
                windowsErrorTextUtf8(error, words, sizeof(words));
                writeLog("%s could not be moved to %s (Windows error %lu: %s), so it "
                         "stays where it is", pageText, movedText, error, words);
            }
        } while (FindNextFileW(search, &found));
        FindClose(search);
    }
}

static void windowsErrorText(DWORD error, char* out, size_t room) {
    DWORD length = FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM
                                      | FORMAT_MESSAGE_IGNORE_INSERTS,
                                  nullptr, error, 0, out, (DWORD)room, nullptr);
    while (length && strchr("\r\n .", out[length - 1])) --length;
    if (length) out[length] = 0;
    else formatInto(out, room, "Windows gave no text for it");
}

static DWORD writeFileThroughNew(const wchar_t* path, const char* text,
                                 size_t length, DWORD moveFlags) {
    wchar_t newPath[MAX_PATH];
    if (_snwprintf_s(newPath, MAX_PATH, _TRUNCATE, L"%s.new", path) < 0)
        return ERROR_FILENAME_EXCED_RANGE;
    const HANDLE out = CreateFileW(newPath, GENERIC_WRITE, 0, nullptr,
                                   CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                                   nullptr);
    if (out == INVALID_HANDLE_VALUE) return GetLastError();
    DWORD error = ERROR_SUCCESS;
    DWORD written = 0;
    if (!WriteFile(out, text, (DWORD)length, &written, nullptr))
        error = GetLastError();
    else if (written != (DWORD)length) error = ERROR_WRITE_FAULT;
    else if (!FlushFileBuffers(out)) error = GetLastError();
    if (!CloseHandle(out) && error == ERROR_SUCCESS) error = GetLastError();
    if (error == ERROR_SUCCESS && !MoveFileExW(newPath, path, moveFlags))
        error = GetLastError();
    if (error != ERROR_SUCCESS) DeleteFileW(newPath);
    return error;
}

static void loadOrderHeaderKept(DWORD error) {
    char text[256];
    windowsErrorText(error, text, sizeof(text));
    writeLog("LOAD ORDER the old header of %s could not be replaced (Windows "
             "error %lu: %s); the file was left as it was",
             global_loadorderPath, error, text);
}

static int startsWithOldHeader(const char* from, const char* end) {
    const size_t length = sizeof(oldLoadOrderFirstLine) - 1;
    if ((size_t)(end - from) < length
        || memcmp(from, oldLoadOrderFirstLine, length) != 0)
        return 0;
    return from + length == end || from[length] == '\r' || from[length] == '\n';
}

static void replaceOldLoadOrderHeader() {
    wchar_t path[MAX_PATH];
    if (_snwprintf_s(path, MAX_PATH, _TRUNCATE, L"%s\\%s\\loadorder.txt",
                     global_modsFolderWide, ownFolderNameWide) < 0) {
        loadOrderHeaderKept(ERROR_FILENAME_EXCED_RANGE);
        return;
    }
    DWORD length = 0, error = ERROR_SUCCESS;
    char* text = readFileTextWide(path, &length, &error);
    if (!text) {
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND)
            loadOrderHeaderKept(error);
        return;
    }
    const size_t mark =
        length >= 3 && memcmp(text, utf8ByteOrderMark, 3) == 0 ? 3 : 0;
    const char* end = text + length;
    DWORD defaultLength = 0;
    const char* header = defaultLoadOrderText(&defaultLength);
    if (!header || !startsWithOldHeader(text + mark, end)) {
        free(text);
        return;
    }

    const char* headerEnd = header;
    int headerEnded = 1;
    const char* at = header;
    LoadOrderLine line;
    while (nextLoadOrderLine(&at, header + defaultLength, &line)
           && line.kind == loadOrderComment) {
        if (line.first == line.last) continue;
        headerEnd = line.end;
        headerEnded = line.ended;
    }
    const char* kept = text + mark;
    at = kept;
    while (nextLoadOrderLine(&at, end, &line) && line.kind == loadOrderComment)
        kept = line.end;

    const size_t headerLength = (size_t)(headerEnd - header);
    char* out = (char*)malloc(mark + headerLength + 4 + (size_t)(end - kept));
    if (!out) {
        loadOrderHeaderKept(ERROR_NOT_ENOUGH_MEMORY);
        free(text);
        return;
    }
    memcpy(out, text, mark);
    memcpy(out + mark, header, headerLength);
    size_t used = mark + headerLength;
    for (int ending = headerEnded; ending < 2; ++ending) {
        memcpy(out + used, "\r\n", 2);
        used += 2;
    }
    memcpy(out + used, kept, (size_t)(end - kept));
    used += (size_t)(end - kept);
    error = writeFileThroughNew(path, out, used, MOVEFILE_REPLACE_EXISTING);
    free(out);
    free(text);
    if (error != ERROR_SUCCESS) {
        loadOrderHeaderKept(error);
        return;
    }
#if LOADER_ARCHIVE_BETA_LINES
    writeLog("LOAD ORDER the plugins-only header written by an earlier loader "
             "was replaced with the current one");
#endif
}

static const int iniLineOther   = 0;
static const int iniLineSection = 1;
static const int iniLineKey     = 2;

struct IniLine {
    const char* start;
    const char* end;
    const char* contentEnd;
    const char* nameFirst;
    const char* nameLast;
    const char* equals;
    int         kind;
};

static int nextIniLine(const char** at, const char* end, IniLine* line) {
    if (*at >= end) return 0;
    const char* first = *at;
    const char* last = first;
    while (last < end && *last != '\r' && *last != '\n') ++last;
    const char* after = last;
    if (after < end && *after == '\r') ++after;
    if (after < end && *after == '\n') ++after;
    line->start = *at;
    line->end = after;
    line->contentEnd = last;
    line->kind = iniLineOther;
    *at = after;
    while (first < last && (*first == ' ' || *first == '\t')) ++first;
    if (first == last || *first == ';') return 1;
    const char* nameLast = nullptr;
    if (*first == '[') {
        const char* close = (const char*)memchr(first, ']',
                                                (size_t)(last - first));
        nameLast = close ? close : last;
        ++first;
        while (first < nameLast && (*first == ' ' || *first == '\t')) ++first;
        line->kind = iniLineSection;
    } else {
        line->equals = (const char*)memchr(first, '=', (size_t)(last - first));
        if (!line->equals || line->equals == first) return 1;
        nameLast = line->equals;
        line->kind = iniLineKey;
    }
    while (nameLast > first && (nameLast[-1] == ' ' || nameLast[-1] == '\t'))
        --nameLast;
    line->nameFirst = first;
    line->nameLast = nameLast;
    return 1;
}

static int spanIsNamed(const char* first, const char* last, const char* name) {
    const size_t length = strlen(name);
    return (size_t)(last - first) == length
        && _strnicmp(first, name, length) == 0;
}

static int spanStartsWith(const char* first, const char* last,
                          const char* prefix) {
    const size_t length = strlen(prefix);
    return (size_t)(last - first) >= length
        && _strnicmp(first, prefix, length) == 0;
}

static int isKeyOfSection(const IniLine* line, const char* section, int* place) {
    if (line->kind == iniLineSection) {
        if (!*place && spanIsNamed(line->nameFirst, line->nameLast, section))
            *place = 1;
        else if (*place == 1) *place = 2;
    }
    return *place == 1 && line->kind == iniLineKey;
}

static const char carryPluginFileName[] = "lets_get_on_with_it.dll";
static const char carryOldIniPath[] = "Scene Skipper\\scene_skipper.ini";
static const char carryNewIniName[] = "lets_get_on_with_it.ini";
static const char carryCachePath[] = "Mod Menu Framework\\Mod_Settings_Cache.ini";
static const char carryOldCacheSection[] = "scene_skipper";
static const char carryNewCacheSection[] = "lets_get_on_with_it";
static const char carrySettingsSection[] = "settings";
static const char carrySettingsPrefix[] = "settings.";
static const char carryCustomPart[] = ".custom";
static const char carryPresetName[] = "skipPromptPreset";
static const char carryOldPresetName[] = "skip-prompt-preset";
static const char carrySettingsLost[] =
    "Scene Skipper's settings were not carried over to Let's Get On With It";
static const char carryValuesLost[] =
    "the values the Mod Menu Framework put aside for Scene Skipper were not "
    "carried over to Let's Get On With It";

static const char* const carryKeyNames[][2] = {
    { "enableSceneSkipper",   "enableLetsGetOnWithIt" },
    { "enable-scene-skipper", "enableLetsGetOnWithIt" },
    { "skip-button",          "skipButton" },
    { "show-skip-prompt",     "showSkipPrompt" },
    { "skip-prompt-corner",   "skipPromptCorner" },
    { "skip-prompt-size",     "skipPromptSize" },
    { "skip-prompt-opacity",  "skipPromptOpacity" },
    { "skip-prompt-duration", "skipPromptDuration" },
};

static const char* const carryPutAsideEndings[] = {
    ".stored", ".default", ".lastHeld",
};

#define LOADER_CARRY_KEY_ROOM 128

typedef int (*CarriedKeyNamer)(const char* first, const char* last, char* out,
                               size_t room, int* rank);

static int carriedSettingName(const char* first, const char* last, char* out,
                              size_t room, int* rank) {
    for (size_t row = 0; row < _countof(carryKeyNames); ++row) {
        const int isNew = spanIsNamed(first, last, carryKeyNames[row][1]);
        if (!isNew && !spanIsNamed(first, last, carryKeyNames[row][0])) continue;
        *rank = isNew ? 0 : (int)row + 1;
        return formatInto(out, room, "%s", carryKeyNames[row][1]);
    }
    return 0;
}

static int carriedCacheKey(const char* first, const char* last, char* out,
                           size_t room, int* rank) {
    const size_t prefixLength = sizeof(carrySettingsPrefix) - 1;
    const size_t customLength = sizeof(carryCustomPart) - 1;
    char name[LOADER_CARRY_KEY_ROOM];
    const char* const presets[] = { carryPresetName, carryOldPresetName };
    for (const char* preset : presets) {
        const size_t presetLength = strlen(preset);
        if (!spanStartsWith(first, last, preset)
            || !spanStartsWith(first + presetLength, last, carryCustomPart))
            continue;
        const char* rest = first + presetLength + customLength;
        if (rest == last) {
            *rank = 0;
            return formatInto(out, room, "%s%s", carryPresetName,
                              carryCustomPart);
        }
        if (*rest != '.') continue;
        ++rest;
        const int unqualified = !spanStartsWith(rest, last, carrySettingsPrefix);
        if (!unqualified) rest += prefixLength;
        if (!carriedSettingName(rest, last, name, sizeof(name), rank)) return 0;
        *rank = *rank * 2 + unqualified;
        return formatInto(out, room, "%s%s.%s%s", carryPresetName,
                          carryCustomPart, carrySettingsPrefix, name);
    }
    if (!spanStartsWith(first, last, carrySettingsPrefix)) return 0;
    for (const char* ending : carryPutAsideEndings) {
        const size_t endingLength = strlen(ending);
        if ((size_t)(last - first) <= prefixLength + endingLength
            || !spanIsNamed(last - endingLength, last, ending))
            continue;
        if (!carriedSettingName(first + prefixLength, last - endingLength, name,
                                sizeof(name), rank))
            return 0;
        return formatInto(out, room, "%s%s%s", carrySettingsPrefix, name, ending);
    }
    return 0;
}

static int keyIsOutranked(const char* text, const char* end, const char* section,
                          CarriedKeyNamer namer, const IniLine* key,
                          const char* name, int rank) {
    const char* at = text;
    int place = 0;
    IniLine line;
    while (nextIniLine(&at, end, &line) && place < 2) {
        char other[LOADER_CARRY_KEY_ROOM];
        int otherRank = 0;
        if (!isKeyOfSection(&line, section, &place)
            || !namer(line.nameFirst, line.nameLast, other, sizeof(other),
                      &otherRank)
            || _stricmp(other, name) != 0)
            continue;
        if (otherRank < rank || (otherRank == rank && line.start < key->start))
            return 1;
    }
    return 0;
}

static void carryFailed(const char* path, const char* action, DWORD error,
                        const char* what) {
    char text[256];
    windowsErrorText(error, text, sizeof(text));
    writeLog("SETTINGS %s could not be %s (Windows error %lu: %s), so %s", path,
             action, error, text, what);
}

static char* carriedIniText(const char* text, size_t length, size_t* used) {
    const char* end = text + length;
    char name[LOADER_CARRY_KEY_ROOM];
    int rank = 0, place = 0;
    size_t room = length + 1;
    const char* at = text;
    IniLine line;
    while (nextIniLine(&at, end, &line))
        if (isKeyOfSection(&line, carrySettingsSection, &place)
            && carriedSettingName(line.nameFirst, line.nameLast, name,
                                  sizeof(name), &rank))
            room += strlen(name);
    char* out = (char*)malloc(room);
    if (!out) return nullptr;
    *used = 0;
    at = text;
    place = 0;
    while (nextIniLine(&at, end, &line)) {
        const int renamed = isKeyOfSection(&line, carrySettingsSection, &place)
            && carriedSettingName(line.nameFirst, line.nameLast, name,
                                  sizeof(name), &rank);
        if (renamed && keyIsOutranked(text, end, carrySettingsSection,
                                      carriedSettingName, &line, name, rank))
            continue;
        const char* rest = line.start;
        if (renamed) {
            const size_t before = (size_t)(line.nameFirst - line.start);
            const size_t nameLength = strlen(name);
            memcpy(out + *used, line.start, before);
            memcpy(out + *used + before, name, nameLength);
            *used += before + nameLength;
            rest = line.nameLast;
        }
        memcpy(out + *used, rest, (size_t)(line.end - rest));
        *used += (size_t)(line.end - rest);
    }
    return out;
}

static int carrySceneSkipperIni(const char* pluginFolder) {
    wchar_t oldPath[MAX_PATH], newPath[MAX_PATH], folderName[MAX_PATH];
    char oldShown[MAX_PATH], newShown[MAX_PATH];
    formatInto(oldShown, sizeof(oldShown), "Mods\\%s", carryOldIniPath);
    formatInto(newShown, sizeof(newShown), "%s\\%s", pluginFolder,
               carryNewIniName);
    const char* slash = strrchr(pluginFolder, '\\');
    if (!slash
        || !MultiByteToWideChar(CP_ACP, 0, slash + 1, -1, folderName, MAX_PATH)
        || _snwprintf_s(oldPath, MAX_PATH, _TRUNCATE, L"%s\\%S",
                        global_modsFolderWide, carryOldIniPath) < 0
        || _snwprintf_s(newPath, MAX_PATH, _TRUNCATE, L"%s\\%s\\%S",
                        global_modsFolderWide, folderName, carryNewIniName) < 0) {
        carryFailed(newShown, "written", ERROR_FILENAME_EXCED_RANGE,
                    carrySettingsLost);
        return 0;
    }
    if (GetFileAttributesW(newPath) != INVALID_FILE_ATTRIBUTES) return 1;

    DWORD length = 0, error = ERROR_SUCCESS;
    char* text = readFileTextWide(oldPath, &length, &error);
    if (!text) {
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
            return 1;
        carryFailed(oldShown, "read", error, carrySettingsLost);
        return 0;
    }
    if (length >= 2 && ((text[0] == '\xFF' && text[1] == '\xFE')
                        || (text[0] == '\xFE' && text[1] == '\xFF'))) {
        writeLog("SETTINGS %s is saved as UTF-16, which the loader does not "
                 "convert, so %s", oldShown, carrySettingsLost);
        free(text);
        return 0;
    }
    const size_t skipped =
        length >= 3 && memcmp(text, utf8ByteOrderMark, 3) == 0 ? 3 : 0;
    size_t used = 0;
    char* carried = carriedIniText(text + skipped, length - skipped, &used);
    free(text);
    if (!carried) {
        carryFailed(newShown, "written", ERROR_NOT_ENOUGH_MEMORY,
                    carrySettingsLost);
        return 0;
    }
    error = writeFileThroughNew(newPath, carried, used, 0);
    free(carried);
    if (error == ERROR_SUCCESS || error == ERROR_ALREADY_EXISTS
        || error == ERROR_FILE_EXISTS)
        return 1;
    carryFailed(newShown, "written", error, carrySettingsLost);
    return 0;
}

static void carrySceneSkipperCache() {
    wchar_t path[MAX_PATH];
    char shown[MAX_PATH];
    formatInto(shown, sizeof(shown), "Mods\\%s", carryCachePath);
    if (_snwprintf_s(path, MAX_PATH, _TRUNCATE, L"%s\\%S",
                     global_modsFolderWide, carryCachePath) < 0) {
        carryFailed(shown, "written", ERROR_FILENAME_EXCED_RANGE,
                    carryValuesLost);
        return;
    }
    DWORD length = 0, error = ERROR_SUCCESS;
    char* text = readFileTextWide(path, &length, &error);
    if (!text) {
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND)
            carryFailed(shown, "read", error, carryValuesLost);
        return;
    }
    const char* end = text + length;
    size_t room = (size_t)length + sizeof(carryNewCacheSection) + 8;
    int keys = 0, newSectionFound = 0, place = 0;
    const char* at = text;
    IniLine line;
    while (nextIniLine(&at, end, &line)) {
        if (line.kind == iniLineSection
            && spanIsNamed(line.nameFirst, line.nameLast, carryNewCacheSection))
            newSectionFound = 1;
        if (!isKeyOfSection(&line, carryOldCacheSection, &place)) continue;
        ++keys;
        room += (size_t)(line.nameLast - line.nameFirst)
              + (size_t)(line.contentEnd - line.equals) + LOADER_CARRY_KEY_ROOM
              + 2;
    }
    if (newSectionFound || !keys) {
        free(text);
        return;
    }
    char* out = (char*)malloc(room);
    if (!out) {
        carryFailed(shown, "written", ERROR_NOT_ENOUGH_MEMORY, carryValuesLost);
        free(text);
        return;
    }
    size_t used = length;
    memcpy(out, text, used);
    if (used && out[used - 1] != '\n' && out[used - 1] != '\r') {
        memcpy(out + used, "\r\n", 2);
        used += 2;
    }
    used += (size_t)sprintf_s(out + used, room - used, "[%s]\r\n",
                              carryNewCacheSection);
    at = text;
    place = 0;
    while (nextIniLine(&at, end, &line) && place < 2) {
        if (!isKeyOfSection(&line, carryOldCacheSection, &place)) continue;
        char name[LOADER_CARRY_KEY_ROOM];
        int rank = 0;
        const char* key = line.nameFirst;
        size_t keyLength = (size_t)(line.nameLast - line.nameFirst);
        if (carriedCacheKey(line.nameFirst, line.nameLast, name, sizeof(name),
                            &rank)) {
            if (keyIsOutranked(text, end, carryOldCacheSection, carriedCacheKey,
                               &line, name, rank))
                continue;
            key = name;
            keyLength = strlen(name);
        }
        memcpy(out + used, key, keyLength);
        used += keyLength;
        memcpy(out + used, line.equals, (size_t)(line.contentEnd - line.equals));
        used += (size_t)(line.contentEnd - line.equals);
        memcpy(out + used, "\r\n", 2);
        used += 2;
    }
    error = writeFileThroughNew(path, out, used, MOVEFILE_REPLACE_EXISTING);
    if (error != ERROR_SUCCESS) carryFailed(shown, "written", error, carryValuesLost);
    free(out);
    free(text);
}

static void carrySceneSkipperSettings() {
    const int plugin = candidateNamed(carryPluginFileName);
    if (plugin < 0 || !carrySceneSkipperIni(global_cand[plugin].folder)) return;
    carrySceneSkipperCache();
}

static const char overrideSectionName[] = "overrides";
static const char overrideKeyPrefix[] = "force_";

static int overrideKeyNames(const char* first, const char* last,
                            const char* fileName) {
    const size_t prefixLength = sizeof(overrideKeyPrefix) - 1;
    const size_t nameLength = strlen(fileName);
    return (size_t)(last - first) == prefixLength + nameLength
        && _strnicmp(first, overrideKeyPrefix, prefixLength) == 0
        && _strnicmp(first + prefixLength, fileName, nameLength) == 0;
}

static int nextOverrideKey(const char** at, const char* end, int* inOverrides,
                           const char** keyFirst, const char** keyLast) {
    const size_t sectionLength = sizeof(overrideSectionName) - 1;
    while (*at < end) {
        const char* first = *at;
        const char* last = first;
        while (last < end && *last != '\r' && *last != '\n') ++last;
        *at = last;
        while (*at < end && (**at == '\r' || **at == '\n')) ++*at;

        while (first < last && (*first == ' ' || *first == '\t')) ++first;
        if (first == last || *first == ';') continue;
        if (*first == '[') {
            const char* nameFirst = first + 1;
            const char* nameLast = (const char*)memchr(first, ']',
                                                       (size_t)(last - first));
            if (!nameLast) nameLast = last;
            while (nameFirst < nameLast && (*nameFirst == ' ' || *nameFirst == '\t'))
                ++nameFirst;
            while (nameLast > nameFirst
                   && (nameLast[-1] == ' ' || nameLast[-1] == '\t'))
                --nameLast;
            *inOverrides = (size_t)(nameLast - nameFirst) == sectionLength
                        && _strnicmp(nameFirst, overrideSectionName,
                                     sectionLength) == 0;
            continue;
        }
        const char* equals = (const char*)memchr(first, '=',
                                                 (size_t)(last - first));
        if (!*inOverrides || !equals) continue;
        const char* keyEnd = equals;
        while (keyEnd > first && (keyEnd[-1] == ' ' || keyEnd[-1] == '\t'))
            --keyEnd;
        *keyFirst = first;
        *keyLast = keyEnd;
        return 1;
    }
    return 0;
}

static void renameOverrideKeys() {
    const size_t count = _countof(renamedPlugins);
    DWORD length = 0, error = ERROR_SUCCESS;
    wchar_t iniPath[MAX_PATH];
    if (_snwprintf_s(iniPath, MAX_PATH, _TRUNCATE, L"%s\\%s\\endure_and_survive.ini",
                     global_modsFolderWide, ownFolderNameWide) < 0)
        return;
    char* text = readFileTextWide(iniPath, &length, &error);
    if (!text) {
        char words[768];
        windowsErrorTextUtf8(error, words, sizeof(words));
        writeLog("SETTINGS %s could not be read (Windows error %lu: %s), so its "
                 "[overrides] keys for renamed plugins keep their old names, "
                 "which no longer apply", global_iniPath, error, words);
        return;
    }
    const char* end = text + length;
    int newNamed[_countof(renamedPlugins)] = {};
    const char* at = text;
    const char* first = nullptr;
    const char* last = nullptr;
    int inOverrides = 0;
    while (nextOverrideKey(&at, end, &inOverrides, &first, &last))
        for (size_t k = 0; k < count; ++k)
            if (overrideKeyNames(first, last, renamedPlugins[k].newFileName))
                newNamed[k] = 1;

    size_t room = (size_t)length + 1;
    int changes = 0;
    at = text;
    inOverrides = 0;
    while (nextOverrideKey(&at, end, &inOverrides, &first, &last))
        for (size_t k = 0; k < count; ++k)
            if (!newNamed[k]
                && overrideKeyNames(first, last, renamedPlugins[k].oldFileName)) {
                room += strlen(renamedPlugins[k].newFileName);
                ++changes;
            }

    char* out = changes ? (char*)malloc(room) : nullptr;
    if (changes && !out) {
        writeLog("SETTINGS the [overrides] keys for renamed plugins in %s keep "
                 "their old names, which no longer apply: no memory was left",
                 global_iniPath);
    } else if (changes) {
        const size_t prefixLength = sizeof(overrideKeyPrefix) - 1;
        size_t used = 0;
        const char* copied = text;
        at = text;
        inOverrides = 0;
        while (nextOverrideKey(&at, end, &inOverrides, &first, &last))
            for (size_t k = 0; k < count; ++k) {
                const RenamedPlugin& renamed = renamedPlugins[k];
                if (newNamed[k]
                    || !overrideKeyNames(first, last, renamed.oldFileName))
                    continue;
                const size_t nameLength = strlen(renamed.newFileName);
                memcpy(out + used, copied, (size_t)(first - copied));
                used += (size_t)(first - copied);
                memcpy(out + used, overrideKeyPrefix, prefixLength);
                used += prefixLength;
                memcpy(out + used, renamed.newFileName, nameLength);
                used += nameLength;
                copied = last;
                break;
            }
        memcpy(out + used, copied, (size_t)(end - copied));
        used += (size_t)(end - copied);
        error = writeFileThroughNew(iniPath, out, used, MOVEFILE_REPLACE_EXISTING);
        if (error != ERROR_SUCCESS) {
            char words[768];
            windowsErrorTextUtf8(error, words, sizeof(words));
            writeLog("SETTINGS %s could not be written (Windows error %lu: %s), so "
                     "its [overrides] keys for renamed plugins keep their old "
                     "names, which no longer apply", global_iniPath, error, words);
        }
    }
    free(out);
    free(text);
}

static const char oldSettingsFirstLine[] =
    "; tlou_plugin_loader.ini - settings for the plugin loader.";

static void settingsHeaderKept(DWORD error) {
    char words[768];
    windowsErrorTextUtf8(error, words, sizeof(words));
    writeLog("SETTINGS the old header of %s could not be replaced (Windows error "
             "%lu: %s); the file was left as it was", global_iniPath, error, words);
}

static void replaceOldSettingsHeader() {
    wchar_t iniPath[MAX_PATH];
    if (_snwprintf_s(iniPath, MAX_PATH, _TRUNCATE, L"%s\\%s\\endure_and_survive.ini",
                     global_modsFolderWide, ownFolderNameWide) < 0) {
        settingsHeaderKept(ERROR_FILENAME_EXCED_RANGE);
        return;
    }
    DWORD length = 0, error = ERROR_SUCCESS;
    char* text = readFileTextWide(iniPath, &length, &error);
    if (!text) {
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND)
            settingsHeaderKept(error);
        return;
    }
    const size_t mark =
        length >= 3 && memcmp(text, utf8ByteOrderMark, 3) == 0 ? 3 : 0;
    const char* end = text + length;
    const char* first = text + mark;
    const size_t oldLength = sizeof(oldSettingsFirstLine) - 1;
    DWORD defaultLength = 0;
    const char* header = defaultSettingsText(global_selfModule, &defaultLength);
    if (!header || (size_t)(end - first) < oldLength
        || memcmp(first, oldSettingsFirstLine, oldLength) != 0
        || (first + oldLength != end && first[oldLength] != '\r'
            && first[oldLength] != '\n')) {
        free(text);
        return;
    }

    const char* headerEnd = header;
    int headerEnded = 1;
    const char* at = header;
    LoadOrderLine line;
    while (nextLoadOrderLine(&at, header + defaultLength, &line)
           && line.kind == loadOrderComment) {
        if (line.first == line.last) continue;
        headerEnd = line.end;
        headerEnded = line.ended;
    }
    const char* kept = first;
    at = kept;
    while (nextLoadOrderLine(&at, end, &line) && line.kind == loadOrderComment)
        kept = line.end;

    const size_t headerLength = (size_t)(headerEnd - header);
    char* out = (char*)malloc(mark + headerLength + 4 + (size_t)(end - kept));
    if (!out) {
        settingsHeaderKept(ERROR_NOT_ENOUGH_MEMORY);
        free(text);
        return;
    }
    memcpy(out, text, mark);
    memcpy(out + mark, header, headerLength);
    size_t used = mark + headerLength;
    for (int ending = headerEnded; ending < 2; ++ending) {
        memcpy(out + used, "\r\n", 2);
        used += 2;
    }
    memcpy(out + used, kept, (size_t)(end - kept));
    used += (size_t)(end - kept);
    error = writeFileThroughNew(iniPath, out, used, MOVEFILE_REPLACE_EXISTING);
    free(out);
    free(text);
    if (error != ERROR_SUCCESS) {
        settingsHeaderKept(error);
        return;
    }
#if LOADER_ARCHIVE_BETA_LINES
    writeLog("SETTINGS the header written by TLOU Plugin Loader v1.1.0 in %s was "
             "replaced with the current one; its settings were kept", global_iniPath);
#endif
}

static void orderCandidates() {
    NameList list;
    const char* const otherwise = "the plugins load in file name order and "
                                  "none is added to it";
    const int read = readLoadOrder(&list, 0, nullptr, nullptr, nullptr, 0,
                                   otherwise);
    const size_t nameRoom = sizeof(global_cand[0].name) * 3;
    char* store = read ? (char*)malloc(nameRoom * LOADER_MAX_PLUGINS) : nullptr;
    const char* missing[LOADER_MAX_PLUGINS];
    int missingCount = 0, unlisted = 0;
    for (int i = 0; i < global_candCount; ++i) {
        Candidate* c = &global_cand[i];
        c->orderKey = candidatePlace(c, &list);
        if (c->orderKey != INT32_MAX) continue;
        ++unlisted;
        if (!store) continue;
        char* name = store + nameRoom * (size_t)missingCount;
        if (ansiToUtf8(c->name, name, nameRoom)) missing[missingCount++] = name;
        else
            writeLog("LOAD ORDER %s is not added to %s: its name could not be "
                     "put in UTF-8", c->name, global_loadorderPath);
    }
    freeNameList(&list);
    if (read && !store && unlisted)
        writeLog("LOAD ORDER the plugins %s does not name were not added to "
                 "it: no memory was left", global_loadorderPath);
    if (missingCount) {
        qsort(missing, (size_t)missingCount, sizeof(missing[0]),
              compareUtf8Names);
        addToLoadOrder(missing, missingCount, 0, "plugin");
        if (readLoadOrder(&list, 0, nullptr, nullptr, nullptr, 0, otherwise))
            for (int i = 0; i < global_candCount; ++i)
                if (global_cand[i].orderKey == INT32_MAX)
                    global_cand[i].orderKey = candidatePlace(&global_cand[i],
                                                             &list);
        freeNameList(&list);
    }
    free(store);
}

static const char toolkitName[] = "dev_toolkit.dll";

static int compareCandidates(const void* pa, const void* pb) {
    const Candidate* a = (const Candidate*)pa;
    const Candidate* b = (const Candidate*)pb;
    const int aLast = sameName(a->name, toolkitName);
    const int bLast = sameName(b->name, toolkitName);
    if (aLast != bLast) return aLast - bLast;
    if (a->orderKey != b->orderKey) return a->orderKey < b->orderKey ? -1 : 1;
    return compareAnsiNames(a->name, b->name);
}

#define LOADER_MAX_HOSTED_FOLDERS 128

struct HostedFile {
    wchar_t folderPath[MAX_PATH];
    wchar_t file[MAX_PATH];
    wchar_t path[MAX_PATH];
    char    folderText[MAX_PATH * 3];
    char    fileText[MAX_PATH * 3];
    char    reason[MAX_PATH * 6];
    int32_t listedAt;
};

static HostedFile* global_hostedFiles = nullptr;
static int         global_hostedFileCount = 0;
static int         global_hostedFileRoom = 0;

static wchar_t global_hostedFolders[LOADER_MAX_HOSTED_FOLDERS][MAX_PATH];
static int     global_hostedFolderCount = 0;

static const char* const gameDllNames[] = {
    "ADVAPI32.dll", "AVRT.dll", "CFGMGR32.dll", "COMDLG32.dll", "CRYPT32.dll",
    "CUESDK.x64_2017.dll", "EOSSDK-Win64-Shipping.dll",
    "GDI32.dll", "GFSDK_Aftermath_Lib.x64.dll", "HID.DLL", "IPHLPAPI.DLL",
    "KERNEL32.dll", "PSNAccountLinking.dll", "SETUPAPI.dll", "SHELL32.dll",
    "SHLWAPI.dll", "USER32.dll", "UxTheme.dll", "VERSION.dll", "WINHTTP.dll",
    "WININET.dll", "WINMM.dll", "WINTRUST.dll", "WS2_32.dll", "XINPUT1_4.dll",
    "amd_ags_x64.dll", "amd_fidelityfx_dx12.dll",
    "api-ms-win-core-synch-l1-2-0.dll", "api-ms-win-shcore-scaling-l1-1-1.dll",
    "bcrypt.dll", "bink2w64.dll", "crs-client.dll", "d3d12.dll", "dbghelp.dll",
    "dwmapi.dll", "dxgi.dll", "faultrep.dll", "imagehlp.dll", "libxess.dll",
    "ntdll.dll", "ole32.dll", "oo2core_9_win64.dll", "sl.interposer.dll",
    "steam_api64.dll",
};

static int wideNamesMatch(const wchar_t* a, const wchar_t* b) {
    return CompareStringOrdinal(a, -1, b, -1, TRUE) == CSTR_EQUAL;
}

static const wchar_t vortexMarkerName[] = L"__folder_managed_by_vortex";

static int isVortexMarker(const wchar_t* name) {
    return wideNamesMatch(name, vortexMarkerName);
}

static int folderHoldsHostedFile(const wchar_t* folderName) {
    const size_t skipped = wcslen(global_modsFolderWide) + 1;
    for (int i = 0; i < global_hostedFileCount; ++i)
        if (wideNamesMatch(global_hostedFiles[i].folderPath + skipped, folderName))
            return 1;
    return 0;
}

static int folderIsShared(int index) {
    const Candidate* c = &global_cand[index];
    for (int i = 0; i < global_candCount; ++i)
        if (i != index && _stricmp(global_cand[i].folder, c->folder) == 0) return 1;
    const char* slash = strrchr(c->folder, '\\');
    wchar_t wideName[MAX_PATH];
    return !slash
        || !MultiByteToWideChar(CP_ACP, 0, slash + 1, -1, wideName, MAX_PATH)
        || folderHoldsHostedFile(wideName);
}

static size_t fileOffsetOfRva(const IMAGE_NT_HEADERS64* nt, uint32_t rva) {
    const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section)
        if (rva >= section->VirtualAddress
            && rva - section->VirtualAddress < section->SizeOfRawData)
            return (size_t)section->PointerToRawData
                 + (rva - section->VirtualAddress);
    return 0;
}

static int imageExports(const uint8_t* view, size_t size, const char* name) {
    if (size < sizeof(IMAGE_DOS_HEADER)) return 0;
    const IMAGE_DOS_HEADER* dos = (const IMAGE_DOS_HEADER*)view;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0
        || (size_t)dos->e_lfanew + sizeof(IMAGE_NT_HEADERS64) > size)
        return 0;
    const IMAGE_NT_HEADERS64* nt = (const IMAGE_NT_HEADERS64*)(view + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE
        || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC
        || nt->OptionalHeader.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_EXPORT)
        return 0;
    const size_t sectionsEnd = (size_t)((const uint8_t*)IMAGE_FIRST_SECTION(nt) - view)
        + sizeof(IMAGE_SECTION_HEADER) * nt->FileHeader.NumberOfSections;
    if (sectionsEnd > size) return 0;
    const uint32_t exportRva =
        nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT].VirtualAddress;
    const size_t exportAt = exportRva ? fileOffsetOfRva(nt, exportRva) : 0;
    if (!exportAt || exportAt > size
        || size - exportAt < sizeof(IMAGE_EXPORT_DIRECTORY))
        return 0;
    const IMAGE_EXPORT_DIRECTORY* table =
        (const IMAGE_EXPORT_DIRECTORY*)(view + exportAt);
    const size_t namesAt = fileOffsetOfRva(nt, table->AddressOfNames);
    if (!namesAt || namesAt > size
        || table->NumberOfNames > (size - namesAt) / sizeof(uint32_t))
        return 0;
    const size_t nameBytes = strlen(name) + 1;
    for (DWORD i = 0; i < table->NumberOfNames; ++i) {
        uint32_t nameRva = 0;
        memcpy(&nameRva, view + namesAt + i * sizeof(uint32_t), sizeof(nameRva));
        const size_t at = fileOffsetOfRva(nt, nameRva);
        if (at && at < size && size - at >= nameBytes
            && memcmp(view + at, name, nameBytes) == 0)
            return 1;
    }
    return 0;
}

static int fileExportsName(const wchar_t* path, const char* name,
                           DWORD* failure = nullptr) {
    DWORD error = ERROR_SUCCESS;
    const HANDLE file = CreateFileW(path, GENERIC_READ,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE
                                        | FILE_SHARE_DELETE,
                                    nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        if (failure) *failure = GetLastError() ? GetLastError() : ERROR_READ_FAULT;
        return 0;
    }
    LARGE_INTEGER size = {};
    int found = 0;
    HANDLE mapping = nullptr;
    if (!GetFileSizeEx(file, &size))
        error = GetLastError() ? GetLastError() : ERROR_READ_FAULT;
    else if (size.QuadPart > 0) {
        mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
        if (!mapping) error = GetLastError() ? GetLastError() : ERROR_READ_FAULT;
    }
    if (mapping) {
        const uint8_t* view = (const uint8_t*)MapViewOfFile(mapping, FILE_MAP_READ,
                                                            0, 0, 0);
        if (!view) error = GetLastError() ? GetLastError() : ERROR_READ_FAULT;
        else {
            LOADER_GUARD_TRY {
                found = imageExports(view, (size_t)size.QuadPart, name);
            } LOADER_GUARD_EXCEPT {
                found = 0;
                error = ERROR_READ_FAULT;
            }
            UnmapViewOfFile(view);
        }
        CloseHandle(mapping);
    }
    CloseHandle(file);
    if (failure) *failure = error;
    return found;
}

static int versionTextStarts(const void* data, const WORD* translation,
                             const wchar_t* key, const wchar_t* wanted) {
    wchar_t query[64];
    if (_snwprintf_s(query, _countof(query), _TRUNCATE,
                     L"\\StringFileInfo\\%04x%04x\\%s", translation[0],
                     translation[1], key) < 0)
        return 0;
    wchar_t* value = nullptr;
    UINT length = 0;
    return VerQueryValueW(data, query, (LPVOID*)&value, &length) && value && length
        && _wcsnicmp(value, wanted, wcslen(wanted)) == 0;
}

static int versionNamesUltimateAsiLoader(const wchar_t* path) {
    DWORD ignored = 0;
    const DWORD size = GetFileVersionInfoSizeW(path, &ignored);
    if (!size) return 0;
    void* data = malloc(size);
    WORD* translations = nullptr;
    UINT bytes = 0;
    int named = 0;
    if (data && GetFileVersionInfoW(path, 0, size, data)
        && VerQueryValueW(data, L"\\VarFileInfo\\Translation",
                          (LPVOID*)&translations, &bytes)
        && translations) {
        for (UINT i = 0; !named && i + 4 <= bytes; i += 4) {
            const WORD* one = translations + i / 2;
            named = versionTextStarts(data, one, L"ProductName",
                                      L"Ultimate ASI Loader")
                 || versionTextStarts(data, one, L"ProductName",
                                      L"Ultimate-ASI-Loader")
                 || versionTextStarts(data, one, L"FileDescription",
                                      L"Ultimate ASI Loader");
        }
    }
    free(data);
    return named;
}

static int fileIsInSystemFolder(const wchar_t* fileName) {
    wchar_t path[MAX_PATH];
    const UINT length = GetSystemDirectoryW(path, MAX_PATH);
    if (!length || length >= MAX_PATH
        || _snwprintf_s(path + length, MAX_PATH - length, _TRUNCATE, L"\\%s",
                        fileName) < 0)
        return 0;
    const DWORD attributes = GetFileAttributesW(path);
    return attributes != INVALID_FILE_ATTRIBUTES
        && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}

static int dllIsPassedOver(const wchar_t* path, const char* name,
                           const char* folderName, int inHostedFolder) {
    if (GetModuleHandleW(path)) {
#if LOADER_HOSTING_BETA_LINES
        writeLog(LOADER_TAG_HOSTED "%s in %s is passed over: it is already "
                 "loaded", name, folderName);
#endif
        return 1;
    }
    if (fileExportsName(path, "IsUltimateASILoader")
        || versionNamesUltimateAsiLoader(path)) {
        writeLog("%s in %s is passed over: it is a copy of Ultimate ASI Loader",
                 name, folderName);
        return 1;
    }
    const wchar_t* slash = wcsrchr(path, L'\\');
    if (fileIsInSystemFolder(slash ? slash + 1 : path)) {
        writeLog("%s in %s is passed over: it is named like the Windows DLL %s",
                 name, folderName, name);
        return 1;
    }
    for (const char* gameDll : gameDllNames)
        if (sameName(name, gameDll)) {
            writeLog("%s in %s is passed over: it is named like %s, a DLL the "
                     "game loads", name, folderName, gameDll);
            return 1;
        }
    if (inHostedFolder && !fileExportsName(path, "Init")) {
#if LOADER_HOSTING_BETA_LINES
        writeLog(LOADER_TAG_HOSTED "%s in %s is passed over: it lies beside an "
                 ".asi mod and has no Init export, so it is that mod's own "
                 "library", name, folderName);
#endif
        return 1;
    }
    return 0;
}

static int hostedPluginAt(const wchar_t* path) {
    const HMODULE module = GetModuleHandleW(path);
    return module && GetProcAddress(module, "Init");
}

static void addCandidates(const char* folder, const char* folderName,
                          const char* pattern, int inHostedFolder) {
    char search[MAX_PATH];
    if (!formatInto(search, sizeof(search), "%s\\%s", folder, pattern)) return;
    const char* extension = pattern + 1;
    const size_t extensionLength = strlen(extension);
    const int isAsi = _stricmp(extension, ".asi") == 0;
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(search, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    char (*found)[MAX_PATH] = nullptr;
    int foundCount = 0, foundRoom = 0;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        const size_t nameLength = strlen(fd.cFileName);
        if (nameLength <= extensionLength
            || _stricmp(fd.cFileName + nameLength - extensionLength, extension) != 0)
            continue;
        if (foundCount == foundRoom) {
            const int room = foundRoom ? foundRoom * 2 : 8;
            char (*grown)[MAX_PATH] = (char (*)[MAX_PATH])realloc(
                found, sizeof(*found) * (size_t)room);
            if (!grown) {
                writeLog("%s in %s is passed over: no memory was left to list it",
                         fd.cFileName, folderName);
                continue;
            }
            found = grown;
            foundRoom = room;
        }
        memcpy(found[foundCount++], fd.cFileName, nameLength + 1);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    if (foundCount > 1)
        qsort(found, (size_t)foundCount, sizeof(*found), compareFoundFiles);
    int taken = 0;
    for (int i = 0; i < foundCount; ++i) {
        const char* fileName = found[i];
        Candidate one;
        wchar_t widePath[MAX_PATH];
        const int pathFits = formatInto(one.file, sizeof(one.file), "%s\\%s", folder,
                                        fileName)
                          && MultiByteToWideChar(CP_ACP, 0, one.file, -1, widePath,
                                                 MAX_PATH);
        if (!isAsi && taken && pathFits) {
            DWORD readError = ERROR_SUCCESS;
            if (!fileExportsName(widePath, "Init", &readError)) {
                if (readError != ERROR_SUCCESS) {
                    char words[768];
                    windowsErrorTextUtf8(readError, words, sizeof(words));
                    writeLog("%s in %s is passed over: it could not be read to "
                             "see whether it exports Init (Windows error %lu: %s)",
                             fileName, folderName, readError, words);
                }
                continue;
            }
        }
        if (isAsi && (!pathFits || !hostedPluginAt(widePath))) {
#if LOADER_HOSTING_BETA_LINES
            writeLog(LOADER_TAG_HOSTED "%s in %s is passed over: an .asi mod is "
                     "a plugin only if it was loaded at the start and exports "
                     "Init", fileName, folderName);
#endif
            continue;
        }
        if (!formatInto(one.name, sizeof(one.name), "%s", fileName)) {
            writeLog("%s in %s is passed over: a plugin's file name has room "
                     "for %u character(s)", fileName, folderName,
                     (unsigned)(sizeof(one.name) - 1));
            continue;
        }
        if (sameName(one.name, loaderDllName)) {
            writeLog("%s in %s is passed over: it is a copy of the loader, not "
                     "a plugin", one.name, folderName);
            continue;
        }
        if (!pathFits) {
            writeLog("%s in %s is passed over: its path is longer than %u "
                     "character(s)", one.name, folderName,
                     (unsigned)(MAX_PATH - 1));
            continue;
        }
        if (!isAsi && dllIsPassedOver(widePath, one.name, folderName,
                                      inHostedFolder))
            continue;
        if (global_candCount >= LOADER_MAX_PLUGINS) {
            writeLog("more than %d plugin(s) present; the rest are ignored",
                     LOADER_MAX_PLUGINS);
            break;
        }
        formatInto(one.folder, sizeof(one.folder), "%s", folder);
        one.orderKey = INT32_MAX;
        global_cand[global_candCount++] = one;
        ++taken;
    }
    free(found);
}

static void discover() {
    char pattern[MAX_PATH];
    if (!formatInto(pattern, sizeof(pattern), "%s\\*", global_modsDir)) return;
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) {
        writeLog("no mod folders found in %s", global_modsDir);
        return;
    }
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0)
            continue;
        char folder[MAX_PATH];
        if (!formatInto(folder, sizeof(folder), "%s\\%s", global_modsDir,
                        fd.cFileName)) {
            writeLog("the mod folder %s is passed over: its path is longer "
                     "than %u character(s)", fd.cFileName,
                     (unsigned)(MAX_PATH - 1));
            continue;
        }
        if (_stricmp(folder, global_ownFolder) == 0
            || _stricmp(folder, global_oldOwnFolder) == 0)
            continue;
        wchar_t wideName[MAX_PATH];
        const int wideFits = MultiByteToWideChar(CP_ACP, 0, fd.cFileName, -1,
                                                 wideName, MAX_PATH);
        if (wideFits && wideNamesMatch(wideName, looseFilesName)) {
#if LOADER_HOSTING_BETA_LINES
            writeLog(LOADER_TAG_HOSTED "the folder %s is passed over: "
                     "loose-file mods hold no plugin", fd.cFileName);
#endif
            continue;
        }
        const int inHostedFolder = wideFits && folderHoldsHostedFile(wideName);
        addCandidates(folder, fd.cFileName, "*.dll", inHostedFolder);
        addCandidates(folder, fd.cFileName, "*.asi", inHostedFolder);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

static int requiredArchivesAllow(const char* file, const char* folder,
                                 const char* name);

static char global_startedPlugins[LOADER_MAX_PLUGINS][sizeof(Candidate::name)];
static volatile LONG global_startedPluginCount = 0;

static void notePluginStarted(const char* name) {
    const LONG count = global_startedPluginCount;
    if (count >= LOADER_MAX_PLUGINS) return;
    formatInto(global_startedPlugins[count], sizeof(global_startedPlugins[count]),
               "%s", name);
    InterlockedExchange(&global_startedPluginCount, count + 1);
}

LOADER_EXPORT int LoaderPluginStarted(LoaderHandle, const char* fileName) {
    if (!fileName) return 0;
    const LONG count = InterlockedCompareExchange(&global_startedPluginCount,
                                                  0, 0);
    for (LONG i = 0; i < count; ++i)
        if (sameName(global_startedPlugins[i], fileName)) return 1;
    return 0;
}

static void loadAll() {
    LoaderHandle handle = (LoaderHandle)global_selfModule;

    for (int i = 0; i < global_candCount; ++i) {
        Candidate* c = &global_cand[i];
        int allowed = 1;
        LOADER_GUARD_TRY { allowed = requiredArchivesAllow(c->file, c->folder, c->name); }
        LOADER_GUARD_EXCEPT {
            writeLog("%-20s NOT STARTED: the check of the archives it requires "
                     "stopped at a fault (see the ERROR report)", c->name);
            allowed = 0;
        }
        if (!allowed) continue;

        HMODULE h = LoadLibraryA(c->file);
        if (!h) {
            writeLog("%-20s FAILED to load, error %lu", c->name, GetLastError());
            continue;
        }

        auto init = (int (*)(LoaderHandle))GetProcAddress(h, "Init");
        if (!init) {
#if LOADER_OTHER_MODS_BETA_LINES
            writeLog("%-20s has no Init export, so it is not a plugin of this "
                     "loader's; it stays loaded and does its own work", c->name);
#endif
            continue;
        }

        auto supportsGame = (int (*)(LoaderHandle))GetProcAddress(h, "SupportsGame");

        if (supportsGame && !supportsGame(handle)) {
            char key[80];
            formatInto(key, sizeof(key), "force_%s", c->name);
            int forced = GetPrivateProfileIntA("overrides", key, 0, global_iniPath);
            if (!forced) {
                writeLog("%-20s reports it does not support game %u.%u.%u.%u "
                     "- NOT LOADED", c->name,
                     global_gameFileVersion[0], global_gameFileVersion[1],
                     global_gameFileVersion[2], global_gameFileVersion[3]);
                writeLog("%-20s   set [overrides] %s=1 in endure_and_survive.ini to "
                     "load it anyway", "", key);
                FreeLibrary(h);
                continue;
            }
            writeLog("%-20s reports no support, OVERRIDDEN by endure_and_survive.ini",
                 c->name);
        }

        formatInto(global_modFolder, sizeof(global_modFolder), "%s", c->folder);

        if (!init(handle)) writeLog("%-20s Init reported failure", c->name);
        notePluginStarted(c->name);
    }
}



static const wchar_t* const gamePrograms[] = { L"tlou-i.exe", L"tlou-i-l.exe",
                                               L"tlou-ii.exe", L"tlou-ii-l.exe" };

static void programName(wchar_t* out, size_t room) {
    wchar_t path[MAX_PATH];
    out[0] = 0;
    const DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return;
    const wchar_t* slash = wcsrchr(path, L'\\');
    wcsncpy_s(out, room, slash ? slash + 1 : path, _TRUNCATE);
}

static int inTheGame() {
    wchar_t name[MAX_PATH];
    programName(name, MAX_PATH);
    for (const wchar_t* game : gamePrograms)
        if (_wcsicmp(name, game) == 0) return 1;
    return 0;
}

static int inPartOne() {
    wchar_t name[MAX_PATH];
    programName(name, MAX_PATH);
    return _wcsicmp(name, L"tlou-i.exe") == 0
        || _wcsicmp(name, L"tlou-i-l.exe") == 0;
}

static char* utf8Copy(const wchar_t* text) {
    if (!text) return nullptr;
    const int need = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0,
                                         nullptr, nullptr);
    if (need <= 0) return nullptr;
    char* out = (char*)malloc((size_t)need);
    if (!out) return nullptr;
    if (!WideCharToMultiByte(CP_UTF8, 0, text, -1, out, need, nullptr, nullptr)) {
        free(out);
        return nullptr;
    }
    return out;
}

static unsigned long long fileTimeNumber(const FILETIME& when) {
    ULARGE_INTEGER number;
    number.LowPart = when.dwLowDateTime;
    number.HighPart = when.dwHighDateTime;
    return number.QuadPart;
}

static unsigned long long thisProcessCreated() {
    FILETIME created, ended, kernel, user;
    if (!GetProcessTimes(GetCurrentProcess(), &created, &ended, &kernel, &user))
        return 0;
    return fileTimeNumber(created);
}


static void parentOfThisProcess(DWORD* parentId, wchar_t* parentName,
                                size_t room) {
    *parentId = 0;
    parentName[0] = 0;
    const DWORD mine = GetCurrentProcessId();
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return;

    PROCESSENTRY32W entry;
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snapshot, &entry)) {
        do {
            if (entry.th32ProcessID == mine) {
                *parentId = entry.th32ParentProcessID;
                break;
            }
        } while (Process32NextW(snapshot, &entry));
    }
    if (*parentId) {
        entry.dwSize = sizeof(entry);
        if (Process32FirstW(snapshot, &entry)) {
            do {
                if (entry.th32ProcessID == *parentId) {
                    wcsncpy_s(parentName, room, entry.szExeFile, _TRUNCATE);
                    break;
                }
            } while (Process32NextW(snapshot, &entry));
        }
    }
    CloseHandle(snapshot);

    if (parentName[0]) {
        HANDLE parent = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE,
                                    *parentId);
        if (parent) {
            FILETIME created, ended, kernel, user;
            const unsigned long long mineCreated = thisProcessCreated();
            if (mineCreated
                && GetProcessTimes(parent, &created, &ended, &kernel, &user)
                && fileTimeNumber(created) > mineCreated)
                parentName[0] = 0;
            CloseHandle(parent);
        }
    }
}

static void logThisProcess(const char* lead) {
    wchar_t name[MAX_PATH], parentName[MAX_PATH];
    DWORD parentId = 0;
    programName(name, MAX_PATH);
    parentOfThisProcess(&parentId, parentName, MAX_PATH);

    unsigned long long runningMs = 0;
    const unsigned long long created = thisProcessCreated();
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    if (created && fileTimeNumber(now) > created)
        runningMs = (fileTimeNumber(now) - created) / 10000;

    char* nameText = utf8Copy(name);
    char* parentText = utf8Copy(parentName);
    char* commandLine = utf8Copy(GetCommandLineW());
    const char* shownName = nameText && *nameText ? nameText
                                                  : "a program of unknown name";
    if (parentText && *parentText)
        writeLog("%sit is %s, process %lu, started %llu ms ago by %s "
                 "(process %lu)", lead, shownName, GetCurrentProcessId(),
                 runningMs, parentText, parentId);
    else
        writeLog("%sit is %s, process %lu, started %llu ms ago by process %lu, "
                 "which has since ended", lead, shownName,
                 GetCurrentProcessId(), runningMs, parentId);
    writeLog("%sits command line: %s", lead,
             commandLine ? commandLine : "(not readable)");
    free(nameText);
    free(parentText);
    free(commandLine);
}

#if LOADER_BETA_LINES
static DWORD WINAPI noteOtherProgram(LPVOID) {
    writeLog("Endure and Survive: Universal Mod Loader " LOADER_VERSION " was "
             "loaded by a program that is not the game, and does nothing in it");
    logThisProcess("  ");
    return 0;
}
#endif







static const char mountArchiveSyncName[] = "FileSystem::MountArchiveSync";

static const uint32_t fiosMountSizeTag = 0xDB131100u;
static const uint32_t fiosMountTag     = 0xDB131200u;

static const uint16_t fiosOpenRead = 1;

static const size_t fiosPathMost = 1023;

static const int32_t modsArchiveOrder = 0;

static const int archiveSearchDepthMost = 32;

static const DWORD archiveReadMostBytes = 10u * 1024u * 1024u;

static const char archiveAddName[] = "ArchiveSystem::Add";
static const char archiveAddSignature[] =
    "unsigned __int64 __cdecl ArchiveSystem::Add(const char *,const char *,"
    "enum ArchiveSystem::PriorityGroup)";
static const char mountArchiveName[] = "FileSystem::MountArchive";
static const char mountArchiveSkippedStart[] = "http://";
static const uint8_t mountArchiveOpening[] = { 0x40, 0x53, 0x55, 0x56, 0x57 };
static const uint8_t archiveSystemFieldLoad[] = { 0x48, 0x8B, 0x88 };
static const uint8_t archiveSystemHolderLoad[] = { 0x48, 0x8B, 0x05 };
static const size_t archiveSystemFieldLoadBytes = 7;
static const size_t archiveSystemHolderLoadBytes = 7;
static const size_t archiveSystemHolderSearchMost = 64;
static const uint32_t modsPriorityGroup = 0;
static const size_t partTwoPathMost = MAX_PATH - 1;
static const size_t partTwoFolderMost = 0x3FE;
static const uint32_t gameArchiveRoomKept = 64;
static const uint32_t gameArchiveRoomLeast = 16;
static const uint32_t gameArchiveRoomMost = 65536;

typedef uint64_t (*ArchiveAddFunction)(void* system, const char* path,
                                       const char* mountFolder,
                                       uint32_t group);

struct FiosOperationAttributes {
    int64_t  deadline;
    void*    callback;
    void*    callbackContext;
    uint32_t priorityAndFlags;
    uint32_t tag;
    void*    userPointer;
    void*    reserved;
};
static_assert(sizeof(FiosOperationAttributes) == 48, "SceFiosOpAttr");

struct FiosOpenParameters {
    uint16_t openFlags;
    uint16_t operationFlags;
    uint32_t reserved;
    void*    buffer;
    uint64_t bufferLength;
};
static_assert(sizeof(FiosOpenParameters) == 24, "SceFiosOpenParams");

struct FiosBuffer {
    void*    pointer;
    uint64_t length;
};

typedef int64_t (*FiosMountSizeFunction)(const FiosOperationAttributes* attributes,
                                         const char* path,
                                         FiosOpenParameters* parameters);

typedef int32_t (*FiosMountFunction)(const FiosOperationAttributes* attributes,
                                     int32_t* handle, const char* path,
                                     const char* mountFolder,
                                     const FiosBuffer* memory,
                                     const FiosOpenParameters* parameters,
                                     int32_t order);

static FiosMountSizeFunction global_fiosMountSize = nullptr;
static FiosMountFunction     global_fiosMount = nullptr;

static const char* const fiosErrorNames[] = {
    "SCE_FIOS_ERROR_UNIMPLEMENTED",       "SCE_FIOS_ERROR_CANT_ALLOCATE_OP",
    "SCE_FIOS_ERROR_CANT_ALLOCATE_FH",    "SCE_FIOS_ERROR_CANT_ALLOCATE_DH",
    "SCE_FIOS_ERROR_CANT_ALLOCATE_CHUNK", "SCE_FIOS_ERROR_BAD_PATH",
    "SCE_FIOS_ERROR_BAD_PTR",             "SCE_FIOS_ERROR_BAD_OFFSET",
    "SCE_FIOS_ERROR_BAD_SIZE",            "SCE_FIOS_ERROR_BAD_IOVCNT",
    "SCE_FIOS_ERROR_BAD_OP",              "SCE_FIOS_ERROR_BAD_FH",
    "SCE_FIOS_ERROR_BAD_DH",              "SCE_FIOS_ERROR_BAD_ALIGNMENT",
    "SCE_FIOS_ERROR_NOT_A_FILE",          "SCE_FIOS_ERROR_NOT_A_DIRECTORY",
    "SCE_FIOS_ERROR_EOF",                 "SCE_FIOS_ERROR_TIMEOUT",
    "SCE_FIOS_ERROR_CANCELLED",           "SCE_FIOS_ERROR_ACCESS",
    "SCE_FIOS_ERROR_DECOMPRESSION",       "SCE_FIOS_ERROR_READ_ONLY",
    "SCE_FIOS_ERROR_WRITE_ONLY",          "SCE_FIOS_ERROR_MEDIA_GONE",
    "SCE_FIOS_ERROR_PATH_TOO_LONG",       "SCE_FIOS_ERROR_TOO_MANY_OVERLAYS",
    "SCE_FIOS_ERROR_BAD_OVERLAY",         "SCE_FIOS_ERROR_BAD_ORDER",
    "SCE_FIOS_ERROR_BAD_INDEX",           "SCE_FIOS_ERROR_EVENT_NOT_HANDLED",
    "SCE_FIOS_ERROR_BUSY",                "SCE_FIOS_ERROR_BAD_ARCHIVE",
    nullptr,                              "SCE_FIOS_ERROR_BAD_FLAGS",
    "SCE_FIOS_ERROR_UNKNOWN",             "SCE_FIOS_ERROR_ALREADY_EXISTS",
    "SCE_FIOS_ERROR_IN_CALLBACK",         "SCE_FIOS_ERROR_DISK_FULL",
};

static void fiosErrorName(int32_t error, char* out, size_t room) {
    const uint32_t code = (uint32_t)error;
    const uint32_t first = 0x80820000u;
    const uint32_t named = (uint32_t)(sizeof(fiosErrorNames)
                                      / sizeof(fiosErrorNames[0]));
    if (code == 0) formatInto(out, room, "SCE_FIOS_OK");
    else if (code >= first && code - first < named && fiosErrorNames[code - first])
        formatInto(out, room, "%s", fiosErrorNames[code - first]);
    else formatInto(out, room, "FIOS2 error number %u, which FIOS2 gives no "
                    "name", code);
}


static void md5(const void* data, size_t length, uint8_t digest[16]) {
    static const uint32_t constants[64] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a,
        0xa8304613, 0xfd469501, 0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be,
        0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821, 0xf61e2562, 0xc040b340,
        0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
        0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8,
        0x676f02d9, 0x8d2a4c8a, 0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c,
        0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70, 0x289b7ec6, 0xeaa127fa,
        0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
        0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92,
        0xffeff47d, 0x85845dd1, 0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1,
        0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391 };
    static const uint8_t shifts[64] = {
        7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
        5,  9, 14, 20, 5,  9, 14, 20, 5,  9, 14, 20, 5,  9, 14, 20,
        4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
        6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21 };
    uint32_t state[4] = { 0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476 };
    const uint8_t* bytes = (const uint8_t*)data;
    const uint64_t bits = (uint64_t)length * 8;
    const size_t blocks = (length + 8) / 64 + 1;
    for (size_t block = 0; block < blocks; ++block) {
        uint8_t chunk[64];
        for (size_t i = 0; i < 64; ++i) {
            const size_t at = block * 64 + i;
            if (at < length) chunk[i] = bytes[at];
            else if (at == length) chunk[i] = 0x80;
            else chunk[i] = 0;
        }
        if (block == blocks - 1)
            for (int i = 0; i < 8; ++i) chunk[56 + i] = (uint8_t)(bits >> (8 * i));
        uint32_t words[16];
        for (int i = 0; i < 16; ++i)
            words[i] = (uint32_t)chunk[4 * i] | ((uint32_t)chunk[4 * i + 1] << 8)
                     | ((uint32_t)chunk[4 * i + 2] << 16)
                     | ((uint32_t)chunk[4 * i + 3] << 24);
        uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
        for (int i = 0; i < 64; ++i) {
            uint32_t mixed;
            int word;
            if (i < 16)      { mixed = (b & c) | (~b & d); word = i; }
            else if (i < 32) { mixed = (d & b) | (~d & c); word = (5 * i + 1) % 16; }
            else if (i < 48) { mixed = b ^ c ^ d;          word = (3 * i + 5) % 16; }
            else             { mixed = c ^ (b | ~d);       word = (7 * i) % 16; }
            const uint32_t sum = a + mixed + constants[i] + words[word];
            a = d;
            d = c;
            c = b;
            b = b + ((sum << shifts[i]) | (sum >> (32 - shifts[i])));
        }
        state[0] += a; state[1] += b; state[2] += c; state[3] += d;
    }
    for (int i = 0; i < 4; ++i)
        for (int k = 0; k < 4; ++k) digest[4 * i + k] = (uint8_t)(state[i] >> (8 * k));
}


static int decodeLz4(const uint8_t* in, size_t inLength, uint8_t* out,
                     size_t outLength) {
    size_t at = 0, made = 0;
    while (at < inLength) {
        const uint8_t token = in[at++];
        size_t literal = token >> 4;
        if (literal == 15) {
            uint8_t more;
            do {
                if (at >= inLength) return 0;
                more = in[at++];
                literal += more;
            } while (more == 255);
        }
        if (literal > inLength - at || literal > outLength - made) return 0;
        memcpy(out + made, in + at, literal);
        at += literal;
        made += literal;
        if (at >= inLength) break;
        if (inLength - at < 2) return 0;
        const size_t distance = (size_t)in[at] | ((size_t)in[at + 1] << 8);
        at += 2;
        size_t match = token & 15;
        if (match == 15) {
            uint8_t more;
            do {
                if (at >= inLength) return 0;
                more = in[at++];
                match += more;
            } while (more == 255);
        }
        match += 4;
        if (!distance || distance > made || match > outLength - made) return 0;
        for (size_t i = 0; i < match; ++i, ++made) out[made] = out[made - distance];
    }
    return made == outLength;
}

struct InflateInput {
    const uint8_t* bytes;
    size_t         length;
    size_t         at;
    uint32_t       held;
    int            heldCount;
};

static int inflateBits(InflateInput* input, int count, uint32_t* value) {
    while (input->heldCount < count) {
        if (input->at >= input->length) return 0;
        input->held |= (uint32_t)input->bytes[input->at++] << input->heldCount;
        input->heldCount += 8;
    }
    *value = input->held & ((1u << count) - 1);
    input->held >>= count;
    input->heldCount -= count;
    return 1;
}

struct InflateCode {
    uint16_t counts[16];
    uint16_t symbols[320];
};

static int buildInflateCode(InflateCode* code, const uint8_t* lengths, int count) {
    memset(code->counts, 0, sizeof(code->counts));
    for (int i = 0; i < count; ++i) ++code->counts[lengths[i]];
    int left = 1;
    for (int length = 1; length < 16; ++length) {
        left <<= 1;
        left -= code->counts[length];
        if (left < 0) return 0;
    }
    uint16_t offsets[16];
    offsets[1] = 0;
    for (int length = 1; length < 15; ++length)
        offsets[length + 1] = (uint16_t)(offsets[length] + code->counts[length]);
    for (int i = 0; i < count; ++i)
        if (lengths[i]) code->symbols[offsets[lengths[i]]++] = (uint16_t)i;
    return 1;
}

static int inflateSymbol(InflateInput* input, const InflateCode* code) {
    int value = 0, first = 0, index = 0;
    for (int length = 1; length < 16; ++length) {
        uint32_t bit = 0;
        if (!inflateBits(input, 1, &bit)) return -1;
        value |= (int)bit;
        const int count = code->counts[length];
        if (value - count < first) return code->symbols[index + (value - first)];
        index += count;
        first += count;
        first <<= 1;
        value <<= 1;
    }
    return -1;
}

static int decodeZlib(const uint8_t* in, size_t inLength, uint8_t* out,
                      size_t outLength) {
    static const uint16_t lengthBase[29] = {
        3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59,
        67, 83, 99, 115, 131, 163, 195, 227, 258 };
    static const uint8_t lengthExtra[29] = {
        0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4,
        5, 5, 5, 5, 0 };
    static const uint16_t distanceBase[30] = {
        1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385,
        513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
    static const uint8_t distanceExtra[30] = {
        0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10,
        11, 11, 12, 12, 13, 13 };
    static const uint8_t lengthOrder[19] = {
        16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };

    if (inLength < 2 || (in[0] & 15) != 8 || (in[1] & 0x20)
        || (((unsigned)in[0] << 8) | in[1]) % 31 != 0)
        return 0;
    InflateInput input = { in, inLength, 2, 0, 0 };
    InflateCode* codes = (InflateCode*)malloc(sizeof(InflateCode) * 2);
    if (!codes) return 0;
    InflateCode* literals = &codes[0];
    InflateCode* distances = &codes[1];
    size_t made = 0;
    int ok = 1;
    uint32_t last = 0;
    while (ok && !last) {
        uint32_t kind = 0;
        if (!inflateBits(&input, 1, &last) || !inflateBits(&input, 2, &kind)) {
            ok = 0;
            break;
        }
        if (kind == 0) {
            input.held = 0;
            input.heldCount = 0;
            if (input.length - input.at < 4) { ok = 0; break; }
            const size_t stored = (size_t)input.bytes[input.at]
                                | ((size_t)input.bytes[input.at + 1] << 8);
            const size_t check = (size_t)input.bytes[input.at + 2]
                               | ((size_t)input.bytes[input.at + 3] << 8);
            input.at += 4;
            if ((stored ^ 0xFFFF) != check || stored > input.length - input.at
                || stored > outLength - made) { ok = 0; break; }
            memcpy(out + made, input.bytes + input.at, stored);
            input.at += stored;
            made += stored;
            continue;
        }
        uint8_t lengths[320];
        if (kind == 1) {
            int i = 0;
            for (; i < 144; ++i) lengths[i] = 8;
            for (; i < 256; ++i) lengths[i] = 9;
            for (; i < 280; ++i) lengths[i] = 7;
            for (; i < 288; ++i) lengths[i] = 8;
            for (int k = 0; k < 30; ++k) lengths[288 + k] = 5;
            ok = buildInflateCode(literals, lengths, 288)
              && buildInflateCode(distances, lengths + 288, 30);
        } else if (kind == 2) {
            uint32_t literalCount = 0, distanceCount = 0, lengthCount = 0;
            ok = inflateBits(&input, 5, &literalCount)
              && inflateBits(&input, 5, &distanceCount)
              && inflateBits(&input, 4, &lengthCount);
            literalCount += 257;
            distanceCount += 1;
            lengthCount += 4;
            if (!ok || literalCount > 286 || distanceCount > 30) { ok = 0; break; }
            uint8_t lengthLengths[19];
            memset(lengthLengths, 0, sizeof(lengthLengths));
            for (uint32_t i = 0; ok && i < lengthCount; ++i) {
                uint32_t value = 0;
                ok = inflateBits(&input, 3, &value);
                lengthLengths[lengthOrder[i]] = (uint8_t)value;
            }
            InflateCode lengthCode;
            if (!ok || !buildInflateCode(&lengthCode, lengthLengths, 19)) {
                ok = 0;
                break;
            }
            uint32_t filled = 0;
            const uint32_t wanted = literalCount + distanceCount;
            while (ok && filled < wanted) {
                const int symbol = inflateSymbol(&input, &lengthCode);
                if (symbol < 0) { ok = 0; break; }
                if (symbol < 16) {
                    lengths[filled++] = (uint8_t)symbol;
                    continue;
                }
                uint32_t repeat = 0;
                uint8_t value = 0;
                if (symbol == 16) {
                    if (!filled) { ok = 0; break; }
                    value = lengths[filled - 1];
                    ok = inflateBits(&input, 2, &repeat);
                    repeat += 3;
                } else if (symbol == 17) {
                    ok = inflateBits(&input, 3, &repeat);
                    repeat += 3;
                } else {
                    ok = inflateBits(&input, 7, &repeat);
                    repeat += 11;
                }
                if (!ok || filled + repeat > wanted) { ok = 0; break; }
                while (repeat--) lengths[filled++] = value;
            }
            ok = ok && lengths[256] != 0
              && buildInflateCode(literals, lengths, (int)literalCount)
              && buildInflateCode(distances, lengths + literalCount,
                                  (int)distanceCount);
        } else {
            ok = 0;
        }
        while (ok) {
            const int symbol = inflateSymbol(&input, literals);
            if (symbol < 0) { ok = 0; break; }
            if (symbol < 256) {
                if (made >= outLength) { ok = 0; break; }
                out[made++] = (uint8_t)symbol;
                continue;
            }
            if (symbol == 256) break;
            const int index = symbol - 257;
            if (index >= 29) { ok = 0; break; }
            uint32_t extra = 0;
            if (!inflateBits(&input, lengthExtra[index], &extra)) { ok = 0; break; }
            const size_t length = lengthBase[index] + extra;
            const int distanceSymbol = inflateSymbol(&input, distances);
            if (distanceSymbol < 0 || distanceSymbol >= 30) { ok = 0; break; }
            if (!inflateBits(&input, distanceExtra[distanceSymbol], &extra)) {
                ok = 0;
                break;
            }
            const size_t distance = distanceBase[distanceSymbol] + extra;
            if (distance > made || length > outLength - made) { ok = 0; break; }
            for (size_t i = 0; i < length; ++i, ++made) out[made] = out[made - distance];
        }
    }
    free(codes);
    return ok && made == outLength;
}

typedef intptr_t (*OodleDecompressFunction)(const void* compressed,
                                            intptr_t compressedLength,
                                            void* raw, intptr_t rawLength,
                                            int fuzzSafe, int checkCrc,
                                            int verbosity, void* decoderBase,
                                            intptr_t decoderBaseLength,
                                            void* callback, void* callbackData,
                                            void* decoderMemory,
                                            intptr_t decoderMemoryLength,
                                            int threadPhase);
typedef intptr_t (*OodleMemoryFunction)(int compressor, intptr_t rawLength);

static CRITICAL_SECTION global_copyLock;
static bool             global_copyLockReady = false;

static OodleDecompressFunction global_oodleDecompress = nullptr;
static void*                   global_oodleMemory = nullptr;
static intptr_t                global_oodleMemoryLength = 0;
static INIT_ONCE               global_oodleOnce = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK findOodle(PINIT_ONCE, PVOID, PVOID*) {
    const HMODULE oodle = GetModuleHandleW(L"oo2core_9_win64.dll");
    OodleMemoryFunction sizeNeeded = oodle
        ? (OodleMemoryFunction)(void*)GetProcAddress(
              oodle, "OodleLZDecoder_MemorySizeNeeded")
        : nullptr;
    OodleDecompressFunction decompress = oodle
        ? (OodleDecompressFunction)(void*)GetProcAddress(
              oodle, "OodleLZ_Decompress")
        : nullptr;
    const intptr_t memory = sizeNeeded ? sizeNeeded(-1, -1) : 0;
    if (decompress && memory > 0 && memory <= (intptr_t)archiveReadMostBytes) {
        global_oodleMemory = VirtualAlloc(nullptr, (SIZE_T)memory,
                                          MEM_RESERVE | MEM_COMMIT,
                                          PAGE_READWRITE);
        if (global_oodleMemory) {
            global_oodleMemoryLength = memory;
            global_oodleDecompress = decompress;
        }
    }
    return TRUE;
}

static void prepareOodle() {
    InitOnceExecuteOnce(&global_oodleOnce, findOodle, nullptr, nullptr);
}

static int decodeOodle(const uint8_t* in, size_t inLength, uint8_t* out,
                       size_t outLength) {
    prepareOodle();
    if (!global_oodleDecompress) return 0;
    if (global_copyLockReady) EnterCriticalSection(&global_copyLock);
    const intptr_t made = global_oodleDecompress(in, (intptr_t)inLength, out,
                                                 (intptr_t)outLength, 1, 0, 0,
                                                 nullptr, 0, nullptr, nullptr,
                                                 global_oodleMemory,
                                                 global_oodleMemoryLength, 3);
    if (global_copyLockReady) LeaveCriticalSection(&global_copyLock);
    return made == (intptr_t)outLength;
}





static const uint32_t dsarVersion = 0x00010003u;
static const uint8_t  dsarLz4 = 3;
static const uint8_t  dsarPadding = 254;
static const uint32_t psarIgnoreCase = 1;
static const uint32_t psarAbsolutePaths = 2;
static const uint32_t blockMostBytes = 16u * 1024u * 1024u;

enum ArchiveSourceKind {
    LOADER_SOURCE_FILE,
    LOADER_SOURCE_WRAPPED,
    LOADER_SOURCE_ENTRY,
    LOADER_SOURCE_OVERLAY
};

struct PsarArchive;
struct ArchiveStore;


struct ArchiveSource {
    int                kind;
    uint64_t           size;
    HANDLE             file;
    ArchiveSource*     outer;
    uint8_t*           records;
    uint32_t           recordCount;
    const PsarArchive* archive;
    uint32_t           entry;
    uint8_t*           block;
    uint32_t           blockRoom;
    uint64_t           blockAt;
    uint32_t           blockLength;
    ArchiveStore*      store;
    const char*        problem;
};


struct PsarArchive {
    ArchiveSource* source;
    uint32_t       version;
    char           compression[5];
    uint32_t       tableEnd;
    uint32_t       entrySize;
    uint32_t       entryCount;
    uint32_t       blockSize;
    uint32_t       flags;
    uint8_t*       table;
    uint32_t       sizeBytes;
    uint32_t       storedCount;
};

struct ArchiveReader {
    ArchiveSource file;
    ArchiveSource wrapped;
    PsarArchive   archive;
    DWORD         windowsError;
};

static uint64_t bigEndian40(const uint8_t* p) {
    return ((uint64_t)p[0] << 32) | ((uint64_t)p[1] << 24) | ((uint64_t)p[2] << 16)
         | ((uint64_t)p[3] << 8) | (uint64_t)p[4];
}

static uint32_t bigEndian32(const uint8_t* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16)
         | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static uint64_t littleEndian64(const uint8_t* p) {
    uint64_t value = 0;
    memcpy(&value, p, 8);
    return value;
}

static uint32_t littleEndian32(const uint8_t* p) {
    uint32_t value = 0;
    memcpy(&value, p, 4);
    return value;
}

static int blockRoomFor(ArchiveSource* source, uint32_t length) {
    if (source->blockRoom >= length) return 1;
    uint8_t* more = (uint8_t*)realloc(source->block, length);
    if (!more) return 0;
    source->block = more;
    source->blockRoom = length;
    source->blockLength = 0;
    return 1;
}

static int readSource(ArchiveSource* source, uint64_t at, void* out,
                      uint32_t length);

static int storeReadBytes(ArchiveStore* store, uint64_t at, void* out, uint32_t length);

static void psarEntry(const PsarArchive* archive, uint32_t index,
                      uint32_t* firstBlock, uint64_t* length, uint64_t* place) {
    const uint8_t* entry = archive->table + (size_t)index * archive->entrySize;
    *firstBlock = bigEndian32(entry + 16);
    *length = bigEndian40(entry + 20);
    *place = bigEndian40(entry + 25);
}

static uint32_t storedBlockSize(const PsarArchive* archive, uint32_t index,
                                int* present) {
    *present = index < archive->storedCount;
    if (!*present) return 0;
    const uint8_t* p = archive->table
                     + (size_t)archive->entryCount * archive->entrySize
                     + (size_t)index * archive->sizeBytes;
    uint32_t value = 0;
    for (uint32_t i = 0; i < archive->sizeBytes; ++i) value = (value << 8) | p[i];
    return value;
}

static int decodeBlockAt(ArchiveSource* source, uint64_t at) {
    if (source->blockLength && at >= source->blockAt
        && at < source->blockAt + source->blockLength)
        return 1;
    source->blockLength = 0;
    if (source->kind == LOADER_SOURCE_WRAPPED) {
        uint32_t low = 0, high = source->recordCount;
        while (low < high) {
            const uint32_t middle = low + (high - low) / 2;
            const uint8_t* record = source->records + (size_t)middle * 32;
            const uint64_t place = littleEndian64(record);
            if (at < place) high = middle;
            else if (at >= place + littleEndian32(record + 16)) low = middle + 1;
            else {
                low = middle;
                break;
            }
        }
        if (low >= source->recordCount) return 0;
        const uint8_t* record = source->records + (size_t)low * 32;
        const uint64_t place = littleEndian64(record);
        const uint64_t fileAt = littleEndian64(record + 8);
        const uint32_t size = littleEndian32(record + 16);
        const uint32_t stored = littleEndian32(record + 20);
        const uint8_t compression = record[24];
        if (at < place || at >= place + size || size > blockMostBytes
            || stored > blockMostBytes || !blockRoomFor(source, size))
            return 0;
        if (compression == dsarPadding) {
            source->problem = "a DSAR block of it is padding";
            return 0;
        } else if (compression == dsarLz4) {
            uint8_t* packed = (uint8_t*)malloc(stored ? stored : 1);
            if (!packed) return 0;
            const int decoded = readSource(source->outer, fileAt, packed, stored)
                             && decodeLz4(packed, stored, source->block, size);
            free(packed);
            if (!decoded) return 0;
        } else {
            source->problem = "a DSAR block of it has a compression code the loader cannot "
                              "read";
            return 0;
        }
        source->blockAt = place;
        source->blockLength = size;
        return 1;
    }
    if (source->kind != LOADER_SOURCE_ENTRY) return 0;
    const PsarArchive* archive = source->archive;
    uint32_t firstBlock = 0;
    uint64_t length = 0, place = 0;
    psarEntry(archive, source->entry, &firstBlock, &length, &place);
    const uint64_t number = at / archive->blockSize;
    uint64_t fileAt = place;
    for (uint64_t k = 0; k < number; ++k) {
        int present = 0;
        const uint32_t stored = storedBlockSize(archive, firstBlock + (uint32_t)k,
                                                &present);
        if (!present) return 0;
        fileAt += stored ? stored : archive->blockSize;
    }
    int present = 0;
    const uint32_t stored = storedBlockSize(archive, firstBlock + (uint32_t)number,
                                            &present);
    const uint64_t blockStart = number * archive->blockSize;
    const uint64_t remaining = length - blockStart;
    const uint32_t size = (uint32_t)(remaining < archive->blockSize
                                     ? remaining : archive->blockSize);
    if (!present || !blockRoomFor(source, size)) return 0;
    if (stored == 0 || stored == size) {
        if (!readSource(archive->source, fileAt, source->block, size)) return 0;
    } else {
        if (stored > size) return 0;
        uint8_t* packed = (uint8_t*)malloc(stored);
        if (!packed) return 0;
        int decoded = readSource(archive->source, fileAt, packed, stored);
        if (decoded) {
            if (strcmp(archive->compression, "oodl") == 0)
                decoded = decodeOodle(packed, stored, source->block, size);
            else
                decoded = decodeZlib(packed, stored, source->block, size);
        }
        free(packed);
        if (!decoded) return 0;
    }
    source->blockAt = blockStart;
    source->blockLength = size;
    return 1;
}

static int readSource(ArchiveSource* source, uint64_t at, void* out,
                      uint32_t length) {
    if (at > source->size || length > source->size - at) return 0;
    if (source->kind == LOADER_SOURCE_FILE) {
        OVERLAPPED where;
        memset(&where, 0, sizeof(where));
        where.Offset = (DWORD)at;
        where.OffsetHigh = (DWORD)(at >> 32);
        DWORD got = 0;
        return ReadFile(source->file, out, length, &got, &where) && got == length;
    }
    if (source->kind == LOADER_SOURCE_OVERLAY)
        return storeReadBytes(source->store, at, out, length);
    uint8_t* into = (uint8_t*)out;
    while (length) {
        if (!decodeBlockAt(source, at)) return 0;
        const uint64_t inBlock = at - source->blockAt;
        uint64_t take = source->blockLength - inBlock;
        if (take > length) take = length;
        memcpy(into, source->block + inBlock, (size_t)take);
        into += take;
        at += take;
        length -= (uint32_t)take;
    }
    return 1;
}

static void closeSource(ArchiveSource* source) {
    if (source->kind == LOADER_SOURCE_FILE && source->file != INVALID_HANDLE_VALUE)
        CloseHandle(source->file);
    free(source->records);
    free(source->block);
    memset(source, 0, sizeof(*source));
    source->file = INVALID_HANDLE_VALUE;
}

static int readPsarHeader(ArchiveSource* source, PsarArchive* archive,
                          char* reason, size_t room) {
    memset(archive, 0, sizeof(*archive));
    archive->source = source;
    uint8_t header[32];
    if (!readSource(source, 0, header, sizeof(header))) {
        formatInto(reason, room, "its header could not be read");
        return 0;
    }
    if (memcmp(header, "PSAR", 4) != 0) {
        formatInto(reason, room, "it does not begin PSAR%s, so it is not an "
                   "archive either game reads",
                   source->kind == LOADER_SOURCE_WRAPPED ? " inside its DSAR "
                   "wrapping" : " or DSAR");
        return 0;
    }
    archive->version = bigEndian32(header + 4);
    memcpy(archive->compression, header + 8, 4);
    archive->compression[4] = 0;
    archive->tableEnd = bigEndian32(header + 12);
    archive->entrySize = bigEndian32(header + 16);
    archive->entryCount = bigEndian32(header + 20);
    archive->blockSize = bigEndian32(header + 24);
    archive->flags = bigEndian32(header + 28);
    const uint32_t major = archive->version >> 16;
    if (major != 1 && major != 3) {
        formatInto(reason, room, "its format version is %u.%u, and the games "
                   "read versions 1 and 3 only", major,
                   archive->version & 0xFFFFu);
        return 0;
    }
    const uint64_t table = archive->tableEnd > 32 ? archive->tableEnd - 32u : 0;
    if (!table || table < (uint64_t)archive->entrySize * archive->entryCount
        || archive->entrySize < 30 || archive->blockSize < 256
        || archive->blockSize > blockMostBytes) {
        formatInto(reason, room, "its header is damaged: its table of contents, "
                   "entry size or block size is not one the games accept");
        return 0;
    }
    return 1;
}

static int readPsarTable(PsarArchive* archive, char* reason, size_t room) {
    const uint32_t length = archive->tableEnd - 32u;
    if (length > archiveReadMostBytes) {
        formatInto(reason, room, "its table of contents is %u bytes, more than "
                   "the %lu the loader reads", length,
                   (unsigned long)archiveReadMostBytes);
        return 0;
    }
    archive->table = (uint8_t*)malloc(length);
    if (!archive->table || !readSource(archive->source, 32, archive->table, length)) {
        formatInto(reason, room, "its table of contents could not be read");
        return 0;
    }
    archive->sizeBytes = archive->blockSize <= 0x100u ? 1
                       : archive->blockSize <= 0x10000u ? 2
                       : archive->blockSize <= 0x1000000u ? 3 : 4;
    const uint64_t entries = (uint64_t)archive->entryCount * archive->entrySize;
    archive->storedCount = (uint32_t)((length - entries) / archive->sizeBytes);
    return 1;
}

static int readArchiveFront(ArchiveReader* reader, char* reason, size_t room);

static int openArchive(const wchar_t* path, ArchiveReader* reader, char* reason,
                       size_t room) {
    memset(reader, 0, sizeof(*reader));
    reader->file.file = INVALID_HANDLE_VALUE;
    reader->wrapped.file = INVALID_HANDLE_VALUE;
    reader->file.kind = LOADER_SOURCE_FILE;
    reader->file.file = CreateFileW(path, GENERIC_READ,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE
                                        | FILE_SHARE_DELETE,
                                    nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (reader->file.file == INVALID_HANDLE_VALUE) {
        reader->windowsError = GetLastError();
        formatInto(reason, room, "it could not be opened (Windows error %lu)",
                   reader->windowsError);
        return 0;
    }
    LARGE_INTEGER size = {};
    if (!GetFileSizeEx(reader->file.file, &size)) {
        reader->windowsError = GetLastError();
        formatInto(reason, room, "its size could not be read (Windows error %lu)",
                   reader->windowsError);
        return 0;
    }
    reader->file.size = (uint64_t)size.QuadPart;
    return readArchiveFront(reader, reason, room);
}

static int readArchiveFront(ArchiveReader* reader, char* reason, size_t room) {
    uint8_t header[32];
    if (reader->file.size < sizeof(header)) {
        formatInto(reason, room, "it is %llu bytes long, shorter than an "
                   "archive's 32-byte header",
                   (unsigned long long)reader->file.size);
        return 0;
    }
    if (!readSource(&reader->file, 0, header, sizeof(header))) {
        reader->windowsError = GetLastError();
        formatInto(reason, room, "it could not be read (Windows error %lu)",
                   reader->windowsError);
        return 0;
    }
    ArchiveSource* psar = &reader->file;
    if (memcmp(header, "DSAR", 4) == 0) {
        reader->wrapped.kind = LOADER_SOURCE_WRAPPED;
        const uint32_t version = littleEndian32(header + 4) & 0x7FFFFFFFu;
        const uint32_t count = littleEndian32(header + 8);
        const uint32_t headerBytes = littleEndian32(header + 12);
        if (version != dsarVersion) {
            formatInto(reason, room, "its DSAR version is %u.%u, and Part II "
                       "reads %u.%u only", version >> 16, version & 0xFFFFu,
                       dsarVersion >> 16, dsarVersion & 0xFFFFu);
            return 0;
        }
        if (!count || count > archiveReadMostBytes / 32
            || headerBytes < 32 + 32ull * count
            || headerBytes > reader->file.size) {
            formatInto(reason, room, "its DSAR header is damaged");
            return 0;
        }
        reader->wrapped.outer = &reader->file;
        reader->wrapped.size = littleEndian64(header + 16);
        reader->wrapped.recordCount = count;
        reader->wrapped.records = (uint8_t*)malloc((size_t)count * 32);
        if (!reader->wrapped.records
            || !readSource(&reader->file, 32, reader->wrapped.records,
                           count * 32)) {
            formatInto(reason, room, "its DSAR block list could not be read");
            return 0;
        }
        psar = &reader->wrapped;
    }
    return readPsarHeader(psar, &reader->archive, reason, room);
}

static void closeArchive(ArchiveReader* reader) {
    free(reader->archive.table);
    reader->archive.table = nullptr;
    closeSource(&reader->wrapped);
    closeSource(&reader->file);
}

static int openArchiveOverStore(ArchiveStore* store, uint64_t size, ArchiveReader* reader,
                                char* reason, size_t room) {
    memset(reader, 0, sizeof(*reader));
    reader->file.file = INVALID_HANDLE_VALUE;
    reader->wrapped.file = INVALID_HANDLE_VALUE;
    reader->file.kind = LOADER_SOURCE_OVERLAY;
    reader->file.store = store;
    reader->file.size = size;
    return readArchiveFront(reader, reason, room);
}

struct EntryWalk {
    const PsarArchive* archive;
    uint32_t           block;
    uint64_t           length;
    uint64_t           done;
    uint64_t           fileAt;
    uint8_t*           raw;
    uint32_t           rawRoom;
    uint8_t*           packed;
    uint32_t           packedRoom;
    const char*        failed;
};

static void beginEntryWalk(EntryWalk* walk, const PsarArchive* archive, uint32_t index) {
    memset(walk, 0, sizeof(*walk));
    walk->archive = archive;
    psarEntry(archive, index, &walk->block, &walk->length, &walk->fileAt);
}

static void endEntryWalk(EntryWalk* walk) {
    free(walk->raw);
    free(walk->packed);
    walk->raw = nullptr;
    walk->packed = nullptr;
}

static int walkRoom(uint8_t** buffer, uint32_t* room, uint32_t length) {
    if (*room >= length) return 1;
    uint8_t* more = (uint8_t*)realloc(*buffer, length);
    if (!more) return 0;
    *buffer = more;
    *room = length;
    return 1;
}

static int nextEntryBlock(EntryWalk* walk, const uint8_t** data, uint32_t* length) {
    *length = 0;
    if (walk->done >= walk->length) return 0;
    const PsarArchive* archive = walk->archive;
    int present = 0;
    const uint32_t stored = storedBlockSize(archive, walk->block, &present);
    const uint64_t remaining = walk->length - walk->done;
    const uint32_t size = (uint32_t)(remaining < archive->blockSize ? remaining
                                                                    : archive->blockSize);
    if (!present) {
        walk->failed = "its table of contents ends before its blocks do";
        return 0;
    }
    if (!walkRoom(&walk->raw, &walk->rawRoom, size)) {
        walk->failed = "no memory was left";
        return 0;
    }
    if (stored == 0 || stored == size) {
        if (!readSource(archive->source, walk->fileAt, walk->raw, size)) {
            walk->failed = archive->source->problem ? archive->source->problem
                                                    : "a block could not be read";
            return 0;
        }
    } else {
        if (stored > size) {
            walk->failed = "a block's stored size is larger than the block";
            return 0;
        }
        const int isOodle = strcmp(archive->compression, "oodl") == 0;
        if (!isOodle && strcmp(archive->compression, "zlib") != 0) {
            walk->failed = "its compression is not one the loader can read";
            return 0;
        }
        if (!walkRoom(&walk->packed, &walk->packedRoom, stored)) {
            walk->failed = "no memory was left";
            return 0;
        }
        if (!readSource(archive->source, walk->fileAt, walk->packed, stored)) {
            walk->failed = archive->source->problem ? archive->source->problem
                                                    : "a block could not be read";
            return 0;
        }
        const int decoded = isOodle ? decodeOodle(walk->packed, stored, walk->raw, size)
                                    : decodeZlib(walk->packed, stored, walk->raw, size);
        if (!decoded) {
            walk->failed = "a compressed block could not be decoded";
            return 0;
        }
    }
    walk->fileAt += stored ? stored : archive->blockSize;
    walk->done += size;
    ++walk->block;
    *data = walk->raw;
    *length = size;
    return 1;
}

static uint8_t* readPsarEntry(const PsarArchive* archive, uint32_t index,
                              uint32_t* length) {
    *length = 0;
    if (index >= archive->entryCount) return nullptr;
    uint32_t firstBlock = 0;
    uint64_t bytes = 0, place = 0;
    psarEntry(archive, index, &firstBlock, &bytes, &place);
    if (bytes > archiveReadMostBytes) return nullptr;
    ArchiveSource entry;
    memset(&entry, 0, sizeof(entry));
    entry.file = INVALID_HANDLE_VALUE;
    entry.kind = LOADER_SOURCE_ENTRY;
    entry.archive = archive;
    entry.entry = index;
    entry.size = bytes;
    uint8_t* out = (uint8_t*)malloc((size_t)bytes + 1);
    if (out && !readSource(&entry, 0, out, (uint32_t)bytes)) {
        free(out);
        out = nullptr;
    }
    closeSource(&entry);
    if (!out) return nullptr;
    out[bytes] = 0;
    *length = (uint32_t)bytes;
    return out;
}



struct ModsArchive {
    wchar_t*    path;
    char*       gamePath;
    const char* name;
    int         foundAt;
    int32_t     listedAt;
    char*       problem;
    int32_t     handle;
    void*       memory;
    uint64_t    memorySize;
    uint64_t    added;
    int         isPacked;
    int         isSharedEdits;
    const char* looseName;
    char*       shownName;
};

static ModsArchive* global_archives = nullptr;
static int          global_archiveCount = 0;
static int          global_archiveRoom = 0;
static int          global_archivesListed = 0;
static INIT_ONCE    global_archivesOnce = INIT_ONCE_STATIC_INIT;

static char global_dataFolder[1024];

static uint64_t global_coreMountReturn = 0;

static volatile LONG global_firstMountSeen = 0;
static volatile LONG global_firstMountFinished = 0;

static int  global_archiveHookPlaced = 0;
static char global_archiveHookFailure[256];

static void*              global_archiveSystem = nullptr;
static uint64_t           global_archiveSystemHolder = 0;
static uint32_t           global_archiveSystemField = 0;
static ArchiveAddFunction global_archiveAdd = nullptr;

static const int ndModLoaderAbsent  = 0;
static const int ndModLoaderFile    = 1;
static const int ndModLoaderRunning = 2;
static const int ndModLoaderInMods  = 3;
static int     global_ndModLoader = 0;
static char    global_ndModLoaderPath[MAX_PATH * 3];
static wchar_t global_modLoaderIniPath[MAX_PATH];

static void* followTaggedCall(const uint8_t* function, uint32_t size,
                              uint32_t tag) {
    uint8_t pattern[5];
    memcpy(pattern, &tag, 4);
    pattern[4] = 0xE8;
    const uint8_t* found = nullptr;
    for (uint32_t i = 0; i + 9 <= size; ++i) {
        if (memcmp(function + i, pattern, sizeof(pattern)) != 0) continue;
        if (found) return nullptr;
        found = function + i;
    }
    if (!found) return nullptr;

    int32_t distance = 0;
    memcpy(&distance, found + 5, 4);
    const uint8_t* target = found + 9 + distance;
    const uint64_t base = (uint64_t)GetModuleHandleW(nullptr);
    if ((uint64_t)target <= base) return nullptr;
    const unsigned int rva = (unsigned int)((uint64_t)target - base);
    unsigned int begin = 0, end = 0;
    if (!FunctionContaining(rva, &begin, &end) || begin != rva) return nullptr;
    return (void*)target;
}

static int archiveProblem(const wchar_t* path, char* reason, size_t room) {
    reason[0] = 0;
    ArchiveReader reader;
    const int opened = openArchive(path, &reader, reason, room);
    const int wrapped = reader.wrapped.kind == LOADER_SOURCE_WRAPPED;
    const PsarArchive archive = reader.archive;
    closeArchive(&reader);
    if (inPartOne() && wrapped) {
        formatInto(reason, room, "it was made for Part II: it begins DSAR, and "
                   "Part I reads PSAR archives only");
        return 1;
    }
    if (!opened) return 1;
    if (strcmp(archive.compression, "zlib") != 0
        && strcmp(archive.compression, "oodl") != 0) {
        int printable = 1;
        for (int i = 0; i < 4; ++i)
            if (archive.compression[i] < 0x20 || archive.compression[i] > 0x7E)
                printable = 0;
        if (printable)
            formatInto(reason, room, "it is compressed with \"%s\", and the "
                       "games read zlib and oodl only", archive.compression);
        else
            formatInto(reason, room, "its compression is not one the games "
                       "read (zlib or oodl)");
        return 1;
    }
    if (inPartOne() && archive.blockSize > 65536) {
        formatInto(reason, room, "its blocks are %u bytes, and Part I reads "
                   "blocks of up to 65536", archive.blockSize);
        return 1;
    }
    return 0;
}

static int isArchiveName(const wchar_t* name, size_t length) {
    static const wchar_t extension[] = L".psarc";
    const size_t extensionLength = sizeof(extension) / sizeof(wchar_t) - 1;
    return length >= extensionLength
        && wcscmp(name + length - extensionLength, extension) == 0
        && wcscmp(name, L"modloader-merge.psarc") != 0;
}

static void addArchive(const wchar_t* path) {
    char* text = utf8Copy(path);
    if (!text) {
        writeLog("ARCHIVES an archive in Mods is not mounted: its path could "
                 "not be put in UTF-8");
        return;
    }
    for (char* at = text; *at; ++at)
        if (*at == '\\') *at = '/';
    const size_t bytes = strlen(text);
    if (inPartOne() && bytes >= fiosPathMost) {
        writeLog("ARCHIVES %s is not mounted: its path is %zu bytes long, and "
                 "FIOS2 takes paths of up to %zu bytes", text, bytes,
                 fiosPathMost - 1);
        free(text);
        return;
    }
    if (!inPartOne() && wcslen(path) > partTwoPathMost) {
        writeLog("ARCHIVES %s is not mounted: its path is %zu characters long, "
                 "and Part II takes paths of up to %zu", text, wcslen(path),
                 partTwoPathMost);
        free(text);
        return;
    }
    if (global_archiveCount == global_archiveRoom) {
        const int room = global_archiveRoom ? global_archiveRoom * 2 : 64;
        ModsArchive* more = (ModsArchive*)realloc(global_archives,
                                                  sizeof(ModsArchive)
                                                      * (size_t)room);
        if (!more) {
            writeLog("ARCHIVES %s is not mounted: no memory was left to list "
                     "it", text);
            free(text);
            return;
        }
        global_archives = more;
        global_archiveRoom = room;
    }
    wchar_t* pathCopy = _wcsdup(path);
    if (!pathCopy) {
        writeLog("ARCHIVES %s is not mounted: no memory was left to list it",
                 text);
        free(text);
        return;
    }
    ModsArchive* archive = &global_archives[global_archiveCount];
    memset(archive, 0, sizeof(*archive));
    archive->path = pathCopy;
    archive->gamePath = text;
    const char* slash = strrchr(text, '/');
    archive->name = slash ? slash + 1 : text;
    archive->foundAt = global_archiveCount;
    archive->listedAt = INT32_MAX;
    ++global_archiveCount;
}


static int searchForArchives(wchar_t* path, size_t length, size_t room,
                             int depth, const wchar_t* wanted,
                             int insideDisabled, wchar_t* found,
                             size_t foundRoom,
                             void (*foundArchive)(const wchar_t*)) {
    if (length + 3 > room) {
        if (!wanted) {
            char* folder = utf8Copy(path);
            writeLog("ARCHIVES the folder %s is not searched for archives: the "
                     "path of anything in it is too long", folder ? folder
                     : "(path not readable)");
            free(folder);
        }
        return 0;
    }
    path[length] = L'\\';
    path[length + 1] = L'*';
    path[length + 2] = 0;
    WIN32_FIND_DATAW entry;
    const HANDLE search = FindFirstFileExW(path, FindExInfoBasic, &entry,
                                           FindExSearchNameMatch, nullptr, 0);
    path[length] = 0;
    if (search == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND && !wanted) {
            char* folder = utf8Copy(path);
            writeLog("ARCHIVES the folder %s could not be searched for archives "
                     "(Windows error %lu)", folder ? folder : "(path not "
                     "readable)", error);
            free(folder);
        }
        return 0;
    }
    int met = 0;
    do {
        const wchar_t* name = entry.cFileName;
        if (wcscmp(name, L".") == 0 || wcscmp(name, L"..") == 0) continue;
        const int isFolder = (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        const size_t nameLength = wcslen(name);
        int disabledFolder = 0;
        if (isFolder) {
            if (!depth && _wcsicmp(name, looseFilesName) == 0) continue;
            disabledFolder = wcscmp(name, L"disabled") == 0;
            if (disabledFolder && !wanted) continue;
            if ((entry.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
                && entry.dwReserved0 == IO_REPARSE_TAG_SYMLINK)
                continue;
        } else if (wanted) {
            if (!insideDisabled || wcscmp(name, wanted) != 0) continue;
        } else if (!isArchiveName(name, nameLength)) {
            continue;
        }
        if (length + 1 + nameLength >= room) {
            if (!wanted) {
                char* folder = utf8Copy(path);
                char* leaf = utf8Copy(name);
                writeLog("ARCHIVES %s\\%s is passed over: its path is too long",
                         folder ? folder : "", leaf ? leaf : "");
                free(folder);
                free(leaf);
            }
            continue;
        }
        path[length] = L'\\';
        memcpy(path + length + 1, name, (nameLength + 1) * sizeof(wchar_t));
        if (!isFolder) {
            if (wanted) {
                wcsncpy_s(found, foundRoom, path, _TRUNCATE);
                met = 1;
            } else {
                foundArchive(path);
            }
        } else if (depth < archiveSearchDepthMost) {
            met = searchForArchives(path, length + 1 + nameLength, room,
                                    depth + 1, wanted,
                                    insideDisabled || disabledFolder, found,
                                    foundRoom, foundArchive);
        } else if (!wanted) {
            char* folder = utf8Copy(path);
            writeLog("ARCHIVES the folder %s is not searched for archives: it "
                     "lies more than %d folders below Mods", folder ? folder
                     : "(path not readable)", archiveSearchDepthMost);
            free(folder);
        }
        path[length] = 0;
    } while (!met && FindNextFileW(search, &entry));
    FindClose(search);
    return met;
}

static int namesAtCommas(char* text, NameList* list) {
    memset(list, 0, sizeof(*list));
    int pieces = 1;
    for (char* at = text; *at; ++at)
        if (*at == ',') ++pieces;
    char** names = (char**)malloc(sizeof(char*) * (size_t)pieces);
    if (!names) {
        free(text);
        return 0;
    }
    int count = 0;
    char* at = text;
    for (;;) {
        char* first = at;
        while (*at && *at != ',') ++at;
        const int more = *at == ',';
        char* last = at;
        while (first < last && (*first == ' ' || *first == '\t')) ++first;
        while (last > first && (last[-1] == ' ' || last[-1] == '\t')) --last;
        *last = 0;
        if (first < last) names[count++] = first;
        if (!more) break;
        ++at;
    }
    list->text = text;
    list->names = names;
    list->count = count;
    return 1;
}

static void fileTimeText(const FILETIME* made, char* out, size_t room) {
    out[0] = 0;
    ULARGE_INTEGER utc;
    utc.LowPart = made->dwLowDateTime;
    utc.HighPart = made->dwHighDateTime;
    if (!utc.QuadPart) return;
    SYSTEMTIME utcParts, localParts;
    FILETIME whole, local;
    ULARGE_INTEGER wholeNumber, localNumber;
    wholeNumber.QuadPart = utc.QuadPart - utc.QuadPart % 10000000ull;
    whole.dwLowDateTime = wholeNumber.LowPart;
    whole.dwHighDateTime = wholeNumber.HighPart;
    if (!FileTimeToSystemTime(&whole, &utcParts)
        || !SystemTimeToTzSpecificLocalTime(nullptr, &utcParts, &localParts)
        || !SystemTimeToFileTime(&localParts, &local))
        return;
    localNumber.LowPart = local.dwLowDateTime;
    localNumber.HighPart = local.dwHighDateTime;
    const long long minutes = ((long long)localNumber.QuadPart
                               - (long long)wholeNumber.QuadPart) / 600000000ll;
    const long long distance = minutes < 0 ? -minutes : minutes;
    formatInto(out, room,
               "%04u-%02u-%02u %02u:%02u:%02u.%07llu (UTC%c%02lld:%02lld)",
               localParts.wYear, localParts.wMonth, localParts.wDay,
               localParts.wHour, localParts.wMinute, localParts.wSecond,
               (unsigned long long)(utc.QuadPart % 10000000ull),
               minutes < 0 ? '-' : '+', distance / 60, distance % 60);
}

static void modLoaderIniShown(char* out, size_t room) {
    if (!WideCharToMultiByte(CP_UTF8, 0, global_modLoaderIniPath, -1, out,
                             (int)room, nullptr, nullptr))
        formatInto(out, room, "%s", "modloader.ini");
}

static void readMountOrder(const wchar_t* path, NameList* order) {
    memset(order, 0, sizeof(*order));
    char shown[MAX_PATH * 3];
    modLoaderIniShown(shown, sizeof(shown));
    DWORD room = 64u * 1024u;
    wchar_t* text = nullptr;
    for (;;) {
        wchar_t* more = (wchar_t*)realloc(text, sizeof(wchar_t) * room);
        if (!more) {
            free(text);
            writeLog("ARCHIVES MountOrder in %s could not be read: no memory "
                     "was left", shown);
            return;
        }
        text = more;
        const DWORD got = GetPrivateProfileStringW(L"ModLoader", L"MountOrder",
                                                   L"", text, room, path);
        if (got + 2 < room) break;
        if (sizeof(wchar_t) * room >= archiveReadMostBytes) {
            free(text);
            writeLog("ARCHIVES MountOrder in %s is longer than %lu bytes, so it "
                     "was not read", shown, (unsigned long)archiveReadMostBytes);
            return;
        }
        room *= 2;
    }
    char* names = utf8Copy(text);
    free(text);
    if (names) namesAtCommas(names, order);
}

static int sameOrder(const NameList* a, const NameList* b) {
    if (a->count != b->count) return 0;
    for (int i = 0; i < a->count; ++i)
        if (strcmp(a->names[i], b->names[i]) != 0) return 0;
    return 1;
}



#define LOADER_ORDER_CHECK_MS 2000

static char* joinOrder(const NameList* order, const char* separator,
                       int trailing) {
    const size_t separatorLength = strlen(separator);
    size_t length = 1;
    for (int i = 0; i < order->count; ++i)
        length += strlen(order->names[i]) + separatorLength;
    char* out = (char*)malloc(length);
    if (!out) return nullptr;
    size_t used = 0;
    for (int i = 0; i < order->count; ++i) {
        const size_t name = strlen(order->names[i]);
        memcpy(out + used, order->names[i], name);
        used += name;
        if (trailing || i + 1 < order->count) {
            memcpy(out + used, separator, separatorLength);
            used += separatorLength;
        }
    }
    out[used] = 0;
    return out;
}

static int writeMountOrder(const NameList* order) {
    char* joined = joinOrder(order, ",", 1);
    wchar_t* wide = nullptr;
    if (joined) {
        const int need = MultiByteToWideChar(CP_UTF8, 0, joined, -1, nullptr, 0);
        if (need > 0) wide = (wchar_t*)malloc(sizeof(wchar_t) * (size_t)need);
        if (wide && !MultiByteToWideChar(CP_UTF8, 0, joined, -1, wide, need)) {
            free(wide);
            wide = nullptr;
        }
    }
    free(joined);
    const BOOL wrote = wide && WritePrivateProfileStringW(
                                   L"ModLoader", L"MountOrder", wide,
                                   global_modLoaderIniPath);
    const DWORD error = wide ? GetLastError() : ERROR_NOT_ENOUGH_MEMORY;
    free(wide);
    if (wrote) return 1;
    char* path = utf8Copy(global_modLoaderIniPath);
    writeLog("ARCHIVES the archive order could not be written to MountOrder in "
             "%s (Windows error %lu), so it and loadorder.txt differ",
             path ? path : "modloader.ini", error);
    free(path);
    return 0;
}

static void fileTimes(const wchar_t* path, FILETIME* made, FILETIME* written);

static int writeLoadOrderArchives(const NameList* order,
                                  const NameList* matchedOrder) {
    FILETIME iniMade, iniWritten;
    fileTimes(global_modLoaderIniPath, &iniMade, &iniWritten);
    char madeText[64];
    fileTimeText(&iniMade, madeText, sizeof(madeText));
    DWORD oldLength = 0, error = ERROR_SUCCESS;
    char* old = readLoadOrderText(&oldLength, &error);
    if (!old && error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) {
        writeLog("ARCHIVES the archive order could not be written to %s: it "
                 "could not be read (Windows error %lu), so it and MountOrder "
                 "in modloader.ini differ", global_loadorderPath, error);
        return 0;
    }
    DWORD defaultLength = 0;
    defaultLoadOrderText(&defaultLength);
    char* joined = joinOrder(matchedOrder, ",", 0);
    size_t room = (size_t)oldLength + defaultLength + sizeof(matchedLine)
                + sizeof(matchedMadeLine) + sizeof(madeText) + 16;
    for (int i = 0; i < order->count; ++i) room += strlen(order->names[i]) + 2;
    room += joined ? strlen(joined) : 0;
    char* text = joined ? (char*)malloc(room) : nullptr;
    if (!text) {
        free(old);
        free(joined);
        writeLog("ARCHIVES the archive order could not be written to %s: no "
                 "memory was left", global_loadorderPath);
        return 0;
    }

    const char* end = old ? old + oldLength : nullptr;
    const char* at = old;
    size_t used = beginLoadOrderText(text, &at, end);
    int next = 0, ended = 1;
    LoadOrderLine line;
    while (nextLoadOrderLine(&at, end, &line)) {
        if (line.kind == loadOrderMatched || line.kind == loadOrderMatchedMade)
            continue;
        if (line.kind == loadOrderEntry && entryIsArchive(line.first, line.last)) {
            if (next >= order->count) continue;
            const size_t name = strlen(order->names[next]);
            memcpy(text + used, order->names[next++], name);
            used += name;
            text[used++] = '\r';
            text[used++] = '\n';
            ended = 1;
            continue;
        }
        memcpy(text + used, line.start, (size_t)(line.end - line.start));
        used += (size_t)(line.end - line.start);
        ended = line.ended;
    }
    if (!ended) {
        text[used++] = '\r';
        text[used++] = '\n';
    }
    for (; next < order->count; ++next) {
        const size_t name = strlen(order->names[next]);
        memcpy(text + used, order->names[next], name);
        used += name;
        text[used++] = '\r';
        text[used++] = '\n';
    }
    const int wrote = _snprintf_s(text + used, room - used, _TRUNCATE,
                                  "%s %s\r\n", matchedLine, joined);
    if (wrote > 0) used += (size_t)wrote;
    if (madeText[0]) {
        const int madeWrote = _snprintf_s(text + used, room - used, _TRUNCATE,
                                          "%s %s\r\n", matchedMadeLine,
                                          madeText);
        if (madeWrote > 0) used += (size_t)madeWrote;
    }
    free(old);
    free(joined);
    error = writeLoadOrderText(text, used);
    free(text);
    if (error == ERROR_SUCCESS) return 1;
    writeLog("ARCHIVES the archive order could not be written to %s (Windows "
             "error %lu), so it and MountOrder in modloader.ini differ",
             global_loadorderPath, error);
    return 0;
}

static void fileTimes(const wchar_t* path, FILETIME* made, FILETIME* written) {
    WIN32_FILE_ATTRIBUTE_DATA about;
    memset(made, 0, sizeof(*made));
    memset(written, 0, sizeof(*written));
    if (!GetFileAttributesExW(path, GetFileExInfoStandard, &about)) return;
    *made = about.ftCreationTime;
    *written = about.ftLastWriteTime;
}

static void loadOrderTimes(FILETIME* made, FILETIME* written) {
    wchar_t path[MAX_PATH];
    path[0] = 0;
    if (!MultiByteToWideChar(CP_ACP, 0, global_loadorderPath, -1, path,
                             MAX_PATH))
        path[0] = 0;
    fileTimes(path, made, written);
}

static int archiveInstalled(wchar_t* path, size_t length, size_t room, int depth,
                            const wchar_t* wanted) {
    if (length + 3 > room) return 0;
    path[length] = L'\\';
    path[length + 1] = L'*';
    path[length + 2] = 0;
    WIN32_FIND_DATAW entry;
    const HANDLE search = FindFirstFileExW(path, FindExInfoBasic, &entry,
                                           FindExSearchNameMatch, nullptr, 0);
    path[length] = 0;
    if (search == INVALID_HANDLE_VALUE) return 0;
    int found = 0;
    do {
        const wchar_t* name = entry.cFileName;
        if (wcscmp(name, L".") == 0 || wcscmp(name, L"..") == 0) continue;
        const size_t nameLength = wcslen(name);
        if (length + 1 + nameLength >= room) continue;
        if (!(entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
            found = wcscmp(name, wanted) == 0 && isArchiveName(name, nameLength);
            continue;
        }
        if ((!depth && _wcsicmp(name, looseFilesName) == 0)
            || wcscmp(name, L"disabled") == 0 || depth >= archiveSearchDepthMost
            || ((entry.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
                && entry.dwReserved0 == IO_REPARSE_TAG_SYMLINK))
            continue;
        path[length] = L'\\';
        memcpy(path + length + 1, name, (nameLength + 1) * sizeof(wchar_t));
        found = archiveInstalled(path, length + 1 + nameLength, room, depth + 1, wanted);
        path[length] = 0;
    } while (!found && FindNextFileW(search, &entry));
    FindClose(search);
    return found;
}

static int keepInstalledArchives(const NameList* listed, NameList* installed) {
    memset(installed, 0, sizeof(*installed));
    const size_t length = wcslen(global_modsFolderWide);
    if (!listed->count || !length || length >= fiosPathMost) return 0;
    installed->names = (char**)malloc(sizeof(char*) * (size_t)listed->count);
    if (!installed->names) {
        writeLog("ARCHIVES the archives loadorder.txt names could not be checked against "
                 "those installed in Mods: no memory was left, so MountOrder may name "
                 "archives that are not installed");
        return 0;
    }
    for (int i = 0; i < listed->count; ++i) {
        wchar_t wanted[MAX_PATH];
        wchar_t path[fiosPathMost + 1];
        memcpy(path, global_modsFolderWide, (length + 1) * sizeof(wchar_t));
        if (!MultiByteToWideChar(CP_UTF8, 0, listed->names[i], -1, wanted, MAX_PATH)
            || archiveInstalled(path, length, fiosPathMost + 1, 0, wanted))
            installed->names[installed->count++] = listed->names[i];
    }
    return 1;
}

static int orderNames(const NameList* list, const char* name) {
    for (int i = 0; i < list->count; ++i)
        if (strcmp(list->names[i], name) == 0) return 1;
    return 0;
}

static int mergeMountedOrder(const NameList* listed, const NameList* installed,
                             const NameList* mounted, NameList* merged) {
    memset(merged, 0, sizeof(*merged));
    merged->names = (char**)malloc(sizeof(char*)
                                   * ((size_t)listed->count + (size_t)mounted->count + 1));
    if (!merged->names) return 0;
    int next = 0;
    for (int i = 0; i < listed->count; ++i) {
        char* name = listed->names[i];
        if (orderNames(installed, name)) {
            if (next < mounted->count) merged->names[merged->count++] = mounted->names[next++];
        } else if (!orderNames(mounted, name)) {
            merged->names[merged->count++] = name;
        }
    }
    for (; next < mounted->count; ++next)
        merged->names[merged->count++] = mounted->names[next];
    return 1;
}

static void syncArchiveOrders() {
    if (!global_modLoaderIniPath[0] || !global_orderLockReady) return;
    EnterCriticalSection(&global_orderLock);
    NameList listed, matched, mounted, installed;
    int hasMatched = 0;
    char matchedMade[64];
    if (!readLoadOrder(&listed, 1, &matched, &hasMatched, matchedMade,
                       sizeof(matchedMade), "it and MountOrder in "
                       "modloader.ini were not matched")) {
        freeNameList(&matched);
        LeaveCriticalSection(&global_orderLock);
        return;
    }
    const NameList* wanted = keepInstalledArchives(&listed, &installed) ? &installed : &listed;
    readMountOrder(global_modLoaderIniPath, &mounted);
    FILETIME listedMade, listedWritten, mountedMade, mountedWritten;
    loadOrderTimes(&listedMade, &listedWritten);
    fileTimes(global_modLoaderIniPath, &mountedMade, &mountedWritten);
    char madeNow[64];
    fileTimeText(&mountedMade, madeNow, sizeof(madeNow));
    const int madeSince = hasMatched && matchedMade[0]
                       && strcmp(matchedMade, madeNow) != 0;
    int copy = 0;
    if (!sameOrder(wanted, &mounted)) {
        if (!mounted.count || madeSince) copy = 1;
        else if (hasMatched && sameOrder(wanted, &matched)) copy = 2;
        else if (hasMatched && sameOrder(&mounted, &matched)) copy = 1;
        else if (hasMatched)
            copy = CompareFileTime(&listedWritten, &mountedWritten) > 0 ? 1 : 2;
        else if (!wanted->count) copy = 2;
        else copy = CompareFileTime(&listedMade, &mountedMade) < 0 ? 1 : 2;
    } else if (wanted->count && (!hasMatched || !sameOrder(wanted, &matched)
                                 || strcmp(matchedMade, madeNow) != 0)) {
        copy = 3;
    }
    NameList merged;
    memset(&merged, 0, sizeof(merged));
    char shown[MAX_PATH * 3];
    modLoaderIniShown(shown, sizeof(shown));
    if (copy == 2 && !mergeMountedOrder(&listed, wanted, &mounted, &merged)) {
        writeLog("ARCHIVES MountOrder in %s could not be copied into loadorder.txt: no "
                 "memory was left, so it and loadorder.txt differ", shown);
        copy = 0;
    }
#if LOADER_ARCHIVE_BETA_LINES
    char leftOut[96];
    leftOut[0] = 0;
    if (listed.count > wanted->count)
        formatInto(leftOut, sizeof(leftOut), "; %d archive(s) it names are not "
                   "installed and were left out", listed.count - wanted->count);
#endif
    if (copy == 1 && writeMountOrder(wanted)) {
        writeLoadOrderArchives(&listed, wanted);
#if LOADER_ARCHIVE_BETA_LINES
        writeLog("ARCHIVES loadorder.txt's %d archive(s) copied into "
                 "MountOrder in %s%s%s", wanted->count, shown,
                 !mounted.count ? " (MountOrder named no archive)"
                 : madeSince ? " (modloader.ini was made after they last "
                               "matched)"
                 : "", leftOut);
#endif
    } else if (copy == 2 && writeLoadOrderArchives(&merged, &mounted)) {
#if LOADER_ARCHIVE_BETA_LINES
        writeLog("ARCHIVES MountOrder in %s, naming %d archive(s), copied into "
                 "loadorder.txt", shown, mounted.count);
#endif
    } else if (copy == 3) {
        writeLoadOrderArchives(&listed, wanted);
    }
    freeNameList(&merged);
    freeNameList(&installed);
    freeNameList(&listed);
    freeNameList(&matched);
    freeNameList(&mounted);
    LeaveCriticalSection(&global_orderLock);
}

static DWORD WINAPI watchArchiveOrders(LPVOID) {
    FILETIME made, listed, mounted;
    loadOrderTimes(&made, &listed);
    fileTimes(global_modLoaderIniPath, &made, &mounted);
    for (;;) {
        Sleep(LOADER_ORDER_CHECK_MS);
        FILETIME listedNow, mountedNow;
        loadOrderTimes(&made, &listedNow);
        fileTimes(global_modLoaderIniPath, &made, &mountedNow);
        if (CompareFileTime(&listedNow, &listed) == 0
            && CompareFileTime(&mountedNow, &mounted) == 0)
            continue;
        syncArchiveOrders();
        loadOrderTimes(&made, &listed);
        fileTimes(global_modLoaderIniPath, &made, &mounted);
    }
}

static int archiveKindRank(const ModsArchive* archive) {
    return archive->isSharedEdits ? 2 : archive->isPacked ? 1 : 0;
}

static int compareArchives(const void* pa, const void* pb) {
    const ModsArchive* a = (const ModsArchive*)pa;
    const ModsArchive* b = (const ModsArchive*)pb;
    if (a->listedAt != b->listedAt) return a->listedAt < b->listedAt ? -1 : 1;
    if (a->listedAt == INT32_MAX) {
        const int aRank = archiveKindRank(a);
        const int bRank = archiveKindRank(b);
        if (aRank != bRank) return aRank < bRank ? -1 : 1;
        if (a->isPacked) {
            const int byFolder = compareUtf8Names(&a->looseName, &b->looseName);
            if (byFolder) return byFolder;
            return a->foundAt < b->foundAt ? -1 : a->foundAt > b->foundAt ? 1 : 0;
        }
        const wchar_t* aSlash = wcsrchr(a->path, L'\\');
        const wchar_t* bSlash = wcsrchr(b->path, L'\\');
        const int byName = compareFileNames(aSlash ? aSlash + 1 : a->path,
                                            bSlash ? bSlash + 1 : b->path);
        if (byName) return byName;
    }
    return a->foundAt < b->foundAt ? -1 : a->foundAt > b->foundAt ? 1 : 0;
}

static void waitForPacking();
static void addPackedArchives();
static void addLooseFileLines();
static void writeHeldArchiveLines(int ndModLoaderRuns);
static void writeHeldArchiveLinesWhenPacked();

static BOOL CALLBACK collectArchives(PINIT_ONCE, PVOID, PVOID*) {
    waitForPacking();
    LOADER_GUARD_TRY {
        wchar_t path[fiosPathMost + 1];
        const size_t length = wcslen(global_modsFolderWide);
        if (length && length < fiosPathMost) {
            memcpy(path, global_modsFolderWide, (length + 1) * sizeof(wchar_t));
            searchForArchives(path, length, fiosPathMost + 1, 0, nullptr, 0,
                              nullptr, 0, addArchive);
        }
        addPackedArchives();
        NameList order;
        readLoadOrder(&order, 0, nullptr, nullptr, nullptr, 0, "the archives "
                      "in Mods are mounted in alphabetical order");
        for (int line = 0; line < order.count; ++line)
            if (entryIsArchive(order.names[line],
                               order.names[line] + strlen(order.names[line])))
                ++global_archivesListed;
        for (int i = 0; i < global_archiveCount; ++i) {
            ModsArchive* archive = &global_archives[i];
            if (archive->isSharedEdits) continue;
            if (archive->isPacked) {
                archive->listedAt = placeInLoadOrder(&order, archive->looseName, 0);
                continue;
            }
            for (int line = 0; line < order.count; ++line)
                if (strcmp(order.names[line], archive->name) == 0) {
                    archive->listedAt = line;
                    break;
                }
        }
        freeNameList(&order);
        if (global_archiveCount > 1)
            qsort(global_archives, (size_t)global_archiveCount,
                  sizeof(ModsArchive), compareArchives);
        for (int i = 0; i < global_archiveCount; ++i) {
            char reason[512];
            if (archiveProblem(global_archives[i].path, reason, sizeof(reason)))
                global_archives[i].problem = _strdup(reason[0] ? reason
                                                     : "it cannot be read");
        }
    } LOADER_GUARD_EXCEPT {
        writeLog("ARCHIVES the search of Mods for archives stopped at a fault "
                 "(see the ERROR report), so the archives after the last one "
                 "found are not mounted");
    }
    return TRUE;
}

static void prepareArchives() {
    InitOnceExecuteOnce(&global_archivesOnce, collectArchives, nullptr, nullptr);
}

static int mountModsArchive(ModsArchive* archive) {
    if (archive->problem) {
        writeLog("ARCHIVES %s is not mounted: %s", archive->gamePath,
                 archive->problem);
        return 0;
    }
    FiosOperationAttributes attributes;
    memset(&attributes, 0, sizeof(attributes));
    FiosOpenParameters parameters;
    memset(&parameters, 0, sizeof(parameters));
    parameters.openFlags = fiosOpenRead;
    attributes.tag = fiosMountSizeTag;
    const int64_t size = global_fiosMountSize(&attributes, archive->gamePath,
                                              &parameters);
    char errorName[64];
    if (size <= 0) {
        if (size == 0) {
            writeLog("ARCHIVES %s is not mounted: FIOS2 answered that it needs "
                     "no memory", archive->gamePath);
        } else {
            fiosErrorName((int32_t)size, errorName, sizeof(errorName));
            writeLog("ARCHIVES %s is not mounted: FIOS2 could not tell the "
                     "memory it needs (%s)", archive->gamePath, errorName);
        }
        return 0;
    }

    void* memory = VirtualAlloc(nullptr, (SIZE_T)size, MEM_RESERVE | MEM_COMMIT,
                                PAGE_READWRITE);
    if (!memory) {
        writeLog("ARCHIVES %s is not mounted: Windows could not give it %lld "
                 "bytes of memory (Windows error %lu)", archive->gamePath,
                 (long long)size, GetLastError());
        return 0;
    }

    FiosBuffer buffer = { memory, (uint64_t)size };
    memset(&parameters, 0, sizeof(parameters));
    parameters.openFlags = fiosOpenRead;
    attributes.tag = fiosMountTag;
    int32_t handle = 0;
    const int32_t result = global_fiosMount(&attributes, &handle,
                                            archive->gamePath,
                                            global_dataFolder, &buffer,
                                            &parameters, modsArchiveOrder);
    if (result != 0) {
        VirtualFree(memory, 0, MEM_RELEASE);
        fiosErrorName(result, errorName, sizeof(errorName));
        writeLog("ARCHIVES %s is not mounted: FIOS2 refused it (%s)",
                 archive->gamePath, errorName);
        return 0;
    }
    archive->handle = handle;
    archive->memory = memory;
    archive->memorySize = (uint64_t)size;
#if LOADER_ARCHIVE_BETA_LINES
    writeLog("ARCHIVES %s mounted, with %lld bytes of memory",
             archive->gamePath, (long long)size);
#endif
    return 1;
}

static int readDwordGuarded(uint64_t address, uint32_t* value) {
    if (address < LOADER_SMALLEST_POINTER) return 0;
    int ok = 0;
    LOADER_GUARD_TRY { *value = *(const uint32_t*)address; ok = 1; }
    LOADER_GUARD_EXCEPT { ok = 0; }
    return ok;
}

static int addModsArchive(ModsArchive* archive) {
    if (archive->problem) {
        writeLog("ARCHIVES %s is not mounted: %s", archive->gamePath,
                 archive->problem);
        return 0;
    }
    uint32_t held = 0, room = 0;
    const uint64_t system = (uint64_t)global_archiveSystem;
    if (!readDwordGuarded(system, &held) || !readDwordGuarded(system + 4, &room)
        || room < gameArchiveRoomLeast || room > gameArchiveRoomMost
        || held > room) {
        writeLog("ARCHIVES %s and the archives after it are not mounted: the "
                 "game's archive list could not be read", archive->gamePath);
        return -1;
    }
    if (held + gameArchiveRoomKept >= room) {
        writeLog("ARCHIVES %s and the archives after it are not mounted: the "
                 "game's archive list holds %u of its %u places, and %u are "
                 "kept for the game's own archives", archive->gamePath, held,
                 room, gameArchiveRoomKept);
        return -1;
    }
    const uint64_t id = global_archiveAdd(global_archiveSystem, archive->gamePath,
                                          global_dataFolder, modsPriorityGroup);
    if (!id) {
        writeLog("ARCHIVES %s is not mounted: the game's ArchiveSystem::Add "
                 "did not add it", archive->gamePath);
        return 0;
    }
    archive->added = id;
#if LOADER_ARCHIVE_BETA_LINES
    writeLog("ARCHIVES %s mounted, as archive %llu", archive->gamePath,
             (unsigned long long)id);
#endif
    return 1;
}




static const wchar_t movieFolderName[] = L"movie1";

static const size_t fiosOverlayPathMost = 292;

static const uint8_t fiosOverlayTranslucent = 1;

static const uint8_t movieOverlayOrder = 0;


struct FiosOverlay {
    uint8_t  type;
    uint8_t  order;
    uint16_t prefixLength;
    uint16_t replacementLength;
    uint16_t reserved;
    int32_t  processId;
    int32_t  id;
    char     prefix[fiosOverlayPathMost];
    char     replacement[fiosOverlayPathMost];
};
static_assert(sizeof(FiosOverlay) == 600, "SceFiosOverlay");
static_assert(offsetof(FiosOverlay, prefix) == 0x10, "SceFiosOverlay prefix");
static_assert(offsetof(FiosOverlay, replacement) == 0x134,
              "SceFiosOverlay replacement");

typedef int32_t (*FiosOverlayAddFunction)(const FiosOverlay* overlay,
                                          int32_t* id);

static const char fiosOverlayAddPattern[] =
    "4C 8B DC 57 48 81 EC D0 02 00 00 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 84 "
    "24 B0 02 00 00 F6 05 ?? ?? ?? ?? 01 48 8B FA 49 89 5B 18 48 8B D9 0F 84 "
    "?? ?? ?? ??";

static const char fiosOverlayAddPatternPartOne[] =
    "4C 8B DC 49 89 5B 18 49 89 73 20 57 48 81 EC C0 02 00 00 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 "
    "89 84 24 B0 02 00 00 F6 05 ?? ?? ?? ?? 01 48 8B FA 48 8B D9 74 7A 49 8D 4B D8 E8 ?? ?? ?? "
    "?? E8 ?? ?? ?? ?? 48 63 F0 65 48 8B 04 25 58 00 00 00 B9 84 00 00 00 48 8B 00 80 3C 01 00 "
    "75 05 E8 ?? ?? ?? ?? 65 48 8B 04 25 58 00 00 00 4C 8D 05 ?? ?? ?? ?? B9 88 00 00 00 48 8D "
    "94 24 A0 02 00 00 4C 8B 08 48 8D 05 ?? ?? ?? ?? 48 89 44 24 30 48 8D 05 ?? ?? ?? ?? 48 89 "
    "44 24 28 48 89 74 24 20 4D 8B 0C 09 48 8D 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8D 54 24 40 48 "
    "8B CB E8 ?? ?? ?? ?? 85 C0 75 18 4C 8B C7 48 8D 54 24 40 E8 ?? ?? ?? ?? 85 C0 75 07 F0 FF "
    "05";

static const char archiveUpdatePattern[] =
    "E8 ?? ?? ?? ?? 48 8B 05 ?? ?? ?? ?? 33 DB 48 85 C0 74 ?? 48 39 58 30 0F 8F ?? ?? ?? ?? 48 "
    "8D 4D 00 48 89 45 00 E8 ?? ?? ?? ?? 48 89 1D ?? ?? ?? ??";
static const uint32_t archiveUpdateJobsDistanceAt = 8;
static const uint32_t archiveUpdateStepsAt = 0x99;
static const uint32_t archiveUpdateCountAt = 0x30;
static const uint8_t  archiveUpdateStepsOpening[] = { 0x48, 0x8B, 0x0D };
static const uint8_t  archiveUpdateStepsUse[] = { 0x4C, 0x63, 0x41, 0x30, 0x41, 0x83, 0xF8, 0x07 };

static const char movieCollectionInitialisePattern[] =
    "40 53 48 81 EC 30 02 00 00 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 84 24 20 "
    "02 00 00 33 C0 48 8B D9 48 89 81 40 C4 00 00 33 D2 33 C9 E8 ?? ?? ?? ?? "
    "48 8D 15 ?? ?? ?? ?? 48 8D 4C 24 20 4C 8D 80 48 19 00 00 E8 ?? ?? ?? ?? "
    "4C 8D 05 ?? ?? ?? ?? 48 8B CB 48 8D 54 24 20 E8";
static const uint32_t movieGetterCallAt = 0x2B;
static const uint32_t movieDataFolderAt = 0x3F;
static const char movieCollectionInitialiseName[] = "MovieCollection init";

typedef uint8_t* (*GameTableFunction)(uint32_t index);


struct MovieFolder {
    char*    name;
    char*    path;
    wchar_t* wideName;
    int32_t  listedAt;
};

static MovieFolder* global_movieFolders = nullptr;
static int          global_movieFolderCount = 0;
static int          global_movieFolderRoom = 0;

static FiosOverlayAddFunction global_fiosOverlayAdd = nullptr;

static GameTableFunction global_gameTableEntry = nullptr;
static uint32_t          global_gameInfoDataFolderAt = 0;

static volatile LONG global_movieOverlaysBegun = 0;

static uint8_t* findPatternOnce(const char* pattern, int* matches) {
    uint8_t bytes[256];
    bool mask[256];
    *matches = 0;
    const int length = parsePattern(pattern, bytes, mask, 256);
    uint8_t* text = nullptr;
    size_t size = 0;
    if (length <= 0 || !mask[0] || !gameSection(".text", &text, &size)
        || size < (size_t)length)
        return nullptr;
    uint8_t* found = nullptr;
    int count = 0;
    LOADER_GUARD_TRY {
        uint8_t* const last = text + (size - (size_t)length);
        for (uint8_t* at = text; at <= last && count < 2; ++at) {
            at = (uint8_t*)memchr(at, bytes[0], (size_t)(last - at) + 1);
            if (!at) break;
            int compared = 1;
            while (compared < length
                   && (!mask[compared] || at[compared] == bytes[compared]))
                ++compared;
            if (compared < length) continue;
            ++count;
            found = at;
        }
    } LOADER_GUARD_EXCEPT {
        count = 0;
    }
    *matches = count;
    return count == 1 ? found : nullptr;
}

static int compareMovieFolders(const void* pa, const void* pb) {
    const MovieFolder* a = (const MovieFolder*)pa;
    const MovieFolder* b = (const MovieFolder*)pb;
    if (a->listedAt != b->listedAt) return a->listedAt < b->listedAt ? -1 : 1;
    return compareFileNames(a->wideName, b->wideName);
}

static int folderHoldsFile(wchar_t* path, size_t length, size_t room,
                           DWORD* error) {
    *error = 0;
    if (length + 3 > room) {
        *error = ERROR_FILENAME_EXCED_RANGE;
        return 0;
    }
    path[length] = L'\\';
    path[length + 1] = L'*';
    path[length + 2] = 0;
    WIN32_FIND_DATAW entry;
    const HANDLE search = FindFirstFileExW(path, FindExInfoBasic, &entry,
                                           FindExSearchNameMatch, nullptr, 0);
    path[length] = 0;
    if (search == INVALID_HANDLE_VALUE) {
        const DWORD failed = GetLastError();
        if (failed != ERROR_FILE_NOT_FOUND && failed != ERROR_PATH_NOT_FOUND)
            *error = failed;
        return 0;
    }
    int holds = 0;
    do {
        if (!(entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            && !isVortexMarker(entry.cFileName))
            holds = 1;
    } while (!holds && FindNextFileW(search, &entry));
    FindClose(search);
    return holds;
}

static void addMovieFolder(const wchar_t* wideName, const char* modName,
                           const wchar_t* path) {
    char* text = utf8Copy(path);
    if (!text) {
        writeLog("MOVIES the movie folder of %s is not served: its path could "
                 "not be put in UTF-8", modName);
        return;
    }
    for (char* at = text; *at; ++at)
        if (*at == '\\') *at = '/';
    char* nameCopy = _strdup(modName);
    wchar_t* wideCopy = _wcsdup(wideName);
    const int full = global_movieFolderCount == global_movieFolderRoom;
    if (nameCopy && wideCopy && full) {
        const int more = global_movieFolderRoom ? global_movieFolderRoom * 2
                                                : 16;
        MovieFolder* grown = (MovieFolder*)realloc(global_movieFolders,
                                                   sizeof(MovieFolder)
                                                       * (size_t)more);
        if (grown) {
            global_movieFolders = grown;
            global_movieFolderRoom = more;
        }
    }
    if (!nameCopy || !wideCopy
        || global_movieFolderCount == global_movieFolderRoom) {
        writeLog("MOVIES the movie folder of %s is not served: no memory was "
                 "left to list it", modName);
        free(text);
        free(nameCopy);
        free(wideCopy);
        return;
    }
    MovieFolder* folder = &global_movieFolders[global_movieFolderCount++];
    folder->name = nameCopy;
    folder->path = text;
    folder->wideName = wideCopy;
    folder->listedAt = INT32_MAX;
}

static void collectMovieFolders() {
    wchar_t path[MAX_PATH];
    const int looseMade = _snwprintf_s(path, MAX_PATH, _TRUNCATE, L"%s\\%s",
                                       global_modsFolderWide, looseFilesName);
    if (looseMade < 0 || (size_t)looseMade + 3 > MAX_PATH) return;
    const size_t looseLength = (size_t)looseMade;
    path[looseLength] = L'\\';
    path[looseLength + 1] = L'*';
    path[looseLength + 2] = 0;
    WIN32_FIND_DATAW entry;
    const HANDLE search = FindFirstFileExW(path, FindExInfoBasic, &entry,
                                           FindExSearchNameMatch, nullptr, 0);
    path[looseLength] = 0;
    if (search == INVALID_HANDLE_VALUE) {
        const DWORD failed = GetLastError();
        if (failed != ERROR_FILE_NOT_FOUND && failed != ERROR_PATH_NOT_FOUND) {
            char* folder = utf8Copy(path);
            writeLog("MOVIES no movie folder is served: the folder %s could "
                     "not be searched (Windows error %lu)", folder ? folder
                     : "Mods\\Loose Files", failed);
            free(folder);
        }
        return;
    }
    do {
        const wchar_t* name = entry.cFileName;
        if (!(entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        if (wcscmp(name, L".") == 0 || wcscmp(name, L"..") == 0
            || wideNamesMatch(name, sharedEditsName))
            continue;
        char* modName = utf8Copy(name);
        if (!modName) {
            writeLog("MOVIES a movie folder in Mods\\Loose Files is not "
                     "served: its mod's folder name could not be put in "
                     "UTF-8");
            continue;
        }
        const int movieMade = _snwprintf_s(path + looseLength,
                                           MAX_PATH - looseLength, _TRUNCATE,
                                           L"\\%s\\%s", name, movieFolderName);
        DWORD error = 0;
        if (movieMade < 0 || looseLength + (size_t)movieMade + 3 > MAX_PATH)
            writeLog("MOVIES the movie folder of %s is not served: its path is "
                     "too long for Windows", modName);
        else if (folderHoldsFile(path, looseLength + (size_t)movieMade,
                                 MAX_PATH, &error))
            addMovieFolder(name, modName, path);
        else if (error)
            writeLog("MOVIES the movie folder of %s is not served: it could "
                     "not be searched (Windows error %lu)", modName, error);
        path[looseLength] = 0;
        free(modName);
    } while (FindNextFileW(search, &entry));
    FindClose(search);
}

static void orderMovieFolders() {
    NameList list;
    const int read = readLoadOrder(&list, 0, nullptr, nullptr, nullptr, 0,
                                   "the movie folders are served in "
                                   "alphabetical order of their mods' names, "
                                   "and none is added to it");
    for (int i = 0; i < global_movieFolderCount; ++i)
        global_movieFolders[i].listedAt = placeInLoadOrder(
            &list, global_movieFolders[i].name, 0);
    freeNameList(&list);
    if (global_movieFolderCount > 1)
        qsort(global_movieFolders, (size_t)global_movieFolderCount,
              sizeof(MovieFolder), compareMovieFolders);
    if (!read || global_archiveHookPlaced) return;
    const char** missing = (const char**)malloc(
        sizeof(char*) * (size_t)global_movieFolderCount);
    int missingCount = 0;
    for (int i = 0; missing && i < global_movieFolderCount; ++i)
        if (global_movieFolders[i].listedAt == INT32_MAX)
            missing[missingCount++] = global_movieFolders[i].name;
    if (missing) addToLoadOrder(missing, missingCount, 0, "loose-file mod");
    else
        writeLog("LOAD ORDER the loose-file mods %s does not name were not "
                 "added to it: no memory was left", global_loadorderPath);
    free(missing);
}

static void addMovieOverlays(const char* dataFolder) {
    if (!global_movieFolderCount || !global_fiosOverlayAdd) return;
    char prefix[sizeof(global_dataFolder) + 16];
    if (!formatInto(prefix, sizeof(prefix), "%s/%ls", dataFolder,
                    movieFolderName)
        || strlen(prefix) >= fiosOverlayPathMost) {
        writeLog("MOVIES no movie folder in Mods\\Loose Files is served: the "
                 "game's movie folder, %s/%ls, is %zu bytes long, and FIOS2 "
                 "takes overlay paths of up to %zu bytes", dataFolder,
                 movieFolderName,
                 strlen(dataFolder) + 1 + wcslen(movieFolderName),
                 fiosOverlayPathMost - 1);
        return;
    }
    const size_t prefixLength = strlen(prefix);
    int served = 0;
    LOADER_GUARD_TRY {
        for (; served < global_movieFolderCount; ++served) {
            const MovieFolder* folder = &global_movieFolders[served];
            const size_t pathLength = strlen(folder->path);
            if (pathLength >= fiosOverlayPathMost) {
                writeLog("MOVIES the movie folder of %s is not served: its "
                         "path, %s, is %zu bytes long, and FIOS2 takes overlay "
                         "paths of up to %zu bytes", folder->name, folder->path,
                         pathLength, fiosOverlayPathMost - 1);
                continue;
            }
            FiosOverlay overlay;
            memset(&overlay, 0, sizeof(overlay));
            overlay.type = fiosOverlayTranslucent;
            overlay.order = movieOverlayOrder;
            memcpy(overlay.prefix, prefix, prefixLength + 1);
            memcpy(overlay.replacement, folder->path, pathLength + 1);
            int32_t id = 0;
            const int32_t result = global_fiosOverlayAdd(&overlay, &id);
            if (result != 0) {
                char errorName[64];
                fiosErrorName(result, errorName, sizeof(errorName));
                writeLog("MOVIES the movie folder of %s is not served: FIOS2 "
                         "refused its overlay (%s)", folder->name, errorName);
            }
        }
    } LOADER_GUARD_EXCEPT {
        writeLog("MOVIES the adding of the movie overlays stopped at a fault "
                 "(see the ERROR report) at the movie folder of %s, so it and "
                 "the movie folders after it are not served",
                 served < global_movieFolderCount
                 ? global_movieFolders[served].name : "a mod");
    }
}

static int readGameDataFolder(char* out, size_t room) {
    out[0] = 0;
    int read = 0;
    LOADER_GUARD_TRY {
        const uint64_t gameInfo = (uint64_t)global_gameTableEntry(0);
        if (gameInfo >= LOADER_SMALLEST_POINTER) {
            const char* folder = (const char*)(gameInfo
                                               + global_gameInfoDataFolderAt);
            const size_t length = strnlen(folder, room);
            if (length && length < room) {
                memcpy(out, folder, length + 1);
                read = 1;
            }
        }
    } LOADER_GUARD_EXCEPT {
        read = 0;
    }
    if (!read) out[0] = 0;
    return read;
}

static void onMovieCollectionInitialise(void*, void*) {
    if (InterlockedCompareExchange(&global_movieOverlaysBegun, 1, 0) != 0)
        return;
    char dataFolder[sizeof(global_dataFolder)];
    if (!readGameDataFolder(dataFolder, sizeof(dataFolder))) {
        writeLog("MOVIES no movie folder in Mods\\Loose Files is served: the "
                 "game's data folder could not be read from GameInfo");
        return;
    }
    addMovieOverlays(dataFolder);
}

static const char* hookMovieCollectionInitialise() {
    int matches = 0;
    uint8_t* function = findPatternOnce(movieCollectionInitialisePattern,
                                        &matches);
    if (!function)
        return matches ? "MovieCollection init was found at more than one "
                         "place in the game's code"
                       : "MovieCollection init was not found in the game's "
                         "code";
    int32_t distance = 0;
    memcpy(&distance, function + movieGetterCallAt + 1, 4);
    const uint8_t* getter = function + movieGetterCallAt + 5 + distance;
    const uint64_t base = (uint64_t)GetModuleHandleW(nullptr);
    unsigned int begin = 0, end = 0;
    if ((uint64_t)getter <= base
        || !FunctionContaining((unsigned int)((uint64_t)getter - base), &begin,
                               &end)
        || begin != (unsigned int)((uint64_t)getter - base))
        return "the function MovieCollection init reads GameInfo through was "
               "not found";
    global_gameTableEntry = (GameTableFunction)getter;
    memcpy(&global_gameInfoDataFolderAt, function + movieDataFolderAt, 4);

    FunctionSite site;
    memset(&site, 0, sizeof(site));
    site.address = function;
    site.rva = (unsigned int)((uint64_t)function - base);
    if (refuseOverlap(movieCollectionInitialiseName, site.address, 5,
                      &__ImageBase))
        return "MovieCollection init could not be hooked";
    const int length = firstInstructionLength(site.address);
    if (!length)
        return "the opening instructions of MovieCollection init cannot be "
               "moved";
    const int slot = freeSlot();
    if (slot < 0) return "no hook slot is free";
    if (!installEntryHook(slot, movieCollectionInitialiseName, &site, length, 0,
                          &__ImageBase)
        || !addSubscriber(slot, movieCollectionInitialiseName,
                          onMovieCollectionInitialise, nullptr, &__ImageBase))
        return "MovieCollection init could not be hooked";
    return nullptr;
}

static int sharedEditsMoviePath(wchar_t* path, size_t room) {
    const int made = _snwprintf_s(path, room, _TRUNCATE, L"%s\\%s\\%s\\build\\pc\\main\\%s",
                                  global_modsFolderWide, looseFilesName, sharedEditsName,
                                  movieFolderName);
    return made < 0 || (size_t)made + 3 > room ? 0 : made;
}

static int sharedEditsHoldsMovies() {
    wchar_t path[MAX_PATH];
    const int made = sharedEditsMoviePath(path, MAX_PATH);
    DWORD error = 0;
    return made && folderHoldsFile(path, (size_t)made, MAX_PATH, &error);
}

static void addSharedEditsMovieFolder() {
    wchar_t path[MAX_PATH];
    const int made = sharedEditsMoviePath(path, MAX_PATH);
    DWORD error = 0;
    if (!made) return;
    if (folderHoldsFile(path, (size_t)made, MAX_PATH, &error))
        addMovieFolder(sharedEditsName, sharedEditsLine, path);
    else if (error) {
        char words[768];
        windowsErrorTextUtf8(error, words, sizeof(words));
        writeLog("MOVIES the movie folder of %s is not served: it could not be searched "
                 "(Windows error %lu: %s)", sharedEditsLine, error, words);
    }
}

static void findOverlayForHostedMods() {
    if (global_fiosOverlayAdd) return;
    int matches = 0;
    global_fiosOverlayAdd = (FiosOverlayAddFunction)findPatternOnce(
        inPartOne() ? fiosOverlayAddPatternPartOne : fiosOverlayAddPattern, &matches);
    if (global_fiosOverlayAdd) return;
    if (inPartOne())
        writeLog("ERROR " LOADER_TAG_LIVE_EDITS "edits made during play reach the game only at "
                 "the next start: FIOS2's overlay function, sceFiosOverlayAdd, was %s in the "
                 "game's code", matches ? "found at more than one place" : "not found");
    else
        writeLog("MOVIES movies written by .asi mods are not served: FIOS2's overlay function, "
                 "sceFiosOverlayAdd, was %s in the game's code", matches
                 ? "found at more than one place" : "not found");
}

static void prepareMovieOverlays() {
    collectMovieFolders();
    if (!global_movieFolderCount && !sharedEditsHoldsMovies()) return;
    int matches = 0;
    global_fiosOverlayAdd = (FiosOverlayAddFunction)findPatternOnce(
        fiosOverlayAddPattern, &matches);
    if (!global_fiosOverlayAdd) {
        writeLog("MOVIES no movie folder in Mods\\Loose Files is served: "
                 "FIOS2's overlay function, sceFiosOverlayAdd, was %s in the "
                 "game's code", matches ? "found at more than one place"
                 : "not found");
        return;
    }
    if (!global_archiveHookPlaced) {
        EnterCriticalSection(&global_hookLock);
        const char* failure = hookMovieCollectionInitialise();
        LeaveCriticalSection(&global_hookLock);
        if (failure) {
            writeLog("MOVIES no movie folder in Mods\\Loose Files is served: "
                     "%s", failure);
            return;
        }
    }
    orderMovieFolders();
    if (!global_archiveHookPlaced) addSharedEditsMovieFolder();
}

static void addMissingArchives() {
    const char** missing = (const char**)malloc(
        sizeof(char*) * ((size_t)global_archiveCount + 1));
    if (!missing) {
        writeLog("LOAD ORDER the archives %s does not name were not added to "
                 "it: no memory was left", global_loadorderPath);
        return;
    }
    int missingCount = 0;
    for (int i = 0; i < global_archiveCount; ++i)
        if (global_archives[i].listedAt == INT32_MAX && !global_archives[i].problem
            && !global_archives[i].isPacked)
            missing[missingCount++] = global_archives[i].name;
    addToLoadOrder(missing, missingCount, 1, "archive");
    free(missing);
}

static int findNdModLoader(int filesToo, wchar_t* found, size_t room);

#if LOADER_ARCHIVE_BETA_LINES || LOADER_HOSTING_BETA_LINES
static unsigned long long millisecondsSinceGameStarted() {
    const unsigned long long created = thisProcessCreated();
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    const unsigned long long current = fileTimeNumber(now);
    return created && current > created ? (current - created) / 10000 : 0;
}
#endif

static void readArchiveSystem() {
    uint64_t holder = 0, system = 0;
    if (readQwordGuarded(global_archiveSystemHolder, &holder) && holder
        && readQwordGuarded(holder + global_archiveSystemField, &system))
        global_archiveSystem = (void*)system;
}

static void afterCoreMount() {
    const ULONGLONG began = GetTickCount64();
#if LOADER_ARCHIVE_BETA_LINES
    writeLog("ARCHIVES the game's first archive mount, of core.psarc, returned "
             "%llu ms after the game started. Its data folder, where the "
             "archives in Mods are mounted: %s", millisecondsSinceGameStarted(),
             global_dataFolder);
#endif
    waitForPacking();
    int ndRunning = 0;
    if (!inPartOne()) {
        readArchiveSystem();
        if (InterlockedCompareExchange(&global_movieOverlaysBegun, 1, 0) == 0) {
            addSharedEditsMovieFolder();
            addMovieOverlays(global_dataFolder);
        }
        wchar_t found[MAX_PATH];
        ndRunning = findNdModLoader(0, found, MAX_PATH) != ndModLoaderAbsent;
#if LOADER_ARCHIVE_BETA_LINES
        if (ndRunning) {
            char* text = utf8Copy(found);
            writeLog("ARCHIVES the archives in Mods are left to ND Mod Loader, "
                     "%s, which is running; the loader mounts only the archives "
                     "it packed from Mods\\Loose Files",
                     text ? text : "(path not readable)");
            free(text);
        } else if (global_ndModLoader == ndModLoaderFile
            || global_ndModLoader == ndModLoaderInMods)
            writeLog("ARCHIVES ND Mod Loader's file %s is installed but ND Mod "
                     "Loader is not running, so the loader mounts the "
                     "archives in Mods", global_ndModLoaderPath);
#endif
        writeHeldArchiveLines(ndRunning);
    }
    int mounted = 0;
    int packedCount = 0;
    int toMount = 0;
    LOADER_GUARD_TRY {
        prepareArchives();
        if (!ndRunning) addMissingArchives();
        addLooseFileLines();
        for (int i = 0; i < global_archiveCount; ++i)
            if (global_archives[i].isPacked) ++packedCount;
        toMount = ndRunning ? packedCount : global_archiveCount;
        for (int i = 0; i < global_archiveCount; ++i) {
            if (ndRunning && !global_archives[i].isPacked) continue;
            if (inPartOne()) {
                mounted += mountModsArchive(&global_archives[i]);
                continue;
            }
            const int added = addModsArchive(&global_archives[i]);
            if (added < 0) break;
            mounted += added;
        }
    } LOADER_GUARD_EXCEPT {
        writeLog("ARCHIVES the mounting stopped at a fault (see the ERROR "
                 "report), so the archives after the last one mounted are not "
                 "mounted");
    }
#if LOADER_ARCHIVE_BETA_LINES
    const unsigned long long tookMs = GetTickCount64() - began;
    writeLog("ARCHIVES %d of the %d archive(s) found in Mods mounted, in %llu "
             "ms, in loadorder.txt's order (it named %d archive(s) before "
             "those it did not name were added), %d of them packed by the "
             "loader from Mods\\Loose Files", mounted, toMount, tookMs,
             global_archivesListed, packedCount);
#else
    (void)began;
    (void)mounted;
    (void)toMount;
    (void)packedCount;
#endif
    InterlockedExchange(&global_firstMountFinished, 1);
}



static int makeReturnThunk(void (*after)()) {
    static const uint8_t first[] = { 0x48, 0x83, 0xEC, 0x08, 0x50, 0x48, 0xB8 };
    static const uint8_t middle[] = { 0x48, 0x8B, 0x00, 0x48, 0x89, 0x44, 0x24,
                                      0x08, 0x48, 0x83, 0xEC, 0x20, 0x48, 0xB8 };
    static const uint8_t last[] = { 0xFF, 0xD0, 0x48, 0x83, 0xC4, 0x20, 0x58,
                                    0xC3 };
    const SIZE_T size = 0x1000;
    uint8_t* code = (uint8_t*)VirtualAlloc(nullptr, size,
                                           MEM_RESERVE | MEM_COMMIT,
                                           PAGE_READWRITE);
    if (!code) return 0;
    const uint64_t slot = (uint64_t)&global_coreMountReturn;
    const uint64_t target = (uint64_t)after;
    size_t at = 0;
    memcpy(code + at, first, sizeof(first));   at += sizeof(first);
    memcpy(code + at, &slot, sizeof(slot));    at += sizeof(slot);
    memcpy(code + at, middle, sizeof(middle)); at += sizeof(middle);
    memcpy(code + at, &target, sizeof(target)); at += sizeof(target);
    memcpy(code + at, last, sizeof(last));     at += sizeof(last);

    uint8_t* info = code + 0x40;
    info[0] = LOADER_UNWIND_VERSION;
    info[1] = 27;
    info[2] = 2;
    info[3] = 0;
    const uint16_t slots[2] = {
        unwindSlot(27, LOADER_UNWIND_ALLOCATE_SMALL, 0x20 / 8 - 1),
        unwindSlot(5, LOADER_UNWIND_ALLOCATE_SMALL, 8 / 8 - 1) };
    memcpy(info + 4, slots, sizeof(slots));
    RUNTIME_FUNCTION* entry = (RUNTIME_FUNCTION*)(code + 0x60);
    entry->BeginAddress = 0;
    entry->EndAddress = (DWORD)at;
    entry->UnwindData = 0x40;

    DWORD old = 0;
    if (!VirtualProtect(code, size, PAGE_EXECUTE_READ, &old)
        || !RtlAddFunctionTable(entry, 1, (DWORD64)code)) {
        VirtualFree(code, 0, MEM_RELEASE);
        return 0;
    }
    FlushInstructionCache(GetCurrentProcess(), code, size);
    global_returnThunk = code;
    return 1;
}

static const int returnFramesMost = 8;
static const int jumpsFollowedMost = 4;

static const uint8_t* global_firstMountSite = nullptr;
static const uint8_t* global_archiveAddSite = nullptr;

static int isGameAddress(uint64_t address) {
    char name[MAX_PATH];
    uint64_t base = 0;
    return moduleOf(address, name, sizeof(name), &base)
        && base == (uint64_t)GetModuleHandleW(nullptr);
}

static uint64_t* returnSlotIntoGame(const SavedRegisters* saved,
                                    uint64_t* gameStack, int* frames) {
    uint64_t* slot = gameStack;
    *frames = 0;
    LOADER_GUARD_TRY {
        if (!isGameAddress(gameStack[0])) {
            CONTEXT context;
            memset(&context, 0, sizeof(context));
            context.Rip = gameStack[0];
            context.Rsp = (DWORD64)(gameStack + 1);
            context.Rbx = saved->rbx;
            context.Rbp = saved->rbp;
            context.Rsi = saved->rsi;
            context.Rdi = saved->rdi;
            context.R12 = saved->r12;
            context.R13 = saved->r13;
            context.R14 = saved->r14;
            context.R15 = saved->r15;
            for (int up = 1; up <= returnFramesMost; ++up) {
                DWORD64 imageBase = 0;
                PRUNTIME_FUNCTION entry = RtlLookupFunctionEntry(context.Rip,
                                                                 &imageBase,
                                                                 nullptr);
                if (!entry) break;
                void* handlerData = nullptr;
                DWORD64 establisher = 0;
                RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, context.Rip, entry,
                                 &context, &handlerData, &establisher, nullptr);
                uint64_t* above = (uint64_t*)context.Rsp - 1;
                if (!context.Rip || *above != context.Rip) break;
                if (isGameAddress(context.Rip)) {
                    slot = above;
                    *frames = up;
                    break;
                }
            }
        }
    } LOADER_GUARD_EXCEPT {
        slot = gameStack;
        *frames = 0;
    }
    return slot;
}

#if LOADER_ARCHIVE_BETA_LINES
static uint64_t jumpTargetAt(uint64_t at) {
    uint8_t code[6];
    if (!copyReadable(at, code, sizeof(code))) return 0;
    int32_t distance = 0;
    if (code[0] == 0xE9) {
        memcpy(&distance, code + 1, 4);
        return at + 5 + (int64_t)distance;
    }
    uint64_t target = 0;
    if (code[0] == 0xFF && code[1] == 0x25) {
        memcpy(&distance, code + 2, 4);
        if (copyReadable(at + 6 + (int64_t)distance, &target, sizeof(target)))
            return target;
    }
    return 0;
}

static uint64_t whereJumpsLead(uint64_t target) {
    for (int i = 0; target && i < jumpsFollowedMost; ++i) {
        const uint64_t next = jumpTargetAt(target);
        if (!next) break;
        target = next;
        int part = 0;
        uint64_t page = 0, moved = 0, base = 0;
        char module[MAX_PATH];
        if (hookAt(target, &part, &page, &moved)
            || moduleOf(target, module, sizeof(module), &base))
            break;
    }
    return target;
}

static void noteFirstMountHooks(uint64_t returnsTo, int frames) {
    char opening[MAX_PATH + 128], returning[MAX_PATH + 128];
    framePlainName(whereJumpsLead((uint64_t)global_firstMountSite), opening,
                   sizeof(opening));
    framePlainName(returnsTo, returning, sizeof(returning));
    writeLog("ARCHIVES the jump at the opening of the game's first archive "
             "mount leads into %s; that mount returns into %s, %d frame(s) "
             "above the loader's hook, and the loader's mounting runs at that "
             "return", opening, returning, frames);
    if (!global_archiveAddSite) return;
    char added[MAX_PATH + 128];
    framePlainName(whereJumpsLead((uint64_t)global_archiveAddSite), added,
                   sizeof(added));
    writeLog("ARCHIVES at the game's first archive mount the opening of "
             "ArchiveSystem::Add leads into %s", added);
}
#endif

static int takeFirstMount(SavedRegisters* saved, const char* archivePath,
                          const char* mountFolder, size_t folderMost) {
    const size_t folderLength = mountFolder
                              ? strnlen(mountFolder, sizeof(global_dataFolder))
                              : 0;
    if (!folderLength || folderLength > folderMost
        || folderLength >= sizeof(global_dataFolder)) {
        writeLog("ARCHIVES no archive in Mods is mounted: the game's first "
                 "archive mount gave %s mount folder", folderLength ? "too long a"
                 : "no");
        return 0;
    }
    char corePath[sizeof(global_dataFolder) + 16];
    formatInto(corePath, sizeof(corePath), "%.*s/core.psarc", (int)folderLength,
               mountFolder);
    if (!archivePath || strcmp(archivePath, corePath) != 0) {
        writeLog("ARCHIVES no archive in Mods is mounted: the game's first "
                 "archive mount was of %s, not of core.psarc",
                 archivePath ? archivePath : "no path");
        return 0;
    }
    memcpy(global_dataFolder, mountFolder, folderLength);
    global_dataFolder[folderLength] = 0;

    uint64_t* gameStack = (uint64_t*)(saved + 1);
    int frames = 0;
    uint64_t* slot = returnSlotIntoGame(saved, gameStack, &frames);
#if LOADER_ARCHIVE_BETA_LINES
    noteFirstMountHooks(*slot, frames);
#endif
    global_coreMountReturn = *slot;
    *slot = (uint64_t)global_returnThunk;
    return 1;
}

static void onMountArchiveSync(void* registers, void*) {
    if (InterlockedCompareExchange(&global_firstMountSeen, 1, 0) != 0) return;
    SavedRegisters* saved = (SavedRegisters*)registers;
    takeFirstMount(saved, (const char*)saved->r8, (const char*)saved->r9,
                   fiosPathMost - 1);
}

static void onMountArchive(void* registers, void*) {
    SavedRegisters* saved = (SavedRegisters*)registers;
    const char* path = (const char*)saved->r8;
    if (path && strncmp(path, mountArchiveSkippedStart,
                        sizeof(mountArchiveSkippedStart) - 1) == 0)
        return;
    if (InterlockedCompareExchange(&global_firstMountSeen, 1, 0) != 0) return;
    if (takeFirstMount(saved, path, (const char*)saved->r9, partTwoFolderMost))
        return;
    if (global_movieFolderCount && global_fiosOverlayAdd)
        writeLog("MOVIES no movie folder in Mods\\Loose Files is served: the "
                 "game's data folder was not taken from its first archive "
                 "mount");
    writeHeldArchiveLinesWhenPacked();
}

static const char* hookMountArchiveSync() {
    FunctionSite site;
    if (!FindFunctionByName(mountArchiveSyncName, mountArchiveSyncName, &site))
        return "FileSystem::MountArchiveSync was not found";
    global_fiosMountSize = (FiosMountSizeFunction)followTaggedCall(
        site.address, site.size, fiosMountSizeTag);
    if (!global_fiosMountSize)
        return "FIOS2's mount size question was not found in "
               "FileSystem::MountArchiveSync";
    global_fiosMount = (FiosMountFunction)followTaggedCall(
        site.address, site.size, fiosMountTag);
    if (!global_fiosMount)
        return "FIOS2's mount was not found in FileSystem::MountArchiveSync";
    if (refuseOverlap(mountArchiveSyncName, site.address, 5, &__ImageBase))
        return "FileSystem::MountArchiveSync could not be hooked";
    const int length = firstInstructionLength(site.address);
    if (!length)
        return "the opening instructions of FileSystem::MountArchiveSync "
               "cannot be moved";
    const int slot = freeSlot();
    if (slot < 0) return "no hook slot is free";
    if (!makeReturnThunk(afterCoreMount))
        return "Windows gave no memory for the code the game's first archive "
               "mount returns through";
    if (!installEntryHook(slot, mountArchiveSyncName, &site, length, 0,
                          &__ImageBase)
        || !addSubscriber(slot, mountArchiveSyncName, onMountArchiveSync,
                          nullptr, &__ImageBase))
        return "FileSystem::MountArchiveSync could not be hooked";
    global_firstMountSite = site.address;
    MarkFunctionVerified(mountArchiveSyncName, &site);
    return nullptr;
}

static const uint8_t* findMountArchiveCall(const uint8_t* add, int* matches) {
    uint8_t* text = nullptr;
    size_t size = 0;
    *matches = 0;
    if (!gameSection(".text", &text, &size)
        || size < archiveSystemFieldLoadBytes + 5)
        return nullptr;
    const uint8_t* found = nullptr;
    int count = 0;
    LOADER_GUARD_TRY {
        const uint8_t* const last = text + (size - 5);
        for (const uint8_t* at = text + archiveSystemFieldLoadBytes;
             at <= last && count < 2; ++at) {
            at = (const uint8_t*)memchr(at, 0xE8, (size_t)(last - at) + 1);
            if (!at) break;
            int32_t distance = 0;
            memcpy(&distance, at + 1, 4);
            if (at + 5 + distance != add) continue;
            if (memcmp(at - archiveSystemFieldLoadBytes, archiveSystemFieldLoad,
                       sizeof(archiveSystemFieldLoad)) != 0)
                continue;
            ++count;
            found = at;
        }
    } LOADER_GUARD_EXCEPT {
        count = 0;
    }
    *matches = count;
    return count == 1 ? found : nullptr;
}

static int findArchiveSystemPlace(const uint8_t* call) {
    uint8_t* data = nullptr;
    size_t size = 0;
    if (!gameSection(".data", &data, &size)) return 0;
    const uint8_t* fieldLoad = call - archiveSystemFieldLoadBytes;
    for (size_t back = archiveSystemHolderLoadBytes;
         back <= archiveSystemHolderSearchMost; ++back) {
        const uint8_t* at = fieldLoad - back;
        if (memcmp(at, archiveSystemHolderLoad,
                   sizeof(archiveSystemHolderLoad)) != 0)
            continue;
        int32_t distance = 0;
        memcpy(&distance, at + sizeof(archiveSystemHolderLoad), 4);
        const uint8_t* holder = at + archiveSystemHolderLoadBytes + distance;
        if (holder < data || holder + sizeof(uint64_t) > data + size) return 0;
        global_archiveSystemHolder = (uint64_t)holder;
        memcpy(&global_archiveSystemField,
               fieldLoad + sizeof(archiveSystemFieldLoad), 4);
        return 1;
    }
    return 0;
}

static const char* hookMountArchive() {
    FunctionSite addSite;
    if (!FindFunctionByName(archiveAddName, archiveAddSignature, &addSite))
        return "ArchiveSystem::Add was not found";
    int matches = 0;
    const uint8_t* call = findMountArchiveCall(addSite.address, &matches);
    if (!call)
        return matches ? "FileSystem::MountArchive was not found: the game's "
                         "code calls ArchiveSystem::Add from more than one "
                         "place"
                       : "FileSystem::MountArchive was not found: no call to "
                         "ArchiveSystem::Add of the expected form is in the "
                         "game's code";
    if (!findArchiveSystemPlace(call))
        return "the place the game keeps its archive list was not found in "
               "FileSystem::MountArchive";
    const uint64_t base = (uint64_t)GetModuleHandleW(nullptr);
    unsigned int begin = 0, end = 0;
    if (!FunctionContaining((unsigned int)((uint64_t)call - base), &begin, &end))
        return "FileSystem::MountArchive was not found: the game's unwind "
               "data does not cover its call to ArchiveSystem::Add";
    FunctionSite site;
    memset(&site, 0, sizeof(site));
    site.address = (unsigned char*)(base + begin);
    site.rva = begin;
    site.size = end - begin;
    uint8_t opening[sizeof(mountArchiveOpening)];
    if (!ReadGameFileBytes(begin, opening, sizeof(opening)))
        memcpy(opening, site.address, sizeof(opening));
    if (memcmp(opening, mountArchiveOpening, sizeof(opening)) != 0)
        return "FileSystem::MountArchive was not found: the function holding "
               "the call to ArchiveSystem::Add does not begin as it should";
    if (refuseOverlap(mountArchiveName, site.address, 5, &__ImageBase))
        return "FileSystem::MountArchive could not be hooked";
    const int length = firstInstructionLength(site.address);
    if (!length)
        return "the opening instructions of FileSystem::MountArchive cannot be "
               "moved";
    const int slot = freeSlot();
    if (slot < 0) return "no hook slot is free";
    if (!makeReturnThunk(afterCoreMount))
        return "Windows gave no memory for the code the game's first archive "
               "mount returns through";
    if (!installEntryHook(slot, mountArchiveName, &site, length, 0, &__ImageBase)
        || !addSubscriber(slot, mountArchiveName, onMountArchive, nullptr,
                          &__ImageBase))
        return "FileSystem::MountArchive could not be hooked";
    global_archiveAdd = (ArchiveAddFunction)addSite.address;
    global_archiveAddSite = addSite.address;
    global_firstMountSite = site.address;
    MarkFunctionVerified(archiveAddName, &addSite);
    return nullptr;
}

static void placeArchiveHook() {
    EnterCriticalSection(&global_hookLock);
    const char* failure = hookMountArchiveSync();
    LeaveCriticalSection(&global_hookLock);
    global_archiveHookPlaced = failure == nullptr;
    if (!failure) return;
    formatInto(global_archiveHookFailure, sizeof(global_archiveHookFailure),
               "%s", failure);
    writeLog("ARCHIVES no archive in Mods will be mounted: %s", failure);
}


static const size_t ndModLoaderMarkerMost = 32;
static const DWORD  modulesListedMost = 1024;
static const DWORD  asiReadChunk = 1024u * 1024u;
static const LONGLONG asiReadMostBytes = 256ll * 1024ll * 1024ll;

static int canRead(const unsigned char* first, size_t size);

static size_t ndModLoaderMarker(char* out, size_t room) {
    formatInto(out, room, "%s%s", "ndmodloader", " - build ");
    return strlen(out);
}

static int holdsMarker(const uint8_t* data, size_t length, const char* marker,
                       size_t markerLength) {
    for (size_t at = 0; at + markerLength <= length; ++at)
        if (data[at] == (uint8_t)marker[0]
            && memcmp(data + at, marker, markerLength) == 0)
            return 1;
    return 0;
}

static int moduleIsNdModLoader(HMODULE module) {
    char marker[ndModLoaderMarkerMost];
    const size_t markerLength = ndModLoaderMarker(marker, sizeof(marker));
    int found = 0;
    LOADER_GUARD_TRY {
        uint8_t* base = (uint8_t*)module;
        auto* dos = (IMAGE_DOS_HEADER*)base;
        auto* nt = (IMAGE_NT_HEADERS64*)(base + dos->e_lfanew);
        if (dos->e_magic == IMAGE_DOS_SIGNATURE && nt->Signature == IMAGE_NT_SIGNATURE) {
            auto* section = IMAGE_FIRST_SECTION(nt);
            for (int i = 0; i < nt->FileHeader.NumberOfSections && !found; ++i) {
                if (section[i].Characteristics & IMAGE_SCN_MEM_EXECUTE) continue;
                if (!(section[i].Characteristics & IMAGE_SCN_MEM_READ)) continue;
                const uint8_t* data = base + section[i].VirtualAddress;
                const size_t length = section[i].Misc.VirtualSize;
                if (!canRead(data, length)) continue;
                found = holdsMarker(data, length, marker, markerLength);
            }
        }
    } LOADER_GUARD_EXCEPT { found = 0; }
    return found;
}

static int fileIsNdModLoader(const wchar_t* path) {
    char marker[ndModLoaderMarkerMost];
    const size_t markerLength = ndModLoaderMarker(marker, sizeof(marker));
    const HANDLE file = CreateFileW(path, GENERIC_READ,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE
                                        | FILE_SHARE_DELETE,
                                    nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return 0;
    LARGE_INTEGER size = {};
    uint8_t* chunk = nullptr;
    int found = 0;
    if (GetFileSizeEx(file, &size) && size.QuadPart <= asiReadMostBytes)
        chunk = (uint8_t*)malloc(asiReadChunk + markerLength);
    if (chunk) {
        size_t kept = 0;
        for (;;) {
            DWORD got = 0;
            if (!ReadFile(file, chunk + kept, asiReadChunk, &got, nullptr) || !got)
                break;
            const size_t held = kept + got;
            if (holdsMarker(chunk, held, marker, markerLength)) {
                found = 1;
                break;
            }
            kept = held < markerLength - 1 ? held : markerLength - 1;
            memmove(chunk, chunk + held - kept, kept);
        }
        free(chunk);
    }
    CloseHandle(file);
    return found;
}

static int folderHoldsNdModLoader(wchar_t* folder, size_t length, size_t room,
                                  wchar_t* found, size_t foundRoom) {
    if (length + 7 > room) return 0;
    wcscpy_s(folder + length, room - length, L"\\*.asi");
    WIN32_FIND_DATAW entry;
    const HANDLE search = FindFirstFileExW(folder, FindExInfoBasic, &entry,
                                           FindExSearchNameMatch, nullptr, 0);
    folder[length] = 0;
    if (search == INVALID_HANDLE_VALUE) return 0;
    int met = 0;
    do {
        if (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        const size_t nameLength = wcslen(entry.cFileName);
        if (length + 1 + nameLength >= room) continue;
        folder[length] = L'\\';
        memcpy(folder + length + 1, entry.cFileName,
               (nameLength + 1) * sizeof(wchar_t));
        if (fileIsNdModLoader(folder)) {
            wcsncpy_s(found, foundRoom, folder, _TRUNCATE);
            met = 1;
        }
        folder[length] = 0;
    } while (!met && FindNextFileW(search, &entry));
    FindClose(search);
    return met;
}

static int findNdModLoader(int filesToo, wchar_t* found, size_t room) {
    found[0] = 0;
    HMODULE modules[modulesListedMost];
    DWORD bytes = 0;
    if (K32EnumProcessModules(GetCurrentProcess(), modules, (DWORD)sizeof(modules),
                              &bytes)) {
        DWORD count = bytes / (DWORD)sizeof(HMODULE);
        if (count > modulesListedMost) count = modulesListedMost;
        for (DWORD i = 0; i < count; ++i) {
            if (modules[i] == global_selfModule || !moduleIsNdModLoader(modules[i]))
                continue;
            const DWORD length = GetModuleFileNameW(modules[i], found, (DWORD)room);
            if (length == 0 || length >= room) found[0] = 0;
            return ndModLoaderRunning;
        }
    }
    if (!filesToo) return ndModLoaderAbsent;

    wchar_t folder[MAX_PATH];
    const DWORD length = GetModuleFileNameW(nullptr, folder, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return ndModLoaderAbsent;
    wchar_t* slash = wcsrchr(folder, L'\\');
    if (!slash) return ndModLoaderAbsent;
    *slash = 0;
    const size_t gameLength = wcslen(folder);
    static const wchar_t* const asiFolders[] = { L"", L"\\scripts", L"\\plugins" };
    for (const wchar_t* below : asiFolders) {
        folder[gameLength] = 0;
        if (wcscat_s(folder, MAX_PATH, below) != 0) continue;
        if (folderHoldsNdModLoader(folder, wcslen(folder), MAX_PATH, found, room))
            return ndModLoaderFile;
    }
    const size_t modsLength = wcslen(global_modsFolderWide);
    if (!modsLength || modsLength + 3 > MAX_PATH) return ndModLoaderAbsent;
    memcpy(folder, global_modsFolderWide, (modsLength + 1) * sizeof(wchar_t));
    wcscat_s(folder, MAX_PATH, L"\\*");
    WIN32_FIND_DATAW entry;
    const HANDLE search = FindFirstFileExW(folder, FindExInfoBasic, &entry,
                                           FindExSearchNameMatch, nullptr, 0);
    if (search == INVALID_HANDLE_VALUE) return ndModLoaderAbsent;
    int met = 0;
    do {
        if (!(entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        if (wcscmp(entry.cFileName, L".") == 0 || wcscmp(entry.cFileName, L"..") == 0)
            continue;
        if (_wcsicmp(entry.cFileName, ownFolderNameWide) == 0
            || _wcsicmp(entry.cFileName, oldOwnFolderNameWide) == 0)
            continue;
        const size_t nameLength = wcslen(entry.cFileName);
        if (modsLength + 1 + nameLength >= MAX_PATH) continue;
        folder[modsLength] = L'\\';
        memcpy(folder + modsLength + 1, entry.cFileName,
               (nameLength + 1) * sizeof(wchar_t));
        met = folderHoldsNdModLoader(folder, modsLength + 1 + nameLength,
                                     MAX_PATH, found, room);
    } while (!met && FindNextFileW(search, &entry));
    FindClose(search);
    return met ? ndModLoaderInMods : ndModLoaderAbsent;
}

static int liesInModFolder(const wchar_t* path) {
    const size_t modsLength = wcslen(global_modsFolderWide);
    return modsLength && _wcsnicmp(path, global_modsFolderWide, modsLength) == 0
        && path[modsLength] == L'\\' && wcschr(path + modsLength + 1, L'\\');
}

static void setModLoaderIniPath(const wchar_t* asiPath) {
    wchar_t folder[MAX_PATH];
    global_modLoaderIniPath[0] = 0;
    if (liesInModFolder(asiPath)) {
        if (wcscpy_s(folder, MAX_PATH, asiPath) != 0) return;
    } else {
        const DWORD length = GetModuleFileNameW(nullptr, folder, MAX_PATH);
        if (length == 0 || length >= MAX_PATH) return;
    }
    wchar_t* slash = wcsrchr(folder, L'\\');
    if (!slash) return;
    *slash = 0;
    if (_snwprintf_s(global_modLoaderIniPath, MAX_PATH, _TRUNCATE,
                     L"%s\\modloader.ini", folder) < 0)
        global_modLoaderIniPath[0] = 0;
}

static void placePartTwoArchiveHook() {
    wchar_t found[MAX_PATH];
    global_ndModLoader = findNdModLoader(1, found, MAX_PATH);
    if (global_ndModLoader != ndModLoaderAbsent) {
        char* text = utf8Copy(found);
        formatInto(global_ndModLoaderPath, sizeof(global_ndModLoaderPath), "%s",
                   text ? text : "(path not readable)");
        free(text);
        setModLoaderIniPath(found);
        syncArchiveOrders();
    }
#if LOADER_ARCHIVE_BETA_LINES
    if (global_ndModLoader == ndModLoaderRunning)
        writeLog("ARCHIVES ND Mod Loader, %s, is already running: at the "
                 "game's first archive mount the loader mounts only what it "
                 "generates", global_ndModLoaderPath);
    else if (global_ndModLoader == ndModLoaderInMods)
        writeLog("ARCHIVES ND Mod Loader, %s, lies in Mods and is loaded as "
                 "the game starts: the loader mounts the archives in Mods "
                 "unless ND Mod Loader runs by the game's first archive mount",
                 global_ndModLoaderPath);
    else if (global_ndModLoader == ndModLoaderFile)
        writeLog("ARCHIVES ND Mod Loader's file %s is installed but ND Mod "
                 "Loader is not running yet: the loader mounts the "
                 "archives in Mods unless ND Mod Loader runs by the game's "
                 "first archive mount", global_ndModLoaderPath);
    else
        writeLog("ARCHIVES the loader mounts the archives in Mods: ND "
                 "Mod Loader is not installed");
#endif
    EnterCriticalSection(&global_hookLock);
    const char* failure = hookMountArchive();
    LeaveCriticalSection(&global_hookLock);
    global_archiveHookPlaced = failure == nullptr;
    if (!failure) return;
    formatInto(global_archiveHookFailure, sizeof(global_archiveHookFailure),
               "%s", failure);
    if (global_ndModLoader != ndModLoaderAbsent)
        writeLog("ARCHIVES the loader will mount no archive in Mods, "
                 "and only ND Mod Loader, if it runs, will: %s", failure);
    else
        writeLog("ARCHIVES no archive in Mods will be mounted: %s", failure);
}




static const char requiredSection[] = "pluginLoader";
static const char requiredKey[] = "requiredArchives";
static const int  sharedFilesNamed = 5;


struct ArchiveFiles {
    uint8_t*  hashes;
    char**    names;
    uint8_t*  lowered;
    uint32_t  count;
    uint32_t  flags;
    char*     problem;
    char**    texts;
    int       textCount;
    int       read;
};

static ArchiveFiles* global_archiveFiles = nullptr;

struct NamedHash {
    uint8_t hash[16];
    char*   name;
};

static int compareNamedHashes(const void* pa, const void* pb) {
    return memcmp(((const NamedHash*)pa)->hash, ((const NamedHash*)pb)->hash, 16);
}

static int compareHashes(const void* pa, const void* pb) {
    return memcmp(pa, pb, 16);
}

static int keepText(ArchiveFiles* files, char* text) {
    char** more = (char**)realloc(files->texts,
                                  sizeof(char*) * (size_t)(files->textCount + 1));
    if (!more) {
        free(text);
        return 0;
    }
    files->texts = more;
    files->texts[files->textCount++] = text;
    return 1;
}

static uint32_t manifestNames(char* text, uint32_t length, char** names,
                              uint32_t most) {
    uint32_t count = 0;
    uint32_t at = 0;
    while (at < length && count < most) {
        while (at < length && (text[at] == '\n' || text[at] == '\r' || !text[at]))
            ++at;
        if (at >= length) break;
        char* first = text + at;
        while (at < length && text[at] != '\n' && text[at] != '\r' && text[at])
            ++at;
        text[at] = 0;
        ++at;
        names[count++] = first;
    }
    return count;
}

static int readManifest(const PsarArchive* archive, ArchiveFiles* files,
                        char** names, uint32_t most) {
    uint32_t length = 0;
    uint8_t* text = readPsarEntry(archive, 0, &length);
    if (!text) return -1;
    if (!keepText(files, (char*)text)) return -1;
    return (int)manifestNames((char*)text, length, names, most);
}

static int addInnerArchive(const PsarArchive* archive, uint32_t index,
                           const char* outerName, ArchiveFiles* files,
                           NamedHash* list, uint32_t* count, uint32_t most) {
    uint32_t firstBlock = 0;
    uint64_t length = 0, place = 0;
    psarEntry(archive, index, &firstBlock, &length, &place);
    ArchiveSource entry;
    memset(&entry, 0, sizeof(entry));
    entry.file = INVALID_HANDLE_VALUE;
    entry.kind = LOADER_SOURCE_ENTRY;
    entry.archive = archive;
    entry.entry = index;
    entry.size = length;
    ArchiveSource wrapped;
    memset(&wrapped, 0, sizeof(wrapped));
    wrapped.file = INVALID_HANDLE_VALUE;
    ArchiveSource* source = &entry;
    PsarArchive inner;
    memset(&inner, 0, sizeof(inner));
    char reason[256];
    int ok = 1;
    uint8_t header[32];
    if (!readSource(&entry, 0, header, sizeof(header))) ok = 0;
    if (ok && memcmp(header, "DSAR", 4) == 0) {
        const uint32_t records = littleEndian32(header + 8);
        wrapped.kind = LOADER_SOURCE_WRAPPED;
        wrapped.outer = &entry;
        wrapped.size = littleEndian64(header + 16);
        wrapped.recordCount = records;
        ok = records && records <= archiveReadMostBytes / 32;
        if (ok) wrapped.records = (uint8_t*)malloc((size_t)records * 32);
        ok = ok && wrapped.records
          && readSource(&entry, 32, wrapped.records, records * 32);
        source = &wrapped;
    }
    ok = ok && readPsarHeader(source, &inner, reason, sizeof(reason))
       && readPsarTable(&inner, reason, sizeof(reason));
    if (ok) {
        const char* slash = strrchr(outerName, '/');
        const size_t folderLength = slash ? (size_t)(slash - outerName) : 0;
        char** names = (char**)malloc(sizeof(char*) * (size_t)(inner.entryCount + 1));
        const int named = names ? readManifest(&inner, files, names,
                                               inner.entryCount) : -1;
        ok = named >= 0;
        for (int i = 0; ok && i < named; ++i) {
            if (*count >= most) break;
            const size_t nameLength = strlen(names[i]);
            char* full = (char*)malloc(folderLength + 1 + nameLength + 1);
            if (!full) { ok = 0; break; }
            if (folderLength) {
                memcpy(full, outerName, folderLength);
                full[folderLength] = '/';
                memcpy(full + folderLength + 1, names[i], nameLength + 1);
            } else {
                memcpy(full, names[i], nameLength + 1);
            }
            if (!keepText(files, full)) { ok = 0; break; }
            NamedHash* one = &list[(*count)++];
            md5(full, strlen(full), one->hash);
            one->name = full;
        }
        free(names);
    }
    free(inner.table);
    closeSource(&wrapped);
    closeSource(&entry);
    return ok;
}

static void loweredHash(const char* name, uint8_t hash[16]) {
    while (*name == '/') ++name;
    const size_t length = strlen(name);
    char* lowered = (char*)malloc(length + 1);
    if (!lowered) {
        memset(hash, 0, 16);
        return;
    }
    for (size_t i = 0; i <= length; ++i)
        lowered[i] = (char)((name[i] >= 'A' && name[i] <= 'Z') ? name[i] + 32
                                                               : name[i]);
    md5(lowered, length, hash);
    free(lowered);
}

static void readArchiveFiles(const wchar_t* path, ArchiveFiles* files) {
    memset(files, 0, sizeof(*files));
    files->read = 1;
    char reason[512];
    ArchiveReader reader;
    NamedHash* list = nullptr;
    char** names = nullptr;
    int ok = openArchive(path, &reader, reason, sizeof(reason))
          && readPsarTable(&reader.archive, reason, sizeof(reason));
    const PsarArchive* archive = &reader.archive;
    uint32_t count = 0;
    uint32_t most = 0;
    if (ok) {
        files->flags = archive->flags;
        most = archive->entryCount + 64u * 1024u;
        list = (NamedHash*)malloc(sizeof(NamedHash) * (size_t)most);
        names = (char**)malloc(sizeof(char*) * (size_t)(archive->entryCount + 1));
        if (!list || !names) {
            formatInto(reason, sizeof(reason), "no memory was left to read it");
            ok = 0;
        }
    }
    if (ok) {
        uint8_t modIni[16];
        md5("mod.ini", 7, modIni);
        for (uint32_t i = 1; i < archive->entryCount; ++i) {
            const uint8_t* hash = archive->table + (size_t)i * archive->entrySize;
            if (memcmp(hash, modIni, 16) == 0) continue;
            memcpy(list[count].hash, hash, 16);
            list[count].name = nullptr;
            ++count;
        }
        qsort(list, count, sizeof(NamedHash), compareNamedHashes);
        const uint32_t tableFiles = count;
        const int named = readManifest(archive, files, names, archive->entryCount);
        for (int i = 0; i < named; ++i) {
            uint8_t hash[16];
            md5(names[i], strlen(names[i]), hash);
            NamedHash key;
            memcpy(key.hash, hash, 16);
            NamedHash* match = (NamedHash*)bsearch(&key, list, tableFiles,
                                                   sizeof(NamedHash),
                                                   compareNamedHashes);
            if (!match) continue;
            match->name = names[i];
            const size_t length = strlen(names[i]);
            if (length > 6 && _stricmp(names[i] + length - 6, ".psarc") == 0) {
                uint32_t index = 0;
                for (uint32_t k = 1; k < archive->entryCount; ++k)
                    if (memcmp(archive->table + (size_t)k * archive->entrySize,
                               hash, 16) == 0) {
                        index = k;
                        break;
                    }
                if (index && !addInnerArchive(archive, index, names[i], files,
                                              list, &count, most)) {
                    formatInto(reason, sizeof(reason), "the archive %s inside it "
                               "could not be read", names[i]);
                    ok = 0;
                    break;
                }
            }
        }
    }
    if (ok) {
        qsort(list, count, sizeof(NamedHash), compareNamedHashes);
        files->hashes = (uint8_t*)malloc((size_t)count * 16 + 16);
        files->names = (char**)malloc(sizeof(char*) * (size_t)count + sizeof(char*));
        if (!files->hashes || !files->names) {
            formatInto(reason, sizeof(reason), "no memory was left to read it");
            ok = 0;
        }
    }
    if (ok) {
        int allNamed = 1;
        for (uint32_t i = 0; i < count; ++i) {
            memcpy(files->hashes + (size_t)i * 16, list[i].hash, 16);
            files->names[i] = list[i].name;
            if (!list[i].name) allNamed = 0;
        }
        files->count = count;
        if (allNamed) {
            files->lowered = (uint8_t*)malloc((size_t)count * 16 + 16);
            if (files->lowered) {
                for (uint32_t i = 0; i < count; ++i)
                    loweredHash(files->names[i], files->lowered + (size_t)i * 16);
                qsort(files->lowered, count, 16, compareHashes);
            }
        }
    }
    if (!ok) files->problem = _strdup(reason);
    free(list);
    free(names);
    closeArchive(&reader);
}

static void freeArchiveFiles(ArchiveFiles* files) {
    free(files->hashes);
    free(files->names);
    free(files->lowered);
    free(files->problem);
    for (int i = 0; i < files->textCount; ++i) free(files->texts[i]);
    free(files->texts);
    memset(files, 0, sizeof(*files));
}

static ArchiveFiles* filesOfArchive(int index) {
    if (!global_archiveFiles) {
        global_archiveFiles = (ArchiveFiles*)calloc((size_t)global_archiveCount
                                                    + 1, sizeof(ArchiveFiles));
        if (!global_archiveFiles) return nullptr;
    }
    ArchiveFiles* files = &global_archiveFiles[index];
    if (!files->read) {
        LOADER_GUARD_TRY { readArchiveFiles(global_archives[index].path, files); }
        LOADER_GUARD_EXCEPT {
            files->read = 1;
            if (!files->problem)
                files->problem = _strdup("reading it stopped at a fault (see the "
                                         "ERROR report)");
        }
    }
    return files;
}

static void forgetArchiveFiles() {
    if (!global_archiveFiles) return;
    for (int i = 0; i < global_archiveCount; ++i)
        freeArchiveFiles(&global_archiveFiles[i]);
    free(global_archiveFiles);
    global_archiveFiles = nullptr;
}

static int sharedFiles(const ArchiveFiles* mine, const ArchiveFiles* later,
                       const char** names) {
    const int byName = ((mine->flags | later->flags)
                        & (psarIgnoreCase | psarAbsolutePaths)) != 0;
    const uint8_t* a = byName ? mine->lowered : mine->hashes;
    const uint8_t* b = byName ? later->lowered : later->hashes;
    if (byName && (!a || !b)) return -1;
    int shared = 0;
    uint32_t i = 0, k = 0;
    while (i < mine->count && k < later->count) {
        const int order = memcmp(a + (size_t)i * 16, b + (size_t)k * 16, 16);
        if (order < 0) { ++i; continue; }
        if (order > 0) { ++k; continue; }
        if (shared < sharedFilesNamed) {
            const char* name = nullptr;
            if (!byName) name = mine->names[i];
            else
                for (uint32_t n = 0; n < mine->count && !name; ++n) {
                    uint8_t hash[16];
                    if (!mine->names[n]) continue;
                    loweredHash(mine->names[n], hash);
                    if (memcmp(hash, a + (size_t)i * 16, 16) == 0)
                        name = mine->names[n];
                }
            names[shared] = name;
        }
        ++shared;
        ++i;
        ++k;
    }
    return shared;
}

static char* defaultRequiredArchives(const char* text, DWORD length) {
    const char* at = text;
    const char* end = text + length;
    int inSection = 0;
    while (at < end) {
        const char* first = at;
        const char* last = first;
        while (last < end && *last != '\r' && *last != '\n') ++last;
        at = last;
        while (at < end && (*at == '\r' || *at == '\n')) ++at;
        while (first < last && (*first == ' ' || *first == '\t')) ++first;
        while (last > first && (last[-1] == ' ' || last[-1] == '\t')) --last;
        if (first == last || *first == ';') continue;
        if (*first == '[') {
            const char* close = (const char*)memchr(first, ']',
                                                    (size_t)(last - first));
            char section[256];
            inSection = close && copyTrimmed(section, sizeof(section), first + 1,
                                             close)
                     && _stricmp(section, requiredSection) == 0;
            continue;
        }
        if (!inSection) continue;
        const char* equals = (const char*)memchr(first, '=', (size_t)(last - first));
        if (!equals) continue;
        char key[256];
        if (!copyTrimmed(key, sizeof(key), first, equals)
            || _stricmp(key, requiredKey) != 0)
            continue;
        const char* value = equals + 1;
        while (value < last && (*value == ' ' || *value == '\t')) ++value;
        const size_t valueLength = (size_t)(last - value);
        char* out = (char*)malloc(valueLength + 1);
        if (!out) return nullptr;
        memcpy(out, value, valueLength);
        out[valueLength] = 0;
        return out;
    }
    return nullptr;
}

static char* requiredArchivesOf(const char* file, const char* folder,
                                const char* name) {
    char stem[64];
    formatInto(stem, sizeof(stem), "%s", name);
    char* dot = strrchr(stem, '.');
    if (dot) *dot = 0;
    char settings[MAX_PATH];
    if (formatInto(settings, sizeof(settings), "%s\\%s.ini", folder, stem)) {
        const int present = settingIsPresent(settings, requiredSection, requiredKey);
        if (present > 0) {
            DWORD room = 4096;
            char* text = nullptr;
            for (;;) {
                char* more = (char*)realloc(text, room);
                if (!more) {
                    free(text);
                    return nullptr;
                }
                text = more;
                const DWORD got = GetPrivateProfileStringA(requiredSection,
                                                           requiredKey, "", text,
                                                           room, settings);
                if (got + 2 < room || room >= archiveReadMostBytes) return text;
                room *= 2;
            }
        }
        if (present < 0)
            writeLog("%-20s its settings file %s could not be read (Windows "
                     "error %lu), so the archives it requires are taken from "
                     "its built-in settings", name, settings, GetLastError());
    }
    const HMODULE image = LoadLibraryExA(file, nullptr,
                                         LOAD_LIBRARY_AS_DATAFILE
                                             | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    if (!image) return nullptr;
    DWORD length = 0;
    const char* text = defaultSettingsText(image, &length);
    char* required = text ? defaultRequiredArchives(text, length) : nullptr;
    FreeLibrary(image);
    return required;
}

static const char* archiveShownName(const ModsArchive* archive) {
    return archive->shownName ? archive->shownName : archive->gamePath;
}

enum UnknownOverwrite {
    LOADER_OVERWRITE_KNOWN,
    LOADER_OVERWRITE_UNREAD,
    LOADER_OVERWRITE_UNNAMED
};

static int requiredArchiveAllows(const char* plugin, const char* wanted,
                                 int* unknown) {
    int index = -1;
    for (int i = 0; i < global_archiveCount; ++i)
        if (!global_archives[i].isPacked && strcmp(global_archives[i].name, wanted) == 0) {
            index = i;
            break;
        }
    if (index < 0) {
        wchar_t* wantedWide = nullptr;
        const int need = MultiByteToWideChar(CP_UTF8, 0, wanted, -1, nullptr, 0);
        if (need > 0) wantedWide = (wchar_t*)malloc(sizeof(wchar_t) * (size_t)need);
        wchar_t path[fiosPathMost + 1];
        wchar_t found[fiosPathMost + 1];
        found[0] = 0;
        const size_t length = wcslen(global_modsFolderWide);
        if (wantedWide && MultiByteToWideChar(CP_UTF8, 0, wanted, -1, wantedWide,
                                              need)
            && length && length < fiosPathMost) {
            memcpy(path, global_modsFolderWide, (length + 1) * sizeof(wchar_t));
            searchForArchives(path, length, fiosPathMost + 1, 0, wantedWide, 0,
                              found, fiosPathMost + 1, addArchive);
        }
        free(wantedWide);
        char* foundText = found[0] ? utf8Copy(found) : nullptr;
        if (foundText)
            writeLog("%-20s NOT STARTED: it needs the archive %s, which lies only "
                     "in a folder named disabled (%s)", plugin, wanted, foundText);
        else
            writeLog("%-20s NOT STARTED: it needs the archive %s, which is not in "
                     "Mods", plugin, wanted);
        free(foundText);
        return 0;
    }
    const ModsArchive* archive = &global_archives[index];
    if (archive->problem) {
        writeLog("%-20s NOT STARTED: it needs the archive %s, which will not be "
                 "mounted: %s", plugin, archive->gamePath, archive->problem);
        return 0;
    }
    wchar_t ndFound[MAX_PATH];
    const int ndMounts = !inPartOne()
                      && findNdModLoader(0, ndFound, MAX_PATH) == ndModLoaderRunning;
    if (!ndMounts && !global_archiveHookPlaced) {
        writeLog("%-20s NOT STARTED: it needs the archive %s, which will not be "
                 "mounted: %s", plugin, archive->gamePath,
                 global_archiveHookFailure[0] ? global_archiveHookFailure
                 : "the game's archive mount is not hooked");
        return 0;
    }
    ArchiveFiles* mine = filesOfArchive(index);
    if (!mine) {
        writeLog("%-20s NOT STARTED: it needs the archive %s, and no memory was "
                 "left to compare it with the archives after it", plugin,
                 archive->gamePath);
        return 0;
    }
    if (mine->problem) {
        writeLog("%-20s NOT STARTED: it needs the archive %s, which could not be "
                 "compared with the archives after it: %s", plugin,
                 archive->gamePath, mine->problem);
        return 0;
    }
    for (int later = 0; later < global_archiveCount; ++later) {
        const ModsArchive* other = &global_archives[later];
        if (later == index || other->problem || other->isSharedEdits) continue;
        if (later < index && !(ndMounts && other->isPacked)) continue;
        ArchiveFiles* theirs = filesOfArchive(later);
        if (!theirs || theirs->problem) {
            if (!unknown[later]) unknown[later] = LOADER_OVERWRITE_UNREAD;
            continue;
        }
        const char* names[sharedFilesNamed];
        const int shared = sharedFiles(mine, theirs, names);
        if (shared == 0) continue;
        if (shared < 0) {
            if (!unknown[later]) unknown[later] = LOADER_OVERWRITE_UNNAMED;
            continue;
        }
        char list[1024];
        size_t used = 0;
        list[0] = 0;
        for (int i = 0; i < shared && i < sharedFilesNamed; ++i) {
            const int wrote = _snprintf_s(list + used, sizeof(list) - used,
                                          _TRUNCATE, "%s%s", i ? ", " : "",
                                          names[i] ? names[i]
                                          : "a file whose name is not known");
            if (wrote < 0) break;
            used += (size_t)wrote;
        }
        writeLog("%-20s NOT STARTED: it needs the archive %s, which %s, mounted "
                 "after it, overwrites in %d file(s): %s%s", plugin,
                 archive->name, archiveShownName(other), shared, list,
                 shared > sharedFilesNamed ? " and more" : "");
        return 0;
    }
    return 1;
}

static int requiredArchivesAllow(const char* file, const char* folder,
                                 const char* name) {
    char* required = requiredArchivesOf(file, folder, name);
    if (!required) return 1;
    prepareArchives();
    int* unknown = (int*)calloc((size_t)global_archiveCount + 1, sizeof(int));
    if (!unknown) {
        free(required);
        writeLog("%-20s NOT STARTED: no memory was left to check the archives "
                 "it requires", name);
        return 0;
    }
    int allowed = 1;
    char* at = required;
    while (allowed) {
        char* first = at;
        while (*at && *at != ',') ++at;
        const int more = *at == ',';
        char* last = at;
        while (first < last && (*first == ' ' || *first == '\t')) ++first;
        while (last > first && (last[-1] == ' ' || last[-1] == '\t')) --last;
        *last = 0;
        if (first < last) allowed = requiredArchiveAllows(name, first, unknown);
        if (!more) break;
        ++at;
    }
    free(required);
    if (allowed) {
        char list[3072];
        size_t used = 0;
        int more = 0;
        list[0] = 0;
        for (int i = 0; i < global_archiveCount; ++i) {
            if (!unknown[i]) continue;
            const ArchiveFiles* theirs = filesOfArchive(i);
            char one[2048];
            if (unknown[i] == LOADER_OVERWRITE_UNREAD)
                formatInto(one, sizeof(one), "%s (it could not be read: %s)",
                           archiveShownName(&global_archives[i]),
                           theirs && theirs->problem ? theirs->problem
                           : "no memory was left");
            else
                formatInto(one, sizeof(one), "%s (it can be compared only by "
                           "its files' names, and not all of them could be "
                           "read)", archiveShownName(&global_archives[i]));
            const size_t length = strlen(one);
            if (used + length + 3 > sizeof(list)) {
                more = 1;
                break;
            }
            if (used) {
                memcpy(list + used, "; ", 2);
                used += 2;
            }
            memcpy(list + used, one, length + 1);
            used += length;
        }
        if (used)
            writeLog("%-20s passes the check of the archives it requires, "
                     "though whether these archives mounted after them "
                     "overwrite them is not known: %s%s", name, list,
                     more ? "; and more" : "");
    }
    free(unknown);
    return allowed;
}




static const char* const listenerUpdateSignature =
    "void __cdecl ScriptManager::ListenerUpdate(void)";

static volatile LONG global_pluginsLoaded = 0;

static void loadPluginsOnce() {
    if (InterlockedCompareExchange(&global_pluginsLoaded, 1, 0) != 0) return;
    discover();
    passOverOldCopies();
    keepRenamedPlaces();
    moveOldPages();
    carrySceneSkipperSettings();
    orderCandidates();
    if (global_candCount > 1)
        qsort(global_cand, global_candCount, sizeof(Candidate), compareCandidates);
    loadAll();
    forgetArchiveFiles();
}

#define LOADER_GAME_CODE_POLL_MS  100
#define LOADER_GAME_CODE_CAP_MS   120000

static int canRead(const unsigned char* first, size_t size) {
    const unsigned char* at = first;
    const unsigned char* end = first + size;
    if ((uintptr_t)first + size < (uintptr_t)first) return 0;
    const DWORD readable = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY
                         | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE
                         | PAGE_EXECUTE_WRITECOPY;
    while (at < end) {
        MEMORY_BASIC_INFORMATION about;
        if (VirtualQuery(at, &about, sizeof(about)) != sizeof(about)) return 0;
        if (about.State != MEM_COMMIT) return 0;
        if (about.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return 0;
        if (!(about.Protect & readable)) return 0;
        const unsigned char* next = (const unsigned char*)about.BaseAddress
                                  + about.RegionSize;
        if (next <= at) return 0;
        at = next;
    }
    return 1;
}

static int readOnlyDataHas(const char* signature) {
    int found = 0;
    LOADER_GUARD_TRY {
        unsigned char* base = (unsigned char*)global_gameModuleBase;
        IMAGE_DOS_HEADER* dos = (IMAGE_DOS_HEADER*)base;
        IMAGE_NT_HEADERS64* nt = (IMAGE_NT_HEADERS64*)(base + dos->e_lfanew);
        if (base && dos->e_magic == IMAGE_DOS_SIGNATURE
            && nt->Signature == IMAGE_NT_SIGNATURE) {
            const size_t sigLen = strlen(signature);
            IMAGE_SECTION_HEADER* sh = IMAGE_FIRST_SECTION(nt);
            for (int i = 0; i < nt->FileHeader.NumberOfSections && !found; ++i) {
                if (sh[i].Characteristics & IMAGE_SCN_MEM_EXECUTE) continue;
                if (!(sh[i].Characteristics & IMAGE_SCN_MEM_READ)) continue;
                unsigned char* p = base + sh[i].VirtualAddress;
                const size_t n = sh[i].Misc.VirtualSize;
                if (n < sigLen + 1) continue;
                if (!canRead(p, n)) continue;
                for (size_t o = 0; o + sigLen + 1 <= n; ++o)
                    if (p[o] == (unsigned char)signature[0]
                        && memcmp(p + o, signature, sigLen + 1) == 0) {
                        found = 1;
                        break;
                    }
            }
        }
    } LOADER_GUARD_EXCEPT { found = 0; }
    return found;
}

static void noteGameCodeInPlace(int check, ULONGLONG waitedMs) {
#if LOADER_BETA_LINES
    writeLog("Endure and Survive: Universal Mod Loader " LOADER_VERSION " in "
             "%s, process %lu: the game's code was in place at check %d, %llu "
             "ms into the wait",
             global_exeName, GetCurrentProcessId(), check,
             (unsigned long long)waitedMs);
#else
    (void)check;
    (void)waitedMs;
#endif
}

static int waitForGameCode() {
    const ULONGLONG began = GetTickCount64();
    const int checks = LOADER_GAME_CODE_CAP_MS / LOADER_GAME_CODE_POLL_MS;
    for (int check = 1; check <= checks; ++check) {
        if (readOnlyDataHas(listenerUpdateSignature)) {
            noteGameCodeInPlace(check, GetTickCount64() - began);
            return 1;
        }
        Sleep(LOADER_GAME_CODE_POLL_MS);
    }
    return 0;
}

static const char* protectionName(DWORD protect) {
    switch (protect & 0xFF) {
        case PAGE_NOACCESS:          return "no access";
        case PAGE_READONLY:          return "read";
        case PAGE_READWRITE:         return "read-write";
        case PAGE_WRITECOPY:         return "read-write (copy on write)";
        case PAGE_EXECUTE:           return "execute";
        case PAGE_EXECUTE_READ:      return "execute-read";
        case PAGE_EXECUTE_READWRITE: return "execute-read-write";
        case PAGE_EXECUTE_WRITECOPY: return "execute-read-write (copy on write)";
        default:                     return "an unknown protection";
    }
}

static void logSections(const char* lead) {
    char line[1024];
    size_t used = 0;
    line[0] = 0;
    LOADER_GUARD_TRY {
        unsigned char* base = (unsigned char*)global_gameModuleBase;
        IMAGE_DOS_HEADER* dos = (IMAGE_DOS_HEADER*)base;
        IMAGE_NT_HEADERS64* nt = (IMAGE_NT_HEADERS64*)(base + dos->e_lfanew);
        IMAGE_SECTION_HEADER* sh = IMAGE_FIRST_SECTION(nt);
        for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
            char name[9];
            memcpy(name, sh[i].Name, 8);
            name[8] = 0;
            MEMORY_BASIC_INFORMATION about;
            memset(&about, 0, sizeof(about));
            const char* state = "not readable";
            const char* guard = "";
            if (VirtualQuery(base + sh[i].VirtualAddress, &about, sizeof(about))
                == sizeof(about)) {
                if (about.State == MEM_COMMIT) {
                    state = protectionName(about.Protect);
                    if (about.Protect & PAGE_GUARD) guard = ", guarded";
                } else if (about.State == MEM_RESERVE) {
                    state = "reserved, not committed";
                } else {
                    state = "free";
                }
            }
            const int wrote = _snprintf_s(line + used, sizeof(line) - used,
                                          _TRUNCATE, "%s%s %s%s",
                                          used ? "; " : "", name, state, guard);
            if (wrote < 0) break;
            used += (size_t)wrote;
        }
    } LOADER_GUARD_EXCEPT { }
    writeLog("%sits sections now: %s", lead,
             line[0] ? line : "(its header could not be read)");
}

static const DWORD hostingPollMs = 10;

static const wchar_t* const ultimateAsiLoaderFolders[] = {
    L"", L"\\scripts", L"\\plugins", L"\\update"
};

static volatile LONG global_hostingAllowed = 0;
static volatile LONG global_hostingBegun = 0;
static volatile LONG global_hostingFinished = 0;

typedef void (*HostedStartFunction)();

static void wideToUtf8(const wchar_t* text, char* out, size_t room) {
    if (!WideCharToMultiByte(CP_UTF8, 0, text, -1, out, (int)room, nullptr,
                             nullptr))
        out[0] = 0;
}

static HostedFile* addHostedFile() {
    if (global_hostedFileCount == global_hostedFileRoom) {
        const int room = global_hostedFileRoom ? global_hostedFileRoom * 2 : 16;
        HostedFile* grown = (HostedFile*)realloc(global_hostedFiles,
                                                 sizeof(HostedFile) * (size_t)room);
        if (!grown) return nullptr;
        global_hostedFiles = grown;
        global_hostedFileRoom = room;
    }
    HostedFile* added = &global_hostedFiles[global_hostedFileCount++];
    memset(added, 0, sizeof(*added));
    added->listedAt = INT32_MAX;
    return added;
}

static void windowsErrorTextUtf8(DWORD error, char* out, size_t room) {
    char text[256];
    windowsErrorText(error, text, sizeof(text));
    if (!ansiToUtf8(text, out, room)) formatInto(out, room, "%s", text);
}

static void hostingSearchFailed(const char* folderText, DWORD error) {
    char text[768];
    windowsErrorTextUtf8(error, text, sizeof(text));
    writeLog(LOADER_TAG_HOSTED "the folder %s is not searched for .asi mods "
             "(Windows error %lu: %s)", folderText, error, text);
}

static void listHostedFilesIn(const wchar_t* folderName) {
    char folderText[MAX_PATH * 3];
    wideToUtf8(folderName, folderText, sizeof(folderText));
    wchar_t folderPath[MAX_PATH], pattern[MAX_PATH];
    if (_snwprintf_s(folderPath, MAX_PATH, _TRUNCATE, L"%s\\%s",
                     global_modsFolderWide, folderName) < 0
        || _snwprintf_s(pattern, MAX_PATH, _TRUNCATE, L"%s\\*.asi", folderPath) < 0) {
        hostingSearchFailed(folderText, ERROR_FILENAME_EXCED_RANGE);
        return;
    }
    WIN32_FIND_DATAW entry;
    const HANDLE search = FindFirstFileExW(pattern, FindExInfoBasic, &entry,
                                           FindExSearchNameMatch, nullptr, 0);
    if (search == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND)
            hostingSearchFailed(folderText, error);
        return;
    }
    do {
        if (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        const size_t nameLength = wcslen(entry.cFileName);
        if (nameLength <= 4
            || !wideNamesMatch(entry.cFileName + nameLength - 4, L".asi"))
            continue;
        char fileText[MAX_PATH * 3];
        wideToUtf8(entry.cFileName, fileText, sizeof(fileText));
        if (sameName(fileText, ownAsiName) || sameName(fileText, loaderAsiName)) {
            writeLog("%s in %s is passed over: it is a copy of the loader, not "
                     "a plugin", fileText, folderText);
            continue;
        }
        HostedFile* added = addHostedFile();
        if (!added) {
            writeLog(LOADER_TAG_HOSTED "%s\\%s is not loaded: no memory was "
                     "left to list it", folderText, fileText);
            continue;
        }
        wcscpy_s(added->folderPath, MAX_PATH, folderPath);
        wcscpy_s(added->file, MAX_PATH, entry.cFileName);
        if (_snwprintf_s(added->path, MAX_PATH, _TRUNCATE, L"%s\\%s", folderPath,
                         entry.cFileName) < 0)
            added->path[0] = 0;
        memcpy(added->folderText, folderText, sizeof(folderText));
        memcpy(added->fileText, fileText, sizeof(fileText));
    } while (FindNextFileW(search, &entry));
    FindClose(search);
}

static void listHostedFiles() {
    wchar_t pattern[MAX_PATH];
    if (_snwprintf_s(pattern, MAX_PATH, _TRUNCATE, L"%s\\*",
                     global_modsFolderWide) < 0) {
        hostingSearchFailed("Mods", ERROR_FILENAME_EXCED_RANGE);
        return;
    }
    WIN32_FIND_DATAW entry;
    const HANDLE search = FindFirstFileExW(pattern, FindExInfoBasic, &entry,
                                           FindExSearchNameMatch, nullptr, 0);
    if (search == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND)
            hostingSearchFailed("Mods", error);
        return;
    }
    do {
        const wchar_t* name = entry.cFileName;
        if (!(entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        if (wcscmp(name, L".") == 0 || wcscmp(name, L"..") == 0) continue;
        if (wideNamesMatch(name, ownFolderNameWide)
            || wideNamesMatch(name, oldOwnFolderNameWide)
            || wideNamesMatch(name, looseFilesName))
            continue;
        listHostedFilesIn(name);
    } while (FindNextFileW(search, &entry));
    FindClose(search);
}

static int compareHostedFiles(const void* pa, const void* pb) {
    const HostedFile* a = (const HostedFile*)pa;
    const HostedFile* b = (const HostedFile*)pb;
    if (a->listedAt != b->listedAt) return a->listedAt < b->listedAt ? -1 : 1;
    const int byFile = compareFileNames(a->file, b->file);
    return byFile ? byFile : compareFileNames(a->folderPath, b->folderPath);
}

static int32_t hostedFilePlace(const HostedFile* file, const NameList* list) {
    const int32_t place = placeInLoadOrder(list, file->fileText, 0);
    return place != INT32_MAX ? place : placeInLoadOrder(list, file->folderText, 0);
}

static void orderHostedFiles() {
    const int count = global_hostedFileCount;
    if (!count) return;
    NameList list;
    const char* const otherwise = "the .asi mods load in alphabetical order of "
                                  "their file names and none is added to it";
    const int read = readLoadOrder(&list, 0, nullptr, nullptr, nullptr, 0,
                                   otherwise);
    const char** missing = read
        ? (const char**)malloc(sizeof(char*) * (size_t)count) : nullptr;
    int missingCount = 0, unlisted = 0;
    for (int i = 0; i < count; ++i) {
        HostedFile* file = &global_hostedFiles[i];
        file->listedAt = hostedFilePlace(file, &list);
        if (file->listedAt != INT32_MAX) continue;
        ++unlisted;
        if (missing) missing[missingCount++] = file->fileText;
    }
    freeNameList(&list);
    if (read && !missing && unlisted)
        writeLog("LOAD ORDER the .asi mods %s does not name were not added to "
                 "it: no memory was left", global_loadorderPath);
    if (missingCount) {
        qsort(missing, (size_t)missingCount, sizeof(missing[0]), compareUtf8Names);
        addToLoadOrder(missing, missingCount, 0, ".asi mod");
        if (readLoadOrder(&list, 0, nullptr, nullptr, nullptr, 0, otherwise))
            for (int i = 0; i < count; ++i)
                if (global_hostedFiles[i].listedAt == INT32_MAX)
                    global_hostedFiles[i].listedAt =
                        hostedFilePlace(&global_hostedFiles[i], &list);
        freeNameList(&list);
    }
    free(missing);
    if (count > 1)
        qsort(global_hostedFiles, (size_t)count, sizeof(HostedFile),
              compareHostedFiles);
}

static void keepHostedFolders() {
    for (int i = 0; i < global_hostedFileCount; ++i) {
        HostedFile* file = &global_hostedFiles[i];
        int kept = 0;
        for (int k = 0; k < global_hostedFolderCount && !kept; ++k)
            kept = wideNamesMatch(global_hostedFolders[k], file->folderPath);
        if (kept) continue;
        if (global_hostedFolderCount < LOADER_MAX_HOSTED_FOLDERS) {
            wcscpy_s(global_hostedFolders[global_hostedFolderCount++], MAX_PATH,
                     file->folderPath);
            continue;
        }
        formatInto(file->reason, sizeof(file->reason), "the loader keeps the "
                   "files of at most %d .asi mod folders apart",
                   LOADER_MAX_HOSTED_FOLDERS);
        int met = 0;
        for (int k = 0; k < i && !met; ++k)
            met = wideNamesMatch(global_hostedFiles[k].folderPath, file->folderPath);
        if (!met)
            writeLog(LOADER_TAG_HOSTED "%s is not loaded: %s", file->folderText,
                     file->reason);
    }
}

static int findCopyForUltimateAsiLoader(const wchar_t* fileName, wchar_t* out) {
    wchar_t gameFolder[MAX_PATH];
    const DWORD length = GetModuleFileNameW(nullptr, gameFolder, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return 0;
    wchar_t* slash = wcsrchr(gameFolder, L'\\');
    if (!slash) return 0;
    *slash = 0;
    for (const wchar_t* below : ultimateAsiLoaderFolders) {
        if (_snwprintf_s(out, MAX_PATH, _TRUNCATE, L"%s%s\\%s", gameFolder, below,
                         fileName) < 0)
            continue;
        const DWORD attributes = GetFileAttributesW(out);
        if (attributes != INVALID_FILE_ATTRIBUTES
            && !(attributes & FILE_ATTRIBUTE_DIRECTORY))
            return 1;
    }
    return 0;
}

static int hostedFileHasCopy(HostedFile* file, int ultimateAsiLoader) {
    wchar_t copy[MAX_PATH];
    const char* how = nullptr;
    const HMODULE loaded = GetModuleHandleW(file->file);
    int itself = 0;
    if (loaded) {
        wchar_t longLoaded[MAX_PATH], longFile[MAX_PATH];
        const DWORD loadedLength = GetModuleFileNameW(loaded, copy, MAX_PATH);
        if (loadedLength && loadedLength < MAX_PATH
            && GetLongPathNameW(copy, longLoaded, MAX_PATH)
            && GetLongPathNameW(file->path, longFile, MAX_PATH))
            itself = wideNamesMatch(longLoaded, longFile);
    }
    if (loaded && !itself) {
        const DWORD length = GetModuleFileNameW(loaded, copy, MAX_PATH);
        if (length == 0 || length >= MAX_PATH)
            wcscpy_s(copy, MAX_PATH, file->file);
        how = "already loaded";
    } else if (ultimateAsiLoader && findCopyForUltimateAsiLoader(file->file, copy)) {
        how = "loaded by Ultimate ASI Loader";
    } else {
        return 0;
    }
    char copyText[MAX_PATH * 3];
    wideToUtf8(copy, copyText, sizeof(copyText));
    formatInto(file->reason, sizeof(file->reason), "a copy, %s, is %s, and two "
               "copies would hook the game twice. Remove one of the two", copyText,
               how);
    writeLog(LOADER_TAG_HOSTED "%s\\%s is not loaded: %s", file->folderText,
             file->fileText, file->reason);
    return 1;
}

static const char* hostedFailureExplained(DWORD error) {
    switch (error) {
        case ERROR_MOD_NOT_FOUND:
            return "a DLL it needs was not found in its own folder or in "
                   "Windows' folders";
        case ERROR_BAD_EXE_FORMAT:
            return "it is not a 64-bit program";
        case ERROR_DLL_INIT_FAILED:
            return "its own start-up refused to run in this program";
        default:
            return nullptr;
    }
}

static void noteHostedLoadFailure(HostedFile* file, DWORD error) {
    char textUtf8[768];
    windowsErrorTextUtf8(error, textUtf8, sizeof(textUtf8));
    const char* explained = hostedFailureExplained(error);
    writeLog(LOADER_TAG_HOSTED "%s\\%s FAILED to load (Windows error %lu: %s)%s%s",
             file->folderText, file->fileText, error, textUtf8,
             explained ? ": " : "", explained ? explained : "");
    if (explained) formatInto(file->reason, sizeof(file->reason), "%s", explained);
    else formatInto(file->reason, sizeof(file->reason), "Windows error %lu: %s",
                    error, textUtf8);
}

static int callHostedStart(HostedStartFunction function, const char* name) {
    int finished = 0;
    __try {
        function();
        finished = 1;
    } __except (LoaderDescribeFault(nullptr, GetExceptionInformation(), name,
                                    "running its InitializeASI")) { finished = 0; }
    return finished;
}

static int pathFitsCodePage(const wchar_t* path) {
    char ansi[MAX_PATH];
    BOOL replaced = FALSE;
    return WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, path, -1, ansi,
                               MAX_PATH, nullptr, &replaced)
        && !replaced;
}

#define LOADER_STAND_IN_CALLS       248
#define LOADER_STAND_IN_EXTRA       2048
#define LOADER_STAND_IN_STUBS       (LOADER_MAX_HOSTED_FOLDERS * LOADER_STAND_IN_CALLS \
                                     + LOADER_STAND_IN_EXTRA)
#define LOADER_STAND_IN_STUB_BYTES  11
#define LOADER_PATH_SMALL           520
#define LOADER_PATH_LONG_FROM       248
#define LOADER_PATH_MOST            32767
#define LOADER_PLACEMENT_NOTES      256
#define LOADER_SEEN_PATHS           8192
#define LOADER_DELAYED_DLLS         64
#define LOADER_DELAYED_NAME_ROOM    64
#define LOADER_FOLDER_FORMS         4
#define LOADER_GAME_FORMS           3
#define LOADER_CALL_NAMES_MOST      3
#define LOADER_ARGUMENTS_PASSED     8
#define LOADER_DLL_NOTICE_LOADED    1
#define LOADER_NO_ARGUMENT          255

extern "C" const uint8_t standInStubs[];
extern "C" const uint8_t standInStubsEnd[];

enum StandInFamily {
    LOADER_FAMILY_NONE,
    LOADER_FAMILY_SYSTEM,
    LOADER_FAMILY_RUNTIME,
    LOADER_FAMILY_LIBRARY
};

enum StandInKind {
    LOADER_KIND_PASS_ON,
    LOADER_KIND_NAMES,
    LOADER_KIND_CREATE_FILE,
    LOADER_KIND_CREATE_FILE_2,
    LOADER_KIND_FILE_MODE,
    LOADER_KIND_LOW_OPEN,
    LOADER_KIND_LIBRARY_OPEN,
    LOADER_KIND_SYMBOLIC_LINK,
    LOADER_KIND_PROFILE,
    LOADER_KIND_FIND_FIRST,
    LOADER_KIND_FIND_NEXT,
    LOADER_KIND_FIND_CLOSE,
    LOADER_KIND_RUNTIME_FIND_FIRST,
    LOADER_KIND_RUNTIME_FIND_NEXT,
    LOADER_KIND_RUNTIME_FIND_CLOSE,
    LOADER_KIND_SET_INFORMATION,
    LOADER_KIND_LOAD_LIBRARY,
    LOADER_KIND_GET_PROCEDURE,
    LOADER_KIND_CURRENT_DIRECTORY,
    LOADER_KIND_TRACKED
};

enum TrackedOperation {
    LOADER_TRACKED_READ_FILE,
    LOADER_TRACKED_READ_FILE_EX,
    LOADER_TRACKED_WRITE_FILE,
    LOADER_TRACKED_WRITE_FILE_EX,
    LOADER_TRACKED_SET_POINTER,
    LOADER_TRACKED_SET_POINTER_EX,
    LOADER_TRACKED_GET_SIZE,
    LOADER_TRACKED_GET_SIZE_EX,
    LOADER_TRACKED_GET_INFORMATION,
    LOADER_TRACKED_GET_INFORMATION_EX,
    LOADER_TRACKED_SET_END,
    LOADER_TRACKED_FLUSH_HANDLE,
    LOADER_TRACKED_CLOSE_HANDLE,
    LOADER_TRACKED_DUPLICATE,
    LOADER_TRACKED_MAPPING,
    LOADER_TRACKED_MAP_VIEW,
    LOADER_TRACKED_UNMAP,
    LOADER_TRACKED_FLUSH_VIEW,
    LOADER_TRACKED_UNSUPPORTED,
    LOADER_TRACKED_FREAD,
    LOADER_TRACKED_FWRITE,
    LOADER_TRACKED_FGETC,
    LOADER_TRACKED_FPUTC,
    LOADER_TRACKED_FGETS,
    LOADER_TRACKED_FPUTS,
    LOADER_TRACKED_UNGETC,
    LOADER_TRACKED_FGETWC,
    LOADER_TRACKED_FPUTWC,
    LOADER_TRACKED_FGETWS,
    LOADER_TRACKED_FPUTWS,
    LOADER_TRACKED_UNGETWC,
    LOADER_TRACKED_VFPRINTF,
    LOADER_TRACKED_VFPRINTF_P,
    LOADER_TRACKED_VFWPRINTF,
    LOADER_TRACKED_VFWPRINTF_P,
    LOADER_TRACKED_VFSCANF,
    LOADER_TRACKED_FSEEK,
    LOADER_TRACKED_FSEEK64,
    LOADER_TRACKED_FTELL,
    LOADER_TRACKED_FTELL64,
    LOADER_TRACKED_FGETPOS,
    LOADER_TRACKED_FSETPOS,
    LOADER_TRACKED_REWIND,
    LOADER_TRACKED_FFLUSH,
    LOADER_TRACKED_FCLOSE,
    LOADER_TRACKED_SETVBUF,
    LOADER_TRACKED_FEOF,
    LOADER_TRACKED_FERROR,
    LOADER_TRACKED_CLEARERR,
    LOADER_TRACKED_FDOPEN,
    LOADER_TRACKED_READ,
    LOADER_TRACKED_WRITE,
    LOADER_TRACKED_LSEEK,
    LOADER_TRACKED_LSEEK64,
    LOADER_TRACKED_TELL,
    LOADER_TRACKED_TELL64,
    LOADER_TRACKED_CHSIZE,
    LOADER_TRACKED_CHSIZE_S,
    LOADER_TRACKED_FILELENGTH,
    LOADER_TRACKED_FILELENGTH64,
    LOADER_TRACKED_COMMIT,
    LOADER_TRACKED_CLOSE,
    LOADER_TRACKED_FREAD_S,
    LOADER_TRACKED_FSTAT32,
    LOADER_TRACKED_FSTAT32I64,
    LOADER_TRACKED_FSTAT64,
    LOADER_TRACKED_FSTAT64I32
};

enum StandInFailure {
    LOADER_FAILS_FALSE,
    LOADER_FAILS_HANDLE,
    LOADER_FAILS_HRESULT,
    LOADER_FAILS_ATTRIBUTES,
    LOADER_FAILS_NULL,
    LOADER_FAILS_MINUS_ONE,
    LOADER_FAILS_ERROR_NUMBER
};

enum NameUse {
    LOADER_USE_READ,
    LOADER_USE_WRITE,
    LOADER_USE_KEEP,
    LOADER_USE_DELETE,
    LOADER_USE_MOVE_SOURCE,
    LOADER_USE_LINK_TARGET,
    LOADER_USE_CHANGE,
    LOADER_USE_TRUNCATE,
    LOADER_USE_DELETE_ON_CLOSE,
    LOADER_USE_KEEP_DELETABLE,
    LOADER_USE_FOLDER,
    LOADER_USE_REMOVE_FOLDER
};

enum PathPlace {
    LOADER_PLACE_SAME,
    LOADER_PLACE_OUTSIDE,
    LOADER_PLACE_ABOVE_GAME_INI,
    LOADER_PLACE_MODS,
    LOADER_PLACE_DATA,
    LOADER_PLACE_OTHER
};

enum ProfileShape {
    LOADER_PROFILE_READ_STRING,
    LOADER_PROFILE_READ_NUMBER,
    LOADER_PROFILE_READ_SECTION,
    LOADER_PROFILE_READ_SECTION_NAMES,
    LOADER_PROFILE_READ_STRUCT,
    LOADER_PROFILE_WRITE_STRING,
    LOADER_PROFILE_WRITE_SECTION,
    LOADER_PROFILE_WRITE_STRUCT
};

enum RuntimeFindData {
    LOADER_FIND_DATA_32,
    LOADER_FIND_DATA_32_LARGE,
    LOADER_FIND_DATA_64_SMALL,
    LOADER_FIND_DATA_64
};

struct StandInCall {
    const char* name;
    const char* wideTwin;
    uint8_t     family;
    uint8_t     kind;
    uint8_t     failure;
    uint8_t     argumentCount;
    uint8_t     narrow;
    uint8_t     nameCount;
    uint8_t     nameAt[LOADER_CALL_NAMES_MOST];
    uint8_t     nameUse[LOADER_CALL_NAMES_MOST];
    uint8_t     extraAt;
    uint8_t     outAt;
    uint8_t     shape;
};

#define LOADER_CALL_ROW(name, twin, family, kind, failure, count, narrow, names, at0,  \
                        use0, at1, use1, at2, use2, extra, out, shape)                 \
    { name, twin, family, kind, failure, count, narrow, names, { at0, at1, at2 },      \
      { use0, use1, use2 }, extra, out, shape }

#define LOADER_PASS_ON(family, name, count)                                            \
    LOADER_CALL_ROW(name, nullptr, family, LOADER_KIND_PASS_ON, LOADER_FAILS_FALSE,    \
                    count, 0, 0, 0, 0, 0, 0, 0, 0, LOADER_NO_ARGUMENT,                 \
                    LOADER_NO_ARGUMENT, 0)

#define LOADER_TRACKED(family, name, count, operation)                                 \
    LOADER_CALL_ROW(name, nullptr, family, LOADER_KIND_TRACKED, LOADER_FAILS_FALSE,    \
                    count, 0, 0, 0, 0, 0, 0, 0, 0, LOADER_NO_ARGUMENT,                 \
                    LOADER_NO_ARGUMENT, operation)

#define LOADER_SINGLE(family, name, kind, failure, count, names, at0, use0, at1, use1, \
                      extra, shape)                                                    \
    LOADER_CALL_ROW(name, nullptr, family, kind, failure, count, 0, names, at0, use0,  \
                    at1, use1, 0, 0, extra, LOADER_NO_ARGUMENT, shape)

#define LOADER_WINDOWS_PAIR(stem, kind, failure, count, names, at0, use0, at1, use1,   \
                            at2, use2, extra, shape)                                   \
    LOADER_CALL_ROW(#stem "A", #stem "W", LOADER_FAMILY_SYSTEM, kind, failure, count,  \
                    1, names, at0, use0, at1, use1, at2, use2, extra,                  \
                    LOADER_NO_ARGUMENT, shape),                                        \
    LOADER_CALL_ROW(#stem "W", nullptr, LOADER_FAMILY_SYSTEM, kind, failure, count,    \
                    0, names, at0, use0, at1, use1, at2, use2, extra,                  \
                    LOADER_NO_ARGUMENT, shape)

#define LOADER_WINDOWS_TEXTS(narrowName, wideName, kind, failure, count, names, at0,   \
                             use0, at1, use1, shape)                                   \
    LOADER_CALL_ROW(narrowName, wideName, LOADER_FAMILY_SYSTEM, kind, failure, count,  \
                    1, names, at0, use0, at1, use1, 0, 0, LOADER_NO_ARGUMENT,          \
                    LOADER_NO_ARGUMENT, shape),                                        \
    LOADER_CALL_ROW(wideName, nullptr, LOADER_FAMILY_SYSTEM, kind, failure, count,     \
                    0, names, at0, use0, at1, use1, 0, 0, LOADER_NO_ARGUMENT,          \
                    LOADER_NO_ARGUMENT, shape)

#define LOADER_WINDOWS_ONE(stem, failure, count, at0, use0)                            \
    LOADER_WINDOWS_TEXTS(#stem "A", #stem "W", LOADER_KIND_NAMES, failure, count, 1,   \
                         at0, use0, 0, 0, 0)

#define LOADER_WINDOWS_TWO(stem, failure, count, at0, use0, at1, use1)                 \
    LOADER_WINDOWS_TEXTS(#stem "A", #stem "W", LOADER_KIND_NAMES, failure, count, 2,   \
                         at0, use0, at1, use1, 0)

#define LOADER_PROFILE(stem, shape, failure, count, at0, use0)                         \
    LOADER_WINDOWS_TEXTS(#stem "A", #stem "W", LOADER_KIND_PROFILE, failure, count, 1, \
                         at0, use0, 0, 0, shape)

#define LOADER_RUNTIME_PAIR(narrowName, wideName, kind, failure, count, names, at0,    \
                            use0, at1, use1, extra, out, shape)                        \
    LOADER_CALL_ROW(narrowName, wideName, LOADER_FAMILY_RUNTIME, kind, failure, count, \
                    1, names, at0, use0, at1, use1, 0, 0, extra, out, shape),          \
    LOADER_CALL_ROW(wideName, nullptr, LOADER_FAMILY_RUNTIME, kind, failure, count,    \
                    0, names, at0, use0, at1, use1, 0, 0, extra, out, shape)

#define LOADER_RUNTIME_ONE(narrowName, wideName, failure, count, use0)                 \
    LOADER_RUNTIME_PAIR(narrowName, wideName, LOADER_KIND_NAMES, failure, count, 1, 0, \
                        use0, 0, 0, LOADER_NO_ARGUMENT, LOADER_NO_ARGUMENT, 0)

#define LOADER_RUNTIME_FIND(first, wideFirst, next, wideNext, data)                    \
    LOADER_RUNTIME_PAIR(first, wideFirst, LOADER_KIND_RUNTIME_FIND_FIRST,              \
                        LOADER_FAILS_MINUS_ONE, 2, 1, 0, LOADER_USE_READ, 0, 0, 1,     \
                        LOADER_NO_ARGUMENT, data),                                     \
    LOADER_RUNTIME_PAIR(next, wideNext, LOADER_KIND_RUNTIME_FIND_NEXT,                 \
                        LOADER_FAILS_MINUS_ONE, 2, 0, 0, 0, 0, 0, 1,                   \
                        LOADER_NO_ARGUMENT, data)

static const StandInCall standInCalls[] = {
    LOADER_WINDOWS_PAIR(CreateFile, LOADER_KIND_CREATE_FILE, LOADER_FAILS_HANDLE, 7, 1,
                        0, LOADER_USE_READ, 0, 0, 0, 0, LOADER_NO_ARGUMENT, 0),
    LOADER_SINGLE(LOADER_FAMILY_SYSTEM, "CreateFile2", LOADER_KIND_CREATE_FILE_2,
                  LOADER_FAILS_HANDLE, 5, 1, 0, LOADER_USE_READ, 0, 0,
                  LOADER_NO_ARGUMENT, 0),
    LOADER_WINDOWS_ONE(CreateDirectory, LOADER_FAILS_FALSE, 2, 0, LOADER_USE_FOLDER),
    LOADER_WINDOWS_TWO(CreateDirectoryEx, LOADER_FAILS_FALSE, 3, 0, LOADER_USE_READ, 1,
                       LOADER_USE_FOLDER),
    LOADER_WINDOWS_ONE(RemoveDirectory, LOADER_FAILS_FALSE, 1, 0, LOADER_USE_REMOVE_FOLDER),
    LOADER_WINDOWS_ONE(DeleteFile, LOADER_FAILS_FALSE, 1, 0, LOADER_USE_DELETE),
    LOADER_WINDOWS_TWO(MoveFile, LOADER_FAILS_FALSE, 2, 0, LOADER_USE_MOVE_SOURCE, 1,
                       LOADER_USE_WRITE),
    LOADER_WINDOWS_TWO(MoveFileEx, LOADER_FAILS_FALSE, 3, 0, LOADER_USE_MOVE_SOURCE, 1,
                       LOADER_USE_WRITE),
    LOADER_WINDOWS_TWO(MoveFileWithProgress, LOADER_FAILS_FALSE, 5, 0,
                       LOADER_USE_MOVE_SOURCE, 1, LOADER_USE_WRITE),
    LOADER_WINDOWS_PAIR(ReplaceFile, LOADER_KIND_NAMES, LOADER_FAILS_FALSE, 6, 3, 0,
                        LOADER_USE_CHANGE, 1, LOADER_USE_MOVE_SOURCE, 2, LOADER_USE_WRITE,
                        LOADER_NO_ARGUMENT, 0),
    LOADER_WINDOWS_TWO(CopyFile, LOADER_FAILS_FALSE, 3, 0, LOADER_USE_READ, 1,
                       LOADER_USE_WRITE),
    LOADER_WINDOWS_TWO(CopyFileEx, LOADER_FAILS_FALSE, 6, 0, LOADER_USE_READ, 1,
                       LOADER_USE_WRITE),
    LOADER_SINGLE(LOADER_FAMILY_SYSTEM, "CopyFile2", LOADER_KIND_NAMES,
                  LOADER_FAILS_HRESULT, 3, 2, 0, LOADER_USE_READ, 1, LOADER_USE_WRITE,
                  LOADER_NO_ARGUMENT, 0),
    LOADER_WINDOWS_TWO(CreateHardLink, LOADER_FAILS_FALSE, 3, 0, LOADER_USE_WRITE, 1,
                       LOADER_USE_LINK_TARGET),
    LOADER_WINDOWS_PAIR(CreateSymbolicLink, LOADER_KIND_SYMBOLIC_LINK, LOADER_FAILS_FALSE,
                        3, 2, 0, LOADER_USE_WRITE, 1, LOADER_USE_LINK_TARGET, 0, 0,
                        LOADER_NO_ARGUMENT, 0),
    LOADER_WINDOWS_ONE(GetFileAttributes, LOADER_FAILS_ATTRIBUTES, 1, 0, LOADER_USE_READ),
    LOADER_WINDOWS_ONE(GetFileAttributesEx, LOADER_FAILS_FALSE, 3, 0, LOADER_USE_READ),
    LOADER_WINDOWS_ONE(SetFileAttributes, LOADER_FAILS_FALSE, 2, 0, LOADER_USE_CHANGE),
    LOADER_WINDOWS_PAIR(FindFirstFile, LOADER_KIND_FIND_FIRST, LOADER_FAILS_HANDLE, 2, 1,
                        0, LOADER_USE_READ, 0, 0, 0, 0, 1, 0),
    LOADER_WINDOWS_PAIR(FindFirstFileEx, LOADER_KIND_FIND_FIRST, LOADER_FAILS_HANDLE, 6,
                        1, 0, LOADER_USE_READ, 0, 0, 0, 0, 2, 0),
    LOADER_WINDOWS_PAIR(FindNextFile, LOADER_KIND_FIND_NEXT, LOADER_FAILS_FALSE, 2, 0, 0,
                        0, 0, 0, 0, 0, 1, 0),
    LOADER_SINGLE(LOADER_FAMILY_SYSTEM, "FindClose", LOADER_KIND_FIND_CLOSE,
                  LOADER_FAILS_FALSE, 1, 0, 0, 0, 0, 0, LOADER_NO_ARGUMENT, 0),
    LOADER_PROFILE(GetPrivateProfileString, LOADER_PROFILE_READ_STRING, LOADER_FAILS_FALSE,
                   6, 5, LOADER_USE_READ),
    LOADER_PROFILE(GetPrivateProfileInt, LOADER_PROFILE_READ_NUMBER, LOADER_FAILS_FALSE,
                   4, 3, LOADER_USE_READ),
    LOADER_PROFILE(GetPrivateProfileSection, LOADER_PROFILE_READ_SECTION,
                   LOADER_FAILS_FALSE, 4, 3, LOADER_USE_READ),
    LOADER_PROFILE(GetPrivateProfileSectionNames, LOADER_PROFILE_READ_SECTION_NAMES,
                   LOADER_FAILS_FALSE, 3, 2, LOADER_USE_READ),
    LOADER_PROFILE(GetPrivateProfileStruct, LOADER_PROFILE_READ_STRUCT, LOADER_FAILS_FALSE,
                   5, 4, LOADER_USE_READ),
    LOADER_PROFILE(WritePrivateProfileString, LOADER_PROFILE_WRITE_STRING,
                   LOADER_FAILS_FALSE, 4, 3, LOADER_USE_CHANGE),
    LOADER_PROFILE(WritePrivateProfileSection, LOADER_PROFILE_WRITE_SECTION,
                   LOADER_FAILS_FALSE, 3, 2, LOADER_USE_CHANGE),
    LOADER_PROFILE(WritePrivateProfileStruct, LOADER_PROFILE_WRITE_STRUCT,
                   LOADER_FAILS_FALSE, 5, 4, LOADER_USE_CHANGE),
    LOADER_SINGLE(LOADER_FAMILY_SYSTEM, "SetFileInformationByHandle",
                  LOADER_KIND_SET_INFORMATION, LOADER_FAILS_FALSE, 4, 0, 0, 0, 0, 0,
                  LOADER_NO_ARGUMENT, 0),
    LOADER_WINDOWS_PAIR(LoadLibrary, LOADER_KIND_LOAD_LIBRARY, LOADER_FAILS_NULL, 1, 1, 0,
                        LOADER_USE_READ, 0, 0, 0, 0, LOADER_NO_ARGUMENT, 0),
    LOADER_WINDOWS_PAIR(LoadLibraryEx, LOADER_KIND_LOAD_LIBRARY, LOADER_FAILS_NULL, 3, 1,
                        0, LOADER_USE_READ, 0, 0, 0, 0, 2, 0),
    LOADER_SINGLE(LOADER_FAMILY_SYSTEM, "GetProcAddress", LOADER_KIND_GET_PROCEDURE,
                  LOADER_FAILS_NULL, 2, 0, 0, 0, 0, 0, LOADER_NO_ARGUMENT, 0),
    LOADER_WINDOWS_PAIR(SetCurrentDirectory, LOADER_KIND_CURRENT_DIRECTORY,
                        LOADER_FAILS_FALSE, 1, 1, 0, LOADER_USE_READ, 0, 0, 0, 0,
                        LOADER_NO_ARGUMENT, 0),
    LOADER_WINDOWS_ONE(PathFileExists, LOADER_FAILS_FALSE, 1, 0, LOADER_USE_READ),
    LOADER_WINDOWS_ONE(PathIsDirectory, LOADER_FAILS_FALSE, 1, 0, LOADER_USE_READ),

    LOADER_TRACKED(LOADER_FAMILY_SYSTEM, "ReadFile", 5, LOADER_TRACKED_READ_FILE),
    LOADER_TRACKED(LOADER_FAMILY_SYSTEM, "ReadFileEx", 5, LOADER_TRACKED_READ_FILE_EX),
    LOADER_TRACKED(LOADER_FAMILY_SYSTEM, "WriteFile", 5, LOADER_TRACKED_WRITE_FILE),
    LOADER_TRACKED(LOADER_FAMILY_SYSTEM, "WriteFileEx", 5, LOADER_TRACKED_WRITE_FILE_EX),
    LOADER_TRACKED(LOADER_FAMILY_SYSTEM, "SetFilePointer", 4, LOADER_TRACKED_SET_POINTER),
    LOADER_TRACKED(LOADER_FAMILY_SYSTEM, "SetFilePointerEx", 4, LOADER_TRACKED_SET_POINTER_EX),
    LOADER_TRACKED(LOADER_FAMILY_SYSTEM, "GetFileSize", 2, LOADER_TRACKED_GET_SIZE),
    LOADER_TRACKED(LOADER_FAMILY_SYSTEM, "GetFileSizeEx", 2, LOADER_TRACKED_GET_SIZE_EX),
    LOADER_TRACKED(LOADER_FAMILY_SYSTEM, "GetFileInformationByHandle", 2, LOADER_TRACKED_GET_INFORMATION),
    LOADER_TRACKED(LOADER_FAMILY_SYSTEM, "GetFileInformationByHandleEx", 4, LOADER_TRACKED_GET_INFORMATION_EX),
    LOADER_TRACKED(LOADER_FAMILY_SYSTEM, "SetEndOfFile", 1, LOADER_TRACKED_SET_END),
    LOADER_TRACKED(LOADER_FAMILY_SYSTEM, "FlushFileBuffers", 1, LOADER_TRACKED_FLUSH_HANDLE),
    LOADER_TRACKED(LOADER_FAMILY_SYSTEM, "CloseHandle", 1, LOADER_TRACKED_CLOSE_HANDLE),
    LOADER_TRACKED(LOADER_FAMILY_SYSTEM, "DuplicateHandle", 7, LOADER_TRACKED_DUPLICATE),
    LOADER_TRACKED(LOADER_FAMILY_SYSTEM, "CreateFileMappingA", 6, LOADER_TRACKED_MAPPING),
    LOADER_TRACKED(LOADER_FAMILY_SYSTEM, "CreateFileMappingW", 6, LOADER_TRACKED_MAPPING),
    LOADER_TRACKED(LOADER_FAMILY_SYSTEM, "MapViewOfFile", 5, LOADER_TRACKED_MAP_VIEW),
    LOADER_TRACKED(LOADER_FAMILY_SYSTEM, "MapViewOfFileEx", 6, LOADER_TRACKED_MAP_VIEW),
    LOADER_TRACKED(LOADER_FAMILY_SYSTEM, "UnmapViewOfFile", 1, LOADER_TRACKED_UNMAP),
    LOADER_TRACKED(LOADER_FAMILY_SYSTEM, "FlushViewOfFile", 2, LOADER_TRACKED_FLUSH_VIEW),
    LOADER_TRACKED(LOADER_FAMILY_SYSTEM, "ReadFileScatter", 5, LOADER_TRACKED_UNSUPPORTED),
    LOADER_TRACKED(LOADER_FAMILY_SYSTEM, "WriteFileGather", 5, LOADER_TRACKED_UNSUPPORTED),
    LOADER_TRACKED(LOADER_FAMILY_SYSTEM, "CreateIoCompletionPort", 4, LOADER_TRACKED_UNSUPPORTED),
    LOADER_TRACKED(LOADER_FAMILY_SYSTEM, "BindIoCompletionCallback", 3, LOADER_TRACKED_UNSUPPORTED),
    LOADER_TRACKED(LOADER_FAMILY_SYSTEM, "CreateThreadpoolIo", 4, LOADER_TRACKED_UNSUPPORTED),

    LOADER_RUNTIME_PAIR("fopen", "_wfopen", LOADER_KIND_FILE_MODE, LOADER_FAILS_NULL, 2,
                        1, 0, LOADER_USE_READ, 0, 0, 1, LOADER_NO_ARGUMENT, 0),
    LOADER_RUNTIME_PAIR("fopen_s", "_wfopen_s", LOADER_KIND_FILE_MODE,
                        LOADER_FAILS_ERROR_NUMBER, 3, 1, 1, LOADER_USE_READ, 0, 0, 2, 0,
                        1),
    LOADER_RUNTIME_PAIR("_fsopen", "_wfsopen", LOADER_KIND_FILE_MODE, LOADER_FAILS_NULL,
                        3, 1, 0, LOADER_USE_READ, 0, 0, 1, LOADER_NO_ARGUMENT, 0),
    LOADER_RUNTIME_PAIR("freopen", "_wfreopen", LOADER_KIND_FILE_MODE, LOADER_FAILS_NULL,
                        3, 1, 0, LOADER_USE_READ, 0, 0, 1, LOADER_NO_ARGUMENT, 0),
    LOADER_RUNTIME_PAIR("freopen_s", "_wfreopen_s", LOADER_KIND_FILE_MODE,
                        LOADER_FAILS_ERROR_NUMBER, 4, 1, 1, LOADER_USE_READ, 0, 0, 2, 0,
                        1),
    LOADER_RUNTIME_PAIR("_open", "_wopen", LOADER_KIND_LOW_OPEN, LOADER_FAILS_MINUS_ONE,
                        3, 1, 0, LOADER_USE_READ, 0, 0, 1, LOADER_NO_ARGUMENT, 0),
    LOADER_RUNTIME_PAIR("_sopen", "_wsopen", LOADER_KIND_LOW_OPEN, LOADER_FAILS_MINUS_ONE,
                        4, 1, 0, LOADER_USE_READ, 0, 0, 1, LOADER_NO_ARGUMENT, 0),
    LOADER_RUNTIME_PAIR("_sopen_s", "_wsopen_s", LOADER_KIND_LOW_OPEN,
                        LOADER_FAILS_ERROR_NUMBER, 5, 1, 1, LOADER_USE_READ, 0, 0, 2, 0,
                        2),
    LOADER_RUNTIME_PAIR("_sopen_dispatch", "_wsopen_dispatch", LOADER_KIND_LOW_OPEN,
                        LOADER_FAILS_ERROR_NUMBER, 6, 1, 0, LOADER_USE_READ, 0, 0, 1, 4,
                        2),
    LOADER_RUNTIME_ONE("remove", "_wremove", LOADER_FAILS_MINUS_ONE, 1, LOADER_USE_DELETE),
    LOADER_RUNTIME_ONE("_unlink", "_wunlink", LOADER_FAILS_MINUS_ONE, 1, LOADER_USE_DELETE),
    LOADER_RUNTIME_PAIR("rename", "_wrename", LOADER_KIND_NAMES, LOADER_FAILS_MINUS_ONE,
                        2, 2, 0, LOADER_USE_MOVE_SOURCE, 1, LOADER_USE_WRITE,
                        LOADER_NO_ARGUMENT, LOADER_NO_ARGUMENT, 0),
    LOADER_RUNTIME_ONE("_mkdir", "_wmkdir", LOADER_FAILS_MINUS_ONE, 1, LOADER_USE_FOLDER),
    LOADER_RUNTIME_ONE("_rmdir", "_wrmdir", LOADER_FAILS_MINUS_ONE, 1, LOADER_USE_REMOVE_FOLDER),
    LOADER_RUNTIME_PAIR("_chdir", "_wchdir", LOADER_KIND_CURRENT_DIRECTORY,
                        LOADER_FAILS_MINUS_ONE, 1, 1, 0, LOADER_USE_READ, 0, 0,
                        LOADER_NO_ARGUMENT, LOADER_NO_ARGUMENT, 0),
    LOADER_RUNTIME_ONE("_stat", "_wstat", LOADER_FAILS_MINUS_ONE, 2, LOADER_USE_READ),
    LOADER_RUNTIME_ONE("_stati64", "_wstati64", LOADER_FAILS_MINUS_ONE, 2, LOADER_USE_READ),
    LOADER_RUNTIME_ONE("_stat32", "_wstat32", LOADER_FAILS_MINUS_ONE, 2, LOADER_USE_READ),
    LOADER_RUNTIME_ONE("_stat32i64", "_wstat32i64", LOADER_FAILS_MINUS_ONE, 2,
                       LOADER_USE_READ),
    LOADER_RUNTIME_ONE("_stat64", "_wstat64", LOADER_FAILS_MINUS_ONE, 2, LOADER_USE_READ),
    LOADER_RUNTIME_ONE("_stat64i32", "_wstat64i32", LOADER_FAILS_MINUS_ONE, 2,
                       LOADER_USE_READ),
    LOADER_RUNTIME_ONE("_access", "_waccess", LOADER_FAILS_MINUS_ONE, 2, LOADER_USE_READ),
    LOADER_RUNTIME_PAIR("_access_s", "_waccess_s", LOADER_KIND_NAMES,
                        LOADER_FAILS_ERROR_NUMBER, 2, 1, 0, LOADER_USE_READ, 0, 0,
                        LOADER_NO_ARGUMENT, LOADER_NO_ARGUMENT, 0),
    LOADER_RUNTIME_ONE("_chmod", "_wchmod", LOADER_FAILS_MINUS_ONE, 2, LOADER_USE_CHANGE),
    LOADER_RUNTIME_PAIR("_creat", "_wcreat", LOADER_KIND_LOW_OPEN, LOADER_FAILS_MINUS_ONE,
                        2, 1, 0, LOADER_USE_WRITE, 0, 0, LOADER_NO_ARGUMENT,
                        LOADER_NO_ARGUMENT, 0),
    LOADER_RUNTIME_ONE("_utime", "_wutime", LOADER_FAILS_MINUS_ONE, 2, LOADER_USE_CHANGE),
    LOADER_RUNTIME_ONE("_utime32", "_wutime32", LOADER_FAILS_MINUS_ONE, 2, LOADER_USE_CHANGE),
    LOADER_RUNTIME_ONE("_utime64", "_wutime64", LOADER_FAILS_MINUS_ONE, 2, LOADER_USE_CHANGE),
    LOADER_RUNTIME_FIND("_findfirst", "_wfindfirst", "_findnext", "_wfindnext",
                        LOADER_FIND_DATA_64_SMALL),
    LOADER_RUNTIME_FIND("_findfirst32", "_wfindfirst32", "_findnext32", "_wfindnext32",
                        LOADER_FIND_DATA_32),
    LOADER_RUNTIME_FIND("_findfirsti64", "_wfindfirsti64", "_findnexti64", "_wfindnexti64",
                        LOADER_FIND_DATA_64),
    LOADER_RUNTIME_FIND("_findfirst32i64", "_wfindfirst32i64", "_findnext32i64",
                        "_wfindnext32i64", LOADER_FIND_DATA_32_LARGE),
    LOADER_RUNTIME_FIND("_findfirst64i32", "_wfindfirst64i32", "_findnext64i32",
                        "_wfindnext64i32", LOADER_FIND_DATA_64_SMALL),
    LOADER_RUNTIME_FIND("_findfirst64", "_wfindfirst64", "_findnext64", "_wfindnext64",
                        LOADER_FIND_DATA_64),
    LOADER_SINGLE(LOADER_FAMILY_RUNTIME, "_findclose", LOADER_KIND_RUNTIME_FIND_CLOSE,
                  LOADER_FAILS_MINUS_ONE, 1, 0, 0, 0, 0, 0, LOADER_NO_ARGUMENT, 0),

    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "fread", 4, LOADER_TRACKED_FREAD),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "fread_s", 5, LOADER_TRACKED_FREAD_S),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "_fread_nolock_s", 5, LOADER_TRACKED_FREAD_S),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "fwrite", 4, LOADER_TRACKED_FWRITE),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "fgetc", 1, LOADER_TRACKED_FGETC),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "fputc", 2, LOADER_TRACKED_FPUTC),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "fgets", 3, LOADER_TRACKED_FGETS),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "fputs", 2, LOADER_TRACKED_FPUTS),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "ungetc", 2, LOADER_TRACKED_UNGETC),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "getc", 1, LOADER_TRACKED_FGETC),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "putc", 2, LOADER_TRACKED_FPUTC),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "fgetwc", 1, LOADER_TRACKED_FGETWC),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "fputwc", 2, LOADER_TRACKED_FPUTWC),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "fgetws", 3, LOADER_TRACKED_FGETWS),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "fputws", 2, LOADER_TRACKED_FPUTWS),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "ungetwc", 2, LOADER_TRACKED_UNGETWC),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "_fread_nolock", 4, LOADER_TRACKED_FREAD),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "_fwrite_nolock", 4, LOADER_TRACKED_FWRITE),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "_fgetc_nolock", 1, LOADER_TRACKED_FGETC),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "_fputc_nolock", 2, LOADER_TRACKED_FPUTC),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "_getc_nolock", 1, LOADER_TRACKED_FGETC),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "_putc_nolock", 2, LOADER_TRACKED_FPUTC),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "_ungetc_nolock", 2, LOADER_TRACKED_UNGETC),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "_fseek_nolock", 3, LOADER_TRACKED_FSEEK),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "_ftell_nolock", 1, LOADER_TRACKED_FTELL),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "_fseeki64_nolock", 3, LOADER_TRACKED_FSEEK64),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "_ftelli64_nolock", 1, LOADER_TRACKED_FTELL64),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "__stdio_common_vfprintf", 5, LOADER_TRACKED_VFPRINTF),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "__stdio_common_vfprintf_s", 5, LOADER_TRACKED_VFPRINTF),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "__stdio_common_vfprintf_p", 5, LOADER_TRACKED_VFPRINTF_P),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "__stdio_common_vfwprintf", 5, LOADER_TRACKED_VFWPRINTF),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "__stdio_common_vfwprintf_s", 5, LOADER_TRACKED_VFWPRINTF),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "__stdio_common_vfwprintf_p", 5, LOADER_TRACKED_VFWPRINTF_P),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "__stdio_common_vfscanf", 5, LOADER_TRACKED_VFSCANF),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "__stdio_common_vfwscanf", 5, LOADER_TRACKED_VFSCANF),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "fseek", 3, LOADER_TRACKED_FSEEK),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "_fseeki64", 3, LOADER_TRACKED_FSEEK64),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "ftell", 1, LOADER_TRACKED_FTELL),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "_ftelli64", 1, LOADER_TRACKED_FTELL64),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "fgetpos", 2, LOADER_TRACKED_FGETPOS),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "fsetpos", 2, LOADER_TRACKED_FSETPOS),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "rewind", 1, LOADER_TRACKED_REWIND),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "fflush", 1, LOADER_TRACKED_FFLUSH),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "fclose", 1, LOADER_TRACKED_FCLOSE),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "setvbuf", 4, LOADER_TRACKED_SETVBUF),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "feof", 1, LOADER_TRACKED_FEOF),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "ferror", 1, LOADER_TRACKED_FERROR),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "clearerr", 1, LOADER_TRACKED_CLEARERR),
    LOADER_PASS_ON(LOADER_FAMILY_RUNTIME, "_get_stream_buffer_pointers", 4),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "_fdopen", 2, LOADER_TRACKED_FDOPEN),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "_wfdopen", 2, LOADER_TRACKED_FDOPEN),
    LOADER_PASS_ON(LOADER_FAMILY_RUNTIME, "_get_osfhandle", 1),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "_read", 3, LOADER_TRACKED_READ),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "_write", 3, LOADER_TRACKED_WRITE),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "_lseek", 3, LOADER_TRACKED_LSEEK),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "_lseeki64", 3, LOADER_TRACKED_LSEEK64),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "_tell", 1, LOADER_TRACKED_TELL),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "_telli64", 1, LOADER_TRACKED_TELL64),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "_chsize", 2, LOADER_TRACKED_CHSIZE),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "_chsize_s", 2, LOADER_TRACKED_CHSIZE_S),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "_filelength", 1, LOADER_TRACKED_FILELENGTH),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "_filelengthi64", 1, LOADER_TRACKED_FILELENGTH64),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "_fstat", 2, LOADER_TRACKED_FSTAT64I32),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "_fstati64", 2, LOADER_TRACKED_FSTAT64),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "_fstat32", 2, LOADER_TRACKED_FSTAT32),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "_fstat32i64", 2, LOADER_TRACKED_FSTAT32I64),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "_fstat64", 2, LOADER_TRACKED_FSTAT64),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "_fstat64i32", 2, LOADER_TRACKED_FSTAT64I32),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "_commit", 1, LOADER_TRACKED_COMMIT),
    LOADER_TRACKED(LOADER_FAMILY_RUNTIME, "_close", 1, LOADER_TRACKED_CLOSE),

    LOADER_CALL_ROW("?_Fiopen@std@@YAPEAU_iobuf@@PEBDHH@Z",
                    "?_Fiopen@std@@YAPEAU_iobuf@@PEB_WHH@Z", LOADER_FAMILY_LIBRARY,
                    LOADER_KIND_LIBRARY_OPEN, LOADER_FAILS_NULL, 3, 1, 1, 0,
                    LOADER_USE_READ, 0, 0, 0, 0, 1, LOADER_NO_ARGUMENT, 0),
    LOADER_CALL_ROW("?_Fiopen@std@@YAPEAU_iobuf@@PEB_WHH@Z", nullptr,
                    LOADER_FAMILY_LIBRARY, LOADER_KIND_LIBRARY_OPEN, LOADER_FAILS_NULL,
                    3, 0, 1, 0, LOADER_USE_READ, 0, 0, 0, 0, 1, LOADER_NO_ARGUMENT, 0),
    LOADER_CALL_ROW("?_Fiopen@std@@YAPEAU_iobuf@@PEBGHH@Z", nullptr,
                    LOADER_FAMILY_LIBRARY, LOADER_KIND_LIBRARY_OPEN, LOADER_FAILS_NULL,
                    3, 0, 1, 0, LOADER_USE_READ, 0, 0, 0, 0, 1, LOADER_NO_ARGUMENT, 0),
};

static_assert(sizeof(standInCalls) / sizeof(standInCalls[0]) == LOADER_STAND_IN_CALLS,
              "stand-in call count");

#if LOADER_REDIRECT_BETA_LINES
static const char* const uncoveredImports[] = {
    "GetFullPathNameA", "GetFullPathNameW", "GetCurrentDirectoryA",
    "GetCurrentDirectoryW", "GetModuleFileNameA", "GetModuleFileNameW", "GetTempPathA",
    "GetTempPathW", "GetTempPath2A", "GetTempPath2W", "GetFinalPathNameByHandleA",
    "GetFinalPathNameByHandleW", "ShellExecuteA", "ShellExecuteW", "ShellExecuteExA",
    "ShellExecuteExW", "GetFileVersionInfoA", "GetFileVersionInfoW",
    "GetFileVersionInfoSizeA", "GetFileVersionInfoSizeW", "GetFileVersionInfoExA",
    "GetFileVersionInfoExW", "GetFileVersionInfoSizeExA", "GetFileVersionInfoSizeExW",
    "CreateProcessA", "CreateProcessW", "CreateProcessAsUserA", "CreateProcessAsUserW",
    "WinExec", "OpenFile", "_lopen", "_lcreat", "CreateFileTransactedA",
    "CreateFileTransactedW", "DeleteFileTransactedA", "DeleteFileTransactedW",
    "MoveFileTransactedA", "MoveFileTransactedW", "CopyFileTransactedA",
    "CopyFileTransactedW", "CreateDirectoryTransactedA", "CreateDirectoryTransactedW",
    "RemoveDirectoryTransactedA", "RemoveDirectoryTransactedW",
    "GetFileAttributesTransactedA", "GetFileAttributesTransactedW",
    "SetFileAttributesTransactedA", "SetFileAttributesTransactedW",
    "FindFirstFileTransactedA", "FindFirstFileTransactedW", "FindFirstFileNameW",
    "FindFirstStreamW", "GetCompressedFileSizeA", "GetCompressedFileSizeW",
    "GetLongPathNameA", "GetLongPathNameW", "GetShortPathNameA", "GetShortPathNameW",
    "SearchPathA", "SearchPathW", "GetBinaryTypeA", "GetBinaryTypeW", "ReOpenFile",
    "NtCreateFile", "NtOpenFile", "ZwCreateFile", "ZwOpenFile", "LdrLoadDll",
    "SHFileOperationA", "SHFileOperationW", "SHCreateDirectoryExA", "SHCreateDirectoryExW",
    "SHGetFileInfoA", "SHGetFileInfoW", "_fullpath", "_wfullpath", "_loaddll",
    "_searchenv", "_wsearchenv", "_searchenv_s", "_wsearchenv_s", "_execl", "_execle",
    "_execlp", "_execlpe", "_execv", "_execve", "_execvp", "_execvpe", "_wexecl",
    "_wexecle", "_wexeclp", "_wexeclpe", "_wexecv", "_wexecve", "_wexecvp", "_wexecvpe",
    "_spawnl", "_spawnle", "_spawnlp", "_spawnlpe", "_spawnv", "_spawnve", "_spawnvp",
    "_spawnvpe", "_wspawnl", "_wspawnle", "_wspawnlp", "_wspawnlpe", "_wspawnv",
    "_wspawnve", "_wspawnvp", "_wspawnvpe",
};
#define LOADER_UNCOVERED_IMPORTS (sizeof(uncoveredImports) / sizeof(uncoveredImports[0]))
#else
#define LOADER_UNCOVERED_IMPORTS 1
#endif

struct DllNoticeName {
    USHORT         length;
    USHORT         room;
    const wchar_t* text;
};

struct DllNoticeData {
    ULONG                flags;
    const DllNoticeName* fullName;
    const DllNoticeName* baseName;
    void*                base;
    ULONG                imageSize;
};

typedef VOID (CALLBACK* DllNoticeFunction)(ULONG reason, const DllNoticeData* data,
                                           PVOID context);
typedef LONG (NTAPI* RegisterDllNoticeFunction)(ULONG flags, DllNoticeFunction function,
                                                PVOID context, PVOID* cookie);
typedef ULONG (NTAPI* NtStatusErrorFunction)(LONG status);
typedef uint64_t (*PassOnFunction)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t,
                                   uint64_t, uint64_t, uint64_t);
typedef int* (__cdecl* RuntimeErrorFunction)();

struct StandInEntry {
    void* volatile passOn;
    uint16_t       call;
    uint8_t        folder;
    uint8_t        delayedDll;
};

struct RedirectFolder {
    wchar_t forms[LOADER_FOLDER_FORMS][MAX_PATH];
    size_t  lengths[LOADER_FOLDER_FORMS];
    int     formCount;
    char    nameText[MAX_PATH * 3];
};

struct PlacementNote {
    wchar_t       path[MAX_PATH];
    const char*   passedOver;
    uint64_t      placed[LOADER_STAND_IN_CALLS / 64 + 1];
    uint64_t      uncovered[LOADER_UNCOVERED_IMPORTS / 64 + 1];
    int           folder;
    int           slotsRefused;
    int           slotsUnfilled;
    int           slotsWithoutRoom;
    DWORD         slotError;
    volatile LONG ready;
};

struct PathFacts {
    wchar_t        shortBuffer[LOADER_PATH_SMALL];
    wchar_t*       full;
    const wchar_t* relative;
    const char*    failed;
    DWORD          error;
    int            place;
    int            extended;
    int            completed;
};

struct SourceSearch;

struct MappedName {
    wchar_t*      path;
    DWORD         failure;
    ArchiveStore* store;
    char*         recordPath;
    char*         removedPath;
    SourceSearch* pendingSearch;
    char*         writtenPath;
    wchar_t*      placeholderPath;
};

struct NameRequest {
    int at;
    int use;
    int mayCreate;
};

struct WorkName {
    wchar_t     shortBuffer[LOADER_PATH_SMALL];
    wchar_t*    wideOwned;
    const wchar_t* wide;
    MappedName  mapped;
    char*       narrowMapped;
};

struct StandInContext {
    int                folder;
    const StandInCall* call;
    void*              passOn;
    const uint64_t*    arguments;
};

struct SearchPlan {
    wchar_t* one;
    wchar_t* game;
    wchar_t* ownFolder;
};

struct MergedSearch {
    MergedSearch* next;
    uint64_t      ownHandle;
    uint64_t      gameHandle;
    void*         firstFunction;
    void*         nextFunction;
    void*         closeFunction;
    wchar_t*      gamePattern;
    wchar_t*      ownFolder;
    uint64_t      openArguments[LOADER_ARGUMENTS_PASSED];
    size_t        nameOffset;
    uint8_t       dataAt;
    uint8_t       argumentCount;
    uint8_t       stage;
    uint8_t       runtime;
};

static StandInEntry    global_standIns[LOADER_STAND_IN_STUBS];
static volatile LONG   global_standInExtraUsed = 0;
static uint8_t         global_standInHookNoted[LOADER_STAND_IN_STUBS];
static const uint8_t   standInStubOpening[] = {0x41, 0xBB};
static char            global_delayedDllNames[LOADER_DELAYED_DLLS][LOADER_DELAYED_NAME_ROOM];
static volatile LONG   global_delayedDllCount = 0;
static uint16_t        global_callsByName[LOADER_STAND_IN_CALLS];
static RedirectFolder  global_redirectFolders[LOADER_MAX_HOSTED_FOLDERS];
static volatile LONG   global_redirectFolderCount = 0;
static DWORD           global_dllNoticeError = ERROR_SUCCESS;
static wchar_t         global_gameFolderForms[LOADER_GAME_FORMS][MAX_PATH];
static size_t          global_gameFolderLengths[LOADER_GAME_FORMS];
static int             global_gameFolderFormCount = 0;
static wchar_t         global_aboveGameIni[LOADER_GAME_FORMS][MAX_PATH];
static wchar_t         global_sharedEditsFolder[MAX_PATH];
static PlacementNote   global_placementNotes[LOADER_PLACEMENT_NOTES];
static volatile LONG   global_placementTicket = 0;
static LONG            global_placementDrained = 0;
static CRITICAL_SECTION global_placementLock;
static bool            global_placementLockReady = false;
static HANDLE          global_placementEvent = nullptr;
static volatile LONG64 global_seenPaths[LOADER_SEEN_PATHS];
static SRWLOCK         global_mergedSearchLock = SRWLOCK_INIT;
static MergedSearch*   global_mergedSearches = nullptr;

static const wchar_t* const protectedGameFiles[] = {
    L"remap.txt", L"pso-manifest.txt", L"pkgconfig.txt", L"default.pso",
    L"install-script.vdf", L"prelaunch.cmd", L"crs-prompt-logo.png", L"NOTICE.txt",
    L"install_pspc_sdk_runtime.bat"
};

static const wchar_t* const protectedGameExtensions[] = {
    L".exe", L".dll", L".asi", L".msi"
};

static const wchar_t* const protectedGameFolders[] = { L"steaminput", L"uds" };

static const wchar_t* const deviceNames[] = {
    L"CON", L"CONIN$", L"CONOUT$", L"NUL", L"AUX", L"PRN",
    L"COM1", L"COM2", L"COM3", L"COM4", L"COM5", L"COM6", L"COM7", L"COM8", L"COM9",
    L"LPT1", L"LPT2", L"LPT3", L"LPT4", L"LPT5", L"LPT6", L"LPT7", L"LPT8", L"LPT9"
};

static const wchar_t dataFolderRelative[] = L"build\\pc\\main";
static const char noMemoryReason[] = "no memory was left";
static const char tooLongReason[] = "the path is longer than 32,767 characters";

static char lowerLetter(char letter) {
    return letter >= 'A' && letter <= 'Z' ? (char)(letter + ('a' - 'A')) : letter;
}

static int startsWithLetters(const char* text, const char* start) {
    for (; *start; ++text, ++start)
        if (lowerLetter(*text) != lowerLetter(*start)) return 0;
    return 1;
}

static int sameLetters(const char* first, const char* second) {
    for (; *first && *second; ++first, ++second)
        if (lowerLetter(*first) != lowerLetter(*second)) return 0;
    return *first == *second;
}

static int familyOfDll(const char* name) {
    if (startsWithLetters(name, "api-ms-win-crt-") || sameLetters(name, "ucrtbase.dll")
        || sameLetters(name, "ucrtbased.dll") || startsWithLetters(name, "msvcr"))
        return LOADER_FAMILY_RUNTIME;
    if (startsWithLetters(name, "msvcp")) return LOADER_FAMILY_LIBRARY;
    if (sameLetters(name, "kernel32.dll") || sameLetters(name, "kernelbase.dll")
        || sameLetters(name, "shlwapi.dll")
        || startsWithLetters(name, "api-ms-win-core-"))
        return LOADER_FAMILY_SYSTEM;
    return LOADER_FAMILY_NONE;
}

static int findStandInCall(const char* name) {
    int low = 0;
    int high = LOADER_STAND_IN_CALLS - 1;
    while (low <= high) {
        const int middle = (low + high) / 2;
        const int call = global_callsByName[middle];
        const int order = strcmp(name, standInCalls[call].name);
        if (!order) return call;
        if (order < 0) high = middle - 1;
        else low = middle + 1;
    }
    return -1;
}

static const char* plainCallName(const StandInCall* call) {
    return call->name[0] == '?' ? "std::_Fiopen" : call->name;
}

static int wideStartsWith(const wchar_t* text, const wchar_t* start, size_t startLength) {
    return wcsnlen(text, startLength) == startLength
        && CompareStringOrdinal(text, (int)startLength, start, (int)startLength, TRUE)
               == CSTR_EQUAL;
}

static int baseNameIsRuntime(const wchar_t* name) {
    static const wchar_t* const starts[] = { L"msvcp140", L"vcruntime140", L"api-ms-win-" };
    for (const wchar_t* start : starts)
        if (wideStartsWith(name, start, wcslen(start))) return 1;
    return wideNamesMatch(name, L"concrt140.dll") || wideNamesMatch(name, L"ucrtbase.dll");
}

static int hostedFolderOfPath(const wchar_t* path, size_t length) {
    const int count = (int)global_redirectFolderCount;
    for (int folder = 0; folder < count; ++folder) {
        const RedirectFolder* forms = &global_redirectFolders[folder];
        for (int form = 0; form < forms->formCount; ++form) {
            const size_t formLength = forms->lengths[form];
            if (length > formLength && path[formLength] == L'\\'
                && CompareStringOrdinal(path, (int)formLength, forms->forms[form],
                                        (int)formLength, TRUE) == CSTR_EQUAL)
                return folder;
        }
    }
    return -1;
}

static int moduleExportsName(const uint8_t* base, size_t imageSize, const char* name) {
    const IMAGE_NT_HEADERS64* nt =
        (const IMAGE_NT_HEADERS64*)(base + ((const IMAGE_DOS_HEADER*)base)->e_lfanew);
    const IMAGE_DATA_DIRECTORY* directory =
        &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (!directory->VirtualAddress || directory->VirtualAddress >= imageSize) return 0;
    const IMAGE_EXPORT_DIRECTORY* table =
        (const IMAGE_EXPORT_DIRECTORY*)(base + directory->VirtualAddress);
    if (table->AddressOfNames >= imageSize) return 0;
    const uint32_t* names = (const uint32_t*)(base + table->AddressOfNames);
    for (DWORD i = 0; i < table->NumberOfNames; ++i)
        if (names[i] < imageSize && strcmp((const char*)base + names[i], name) == 0)
            return 1;
    return 0;
}

static uint64_t standInAddress(uint32_t index) {
    return (uint64_t)(standInStubs + (size_t)index * LOADER_STAND_IN_STUB_BYTES);
}

static uint32_t numberedStandIn(int folder, int call) {
    return (uint32_t)folder * LOADER_STAND_IN_CALLS + (uint32_t)call;
}

static uint64_t standInFor(int folder, int call, void* value) {
    const uint32_t numbered = numberedStandIn(folder, call);
    StandInEntry* entry = &global_standIns[numbered];
    void* const held = InterlockedCompareExchangePointer(
        (void* volatile*)&entry->passOn, value, nullptr);
    if (!held || held == value) return standInAddress(numbered);
    const uint32_t first = LOADER_MAX_HOSTED_FOLDERS * LOADER_STAND_IN_CALLS;
    LONG used = global_standInExtraUsed;
    if (used > LOADER_STAND_IN_EXTRA) used = LOADER_STAND_IN_EXTRA;
    for (LONG i = 0; i < used; ++i) {
        const StandInEntry* extra = &global_standIns[first + (uint32_t)i];
        if (extra->folder == folder && extra->call == call && extra->passOn == value)
            return standInAddress(first + (uint32_t)i);
    }
    const LONG taken = InterlockedIncrement(&global_standInExtraUsed) - 1;
    if (taken >= LOADER_STAND_IN_EXTRA)
        return standInCalls[call].family == LOADER_FAMILY_RUNTIME
             ? 0 : standInAddress(numbered);
    StandInEntry* extra = &global_standIns[first + (uint32_t)taken];
    extra->call = (uint16_t)call;
    extra->folder = (uint8_t)folder;
    InterlockedExchangePointer((void* volatile*)&extra->passOn, value);
    return standInAddress(first + (uint32_t)taken);
}

static int standInWasChanged(uint32_t index) {
    const uint8_t* stub = standInStubs + (size_t)index * LOADER_STAND_IN_STUB_BYTES;
    return memcmp(stub, standInStubOpening, sizeof(standInStubOpening)) != 0
        || memcmp(stub + sizeof(standInStubOpening), &index, sizeof(index)) != 0;
}

static void noteHookedStandIns() {
    const uint32_t numbered = LOADER_MAX_HOSTED_FOLDERS * LOADER_STAND_IN_CALLS;
    for (uint32_t index = 0; index < LOADER_STAND_IN_STUBS; ++index) {
        if (global_standInHookNoted[index] || !standInWasChanged(index)) continue;
        global_standInHookNoted[index] = 1;
        const StandInEntry* entry = &global_standIns[index];
        const int folder = index < numbered ? (int)(index / LOADER_STAND_IN_CALLS) : entry->folder;
        const int call = index < numbered ? (int)(index % LOADER_STAND_IN_CALLS) : entry->call;
        const wchar_t* slash = wcsrchr(global_hostedFolders[folder], L'\\');
        char* name = utf8Copy(slash ? slash + 1 : global_hostedFolders[folder]);
        writeLog("ERROR " LOADER_TAG_HOSTED "%s: its hook on %s reaches only its own calls, "
                 "not the game's", name ? name : "an .asi mod", standInCalls[call].name);
        free(name);
    }
}

static uint8_t delayedDllNumber(const char* name) {
    if (strlen(name) >= LOADER_DELAYED_NAME_ROOM) return 0;
    LONG count = global_delayedDllCount;
    if (count > LOADER_DELAYED_DLLS) count = LOADER_DELAYED_DLLS;
    for (LONG i = 0; i < count; ++i)
        if (sameLetters(global_delayedDllNames[i], name)) return (uint8_t)(i + 1);
    const LONG taken = InterlockedIncrement(&global_delayedDllCount) - 1;
    if (taken >= LOADER_DELAYED_DLLS) return 0;
    strcpy_s(global_delayedDllNames[taken], LOADER_DELAYED_NAME_ROOM, name);
    return (uint8_t)(taken + 1);
}

static int writeImportSlot(uint64_t* slot, uint64_t value) {
    DWORD old = 0;
    if (!VirtualProtect(slot, sizeof(*slot), PAGE_READWRITE, &old)) return 0;
    *slot = value;
    DWORD ignored = 0;
    VirtualProtect(slot, sizeof(*slot), old, &ignored);
    return 1;
}

#if LOADER_REDIRECT_BETA_LINES
static int noteHasBit(const uint64_t* bits, size_t index) {
    return (bits[index / 64] >> (index % 64)) & 1;
}
#endif

static void noteSetBit(uint64_t* bits, size_t index) {
    bits[index / 64] |= 1ull << (index % 64);
}

static void placeInTable(int folder, uint8_t* base, size_t imageSize, const char* dllName,
                         uint32_t slotsAt, uint32_t namesAt, int delayed,
                         PlacementNote* note) {
    const int family = familyOfDll(dllName);
    uint64_t* slots = (uint64_t*)(base + slotsAt);
    const uint64_t* names = (const uint64_t*)(base + namesAt);
    for (size_t i = 0;; ++i) {
        const size_t nameTable = (size_t)namesAt + i * sizeof(uint64_t);
        if (nameTable + sizeof(uint64_t) > imageSize
            || (size_t)slotsAt + i * sizeof(uint64_t) + sizeof(uint64_t) > imageSize
            || !names[i])
            break;
        if (IMAGE_SNAP_BY_ORDINAL64(names[i])) continue;
        const uint64_t nameRva = names[i] & 0x7FFFFFFFull;
        if (nameRva + sizeof(WORD) >= imageSize) continue;
        const char* importName = (const char*)base + nameRva + sizeof(WORD);
#if LOADER_REDIRECT_BETA_LINES
        for (size_t k = 0; k < LOADER_UNCOVERED_IMPORTS; ++k)
            if (strcmp(importName, uncoveredImports[k]) == 0) {
                noteSetBit(note->uncovered, k);
                break;
            }
#endif
        if (family == LOADER_FAMILY_NONE) continue;
        const int call = findStandInCall(importName);
        if (call < 0 || standInCalls[call].family != family) continue;
        const uint64_t value = slots[i];
        const int unresolved = value < imageSize
                            || (value >= (uint64_t)base && value < (uint64_t)base + imageSize);
        uint64_t standIn = 0;
        if (unresolved) {
            if (!delayed) {
                ++note->slotsUnfilled;
                continue;
            }
            const uint32_t numbered = numberedStandIn(folder, call);
            StandInEntry* entry = &global_standIns[numbered];
            if (!entry->passOn && !entry->delayedDll)
                entry->delayedDll = delayedDllNumber(dllName);
            standIn = entry->passOn || entry->delayedDll ? standInAddress(numbered) : 0;
        } else {
            standIn = standInFor(folder, call, (void*)value);
        }
        if (!standIn) {
            ++note->slotsWithoutRoom;
            continue;
        }
        if (!writeImportSlot(&slots[i], standIn)) {
            ++note->slotsRefused;
            note->slotError = GetLastError();
            continue;
        }
        noteSetBit(note->placed, (size_t)call);
    }
}

static void placeStandIns(int folder, uint8_t* base, size_t imageSize, PlacementNote* note) {
    const IMAGE_NT_HEADERS64* nt =
        (const IMAGE_NT_HEADERS64*)(base + ((const IMAGE_DOS_HEADER*)base)->e_lfanew);
    const IMAGE_DATA_DIRECTORY* direct =
        &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (direct->VirtualAddress && direct->VirtualAddress < imageSize) {
        const IMAGE_IMPORT_DESCRIPTOR* entry =
            (const IMAGE_IMPORT_DESCRIPTOR*)(base + direct->VirtualAddress);
        for (; entry->Name && entry->Name < imageSize; ++entry)
            if (entry->OriginalFirstThunk && entry->FirstThunk)
                placeInTable(folder, base, imageSize, (const char*)base + entry->Name,
                             entry->FirstThunk, entry->OriginalFirstThunk, 0, note);
    }
    const IMAGE_DATA_DIRECTORY* later =
        &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT];
    if (later->VirtualAddress && later->VirtualAddress < imageSize) {
        const IMAGE_DELAYLOAD_DESCRIPTOR* entry =
            (const IMAGE_DELAYLOAD_DESCRIPTOR*)(base + later->VirtualAddress);
        for (; entry->DllNameRVA && entry->DllNameRVA < imageSize; ++entry)
            if (entry->Attributes.RvaBased && entry->ImportAddressTableRVA
                && entry->ImportNameTableRVA)
                placeInTable(folder, base, imageSize, (const char*)base + entry->DllNameRVA,
                             entry->ImportAddressTableRVA, entry->ImportNameTableRVA, 1,
                             note);
    }
}

static const char* whyNoStandIns(const wchar_t* path, const uint8_t* base, size_t imageSize) {
    const wchar_t* slash = wcsrchr(path, L'\\');
    if (baseNameIsRuntime(slash ? slash + 1 : path)) return "it is a C or C++ runtime DLL";
    if (moduleExportsName(base, imageSize, "Init")) return "it exports Init";
    if (moduleExportsName(base, imageSize, "IsUltimateASILoader"))
        return "it is a copy of Ultimate ASI Loader";
    if (moduleExportsName(base, imageSize, "LoaderHookFunction"))
        return "it is a copy of the loader";
    return nullptr;
}

static void handleLoadedDll(const DllNoticeData* data) {
    const wchar_t* path = data->fullName->text;
    size_t length = data->fullName->length / sizeof(wchar_t);
    if (length >= 4 && path[0] == L'\\' && path[1] == L'\\' && path[2] == L'?'
        && path[3] == L'\\') {
        path += 4;
        length -= 4;
    }
    const int folder = hostedFolderOfPath(path, length);
    if (folder < 0) return;
    const LONG ticket = InterlockedIncrement(&global_placementTicket) - 1;
    PlacementNote* note = &global_placementNotes[(ULONG)ticket % LOADER_PLACEMENT_NOTES];
    memset(note, 0, sizeof(*note));
    const size_t kept = length < MAX_PATH - 1 ? length : MAX_PATH - 1;
    memcpy(note->path, path, kept * sizeof(wchar_t));
    note->path[kept] = 0;
    note->folder = folder;
    note->passedOver = whyNoStandIns(note->path, (const uint8_t*)data->base,
                                     data->imageSize);
    if (!note->passedOver)
        placeStandIns(folder, (uint8_t*)data->base, data->imageSize, note);
    InterlockedExchange(&note->ready, 1);
    if (global_placementEvent) SetEvent(global_placementEvent);
}

static VOID CALLBACK dllLoadNotice(ULONG reason, const DllNoticeData* data, PVOID) {
    if (reason != LOADER_DLL_NOTICE_LOADED || !data || !data->fullName || !data->base
        || !global_redirectFolderCount)
        return;
    LOADER_GUARD_TRY {
        handleLoadedDll(data);
    } LOADER_GUARD_EXCEPT { }
}

static void registerDllLoadNotice() {
    const HMODULE windowsCore = GetModuleHandleW(L"ntdll.dll");
    const RegisterDllNoticeFunction registerNotice = windowsCore
        ? (RegisterDllNoticeFunction)GetProcAddress(windowsCore,
                                                    "LdrRegisterDllNotification")
        : nullptr;
    if (!registerNotice) {
        global_dllNoticeError = windowsCore ? GetLastError() : ERROR_MOD_NOT_FOUND;
        if (global_dllNoticeError == ERROR_SUCCESS)
            global_dllNoticeError = ERROR_PROC_NOT_FOUND;
        return;
    }
    PVOID cookie = nullptr;
    const LONG status = registerNotice(0, dllLoadNotice, nullptr, &cookie);
    if (status >= 0) return;
    const NtStatusErrorFunction errorOf = (NtStatusErrorFunction)GetProcAddress(
        windowsCore, "RtlNtStatusToDosError");
    global_dllNoticeError = errorOf ? errorOf(status) : ERROR_GEN_FAILURE;
    if (global_dllNoticeError == ERROR_SUCCESS) global_dllNoticeError = ERROR_GEN_FAILURE;
}

static int compareCallNames(const void* a, const void* b) {
    return strcmp(standInCalls[*(const uint16_t*)a].name,
                  standInCalls[*(const uint16_t*)b].name);
}

static void addGameFolderForm(const wchar_t* form) {
    if (!form[0]) return;
    for (int i = 0; i < global_gameFolderFormCount; ++i)
        if (wideNamesMatch(global_gameFolderForms[i], form)) return;
    const int at = global_gameFolderFormCount;
    wcscpy_s(global_gameFolderForms[at], MAX_PATH, form);
    global_gameFolderLengths[at] = wcslen(form);
    global_aboveGameIni[at][0] = 0;
    wchar_t above[MAX_PATH];
    wcscpy_s(above, MAX_PATH, form);
    wchar_t* slash = wcsrchr(above, L'\\');
    if (slash) {
        *slash = 0;
        if (_snwprintf_s(global_aboveGameIni[at], MAX_PATH, _TRUNCATE,
                         L"%s\\modloader.ini", above) < 0)
            global_aboveGameIni[at][0] = 0;
    }
    global_gameFolderFormCount = at + 1;
}

static void addFolderForm(RedirectFolder* folder, const wchar_t* form) {
    if (!form[0] || folder->formCount >= LOADER_FOLDER_FORMS) return;
    for (int i = 0; i < folder->formCount; ++i)
        if (wideNamesMatch(folder->forms[i], form)) return;
    wcscpy_s(folder->forms[folder->formCount], MAX_PATH, form);
    folder->lengths[folder->formCount] = wcslen(form);
    ++folder->formCount;
}

static void prepareGameFolderForms() {
    wchar_t exact[MAX_PATH];
    wcscpy_s(exact, MAX_PATH, global_modsFolderWide);
    wchar_t* slash = wcsrchr(exact, L'\\');
    if (slash) *slash = 0;
    addGameFolderForm(exact);
    wchar_t other[MAX_PATH];
    DWORD length = GetLongPathNameW(exact, other, MAX_PATH);
    if (length && length < MAX_PATH) addGameFolderForm(other);
    length = GetShortPathNameW(exact, other, MAX_PATH);
    if (length && length < MAX_PATH) addGameFolderForm(other);
}

static void noteProgressError(const char* what, DWORD error) {
    char text[768];
    windowsErrorTextUtf8(error, text, sizeof(text));
    writeLog(LOADER_TAG_REDIRECT "%s (Windows error %lu: %s)", what, error, text);
}

static void writePlacementNote(const PlacementNote* note) {
    char moduleText[MAX_PATH * 3];
    wideToUtf8(note->path, moduleText, sizeof(moduleText));
    const char* slash = strrchr(moduleText, '\\');
    const char* moduleName = slash ? slash + 1 : moduleText;
    const char* folderText = global_redirectFolders[note->folder].nameText;
    if (note->slotsRefused) {
        char text[768];
        windowsErrorTextUtf8(note->slotError, text, sizeof(text));
        writeLog("ERROR %s: %d import slots of %s could not be written (Windows error "
                 "%lu: %s), so its calls through them are not redirected", folderText,
                 note->slotsRefused, moduleName, note->slotError, text);
    }
    if (note->slotsUnfilled)
        writeLog("ERROR %s: Windows had not filled %d import slots of %s when it sent "
                 "the DLL-load notice, so its calls through them are not redirected",
                 folderText, note->slotsUnfilled, moduleName);
    if (note->slotsWithoutRoom)
        writeLog("ERROR %s: %d import slots of %s are not redirected: the loader has no "
                 "room left for more versions of the calls they hold", folderText,
                 note->slotsWithoutRoom, moduleName);
#if LOADER_REDIRECT_BETA_LINES
    if (note->passedOver) {
        writeLog(LOADER_TAG_REDIRECT "%s\\%s gets no stand-ins: %s", folderText,
                 moduleName, note->passedOver);
        return;
    }
    char placed[LOADER_LOG_LINE_MOST / 2], uncovered[LOADER_LOG_LINE_MOST / 4];
    size_t placedUsed = 0, uncoveredUsed = 0;
    int placedCount = 0;
    placed[0] = uncovered[0] = 0;
    for (size_t i = 0; i < LOADER_STAND_IN_CALLS; ++i) {
        if (!noteHasBit(note->placed, i)) continue;
        ++placedCount;
        const int wrote = _snprintf_s(placed + placedUsed, sizeof(placed) - placedUsed,
                                      _TRUNCATE, "%s%s", placedUsed ? ", " : "",
                                      plainCallName(&standInCalls[i]));
        if (wrote < 0) break;
        placedUsed += (size_t)wrote;
    }
    for (size_t i = 0; i < LOADER_UNCOVERED_IMPORTS; ++i) {
        if (!noteHasBit(note->uncovered, i)) continue;
        const int wrote = _snprintf_s(uncovered + uncoveredUsed,
                                      sizeof(uncovered) - uncoveredUsed, _TRUNCATE,
                                      "%s%s", uncoveredUsed ? ", " : "",
                                      uncoveredImports[i]);
        if (wrote < 0) break;
        uncoveredUsed += (size_t)wrote;
    }
    writeLog(LOADER_TAG_REDIRECT "%s\\%s has %d stand-ins: %s; imports that name a file "
             "and are not covered: %s", folderText, moduleName, placedCount,
             placed[0] ? placed : "none", uncovered[0] ? uncovered : "none");
#endif
}

static void drainPlacementNotes() {
    if (!global_placementLockReady) return;
    EnterCriticalSection(&global_placementLock);
    for (;;) {
        PlacementNote* note =
            &global_placementNotes[(ULONG)global_placementDrained % LOADER_PLACEMENT_NOTES];
        if (global_placementDrained >= global_placementTicket || !note->ready) break;
        writePlacementNote(note);
        InterlockedExchange(&note->ready, 0);
        ++global_placementDrained;
    }
    LeaveCriticalSection(&global_placementLock);
}

static DWORD WINAPI watchPlacementNotes(LPVOID) {
    while (WaitForSingleObject(global_placementEvent, INFINITE) == WAIT_OBJECT_0)
        drainPlacementNotes();
    return 0;
}

static void startStoreWatch();

static void prepareRedirection() {
    if (global_dllNoticeError != ERROR_SUCCESS || !global_hostedFolderCount) return;
    if ((size_t)(standInStubsEnd - standInStubs)
        != (size_t)LOADER_STAND_IN_STUBS * LOADER_STAND_IN_STUB_BYTES) {
        writeLog("ERROR the stand-ins built into the loader are not the number it "
                 "expects, so the files of .asi mods are not redirected");
        return;
    }
    for (uint16_t i = 0; i < LOADER_STAND_IN_CALLS; ++i) global_callsByName[i] = i;
    qsort(global_callsByName, LOADER_STAND_IN_CALLS, sizeof(global_callsByName[0]),
          compareCallNames);
    prepareGameFolderForms();
    const size_t skipped = wcslen(global_modsFolderWide) + 1;
    for (int n = 0; n < global_hostedFolderCount; ++n) {
        RedirectFolder* folder = &global_redirectFolders[n];
        const wchar_t* hosted = global_hostedFolders[n];
        wideToUtf8(hosted + skipped, folder->nameText, sizeof(folder->nameText));
        addFolderForm(folder, hosted);
        for (int form = 0; form < global_gameFolderFormCount; ++form) {
            wchar_t text[MAX_PATH];
            if (_snwprintf_s(text, MAX_PATH, _TRUNCATE, L"%s\\Mods\\%s",
                             global_gameFolderForms[form], hosted + skipped) >= 0)
                addFolderForm(folder, text);
        }
        wchar_t text[MAX_PATH];
        const DWORD length = GetShortPathNameW(hosted, text, MAX_PATH);
        if (length && length < MAX_PATH) addFolderForm(folder, text);
    }
    InitializeCriticalSection(&global_placementLock);
    global_placementLockReady = true;
    global_placementEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!global_placementEvent) {
        noteProgressError("the lines about DLLs that .asi mods load during play are "
                          "written only at the next hosted load: Windows gave no event",
                          GetLastError());
    } else {
        const HANDLE watch = CreateThread(nullptr, 0, watchPlacementNotes, nullptr, 0,
                                          nullptr);
        if (watch) CloseHandle(watch);
        else noteProgressError("the lines about DLLs that .asi mods load during play "
                               "are written only at the next hosted load: the thread "
                               "that writes them could not be started", GetLastError());
    }
    startStoreWatch();
    InterlockedExchange(&global_redirectFolderCount, global_hostedFolderCount);
}

static void askAboutRefusedNotice() {
    if (global_dllNoticeError == ERROR_SUCCESS) return;
    int count = 0;
    size_t room = 1536;
    for (int i = 0; i < global_hostedFileCount; ++i) {
        const HostedFile* file = &global_hostedFiles[i];
        if (file->reason[0]) continue;
        room += strlen(file->folderText) + strlen(file->fileText) + 4;
        ++count;
    }
    if (!count) return;
    char errorText[768];
    windowsErrorTextUtf8(global_dllNoticeError, errorText, sizeof(errorText));
    room += strlen(errorText);
    char* text = (char*)malloc(room);
    int need = 0;
    wchar_t* wide = nullptr;
    if (text) {
        size_t used = (size_t)sprintf_s(text, room, "Windows refused the notice the "
                                        "loader needs to keep the files of .asi mods "
                                        "inside the Mods folder (Windows error %lu: %s). "
                                        "If these mods are loaded anyway:\n\n",
                                        global_dllNoticeError, errorText);
        for (int i = 0; i < global_hostedFileCount; ++i) {
            const HostedFile* file = &global_hostedFiles[i];
            if (!file->reason[0])
                used += (size_t)sprintf_s(text + used, room - used, "%s\\%s\n",
                                          file->folderText, file->fileText);
        }
        sprintf_s(text + used, room - used, "\n- files they write beside the game, such "
                  "as their settings and logs, land in the game folder;\n- a write to a "
                  "game file changes that game file, so the game is no longer vanilla "
                  "even without the loader.\n\nYes: load the mods anyway.\nNo: close the "
                  "game.");
        need = MultiByteToWideChar(CP_UTF8, 0, text, -1, nullptr, 0);
        wide = need > 0 ? (wchar_t*)malloc(sizeof(wchar_t) * (size_t)need) : nullptr;
    }
    int answer = IDNO;
    if (wide && MultiByteToWideChar(CP_UTF8, 0, text, -1, wide, need))
        answer = MessageBoxW(nullptr, wide, L"Endure and Survive: Universal Mod Loader",
                             MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
    free(wide);
    free(text);
    if (answer == IDYES) {
        writeLog(LOADER_TAG_HOSTED "Windows refused the DLL-load notice (Windows error "
                 "%lu: %s); the player chose to load the %d .asi mods without "
                 "redirection: their files may land in the game folder",
                 global_dllNoticeError, errorText, count);
        return;
    }
    writeLog(LOADER_TAG_HOSTED "Windows refused the DLL-load notice (Windows error %lu: "
             "%s); the player chose to close the game", global_dllNoticeError, errorText);
    ExitProcess(0);
}

static uint64_t hashOfPath(int folder, uint64_t domain, const wchar_t* path) {
    uint64_t hash = 14695981039346656037ull ^ ((uint64_t)folder << 32) ^ domain;
    for (; *path; ++path) {
        const wchar_t letter = *path >= L'a' && *path <= L'z'
                             ? (wchar_t)(*path - (L'a' - L'A')) : *path;
        hash = (hash ^ (uint64_t)letter) * 1099511628211ull;
    }
    return hash ? hash : 1;
}

static int pathNotedBefore(uint64_t key) {
    for (uint32_t i = 0; i < LOADER_SEEN_PATHS; ++i) {
        const LONG64 held = InterlockedCompareExchange64(
            &global_seenPaths[(key + i) % LOADER_SEEN_PATHS], (LONG64)key, 0);
        if (!held) return 0;
        if (held == (LONG64)key) return 1;
    }
    return 2;
}

static void pathTextForLog(const wchar_t* path, char* out, size_t room) {
    wideToUtf8(path, out, room);
    if (!out[0]) formatInto(out, room, "(a path too long to name)");
}

static void noteMapping(int folder, const char* callName, const wchar_t* oldPath,
                        const wchar_t* newPath, const char* linkWords) {
#if LOADER_REDIRECT_BETA_LINES
    if (pathNotedBefore(hashOfPath(folder, 1, oldPath))) return;
    const DWORD kept = GetLastError();
    char oldText[1400], newText[1400];
    pathTextForLog(oldPath, oldText, sizeof(oldText));
    pathTextForLog(newPath, newText, sizeof(newText));
    writeLog(LOADER_TAG_REDIRECT "%s: %s of %s %s %s",
             global_redirectFolders[folder].nameText, callName, oldText, linkWords,
             newText);
    SetLastError(kept);
#else
    (void)folder; (void)callName; (void)oldPath; (void)newPath; (void)linkWords;
#endif
}

static uint64_t hashOfCallName(uint64_t start, const char* callName) {
    uint64_t hash = start;
    for (; *callName; ++callName) hash = hash * 131 + (uint64_t)(uint8_t)*callName;
    return hash;
}

static void noteRefusedPath(int folder, const char* callName, const wchar_t* path,
                            const char* why) {
    if (pathNotedBefore(hashOfPath(folder, hashOfCallName(2, callName), path)) == 1)
        return;
    char text[1400];
    pathTextForLog(path, text, sizeof(text));
    writeLog("ERROR %s: %s of %s was refused: %s",
             global_redirectFolders[folder].nameText, callName, text, why);
}

static void noteUnmappedPath(int folder, const char* callName, const wchar_t* path,
                             const char* reason) {
    if (pathNotedBefore(hashOfPath(folder, hashOfCallName(3, callName), path)) == 1)
        return;
    char text[1400];
    pathTextForLog(path, text, sizeof(text));
    writeLog("ERROR %s: %s of %s could not be redirected (%s)",
             global_redirectFolders[folder].nameText, callName, text, reason);
}

static int nameIsExtended(const wchar_t* name) {
    if (name[0] != L'\\' || name[1] != L'\\' || (name[2] != L'?' && name[2] != L'.')
        || name[3] != L'\\')
        return 0;
    const wchar_t drive = (wchar_t)(name[4] | 0x20);
    return drive >= L'a' && drive <= L'z' && name[5] == L':'
        && (name[6] == L'\\' || name[6] == L'/');
}

static int nameIsDevice(const wchar_t* name) {
    if (name[0] == L'\\' && name[1] == L'\\' && (name[2] == L'?' || name[2] == L'.')
        && name[3] == L'\\')
        return !nameIsExtended(name);
    size_t stem = 0;
    while (name[stem] && name[stem] != L'.') {
        if (name[stem] == L'\\' || name[stem] == L'/' || name[stem] == L':') return 0;
        ++stem;
    }
    for (size_t i = stem; name[i]; ++i)
        if (name[i] == L'\\' || name[i] == L'/' || name[i] == L':') return 0;
    if (!stem || stem > 7) return 0;
    int named = 0;
    for (const wchar_t* device : deviceNames)
        named |= wcslen(device) == stem
              && CompareStringOrdinal(name, (int)stem, device, (int)stem, TRUE) == CSTR_EQUAL;
    if (!named || !name[stem]) return named;
    wchar_t full[16];
    const DWORD length = GetFullPathNameW(name, 16, full, nullptr);
    return length && length < 16 && full[0] == L'\\' && full[1] == L'\\' && full[2] == L'.';
}

static int nameIsRelative(const wchar_t* name) {
    if (name[0] == L'\\' || name[0] == L'/') return 0;
    return !(name[0] && name[1] == L':');
}

static int relativeStartsWith(const wchar_t* relative, const wchar_t* start) {
    const size_t length = wcslen(start);
    return wideStartsWith(relative, start, length)
        && (relative[length] == 0 || relative[length] == L'\\');
}

static wchar_t* pathFromParts(const wchar_t* first, const wchar_t* second, int extended,
                              const char** failed) {
    const size_t firstLength = wcslen(first);
    const size_t secondLength = second ? wcslen(second) : 0;
    const size_t total = firstLength + (secondLength ? secondLength + 1 : 0);
    const int prefixed = first[0] == L'\\' && first[1] == L'\\' && first[2] == L'?';
    const int prefix = !prefixed && (extended || total >= LOADER_PATH_LONG_FROM);
    if (total + 4 > LOADER_PATH_MOST) {
        if (failed) *failed = tooLongReason;
        return nullptr;
    }
    wchar_t* out = (wchar_t*)malloc((total + 5) * sizeof(wchar_t));
    if (!out) {
        if (failed) *failed = noMemoryReason;
        return nullptr;
    }
    wchar_t* at = out;
    if (prefix) {
        memcpy(at, L"\\\\?\\", 4 * sizeof(wchar_t));
        at += 4;
    }
    memcpy(at, first, firstLength * sizeof(wchar_t));
    at += firstLength;
    if (secondLength) {
        *at++ = L'\\';
        memcpy(at, second, secondLength * sizeof(wchar_t));
        at += secondLength;
    }
    *at = 0;
    return out;
}

static DWORD attributesOfPath(const wchar_t* path) {
    if (wcsnlen(path, LOADER_PATH_LONG_FROM) < LOADER_PATH_LONG_FROM
        || (path[0] == L'\\' && path[1] == L'\\' && path[2] == L'?'))
        return GetFileAttributesW(path);
    wchar_t* longer = pathFromParts(path, nullptr, 1, nullptr);
    if (!longer) return INVALID_FILE_ATTRIBUTES;
    const DWORD attributes = GetFileAttributesW(longer);
    free(longer);
    return attributes;
}

static int pathExists(const wchar_t* path) {
    if (attributesOfPath(path) != INVALID_FILE_ATTRIBUTES) return 1;
    const DWORD error = GetLastError();
    return error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND
        && error != ERROR_INVALID_NAME && error != ERROR_BAD_PATHNAME;
}

static int folderExists(const wchar_t* path) {
    const DWORD attributes = attributesOfPath(path);
    return attributes != INVALID_FILE_ATTRIBUTES
        && (attributes & FILE_ATTRIBUTE_DIRECTORY);
}

static void makeFoldersFor(const wchar_t* root, const wchar_t* relative,
                           const wchar_t* gameRoot) {
    const size_t length = wcslen(relative);
    wchar_t* part = (wchar_t*)malloc((length + 1) * sizeof(wchar_t));
    if (!part) return;
    memcpy(part, relative, (length + 1) * sizeof(wchar_t));
    for (size_t i = 0; i < length; ++i) {
        if (part[i] != L'\\') continue;
        part[i] = 0;
        int wanted = 1;
        if (gameRoot) {
            wchar_t* game = pathFromParts(gameRoot, part, 0, nullptr);
            wanted = game && folderExists(game);
            free(game);
        }
        if (wanted) {
            wchar_t* made = pathFromParts(root, part, 0, nullptr);
            if (made) CreateDirectoryW(made, nullptr);
            free(made);
        }
        part[i] = L'\\';
        if (!wanted) break;
    }
    free(part);
}

static void makeSharedEditsFolders(const wchar_t* relative) {
    wchar_t looseFolder[MAX_PATH];
    if (_snwprintf_s(looseFolder, MAX_PATH, _TRUNCATE, L"%s\\%s", global_modsFolderWide,
                     looseFilesName) >= 0)
        CreateDirectoryW(looseFolder, nullptr);
    CreateDirectoryW(global_sharedEditsFolder, nullptr);
    makeFoldersFor(global_sharedEditsFolder, relative, nullptr);
}

static void enterCopyLock();
static void leaveCopyLock();
static wchar_t* wideWithEnding(const wchar_t* text, const wchar_t* ending);

static DWORD copyGameFileTo(const wchar_t* gamePath, const wchar_t* own) {
    const DWORD attributes = attributesOfPath(gamePath);
    if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY))
        return CreateDirectoryW(own, nullptr) || GetLastError() == ERROR_ALREADY_EXISTS
             ? ERROR_SUCCESS : GetLastError();
    wchar_t* from = pathFromParts(gamePath, nullptr, 0, nullptr);
    wchar_t* temporary = wideWithEnding(own, L".new");
    DWORD result = from && temporary ? ERROR_SUCCESS : ERROR_NOT_ENOUGH_MEMORY;
    if (result == ERROR_SUCCESS) {
        enterCopyLock();
        if (!pathExists(own)) {
            if (!CopyFileW(from, temporary, FALSE)) {
                result = GetLastError();
            } else if (!MoveFileExW(temporary, own, 0)) {
                result = GetLastError();
                if (result == ERROR_ALREADY_EXISTS || result == ERROR_FILE_EXISTS)
                    result = ERROR_SUCCESS;
            }
            DeleteFileW(temporary);
        }
        leaveCopyLock();
    }
    free(from);
    free(temporary);
    return result;
}

static int pathIsInGame(const wchar_t* full, size_t* gameLength) {
    for (int i = 0; i < global_gameFolderFormCount; ++i) {
        const size_t length = global_gameFolderLengths[i];
        if (wideStartsWith(full, global_gameFolderForms[i], length)
            && (full[length] == 0 || full[length] == L'\\')) {
            *gameLength = length;
            return 1;
        }
    }
    return 0;
}

static void readPathFacts(const wchar_t* name, PathFacts* facts) {
    facts->full = facts->shortBuffer;
    facts->relative = nullptr;
    facts->failed = nullptr;
    facts->error = ERROR_SUCCESS;
    facts->place = LOADER_PLACE_SAME;
    facts->extended = 0;
    facts->completed = 0;
    facts->shortBuffer[0] = 0;
    if (!name[0] || nameIsDevice(name)) return;
    if (wcsnlen(name, LOADER_PATH_MOST + 1) > LOADER_PATH_MOST) {
        facts->failed = tooLongReason;
        facts->error = ERROR_FILENAME_EXCED_RANGE;
        return;
    }
    const wchar_t* body = name;
    if (nameIsExtended(name)) {
        facts->extended = 1;
        body = name + 4;
    }
    facts->completed = nameIsRelative(body);
    wchar_t* joined = nullptr;
    if (facts->completed) {
        joined = pathFromParts(global_gameFolderForms[0], body, 0, &facts->failed);
        if (!joined) {
            facts->error = facts->failed == tooLongReason ? ERROR_FILENAME_EXCED_RANGE
                                                          : ERROR_NOT_ENOUGH_MEMORY;
            return;
        }
        body = joined[0] == L'\\' && joined[1] == L'\\' && joined[2] == L'?' ? joined + 4
                                                                             : joined;
    }
    DWORD need = GetFullPathNameW(body, LOADER_PATH_SMALL, facts->shortBuffer, nullptr);
    if (need >= LOADER_PATH_SMALL) {
        facts->full = (wchar_t*)malloc((size_t)need * sizeof(wchar_t));
        if (!facts->full) {
            facts->full = facts->shortBuffer;
            facts->failed = noMemoryReason;
            facts->error = ERROR_NOT_ENOUGH_MEMORY;
            free(joined);
            return;
        }
        need = GetFullPathNameW(body, need, facts->full, nullptr);
    }
    if (!need) {
        facts->error = GetLastError();
        facts->failed = "Windows could not complete the path";
        free(joined);
        return;
    }
    free(joined);
    const wchar_t* full = facts->full;
    if (full[0] == L'\\' && full[1] == L'\\' && (full[2] == L'.' || full[2] == L'?')) {
        facts->completed = 0;
        return;
    }
    size_t gameLength = 0;
    if (!pathIsInGame(full, &gameLength)) {
        facts->place = LOADER_PLACE_OUTSIDE;
        for (int i = 0; i < global_gameFolderFormCount; ++i)
            if (global_aboveGameIni[i][0] && wideNamesMatch(full, global_aboveGameIni[i]))
                facts->place = LOADER_PLACE_ABOVE_GAME_INI;
        return;
    }
    facts->relative = full + gameLength + (full[gameLength] ? 1 : 0);
    if (relativeStartsWith(facts->relative, L"Mods")) facts->place = LOADER_PLACE_MODS;
    else if (relativeStartsWith(facts->relative, dataFolderRelative))
        facts->place = LOADER_PLACE_DATA;
    else facts->place = LOADER_PLACE_OTHER;
}

static void releasePathFacts(PathFacts* facts) {
    if (facts->full != facts->shortBuffer) free(facts->full);
    facts->full = facts->shortBuffer;
}

static void failMapping(int folder, const char* callName, const wchar_t* shown, int use,
                        const char* reason, DWORD error, MappedName* out) {
    noteUnmappedPath(folder, callName, shown, reason);
    if (use != LOADER_USE_READ) out->failure = error;
}

static void refuseMapping(int folder, const char* callName, const wchar_t* shown,
                          const char* why, MappedName* out) {
    noteRefusedPath(folder, callName, shown, why);
    out->failure = ERROR_ACCESS_DENIED;
}

static void keepGamePath(const PathFacts* facts, MappedName* out) {
    if (facts->completed)
        out->path = pathFromParts(facts->full, nullptr, facts->extended, nullptr);
}

static int relativeIsProtected(const wchar_t* relative) {
    const wchar_t* slash = wcschr(relative, L'\\');
    if (!slash)
        for (const wchar_t* name : protectedGameFiles)
            if (wideNamesMatch(relative, name)) return 1;
    for (const wchar_t* folder : protectedGameFolders)
        if (relativeStartsWith(relative, folder) && slash) return 1;
    const size_t length = wcslen(relative);
    if (length < 4) return 0;
    for (const wchar_t* extension : protectedGameExtensions)
        if (wideNamesMatch(relative + length - 4, extension)) return 1;
    return 0;
}

static void mapOtherPath(int folder, const char* callName, const PathFacts* facts, int use,
                         int mayCreate, MappedName* out) {
    static const char protectedWhy[] = "the game cannot be made to read a copy of it, "
                                       "and the game's own file must stay as it is";
    static const char linkWhy[] = "a link into the game's folder would let writes "
                                  "change a game file";
    const wchar_t* relative = facts->relative;
    const int gameFileExists = pathExists(facts->full);
    if (gameFileExists && relativeIsProtected(relative)) {
        if (use == LOADER_USE_READ) {
            keepGamePath(facts, out);
            return;
        }
        refuseMapping(folder, callName, facts->full,
                      use == LOADER_USE_LINK_TARGET ? linkWhy : protectedWhy, out);
        return;
    }
    const char* failed = nullptr;
    wchar_t* own = pathFromParts(global_hostedFolders[folder], relative, facts->extended,
                                 &failed);
    if (!own) {
        failMapping(folder, callName, facts->full, use, failed,
                    failed == tooLongReason ? ERROR_FILENAME_EXCED_RANGE
                                            : ERROR_NOT_ENOUGH_MEMORY, out);
        return;
    }
    const int ownExists = pathExists(own);
    DWORD copied = ERROR_SUCCESS;
    switch (use) {
        case LOADER_USE_READ:
        case LOADER_USE_LINK_TARGET:
            if (ownExists) break;
            if (gameFileExists) {
                free(own);
                if (use == LOADER_USE_LINK_TARGET)
                    refuseMapping(folder, callName, facts->full, linkWhy, out);
                else
                    keepGamePath(facts, out);
                return;
            }
            if (mayCreate)
                makeFoldersFor(global_hostedFolders[folder], relative,
                               global_gameFolderForms[0]);
            break;
        case LOADER_USE_WRITE:
        case LOADER_USE_FOLDER:
            makeFoldersFor(global_hostedFolders[folder], relative,
                           global_gameFolderForms[0]);
            break;
        case LOADER_USE_KEEP:
        case LOADER_USE_CHANGE:
        case LOADER_USE_TRUNCATE:
        case LOADER_USE_DELETE_ON_CLOSE:
        case LOADER_USE_KEEP_DELETABLE:
            makeFoldersFor(global_hostedFolders[folder], relative,
                           global_gameFolderForms[0]);
            if (gameFileExists && !ownExists) copied = copyGameFileTo(facts->full, own);
            break;
        case LOADER_USE_MOVE_SOURCE:
            makeFoldersFor(global_hostedFolders[folder], relative,
                           global_gameFolderForms[0]);
            if (gameFileExists && !ownExists) copied = copyGameFileTo(facts->full, own);
            break;
        default:
            break;
    }
    if (copied != ERROR_SUCCESS) {
        char reason[768], text[640];
        windowsErrorTextUtf8(copied, text, sizeof(text));
        formatInto(reason, sizeof(reason), "the game's file could not be copied into the "
                   "mod's folder first: Windows error %lu: %s", copied, text);
        failMapping(folder, callName, facts->full, use, reason, copied, out);
        free(own);
        return;
    }
    out->path = own;
    noteMapping(folder, callName, facts->full, own, "goes to");
}

struct CopyRecord {
    char*    gamePath;
    char*    originalFile;
    uint64_t originalSize;
    FILETIME originalTime;
    char*    source;
    uint64_t sourceSize;
    FILETIME sourceTime;
    int      hasSourceFacts;
    char*    fromArchive;
    char*    fromEntry;
    int      directWrite;
    char*    writtenBy;
};

#define LOADER_STORE_MEMORY_MOST  (10u * 1024u * 1024u)
#define LOADER_STORE_CHUNK_BYTES  (1024u * 1024u)
#define LOADER_DEFERRED_LINES     16
#define LOADER_DEFERRED_LINE_ROOM 1536

struct RemapLine {
    uint64_t key;
    char*    target;
};

struct GameArchive {
    wchar_t* path;
    char*    name;
    char*    relative;
    char*    mount;
};

struct SourceLine {
    wchar_t* path;
    char*    name;
    int      isFolder;
    int      unusable;
    int32_t  listedAt;
    int      foundAt;
    int      packState;
    wchar_t* packedPath;
};

enum PackState {
    LOADER_PACK_PENDING,
    LOADER_PACK_SERVED,
    LOADER_PACK_NOT_SERVED
};

enum WinnerKind {
    LOADER_WINNER_NONE,
    LOADER_WINNER_LOOSE,
    LOADER_WINNER_MOD_ARCHIVE,
    LOADER_WINNER_GAME_ARCHIVE,
    LOADER_WINNER_DISK
};

struct SourceHit {
    int      kind;
    wchar_t* file;
    char*    name;
    char*    relative;
    char*    entry;
    char*    spelled;
    uint64_t size;
    FILETIME time;
};

struct SourceSearch {
    SourceHit winner;
    SourceHit vanilla;
};

struct DataPath {
    char*    game;
    char*    full;
    wchar_t* copy;
    wchar_t* relative;
};

struct DeferredLine {
    char  text[LOADER_DEFERRED_LINE_ROOM];
    DWORD error;
};

#pragma pack(push, 1)
struct StoreHeader {
    char     magic[8];
    uint32_t format;
    uint32_t archiveLength;
    uint32_t writersLength;
    uint32_t rangeCount;
    uint32_t extentCount;
    uint32_t reserved;
    uint64_t vanillaSize;
    uint64_t vanillaTime;
    uint64_t logicalSize;
    uint64_t baseSize;
};
#pragma pack(pop)

struct StoreRange {
    uint64_t first;
    uint64_t last;
};

struct StoreExtent {
    uint64_t start;
    uint64_t length;
    uint64_t where;
    int      inMemory;
};

struct ArchiveStore {
    ArchiveStore*    next;
    wchar_t*         archivePath;
    wchar_t*         storePath;
    char*            archiveText;
    char*            archiveName;
    char*            mount;
    char*            writers;
    CRITICAL_SECTION lock;
    HANDLE           vanilla;
    HANDLE           saved;
    uint64_t         vanillaSize;
    FILETIME         vanillaTime;
    uint64_t         logicalSize;
    uint64_t         baseSize;
    StoreRange*      ranges;
    uint32_t         rangeCount;
    uint32_t         rangeRoom;
    StoreExtent*     extents;
    uint32_t         extentCount;
    uint32_t         extentRoom;
    uint8_t*         memory;
    uint32_t         memoryUsed;
    uint32_t         memoryRoom;
    uint64_t         savedDataAt;
    LONG             open;
    int              dirty;
    int              changedSinceRun;
    volatile LONG    runWanted;
};

static const char     storeMagic[8] = { 'E', 'S', 'C', 'H', 'A', 'N', 'G', 'E' };
static const uint32_t storeFormat = 1;
static const char     sourceTheGame[] = "the game";
static const char     sourceNewFile[] = "new file";
static const char     recordFileName[] = "shared_edits_record.ini";
static const wchar_t  recordFileNameWide[] = L"shared_edits_record.ini";
static const wchar_t  storeNameEnd[] = L"_changes.bin";
static const wchar_t  setAsideName[] = L"disabled\\Set Aside";

static RemapLine*     global_remapLines = nullptr;
static size_t         global_remapCount = 0;
static GameArchive*   global_gameArchives = nullptr;
static int            global_gameArchiveCount = 0;
static SourceLine*    global_sourceLines = nullptr;
static int            global_sourceLineCount = 0;
static int            global_sourceLineRoom = 0;
static wchar_t        global_ownFolderWide[MAX_PATH];
static wchar_t        global_gameFolderWide[MAX_PATH];
static wchar_t        global_dataFolderWide[MAX_PATH];
static CopyRecord*    global_copyRecords = nullptr;
static int            global_copyRecordCount = 0;
static int            global_copyRecordRoom = 0;
static DWORD          global_recordError = ERROR_SUCCESS;
static DeferredLine   global_deferredLines[LOADER_DEFERRED_LINES];
static int            global_deferredLineCount = 0;
static ArchiveStore*  global_stores = nullptr;
static SRWLOCK        global_storeListLock = SRWLOCK_INIT;
static HANDLE         global_storeRunEvent = nullptr;
static char*          global_setAsideText = nullptr;
static size_t         global_setAsideUsed = 0;
static size_t         global_setAsideRoom = 0;
static int            global_setAsideCount = 0;

static void enterCopyLock() {
    EnterCriticalSection(&global_copyLock);
}

static void deferWindowsLine(DWORD error, const char* text) {
    if (global_deferredLineCount >= LOADER_DEFERRED_LINES) {
        writeLog("%s (Windows error %lu)", text, error);
        return;
    }
    DeferredLine* line = &global_deferredLines[global_deferredLineCount++];
    line->error = error;
    formatInto(line->text, sizeof(line->text), "%s", text);
}

static void leaveCopyLock() {
    DeferredLine lines[LOADER_DEFERRED_LINES];
    const int count = global_deferredLineCount;
    if (count) memcpy(lines, global_deferredLines, sizeof(DeferredLine) * (size_t)count);
    global_deferredLineCount = 0;
    const DWORD recordError = global_recordError;
    global_recordError = ERROR_SUCCESS;
    LeaveCriticalSection(&global_copyLock);
    for (int i = 0; i < count; ++i) {
        char text[768];
        windowsErrorTextUtf8(lines[i].error, text, sizeof(text));
        writeLog("%s (Windows error %lu: %s)", lines[i].text, lines[i].error, text);
    }
    if (recordError != ERROR_SUCCESS) {
        char text[768];
        windowsErrorTextUtf8(recordError, text, sizeof(text));
        writeLog("ERROR SHARED EDITS %s could not be written, so it does not show the "
                 "latest copies (Windows error %lu: %s)", recordFileName, recordError, text);
    }
}

static wchar_t* wideOfUtf8(const char* text) {
    const int need = MultiByteToWideChar(CP_UTF8, 0, text, -1, nullptr, 0);
    if (need <= 0) return nullptr;
    wchar_t* out = (wchar_t*)malloc((size_t)need * sizeof(wchar_t));
    if (out && !MultiByteToWideChar(CP_UTF8, 0, text, -1, out, need)) {
        free(out);
        return nullptr;
    }
    return out;
}

static char* textWithPrefix(const char* prefix, const char* text) {
    const size_t prefixLength = strlen(prefix);
    const size_t length = strlen(text);
    char* out = (char*)malloc(prefixLength + length + 1);
    if (!out) return nullptr;
    memcpy(out, prefix, prefixLength);
    memcpy(out + prefixLength, text, length + 1);
    return out;
}

static void slashesToBack(wchar_t* text) {
    for (; *text; ++text)
        if (*text == L'/') *text = L'\\';
}

static void slashesToForward(char* text) {
    for (; *text; ++text)
        if (*text == '\\') *text = '/';
}

static uint64_t fingerprintOfText(const char* text, size_t length) {
    uint64_t hash = 14695981039346656037ull;
    for (size_t i = 0; i < length; ++i)
        hash = (hash ^ (uint64_t)(uint8_t)text[i]) * 1099511628211ull;
    return hash;
}

static int compareRemapLines(const void* a, const void* b) {
    const uint64_t first = ((const RemapLine*)a)->key;
    const uint64_t second = ((const RemapLine*)b)->key;
    return first < second ? -1 : first > second ? 1 : 0;
}

static int hexValue(char letter) {
    if (letter >= '0' && letter <= '9') return letter - '0';
    if (letter >= 'a' && letter <= 'f') return letter - 'a' + 10;
    if (letter >= 'A' && letter <= 'F') return letter - 'A' + 10;
    return -1;
}

static void readRemapLines() {
    wchar_t path[MAX_PATH];
    if (_snwprintf_s(path, MAX_PATH, _TRUNCATE, L"%s\\remap.txt", global_gameFolderWide) < 0)
        return;
    DWORD length = 0, error = ERROR_SUCCESS;
    char* text = readFileTextWide(path, &length, &error);
    if (!text) {
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) {
            char words[768];
            windowsErrorTextUtf8(error, words, sizeof(words));
            writeLog("ERROR SHARED EDITS remap.txt could not be read, so renamed game "
                     "files keep the names the mods give them (Windows error %lu: %s)",
                     error, words);
        }
        return;
    }
    size_t room = 256;
    RemapLine* lines = (RemapLine*)malloc(sizeof(RemapLine) * room);
    size_t count = 0;
    const char* end = text + length;
    const char* at = text;
    while (lines && at < end) {
        const char* first = at;
        while (at < end && *at != '\r' && *at != '\n') ++at;
        const char* last = at;
        while (at < end && (*at == '\r' || *at == '\n')) ++at;
        if (last - first < 18 || (first[0] == 'f' && first[1] == ':') || first[16] != ' ')
            continue;
        uint64_t key = 0;
        int isNumber = 1;
        for (int i = 0; i < 16 && isNumber; ++i) {
            const int digit = hexValue(first[i]);
            if (digit < 0) isNumber = 0;
            else key = (key << 4) | (uint64_t)digit;
        }
        const char* target = first + 17;
        const size_t targetLength = (size_t)(last - target);
        if (!isNumber || fingerprintOfText(target, targetLength) == key) continue;
        if (count == room) {
            room *= 2;
            RemapLine* more = (RemapLine*)realloc(lines, sizeof(RemapLine) * room);
            if (!more) {
                free(lines);
                lines = nullptr;
                break;
            }
            lines = more;
        }
        char* kept = (char*)malloc(targetLength + 1);
        if (!kept) continue;
        memcpy(kept, target, targetLength);
        kept[targetLength] = 0;
        lines[count].key = key;
        lines[count].target = kept;
        ++count;
    }
    free(text);
    if (!lines) {
        writeLog("ERROR SHARED EDITS remap.txt could not be read: no memory was left, so "
                 "renamed game files keep the names the mods give them");
        return;
    }
    qsort(lines, count, sizeof(RemapLine), compareRemapLines);
    global_remapLines = lines;
    global_remapCount = count;
}

static const char* remapTargetOf(const char* name) {
    if (!global_remapCount) return nullptr;
    RemapLine key;
    key.key = fingerprintOfText(name, strlen(name));
    key.target = nullptr;
    const RemapLine* found = (const RemapLine*)bsearch(&key, global_remapLines,
                                                       global_remapCount, sizeof(RemapLine),
                                                       compareRemapLines);
    return found ? found->target : nullptr;
}

static char* remappedGamePath(char* path) {
    const int underBin = strncmp(path, "bin/", 4) == 0;
    const char* target = remapTargetOf(underBin ? path + 4 : path);
    if (!target) return path;
    char* renamed = textWithPrefix(underBin ? "bin/" : "", target);
    if (!renamed) return path;
    free(path);
    return renamed;
}

static const wchar_t* restUnderData(const wchar_t* relative) {
    const size_t length = wcslen(dataFolderRelative);
    return relative[length] ? relative + length + 1 : relative + length;
}

static void releaseDataPath(DataPath* path) {
    free(path->game);
    free(path->full);
    free(path->copy);
    free(path->relative);
    memset(path, 0, sizeof(*path));
}

static int fillDataPathNames(DataPath* path, char* game, int extended, const char** failed) {
    free(path->game);
    free(path->full);
    free(path->copy);
    free(path->relative);
    path->game = game;
    path->copy = nullptr;
    path->relative = nullptr;
    path->full = game[0] ? textWithPrefix("build/pc/main/", game) : _strdup("build/pc/main");
    if (!path->full) {
        *failed = noMemoryReason;
        return 0;
    }
    path->relative = wideOfUtf8(path->full);
    if (!path->relative) {
        *failed = noMemoryReason;
        return 0;
    }
    slashesToBack(path->relative);
    path->copy = pathFromParts(global_sharedEditsFolder, path->relative, extended, failed);
    return path->copy != nullptr;
}

static int readDataPath(const wchar_t* relative, int extended, DataPath* path,
                        const char** failed) {
    memset(path, 0, sizeof(*path));
    char* game = utf8Copy(restUnderData(relative));
    if (!game) {
        *failed = noMemoryReason;
        return 0;
    }
    slashesToForward(game);
    game = remappedGamePath(game);
    return fillDataPathNames(path, game, extended, failed);
}

static int respellDataPath(DataPath* path, const char* spelled, int extended,
                           const char** failed) {
    if (strcmp(path->game, spelled) == 0) return 1;
    char* game = _strdup(spelled);
    if (!game) {
        *failed = noMemoryReason;
        return 0;
    }
    return fillDataPathNames(path, game, extended, failed);
}

static int fileFactsOf(const wchar_t* path, uint64_t* size, FILETIME* time) {
    wchar_t* longer = nullptr;
    const wchar_t* asked = path;
    if (wcsnlen(path, LOADER_PATH_LONG_FROM) >= LOADER_PATH_LONG_FROM) {
        longer = pathFromParts(path, nullptr, 1, nullptr);
        if (!longer) return 0;
        asked = longer;
    }
    WIN32_FILE_ATTRIBUTE_DATA facts;
    const int found = GetFileAttributesExW(asked, GetFileExInfoStandard, &facts)
                   && !(facts.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
    free(longer);
    if (!found) return 0;
    if (size) *size = ((uint64_t)facts.nFileSizeHigh << 32) | facts.nFileSizeLow;
    if (time) *time = facts.ftLastWriteTime;
    return 1;
}

static void addGameArchivesIn(const wchar_t* sub, const char* subText) {
    wchar_t pattern[MAX_PATH];
    if (sub[0]) {
        if (_snwprintf_s(pattern, MAX_PATH, _TRUNCATE, L"%s\\%s\\*.psarc",
                         global_dataFolderWide, sub) < 0)
            return;
    } else if (_snwprintf_s(pattern, MAX_PATH, _TRUNCATE, L"%s\\*.psarc",
                            global_dataFolderWide) < 0) {
        return;
    }
    WIN32_FIND_DATAW entry;
    const HANDLE search = FindFirstFileExW(pattern, FindExInfoBasic, &entry,
                                           FindExSearchNameMatch, nullptr, 0);
    if (search == INVALID_HANDLE_VALUE) return;
    do {
        const size_t length = wcslen(entry.cFileName);
        if (length <= 6 || !wideNamesMatch(entry.cFileName + length - 6, L".psarc")
            || (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            continue;
        GameArchive* more = (GameArchive*)realloc(global_gameArchives,
                                                  sizeof(GameArchive)
                                                      * (size_t)(global_gameArchiveCount + 1));
        if (!more) break;
        global_gameArchives = more;
        GameArchive archive;
        memset(&archive, 0, sizeof(archive));
        char* name = utf8Copy(entry.cFileName);
        if (!name) continue;
        char stem[MAX_PATH * 3];
        formatInto(stem, sizeof(stem), "%s", name);
        stem[strlen(stem) - 6] = 0;
        char mount[MAX_PATH * 3];
        if (!sub[0]) {
            formatInto(mount, sizeof(mount), "%s",
                       sameLetters(stem, "bin") || sameLetters(stem, "shaders") ? "bin" : "");
        } else if (strcmp(subText, "speech1") == 0) {
            formatInto(mount, sizeof(mount), "speech1/%s", stem);
        } else {
            char* lastDash = strrchr(stem, '-');
            if (lastDash) *lastDash = 0;
            formatInto(mount, sizeof(mount), "tts1/%s", stem);
        }
        char relative[MAX_PATH * 3];
        if (sub[0]) formatInto(relative, sizeof(relative), "build/pc/main/%s/%s", subText, name);
        else formatInto(relative, sizeof(relative), "build/pc/main/%s", name);
        wchar_t path[MAX_PATH];
        if (sub[0])
            _snwprintf_s(path, MAX_PATH, _TRUNCATE, L"%s\\%s\\%s", global_dataFolderWide, sub,
                         entry.cFileName);
        else
            _snwprintf_s(path, MAX_PATH, _TRUNCATE, L"%s\\%s", global_dataFolderWide,
                         entry.cFileName);
        archive.path = _wcsdup(path);
        archive.name = name;
        archive.relative = _strdup(relative);
        archive.mount = _strdup(mount);
        if (!archive.path || !archive.relative || !archive.mount) {
            free(archive.path);
            free(archive.name);
            free(archive.relative);
            free(archive.mount);
            continue;
        }
        global_gameArchives[global_gameArchiveCount++] = archive;
    } while (FindNextFileW(search, &entry));
    FindClose(search);
}

static void listGameArchives() {
    addGameArchivesIn(L"", "");
    addGameArchivesIn(L"speech1", "speech1");
    addGameArchivesIn(L"tts1", "tts1");
}

static SourceLine* addSourceLine() {
    if (global_sourceLineCount == global_sourceLineRoom) {
        const int room = global_sourceLineRoom ? global_sourceLineRoom * 2 : 64;
        SourceLine* more = (SourceLine*)realloc(global_sourceLines,
                                                sizeof(SourceLine) * (size_t)room);
        if (!more) return nullptr;
        global_sourceLines = more;
        global_sourceLineRoom = room;
    }
    SourceLine* line = &global_sourceLines[global_sourceLineCount];
    memset(line, 0, sizeof(*line));
    line->listedAt = INT32_MAX;
    line->foundAt = global_sourceLineCount;
    ++global_sourceLineCount;
    return line;
}

static void addSourceArchive(const wchar_t* path) {
    if (wcslen(path) > (inPartOne() ? fiosPathMost : partTwoPathMost)) return;
    const wchar_t* slash = wcsrchr(path, L'\\');
    char* name = utf8Copy(slash ? slash + 1 : path);
    wchar_t* kept = _wcsdup(path);
    SourceLine* line = name && kept ? addSourceLine() : nullptr;
    if (!line) {
        free(name);
        free(kept);
        return;
    }
    line->path = kept;
    line->name = name;
    char reason[512];
    line->unusable = archiveProblem(path, reason, sizeof(reason));
}

static void addLooseFileFolders() {
    wchar_t pattern[MAX_PATH];
    if (_snwprintf_s(pattern, MAX_PATH, _TRUNCATE, L"%s\\%s\\*", global_modsFolderWide,
                     looseFilesName) < 0)
        return;
    WIN32_FIND_DATAW entry;
    const HANDLE search = FindFirstFileExW(pattern, FindExInfoBasic, &entry,
                                           FindExSearchNameMatch, nullptr, 0);
    if (search == INVALID_HANDLE_VALUE) return;
    do {
        if (!(entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            || wcscmp(entry.cFileName, L".") == 0 || wcscmp(entry.cFileName, L"..") == 0
            || wideNamesMatch(entry.cFileName, L"Shared Edits"))
            continue;
        wchar_t path[MAX_PATH];
        if (_snwprintf_s(path, MAX_PATH, _TRUNCATE, L"%s\\%s\\%s", global_modsFolderWide,
                         looseFilesName, entry.cFileName) < 0)
            continue;
        char* name = utf8Copy(entry.cFileName);
        wchar_t* kept = _wcsdup(path);
        SourceLine* line = name && kept ? addSourceLine() : nullptr;
        if (!line) {
            free(name);
            free(kept);
            continue;
        }
        line->path = kept;
        line->name = name;
        line->isFolder = 1;
    } while (FindNextFileW(search, &entry));
    FindClose(search);
}

static int compareSourceLines(const void* pa, const void* pb) {
    const SourceLine* a = (const SourceLine*)pa;
    const SourceLine* b = (const SourceLine*)pb;
    if (a->listedAt != b->listedAt) return a->listedAt < b->listedAt ? -1 : 1;
    if (a->listedAt == INT32_MAX) {
        if (a->isFolder != b->isFolder) return a->isFolder ? 1 : -1;
        const int byName = compareUtf8Names(&a->name, &b->name);
        if (byName) return byName;
    }
    return a->foundAt < b->foundAt ? -1 : a->foundAt > b->foundAt ? 1 : 0;
}

static void listSourceLines() {
    wchar_t path[fiosPathMost + 1];
    const size_t length = wcslen(global_modsFolderWide);
    if (length && length < fiosPathMost) {
        memcpy(path, global_modsFolderWide, (length + 1) * sizeof(wchar_t));
        searchForArchives(path, length, fiosPathMost + 1, 0, nullptr, 0, nullptr, 0,
                          addSourceArchive);
    }
    addLooseFileFolders();
    NameList order;
    if (readLoadOrder(&order, 0, nullptr, nullptr, nullptr, 0, "the mods' versions of a "
                      "game file are searched in alphabetical order")) {
        for (int i = 0; i < global_sourceLineCount; ++i) {
            SourceLine* line = &global_sourceLines[i];
            for (int at = 0; at < order.count; ++at) {
                const int same = line->isFolder ? sameFileName(order.names[at], line->name)
                                                : strcmp(order.names[at], line->name) == 0;
                if (same) {
                    line->listedAt = at;
                    break;
                }
            }
        }
        freeNameList(&order);
    }
    if (global_sourceLineCount > 1)
        qsort(global_sourceLines, (size_t)global_sourceLineCount, sizeof(SourceLine),
              compareSourceLines);
}

static int tableIndexOf(const PsarArchive* archive, const char* name, uint32_t* index) {
    const size_t length = strlen(name);
    const int slash = (archive->flags & psarAbsolutePaths) ? 1 : 0;
    char* work = (char*)malloc(length + 2);
    if (!work) return 0;
    if (slash) work[0] = '/';
    memcpy(work + slash, name, length + 1);
    if (archive->flags & psarIgnoreCase)
        for (size_t i = 0; i < length; ++i)
            work[i + (size_t)slash] = lowerLetter(work[i + (size_t)slash]);
    uint8_t digest[16];
    md5(work, length + (size_t)slash, digest);
    free(work);
    for (uint32_t i = 1; i < archive->entryCount; ++i)
        if (memcmp(archive->table + (size_t)i * archive->entrySize, digest, 16) == 0) {
            *index = i;
            return 1;
        }
    return 0;
}

static char* spelledInManifest(const PsarArchive* archive, const char* name) {
    uint32_t length = 0;
    uint8_t* text = readPsarEntry(archive, 0, &length);
    if (!text) return nullptr;
    char* found = nullptr;
    uint32_t at = 0;
    while (at < length && !found) {
        while (at < length && (text[at] == '\n' || text[at] == '\r' || !text[at])) ++at;
        const uint32_t first = at;
        while (at < length && text[at] != '\n' && text[at] != '\r' && text[at]) ++at;
        if (at == first) break;
        text[at] = 0;
        if (sameLetters((const char*)text + first, name)) found = _strdup((const char*)text + first);
        ++at;
    }
    free(text);
    return found;
}

static int archiveHolds(const wchar_t* path, const char* name, int caseless, char** spelled) {
    ArchiveReader reader;
    char reason[512];
    int found = 0;
    if (openArchive(path, &reader, reason, sizeof(reason))
        && readPsarTable(&reader.archive, reason, sizeof(reason))) {
        if (caseless) {
            char* named = spelledInManifest(&reader.archive, name);
            if (named) {
                found = 1;
                *spelled = named;
            }
        } else {
            uint32_t index = 0;
            found = tableIndexOf(&reader.archive, name, &index);
            if (found) *spelled = _strdup(name);
        }
    }
    closeArchive(&reader);
    return found && *spelled;
}

static const char* nameUnderMount(const GameArchive* archive, const char* gamePath, int caseless) {
    const size_t length = strlen(archive->mount);
    if (!length) return gamePath;
    if (caseless ? !startsWithLetters(gamePath, archive->mount)
                 : strncmp(gamePath, archive->mount, length) != 0)
        return nullptr;
    return gamePath[length] == '/' ? gamePath + length + 1 : nullptr;
}

static void releaseSourceHit(SourceHit* hit) {
    free(hit->file);
    free(hit->name);
    free(hit->relative);
    free(hit->entry);
    free(hit->spelled);
    memset(hit, 0, sizeof(*hit));
}

static void releaseSourceSearch(SourceSearch* search) {
    releaseSourceHit(&search->winner);
    releaseSourceHit(&search->vanilla);
}

static int fillArchiveHit(SourceHit* hit, int kind, const wchar_t* path, const char* name,
                          const char* relative, const char* mount, char* entrySpelled) {
    hit->kind = kind;
    hit->file = _wcsdup(path);
    hit->name = _strdup(name);
    hit->relative = relative ? _strdup(relative) : nullptr;
    hit->entry = entrySpelled;
    hit->spelled = mount[0] ? nullptr : _strdup(entrySpelled);
    if (mount[0]) {
        char* withSlash = textWithPrefix(mount, "/");
        hit->spelled = withSlash ? textWithPrefix(withSlash, entrySpelled) : nullptr;
        free(withSlash);
    }
    return hit->file && hit->name && hit->spelled
        && fileFactsOf(path, &hit->size, &hit->time);
}

static int copySourceHit(SourceHit* to, const SourceHit* from) {
    memset(to, 0, sizeof(*to));
    to->kind = from->kind;
    to->size = from->size;
    to->time = from->time;
    to->file = _wcsdup(from->file);
    to->name = _strdup(from->name);
    to->relative = from->relative ? _strdup(from->relative) : nullptr;
    to->entry = from->entry ? _strdup(from->entry) : nullptr;
    to->spelled = _strdup(from->spelled);
    return to->file && to->name && to->spelled;
}

static void searchGameArchives(const char* gamePath, int caseless, SourceHit* hit) {
    for (int pass = 0; pass < 2 && !hit->kind; ++pass)
        for (int i = 0; i < global_gameArchiveCount && !hit->kind; ++i) {
            const GameArchive* archive = &global_gameArchives[i];
            if ((pass == 0) != (archive->mount[0] != 0)) continue;
            const char* name = nameUnderMount(archive, gamePath, caseless);
            if (!name) continue;
            char* spelled = nullptr;
            if (archiveHolds(archive->path, name, caseless, &spelled)
                && !fillArchiveHit(hit, LOADER_WINNER_GAME_ARCHIVE, archive->path, archive->name,
                                   archive->relative, archive->mount, spelled)) {
                releaseSourceHit(hit);
            }
        }
}

static void searchPackedFolder(const SourceLine* line, const char* gamePath, int caseless,
                               SourceHit* hit) {
    if (line->packState != LOADER_PACK_SERVED) return;
    char* spelled = nullptr;
    if (!archiveHolds(line->packedPath, gamePath, caseless, &spelled)) return;
    if (!fillArchiveHit(hit, LOADER_WINNER_MOD_ARCHIVE, line->packedPath, line->name, nullptr, "",
                        spelled)) {
        releaseSourceHit(hit);
        return;
    }
    wchar_t* rest = wideOfUtf8(spelled);
    if (!rest) return;
    slashesToBack(rest);
    wchar_t* file = pathFromParts(line->path, rest, 0, nullptr);
    free(rest);
    if (file) fileFactsOf(file, &hit->size, &hit->time);
    free(file);
}

static int dataFolderHolds(const wchar_t* name);

static int looseFileLeftOut(const wchar_t* relative) {
    const wchar_t* slash = wcsrchr(relative, L'\\');
    if (isVortexMarker(slash ? slash + 1 : relative)) return 1;
    return !slash && !dataFolderHolds(relative);
}

static void searchSourceLines(const char* gamePath, int movie, int caseless, SourceHit* hit) {
    for (int i = global_sourceLineCount - 1; i >= 0 && !hit->kind; --i) {
        const SourceLine* line = &global_sourceLines[i];
        if (line->unusable) continue;
        if (line->isFolder && !movie && line->packState != LOADER_PACK_PENDING) {
            searchPackedFolder(line, gamePath, caseless, hit);
            continue;
        }
        if (line->isFolder) {
            if (caseless) continue;
            wchar_t* rest = wideOfUtf8(gamePath);
            if (!rest) continue;
            slashesToBack(rest);
            if (looseFileLeftOut(rest)) {
                free(rest);
                continue;
            }
            wchar_t* file = pathFromParts(line->path, rest, 0, nullptr);
            free(rest);
            if (file && fileFactsOf(file, &hit->size, &hit->time)) {
                hit->kind = LOADER_WINNER_LOOSE;
                hit->file = file;
                hit->name = _strdup(line->name);
                hit->spelled = _strdup(gamePath);
                if (!hit->name || !hit->spelled) releaseSourceHit(hit);
            } else {
                free(file);
            }
            continue;
        }
        if (movie) continue;
        char* spelled = nullptr;
        if (archiveHolds(line->path, gamePath, caseless, &spelled)
            && !fillArchiveHit(hit, LOADER_WINNER_MOD_ARCHIVE, line->path, line->name, nullptr,
                               "", spelled))
            releaseSourceHit(hit);
    }
}

static int gamePathIsOpaque(const char* gamePath) {
    return inPartOne() && strncmp(gamePath, "speech1/", 8) == 0
        && strchr(gamePath + 8, '/') != nullptr;
}

static void searchDisk(const char* gamePath, SourceHit* hit) {
    if (gamePathIsOpaque(gamePath)) return;
    wchar_t* rest = wideOfUtf8(gamePath);
    if (!rest) return;
    slashesToBack(rest);
    wchar_t* file = pathFromParts(global_dataFolderWide, rest, 0, nullptr);
    free(rest);
    if (!file || !fileFactsOf(file, &hit->size, &hit->time)) {
        free(file);
        return;
    }
    hit->kind = LOADER_WINNER_DISK;
    hit->file = file;
    const char* slash = strrchr(gamePath, '/');
    hit->name = _strdup(slash ? slash + 1 : gamePath);
    hit->relative = textWithPrefix("build/pc/main/", gamePath);
    hit->spelled = _strdup(gamePath);
    if (!hit->name || !hit->relative || !hit->spelled) releaseSourceHit(hit);
}

static void searchSources(const char* gamePath, SourceSearch* out) {
    memset(out, 0, sizeof(*out));
    const int movie = !inPartOne() && strncmp(gamePath, "movie1/", 7) == 0;
    searchSourceLines(gamePath, movie, 0, &out->winner);
    if (!movie) searchGameArchives(gamePath, 0, &out->vanilla);
    if (!out->vanilla.kind) searchDisk(gamePath, &out->vanilla);
    if (!out->winner.kind && out->vanilla.kind && !copySourceHit(&out->winner, &out->vanilla))
        releaseSourceHit(&out->winner);
    if (out->winner.kind || movie) return;
    searchSourceLines(gamePath, 0, 1, &out->winner);
    searchGameArchives(gamePath, 1, &out->vanilla);
    if (!out->winner.kind && out->vanilla.kind && !copySourceHit(&out->winner, &out->vanilla))
        releaseSourceHit(&out->winner);
}

static int heldOnlyInsideArchive(const char* gamePath) {
    if (strncmp(gamePath, "bin/dc1/", 8) != 0) return 0;
    const GameArchive* bin = nullptr;
    for (int i = 0; i < global_gameArchiveCount && !bin; ++i)
        if (sameLetters(global_gameArchives[i].name, "bin.psarc")) bin = &global_gameArchives[i];
    if (!bin) return 0;
    ArchiveReader reader;
    char reason[512];
    int held = 0;
    if (openArchive(bin->path, &reader, reason, sizeof(reason))
        && readPsarTable(&reader.archive, reason, sizeof(reason))) {
        uint32_t index = 0;
        if (tableIndexOf(&reader.archive, "dc1/startup-dc-files.psarc", &index)) {
            uint32_t firstBlock = 0;
            uint64_t length = 0, place = 0;
            psarEntry(&reader.archive, index, &firstBlock, &length, &place);
            ArchiveSource entry;
            memset(&entry, 0, sizeof(entry));
            entry.file = INVALID_HANDLE_VALUE;
            entry.kind = LOADER_SOURCE_ENTRY;
            entry.archive = &reader.archive;
            entry.entry = index;
            entry.size = length;
            ArchiveSource wrapped;
            memset(&wrapped, 0, sizeof(wrapped));
            wrapped.file = INVALID_HANDLE_VALUE;
            ArchiveSource* source = &entry;
            uint8_t header[32];
            int ok = readSource(&entry, 0, header, sizeof(header));
            if (ok && memcmp(header, "DSAR", 4) == 0) {
                const uint32_t records = littleEndian32(header + 8);
                wrapped.kind = LOADER_SOURCE_WRAPPED;
                wrapped.outer = &entry;
                wrapped.size = littleEndian64(header + 16);
                wrapped.recordCount = records;
                ok = records && records <= archiveReadMostBytes / 32;
                if (ok) wrapped.records = (uint8_t*)malloc((size_t)records * 32);
                ok = ok && wrapped.records
                  && readSource(&entry, 32, wrapped.records, records * 32);
                source = &wrapped;
            }
            PsarArchive inner;
            memset(&inner, 0, sizeof(inner));
            if (ok && readPsarHeader(source, &inner, reason, sizeof(reason))
                && readPsarTable(&inner, reason, sizeof(reason))) {
                uint32_t innerIndex = 0;
                held = tableIndexOf(&inner, gamePath + 8, &innerIndex);
            }
            free(inner.table);
            closeSource(&wrapped);
            closeSource(&entry);
        }
    }
    closeArchive(&reader);
    return held;
}

static wchar_t* wideWithEnding(const wchar_t* text, const wchar_t* ending) {
    const size_t length = wcslen(text);
    const size_t endingLength = wcslen(ending);
    wchar_t* out = (wchar_t*)malloc((length + endingLength + 1) * sizeof(wchar_t));
    if (!out) return nullptr;
    memcpy(out, text, length * sizeof(wchar_t));
    memcpy(out + length, ending, (endingLength + 1) * sizeof(wchar_t));
    return out;
}

static DWORD writeAll(HANDLE out, const void* data, DWORD length) {
    DWORD written = 0;
    if (!WriteFile(out, data, length, &written, nullptr)) return GetLastError();
    return written == length ? ERROR_SUCCESS : ERROR_WRITE_FAULT;
}

static DWORD copyFileContents(const wchar_t* from, HANDLE out, uint64_t* total) {
    wchar_t* longer = pathFromParts(from, nullptr, 0, nullptr);
    if (!longer) return ERROR_NOT_ENOUGH_MEMORY;
    const HANDLE in = CreateFileW(longer, GENERIC_READ,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                  nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD error = in == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
    free(longer);
    if (error != ERROR_SUCCESS) return error;
    uint8_t* buffer = (uint8_t*)malloc(LOADER_STORE_CHUNK_BYTES);
    if (!buffer) error = ERROR_NOT_ENOUGH_MEMORY;
    while (error == ERROR_SUCCESS) {
        DWORD got = 0;
        if (!ReadFile(in, buffer, LOADER_STORE_CHUNK_BYTES, &got, nullptr)) {
            error = GetLastError();
            break;
        }
        if (!got) break;
        error = writeAll(out, buffer, got);
        *total += got;
    }
    free(buffer);
    CloseHandle(in);
    return error;
}

static const char* entryCannotBeRead(const PsarArchive* archive) {
    if (archive->version >> 16 != 1) return "it is a version 3 archive";
    if (!inPartOne() && strcmp(archive->compression, "oodl") == 0)
        return "its blocks are Oodle, which Part II has no DLL for";
    return nullptr;
}

static DWORD writeEntryTo(const PsarArchive* archive, uint32_t index, HANDLE out,
                          uint64_t* total, const char** failed) {
    *failed = entryCannotBeRead(archive);
    if (*failed) return ERROR_NOT_SUPPORTED;
    EntryWalk walk;
    beginEntryWalk(&walk, archive, index);
    DWORD error = ERROR_SUCCESS;
    const uint8_t* data = nullptr;
    uint32_t length = 0;
    while (error == ERROR_SUCCESS && nextEntryBlock(&walk, &data, &length)) {
        error = writeAll(out, data, length);
        *total += length;
    }
    if (walk.failed) {
        *failed = walk.failed;
        error = ERROR_INVALID_DATA;
    }
    endEntryWalk(&walk);
    return error;
}

static DWORD writeHitTo(const SourceHit* hit, HANDLE out, uint64_t* total, const char** failed) {
    if (hit->kind == LOADER_WINNER_LOOSE || hit->kind == LOADER_WINNER_DISK)
        return copyFileContents(hit->file, out, total);
    ArchiveReader reader;
    char reason[512];
    DWORD error = ERROR_SUCCESS;
    if (!openArchive(hit->file, &reader, reason, sizeof(reason))
        || !readPsarTable(&reader.archive, reason, sizeof(reason))) {
        *failed = "its table of contents could not be read";
        error = ERROR_INVALID_DATA;
    } else {
        uint32_t index = 0;
        if (!tableIndexOf(&reader.archive, hit->entry, &index)) {
            *failed = "it no longer holds the file";
            error = ERROR_FILE_NOT_FOUND;
        } else {
            error = writeEntryTo(&reader.archive, index, out, total, failed);
        }
    }
    closeArchive(&reader);
    return error;
}

static DWORD makeCopyFromHit(const SourceHit* hit, const wchar_t* copy, uint64_t* total,
                             const char** failed) {
    *total = 0;
    *failed = nullptr;
    wchar_t* temporary = wideWithEnding(copy, L".new");
    if (!temporary) return ERROR_NOT_ENOUGH_MEMORY;
    const HANDLE out = CreateFileW(temporary, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                   FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD error = ERROR_SUCCESS;
    if (out == INVALID_HANDLE_VALUE) {
        error = GetLastError();
    } else {
        error = writeHitTo(hit, out, total, failed);
        if (error == ERROR_SUCCESS && !FlushFileBuffers(out)) error = GetLastError();
        if (!CloseHandle(out) && error == ERROR_SUCCESS) error = GetLastError();
    }
    if (error == ERROR_SUCCESS && !MoveFileExW(temporary, copy, 0)) {
        error = GetLastError();
        if (error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS) error = ERROR_SUCCESS;
    }
    if (out != INVALID_HANDLE_VALUE) DeleteFileW(temporary);
    free(temporary);
    return error;
}

static CopyRecord* findCopyRecord(const char* gamePath) {
    for (int i = 0; i < global_copyRecordCount; ++i)
        if (sameLetters(global_copyRecords[i].gamePath, gamePath)) return &global_copyRecords[i];
    return nullptr;
}

static void freeCopyRecord(CopyRecord* record) {
    free(record->gamePath);
    free(record->originalFile);
    free(record->source);
    free(record->fromArchive);
    free(record->fromEntry);
    free(record->writtenBy);
    memset(record, 0, sizeof(*record));
}

static void removeCopyRecord(CopyRecord* record) {
    freeCopyRecord(record);
    const int at = (int)(record - global_copyRecords);
    if (at + 1 < global_copyRecordCount)
        memmove(record, record + 1, sizeof(CopyRecord) * (size_t)(global_copyRecordCount - at - 1));
    --global_copyRecordCount;
}

static CopyRecord* addCopyRecord(const char* gamePath) {
    if (global_copyRecordCount == global_copyRecordRoom) {
        const int room = global_copyRecordRoom ? global_copyRecordRoom * 2 : 64;
        CopyRecord* more = (CopyRecord*)realloc(global_copyRecords,
                                                sizeof(CopyRecord) * (size_t)room);
        if (!more) return nullptr;
        global_copyRecords = more;
        global_copyRecordRoom = room;
    }
    CopyRecord* record = &global_copyRecords[global_copyRecordCount];
    memset(record, 0, sizeof(*record));
    record->gamePath = _strdup(gamePath);
    if (!record->gamePath) return nullptr;
    ++global_copyRecordCount;
    return record;
}

static int textGrow(char** buffer, size_t* used, size_t* room, size_t more) {
    if (*used + more + 1 <= *room) return 1;
    size_t wanted = *room ? *room * 2 : 4096;
    while (wanted < *used + more + 1) wanted *= 2;
    char* grown = (char*)realloc(*buffer, wanted);
    if (!grown) return 0;
    *buffer = grown;
    *room = wanted;
    return 1;
}

static int textAdd(char** buffer, size_t* used, size_t* room, const char* text) {
    const size_t length = strlen(text);
    if (!textGrow(buffer, used, room, length)) return 0;
    memcpy(*buffer + *used, text, length + 1);
    *used += length;
    return 1;
}

static int addRecordKey(char** buffer, size_t* used, size_t* room, const char* key,
                        const char* value) {
    return textAdd(buffer, used, room, key) && textAdd(buffer, used, room, "=")
        && textAdd(buffer, used, room, value) && textAdd(buffer, used, room, "\r\n");
}

static int addRecordNumber(char** buffer, size_t* used, size_t* room, const char* key,
                           uint64_t value) {
    char text[32];
    formatInto(text, sizeof(text), "%llu", (unsigned long long)value);
    return addRecordKey(buffer, used, room, key, text);
}

static int addRecordTime(char** buffer, size_t* used, size_t* room, const char* key,
                         const FILETIME* value) {
    char text[64];
    fileTimeText(value, text, sizeof(text));
    return addRecordKey(buffer, used, room, key, text);
}

static void saveCopyRecords() {
    wchar_t path[MAX_PATH];
    if (_snwprintf_s(path, MAX_PATH, _TRUNCATE, L"%s\\%s", global_ownFolderWide,
                     recordFileNameWide) < 0)
        return;
    char* text = nullptr;
    size_t used = 0, room = 0;
    int ok = 1;
    for (int i = 0; ok && i < global_copyRecordCount; ++i) {
        const CopyRecord* record = &global_copyRecords[i];
        ok = textAdd(&text, &used, &room, "[") && textAdd(&text, &used, &room, record->gamePath)
          && textAdd(&text, &used, &room, "]\r\n");
        if (ok && record->originalFile) {
            ok = addRecordKey(&text, &used, &room, "originalFile", record->originalFile)
              && addRecordNumber(&text, &used, &room, "originalSize", record->originalSize)
              && addRecordTime(&text, &used, &room, "originalTime", &record->originalTime);
        }
        ok = ok && addRecordKey(&text, &used, &room, "source",
                                record->source ? record->source : sourceNewFile);
        if (ok && record->hasSourceFacts) {
            ok = addRecordNumber(&text, &used, &room, "sourceSize", record->sourceSize)
              && addRecordTime(&text, &used, &room, "sourceTime", &record->sourceTime);
        }
        if (ok && record->fromArchive)
            ok = addRecordKey(&text, &used, &room, "fromArchive", record->fromArchive);
        if (ok && record->fromEntry)
            ok = addRecordKey(&text, &used, &room, "fromEntry", record->fromEntry);
        if (ok && record->directWrite)
            ok = addRecordNumber(&text, &used, &room, "directWrite", 1);
        ok = ok && addRecordKey(&text, &used, &room, "writtenBy",
                                record->writtenBy ? record->writtenBy : "");
        ok = ok && textAdd(&text, &used, &room, "\r\n");
    }
    if (!ok) global_recordError = ERROR_NOT_ENOUGH_MEMORY;
    else {
        if (!global_copyRecordCount) {
            if (!DeleteFileW(path) && GetLastError() != ERROR_FILE_NOT_FOUND)
                global_recordError = GetLastError();
        } else {
            const DWORD error = writeFileThroughNew(path, text, used, MOVEFILE_REPLACE_EXISTING);
            if (error != ERROR_SUCCESS) global_recordError = error;
        }
    }
    free(text);
}

static int timeFromText(const char* text, FILETIME* out) {
    unsigned year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
    unsigned long long fraction = 0;
    char sign = 0;
    int offsetHours = 0, offsetMinutes = 0;
    if (sscanf_s(text, "%u-%u-%u %u:%u:%u.%7llu (UTC%c%d:%d)", &year, &month, &day, &hour,
                 &minute, &second, &fraction, &sign, 1, &offsetHours, &offsetMinutes) != 10)
        return 0;
    SYSTEMTIME parts;
    memset(&parts, 0, sizeof(parts));
    parts.wYear = (WORD)year;
    parts.wMonth = (WORD)month;
    parts.wDay = (WORD)day;
    parts.wHour = (WORD)hour;
    parts.wMinute = (WORD)minute;
    parts.wSecond = (WORD)second;
    FILETIME local;
    if (!SystemTimeToFileTime(&parts, &local)) return 0;
    ULARGE_INTEGER number;
    number.LowPart = local.dwLowDateTime;
    number.HighPart = local.dwHighDateTime;
    const long long minutes = (long long)offsetHours * 60 + offsetMinutes;
    number.QuadPart += fraction;
    if (sign == '-') number.QuadPart += (unsigned long long)minutes * 600000000ull;
    else number.QuadPart -= (unsigned long long)minutes * 600000000ull;
    out->dwLowDateTime = number.LowPart;
    out->dwHighDateTime = number.HighPart;
    return 1;
}

static char* spanCopy(const char* first, const char* last) {
    const size_t length = (size_t)(last - first);
    char* out = (char*)malloc(length + 1);
    if (!out) return nullptr;
    memcpy(out, first, length);
    out[length] = 0;
    return out;
}

static void readCopyRecords() {
    wchar_t path[MAX_PATH];
    if (_snwprintf_s(path, MAX_PATH, _TRUNCATE, L"%s\\%s", global_ownFolderWide,
                     recordFileNameWide) < 0)
        return;
    DWORD length = 0, error = ERROR_SUCCESS;
    char* text = readFileTextWide(path, &length, &error);
    if (!text) {
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) {
            char words[768];
            windowsErrorTextUtf8(error, words, sizeof(words));
            writeLog("ERROR SHARED EDITS %s could not be read, so no copy is checked "
                     "against the file it was made from (Windows error %lu: %s)",
                     recordFileName, error, words);
        }
        return;
    }
    const char* at = text;
    const char* end = text + length;
    int section = -1;
    IniLine line;
    while (nextIniLine(&at, end, &line)) {
        if (line.kind == iniLineSection) {
            char* name = spanCopy(line.nameFirst, line.nameLast);
            CopyRecord* record = name ? addCopyRecord(name) : nullptr;
            free(name);
            section = record ? (int)(record - global_copyRecords) : -1;
            continue;
        }
        if (line.kind != iniLineKey || section < 0) continue;
        CopyRecord* record = &global_copyRecords[section];
        char* key = spanCopy(line.nameFirst, line.nameLast);
        const char* valueFirst = line.equals + 1;
        char* value = spanCopy(valueFirst, line.contentEnd);
        if (!key || !value) {
            free(key);
            free(value);
            continue;
        }
        if (strcmp(key, "originalFile") == 0) {
            free(record->originalFile);
            record->originalFile = value;
            value = nullptr;
        } else if (strcmp(key, "originalSize") == 0) {
            record->originalSize = _strtoui64(value, nullptr, 10);
        } else if (strcmp(key, "originalTime") == 0) {
            timeFromText(value, &record->originalTime);
        } else if (strcmp(key, "source") == 0) {
            free(record->source);
            record->source = value;
            value = nullptr;
        } else if (strcmp(key, "sourceSize") == 0) {
            record->sourceSize = _strtoui64(value, nullptr, 10);
            record->hasSourceFacts = 1;
        } else if (strcmp(key, "sourceTime") == 0) {
            timeFromText(value, &record->sourceTime);
            record->hasSourceFacts = 1;
        } else if (strcmp(key, "fromArchive") == 0) {
            free(record->fromArchive);
            record->fromArchive = value;
            value = nullptr;
        } else if (strcmp(key, "fromEntry") == 0) {
            free(record->fromEntry);
            record->fromEntry = value;
            value = nullptr;
        } else if (strcmp(key, "directWrite") == 0) {
            record->directWrite = atoi(value);
        } else if (strcmp(key, "writtenBy") == 0) {
            free(record->writtenBy);
            record->writtenBy = value;
            value = nullptr;
        }
        free(key);
        free(value);
    }
    free(text);
}

static int writerIsListed(const char* list, const char* name) {
    if (!list) return 0;
    const size_t length = strlen(name);
    for (const char* at = list; *at;) {
        const char* comma = strchr(at, ',');
        const size_t here = comma ? (size_t)(comma - at) : strlen(at);
        if (here == length && _strnicmp(at, name, length) == 0) return 1;
        if (!comma) break;
        at = comma + 1;
    }
    return 0;
}

static int addWriterName(char** list, const char* name) {
    if (writerIsListed(*list, name)) return 0;
    if (!*list || !(*list)[0]) {
        char* first = _strdup(name);
        if (!first) return 0;
        free(*list);
        *list = first;
        return 1;
    }
    char* withComma = textWithPrefix(*list, ",");
    char* joined = withComma ? textWithPrefix(withComma, name) : nullptr;
    free(withComma);
    if (!joined) return 0;
    free(*list);
    *list = joined;
    return 1;
}

static void fillRecordSources(CopyRecord* record, const SourceSearch* search, int copied) {
    free(record->originalFile);
    record->originalFile = nullptr;
    record->originalSize = 0;
    memset(&record->originalTime, 0, sizeof(record->originalTime));
    if (search && search->vanilla.kind && search->vanilla.relative) {
        record->originalFile = _strdup(search->vanilla.relative);
        record->originalSize = search->vanilla.size;
        record->originalTime = search->vanilla.time;
    }
    free(record->source);
    record->source = nullptr;
    record->hasSourceFacts = 0;
    if (!copied || !search || !search->winner.kind) {
        record->source = _strdup(sourceNewFile);
    } else if (search->winner.kind == LOADER_WINNER_GAME_ARCHIVE
               || search->winner.kind == LOADER_WINNER_DISK) {
        record->source = _strdup(sourceTheGame);
    } else {
        record->source = _strdup(search->winner.name);
        record->sourceSize = search->winner.size;
        record->sourceTime = search->winner.time;
        record->hasSourceFacts = 1;
    }
}

static void noteCopyWriter(const char* gamePath, int folder, const SourceSearch* search,
                           int copied, int direct) {
    CopyRecord* record = findCopyRecord(gamePath);
    int changed = 0;
    if (!record) {
        record = addCopyRecord(gamePath);
        if (!record) {
            global_recordError = ERROR_NOT_ENOUGH_MEMORY;
            return;
        }
        fillRecordSources(record, search, copied);
        changed = 1;
    }
    if (folder >= 0)
        changed |= addWriterName(&record->writtenBy, global_redirectFolders[folder].nameText);
    if (direct && record->fromArchive && !record->directWrite) {
        record->directWrite = 1;
        changed = 1;
    }
    if (changed) saveCopyRecords();
}

static void deleteLeftoverNewFiles(const wchar_t* folder) {
    wchar_t* pattern = pathFromParts(folder, L"*", 0, nullptr);
    if (!pattern) return;
    WIN32_FIND_DATAW entry;
    const HANDLE search = FindFirstFileExW(pattern, FindExInfoBasic, &entry,
                                           FindExSearchNameMatch, nullptr, 0);
    free(pattern);
    if (search == INVALID_HANDLE_VALUE) return;
    do {
        if (wcscmp(entry.cFileName, L".") == 0 || wcscmp(entry.cFileName, L"..") == 0) continue;
        wchar_t* path = pathFromParts(folder, entry.cFileName, 0, nullptr);
        if (!path) continue;
        if (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (!(entry.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                deleteLeftoverNewFiles(path);
        } else {
            const size_t length = wcslen(entry.cFileName);
            if (length > 4 && wideNamesMatch(entry.cFileName + length - 4, L".new"))
                DeleteFileW(path);
        }
        free(path);
    } while (FindNextFileW(search, &entry));
    FindClose(search);
}

static void noteSetAside(const char* name) {
    if (!textAdd(&global_setAsideText, &global_setAsideUsed, &global_setAsideRoom, name)
        || !textAdd(&global_setAsideText, &global_setAsideUsed, &global_setAsideRoom, "\n"))
        return;
    ++global_setAsideCount;
}

static int moveAside(const wchar_t* from, const wchar_t* relative) {
    wchar_t root[MAX_PATH];
    if (_snwprintf_s(root, MAX_PATH, _TRUNCATE, L"%s\\%s", global_ownFolderWide, setAsideName) < 0)
        return 0;
    wchar_t disabled[MAX_PATH];
    if (_snwprintf_s(disabled, MAX_PATH, _TRUNCATE, L"%s\\disabled", global_ownFolderWide) < 0)
        return 0;
    CreateDirectoryW(disabled, nullptr);
    CreateDirectoryW(root, nullptr);
    makeFoldersFor(root, relative, nullptr);
    wchar_t* to = pathFromParts(root, relative, 0, nullptr);
    if (!to) return 0;
    const int moved = MoveFileExW(from, to, MOVEFILE_REPLACE_EXISTING);
    const DWORD error = GetLastError();
    free(to);
    SetLastError(error);
    return moved;
}

static const char* whyCopyIsStale(const CopyRecord* record, char* words, size_t room) {
    if (record->originalFile) {
        wchar_t* relative = wideOfUtf8(record->originalFile);
        if (relative) {
            slashesToBack(relative);
            wchar_t* path = pathFromParts(global_gameFolderWide, relative, 0, nullptr);
            free(relative);
            uint64_t size = 0;
            FILETIME time;
            memset(&time, 0, sizeof(time));
            const int present = path && fileFactsOf(path, &size, &time);
            free(path);
            if (!present || size != record->originalSize
                || CompareFileTime(&time, &record->originalTime) != 0)
                return "the game's file changed";
        }
    }
    if (!record->source || strcmp(record->source, sourceTheGame) == 0
        || strcmp(record->source, sourceNewFile) == 0)
        return nullptr;
    const char* source = record->source;
    int anyPresent = 0;
    for (int i = 0; i < global_sourceLineCount; ++i) {
        const SourceLine* line = &global_sourceLines[i];
        if (!sameFileName(line->name, source)) continue;
        wchar_t* file = nullptr;
        if (line->isFolder) {
            const char* rest = record->gamePath + strlen("build/pc/main/");
            wchar_t* wideRest = wideOfUtf8(rest);
            if (wideRest) {
                slashesToBack(wideRest);
                file = pathFromParts(line->path, wideRest, 0, nullptr);
                free(wideRest);
            }
        } else {
            file = _wcsdup(line->path);
        }
        uint64_t size = 0;
        FILETIME time;
        memset(&time, 0, sizeof(time));
        const int present = file && fileFactsOf(file, &size, &time);
        free(file);
        if (!present) continue;
        anyPresent = 1;
        if (!record->hasSourceFacts || (size == record->sourceSize
                                        && CompareFileTime(&time, &record->sourceTime) == 0))
            return nullptr;
    }
    formatInto(words, room, anyPresent ? "%s changed" : "%s was removed", source);
    return words;
}

static void checkCopiesAgainstOriginals() {
    int changed = 0;
    for (int i = global_copyRecordCount - 1; i >= 0; --i) {
        CopyRecord* record = &global_copyRecords[i];
        wchar_t* relative = wideOfUtf8(record->gamePath);
        if (!relative) continue;
        slashesToBack(relative);
        wchar_t* copy = pathFromParts(global_sharedEditsFolder, relative, 0, nullptr);
        if (!copy || !fileFactsOf(copy, nullptr, nullptr)) {
            free(copy);
            free(relative);
            removeCopyRecord(record);
            changed = 1;
            continue;
        }
        char words[MAX_PATH * 3 + 32];
        const char* why = whyCopyIsStale(record, words, sizeof(words));
        if (why) {
            char shown[MAX_PATH * 3];
            formatInto(shown, sizeof(shown), "%s", record->gamePath);
            if (moveAside(copy, relative)) {
                writeLog(LOADER_TAG_SHARED_EDITS "the copy of %s is set aside and no longer "
                         "used: %s", shown, why);
                noteSetAside(shown);
                removeCopyRecord(record);
                changed = 1;
            } else {
                const DWORD error = GetLastError();
                char text[768];
                windowsErrorTextUtf8(error, text, sizeof(text));
                writeLog("ERROR SHARED EDITS the copy of %s should be set aside (%s) but "
                         "could not be moved (Windows error %lu: %s)", shown, why, error, text);
            }
        }
        free(copy);
        free(relative);
    }
    if (changed) saveCopyRecords();
}

static void showSetAsideBox() {
    if (!global_setAsideCount) return;
    char folderText[MAX_PATH * 3];
    wchar_t root[MAX_PATH];
    root[0] = 0;
    _snwprintf_s(root, MAX_PATH, _TRUNCATE, L"%s\\%s", global_ownFolderWide, setAsideName);
    wideToUtf8(root, folderText, sizeof(folderText));
    char* text = nullptr;
    size_t used = 0, room = 0;
    int ok = textAdd(&text, &used, &room, "The loader set aside these Shared Edits copies, "
                     "which are no longer used, because the file they were made from "
                     "changed or was removed:\n\n")
          && textAdd(&text, &used, &room, global_setAsideText)
          && textAdd(&text, &used, &room, "\nThey were moved to ")
          && textAdd(&text, &used, &room, folderText)
          && textAdd(&text, &used, &room, ". The mods that wrote them may write them again.");
    wchar_t* wide = ok ? wideOfUtf8(text) : nullptr;
    if (wide)
        MessageBoxW(nullptr, wide, L"Endure and Survive: Universal Mod Loader",
                    MB_OK | MB_ICONINFORMATION);
    else
        writeLog(LOADER_TAG_SHARED_EDITS "the message naming the set-aside copies was not "
                 "shown: no memory was left");
    free(wide);
    free(text);
}

static int storeIsEmpty(const ArchiveStore* store) {
    return !store->extentCount && store->logicalSize == store->vanillaSize
        && store->baseSize == store->vanillaSize;
}

static ArchiveStore* findStoreByPath(const wchar_t* archivePath) {
    AcquireSRWLockShared(&global_storeListLock);
    ArchiveStore* store = global_stores;
    while (store && !wideNamesMatch(store->archivePath, archivePath)) store = store->next;
    ReleaseSRWLockShared(&global_storeListLock);
    return store;
}

static int storeOpenVanilla(ArchiveStore* store) {
    store->vanilla = CreateFileW(store->archivePath, GENERIC_READ,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                 nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    return store->vanilla != INVALID_HANDLE_VALUE;
}

static void addStoreToList(ArchiveStore* store) {
    AcquireSRWLockExclusive(&global_storeListLock);
    store->next = global_stores;
    global_stores = store;
    ReleaseSRWLockExclusive(&global_storeListLock);
}

static const char* mountFolderOf(const char* archiveText) {
    for (int i = 0; i < global_gameArchiveCount; ++i)
        if (sameLetters(global_gameArchives[i].relative, archiveText))
            return global_gameArchives[i].mount;
    return "";
}

static ArchiveStore* newStore(const wchar_t* archivePath, const char* archiveText,
                              const wchar_t* storePath) {
    ArchiveStore* store = (ArchiveStore*)calloc(1, sizeof(ArchiveStore));
    if (!store) return nullptr;
    store->archivePath = _wcsdup(archivePath);
    store->storePath = _wcsdup(storePath);
    store->archiveText = _strdup(archiveText);
    const char* slash = strrchr(archiveText, '/');
    store->archiveName = _strdup(slash ? slash + 1 : archiveText);
    store->mount = _strdup(mountFolderOf(archiveText));
    store->vanilla = INVALID_HANDLE_VALUE;
    store->saved = INVALID_HANDLE_VALUE;
    if (!store->archivePath || !store->storePath || !store->archiveText
        || !store->archiveName || !store->mount) {
        free(store->archivePath);
        free(store->storePath);
        free(store->archiveText);
        free(store->archiveName);
        free(store->mount);
        free(store);
        return nullptr;
    }
    InitializeCriticalSection(&store->lock);
    return store;
}

static ArchiveStore* storeForArchive(const wchar_t* relative) {
    wchar_t* archivePath = pathFromParts(global_gameFolderWide, relative, 0, nullptr);
    if (!archivePath) return nullptr;
    ArchiveStore* store = findStoreByPath(archivePath);
    if (store) {
        free(archivePath);
        return store;
    }
    enterCopyLock();
    store = findStoreByPath(archivePath);
    if (!store) {
        const wchar_t* slash = wcsrchr(relative, L'\\');
        const wchar_t* name = slash ? slash + 1 : relative;
        wchar_t stem[MAX_PATH];
        wcscpy_s(stem, MAX_PATH, name);
        const size_t length = wcslen(stem);
        if (length > 6) stem[length - 6] = 0;
        wchar_t storePath[MAX_PATH];
        char* archiveText = utf8Copy(relative);
        if (archiveText
            && _snwprintf_s(storePath, MAX_PATH, _TRUNCATE, L"%s\\%s%s", global_ownFolderWide,
                            stem, storeNameEnd) >= 0) {
            slashesToForward(archiveText);
            store = newStore(archivePath, archiveText, storePath);
            if (store) {
                WIN32_FILE_ATTRIBUTE_DATA facts;
                if (storeOpenVanilla(store)
                    && GetFileAttributesExW(store->archivePath, GetFileExInfoStandard, &facts)) {
                    store->vanillaSize = ((uint64_t)facts.nFileSizeHigh << 32)
                                       | facts.nFileSizeLow;
                    store->vanillaTime = facts.ftLastWriteTime;
                    store->logicalSize = store->vanillaSize;
                    store->baseSize = store->vanillaSize;
                    addStoreToList(store);
                } else {
                    store = nullptr;
                }
            }
        }
        free(archiveText);
    }
    leaveCopyLock();
    free(archivePath);
    return store;
}

static int storeReadBase(ArchiveStore* store, uint64_t at, uint8_t* out, uint32_t length) {
    uint64_t visible = store->baseSize;
    uint32_t fromVanilla = 0;
    if (at < visible) {
        const uint64_t left = visible - at;
        fromVanilla = left < length ? (uint32_t)left : length;
        OVERLAPPED where;
        memset(&where, 0, sizeof(where));
        where.Offset = (DWORD)at;
        where.OffsetHigh = (DWORD)(at >> 32);
        DWORD got = 0;
        if (!ReadFile(store->vanilla, out, fromVanilla, &got, &where) || got != fromVanilla)
            return 0;
    }
    if (fromVanilla < length) memset(out + fromVanilla, 0, length - fromVanilla);
    return 1;
}

static uint32_t storeFirstExtentEndingAfter(const ArchiveStore* store, uint64_t at) {
    uint32_t low = 0, high = store->extentCount;
    while (low < high) {
        const uint32_t middle = low + (high - low) / 2;
        const StoreExtent* extent = &store->extents[middle];
        if (extent->start + extent->length <= at) low = middle + 1;
        else high = middle;
    }
    return low;
}

static int storeReadLocked(ArchiveStore* store, uint64_t at, uint8_t* out, uint32_t length) {
    if (!storeReadBase(store, at, out, length)) return 0;
    const uint64_t last = at + length;
    for (uint32_t i = storeFirstExtentEndingAfter(store, at); i < store->extentCount; ++i) {
        const StoreExtent* extent = &store->extents[i];
        if (extent->start >= last) break;
        const uint64_t first = extent->start > at ? extent->start : at;
        const uint64_t extentEnd = extent->start + extent->length;
        const uint64_t end = extentEnd < last ? extentEnd : last;
        const uint32_t take = (uint32_t)(end - first);
        const uint64_t inExtent = first - extent->start;
        uint8_t* into = out + (size_t)(first - at);
        if (extent->inMemory) {
            memcpy(into, store->memory + (size_t)(extent->where + inExtent), take);
        } else {
            const uint64_t place = extent->where + inExtent;
            OVERLAPPED where;
            memset(&where, 0, sizeof(where));
            where.Offset = (DWORD)place;
            where.OffsetHigh = (DWORD)(place >> 32);
            DWORD got = 0;
            if (!ReadFile(store->saved, into, take, &got, &where) || got != take) return 0;
        }
    }
    return 1;
}

static int storeReadBytes(ArchiveStore* store, uint64_t at, void* out, uint32_t length) {
    EnterCriticalSection(&store->lock);
    const int ok = storeReadLocked(store, at, (uint8_t*)out, length);
    LeaveCriticalSection(&store->lock);
    return ok;
}

static int storeAddRange(ArchiveStore* store, uint64_t first, uint64_t last) {
    uint32_t i = 0;
    while (i < store->rangeCount && store->ranges[i].last < first) ++i;
    uint32_t k = i;
    while (k < store->rangeCount && store->ranges[k].first <= last) {
        if (store->ranges[k].first < first) first = store->ranges[k].first;
        if (store->ranges[k].last > last) last = store->ranges[k].last;
        ++k;
    }
    if (k == i) {
        if (store->rangeCount == store->rangeRoom) {
            const uint32_t room = store->rangeRoom ? store->rangeRoom * 2 : 16;
            StoreRange* more = (StoreRange*)realloc(store->ranges, sizeof(StoreRange) * room);
            if (!more) return 0;
            store->ranges = more;
            store->rangeRoom = room;
        }
        memmove(store->ranges + i + 1, store->ranges + i,
                sizeof(StoreRange) * (store->rangeCount - i));
        ++store->rangeCount;
    } else if (k > i + 1) {
        memmove(store->ranges + i + 1, store->ranges + k,
                sizeof(StoreRange) * (store->rangeCount - k));
        store->rangeCount -= k - i - 1;
    }
    store->ranges[i].first = first;
    store->ranges[i].last = last;
    return 1;
}

static int storeExtentRoom(ArchiveStore* store) {
    if (store->extentCount < store->extentRoom) return 1;
    const uint32_t room = store->extentRoom ? store->extentRoom * 2 : 16;
    StoreExtent* more = (StoreExtent*)realloc(store->extents, sizeof(StoreExtent) * room);
    if (!more) return 0;
    store->extents = more;
    store->extentRoom = room;
    return 1;
}

static int storeClearRange(ArchiveStore* store, uint64_t first, uint64_t last) {
    uint32_t i = storeFirstExtentEndingAfter(store, first);
    while (i < store->extentCount) {
        StoreExtent* extent = &store->extents[i];
        if (extent->start >= last) break;
        const uint64_t extentEnd = extent->start + extent->length;
        if (extent->start < first && extentEnd > last) {
            if (!storeExtentRoom(store)) return 0;
            extent = &store->extents[i];
            memmove(extent + 2, extent + 1, sizeof(StoreExtent) * (store->extentCount - i - 1));
            ++store->extentCount;
            StoreExtent* second = extent + 1;
            *second = *extent;
            second->start = last;
            second->length = extentEnd - last;
            second->where = extent->where + (last - extent->start);
            extent->length = first - extent->start;
            return 1;
        }
        if (extent->start < first) {
            extent->length = first - extent->start;
            ++i;
            continue;
        }
        if (extentEnd > last) {
            const uint64_t cut = last - extent->start;
            extent->start = last;
            extent->length -= cut;
            extent->where += cut;
            break;
        }
        memmove(extent, extent + 1, sizeof(StoreExtent) * (store->extentCount - i - 1));
        --store->extentCount;
    }
    return 1;
}

static int storeAddBytes(ArchiveStore* store, uint64_t at, const uint8_t* data, uint32_t length) {
    if (!storeClearRange(store, at, at + length)) return 0;
    if (store->memoryUsed + length > store->memoryRoom) {
        uint32_t room = store->memoryRoom ? store->memoryRoom : 64u * 1024u;
        while (room < store->memoryUsed + length) room *= 2;
        if (room > LOADER_STORE_MEMORY_MOST) room = LOADER_STORE_MEMORY_MOST;
        uint8_t* more = (uint8_t*)realloc(store->memory, room);
        if (!more) return 0;
        store->memory = more;
        store->memoryRoom = room;
    }
    memcpy(store->memory + store->memoryUsed, data, length);
    uint32_t i = storeFirstExtentEndingAfter(store, at);
    if (i > 0) {
        StoreExtent* previous = &store->extents[i - 1];
        if (previous->inMemory && previous->start + previous->length == at
            && previous->where + previous->length == store->memoryUsed) {
            previous->length += length;
            store->memoryUsed += length;
            return 1;
        }
    }
    if (!storeExtentRoom(store)) return 0;
    memmove(store->extents + i + 1, store->extents + i,
            sizeof(StoreExtent) * (store->extentCount - i));
    store->extents[i].start = at;
    store->extents[i].length = length;
    store->extents[i].where = store->memoryUsed;
    store->extents[i].inMemory = 1;
    ++store->extentCount;
    store->memoryUsed += length;
    return 1;
}

static DWORD saveStore(ArchiveStore* store);

static DWORD storeWriteBytes(ArchiveStore* store, uint64_t at, const uint8_t* data, uint32_t length) {
    if (!length) return ERROR_SUCCESS;
    if (at + length < at) return ERROR_INVALID_PARAMETER;
    if (!storeAddRange(store, at, at + length)) return ERROR_NOT_ENOUGH_MEMORY;
    uint8_t* base = (uint8_t*)malloc(LOADER_STORE_CHUNK_BYTES);
    if (!base) return ERROR_NOT_ENOUGH_MEMORY;
    DWORD error = ERROR_SUCCESS;
    uint32_t done = 0;
    while (error == ERROR_SUCCESS && done < length) {
        const uint32_t left = length - done;
        const uint32_t take = left < LOADER_STORE_CHUNK_BYTES ? left : LOADER_STORE_CHUNK_BYTES;
        if (store->memoryUsed + take > LOADER_STORE_MEMORY_MOST) {
            store->dirty = 1;
            error = saveStore(store);
            if (error != ERROR_SUCCESS) break;
        }
        if (!storeReadBase(store, at + done, base, take)) {
            error = GetLastError();
            if (error == ERROR_SUCCESS) error = ERROR_READ_FAULT;
            break;
        }
        uint32_t i = 0;
        while (i < take) {
            const int differs = data[done + i] != base[i];
            uint32_t run = i + 1;
            while (run < take && (data[done + run] != base[run]) == differs) ++run;
            const uint64_t runAt = at + done + i;
            const int ok = differs
                ? storeAddBytes(store, runAt, data + done + i, run - i)
                : storeClearRange(store, runAt, runAt + (run - i));
            if (!ok) {
                error = ERROR_NOT_ENOUGH_MEMORY;
                break;
            }
            i = run;
        }
        done += take;
    }
    free(base);
    if (error == ERROR_SUCCESS) {
        if (at + length > store->logicalSize) store->logicalSize = at + length;
        store->dirty = 1;
        store->changedSinceRun = 1;
    }
    return error;
}

static int storeSetLogicalSize(ArchiveStore* store, uint64_t size) {
    if (size < store->baseSize) store->baseSize = size;
    if (size < store->logicalSize && !storeClearRange(store, size, store->logicalSize)) return 0;
    store->logicalSize = size;
    store->dirty = 1;
    store->changedSinceRun = 1;
    return 1;
}

static DWORD storeCopyExtents(ArchiveStore* store, HANDLE out) {
    uint8_t* buffer = (uint8_t*)malloc(LOADER_STORE_CHUNK_BYTES);
    if (!buffer) return ERROR_NOT_ENOUGH_MEMORY;
    DWORD error = ERROR_SUCCESS;
    for (uint32_t i = 0; error == ERROR_SUCCESS && i < store->extentCount; ++i) {
        const StoreExtent* extent = &store->extents[i];
        uint64_t done = 0;
        while (error == ERROR_SUCCESS && done < extent->length) {
            const uint64_t left = extent->length - done;
            const uint32_t take = left < LOADER_STORE_CHUNK_BYTES ? (uint32_t)left
                                                                  : LOADER_STORE_CHUNK_BYTES;
            if (extent->inMemory) {
                error = writeAll(out, store->memory + (size_t)(extent->where + done), take);
            } else {
                const uint64_t place = extent->where + done;
                OVERLAPPED where;
                memset(&where, 0, sizeof(where));
                where.Offset = (DWORD)place;
                where.OffsetHigh = (DWORD)(place >> 32);
                DWORD got = 0;
                if (!ReadFile(store->saved, buffer, take, &got, &where) || got != take)
                    error = GetLastError() ? GetLastError() : ERROR_READ_FAULT;
                else
                    error = writeAll(out, buffer, take);
            }
            done += take;
        }
    }
    free(buffer);
    return error;
}

static uint64_t timeNumberOf(const FILETIME* time) {
    return ((uint64_t)time->dwHighDateTime << 32) | time->dwLowDateTime;
}

static void timeFromNumber(uint64_t number, FILETIME* time) {
    time->dwLowDateTime = (DWORD)number;
    time->dwHighDateTime = (DWORD)(number >> 32);
}

static DWORD writeAllInPieces(HANDLE out, const void* data, uint64_t length) {
    const uint8_t* at = (const uint8_t*)data;
    DWORD error = ERROR_SUCCESS;
    while (error == ERROR_SUCCESS && length) {
        const DWORD take = length < archiveReadMostBytes ? (DWORD)length : archiveReadMostBytes;
        error = writeAll(out, at, take);
        at += take;
        length -= take;
    }
    return error;
}

static DWORD saveStore(ArchiveStore* store) {
    if (!store->dirty) return ERROR_SUCCESS;
    if (storeIsEmpty(store)) {
        if (store->saved != INVALID_HANDLE_VALUE) {
            CloseHandle(store->saved);
            store->saved = INVALID_HANDLE_VALUE;
        }
        if (!DeleteFileW(store->storePath) && GetLastError() != ERROR_FILE_NOT_FOUND)
            return GetLastError();
        store->rangeCount = 0;
        store->memoryUsed = 0;
        store->dirty = 0;
        return ERROR_SUCCESS;
    }
    StoreHeader header;
    memset(&header, 0, sizeof(header));
    memcpy(header.magic, storeMagic, sizeof(header.magic));
    header.format = storeFormat;
    header.archiveLength = (uint32_t)strlen(store->archiveText);
    header.writersLength = store->writers ? (uint32_t)strlen(store->writers) : 0;
    header.rangeCount = store->rangeCount;
    header.extentCount = store->extentCount;
    header.vanillaSize = store->vanillaSize;
    header.vanillaTime = timeNumberOf(&store->vanillaTime);
    header.logicalSize = store->logicalSize;
    header.baseSize = store->baseSize;
    wchar_t* temporary = wideWithEnding(store->storePath, L".new");
    if (!temporary) return ERROR_NOT_ENOUGH_MEMORY;
    const HANDLE out = CreateFileW(temporary, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                   FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out == INVALID_HANDLE_VALUE) {
        const DWORD failed = GetLastError();
        free(temporary);
        return failed;
    }
    DWORD error = writeAll(out, &header, sizeof(header));
    if (error == ERROR_SUCCESS) error = writeAll(out, store->archiveText, header.archiveLength);
    if (error == ERROR_SUCCESS && header.writersLength)
        error = writeAll(out, store->writers, header.writersLength);
    if (error == ERROR_SUCCESS && store->rangeCount)
        error = writeAllInPieces(out, store->ranges, sizeof(StoreRange) * (uint64_t)store->rangeCount);
    for (uint32_t i = 0; error == ERROR_SUCCESS && i < store->extentCount; ++i) {
        uint64_t pair[2] = { store->extents[i].start, store->extents[i].length };
        error = writeAll(out, pair, sizeof(pair));
    }
    if (error == ERROR_SUCCESS) error = storeCopyExtents(store, out);
    if (error == ERROR_SUCCESS && !FlushFileBuffers(out)) error = GetLastError();
    if (!CloseHandle(out) && error == ERROR_SUCCESS) error = GetLastError();
    if (error == ERROR_SUCCESS) {
        const uint64_t dataAt = sizeof(header) + header.archiveLength + header.writersLength
                              + sizeof(StoreRange) * (uint64_t)store->rangeCount
                              + 16ull * store->extentCount;
        if (store->saved != INVALID_HANDLE_VALUE) {
            CloseHandle(store->saved);
            store->saved = INVALID_HANDLE_VALUE;
        }
        if (!MoveFileExW(temporary, store->storePath, MOVEFILE_REPLACE_EXISTING))
            error = GetLastError();
        store->saved = CreateFileW(store->storePath, GENERIC_READ,
                                   FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                   FILE_ATTRIBUTE_NORMAL, nullptr);
        if (error == ERROR_SUCCESS) {
            uint64_t place = dataAt;
            for (uint32_t i = 0; i < store->extentCount; ++i) {
                store->extents[i].where = place;
                store->extents[i].inMemory = 0;
                place += store->extents[i].length;
            }
            store->memoryUsed = 0;
            store->savedDataAt = dataAt;
            store->dirty = 0;
        }
    }
    if (error != ERROR_SUCCESS) DeleteFileW(temporary);
    free(temporary);
    return error;
}

static int readInPieces(HANDLE file, void* into, uint64_t length) {
    uint8_t* at = (uint8_t*)into;
    while (length) {
        const DWORD want = length < archiveReadMostBytes ? (DWORD)length : archiveReadMostBytes;
        DWORD got = 0;
        if (!ReadFile(file, at, want, &got, nullptr) || got != want) return 0;
        at += want;
        length -= want;
    }
    return 1;
}

static int readStoreExtents(HANDLE file, StoreExtent* extents, uint32_t count) {
    uint64_t* pairs = (uint64_t*)malloc(LOADER_STORE_CHUNK_BYTES);
    if (!pairs) return 0;
    const uint32_t most = LOADER_STORE_CHUNK_BYTES / 16;
    int ok = 1;
    for (uint32_t done = 0; ok && done < count;) {
        const uint32_t take = count - done < most ? count - done : most;
        ok = readInPieces(file, pairs, 16ull * take);
        for (uint32_t i = 0; ok && i < take; ++i) {
            extents[done + i].start = pairs[(size_t)i * 2];
            extents[done + i].length = pairs[(size_t)i * 2 + 1];
        }
        done += take;
    }
    free(pairs);
    return ok;
}

static int loadStoreFile(const wchar_t* storePath, ArchiveStore** out, char* problem, size_t room) {
    *out = nullptr;
    const HANDLE file = CreateFileW(storePath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        char text[768];
        windowsErrorTextUtf8(error, text, sizeof(text));
        formatInto(problem, room, "it could not be opened (Windows error %lu: %s)", error, text);
        return 0;
    }
    StoreHeader header = {};
    DWORD got = 0;
    char* archiveText = nullptr;
    char* writers = nullptr;
    StoreRange* ranges = nullptr;
    StoreExtent* extents = nullptr;
    LARGE_INTEGER fileSize = {};
    int ok = GetFileSizeEx(file, &fileSize)
          && ReadFile(file, &header, sizeof(header), &got, nullptr) && got == sizeof(header)
          && memcmp(header.magic, storeMagic, sizeof(header.magic)) == 0
          && header.format == storeFormat && header.archiveLength
          && header.archiveLength < MAX_PATH * 3;
    if (ok) {
        const uint64_t listsEnd = sizeof(header) + (uint64_t)header.archiveLength
                                + header.writersLength
                                + sizeof(StoreRange) * (uint64_t)header.rangeCount
                                + 16ull * header.extentCount;
        ok = listsEnd <= (uint64_t)fileSize.QuadPart;
    }
    if (ok) {
        archiveText = (char*)calloc(1, (size_t)header.archiveLength + 1);
        writers = (char*)calloc(1, (size_t)header.writersLength + 1);
        ranges = (StoreRange*)malloc(sizeof(StoreRange) * ((size_t)header.rangeCount + 1));
        extents = (StoreExtent*)malloc(sizeof(StoreExtent) * ((size_t)header.extentCount + 1));
        if (!archiveText || !writers || !ranges || !extents) {
            CloseHandle(file);
            free(archiveText);
            free(writers);
            free(ranges);
            free(extents);
            formatInto(problem, room, "no memory was left to read it");
            return 0;
        }
        ok = readInPieces(file, archiveText, header.archiveLength)
          && readInPieces(file, writers, header.writersLength)
          && readInPieces(file, ranges, sizeof(StoreRange) * (uint64_t)header.rangeCount)
          && readStoreExtents(file, extents, header.extentCount);
    }
    if (!ok) {
        CloseHandle(file);
        free(archiveText);
        free(writers);
        free(ranges);
        free(extents);
        formatInto(problem, room, "it is damaged");
        return 0;
    }
    wchar_t* wideRelative = wideOfUtf8(archiveText);
    wchar_t* archivePath = nullptr;
    if (wideRelative) {
        slashesToBack(wideRelative);
        archivePath = pathFromParts(global_gameFolderWide, wideRelative, 0, nullptr);
    }
    free(wideRelative);
    ArchiveStore* store = archivePath ? newStore(archivePath, archiveText, storePath) : nullptr;
    free(archivePath);
    free(archiveText);
    if (!store) {
        CloseHandle(file);
        free(writers);
        free(ranges);
        free(extents);
        formatInto(problem, room, "no memory was left to read it");
        return 0;
    }
    store->writers = writers;
    store->ranges = ranges;
    store->rangeCount = header.rangeCount;
    store->rangeRoom = header.rangeCount + 1;
    store->vanillaSize = header.vanillaSize;
    timeFromNumber(header.vanillaTime, &store->vanillaTime);
    store->logicalSize = header.logicalSize;
    store->baseSize = header.baseSize;
    store->extents = extents;
    store->extentRoom = header.extentCount + 1;
    store->extentCount = header.extentCount;
    uint64_t place = sizeof(header) + header.archiveLength + header.writersLength
                   + sizeof(StoreRange) * (uint64_t)header.rangeCount
                   + 16ull * header.extentCount;
    store->savedDataAt = place;
    for (uint32_t i = 0; i < header.extentCount; ++i) {
        store->extents[i].where = place;
        store->extents[i].inMemory = 0;
        place += store->extents[i].length;
    }
    store->saved = file;
    *out = store;
    return 1;
}

static void deleteLeftoverStoreFiles() {
    wchar_t pattern[MAX_PATH];
    if (_snwprintf_s(pattern, MAX_PATH, _TRUNCATE, L"%s\\*%s.new", global_ownFolderWide,
                     storeNameEnd) < 0)
        return;
    WIN32_FIND_DATAW entry;
    const HANDLE search = FindFirstFileExW(pattern, FindExInfoBasic, &entry,
                                           FindExSearchNameMatch, nullptr, 0);
    if (search == INVALID_HANDLE_VALUE) return;
    do {
        wchar_t path[MAX_PATH];
        if (_snwprintf_s(path, MAX_PATH, _TRUNCATE, L"%s\\%s", global_ownFolderWide,
                         entry.cFileName) >= 0)
            DeleteFileW(path);
    } while (FindNextFileW(search, &entry));
    FindClose(search);
}

static void loadChangeStores() {
    deleteLeftoverStoreFiles();
    wchar_t pattern[MAX_PATH];
    if (_snwprintf_s(pattern, MAX_PATH, _TRUNCATE, L"%s\\*%s", global_ownFolderWide,
                     storeNameEnd) < 0)
        return;
    WIN32_FIND_DATAW entry;
    const HANDLE search = FindFirstFileExW(pattern, FindExInfoBasic, &entry,
                                           FindExSearchNameMatch, nullptr, 0);
    if (search == INVALID_HANDLE_VALUE) return;
    do {
        wchar_t path[MAX_PATH];
        if (_snwprintf_s(path, MAX_PATH, _TRUNCATE, L"%s\\%s", global_ownFolderWide,
                         entry.cFileName) < 0)
            continue;
        ArchiveStore* store = nullptr;
        char problem[1024];
        char nameText[MAX_PATH * 3];
        wideToUtf8(entry.cFileName, nameText, sizeof(nameText));
        if (!loadStoreFile(path, &store, problem, sizeof(problem))) {
            writeLog("ERROR SHARED EDITS the change store %s is not used: %s", nameText, problem);
            continue;
        }
        uint64_t size = 0;
        FILETIME time;
        memset(&time, 0, sizeof(time));
        const int present = fileFactsOf(store->archivePath, &size, &time);
        if (!present || size != store->vanillaSize
            || CompareFileTime(&time, &store->vanillaTime) != 0) {
            if (store->saved != INVALID_HANDLE_VALUE) {
                CloseHandle(store->saved);
                store->saved = INVALID_HANDLE_VALUE;
            }
            char* afterGame = _strdup(store->archiveText);
            wchar_t* relative = afterGame ? wideOfUtf8(afterGame) : nullptr;
            free(afterGame);
            if (relative) {
                slashesToBack(relative);
                wchar_t* slash = wcsrchr(relative, L'\\');
                wchar_t folder[MAX_PATH];
                folder[0] = 0;
                if (slash) {
                    *slash = 0;
                    _snwprintf_s(folder, MAX_PATH, _TRUNCATE, L"%s\\%s", relative, entry.cFileName);
                } else {
                    wcscpy_s(folder, MAX_PATH, entry.cFileName);
                }
                if (moveAside(path, folder)) {
                    writeLog(LOADER_TAG_SHARED_EDITS "the change store %s is set aside and no "
                             "longer used: the game's file changed", nameText);
                    noteSetAside(nameText);
                } else {
                    const DWORD error = GetLastError();
                    char text[768];
                    windowsErrorTextUtf8(error, text, sizeof(text));
                    writeLog("ERROR SHARED EDITS the change store %s should be set aside but "
                             "could not be moved (Windows error %lu: %s)", nameText, error, text);
                }
                free(relative);
            }
            continue;
        }
        if (!storeOpenVanilla(store)) {
            const DWORD error = GetLastError();
            char text[768];
            windowsErrorTextUtf8(error, text, sizeof(text));
            writeLog("ERROR SHARED EDITS the change store %s is not used: its game archive "
                     "could not be opened (Windows error %lu: %s)", nameText, error, text);
            continue;
        }
        addStoreToList(store);
    } while (FindNextFileW(search, &entry));
    FindClose(search);
}

static INIT_ONCE global_sourceListsOnce = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK prepareSourceLists(PINIT_ONCE, PVOID, PVOID*) {
    if (_snwprintf_s(global_sharedEditsFolder, MAX_PATH, _TRUNCATE, L"%s\\%s\\Shared Edits",
                     global_modsFolderWide, looseFilesName) < 0)
        global_sharedEditsFolder[0] = 0;
    if (_snwprintf_s(global_ownFolderWide, MAX_PATH, _TRUNCATE, L"%s\\%s", global_modsFolderWide,
                     ownFolderNameWide) < 0)
        global_ownFolderWide[0] = 0;
    wcscpy_s(global_gameFolderWide, MAX_PATH, global_modsFolderWide);
    wchar_t* slash = wcsrchr(global_gameFolderWide, L'\\');
    if (slash) *slash = 0;
    if (_snwprintf_s(global_dataFolderWide, MAX_PATH, _TRUNCATE, L"%s\\%s", global_gameFolderWide,
                     dataFolderRelative) < 0)
        global_dataFolderWide[0] = 0;
    if (!global_sharedEditsFolder[0] || !global_ownFolderWide[0] || !global_dataFolderWide[0])
        return TRUE;
    prepareOodle();
    readRemapLines();
    listGameArchives();
    listSourceLines();
    return TRUE;
}

static void ensureSourceLists() {
    InitOnceExecuteOnce(&global_sourceListsOnce, prepareSourceLists, nullptr, nullptr);
}

static void deleteLeftoverLiveFiles();

static void prepareSharedEdits() {
    ensureSourceLists();
    if (!global_sharedEditsFolder[0] || !global_ownFolderWide[0] || !global_dataFolderWide[0])
        return;
    deleteLeftoverLiveFiles();
    deleteLeftoverNewFiles(global_sharedEditsFolder);
    readCopyRecords();
    checkCopiesAgainstOriginals();
    loadChangeStores();
    if (global_recordError != ERROR_SUCCESS) {
        enterCopyLock();
        leaveCopyLock();
    }
    showSetAsideBox();
}

struct TouchedSpan {
    uint64_t first;
    uint64_t last;
    int      partial;
};

struct RecordSlot {
    uint8_t  hash[16];
    uint32_t index;
};

struct ManifestNames {
    char*      text;
    NamedHash* list;
    uint32_t   count;
};

struct EntryShape {
    uint64_t length;
    uint64_t place;
    uint64_t dataEnd;
    uint32_t firstBlock;
    uint32_t blockCount;
    int      whole;
};

struct ByteStream {
    int            isFile;
    HANDLE         file;
    EntryWalk      walk;
    const uint8_t* block;
    uint32_t       blockLength;
    uint32_t       blockUsed;
    uint64_t       total;
    const char*    failed;
};

struct OtherVersion {
    const SourceHit* hit;
    const wchar_t*   copy;
    const char*      modName;
    uint64_t         size;
    uint64_t         sourceFileSize;
    FILETIME         time;
    int              wasCopy;
};

struct StoreRun {
    ArchiveStore*  store;
    ArchiveReader  vanilla;
    ArchiveReader  changed;
    int            vanillaOpen;
    int            changedOpen;
    int            wrapped;
    StoreRange*    ranges;
    uint32_t       rangeCount;
    TouchedSpan*   spans;
    uint32_t       spanCount;
    RecordSlot*    vanillaSlots;
    RecordSlot*    changedSlots;
    uint8_t*       changedTaken;
    ManifestNames  vanillaNames;
    ManifestNames  changedNames;
    char**         produced;
    int            producedCount;
    int            producedRoom;
    int            compared;
    int            copied;
    int            examined;
    int            recordChanged;
    char*          allWriters;
    char           writers[1024];
};

static void digestOfName(const PsarArchive* archive, const char* name, uint8_t digest[16]) {
    const size_t length = strlen(name);
    const int slash = (archive->flags & psarAbsolutePaths) ? 1 : 0;
    char* work = (char*)malloc(length + 2);
    if (!work) {
        memset(digest, 0, 16);
        return;
    }
    if (slash) work[0] = '/';
    memcpy(work + slash, name, length + 1);
    if (archive->flags & psarIgnoreCase)
        for (size_t i = 0; i < length; ++i)
            work[i + (size_t)slash] = lowerLetter(work[i + (size_t)slash]);
    md5(work, length + (size_t)slash, digest);
    free(work);
}

static void readManifestNames(const PsarArchive* archive, ManifestNames* out) {
    memset(out, 0, sizeof(*out));
    uint32_t length = 0;
    uint8_t* text = readPsarEntry(archive, 0, &length);
    if (!text) return;
    const uint32_t most = archive->entryCount + 1;
    char** names = (char**)malloc(sizeof(char*) * (size_t)most);
    NamedHash* list = (NamedHash*)malloc(sizeof(NamedHash) * (size_t)most);
    if (!names || !list) {
        free(names);
        free(list);
        free(text);
        return;
    }
    const uint32_t count = manifestNames((char*)text, length, names, most);
    for (uint32_t i = 0; i < count; ++i) {
        digestOfName(archive, names[i], list[i].hash);
        list[i].name = names[i];
    }
    free(names);
    qsort(list, count, sizeof(NamedHash), compareNamedHashes);
    out->text = (char*)text;
    out->list = list;
    out->count = count;
}

static void releaseManifestNames(ManifestNames* names) {
    free(names->text);
    free(names->list);
    memset(names, 0, sizeof(*names));
}

static const char* nameOfHash(const ManifestNames* names, const uint8_t* hash) {
    if (!names->list) return nullptr;
    NamedHash key;
    memcpy(key.hash, hash, 16);
    const NamedHash* found = (const NamedHash*)bsearch(&key, names->list, names->count,
                                                       sizeof(NamedHash), compareNamedHashes);
    return found ? found->name : nullptr;
}

static RecordSlot* buildRecordSlots(const PsarArchive* archive) {
    RecordSlot* slots = (RecordSlot*)malloc(sizeof(RecordSlot)
                                            * ((size_t)archive->entryCount + 1));
    if (!slots) return nullptr;
    for (uint32_t i = 0; i < archive->entryCount; ++i) {
        memcpy(slots[i].hash, archive->table + (size_t)i * archive->entrySize, 16);
        slots[i].index = i;
    }
    qsort(slots, archive->entryCount, sizeof(RecordSlot), compareHashes);
    return slots;
}

static int findRecordSlot(const RecordSlot* slots, uint32_t count, const uint8_t* hash,
                          uint32_t* index) {
    RecordSlot key;
    memcpy(key.hash, hash, 16);
    key.index = 0;
    const RecordSlot* found = (const RecordSlot*)bsearch(&key, slots, count, sizeof(RecordSlot),
                                                         compareHashes);
    if (!found) return 0;
    *index = found->index;
    return 1;
}

static int rangeHits(const StoreRange* ranges, uint32_t count, uint64_t first, uint64_t last) {
    for (uint32_t i = 0; i < count; ++i)
        if (ranges[i].first < last && ranges[i].last > first) return 1;
    return 0;
}

static int rangeCovers(const StoreRange* ranges, uint32_t count, uint64_t first, uint64_t last) {
    for (uint32_t i = 0; i < count; ++i)
        if (ranges[i].first <= first && ranges[i].last >= last) return 1;
    return 0;
}

static int spanWritten(const StoreRun* run, uint64_t first, uint64_t last, int* partial) {
    if (partial) *partial = 0;
    if (!run->wrapped) return rangeHits(run->ranges, run->rangeCount, first, last);
    int hit = 0;
    for (uint32_t i = 0; i < run->spanCount; ++i) {
        if (run->spans[i].first < last && run->spans[i].last > first) {
            hit = 1;
            if (partial && run->spans[i].partial) *partial = 1;
        }
    }
    return hit;
}

static int blockEqualInBoth(StoreRun* run, uint64_t place, uint32_t size, int* unreadable) {
    *unreadable = 0;
    uint8_t* first = (uint8_t*)malloc(size ? size : 1);
    uint8_t* second = (uint8_t*)malloc(size ? size : 1);
    int equal = 0;
    if (first && second) {
        const int readVanilla = readSource(&run->vanilla.wrapped, place, first, size);
        const int readChanged = readSource(&run->changed.wrapped, place, second, size);
        if (!readVanilla || !readChanged) *unreadable = 1;
        else equal = memcmp(first, second, size) == 0;
    } else {
        *unreadable = 1;
    }
    free(first);
    free(second);
    return equal;
}

static int buildTouchedSpans(StoreRun* run, const char** problem) {
    const ArchiveSource* vanilla = &run->vanilla.wrapped;
    const ArchiveSource* changed = &run->changed.wrapped;
    if (vanilla->recordCount != changed->recordCount) {
        *problem = "the length of its DSAR block list changed";
        return 0;
    }
    run->spans = (TouchedSpan*)malloc(sizeof(TouchedSpan) * ((size_t)changed->recordCount + 1));
    if (!run->spans) {
        *problem = "no memory was left to compare it";
        return 0;
    }
    for (uint32_t i = 0; i < changed->recordCount; ++i) {
        const uint8_t* oldRecord = vanilla->records + (size_t)i * 32;
        const uint8_t* newRecord = changed->records + (size_t)i * 32;
        const uint64_t place = littleEndian64(newRecord);
        const uint64_t fileAt = littleEndian64(newRecord + 8);
        const uint32_t size = littleEndian32(newRecord + 16);
        const uint32_t stored = littleEndian32(newRecord + 20);
        const int lineChanged = memcmp(oldRecord, newRecord, 32) != 0;
        const int written = stored
                         && rangeHits(run->ranges, run->rangeCount, fileAt, fileAt + stored);
        if (!lineChanged && !written) continue;
        int partial = written && newRecord[24] == dsarLz4
                   && stored == littleEndian32(oldRecord + 20)
                   && !rangeCovers(run->ranges, run->rangeCount, fileAt, fileAt + stored);
        if (!partial && littleEndian64(oldRecord) == place
            && littleEndian32(oldRecord + 16) == size) {
            int unreadable = 0;
            if (blockEqualInBoth(run, place, size, &unreadable)) continue;
            if (unreadable) partial = 1;
        }
        TouchedSpan* span = &run->spans[run->spanCount++];
        span->first = place;
        span->last = place + size;
        span->partial = partial;
    }
    return 1;
}

static void shapeOfEntry(const PsarArchive* archive, uint32_t index, EntryShape* shape) {
    psarEntry(archive, index, &shape->firstBlock, &shape->length, &shape->place);
    const uint64_t blocks = (shape->length + archive->blockSize - 1) / archive->blockSize;
    shape->blockCount = (uint32_t)blocks;
    shape->whole = 1;
    uint64_t at = shape->place;
    for (uint32_t k = 0; k < shape->blockCount; ++k) {
        int present = 0;
        const uint32_t stored = storedBlockSize(archive, shape->firstBlock + k, &present);
        if (!present) {
            shape->whole = 0;
            break;
        }
        at += stored ? stored : archive->blockSize;
    }
    shape->dataEnd = at;
}

static int entryIsUnchanged(StoreRun* run, uint32_t vanillaIndex, uint32_t changedIndex) {
    const PsarArchive* oldArchive = &run->vanilla.archive;
    const PsarArchive* newArchive = &run->changed.archive;
    EntryShape oldShape, newShape;
    shapeOfEntry(oldArchive, vanillaIndex, &oldShape);
    shapeOfEntry(newArchive, changedIndex, &newShape);
    if (!oldShape.whole || !newShape.whole || oldShape.length != newShape.length
        || oldShape.place != newShape.place || oldShape.blockCount != newShape.blockCount)
        return 0;
    for (uint32_t k = 0; k < newShape.blockCount; ++k) {
        int present = 0;
        if (storedBlockSize(oldArchive, oldShape.firstBlock + k, &present)
            != storedBlockSize(newArchive, newShape.firstBlock + k, &present))
            return 0;
    }
    return !spanWritten(run, newShape.place, newShape.dataEnd, nullptr);
}

static int entryHasPartialWrite(StoreRun* run, uint32_t vanillaIndex, uint32_t changedIndex) {
    const PsarArchive* newArchive = &run->changed.archive;
    const PsarArchive* oldArchive = &run->vanilla.archive;
    EntryShape newShape;
    shapeOfEntry(newArchive, changedIndex, &newShape);
    if (!newShape.whole) return 0;
    int partial = 0;
    spanWritten(run, newShape.place, newShape.dataEnd, &partial);
    if (partial) return 1;
    if (run->wrapped) return 0;
    EntryShape oldShape;
    memset(&oldShape, 0, sizeof(oldShape));
    if (vanillaIndex != UINT32_MAX) shapeOfEntry(oldArchive, vanillaIndex, &oldShape);
    uint64_t at = newShape.place;
    uint64_t left = newShape.length;
    for (uint32_t k = 0; k < newShape.blockCount; ++k) {
        int present = 0;
        const uint32_t stored = storedBlockSize(newArchive, newShape.firstBlock + k, &present);
        const uint32_t size = (uint32_t)(left < newArchive->blockSize ? left
                                                                      : newArchive->blockSize);
        const uint32_t held = stored ? stored : newArchive->blockSize;
        if (stored && stored != size
            && rangeHits(run->ranges, run->rangeCount, at, at + held)
            && !rangeCovers(run->ranges, run->rangeCount, at, at + held)
            && vanillaIndex != UINT32_MAX && k < oldShape.blockCount) {
            int oldPresent = 0;
            if (storedBlockSize(oldArchive, oldShape.firstBlock + k, &oldPresent) == stored
                && oldPresent)
                return 1;
        }
        at += held;
        left -= size;
    }
    return 0;
}

static void streamOverEntry(ByteStream* stream, const PsarArchive* archive, uint32_t index) {
    memset(stream, 0, sizeof(*stream));
    stream->file = INVALID_HANDLE_VALUE;
    stream->failed = entryCannotBeRead(archive);
    beginEntryWalk(&stream->walk, archive, index);
    stream->total = stream->walk.length;
}

static int streamOverFile(ByteStream* stream, const wchar_t* path) {
    memset(stream, 0, sizeof(*stream));
    stream->isFile = 1;
    wchar_t* longer = pathFromParts(path, nullptr, 0, nullptr);
    stream->file = longer
        ? CreateFileW(longer, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                      nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)
        : INVALID_HANDLE_VALUE;
    free(longer);
    if (stream->file == INVALID_HANDLE_VALUE) {
        stream->failed = "the file could not be opened";
        return 0;
    }
    LARGE_INTEGER size = {};
    GetFileSizeEx(stream->file, &size);
    stream->total = (uint64_t)size.QuadPart;
    return 1;
}

static void endStream(ByteStream* stream) {
    if (stream->isFile) {
        if (stream->file != INVALID_HANDLE_VALUE) CloseHandle(stream->file);
    } else {
        endEntryWalk(&stream->walk);
    }
    stream->isFile = 0;
    stream->file = INVALID_HANDLE_VALUE;
}

static int streamRead(ByteStream* stream, uint8_t* into, uint32_t length) {
    if (stream->failed) return 0;
    if (stream->isFile) {
        DWORD got = 0;
        if (!ReadFile(stream->file, into, length, &got, nullptr) || got != length) {
            stream->failed = "the file could not be read";
            return 0;
        }
        return 1;
    }
    uint32_t filled = 0;
    while (filled < length) {
        if (stream->blockUsed >= stream->blockLength) {
            stream->blockUsed = 0;
            stream->blockLength = 0;
            if (!nextEntryBlock(&stream->walk, &stream->block, &stream->blockLength)) {
                stream->failed = stream->walk.failed ? stream->walk.failed
                                                     : "the entry ended early";
                return 0;
            }
        }
        const uint32_t available = stream->blockLength - stream->blockUsed;
        const uint32_t take = available < length - filled ? available : length - filled;
        memcpy(into + filled, stream->block + stream->blockUsed, take);
        stream->blockUsed += take;
        filled += take;
    }
    return 1;
}

static int openHitStream(const SourceHit* hit, ByteStream* stream, ArchiveReader* reader,
                         int* readerOpen) {
    *readerOpen = 0;
    if (hit->kind == LOADER_WINNER_LOOSE || hit->kind == LOADER_WINNER_DISK)
        return streamOverFile(stream, hit->file);
    memset(stream, 0, sizeof(*stream));
    stream->file = INVALID_HANDLE_VALUE;
    char reason[512];
    if (!openArchive(hit->file, reader, reason, sizeof(reason))
        || !readPsarTable(&reader->archive, reason, sizeof(reason))) {
        closeArchive(reader);
        stream->failed = "its table of contents could not be read";
        return 0;
    }
    *readerOpen = 1;
    uint32_t index = 0;
    if (!tableIndexOf(&reader->archive, hit->entry, &index)) {
        stream->failed = "it no longer holds the file";
        return 0;
    }
    streamOverEntry(stream, &reader->archive, index);
    return !stream->failed;
}

static void noteStoreProblem(const char* text) {
    if (pathNotedBefore(hashOfCallName(11, text)) == 1) return;
    writeLog("%s", text);
}

static int noteProducedCopy(StoreRun* run, const char* full) {
    if (run->producedCount == run->producedRoom) {
        const int room = run->producedRoom ? run->producedRoom * 2 : 16;
        char** more = (char**)realloc(run->produced, sizeof(char*) * (size_t)room);
        if (!more) return 0;
        run->produced = more;
        run->producedRoom = room;
    }
    char* kept = _strdup(full);
    if (!kept) return 0;
    run->produced[run->producedCount++] = kept;
    return 1;
}

static int copyHasLiveOverlay(const char* full);

static void forgetStoreCopy(const CopyRecord* record, int* changed) {
    if (copyHasLiveOverlay(record->gamePath)) {
#if LOADER_LIVE_EDITS_BETA_LINES
        writeLog(LOADER_TAG_LIVE_EDITS "the copy of %s stays until the next start: the game "
                 "reads it through an overlay", record->gamePath);
#endif
        return;
    }
    wchar_t* relative = wideOfUtf8(record->gamePath);
    if (!relative) return;
    slashesToBack(relative);
    wchar_t* copy = pathFromParts(global_sharedEditsFolder, relative, 0, nullptr);
    free(relative);
    if (!copy) return;
    if (DeleteFileW(copy) || GetLastError() == ERROR_FILE_NOT_FOUND
        || GetLastError() == ERROR_PATH_NOT_FOUND) {
#if LOADER_SHARED_EDITS_BETA_LINES
        writeLog(LOADER_TAG_SHARED_EDITS "the copy of %s is removed: the change that made it "
                 "was undone", record->gamePath);
#endif
        *changed = 1;
        removeCopyRecord((CopyRecord*)record);
    } else {
        char text[1400];
        formatInto(text, sizeof(text), "ERROR SHARED EDITS the copy of %s could not be removed "
                   "after its change was undone", record->gamePath);
        deferWindowsLine(GetLastError(), text);
    }
    free(copy);
}

static int entriesAreEqual(StoreRun* run, uint32_t vanillaIndex, uint32_t changedIndex,
                           const char** failed) {
    *failed = nullptr;
    uint32_t firstBlock = 0;
    uint64_t oldLength = 0, newLength = 0, place = 0;
    psarEntry(&run->vanilla.archive, vanillaIndex, &firstBlock, &oldLength, &place);
    psarEntry(&run->changed.archive, changedIndex, &firstBlock, &newLength, &place);
    if (oldLength != newLength) return 0;
    uint8_t* first = (uint8_t*)malloc(LOADER_STORE_CHUNK_BYTES);
    uint8_t* second = (uint8_t*)malloc(LOADER_STORE_CHUNK_BYTES);
    ByteStream oldStream, newStream;
    streamOverEntry(&oldStream, &run->vanilla.archive, vanillaIndex);
    streamOverEntry(&newStream, &run->changed.archive, changedIndex);
    int equal = first && second;
    if (!equal) *failed = noMemoryReason;
    uint64_t left = newLength;
    while (equal && left) {
        const uint32_t take = left < LOADER_STORE_CHUNK_BYTES ? (uint32_t)left
                                                              : LOADER_STORE_CHUNK_BYTES;
        if (!streamRead(&oldStream, first, take) || !streamRead(&newStream, second, take)) {
            *failed = newStream.failed ? newStream.failed : oldStream.failed;
            equal = 0;
            break;
        }
        if (memcmp(first, second, take) != 0) equal = 0;
        left -= take;
    }
    endStream(&oldStream);
    endStream(&newStream);
    free(first);
    free(second);
    return equal;
}

static DWORD writeChangedEntry(StoreRun* run, uint32_t vanillaIndex, uint32_t changedIndex,
                               const OtherVersion* other, HANDLE out, int* conflict,
                               const char** failed) {
    *conflict = 0;
    *failed = nullptr;
    uint32_t firstBlock = 0;
    uint64_t newLength = 0, oldLength = 0, place = 0;
    psarEntry(&run->changed.archive, changedIndex, &firstBlock, &newLength, &place);
    if (vanillaIndex != UINT32_MAX)
        psarEntry(&run->vanilla.archive, vanillaIndex, &firstBlock, &oldLength, &place);
    int applying = other != nullptr;
    if (applying && (vanillaIndex == UINT32_MAX || other->size != newLength
                     || oldLength != newLength)) {
        applying = 0;
        *conflict = 1;
    }
    uint8_t* newBytes = (uint8_t*)malloc(LOADER_STORE_CHUNK_BYTES);
    uint8_t* oldBytes = (uint8_t*)malloc(LOADER_STORE_CHUNK_BYTES);
    uint8_t* otherBytes = (uint8_t*)malloc(LOADER_STORE_CHUNK_BYTES);
    ByteStream newStream, oldStream, otherStream;
    ArchiveReader otherReader;
    int otherReaderOpen = 0;
    memset(&newStream, 0, sizeof(newStream));
    memset(&oldStream, 0, sizeof(oldStream));
    memset(&otherStream, 0, sizeof(otherStream));
    newStream.file = oldStream.file = otherStream.file = INVALID_HANDLE_VALUE;
    DWORD error = newBytes && oldBytes && otherBytes ? ERROR_SUCCESS : ERROR_NOT_ENOUGH_MEMORY;
    int restart = 0;
    do {
        restart = 0;
        endStream(&newStream);
        endStream(&oldStream);
        endStream(&otherStream);
        if (otherReaderOpen) {
            closeArchive(&otherReader);
            otherReaderOpen = 0;
        }
        LARGE_INTEGER start = {};
        if (error == ERROR_SUCCESS
            && (!SetFilePointerEx(out, start, nullptr, FILE_BEGIN) || !SetEndOfFile(out)))
            error = GetLastError();
        if (error != ERROR_SUCCESS) break;
        streamOverEntry(&newStream, &run->changed.archive, changedIndex);
        if (applying) {
            streamOverEntry(&oldStream, &run->vanilla.archive, vanillaIndex);
            if (other->wasCopy) streamOverFile(&otherStream, other->copy);
            else openHitStream(other->hit, &otherStream, &otherReader, &otherReaderOpen);
        }
        uint64_t left = newLength;
        while (error == ERROR_SUCCESS && left && !restart) {
            const uint32_t take = left < LOADER_STORE_CHUNK_BYTES ? (uint32_t)left
                                                                  : LOADER_STORE_CHUNK_BYTES;
            if (!streamRead(&newStream, newBytes, take)) {
                *failed = newStream.failed;
                error = ERROR_INVALID_DATA;
                break;
            }
            if (applying) {
                if (!streamRead(&oldStream, oldBytes, take)
                    || !streamRead(&otherStream, otherBytes, take)) {
                    *failed = otherStream.failed ? otherStream.failed : oldStream.failed;
                    error = ERROR_INVALID_DATA;
                    break;
                }
                for (uint32_t i = 0; i < take; ++i) {
                    if (newBytes[i] == oldBytes[i]) {
                        newBytes[i] = otherBytes[i];
                    } else if (otherBytes[i] != oldBytes[i] && otherBytes[i] != newBytes[i]) {
                        *conflict = 1;
                        applying = 0;
                        restart = 1;
                        break;
                    }
                }
                if (restart) break;
            }
            error = writeAll(out, newBytes, take);
            left -= take;
        }
    } while (restart);
    endStream(&newStream);
    endStream(&oldStream);
    endStream(&otherStream);
    if (otherReaderOpen) closeArchive(&otherReader);
    free(newBytes);
    free(oldBytes);
    free(otherBytes);
    return error;
}

static void markWrittenPath(const char* full);
static int waitForLiveRead(const char* full);

static int pathsHoldSameBytes(const wchar_t* firstPath, const wchar_t* secondPath) {
    const HANDLE first = CreateFileW(firstPath, GENERIC_READ,
                                     FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                     nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    const HANDLE second = CreateFileW(secondPath, GENERIC_READ,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                      nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    uint8_t* one = (uint8_t*)malloc(LOADER_STORE_CHUNK_BYTES);
    uint8_t* two = (uint8_t*)malloc(LOADER_STORE_CHUNK_BYTES);
    LARGE_INTEGER firstSize = {}, secondSize = {};
    int same = first != INVALID_HANDLE_VALUE && second != INVALID_HANDLE_VALUE && one && two
            && GetFileSizeEx(first, &firstSize) && GetFileSizeEx(second, &secondSize)
            && firstSize.QuadPart == secondSize.QuadPart;
    while (same) {
        DWORD gotOne = 0, gotTwo = 0;
        same = ReadFile(first, one, LOADER_STORE_CHUNK_BYTES, &gotOne, nullptr)
            && ReadFile(second, two, LOADER_STORE_CHUNK_BYTES, &gotTwo, nullptr)
            && gotOne == gotTwo && memcmp(one, two, gotOne) == 0;
        if (same && !gotOne) break;
    }
    free(one);
    free(two);
    if (first != INVALID_HANDLE_VALUE) CloseHandle(first);
    if (second != INVALID_HANDLE_VALUE) CloseHandle(second);
    return same;
}

static int addRunWriters(StoreRun* run, CopyRecord* record) {
    int added = 0;
    for (char* at = run->allWriters; at && *at;) {
        char* comma = strchr(at, ',');
        if (comma) *comma = 0;
        added |= addWriterName(&record->writtenBy, at);
        if (comma) *comma = ',';
        at = comma ? comma + 1 : nullptr;
    }
    return added;
}

static void keepEarlierCopy(StoreRun* run, const char* name) {
    char full[MAX_PATH * 3 + 16];
    if (run->store->mount[0])
        formatInto(full, sizeof(full), "build/pc/main/%s/%s", run->store->mount, name);
    else
        formatInto(full, sizeof(full), "build/pc/main/%s", name);
    noteProducedCopy(run, full);
}

static void processChangedEntry(StoreRun* run, uint32_t vanillaIndex, uint32_t changedIndex,
                                const char* name) {
    ArchiveStore* store = run->store;
    ++run->compared;
    char gamePath[MAX_PATH * 3];
    if (store->mount[0]) formatInto(gamePath, sizeof(gamePath), "%s/%s", store->mount, name);
    else formatInto(gamePath, sizeof(gamePath), "%s", name);
    char full[MAX_PATH * 3 + 16];
    formatInto(full, sizeof(full), "build/pc/main/%s", gamePath);
    if (vanillaIndex != UINT32_MAX) {
        const char* failed = nullptr;
        const int equal = entriesAreEqual(run, vanillaIndex, changedIndex, &failed);
        if (failed) {
            char text[1536];
            formatInto(text, sizeof(text), "ERROR SHARED EDITS %s: %s in %s gives no usable "
                       "file, so no copy was made: %s", run->writers, name, store->archiveName,
                       failed);
            noteStoreProblem(text);
            noteProducedCopy(run, full);
            return;
        }
        if (equal) {
#if LOADER_SHARED_EDITS_BETA_LINES
            writeLog(LOADER_TAG_SHARED_EDITS "%s in %s is compared: the same as the game's, no "
                     "copy", name, store->archiveName);
#endif
            return;
        }
    }
    wchar_t* relative = wideOfUtf8(full);
    if (!relative) {
        noteProducedCopy(run, full);
        return;
    }
    slashesToBack(relative);
    wchar_t* copy = pathFromParts(global_sharedEditsFolder, relative, 0, nullptr);
    wchar_t* temporary = copy ? wideWithEnding(copy, L".new") : nullptr;
    if (!copy || !temporary) {
        noteProducedCopy(run, full);
        free(relative);
        free(copy);
        free(temporary);
        return;
    }
    makeSharedEditsFolders(relative);
    CopyRecord* record = findCopyRecord(full);
    const int copyExists = pathExists(copy);
    const int madeByThisStore = record && record->fromArchive
                             && sameLetters(record->fromArchive, store->archiveText)
                             && !record->directWrite;
    SourceSearch search;
    memset(&search, 0, sizeof(search));
    OtherVersion otherFacts;
    memset(&otherFacts, 0, sizeof(otherFacts));
    const OtherVersion* other = nullptr;
    if (copyExists && !madeByThisStore) {
        otherFacts.copy = copy;
        otherFacts.wasCopy = 1;
        otherFacts.modName = record && record->writtenBy && record->writtenBy[0]
                           ? record->writtenBy : "another mod";
        if (fileFactsOf(copy, &otherFacts.size, &otherFacts.time)) other = &otherFacts;
    } else {
        searchSources(gamePath, &search);
        if (search.winner.kind == LOADER_WINNER_LOOSE
            || search.winner.kind == LOADER_WINNER_MOD_ARCHIVE) {
            otherFacts.hit = &search.winner;
            otherFacts.modName = search.winner.name;
            otherFacts.size = search.winner.size;
            otherFacts.sourceFileSize = search.winner.size;
            otherFacts.time = search.winner.time;
            if (search.winner.kind == LOADER_WINNER_MOD_ARCHIVE) {
                ArchiveReader reader;
                char reason[512];
                uint32_t index = 0;
                uint64_t ignored = 0;
                uint32_t block = 0;
                otherFacts.size = 0;
                if (openArchive(search.winner.file, &reader, reason, sizeof(reason))
                    && readPsarTable(&reader.archive, reason, sizeof(reason))
                    && tableIndexOf(&reader.archive, search.winner.entry, &index))
                    psarEntry(&reader.archive, index, &block, &otherFacts.size, &ignored);
                closeArchive(&reader);
            }
            other = &otherFacts;
        }
    }
    const HANDLE out = CreateFileW(temporary, GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                   CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD error = out == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
    const char* failed = nullptr;
    int conflict = 0;
    if (error == ERROR_SUCCESS)
        error = writeChangedEntry(run, vanillaIndex, changedIndex, other, out, &conflict, &failed);
    if (out != INVALID_HANDLE_VALUE) {
        if (error == ERROR_SUCCESS && !FlushFileBuffers(out)) error = GetLastError();
        if (!CloseHandle(out) && error == ERROR_SUCCESS) error = GetLastError();
    }
    const int unchanged = error == ERROR_SUCCESS && copyExists
                       && pathsHoldSameBytes(temporary, copy);
    if (unchanged) {
        DeleteFileW(temporary);
    } else if (error == ERROR_SUCCESS && !MoveFileExW(temporary, copy, MOVEFILE_REPLACE_EXISTING)) {
        error = GetLastError();
        if ((error == ERROR_ACCESS_DENIED || error == ERROR_SHARING_VIOLATION)
            && waitForLiveRead(full) && MoveFileExW(temporary, copy, MOVEFILE_REPLACE_EXISTING))
            error = ERROR_SUCCESS;
    }
    if (error != ERROR_SUCCESS) {
        DeleteFileW(temporary);
        noteProducedCopy(run, full);
        if (failed) {
            char text[1536];
            formatInto(text, sizeof(text), "ERROR SHARED EDITS %s: %s in %s gives no usable "
                       "file, so no copy was made: %s", run->writers, name, store->archiveName,
                       failed);
            noteStoreProblem(text);
        } else {
            char text[1400];
            formatInto(text, sizeof(text), "ERROR SHARED EDITS %s: the copy of %s from %s could "
                       "not be written", run->writers, name, store->archiveName);
            deferWindowsLine(error, text);
        }
    } else {
        if (other && conflict) {
            char text[1536];
            formatInto(text, sizeof(text), LOADER_TAG_SHARED_EDITS "%s: the change written into "
                       "%s hides %s's version", name, store->archiveName, other->modName);
            noteStoreProblem(text);
        }
        const int recordIsCurrent = unchanged && record;
        if (!record) record = addCopyRecord(full);
        if (record && !recordIsCurrent) {
            free(record->originalFile);
            record->originalFile = _strdup(store->archiveText);
            record->originalSize = store->vanillaSize;
            record->originalTime = store->vanillaTime;
            free(record->source);
            record->hasSourceFacts = 0;
            if (other && !conflict && !other->wasCopy) {
                record->source = _strdup(other->modName);
                record->sourceSize = other->sourceFileSize;
                record->sourceTime = other->time;
                record->hasSourceFacts = 1;
            } else {
                record->source = _strdup(sourceTheGame);
            }
            free(record->fromArchive);
            record->fromArchive = _strdup(store->archiveText);
            free(record->fromEntry);
            record->fromEntry = _strdup(name);
            record->directWrite = other && other->wasCopy;
            run->recordChanged = 1;
        }
        if (record && addRunWriters(run, record)) run->recordChanged = 1;
        noteProducedCopy(run, full);
        if (!unchanged) {
            ++run->copied;
            markWrittenPath(full);
        }
#if LOADER_SHARED_EDITS_BETA_LINES
        writeLog(LOADER_TAG_SHARED_EDITS "%s in %s is compared: changed; the copy of %s %s", name,
                 store->archiveName, full, unchanged ? "already holds this" : "is written");
#endif
    }
    releaseSourceSearch(&search);
    free(relative);
    free(copy);
    free(temporary);
}

static int runIsProduced(const StoreRun* run, const char* full) {
    for (int i = 0; i < run->producedCount; ++i)
        if (sameLetters(run->produced[i], full)) return 1;
    return 0;
}

static void sweepOldStoreCopies(StoreRun* run) {
    int changed = run->copied != 0 || run->recordChanged;
    for (int i = global_copyRecordCount - 1; i >= 0; --i) {
        const CopyRecord* record = &global_copyRecords[i];
        if (!record->fromArchive || !sameLetters(record->fromArchive, run->store->archiveText)
            || record->directWrite || runIsProduced(run, record->gamePath))
            continue;
        forgetStoreCopy(record, &changed);
    }
    if (changed) saveCopyRecords();
}

static void noteStoreReadProblem(const ArchiveReader* reader, const char* text) {
    if (reader->windowsError == ERROR_SUCCESS) noteStoreProblem(text);
    else if (pathNotedBefore(hashOfCallName(11, text)) != 1)
        deferWindowsLine(reader->windowsError, text);
}

static void cutWindowsNumber(char* reason) {
    char* number = strstr(reason, " (Windows error");
    if (number) *number = 0;
}

static void examineChangedArchive(StoreRun* run) {
    ArchiveStore* store = run->store;
    char reason[512];
    char text[1536];
    if (!openArchive(store->archivePath, &run->vanilla, reason, sizeof(reason))
        || !readPsarTable(&run->vanilla.archive, reason, sizeof(reason))) {
        run->vanillaOpen = 1;
        cutWindowsNumber(reason);
        formatInto(text, sizeof(text), "ERROR SHARED EDITS %s: the changes written into %s give "
                   "no copies: the game's archive could not be read: %s", run->writers,
                   store->archiveName, reason);
        noteStoreReadProblem(&run->vanilla, text);
        return;
    }
    run->vanillaOpen = 1;
    run->changedOpen = 1;
    if (!openArchiveOverStore(store, store->logicalSize, &run->changed, reason, sizeof(reason))
        || !readPsarTable(&run->changed.archive, reason, sizeof(reason))) {
        cutWindowsNumber(reason);
        formatInto(text, sizeof(text), "ERROR SHARED EDITS %s: the changes written into %s give "
                   "no copies: the changed archive could not be read: %s", run->writers,
                   store->archiveName, reason);
        noteStoreReadProblem(&run->changed, text);
        return;
    }
    const PsarArchive* oldArchive = &run->vanilla.archive;
    const PsarArchive* newArchive = &run->changed.archive;
    run->wrapped = run->vanilla.wrapped.kind == LOADER_SOURCE_WRAPPED;
    const int newWrapped = run->changed.wrapped.kind == LOADER_SOURCE_WRAPPED;
    if (oldArchive->version != newArchive->version
        || strcmp(oldArchive->compression, newArchive->compression) != 0
        || oldArchive->blockSize != newArchive->blockSize
        || oldArchive->entrySize != newArchive->entrySize
        || oldArchive->flags != newArchive->flags || run->wrapped != newWrapped) {
        formatInto(text, sizeof(text), "ERROR SHARED EDITS %s: the changes written into %s give "
                   "no copies: its header changed, so every entry would have to be read "
                   "differently", run->writers, store->archiveName);
        noteStoreProblem(text);
        return;
    }
    const char* problem = nullptr;
    if (run->wrapped && !buildTouchedSpans(run, &problem)) {
        formatInto(text, sizeof(text), "ERROR SHARED EDITS %s: the changes written into %s give "
                   "no copies: %s", run->writers, store->archiveName, problem);
        noteStoreProblem(text);
        return;
    }
    readManifestNames(oldArchive, &run->vanillaNames);
    readManifestNames(newArchive, &run->changedNames);
    run->vanillaSlots = buildRecordSlots(oldArchive);
    run->changedSlots = buildRecordSlots(newArchive);
    run->changedTaken = (uint8_t*)calloc((size_t)newArchive->entryCount + 1, 1);
    if (!run->vanillaSlots || !run->changedSlots || !run->changedTaken) {
        formatInto(text, sizeof(text), "ERROR SHARED EDITS %s: the changes written into %s give "
                   "no copies: no memory was left to compare them", run->writers,
                   store->archiveName);
        noteStoreProblem(text);
        return;
    }
    for (uint32_t i = 1; i < oldArchive->entryCount; ++i) {
        const uint8_t* hash = oldArchive->table + (size_t)i * oldArchive->entrySize;
        uint32_t index = 0;
        if (findRecordSlot(run->changedSlots, newArchive->entryCount, hash, &index)) continue;
        const char* name = nameOfHash(&run->vanillaNames, hash);
        char unnamed[64];
        if (!name) {
            formatInto(unnamed, sizeof(unnamed), "an entry with no name in its list");
            name = unnamed;
        }
        if (i < newArchive->entryCount) {
            const uint8_t* other = newArchive->table + (size_t)i * newArchive->entrySize;
            uint32_t ignored = 0;
            if (!findRecordSlot(run->vanillaSlots, oldArchive->entryCount, other, &ignored)) {
                uint32_t oldBlock = 0, newBlock = 0;
                uint64_t oldLength = 0, newLength = 0, oldPlace = 0, newPlace = 0;
                psarEntry(oldArchive, i, &oldBlock, &oldLength, &oldPlace);
                psarEntry(newArchive, i, &newBlock, &newLength, &newPlace);
                if (oldBlock == newBlock && oldLength == newLength && oldPlace == newPlace)
                    run->changedTaken[i] = 1;
            }
        }
        formatInto(text, sizeof(text), "ERROR SHARED EDITS %s: the entry %s of %s was removed "
                   "or hidden, which Shared Edits cannot express", run->writers, name,
                   store->archiveName);
        noteStoreProblem(text);
    }
    for (uint32_t i = 1; i < newArchive->entryCount; ++i) {
        if (run->changedTaken[i]) continue;
        const uint8_t* hash = newArchive->table + (size_t)i * newArchive->entrySize;
        uint32_t index = 0;
        const int known = findRecordSlot(run->vanillaSlots, oldArchive->entryCount, hash, &index);
        if (!known) {
            const char* name = nameOfHash(&run->changedNames, hash);
            if (!name) name = nameOfHash(&run->vanillaNames, hash);
            if (!name) {
                formatInto(text, sizeof(text), "ERROR SHARED EDITS %s: a new entry in %s has no "
                           "name in the archive's list, so no copy can be made", run->writers,
                           store->archiveName);
                noteStoreProblem(text);
                continue;
            }
            if (entryHasPartialWrite(run, UINT32_MAX, i)) {
                formatInto(text, sizeof(text), "ERROR SHARED EDITS %s: a write into the middle "
                           "of a compressed block of %s in %s gives no usable file; no copy was "
                           "made", run->writers, name, store->archiveName);
                noteStoreProblem(text);
                keepEarlierCopy(run, name);
                continue;
            }
            processChangedEntry(run, UINT32_MAX, i, name);
            continue;
        }
        if (entryIsUnchanged(run, index, i)) continue;
        const char* name = nameOfHash(&run->vanillaNames, hash);
        if (!name) name = nameOfHash(&run->changedNames, hash);
        if (!name) {
            formatInto(text, sizeof(text), "ERROR SHARED EDITS %s: an entry of %s was changed but "
                       "the archive's list gives it no name, so no copy can be made",
                       run->writers, store->archiveName);
            noteStoreProblem(text);
            continue;
        }
        if (entryHasPartialWrite(run, index, i)) {
            formatInto(text, sizeof(text), "ERROR SHARED EDITS %s: a write into the middle of a "
                       "compressed block of %s in %s gives no usable file; no copy was made",
                       run->writers, name, store->archiveName);
            noteStoreProblem(text);
            keepEarlierCopy(run, name);
            continue;
        }
        processChangedEntry(run, index, i, name);
    }
    run->examined = 1;
}

static void keepWholeWriterNames(char* out, size_t room, const char* list) {
    out[0] = 0;
    if (!list) return;
    size_t length = strlen(list);
    if (length >= room) {
        length = room - 1;
        while (length && list[length] != ',') --length;
    }
    memcpy(out, list, length);
    out[length] = 0;
}

static void runChangeStore(ArchiveStore* store) {
    StoreRun run;
    memset(&run, 0, sizeof(run));
    run.store = store;
    const ULONGLONG began = GetTickCount64();
    enterCopyLock();
    EnterCriticalSection(&store->lock);
    const int empty = storeIsEmpty(store);
    if (store->rangeCount) {
        run.ranges = (StoreRange*)malloc(sizeof(StoreRange) * store->rangeCount);
        if (run.ranges) {
            memcpy(run.ranges, store->ranges, sizeof(StoreRange) * store->rangeCount);
            run.rangeCount = store->rangeCount;
        }
    }
    run.allWriters = store->writers ? _strdup(store->writers) : nullptr;
    keepWholeWriterNames(run.writers, sizeof(run.writers), store->writers);
    store->changedSinceRun = 0;
    LeaveCriticalSection(&store->lock);
    if (!empty) examineChangedArchive(&run);
    if (empty || run.examined) sweepOldStoreCopies(&run);
    if (run.changedOpen) closeArchive(&run.changed);
    if (run.vanillaOpen) closeArchive(&run.vanilla);
    releaseManifestNames(&run.vanillaNames);
    releaseManifestNames(&run.changedNames);
    free(run.vanillaSlots);
    free(run.changedSlots);
    free(run.changedTaken);
    free(run.spans);
    free(run.ranges);
    free(run.allWriters);
    for (int i = 0; i < run.producedCount; ++i) free(run.produced[i]);
    free(run.produced);
#if LOADER_SHARED_EDITS_BETA_LINES
    writeLog(LOADER_TAG_SHARED_EDITS "the changes written into %s were examined in %llu ms: %d "
             "entries changed, %d copies written", store->archiveName,
             (unsigned long long)(GetTickCount64() - began), run.compared, run.copied);
#else
    (void)began;
#endif
    leaveCopyLock();
}

static void requestStoreRun(ArchiveStore* store) {
    InterlockedExchange(&store->runWanted, 1);
    if (global_storeRunEvent) SetEvent(global_storeRunEvent);
}

static void runWantedStores() {
    AcquireSRWLockShared(&global_storeListLock);
    ArchiveStore* store = global_stores;
    ReleaseSRWLockShared(&global_storeListLock);
    for (; store; store = store->next)
        if (InterlockedExchange(&store->runWanted, 0)) runChangeStore(store);
}

static DWORD WINAPI watchChangeStores(LPVOID) {
    while (WaitForSingleObject(global_storeRunEvent, INFINITE) == WAIT_OBJECT_0)
        runWantedStores();
    return 0;
}

static void startStoreWatch() {
    global_storeRunEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!global_storeRunEvent) {
        noteProgressError("writes into a game archive become copies only at the next start: "
                          "Windows gave no event", GetLastError());
        return;
    }
    const HANDLE watch = CreateThread(nullptr, 0, watchChangeStores, nullptr, 0, nullptr);
    if (watch) {
        CloseHandle(watch);
    } else {
        noteProgressError("writes into a game archive become copies only at the next start: "
                          "the thread that makes them could not be started", GetLastError());
        CloseHandle(global_storeRunEvent);
        global_storeRunEvent = nullptr;
    }
}

static void turnChangeStoresIntoCopies() {
    AcquireSRWLockShared(&global_storeListLock);
    ArchiveStore* store = global_stores;
    ReleaseSRWLockShared(&global_storeListLock);
    for (; store; store = store->next) runChangeStore(store);
}

#define LOADER_PACK_BLOCK_BYTES 65536u
#define LOADER_PACK_ENTRY_BYTES 30u
#define LOADER_PACK_FLAGS       12u
#define LOADER_PACK_VERSION     0x00010004u
#define LOADER_PACK_PATH_MOST   260u
#define LOADER_PACK_POLL_MS     2

static const char     looseRecordFileName[] = "loose_files_record.ini";
static const wchar_t  looseRecordFileNameWide[] = L"loose_files_record.ini";
static const wchar_t  packedNameBegin[] = L"loose_files_";
static const wchar_t  packedNameEnd[] = L".psarc";
static const uint32_t psarSortedTable = 8;

struct LooseFolder;

struct PackFile {
    wchar_t*     relative;
    char*        recordName;
    char*        gameName;
    LooseFolder* folder;
    uint64_t     size;
    FILETIME     time;
    uint64_t     place;
    uint32_t     firstBlock;
    int          resolved;
    int          identical;
    int          busy;
    uint8_t      hash[16];
    HANDLE       held;
};

struct LooseFolder {
    wchar_t*  path;
    wchar_t*  wideName;
    char*     name;
    wchar_t*  archivePath;
    PackFile* files;
    int       fileCount;
    int       fileRoom;
    size_t    skip;
    int       isSharedEdits;
    int       holdsFile;
    int       needsPack;
    int       served;
    int       failed;
    int       foundBusy;
    int       leftOut;
    int       packedCount;
    uint64_t  tookMicroseconds;
    char      failure[1024];
};

struct RecordFile {
    const char* name;
    uint64_t    size;
    FILETIME    time;
};

struct RecordSection {
    const char* name;
    RecordFile* files;
    int         count;
    int         room;
    int         damaged;
    int         matched;
};

struct PackRun {
    LooseFolder*   folders;
    int            folderCount;
    int            folderRoom;
    char*          recordText;
    RecordSection* sections;
    int            sectionCount;
    int            sectionRoom;
    int            recordChanged;
    PackFile**     pending;
    int            pendingCount;
};

struct PackSlot {
    uint8_t  hash[16];
    uint32_t index;
};

struct LoweredName {
    uint8_t   hash[16];
    PackFile* file;
};

static LooseFolder*  global_looseFolders = nullptr;
static int           global_looseFolderCount = 0;
static volatile LONG global_packingBegun = 0;
static volatile LONG global_packingFinished = 0;
static volatile LONG global_sharedEditsListTaken = 0;

static uint64_t microsecondsNow() {
    LARGE_INTEGER counter, frequency;
    QueryPerformanceCounter(&counter);
    QueryPerformanceFrequency(&frequency);
    return (uint64_t)(counter.QuadPart / frequency.QuadPart) * 1000000ull
         + (uint64_t)(counter.QuadPart % frequency.QuadPart) * 1000000ull
               / (uint64_t)frequency.QuadPart;
}

static void setPackFailure(LooseFolder* folder, const char* why, DWORD error) {
    if (folder->failed) return;
    folder->failed = 1;
    if (error == ERROR_SUCCESS) {
        formatInto(folder->failure, sizeof(folder->failure), "%s", why);
        return;
    }
    char words[768];
    windowsErrorTextUtf8(error, words, sizeof(words));
    formatInto(folder->failure, sizeof(folder->failure), "%s (Windows error %lu: %s)", why,
               error, words);
}

static int nameEndsWith(const wchar_t* name, const wchar_t* ending) {
    const size_t length = wcslen(name);
    const size_t endingLength = wcslen(ending);
    return length > endingLength && wideNamesMatch(name + length - endingLength, ending);
}

static wchar_t* relativeChild(const wchar_t* relative, const wchar_t* name) {
    const size_t first = wcslen(relative);
    const size_t second = wcslen(name);
    wchar_t* out = (wchar_t*)malloc((first + second + 2) * sizeof(wchar_t));
    if (!out) return nullptr;
    wchar_t* at = out;
    if (first) {
        memcpy(at, relative, first * sizeof(wchar_t));
        at += first;
        *at++ = L'\\';
    }
    memcpy(at, name, (second + 1) * sizeof(wchar_t));
    return out;
}

static void noteFileNotUsed(const LooseFolder* folder, const wchar_t* relative,
                            const char* why) {
    char* text = utf8Copy(relative);
    writeLog(LOADER_TAG_LOOSE_FILES "%s\\%s is not used: %s", folder->name,
             text ? text : "(path not readable)", why);
    free(text);
}

static void noteFileTooLong(const LooseFolder* folder, const wchar_t* relative, size_t length) {
    char why[128];
    formatInto(why, sizeof(why), "its path is %zu characters long, and the limit is %u",
               length, LOADER_PACK_PATH_MOST - 1);
    noteFileNotUsed(folder, relative, why);
}

static const wchar_t ndModLoaderSkippedFolder[] = L"disabled";
static const wchar_t ndModLoaderMergeName[] = L"modloader-merge.psarc";

struct HeldArchiveLine {
    char* folderName;
    char* relative;
    int   taken;
};

static HeldArchiveLine* global_heldArchiveLines = nullptr;
static int              global_heldArchiveLineCount = 0;
static int              global_heldArchiveLineRoom = 0;
static volatile LONG    global_heldArchiveLinesDue = 0;
static volatile LONG    global_heldArchiveLinesWritten = 0;

static int ndModLoaderFolder(wchar_t* out, DWORD room) {
    wchar_t named[MAX_PATH];
    named[0] = 0;
    if (global_modLoaderIniPath[0])
        GetPrivateProfileStringW(L"ModLoader", L"ModFolder", L"", named, MAX_PATH,
                                 global_modLoaderIniPath);
    if (named[0]) {
        const DWORD attributes = GetFileAttributesW(named);
        if (attributes != INVALID_FILE_ATTRIBUTES
            && (attributes & FILE_ATTRIBUTE_DIRECTORY)) {
            const DWORD length = GetFullPathNameW(named, room, out, nullptr);
            return length && length < room;
        }
    }
    wchar_t current[MAX_PATH];
    const DWORD length = GetCurrentDirectoryW(MAX_PATH, current);
    if (!length || length >= MAX_PATH) return 0;
    if (wcscat_s(current, MAX_PATH, current[length - 1] == L'\\' ? L"mods" : L"\\mods") != 0)
        return 0;
    const DWORD full = GetFullPathNameW(current, room, out, nullptr);
    return full && full < room;
}

static int isFolderLink(const wchar_t* path) {
    WIN32_FIND_DATAW entry;
    const HANDLE search = FindFirstFileExW(path, FindExInfoBasic, &entry,
                                           FindExSearchNameMatch, nullptr, 0);
    if (search == INVALID_HANDLE_VALUE) return 0;
    FindClose(search);
    return (entry.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
        && (entry.dwReserved0 == IO_REPARSE_TAG_SYMLINK
            || entry.dwReserved0 == IO_REPARSE_TAG_MOUNT_POINT);
}

static int ndModLoaderTakes(const wchar_t* path) {
    const wchar_t* slash = wcsrchr(path, L'\\');
    const wchar_t* name = slash ? slash + 1 : path;
    const wchar_t* dot = wcsrchr(name, L'.');
    if (!dot || dot == name || wcscmp(dot, packedNameEnd) != 0
        || wcscmp(name, ndModLoaderMergeName) == 0)
        return 0;
    wchar_t folder[MAX_PATH];
    wchar_t full[MAX_PATH];
    if (!ndModLoaderFolder(folder, MAX_PATH)) return 0;
    const DWORD fullLength = GetFullPathNameW(path, MAX_PATH, full, nullptr);
    if (!fullLength || fullLength >= MAX_PATH) return 0;
    size_t folderLength = wcslen(folder);
    while (folderLength && folder[folderLength - 1] == L'\\') --folderLength;
    if (!folderLength || folderLength >= fullLength
        || CompareStringOrdinal(full, (int)folderLength, folder, (int)folderLength, TRUE)
               != CSTR_EQUAL
        || full[folderLength] != L'\\')
        return 0;
    for (size_t at = folderLength + 1;;) {
        wchar_t* next = wcschr(full + at, L'\\');
        if (!next) return 1;
        *next = 0;
        const int passedOver = wcscmp(full + at, ndModLoaderSkippedFolder) == 0
                            || isFolderLink(full);
        *next = L'\\';
        if (passedOver) return 0;
        at = (size_t)(next - full) + 1;
    }
}

static void writeArchiveInLooseFilesLine(const char* folderName, const char* relative,
                                         int ndModLoaderMounts) {
    if (ndModLoaderMounts) {
#if LOADER_LOOSE_FILES_BETA_LINES
        writeLog(LOADER_TAG_LOOSE_FILES "%s\\%s is not used by the loader, but ND Mod "
                 "Loader mounts it: ND Mod Loader runs, and its own search of Mods "
                 "takes this archive, unless its safety checks refuse it", folderName,
                 relative);
#endif
        return;
    }
    writeLog(LOADER_TAG_LOOSE_FILES "%s\\%s is not used: an archive inside a "
             "loose-file mod cannot be mounted", folderName, relative);
}

static int holdArchiveLine(const char* folderName, char* relative, int taken) {
    if (global_heldArchiveLineCount == global_heldArchiveLineRoom) {
        const int room = global_heldArchiveLineRoom ? global_heldArchiveLineRoom * 2 : 8;
        HeldArchiveLine* more = (HeldArchiveLine*)realloc(
            global_heldArchiveLines, sizeof(HeldArchiveLine) * (size_t)room);
        if (!more) return 0;
        global_heldArchiveLines = more;
        global_heldArchiveLineRoom = room;
    }
    char* name = _strdup(folderName);
    if (!name) return 0;
    HeldArchiveLine* line = &global_heldArchiveLines[global_heldArchiveLineCount++];
    line->folderName = name;
    line->relative = relative;
    line->taken = taken;
    return 1;
}

static int ndModLoaderRunsNow() {
    wchar_t found[MAX_PATH];
    return findNdModLoader(0, found, MAX_PATH) != ndModLoaderAbsent;
}

static void noteArchiveInLooseFiles(const LooseFolder* folder, const wchar_t* relative) {
    char* text = utf8Copy(relative);
    const char* shown = text ? text : "(path not readable)";
    if (inPartOne()) {
        writeArchiveInLooseFilesLine(folder->name, shown, 0);
        free(text);
        return;
    }
    wchar_t path[MAX_PATH];
    const int taken = _snwprintf_s(path, MAX_PATH, _TRUNCATE, L"%s\\%s", folder->path,
                                   relative) >= 0
                   && ndModLoaderTakes(path);
    if (global_archiveHookPlaced && text && holdArchiveLine(folder->name, text, taken))
        return;
    writeArchiveInLooseFilesLine(folder->name, shown, taken && ndModLoaderRunsNow());
    free(text);
}

static void writeHeldArchiveLines(int ndModLoaderRuns) {
    if (InterlockedExchange(&global_heldArchiveLinesWritten, 1)) return;
    for (int i = 0; i < global_heldArchiveLineCount; ++i) {
        HeldArchiveLine* line = &global_heldArchiveLines[i];
        writeArchiveInLooseFilesLine(line->folderName, line->relative,
                                     ndModLoaderRuns && line->taken);
        free(line->folderName);
        free(line->relative);
    }
    free(global_heldArchiveLines);
    global_heldArchiveLines = nullptr;
    global_heldArchiveLineCount = 0;
    global_heldArchiveLineRoom = 0;
}

static void writeHeldArchiveLinesWhenPacked() {
    InterlockedExchange(&global_heldArchiveLinesDue, 1);
    if (global_packingFinished) writeHeldArchiveLines(ndModLoaderRunsNow());
}

static int addPackFile(LooseFolder* folder, const wchar_t* relative, uint64_t size,
                       const FILETIME* time) {
    if (folder->fileCount == folder->fileRoom) {
        const int room = folder->fileRoom ? folder->fileRoom * 2 : 64;
        PackFile* more = (PackFile*)realloc(folder->files, sizeof(PackFile) * (size_t)room);
        if (!more) return 0;
        folder->files = more;
        folder->fileRoom = room;
    }
    PackFile* file = &folder->files[folder->fileCount];
    memset(file, 0, sizeof(*file));
    file->relative = _wcsdup(relative);
    file->recordName = utf8Copy(relative);
    file->gameName = utf8Copy(relative + folder->skip);
    if (!file->relative || !file->recordName || !file->gameName) {
        free(file->relative);
        free(file->recordName);
        free(file->gameName);
        return 0;
    }
    slashesToForward(file->gameName);
    file->folder = folder;
    file->size = size;
    file->time = *time;
    ++folder->fileCount;
    return 1;
}

static int dataFolderHolds(const wchar_t* name) {
    wchar_t* path = pathFromParts(global_dataFolderWide, name, 0, nullptr);
    const int held = path && fileFactsOf(path, nullptr, nullptr);
    free(path);
    return held;
}

static int movieFolderHoldsFile(const LooseFolder* folder, const wchar_t* relative) {
    wchar_t path[MAX_PATH];
    const int made = _snwprintf_s(path, MAX_PATH, _TRUNCATE, L"%s\\%s", folder->path, relative);
    DWORD error = 0;
    return made >= 0 && folderHoldsFile(path, (size_t)made, MAX_PATH, &error);
}

static void listFolderFiles(LooseFolder* folder, const wchar_t* relative) {
    const char* failed = nullptr;
    wchar_t* here = relative[0] ? pathFromParts(folder->path, relative, 0, &failed)
                                : _wcsdup(folder->path);
    wchar_t* pattern = here ? pathFromParts(here, L"*", 0, &failed) : nullptr;
    free(here);
    if (!pattern) {
        setPackFailure(folder, failed ? failed : noMemoryReason, ERROR_SUCCESS);
        return;
    }
    WIN32_FIND_DATAW entry;
    const HANDLE search = FindFirstFileExW(pattern, FindExInfoBasic, &entry,
                                           FindExSearchNameMatch, nullptr, 0);
    const DWORD searchError = GetLastError();
    free(pattern);
    if (search == INVALID_HANDLE_VALUE) {
        if (searchError != ERROR_FILE_NOT_FOUND && searchError != ERROR_PATH_NOT_FOUND)
            setPackFailure(folder, "a folder in it could not be searched", searchError);
        return;
    }
    do {
        const wchar_t* name = entry.cFileName;
        if (wcscmp(name, L".") == 0 || wcscmp(name, L"..") == 0) continue;
        wchar_t* child = relativeChild(relative, name);
        if (!child) {
            setPackFailure(folder, noMemoryReason, ERROR_SUCCESS);
            break;
        }
        const size_t fullLength = wcslen(folder->path) + 1 + wcslen(child);
        const wchar_t* rest = child + folder->skip;
        if (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            const int isLink = (entry.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
                            && entry.dwReserved0 == IO_REPARSE_TAG_SYMLINK;
            if (!isLink) {
                if (!inPartOne() && wideNamesMatch(rest, movieFolderName)) {
                    if (movieFolderHoldsFile(folder, child)) folder->holdsFile = 1;
                } else if (fullLength >= LOADER_PACK_PATH_MOST - 1) {
                    noteFileTooLong(folder, child, fullLength);
                } else {
                    listFolderFiles(folder, child);
                }
            }
            free(child);
            continue;
        }
        if (nameEndsWith(name, L".new") || isVortexMarker(name)) {
            free(child);
            continue;
        }
        if (nameEndsWith(name, packedNameEnd)) {
            noteArchiveInLooseFiles(folder, child);
            free(child);
            continue;
        }
        if (fullLength >= LOADER_PACK_PATH_MOST) {
            noteFileTooLong(folder, child, fullLength);
            free(child);
            continue;
        }
        if (!folder->isSharedEdits && !wcschr(child, L'\\') && !dataFolderHolds(name)) {
            free(child);
            continue;
        }
        wchar_t* full = pathFromParts(folder->path, child, 0, nullptr);
        uint64_t size = 0;
        FILETIME time;
        memset(&time, 0, sizeof(time));
        if (!full) {
            setPackFailure(folder, noMemoryReason, ERROR_SUCCESS);
        } else if (fileFactsOf(full, &size, &time)) {
            if (addPackFile(folder, child, size, &time)) folder->holdsFile = 1;
            else setPackFailure(folder, noMemoryReason, ERROR_SUCCESS);
        }
        free(full);
        free(child);
    } while (!folder->failed && FindNextFileW(search, &entry));
    FindClose(search);
}

static int comparePackRecordNames(const void* pa, const void* pb) {
    return strcmp(((const PackFile*)pa)->recordName, ((const PackFile*)pb)->recordName);
}

static int comparePackGameNames(const void* pa, const void* pb) {
    return strcmp((*(PackFile* const*)pa)->gameName, (*(PackFile* const*)pb)->gameName);
}

static int comparePackSlots(const void* pa, const void* pb) {
    return memcmp(((const PackSlot*)pa)->hash, ((const PackSlot*)pb)->hash, 16);
}

static int compareLooseFolderNames(const void* pa, const void* pb) {
    return compareFileNames(((const LooseFolder*)pa)->wideName,
                            ((const LooseFolder*)pb)->wideName);
}

static LooseFolder* addLooseFolder(PackRun* run, const wchar_t* path, const wchar_t* name,
                                   int isSharedEdits) {
    if (run->folderCount == run->folderRoom) {
        const int room = run->folderRoom ? run->folderRoom * 2 : 16;
        LooseFolder* more = (LooseFolder*)realloc(run->folders, sizeof(LooseFolder) * (size_t)room);
        if (!more) return nullptr;
        run->folders = more;
        run->folderRoom = room;
    }
    LooseFolder* folder = &run->folders[run->folderCount];
    memset(folder, 0, sizeof(*folder));
    folder->path = _wcsdup(path);
    folder->wideName = _wcsdup(name);
    folder->name = utf8Copy(name);
    if (!folder->path || !folder->wideName || !folder->name) {
        free(folder->path);
        free(folder->wideName);
        free(folder->name);
        return nullptr;
    }
    folder->isSharedEdits = isSharedEdits;
    wchar_t archive[MAX_PATH];
    const int made = _snwprintf_s(archive, MAX_PATH, _TRUNCATE, L"%s\\disabled\\%s%s%s",
                                  global_ownFolderWide, packedNameBegin, name, packedNameEnd);
    if (made >= 0) folder->archivePath = _wcsdup(archive);
    if (made < 0)
        setPackFailure(folder, "the path of its archive would be longer than 259 characters",
                       ERROR_SUCCESS);
    else if (!folder->archivePath)
        setPackFailure(folder, noMemoryReason, ERROR_SUCCESS);
    ++run->folderCount;
    return folder;
}

static void listLooseFolders(PackRun* run) {
    wchar_t pattern[MAX_PATH];
    if (_snwprintf_s(pattern, MAX_PATH, _TRUNCATE, L"%s\\%s\\*", global_modsFolderWide,
                     looseFilesName) < 0)
        return;
    WIN32_FIND_DATAW entry;
    const HANDLE search = FindFirstFileExW(pattern, FindExInfoBasic, &entry,
                                           FindExSearchNameMatch, nullptr, 0);
    const DWORD searchError = GetLastError();
    if (search == INVALID_HANDLE_VALUE) {
        if (searchError != ERROR_FILE_NOT_FOUND && searchError != ERROR_PATH_NOT_FOUND) {
            char words[768];
            windowsErrorTextUtf8(searchError, words, sizeof(words));
            writeLog(LOADER_TAG_LOOSE_FILES "Mods\\%ls could not be searched, so no loose-file "
                     "mod is served (Windows error %lu: %s)", looseFilesName, searchError, words);
        }
    } else {
        do {
            if (!(entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                || wcscmp(entry.cFileName, L".") == 0 || wcscmp(entry.cFileName, L"..") == 0
                || wideNamesMatch(entry.cFileName, sharedEditsName))
                continue;
            wchar_t path[MAX_PATH];
            char* name = utf8Copy(entry.cFileName);
            if (_snwprintf_s(path, MAX_PATH, _TRUNCATE, L"%s\\%s\\%s", global_modsFolderWide,
                             looseFilesName, entry.cFileName) < 0) {
                writeLog(LOADER_TAG_LOOSE_FILES "%s could not be packed: its path is longer than "
                         "259 characters", name ? name : "a folder");
            } else if (!addLooseFolder(run, path, entry.cFileName, 0)) {
                writeLog(LOADER_TAG_LOOSE_FILES "%s could not be packed: no memory was left",
                         name ? name : "a folder");
            }
            free(name);
        } while (FindNextFileW(search, &entry));
        FindClose(search);
    }
    if (run->folderCount > 1)
        qsort(run->folders, (size_t)run->folderCount, sizeof(LooseFolder),
              compareLooseFolderNames);
    if (folderExists(global_sharedEditsFolder)) {
        LooseFolder* shared = addLooseFolder(run, global_sharedEditsFolder, sharedEditsName, 1);
        if (shared) shared->skip = wcslen(dataFolderRelative) + 1;
        else writeLog(LOADER_TAG_LOOSE_FILES "%s could not be packed: no memory was left",
                      sharedEditsLine);
    }
}

static void readLooseRecord(PackRun* run) {
    wchar_t path[MAX_PATH];
    if (_snwprintf_s(path, MAX_PATH, _TRUNCATE, L"%s\\%s", global_ownFolderWide,
                     looseRecordFileNameWide) < 0)
        return;
    DWORD length = 0, error = ERROR_SUCCESS;
    char* text = readFileTextWide(path, &length, &error);
    if (!text) {
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) {
            char words[768];
            windowsErrorTextUtf8(error, words, sizeof(words));
            writeLog(LOADER_TAG_LOOSE_FILES "%s could not be read, so every folder is packed "
                     "again (Windows error %lu: %s)", looseRecordFileName, error, words);
            run->recordChanged = 1;
        }
        return;
    }
    run->recordText = text;
    char* at = text;
    char* const end = text + length;
    int section = -1;
    while (at < end) {
        char* first = at;
        while (at < end && *at != '\r' && *at != '\n') ++at;
        char* last = at;
        while (at < end && (*at == '\r' || *at == '\n')) ++at;
        if (first == last) continue;
        *last = 0;
        if (*first == '[' && last[-1] == ']') {
            last[-1] = 0;
            section = -1;
            if (run->sectionCount == run->sectionRoom) {
                const int room = run->sectionRoom ? run->sectionRoom * 2 : 16;
                RecordSection* more = (RecordSection*)realloc(
                    run->sections, sizeof(RecordSection) * (size_t)room);
                if (!more) {
                    run->recordChanged = 1;
                    continue;
                }
                run->sections = more;
                run->sectionRoom = room;
            }
            RecordSection* made = &run->sections[run->sectionCount];
            memset(made, 0, sizeof(*made));
            made->name = first + 1;
            section = run->sectionCount++;
            continue;
        }
        if (section < 0) continue;
        RecordSection* current = &run->sections[section];
        char* equals = strrchr(first, '=');
        char* comma = equals ? strchr(equals + 1, ',') : nullptr;
        if (!comma) {
            current->damaged = 1;
            continue;
        }
        *equals = 0;
        *comma = 0;
        if (current->count == current->room) {
            const int room = current->room ? current->room * 2 : 64;
            RecordFile* more = (RecordFile*)realloc(current->files,
                                                    sizeof(RecordFile) * (size_t)room);
            if (!more) {
                current->damaged = 1;
                continue;
            }
            current->files = more;
            current->room = room;
        }
        RecordFile* file = &current->files[current->count++];
        memset(file, 0, sizeof(*file));
        file->name = first;
        file->size = _strtoui64(equals + 1, nullptr, 10);
        if (!timeFromText(comma + 1, &file->time)) current->damaged = 1;
    }
}

static RecordSection* findRecordSection(PackRun* run, const char* name) {
    for (int i = 0; i < run->sectionCount; ++i)
        if (sameFileName(run->sections[i].name, name)) return &run->sections[i];
    return nullptr;
}

static int listMatchesSection(const LooseFolder* folder, const RecordSection* section) {
    if (section->damaged || section->count != folder->fileCount) return 0;
    for (int i = 0; i < folder->fileCount; ++i) {
        const PackFile* file = &folder->files[i];
        const RecordFile* kept = &section->files[i];
        if (strcmp(file->recordName, kept->name) != 0 || file->size != kept->size
            || CompareFileTime(&file->time, &kept->time) != 0)
            return 0;
    }
    return 1;
}

static int packedEntryCount(const wchar_t* path) {
    ArchiveReader reader;
    char reason[256];
    const int opened = openArchive(path, &reader, reason, sizeof(reason));
    const int count = opened ? (int)reader.archive.entryCount : -1;
    closeArchive(&reader);
    return count;
}

static void noteFolderUnchanged(const LooseFolder* folder) {
#if LOADER_LOOSE_FILES_BETA_LINES
    writeLog(LOADER_TAG_LOOSE_FILES "%s: nothing changed since it was last packed, so it was "
             "not packed again", folder->name);
#else
    (void)folder;
#endif
}

static void decideFolder(PackRun* run, LooseFolder* folder) {
    if (folder->failed) return;
    RecordSection* section = findRecordSection(run, folder->name);
    if (!folder->fileCount) return;
    if (section) section->matched = 1;
    qsort(folder->files, (size_t)folder->fileCount, sizeof(PackFile), comparePackRecordNames);
    if (section && listMatchesSection(folder, section)) {
        const int entries = packedEntryCount(folder->archivePath);
        if (entries >= 1) {
            folder->served = entries > 1;
            folder->packedCount = entries - 1;
            noteFolderUnchanged(folder);
            return;
        }
    }
    folder->needsPack = 1;
}

static int gatherPendingFiles(PackRun* run) {
    size_t total = 0;
    for (int i = 0; i < run->folderCount; ++i)
        if (run->folders[i].needsPack && !run->folders[i].failed)
            total += (size_t)run->folders[i].fileCount;
    if (!total) return 1;
    run->pending = (PackFile**)malloc(sizeof(PackFile*) * total);
    if (!run->pending) {
        for (int i = 0; i < run->folderCount; ++i)
            if (run->folders[i].needsPack)
                setPackFailure(&run->folders[i], noMemoryReason, ERROR_SUCCESS);
        return 0;
    }
    for (int i = 0; i < run->folderCount; ++i) {
        LooseFolder* folder = &run->folders[i];
        if (!folder->needsPack || folder->failed) continue;
        for (int k = 0; k < folder->fileCount; ++k) {
            md5(folder->files[k].gameName, strlen(folder->files[k].gameName),
                folder->files[k].hash);
            run->pending[run->pendingCount++] = &folder->files[k];
        }
    }
    return 1;
}

static int sortedEntryOf(const PsarArchive* archive, const uint8_t* digest, uint32_t* index) {
    if (!(archive->flags & psarSortedTable)) {
        for (uint32_t i = 1; i < archive->entryCount; ++i)
            if (memcmp(archive->table + (size_t)i * archive->entrySize, digest, 16) == 0) {
                *index = i;
                return 1;
            }
        return 0;
    }
    uint32_t low = 1, high = archive->entryCount;
    while (low < high) {
        const uint32_t middle = low + (high - low) / 2;
        const int order = memcmp(archive->table + (size_t)middle * archive->entrySize, digest, 16);
        if (!order) {
            *index = middle;
            return 1;
        }
        if (order < 0) low = middle + 1;
        else high = middle;
    }
    return 0;
}

static int gameTableHolds(const PsarArchive* archive, const char* name, const uint8_t* hash,
                          uint32_t* index) {
    if (archive->flags & (psarIgnoreCase | psarAbsolutePaths))
        return tableIndexOf(archive, name, index);
    uint8_t digest[16];
    if (!hash) {
        md5(name, strlen(name), digest);
        hash = digest;
    }
    return sortedEntryOf(archive, hash, index);
}

static int fileEqualsEntry(PackFile* file, const PsarArchive* archive, uint32_t index) {
    uint32_t firstBlock = 0;
    uint64_t length = 0, place = 0;
    psarEntry(archive, index, &firstBlock, &length, &place);
    if (length != file->size || entryCannotBeRead(archive)) return 0;
    if (!length) return 1;
    const uint64_t began = microsecondsNow();
    wchar_t* path = pathFromParts(file->folder->path, file->relative, 0, nullptr);
    const HANDLE in = path ? CreateFileW(path, GENERIC_READ,
                                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                         nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)
                           : INVALID_HANDLE_VALUE;
    free(path);
    if (in == INVALID_HANDLE_VALUE) return 0;
    EntryWalk walk;
    beginEntryWalk(&walk, archive, index);
    uint8_t* buffer = nullptr;
    uint32_t bufferRoom = 0;
    int same = 1;
    const uint8_t* data = nullptr;
    uint32_t bytes = 0;
    while (same && nextEntryBlock(&walk, &data, &bytes)) {
        DWORD got = 0;
        same = walkRoom(&buffer, &bufferRoom, bytes) && ReadFile(in, buffer, bytes, &got, nullptr)
            && got == bytes && memcmp(buffer, data, bytes) == 0;
    }
    if (walk.failed) same = 0;
    endEntryWalk(&walk);
    free(buffer);
    CloseHandle(in);
    file->folder->tookMicroseconds += microsecondsNow() - began;
    return same;
}

static int filesAreEqual(PackFile* file, const wchar_t* other) {
    const uint64_t began = microsecondsNow();
    wchar_t* path = pathFromParts(file->folder->path, file->relative, 0, nullptr);
    const int same = path && pathsHoldSameBytes(path, other);
    free(path);
    file->folder->tookMicroseconds += microsecondsNow() - began;
    return same;
}

static void matchFilesInArchive(PackRun* run, const GameArchive* archive) {
    int any = 0;
    for (int i = 0; i < run->pendingCount && !any; ++i)
        any = !run->pending[i]->resolved
           && nameUnderMount(archive, run->pending[i]->gameName, 0) != nullptr;
    if (!any) return;
    ArchiveReader reader;
    char reason[512];
    if (openArchive(archive->path, &reader, reason, sizeof(reason))
        && readPsarTable(&reader.archive, reason, sizeof(reason))) {
        for (int i = 0; i < run->pendingCount; ++i) {
            PackFile* file = run->pending[i];
            if (file->resolved) continue;
            const char* name = nameUnderMount(archive, file->gameName, 0);
            if (!name) continue;
            uint32_t index = 0;
            if (!gameTableHolds(&reader.archive, name, name == file->gameName ? file->hash : nullptr,
                                &index))
                continue;
            file->resolved = 1;
            file->identical = fileEqualsEntry(file, &reader.archive, index);
        }
    }
    closeArchive(&reader);
}

static void respellFromDisk(PackFile* file, const wchar_t* disk) {
    const HANDLE opened = CreateFileW(disk, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                      nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (opened == INVALID_HANDLE_VALUE) return;
    wchar_t* wide = wideOfUtf8(file->gameName);
    const DWORD room = 32768;
    wchar_t* final = (wchar_t*)malloc(sizeof(wchar_t) * room);
    if (wide && final) {
        const DWORD length = GetFinalPathNameByHandleW(opened, final, room,
                                                       FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
        const size_t wanted = wcslen(wide);
        if (length && length < room && wanted < length) {
            slashesToBack(wide);
            const wchar_t* tail = final + length - wanted;
            if (wideNamesMatch(tail, wide)) {
                char* spelled = utf8Copy(tail);
                if (spelled) {
                    slashesToForward(spelled);
                    free(file->gameName);
                    file->gameName = spelled;
                }
            }
        }
    }
    free(wide);
    free(final);
    CloseHandle(opened);
}

static void matchFilesOnDisk(PackRun* run) {
    for (int i = 0; i < run->pendingCount; ++i) {
        PackFile* file = run->pending[i];
        if (file->resolved || gamePathIsOpaque(file->gameName)) continue;
        wchar_t* rest = wideOfUtf8(file->gameName);
        if (!rest) continue;
        slashesToBack(rest);
        wchar_t* disk = pathFromParts(global_dataFolderWide, rest, 0, nullptr);
        free(rest);
        uint64_t size = 0;
        if (disk && fileFactsOf(disk, &size, nullptr)) {
            file->resolved = 1;
            file->identical = size == file->size && filesAreEqual(file, disk);
            respellFromDisk(file, disk);
        }
        free(disk);
    }
}

static void loweredDigest(const char* text, size_t length, uint8_t digest[16]) {
    char lowered[1024];
    if (length >= sizeof(lowered)) {
        memset(digest, 0, 16);
        return;
    }
    for (size_t i = 0; i < length; ++i) lowered[i] = lowerLetter(text[i]);
    md5(lowered, length, digest);
}

static int compareLoweredNames(const void* pa, const void* pb) {
    return memcmp(pa, pb, 16);
}

static void matchNameInManifest(const GameArchive* archive, const PsarArchive* table, const char* name,
                                LoweredName* list, int count) {
    char full[1024];
    const int made = archive->mount[0]
                   ? formatInto(full, sizeof(full), "%s/%s", archive->mount, name)
                   : formatInto(full, sizeof(full), "%s", name);
    if (!made) return;
    LoweredName key;
    loweredDigest(full, strlen(full), key.hash);
    const LoweredName* hit = (const LoweredName*)bsearch(&key, list, (size_t)count,
                                                         sizeof(LoweredName), compareLoweredNames);
    if (!hit) return;
    while (hit > list && memcmp(hit[-1].hash, key.hash, 16) == 0) --hit;
    for (; hit < list + count && memcmp(hit->hash, key.hash, 16) == 0; ++hit) {
        PackFile* file = hit->file;
        if (file->resolved) continue;
        char* spelled = _strdup(full);
        if (!spelled) continue;
        free(file->gameName);
        file->gameName = spelled;
        file->resolved = 1;
        uint32_t index = 0;
        file->identical = tableIndexOf(table, name, &index) && fileEqualsEntry(file, table, index);
    }
}

static void matchCapitalsInArchive(const GameArchive* archive, LoweredName* list, int count) {
    int any = 0;
    for (int i = 0; i < count && !any; ++i)
        any = !list[i].file->resolved
           && nameUnderMount(archive, list[i].file->gameName, 1) != nullptr;
    if (!any) return;
    ArchiveReader reader;
    char reason[512];
    if (openArchive(archive->path, &reader, reason, sizeof(reason))
        && readPsarTable(&reader.archive, reason, sizeof(reason))) {
        uint32_t length = 0;
        uint8_t* text = readPsarEntry(&reader.archive, 0, &length);
        uint32_t at = 0;
        while (text && at < length) {
            while (at < length && (!text[at] || text[at] == '\n' || text[at] == '\r')) ++at;
            const uint32_t first = at;
            while (at < length && text[at] && text[at] != '\n' && text[at] != '\r') ++at;
            if (at == first) break;
            text[at] = 0;
            matchNameInManifest(archive, &reader.archive, (const char*)text + first, list, count);
            ++at;
        }
        free(text);
    }
    closeArchive(&reader);
}

static void matchCapitals(PackRun* run) {
    int count = 0;
    for (int i = 0; i < run->pendingCount; ++i)
        if (!run->pending[i]->resolved) ++count;
    if (!count) return;
    LoweredName* list = (LoweredName*)malloc(sizeof(LoweredName) * (size_t)count);
    if (!list) return;
    int used = 0;
    for (int i = 0; i < run->pendingCount; ++i) {
        PackFile* file = run->pending[i];
        if (file->resolved) continue;
        loweredDigest(file->gameName, strlen(file->gameName), list[used].hash);
        list[used++].file = file;
    }
    qsort(list, (size_t)used, sizeof(LoweredName), compareLoweredNames);
    for (int pass = 0; pass < 2; ++pass)
        for (int i = 0; i < global_gameArchiveCount; ++i) {
            const GameArchive* archive = &global_gameArchives[i];
            if ((pass == 0) != (archive->mount[0] != 0)) continue;
            matchCapitalsInArchive(archive, list, used);
        }
    free(list);
}

static void compareWithTheGame(PackRun* run) {
    if (!run->pendingCount) return;
    for (int pass = 0; pass < 2; ++pass)
        for (int i = 0; i < global_gameArchiveCount; ++i) {
            const GameArchive* archive = &global_gameArchives[i];
            if ((pass == 0) != (archive->mount[0] != 0)) continue;
            matchFilesInArchive(run, archive);
        }
    matchFilesOnDisk(run);
    matchCapitals(run);
}

static void putBig32(uint8_t* at, uint32_t value) {
    at[0] = (uint8_t)(value >> 24);
    at[1] = (uint8_t)(value >> 16);
    at[2] = (uint8_t)(value >> 8);
    at[3] = (uint8_t)value;
}

static void putBig40(uint8_t* at, uint64_t value) {
    at[0] = (uint8_t)(value >> 32);
    at[1] = (uint8_t)(value >> 24);
    at[2] = (uint8_t)(value >> 16);
    at[3] = (uint8_t)(value >> 8);
    at[4] = (uint8_t)value;
}

static uint64_t blocksOfLength(uint64_t length) {
    return length ? (length + LOADER_PACK_BLOCK_BYTES - 1) / LOADER_PACK_BLOCK_BYTES : 1;
}

static uint8_t* addBlockSizes(uint8_t* at, uint64_t length) {
    const uint64_t blocks = blocksOfLength(length);
    for (uint64_t i = 0; i + 1 < blocks; ++i) {
        *at++ = 0;
        *at++ = 0;
    }
    const uint32_t last = (uint32_t)(length % LOADER_PACK_BLOCK_BYTES);
    *at++ = (uint8_t)(last >> 8);
    *at++ = (uint8_t)last;
    return at;
}

static void leaveOutBusyFile(LooseFolder* folder, PackFile* file) {
    file->busy = 1;
    folder->foundBusy = 1;
    writeLog(LOADER_TAG_LOOSE_FILES "%s: %s is left out of the archive packed at this start: a "
             "mod holds it or is changing it, so it reaches the game when that mod closes it or "
             "at the next start", folder->name, file->recordName);
}

static DWORD appendPackFile(HANDLE out, LooseFolder* folder, PackFile* file, uint8_t* buffer) {
    wchar_t* path = file->held ? nullptr : pathFromParts(folder->path, file->relative, 0, nullptr);
    if (!file->held && !path) {
        setPackFailure(folder, noMemoryReason, ERROR_SUCCESS);
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    char what[MAX_PATH * 3 + 64];
    const HANDLE in = file->held
        ? file->held
        : CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                      nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD error = in == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
    free(path);
    if (error != ERROR_SUCCESS) {
        if (folder->isSharedEdits && error == ERROR_SHARING_VIOLATION) {
            leaveOutBusyFile(folder, file);
            return error;
        }
        formatInto(what, sizeof(what), "%s could not be read", file->recordName);
        setPackFailure(folder, what, error);
        return error;
    }
    LARGE_INTEGER size = {};
    if (!GetFileSizeEx(in, &size)) {
        error = GetLastError();
        formatInto(what, sizeof(what), "%s could not be read", file->recordName);
        setPackFailure(folder, what, error);
    } else if ((uint64_t)size.QuadPart != file->size) {
        error = ERROR_FILE_CORRUPT;
        if (folder->isSharedEdits) {
            leaveOutBusyFile(folder, file);
        } else {
            formatInto(what, sizeof(what), "%s changed while the folder was being packed",
                       file->recordName);
            setPackFailure(folder, what, ERROR_SUCCESS);
        }
    }
    uint64_t left = file->size;
    while (error == ERROR_SUCCESS && left) {
        const DWORD want = left < LOADER_STORE_CHUNK_BYTES ? (DWORD)left : LOADER_STORE_CHUNK_BYTES;
        DWORD got = 0;
        if (!ReadFile(in, buffer, want, &got, nullptr)) {
            error = GetLastError();
            if (folder->isSharedEdits && error == ERROR_SHARING_VIOLATION) {
                leaveOutBusyFile(folder, file);
                break;
            }
            formatInto(what, sizeof(what), "%s could not be read", file->recordName);
            setPackFailure(folder, what, error);
            break;
        }
        if (got != want) {
            error = ERROR_FILE_CORRUPT;
            if (folder->isSharedEdits) {
                leaveOutBusyFile(folder, file);
                break;
            }
            formatInto(what, sizeof(what), "%s changed while the folder was being packed",
                       file->recordName);
            setPackFailure(folder, what, ERROR_SUCCESS);
            break;
        }
        error = writeAll(out, buffer, got);
        if (error != ERROR_SUCCESS) {
            setPackFailure(folder, "its archive could not be written", error);
            break;
        }
        left -= got;
    }
    if (!file->held) CloseHandle(in);
    return error;
}

static int writePackedArchive(LooseFolder* folder) {
    PackFile** order = (PackFile**)malloc(sizeof(PackFile*) * ((size_t)folder->fileCount + 1));
    if (!order) {
        setPackFailure(folder, noMemoryReason, ERROR_SUCCESS);
        return 0;
    }
    uint32_t served = 0;
    folder->leftOut = 0;
    for (int i = 0; i < folder->fileCount; ++i) {
        if (folder->files[i].busy) continue;
        if (folder->files[i].identical) ++folder->leftOut;
        else order[served++] = &folder->files[i];
    }
    if (served > 1) qsort(order, served, sizeof(PackFile*), comparePackGameNames);
    uint32_t kept = 0;
    for (uint32_t i = 0; i < served; ++i) {
        if (kept && strcmp(order[kept - 1]->gameName, order[i]->gameName) == 0) continue;
        order[kept++] = order[i];
    }
    served = kept;
    uint64_t manifestLength = 0;
    for (uint32_t i = 0; i < served; ++i)
        manifestLength += strlen(order[i]->gameName) + (i ? 1 : 0);
    uint64_t blocks = blocksOfLength(manifestLength);
    for (uint32_t i = 0; i < served; ++i) {
        order[i]->firstBlock = (uint32_t)blocks;
        blocks += blocksOfLength(order[i]->size);
    }
    const uint64_t tableBytes = (uint64_t)(served + 1) * LOADER_PACK_ENTRY_BYTES + blocks * 2;
    if (tableBytes > archiveReadMostBytes || manifestLength > archiveReadMostBytes) {
        setPackFailure(folder, "its table of contents would be larger than the 10 MB the loader "
                               "reads", ERROR_SUCCESS);
        free(order);
        return 0;
    }
    const uint32_t tableEnd = (uint32_t)(32 + tableBytes);
    uint64_t place = (uint64_t)tableEnd + manifestLength;
    for (uint32_t i = 0; i < served; ++i) {
        order[i]->place = place;
        place += order[i]->size;
    }
    if (place >> 40) {
        setPackFailure(folder, "its archive would be larger than the format holds", ERROR_SUCCESS);
        free(order);
        return 0;
    }
    uint8_t* front = (uint8_t*)malloc((size_t)tableEnd + (size_t)manifestLength + 1);
    PackSlot* slots = (PackSlot*)malloc(sizeof(PackSlot) * ((size_t)served + 1));
    uint8_t* buffer = (uint8_t*)malloc(LOADER_STORE_CHUNK_BYTES);
    wchar_t* temporary = wideWithEnding(folder->archivePath, L".new");
    wchar_t* newPath = temporary ? pathFromParts(temporary, nullptr, 0, nullptr) : nullptr;
    wchar_t* finalPath = pathFromParts(folder->archivePath, nullptr, 0, nullptr);
    int done = 0;
    if (!front || !slots || !buffer || !newPath || !finalPath) {
        setPackFailure(folder, noMemoryReason, ERROR_SUCCESS);
    } else {
        memcpy(front, "PSAR", 4);
        putBig32(front + 4, LOADER_PACK_VERSION);
        memcpy(front + 8, "zlib", 4);
        putBig32(front + 12, tableEnd);
        putBig32(front + 16, LOADER_PACK_ENTRY_BYTES);
        putBig32(front + 20, served + 1);
        putBig32(front + 24, LOADER_PACK_BLOCK_BYTES);
        putBig32(front + 28, LOADER_PACK_FLAGS);
        uint8_t* entry = front + 32;
        memset(entry, 0, LOADER_PACK_ENTRY_BYTES);
        putBig40(entry + 20, manifestLength);
        putBig40(entry + 25, tableEnd);
        for (uint32_t i = 0; i < served; ++i) {
            md5(order[i]->gameName, strlen(order[i]->gameName), slots[i].hash);
            slots[i].index = i;
        }
        qsort(slots, served, sizeof(PackSlot), comparePackSlots);
        for (uint32_t i = 0; i < served; ++i) {
            entry += LOADER_PACK_ENTRY_BYTES;
            const PackFile* file = order[slots[i].index];
            memcpy(entry, slots[i].hash, 16);
            putBig32(entry + 16, file->firstBlock);
            putBig40(entry + 20, file->size);
            putBig40(entry + 25, file->place);
        }
        uint8_t* sizes = addBlockSizes(entry + LOADER_PACK_ENTRY_BYTES, manifestLength);
        for (uint32_t i = 0; i < served; ++i) sizes = addBlockSizes(sizes, order[i]->size);
        uint8_t* names = front + tableEnd;
        for (uint32_t i = 0; i < served; ++i) {
            if (i) *names++ = 0;
            const size_t length = strlen(order[i]->gameName);
            memcpy(names, order[i]->gameName, length);
            names += length;
        }
        const HANDLE out = CreateFileW(newPath, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                       FILE_ATTRIBUTE_NORMAL, nullptr);
        DWORD error = out == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
        if (error == ERROR_SUCCESS) {
            error = writeAll(out, front, tableEnd + (DWORD)manifestLength);
            if (error != ERROR_SUCCESS)
                setPackFailure(folder, "its archive could not be written", error);
            for (uint32_t i = 0; i < served && error == ERROR_SUCCESS; ++i)
                error = appendPackFile(out, folder, order[i], buffer);
            if (error == ERROR_SUCCESS && !FlushFileBuffers(out)) {
                error = GetLastError();
                setPackFailure(folder, "its archive could not be written", error);
            }
            if (!CloseHandle(out) && error == ERROR_SUCCESS) {
                error = GetLastError();
                setPackFailure(folder, "its archive could not be written", error);
            }
            if (error == ERROR_SUCCESS
                && !MoveFileExW(newPath, finalPath, MOVEFILE_REPLACE_EXISTING)) {
                error = GetLastError();
                setPackFailure(folder, "its archive could not be moved into place", error);
            }
            if (error != ERROR_SUCCESS) DeleteFileW(newPath);
            done = error == ERROR_SUCCESS;
        } else {
            setPackFailure(folder, "its archive could not be written", error);
        }
    }
    if (done) {
        folder->served = served > 0;
        folder->packedCount = (int)served;
    }
    free(order);
    free(front);
    free(slots);
    free(buffer);
    free(temporary);
    free(newPath);
    free(finalPath);
    return done;
}

static void notePackedFolder(const LooseFolder* folder) {
#if LOADER_LOOSE_FILES_BETA_LINES
    writeLog(LOADER_TAG_LOOSE_FILES "%s: %d files packed, %d left out as identical to the "
             "game's, in %llu ms", folder->name, folder->packedCount, folder->leftOut,
             (unsigned long long)(folder->tookMicroseconds / 1000));
#else
    (void)folder;
#endif
}

static void noteArchiveDeleted(const wchar_t* name, DWORD error, const char* why) {
    char* text = utf8Copy(name);
    if (error == ERROR_SUCCESS) {
#if LOADER_LOOSE_FILES_BETA_LINES
        writeLog(LOADER_TAG_LOOSE_FILES "%s was deleted: %s", text ? text : "an archive", why);
#else
        (void)why;
#endif
    } else {
        char words[768];
        windowsErrorTextUtf8(error, words, sizeof(words));
        writeLog(LOADER_TAG_LOOSE_FILES "%s could not be deleted, though %s (Windows error %lu: %s)",
                 text ? text : "an archive", why, error, words);
    }
    free(text);
}

static int packedFolderIsKept(const PackRun* run, const wchar_t* folderName) {
    for (int i = 0; i < run->folderCount; ++i) {
        const LooseFolder* folder = &run->folders[i];
        if (wideNamesMatch(folder->wideName, folderName)
            && (folder->fileCount || folder->failed))
            return 1;
    }
    return 0;
}

static void clearOldPackedArchives(const PackRun* run) {
    wchar_t pattern[MAX_PATH];
    if (_snwprintf_s(pattern, MAX_PATH, _TRUNCATE, L"%s\\disabled\\%s*", global_ownFolderWide,
                     packedNameBegin) < 0)
        return;
    WIN32_FIND_DATAW entry;
    const HANDLE search = FindFirstFileExW(pattern, FindExInfoBasic, &entry,
                                           FindExSearchNameMatch, nullptr, 0);
    if (search == INVALID_HANDLE_VALUE) return;
    const size_t beginLength = wcslen(packedNameBegin);
    const size_t endLength = wcslen(packedNameEnd);
    do {
        if (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        const size_t length = wcslen(entry.cFileName);
        wchar_t path[MAX_PATH];
        if (_snwprintf_s(path, MAX_PATH, _TRUNCATE, L"%s\\disabled\\%s", global_ownFolderWide,
                         entry.cFileName) < 0)
            continue;
        if (nameEndsWith(entry.cFileName, L".psarc.new")) {
            if (DeleteFileW(path)) noteArchiveDeleted(entry.cFileName, ERROR_SUCCESS,
                                                      "it was left unfinished");
            else noteArchiveDeleted(entry.cFileName, GetLastError(), "it was left unfinished");
            continue;
        }
        if (!nameEndsWith(entry.cFileName, packedNameEnd)
            || length <= beginLength + endLength)
            continue;
        wchar_t folderName[MAX_PATH];
        const size_t nameLength = length - beginLength - endLength;
        memcpy(folderName, entry.cFileName + beginLength, nameLength * sizeof(wchar_t));
        folderName[nameLength] = 0;
        if (packedFolderIsKept(run, folderName)) continue;
        if (DeleteFileW(path)) noteArchiveDeleted(entry.cFileName, ERROR_SUCCESS,
                                                  "the folder it was packed from is gone");
        else noteArchiveDeleted(entry.cFileName, GetLastError(),
                                "the folder it was packed from is gone");
    } while (FindNextFileW(search, &entry));
    FindClose(search);
}

static int addRecordLine(char** text, size_t* used, size_t* room, const char* name, uint64_t size,
                         const FILETIME* time) {
    char facts[128];
    char when[64];
    fileTimeText(time, when, sizeof(when));
    formatInto(facts, sizeof(facts), "=%llu,%s\r\n", (unsigned long long)size, when);
    return textAdd(text, used, room, name) && textAdd(text, used, room, facts);
}

static int addRecordSectionHeader(char** text, size_t* used, size_t* room, const char* name) {
    return textAdd(text, used, room, "[") && textAdd(text, used, room, name)
        && textAdd(text, used, room, "]\r\n");
}

static void saveLooseRecord(PackRun* run) {
    int changed = run->recordChanged;
    for (int i = 0; i < run->sectionCount && !changed; ++i)
        changed = !run->sections[i].matched;
    for (int i = 0; i < run->folderCount && !changed; ++i)
        changed = run->folders[i].needsPack && !run->folders[i].failed;
    if (!changed) return;
    wchar_t path[MAX_PATH];
    if (_snwprintf_s(path, MAX_PATH, _TRUNCATE, L"%s\\%s", global_ownFolderWide,
                     looseRecordFileNameWide) < 0)
        return;
    char* text = nullptr;
    size_t used = 0, room = 0;
    int ok = 1;
    for (int i = 0; ok && i < run->folderCount; ++i) {
        const LooseFolder* folder = &run->folders[i];
        if (folder->failed) {
            RecordSection* old = findRecordSection(run, folder->name);
            if (!old) continue;
            ok = addRecordSectionHeader(&text, &used, &room, old->name);
            for (int k = 0; ok && k < old->count; ++k)
                ok = addRecordLine(&text, &used, &room, old->files[k].name, old->files[k].size,
                                   &old->files[k].time);
            ok = ok && textAdd(&text, &used, &room, "\r\n");
            continue;
        }
        if (!folder->fileCount) continue;
        ok = addRecordSectionHeader(&text, &used, &room, folder->name);
        for (int k = 0; ok && k < folder->fileCount; ++k)
            if (!folder->files[k].busy)
                ok = addRecordLine(&text, &used, &room, folder->files[k].recordName,
                                   folder->files[k].size, &folder->files[k].time);
        ok = ok && textAdd(&text, &used, &room, "\r\n");
    }
    DWORD error = ERROR_SUCCESS;
    if (!ok) error = ERROR_NOT_ENOUGH_MEMORY;
    else if (used) error = writeFileThroughNew(path, text, used, MOVEFILE_REPLACE_EXISTING);
    else if (!DeleteFileW(path) && GetLastError() != ERROR_FILE_NOT_FOUND) error = GetLastError();
    free(text);
    if (error != ERROR_SUCCESS) {
        char words[768];
        windowsErrorTextUtf8(error, words, sizeof(words));
        writeLog(LOADER_TAG_LOOSE_FILES "%s could not be written, so the folders are packed "
                 "again at the next start (Windows error %lu: %s)", looseRecordFileName, error,
                 words);
    }
}

static void publishPackResults(PackRun* run) {
    enterCopyLock();
    for (int i = 0; i < global_sourceLineCount; ++i) {
        SourceLine* line = &global_sourceLines[i];
        if (!line->isFolder) continue;
        for (int k = 0; k < run->folderCount; ++k) {
            const LooseFolder* folder = &run->folders[k];
            if (folder->isSharedEdits || !sameFileName(folder->name, line->name)) continue;
            line->packedPath = folder->served ? folder->archivePath : nullptr;
            line->packState = folder->served ? LOADER_PACK_SERVED : LOADER_PACK_NOT_SERVED;
            break;
        }
    }
    leaveCopyLock();
    global_looseFolders = run->folders;
    global_looseFolderCount = run->folderCount;
}

static void freePackRun(PackRun* run) {
    for (int i = 0; i < run->folderCount; ++i) {
        LooseFolder* folder = &run->folders[i];
        for (int k = 0; k < folder->fileCount; ++k) {
            free(folder->files[k].relative);
            free(folder->files[k].recordName);
            free(folder->files[k].gameName);
        }
        free(folder->files);
        folder->files = nullptr;
        folder->fileCount = 0;
        folder->fileRoom = 0;
    }
    for (int i = 0; i < run->sectionCount; ++i) free(run->sections[i].files);
    free(run->sections);
    free(run->recordText);
    free(run->pending);
}

static void packLooseFiles() {
    ensureSourceLists();
    if (!global_sharedEditsFolder[0] || !global_ownFolderWide[0] || !global_dataFolderWide[0])
        return;
    PackRun run;
    memset(&run, 0, sizeof(run));
    wchar_t disabled[MAX_PATH];
    if (_snwprintf_s(disabled, MAX_PATH, _TRUNCATE, L"%s\\disabled", global_ownFolderWide) >= 0)
        CreateDirectoryW(disabled, nullptr);
    InterlockedExchange(&global_sharedEditsListTaken, 1);
    listLooseFolders(&run);
    readLooseRecord(&run);
    for (int i = 0; i < run.folderCount; ++i) {
        LooseFolder* folder = &run.folders[i];
        if (!folder->failed)
            listFolderFiles(folder, folder->isSharedEdits ? dataFolderRelative : L"");
        decideFolder(&run, folder);
    }
    clearOldPackedArchives(&run);
    gatherPendingFiles(&run);
    compareWithTheGame(&run);
    for (int i = 0; i < run.folderCount; ++i) {
        LooseFolder* folder = &run.folders[i];
        if (folder->needsPack && !folder->failed) {
            const uint64_t began = microsecondsNow();
            int packed = writePackedArchive(folder);
            while (!packed && folder->foundBusy && !folder->failed) {
                folder->foundBusy = 0;
                packed = writePackedArchive(folder);
            }
            if (packed) {
                folder->tookMicroseconds += microsecondsNow() - began;
                notePackedFolder(folder);
            }
        }
        if (folder->failed) {
            RecordSection* old = findRecordSection(&run, folder->name);
            if (old) old->matched = 1;
            writeLog(LOADER_TAG_LOOSE_FILES "%s could not be packed: %s", folder->name,
                     folder->failure);
        }
    }
    saveLooseRecord(&run);
    publishPackResults(&run);
    freePackRun(&run);
}

static void runPacking() {
    LOADER_GUARD_TRY {
        turnChangeStoresIntoCopies();
        packLooseFiles();
    } LOADER_GUARD_EXCEPT {
        writeLog(LOADER_TAG_LOOSE_FILES "the packing stopped at a fault (see the ERROR report), "
                 "so the folders not yet packed are not served this start");
    }
    InterlockedExchange(&global_packingFinished, 1);
    if (global_heldArchiveLinesDue) writeHeldArchiveLines(ndModLoaderRunsNow());
}

static DWORD WINAPI packingThread(LPVOID) {
    runPacking();
    return 0;
}

static void startPacking() {
    if (InterlockedCompareExchange(&global_packingBegun, 1, 0) != 0) return;
    const HANDLE thread = CreateThread(nullptr, 0, packingThread, nullptr, 0, nullptr);
    if (thread) {
        CloseHandle(thread);
        return;
    }
    const DWORD error = GetLastError();
    char words[768];
    windowsErrorTextUtf8(error, words, sizeof(words));
    writeLog(LOADER_TAG_LOOSE_FILES "the packing thread could not be started, so the packing is "
             "done on this thread (Windows error %lu: %s)", error, words);
    runPacking();
}

static void waitForPacking() {
    if (InterlockedCompareExchange(&global_packingBegun, 1, 0) == 0) {
        runPacking();
        return;
    }
    while (!global_packingFinished) Sleep(LOADER_PACK_POLL_MS);
}

static void addPackedArchives() {
    for (int i = 0; i < global_looseFolderCount; ++i) {
        const LooseFolder* folder = &global_looseFolders[i];
        if (!folder->served) continue;
        const int before = global_archiveCount;
        addArchive(folder->archivePath);
        if (global_archiveCount == before) continue;
        ModsArchive* archive = &global_archives[before];
        archive->isPacked = 1;
        archive->isSharedEdits = folder->isSharedEdits;
        archive->looseName = folder->name;
        archive->shownName = textWithPrefix("the loose-file mod ", folder->name);
    }
}

static void addLooseFileLines() {
    if (!global_looseFolderCount) return;
    const char** names = (const char**)malloc(sizeof(char*) * ((size_t)global_looseFolderCount + 1));
    if (!names) {
        writeLog("LOAD ORDER the loose-file mods %s does not name were not added to it: no "
                 "memory was left", global_loadorderPath);
        return;
    }
    int count = 0;
    int sharedEditsHoldsFile = 0;
    for (int i = 0; i < global_looseFolderCount; ++i) {
        const LooseFolder* folder = &global_looseFolders[i];
        if (folder->isSharedEdits) sharedEditsHoldsFile = folder->holdsFile;
        else names[count++] = folder->name;
    }
    if (count > 1) qsort(names, (size_t)count, sizeof(char*), compareUtf8Names);
    if (sharedEditsHoldsFile) names[count++] = sharedEditsLine;
    addToLoadOrder(names, count, 0, "loose-file mod");
    free(names);
}

static int pathHasPrefix(const wchar_t* path);

static const int     liveOverlaysMost = 64;
static const int     liveArchivesMost = 32;
static const DWORD   liveRetryMs = 250;
static const LONG    liveBuildFramesWaited = 2;
static const DWORD   liveReadWaitMs = 5000;
static const char    liveDataPrefix[] = "build/pc/main/";
static const char    liveMoviePrefix[] = "movie1/";
static const wchar_t liveFileNameBegin[] = L"live_edits_";
static const wchar_t liveArchiveEnding[] = L".psarc";
static const wchar_t liveSnapshotEnding[] = L".bin";
static const uint8_t fiosOverlayOpaque = 0;

#if LOADER_RELOAD_MODULE_TEST
struct LiveReload;
#endif

enum LiveOverlayState {
    LOADER_LIVE_OVERLAY_NONE,
    LOADER_LIVE_OVERLAY_ADDED,
    LOADER_LIVE_OVERLAY_REFUSED
};

struct LiveCopy {
    LiveCopy*     next;
    char*         full;
    const char*   game;
    wchar_t*      relative;
    volatile LONG writers;
    volatile LONG marked;
    volatile LONG flushed;
    volatile LONG overlayWanted;
    volatile LONG servePending;
    volatile LONG overlayState;
    volatile LONG readHeld;
    uint64_t      servedSize;
    FILETIME      servedTime;
    int           hasServedFacts;
#if LOADER_RELOAD_MODULE_TEST
    volatile LONG reloadQueued;
    int           snapshotNumber;
    int           snapshotOverlaid;
    HANDLE        snapshotHold;
#endif
};

struct LiveEntry {
    LiveCopy* copy;
    HANDLE    held;
    uint64_t  size;
    FILETIME  time;
    int       flushed;
#if LOADER_RELOAD_MODULE_TEST
    LiveReload* reload;
#endif
};

struct LiveArchive {
    LiveArchive* next;
    char*        gamePath;
    wchar_t*     name;
    LiveEntry*   entries;
    int          count;
    int          deferrals;
};

static LiveCopy* volatile     global_liveCopies = nullptr;
static SRWLOCK                global_liveCopyLock = SRWLOCK_INIT;
static LiveArchive*           global_liveReadyFirst = nullptr;
static LiveArchive*           global_liveReadyLast = nullptr;
static SRWLOCK                global_liveReadyLock = SRWLOCK_INIT;
static volatile LONG          global_liveWork = 0;
static volatile LONG          global_liveBuildFrames = 0;
static volatile LONG          global_liveTickPlaced = 0;
static volatile LONG          global_liveMovieWanted = 0;
static HANDLE                 global_liveEvent = nullptr;
static int                    global_liveMovieAdded = 0;
static int                    global_liveOverlayCount = 0;
static int                    global_liveArchiveCount = 0;
static int                    global_liveNoMountNoted = 0;
static int                    global_liveNoFolderNoted = 0;
static volatile LONG          global_liveEditsServed = 0;
static const char* volatile   global_lastLiveEdit = nullptr;
static uint64_t*              global_archiveUpdateJobs = nullptr;
static uint64_t*              global_archiveUpdateSteps = nullptr;
static char                   global_liveNoMountReason[256];

LOADER_EXPORT uint32_t LoaderLiveEditsServed(LoaderHandle) {
    return (uint32_t)global_liveEditsServed;
}

LOADER_EXPORT const char* LoaderLastLiveEdit(LoaderHandle) {
    return global_lastLiveEdit ? global_lastLiveEdit : "";
}

static void armLiveTick() {
    InterlockedExchange(&global_liveWork, 1);
}

static void noteLiveRefusal(const char* game, const char* why) {
    writeLog("ERROR " LOADER_TAG_LIVE_EDITS "%s reaches the game only at the next start: %s", game,
             why);
}

static void noteLiveEditServed(const LiveCopy* copy) {
    InterlockedExchangePointer((void* volatile*)&global_lastLiveEdit, (void*)copy->game);
    InterlockedIncrement(&global_liveEditsServed);
}

static LiveCopy* findLiveCopy(const char* full) {
    LiveCopy* copy = global_liveCopies;
    while (copy && !sameLetters(copy->full, full)) copy = copy->next;
    return copy;
}

static LiveCopy* liveCopyFor(const char* full) {
    AcquireSRWLockShared(&global_liveCopyLock);
    LiveCopy* found = findLiveCopy(full);
    ReleaseSRWLockShared(&global_liveCopyLock);
    if (found) return found;
    LiveCopy* made = (LiveCopy*)calloc(1, sizeof(LiveCopy));
    char* name = _strdup(full);
    wchar_t* relative = name ? wideOfUtf8(name) : nullptr;
    if (!made || !name || !relative) {
        free(made);
        free(name);
        free(relative);
        noteLiveRefusal(full, noMemoryReason);
        return nullptr;
    }
    slashesToBack(relative);
    const size_t skip = sizeof(liveDataPrefix) - 1;
    made->full = name;
    made->game = strncmp(name, liveDataPrefix, skip) == 0 ? name + skip : name;
    made->relative = relative;
    AcquireSRWLockExclusive(&global_liveCopyLock);
    found = findLiveCopy(full);
    if (!found) {
        made->next = global_liveCopies;
        global_liveCopies = made;
        found = made;
        made = nullptr;
    }
    ReleaseSRWLockExclusive(&global_liveCopyLock);
    if (made) {
        free(made->full);
        free(made->relative);
        free(made);
    }
    return found;
}

static int liveCopyIsMovie(const LiveCopy* copy) {
    return strncmp(copy->game, liveMoviePrefix, sizeof(liveMoviePrefix) - 1) == 0;
}

static void queueLiveWrite(LiveCopy* copy) {
    if (inPartOne()) {
        InterlockedExchange(&copy->overlayWanted, 1);
        armLiveTick();
    } else if (liveCopyIsMovie(copy)) {
        InterlockedExchange(&global_liveMovieWanted, 1);
        armLiveTick();
    }
}

static void markLiveCopy(LiveCopy* copy, int flushed) {
    if (!global_sharedEditsListTaken || !global_liveTickPlaced) return;
    if (flushed) InterlockedExchange(&copy->flushed, 1);
#if LOADER_LIVE_EDITS_BETA_LINES
    writeLog(LOADER_TAG_LIVE_EDITS "%s is marked: its writer %s", copy->game,
             flushed ? "flushed it" : "closed its last write handle");
#endif
    queueLiveWrite(copy);
    if (inPartOne()) {
        InterlockedExchange(&copy->servePending, 1);
        armLiveTick();
    }
    if (!inPartOne() && liveCopyIsMovie(copy)) return;
    InterlockedExchange(&copy->marked, 1);
    if (inPartOne()) {
        if (global_liveEvent) SetEvent(global_liveEvent);
        return;
    }
    InterlockedCompareExchange(&global_liveBuildFrames, liveBuildFramesWaited, 0);
    armLiveTick();
}

static void markWrittenPath(const char* full) {
    if (!global_sharedEditsListTaken) return;
    LiveCopy* copy = liveCopyFor(full);
    if (copy) markLiveCopy(copy, 0);
}

static int copyHasLiveOverlay(const char* full) {
    AcquireSRWLockShared(&global_liveCopyLock);
    const LiveCopy* copy = inPartOne() ? findLiveCopy(full) : nullptr;
    const int has = copy && copy->overlayState == LOADER_LIVE_OVERLAY_ADDED;
    ReleaseSRWLockShared(&global_liveCopyLock);
    return has;
}

static int callChangesContents(const char* callName) {
    return !strstr(callName, "Attributes") && !strstr(callName, "chmod")
        && !strstr(callName, "utime");
}

static void noteWrittenCopy(const DataPath* data, MappedName* out) {
    enterCopyLock();
    const CopyRecord* record = findCopyRecord(data->full);
    out->writtenPath = _strdup(record ? record->gamePath : data->full);
    leaveCopyLock();
    if (!out->writtenPath) noteLiveRefusal(data->game, noMemoryReason);
}

static void deleteLeftoverLiveFiles() {
    wchar_t pattern[MAX_PATH];
    if (_snwprintf_s(pattern, MAX_PATH, _TRUNCATE, L"%s\\disabled\\%s*", global_ownFolderWide,
                     liveFileNameBegin) < 0)
        return;
    WIN32_FIND_DATAW entry;
    const HANDLE search = FindFirstFileExW(pattern, FindExInfoBasic, &entry,
                                           FindExSearchNameMatch, nullptr, 0);
    if (search == INVALID_HANDLE_VALUE) return;
#if LOADER_LIVE_EDITS_BETA_LINES
    int deleted = 0;
#endif
    const size_t beginLength = wcslen(liveFileNameBegin);
    do {
        if (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        const wchar_t* digits = entry.cFileName + beginLength;
        const wchar_t* after = digits;
        while (*after >= L'0' && *after <= L'9') ++after;
        if (after == digits) continue;
        if (!wideNamesMatch(after, liveArchiveEnding) && !wideNamesMatch(after, liveSnapshotEnding)
            && !wideNamesMatch(after, L".psarc.new") && !wideNamesMatch(after, L".bin.new"))
            continue;
        wchar_t path[MAX_PATH];
        if (_snwprintf_s(path, MAX_PATH, _TRUNCATE, L"%s\\disabled\\%s", global_ownFolderWide,
                         entry.cFileName) < 0)
            continue;
        if (DeleteFileW(path)) {
#if LOADER_LIVE_EDITS_BETA_LINES
            ++deleted;
#endif
        } else {
            const DWORD error = GetLastError();
            char words[768];
            windowsErrorTextUtf8(error, words, sizeof(words));
            char* name = utf8Copy(entry.cFileName);
            writeLog("ERROR " LOADER_TAG_LIVE_EDITS "%s, from the previous session, could not be "
                     "deleted (Windows error %lu: %s)", name ? name : "a live archive", error,
                     words);
            free(name);
        }
    } while (FindNextFileW(search, &entry));
    FindClose(search);
#if LOADER_LIVE_EDITS_BETA_LINES
    if (deleted)
        writeLog(LOADER_TAG_LIVE_EDITS "%d file(s) from the previous session were deleted",
                 deleted);
#endif
}

static int waitForLiveRead(const char* full) {
    AcquireSRWLockShared(&global_liveCopyLock);
    const LiveCopy* copy = findLiveCopy(full);
    ReleaseSRWLockShared(&global_liveCopyLock);
    if (!copy) return 0;
    const ULONGLONG began = GetTickCount64();
    while (copy->readHeld && GetTickCount64() - began < liveReadWaitMs) Sleep(1);
    return 1;
}

static HANDLE openMarkedCopy(const wchar_t* path, int flushed, DWORD* error) {
    HANDLE held = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    *error = held == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
    if (held != INVALID_HANDLE_VALUE || *error != ERROR_SHARING_VIOLATION || !flushed)
        return held;
    held = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    *error = held == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
    return held;
}

#if LOADER_RELOAD_MODULE_TEST

typedef uint8_t (*ReloadModuleFunction)(uint64_t id, const uint32_t* context, uint8_t onlyRequested);
typedef void*   (*LookupModuleFunction)(uint64_t id);
typedef void*   (*ReloadPathFunction)(void* builder, uint8_t reloaded, uint8_t local);

struct LiveReload {
    LiveReload* next;
    LiveCopy*   copy;
    char        module[MAX_PATH * 3];
    uint64_t    id;
    uint64_t    size;
    wchar_t*    snapshotNew;
    wchar_t*    snapshotPath;
    char*       snapshotText;
};

static const char reloadModuleName[] = "ScriptManager::ReloadModule";
static const char reloadModuleSignature[] =
    "bool __cdecl ScriptManager::ReloadModule(class StringId64,class Memory::Context,bool)";
static const char reloadModulePatternPartOne[] =
    "48 8B C4 48 89 58 08 48 89 70 10 48 89 78 18 55 41 54 41 55 41 56 41 57 "
    "48 8D A8 F8 F9 FF FF 48 81 EC E0 06 00 00 C5 F8 29 70 C8 48 8B 05 ?? ?? ?? ?? "
    "48 33 C4 48 89 85 C0 05 00 00 44 0F B6 35 ?? ?? ?? ?? BE 01 00 00 00 33 DB "
    "40 88 35 ?? ?? ?? ?? 88 1D ?? ?? ?? ?? 4C 8B E2 48 8B F9 E8 ?? ?? ?? ?? "
    "4C 8B F8 48 85 C0 0F 84 ?? ?? ?? ??";
static const char reloadModulePatternPartTwo[] =
    "48 8B C4 48 89 58 08 48 89 70 10 48 89 78 18 55 41 54 41 55 41 56 41 57 "
    "48 8D A8 38 FA FF FF 48 81 EC A0 06 00 00 C5 F8 29 70 C8 C5 F8 29 78 B8 "
    "48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 85 78 05 00 00 45 0F B6 E8 4C 8B E2 "
    "48 8B D9 C6 05 ?? ?? ?? ?? 01 0F B6 35 ?? ?? ?? ?? 40 88 74 24 44 40 84 F6 "
    "74 ?? C6 05 ?? ?? ?? ?? 00 48 8B 05 ?? ?? ?? ?? 48 85 C0 74 ?? 33 C9 FF D0 "
    "90 48 8B CB E8 ?? ?? ?? ?? 4C 8B F0";

static const uint32_t reloadLookupInfoAt[2]   = { 0x5E, 0x7E };
static const uint32_t reloadPathBuilderAt[2]  = { 0x8C, 0x127 };
static const uint32_t reloadCounterAt[2]      = { 0x37B, 0x5F5 };
static const uint32_t reloadLookupScriptAt[2] = { 0x261, 0x45D };
static const uint32_t moduleContextNormal[2]  = { 0x25, 0x26 };
static const uint32_t moduleContextDebug      = 10;

static const size_t reloadBuilderBytes = 0x420;
static const size_t reloadBuilderTextAt = 0x18;
static const size_t reloadBuilderTextMost = 0x400;
static const size_t moduleInfoSizeAt = 0x20;
static const size_t moduleInfoScriptAt = 0x48;
static const size_t moduleInfoDebugMemoryAt = 0x5E;

static const uint32_t moduleMagic = 0x44433030u;

static const char moduleFilePrefix[] = "bin/dc1/";
static const char moduleFileEnding[] = ".bin";
static const char startupModulePath[] = "bin/dc1/startup.bin";

static ReloadModuleFunction global_reloadModule = nullptr;
static LookupModuleFunction global_lookupModuleInfo = nullptr;
static LookupModuleFunction global_lookupScriptModule = nullptr;
static ReloadPathFunction   global_reloadPathBuilder = nullptr;
static volatile uint32_t*   global_reloadCounter = nullptr;
static LiveReload*          global_liveReloadFirst = nullptr;
static LiveReload*          global_liveReloadLast = nullptr;
static SRWLOCK              global_liveReloadLock = SRWLOCK_INIT;
static uint8_t*             global_startupBytes = nullptr;
static uint64_t             global_startupLength = 0;
static int                  global_startupRead = 0;
static int                  global_snapshotCount = 0;
static volatile LONG        global_reloadFolderNoted = 0;

static void refuseReload(const char* module, const char* reason) {
    writeLog("ERROR " LOADER_TAG_LIVE_EDITS "%s could not be reloaded: %s", module, reason);
}

static void noteNotReloaded(const char* module, const char* reason) {
#if LOADER_LIVE_EDITS_BETA_LINES
    writeLog(LOADER_TAG_LIVE_EDITS "%s is not reloaded: %s", module, reason);
#else
    (void)module;
    (void)reason;
#endif
}

static const uint8_t* callTargetAt(const uint8_t* function, uint32_t at) {
    if (function[at] != 0xE8) return nullptr;
    int32_t distance = 0;
    memcpy(&distance, function + at + 1, 4);
    return function + at + 5 + distance;
}

static int findReloadCode() {
    const int part = inPartOne() ? 0 : 1;
    const char* reason = nullptr;
    int matches = 0;
    uint8_t* function = findPatternOnce(part ? reloadModulePatternPartTwo
                                             : reloadModulePatternPartOne, &matches);
    FunctionSite site;
    memset(&site, 0, sizeof(site));
    if (!function) {
        reason = matches ? "ScriptManager::ReloadModule was found at more than one place in the "
                           "game's code"
                         : "ScriptManager::ReloadModule was not found in the game's code";
    } else if (!FindFunctionByName(reloadModuleName, reloadModuleSignature, &site)
               || site.address != function) {
        reason = "ScriptManager::ReloadModule's signature text does not lead to the function "
                 "the pattern found";
    }
    const uint8_t* lookupInfo = nullptr;
    const uint8_t* lookupScript = nullptr;
    const uint8_t* builder = nullptr;
    int32_t counterDistance = 0;
    if (!reason) {
        LOADER_GUARD_TRY {
            lookupInfo = callTargetAt(function, reloadLookupInfoAt[part]);
            builder = callTargetAt(function, reloadPathBuilderAt[part]);
            lookupScript = callTargetAt(function, reloadLookupScriptAt[part]);
            const uint8_t* counter = function + reloadCounterAt[part];
            const int counterMatches = part ? counter[0] == 0xFF && counter[1] == 0x05
                                            : counter[0] == 0x01 && counter[1] == 0x35;
            if (counterMatches) memcpy(&counterDistance, counter + 2, 4);
        } LOADER_GUARD_EXCEPT {
            lookupInfo = nullptr;
        }
        if (!lookupInfo || !builder || !lookupScript || !counterDistance)
            reason = "the calls inside ScriptManager::ReloadModule are not those the loader was "
                     "built for";
    }
    if (reason) {
        writeLog("ERROR " LOADER_TAG_LIVE_EDITS "script modules edited during play are not "
                 "reloaded: %s", reason);
        return 0;
    }
    global_reloadCounter = (volatile uint32_t*)(function + reloadCounterAt[part] + 6
                                                + counterDistance);
    global_lookupModuleInfo = (LookupModuleFunction)lookupInfo;
    global_lookupScriptModule = (LookupModuleFunction)lookupScript;
    global_reloadPathBuilder = (ReloadPathFunction)builder;
    global_reloadModule = (ReloadModuleFunction)function;
    return 1;
}

static int moduleNameOf(const char* game, char* name, size_t room) {
    const size_t prefix = sizeof(moduleFilePrefix) - 1;
    const size_t ending = sizeof(moduleFileEnding) - 1;
    const size_t length = strlen(game);
    if (length <= prefix + ending || strncmp(game, moduleFilePrefix, prefix) != 0
        || strcmp(game + length - ending, moduleFileEnding) != 0
        || length - prefix - ending >= room)
        return 0;
    memcpy(name, game + prefix, length - prefix - ending);
    name[length - prefix - ending] = 0;
    return 1;
}

static int readStartupModule() {
    if (global_startupRead) return global_startupBytes != nullptr;
    global_startupRead = 1;
    uint8_t* bytes = nullptr;
    uint64_t length = 0;
    enterCopyLock();
    SourceSearch search;
    memset(&search, 0, sizeof(search));
    searchSources(startupModulePath, &search);
    if (search.winner.kind) {
        ByteStream stream;
        ArchiveReader reader;
        int readerOpen = 0;
        memset(&stream, 0, sizeof(stream));
        stream.file = INVALID_HANDLE_VALUE;
        if (openHitStream(&search.winner, &stream, &reader, &readerOpen)
            && stream.total <= LOADER_STORE_MEMORY_MOST) {
            bytes = (uint8_t*)malloc((size_t)stream.total + 1);
            if (bytes && !streamRead(&stream, bytes, (uint32_t)stream.total)) {
                free(bytes);
                bytes = nullptr;
            }
            length = stream.total;
        }
        endStream(&stream);
        if (readerOpen) closeArchive(&reader);
    }
    releaseSourceSearch(&search);
    leaveCopyLock();
    global_startupBytes = bytes;
    global_startupLength = bytes ? length : 0;
    return bytes != nullptr;
}

static int startupModuleNames(uint64_t id) {
    if (global_startupLength < 8) return 0;
    const uint64_t last = global_startupLength - 8;
    for (uint64_t at = 0; at <= last; ++at)
        if (memcmp(global_startupBytes + at, &id, 8) == 0) return 1;
    return 0;
}

static const char* moduleBytesProblem(const uint8_t* data, uint64_t size, uint64_t* offender) {
    *offender = UINT64_MAX;
    if (size < 16) return "the file is too short to be a script module";
    if (*(const uint32_t*)data != moduleMagic) return "the file does not begin 00CD";
    if (*(const uint32_t*)(data + 4) != 1) return "the file's version is not 1";
    const uint64_t table = *(const uint32_t*)(data + 8);
    if (table + 4 > size) return "its relocation table lies outside the file";
    const uint64_t bytes = *(const uint32_t*)(data + table);
    if (table + 4 + bytes > size) return "its relocation table runs past the end of the file";
    const uint8_t* bits = data + table + 4;
    for (uint64_t index = 0; index < bytes; ++index) {
        if (!bits[index]) continue;
        for (uint32_t bit = 0; bit < 8; ++bit) {
            if (!(bits[index] >> bit & 1)) continue;
            const uint64_t place = (index * 8 + bit) * 8;
            if (place + 8 > size) {
                *offender = place;
                return "a relocation lies outside the file";
            }
            const uint64_t value = *(const uint64_t*)(data + place);
            if (value && value >= size) {
                *offender = place;
                return "a relocation points outside the file";
            }
        }
    }
    return nullptr;
}

static int moduleFileIsGood(const char* module, const wchar_t* path, uint64_t at, uint64_t size) {
    const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        char text[1024], words[768];
        windowsErrorTextUtf8(error, words, sizeof(words));
        formatInto(text, sizeof(text), "the file could not be read (Windows error %lu: %s)", error,
                   words);
        refuseReload(module, text);
        return 0;
    }
    const HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
    const uint8_t* view = mapping
        ? (const uint8_t*)MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0) : nullptr;
    const char* problem = view ? nullptr : "the file could not be mapped";
    uint64_t offender = UINT64_MAX;
    if (view) {
        LOADER_GUARD_TRY {
            problem = moduleBytesProblem(view + at, size, &offender);
        } LOADER_GUARD_EXCEPT {
            problem = "the file could not be read to its end";
        }
    }
    if (view) UnmapViewOfFile(view);
    if (mapping) CloseHandle(mapping);
    CloseHandle(file);
    if (problem && offender != UINT64_MAX) {
        char text[256];
        formatInto(text, sizeof(text), "%s, first at byte %llu", problem,
                   (unsigned long long)offender);
        refuseReload(module, text);
    } else if (problem) {
        refuseReload(module, problem);
    }
    return problem == nullptr;
}

static LiveReload* newReloadFor(LiveCopy* copy, const char* module) {
    if (!global_reloadModule) return nullptr;
    if (strcmp(module, "modules") == 0 || strcmp(module, "modules-debug") == 0
        || strcmp(module, "startup") == 0) {
        noteNotReloaded(module, "the game's own reload refuses it");
        return nullptr;
    }
    if (!readStartupModule()) {
        refuseReload(module, "startup.bin, which names the start-up modules, could not be read");
        return nullptr;
    }
    const uint64_t id = fingerprintOfText(module, strlen(module));
    if (!startupModuleNames(id)) {
        noteNotReloaded(module, "startup.bin does not name it, so it is no start-up module; "
                                "the served copy reaches the game when its level loads");
        return nullptr;
    }
    LiveReload* reload = (LiveReload*)calloc(1, sizeof(LiveReload));
    if (!reload) {
        refuseReload(module, noMemoryReason);
        return nullptr;
    }
    reload->copy = copy;
    reload->id = id;
    formatInto(reload->module, sizeof(reload->module), "%s", module);
    return reload;
}

static void freeReload(LiveReload* reload) {
    free(reload->snapshotNew);
    free(reload->snapshotPath);
    free(reload->snapshotText);
    free(reload);
}

static void queueReload(LiveReload* reload) {
    reload->next = nullptr;
    AcquireSRWLockExclusive(&global_liveReloadLock);
    if (global_liveReloadLast) global_liveReloadLast->next = reload;
    else global_liveReloadFirst = reload;
    global_liveReloadLast = reload;
    ReleaseSRWLockExclusive(&global_liveReloadLock);
    armLiveTick();
}

static DWORD copyOpenFileTo(HANDLE in, const wchar_t* target, uint64_t* size) {
    const HANDLE out = CreateFileW(target, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                   FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out == INVALID_HANDLE_VALUE) return GetLastError();
    uint8_t* buffer = (uint8_t*)malloc(LOADER_STORE_CHUNK_BYTES);
    DWORD error = buffer ? ERROR_SUCCESS : ERROR_NOT_ENOUGH_MEMORY;
    *size = 0;
    while (error == ERROR_SUCCESS) {
        DWORD got = 0;
        if (!ReadFile(in, buffer, LOADER_STORE_CHUNK_BYTES, &got, nullptr)) {
            error = GetLastError();
            break;
        }
        if (!got) break;
        error = writeAll(out, buffer, got);
        *size += got;
    }
    free(buffer);
    if (error == ERROR_SUCCESS && !FlushFileBuffers(out)) error = GetLastError();
    if (!CloseHandle(out) && error == ERROR_SUCCESS) error = GetLastError();
    return error;
}

static int fillSnapshotNames(LiveReload* reload) {
    LiveCopy* copy = reload->copy;
    if (!copy->snapshotNumber) copy->snapshotNumber = ++global_snapshotCount;
    wchar_t path[MAX_PATH];
    if (_snwprintf_s(path, MAX_PATH, _TRUNCATE, L"%s\\disabled\\%s%d%s", global_ownFolderWide,
                     liveFileNameBegin, copy->snapshotNumber, liveSnapshotEnding) < 0)
        return 0;
    reload->snapshotPath = _wcsdup(path);
    reload->snapshotNew = wideWithEnding(path, L".new");
    reload->snapshotText = utf8Copy(path);
    if (!reload->snapshotPath || !reload->snapshotNew || !reload->snapshotText) return 0;
    slashesToForward(reload->snapshotText);
    return 1;
}

static void prepareReloadFromCopy(LiveCopy* copy, int* retry) {
    char module[MAX_PATH * 3];
    const int flushed = InterlockedExchange(&copy->flushed, 0);
    if (!moduleNameOf(copy->game, module, sizeof(module))) return;
    if (InterlockedCompareExchange(&copy->reloadQueued, 1, 0) != 0) {
        InterlockedExchange(&copy->marked, 1);
        if (flushed) InterlockedExchange(&copy->flushed, 1);
        *retry = 1;
        return;
    }
    LiveReload* reload = newReloadFor(copy, module);
    if (!reload) {
        InterlockedExchange(&copy->reloadQueued, 0);
        return;
    }
    wchar_t* path = pathFromParts(global_sharedEditsFolder, copy->relative, 0, nullptr);
    DWORD error = ERROR_NOT_ENOUGH_MEMORY;
    InterlockedExchange(&copy->readHeld, 1);
    const HANDLE in = path ? openMarkedCopy(path, flushed, &error) : INVALID_HANDLE_VALUE;
    free(path);
    if (in == INVALID_HANDLE_VALUE) InterlockedExchange(&copy->readHeld, 0);
    int ready = 0;
    if (in == INVALID_HANDLE_VALUE) {
        if (error == ERROR_SHARING_VIOLATION) {
            InterlockedExchange(&copy->marked, 1);
            if (!copy->writers) *retry = 1;
        } else {
            char text[1024], words[768];
            windowsErrorTextUtf8(error, words, sizeof(words));
            formatInto(text, sizeof(text), "the file could not be read (Windows error %lu: %s)",
                       error, words);
            refuseReload(module, text);
        }
    } else {
        if (!fillSnapshotNames(reload)) {
            refuseReload(module, noMemoryReason);
        } else {
            error = copyOpenFileTo(in, reload->snapshotNew, &reload->size);
            if (error != ERROR_SUCCESS) {
                char text[1024], words[768];
                windowsErrorTextUtf8(error, words, sizeof(words));
                formatInto(text, sizeof(text), "its snapshot could not be written (Windows error "
                           "%lu: %s)", error, words);
                refuseReload(module, text);
                DeleteFileW(reload->snapshotNew);
            } else if (moduleFileIsGood(module, reload->snapshotNew, 0, reload->size)) {
                ready = 1;
            } else {
                DeleteFileW(reload->snapshotNew);
            }
        }
        CloseHandle(in);
        InterlockedExchange(&copy->readHeld, 0);
    }
    if (ready) {
        queueReload(reload);
    } else {
        freeReload(reload);
        InterlockedExchange(&copy->reloadQueued, 0);
    }
}

static void prepareReloadFromArchive(LiveArchive* archive, const LooseFolder* folder,
                                     const wchar_t* archivePath) {
    for (int i = 0; i < folder->fileCount; ++i) {
        char module[MAX_PATH * 3];
        LiveEntry* entry = &archive->entries[i];
        if (!moduleNameOf(entry->copy->game, module, sizeof(module))) continue;
        LiveReload* reload = newReloadFor(entry->copy, module);
        if (!reload) continue;
        reload->size = entry->size;
        if (moduleFileIsGood(module, archivePath, folder->files[i].place, entry->size))
            entry->reload = reload;
        else
            freeReload(reload);
    }
}

static void noteReloadFolderOnce() {
#if LOADER_LIVE_EDITS_BETA_LINES
    if (!global_reloadPathBuilder
        || InterlockedCompareExchange(&global_reloadFolderNoted, 1, 0) != 0)
        return;
    uint8_t builder[reloadBuilderBytes];
    global_reloadPathBuilder(builder, 1, 1);
    writeLog(LOADER_TAG_LIVE_EDITS "the game's own builder gives the reload folder as %.*s",
             (int)reloadBuilderTextMost, (const char*)builder + reloadBuilderTextAt);
#endif
}

static int slashlessMatch(const char* first, const char* second) {
    for (; *first && *second; ++first, ++second) {
        const char a = *first == '\\' ? '/' : lowerLetter(*first);
        const char b = *second == '\\' ? '/' : lowerLetter(*second);
        if (a != b) return 0;
    }
    return *first == *second;
}

static int placeSnapshot(LiveReload* reload, const char* path) {
    LiveCopy* copy = reload->copy;
    if (copy->snapshotHold) {
        CloseHandle(copy->snapshotHold);
        copy->snapshotHold = nullptr;
    }
    if (!MoveFileExW(reload->snapshotNew, reload->snapshotPath, MOVEFILE_REPLACE_EXISTING)) {
        const DWORD error = GetLastError();
        char text[1024], words[768];
        windowsErrorTextUtf8(error, words, sizeof(words));
        formatInto(text, sizeof(text), "its snapshot could not be moved into place (Windows error "
                   "%lu: %s)", error, words);
        refuseReload(reload->module, text);
        DeleteFileW(reload->snapshotNew);
        return 0;
    }
    const HANDLE hold = CreateFileW(reload->snapshotPath, GENERIC_READ, FILE_SHARE_READ, nullptr,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hold != INVALID_HANDLE_VALUE) copy->snapshotHold = hold;
    if (copy->snapshotOverlaid) return 1;
    if (strlen(path) >= fiosOverlayPathMost
        || strlen(reload->snapshotText) >= fiosOverlayPathMost) {
        refuseReload(reload->module, "its path is too long for FIOS2");
        return 0;
    }
    if (global_liveOverlayCount >= liveOverlaysMost) {
        refuseReload(reload->module, "FIOS2's limit of 64 overlays is reached");
        return 0;
    }
    FiosOverlay overlay;
    memset(&overlay, 0, sizeof(overlay));
    overlay.type = fiosOverlayOpaque;
    overlay.order = movieOverlayOrder;
    memcpy(overlay.prefix, path, strlen(path) + 1);
    memcpy(overlay.replacement, reload->snapshotText, strlen(reload->snapshotText) + 1);
    int32_t id = 0;
    const int32_t result = global_fiosOverlayAdd(&overlay, &id);
    if (result != 0) {
        char errorName[64], text[128];
        fiosErrorName(result, errorName, sizeof(errorName));
        formatInto(text, sizeof(text), "FIOS2 refused the overlay of its reload path (%s)",
                   errorName);
        refuseReload(reload->module, text);
        return 0;
    }
    ++global_liveOverlayCount;
    copy->snapshotOverlaid = 1;
#if LOADER_LIVE_EDITS_BETA_LINES
    writeLog(LOADER_TAG_LIVE_EDITS "overlay %d added for the reload of %s: %s reads %s", id,
             reload->module, path, reload->snapshotText);
#endif
    return 1;
}

static void runLiveReload(LiveReload* reload) {
    const char* module = reload->module;
    uint8_t* info = (uint8_t*)global_lookupModuleInfo(reload->id);
    void* script = info ? global_lookupScriptModule(reload->id) : nullptr;
    if (!info || !script || !*(uint64_t*)(info + moduleInfoScriptAt)) {
        noteNotReloaded(module, "the game does not hold it loaded; the served copy reaches the "
                                "game at its next load");
        return;
    }
    const int part = inPartOne() ? 0 : 1;
    const int debugMemory = info[moduleInfoDebugMemoryAt] != 0;
    if (part && debugMemory) {
        refuseReload(module, "the game holds it in debug memory, whose context is not known");
        return;
    }
    uint8_t builder[reloadBuilderBytes];
    global_reloadPathBuilder(builder, 1, 1);
    char path[reloadBuilderTextMost + MAX_PATH * 3];
    formatInto(path, sizeof(path), "%.*s/%s.bin", (int)reloadBuilderTextMost,
               (const char*)builder + reloadBuilderTextAt, module);
    if (part) {
        char expected[sizeof(global_dataFolder) + MAX_PATH * 3];
        formatInto(expected, sizeof(expected), "%s/%s%s.bin", global_dataFolder, moduleFilePrefix,
                   module);
        if (!slashlessMatch(path, expected)) {
            char text[sizeof(path) + sizeof(expected) + 64];
            formatInto(text, sizeof(text), "the game would read %s, not %s", path, expected);
            refuseReload(module, text);
            return;
        }
    } else if (!placeSnapshot(reload, path)) {
        return;
    }
#if LOADER_LIVE_EDITS_BETA_LINES
    writeLog(LOADER_TAG_LIVE_EDITS "%s is being reloaded from %s, %llu bytes", module, path,
             (unsigned long long)reload->size);
#endif
    const uint32_t context = !part && debugMemory ? moduleContextDebug : moduleContextNormal[part];
    const uint32_t counterBefore = *global_reloadCounter;
    const uint64_t scriptBefore = *(uint64_t*)(info + moduleInfoScriptAt);
    uint8_t answered = 0;
    LOADER_GUARD_TRY {
        answered = global_reloadModule(reload->id, &context, 0);
    } LOADER_GUARD_EXCEPT {
        refuseReload(module, "the game's reload stopped at a fault (see the ERROR report), and "
                             "the reload is left half done");
        return;
    }
    if (!answered) {
        char text[sizeof(path) + 96];
        formatInto(text, sizeof(text), "the game's reload could not find the file's size at %s",
                   path);
        refuseReload(module, text);
        return;
    }
    const uint32_t counterAfter = *global_reloadCounter;
    const uint64_t scriptAfter = *(uint64_t*)(info + moduleInfoScriptAt);
    const uint64_t sizeAfter = *(uint64_t*)(info + moduleInfoSizeAt);
    if (counterAfter != counterBefore + 1 || !scriptAfter || scriptAfter == scriptBefore
        || sizeAfter != reload->size) {
        char text[256];
        formatInto(text, sizeof(text), "the game answered that it reloaded it, but its reload "
                   "count went from %u to %u, %s, and the game holds %llu bytes for %llu written",
                   counterBefore, counterAfter,
                   scriptAfter && scriptAfter != scriptBefore ? "its code was replaced"
                                                              : "its code was not replaced",
                   (unsigned long long)sizeAfter, (unsigned long long)reload->size);
        refuseReload(module, text);
        return;
    }
#if LOADER_LIVE_EDITS_BETA_LINES
    writeLog(LOADER_TAG_LIVE_EDITS "%s was reloaded: the reload count is %u", module, counterAfter);
#endif
}

static int archiveUpdateIsIdle(long long* jobs, int* step);

static void runNextReload() {
    AcquireSRWLockExclusive(&global_liveReloadLock);
    LiveReload* reload = global_liveReloadFirst;
    ReleaseSRWLockExclusive(&global_liveReloadLock);
    if (!reload) return;
    if (inPartOne()) {
        if (reload->copy->overlayState == LOADER_LIVE_OVERLAY_NONE) {
            armLiveTick();
            return;
        }
    } else {
        long long jobs = 0;
        int step = -1;
        if (!archiveUpdateIsIdle(&jobs, &step)) {
            armLiveTick();
            return;
        }
    }
    AcquireSRWLockExclusive(&global_liveReloadLock);
    global_liveReloadFirst = reload->next;
    if (!global_liveReloadFirst) global_liveReloadLast = nullptr;
    const int more = global_liveReloadFirst != nullptr;
    ReleaseSRWLockExclusive(&global_liveReloadLock);
    if (inPartOne() && reload->copy->overlayState == LOADER_LIVE_OVERLAY_REFUSED)
        refuseReload(reload->module, "its overlay was refused, so it is not served");
    else
        runLiveReload(reload);
    LiveCopy* copy = reload->copy;
    freeReload(reload);
    InterlockedExchange(&copy->reloadQueued, 0);
    if (more) armLiveTick();
}

#endif

static const char* whyNoLiveArchive() {
    if (global_liveNoMountReason[0]) return global_liveNoMountReason;
    if (!global_archiveAdd) return "the game's FileSystem::MountArchive could not be hooked";
    return nullptr;
}

static void markEntriesAgain(LiveEntry* entries, int count) {
    for (int i = 0; i < count; ++i) {
        if (entries[i].flushed) InterlockedExchange(&entries[i].copy->flushed, 1);
        InterlockedExchange(&entries[i].copy->marked, 1);
    }
}

static void closeEntries(LiveEntry* entries, int count) {
    for (int i = 0; i < count; ++i)
        if (entries[i].held != INVALID_HANDLE_VALUE) {
            CloseHandle(entries[i].held);
            entries[i].held = INVALID_HANDLE_VALUE;
            InterlockedExchange(&entries[i].copy->readHeld, 0);
        }
}

static int openLiveEntries(LiveEntry* entries, int count, int* retry) {
    int kept = 0;
    for (int i = 0; i < count; ++i) {
        LiveEntry entry = entries[i];
        LiveCopy* copy = entry.copy;
        wchar_t* path = pathFromParts(global_sharedEditsFolder, copy->relative, 0, nullptr);
        DWORD error = ERROR_NOT_ENOUGH_MEMORY;
        InterlockedExchange(&copy->readHeld, 1);
        entry.held = path ? openMarkedCopy(path, entry.flushed, &error) : INVALID_HANDLE_VALUE;
        free(path);
        if (entry.held == INVALID_HANDLE_VALUE) InterlockedExchange(&copy->readHeld, 0);
        LARGE_INTEGER size = {};
        if (entry.held != INVALID_HANDLE_VALUE
            && (!GetFileSizeEx(entry.held, &size)
                || !GetFileTime(entry.held, nullptr, nullptr, &entry.time))) {
            error = GetLastError();
            CloseHandle(entry.held);
            entry.held = INVALID_HANDLE_VALUE;
            InterlockedExchange(&copy->readHeld, 0);
        }
        if (entry.held == INVALID_HANDLE_VALUE) {
            if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) {
#if LOADER_LIVE_EDITS_BETA_LINES
                writeLog(LOADER_TAG_LIVE_EDITS "%s was marked but no longer exists", copy->game);
#endif
                continue;
            }
            if (entry.flushed) InterlockedExchange(&copy->flushed, 1);
            InterlockedExchange(&copy->marked, 1);
            if (error == ERROR_SHARING_VIOLATION) {
                if (!copy->writers) *retry = 1;
#if LOADER_LIVE_EDITS_BETA_LINES
                writeLog(LOADER_TAG_LIVE_EDITS "%s stays marked: a writer still holds it",
                         copy->game);
#endif
            } else {
                char words[768];
                windowsErrorTextUtf8(error, words, sizeof(words));
                writeLog("ERROR " LOADER_TAG_LIVE_EDITS "%s could not be opened, so it reaches "
                         "the game only after a later change or at the next start (Windows "
                         "error %lu: %s)", copy->game, error, words);
                InterlockedExchange(&copy->marked, 0);
            }
            continue;
        }
        entry.size = (uint64_t)size.QuadPart;
        if (copy->hasServedFacts && copy->servedSize == entry.size
            && CompareFileTime(&copy->servedTime, &entry.time) == 0) {
#if LOADER_LIVE_EDITS_BETA_LINES
            writeLog(LOADER_TAG_LIVE_EDITS "%s is unchanged since it was last served", copy->game);
#endif
            CloseHandle(entry.held);
            InterlockedExchange(&copy->readHeld, 0);
            continue;
        }
        entries[kept++] = entry;
    }
    return kept;
}

static void buildLiveArchive(int* retry) {
    LiveEntry* entries = nullptr;
    int count = 0, room = 0;
    for (LiveCopy* copy = global_liveCopies; copy; copy = copy->next) {
        if (!copy->marked) continue;
        if (count == room) {
            const int more = room ? room * 2 : 16;
            LiveEntry* grown = (LiveEntry*)realloc(entries, sizeof(LiveEntry) * (size_t)more);
            if (!grown) break;
            entries = grown;
            room = more;
        }
        if (!InterlockedExchange(&copy->marked, 0)) continue;
        memset(&entries[count], 0, sizeof(LiveEntry));
        entries[count].copy = copy;
        entries[count].flushed = InterlockedExchange(&copy->flushed, 0);
        entries[count].held = INVALID_HANDLE_VALUE;
        ++count;
    }
    if (!count) {
        free(entries);
        return;
    }
    const ULONGLONG began = GetTickCount64();
    (void)began;
    const char* why = whyNoLiveArchive();
    if (why) {
        if (!global_liveNoMountNoted) {
            global_liveNoMountNoted = 1;
            writeLog("ERROR " LOADER_TAG_LIVE_EDITS "no live archive is mounted, so edits made "
                     "during play reach the game only at the next start: %s", why);
        }
        free(entries);
        return;
    }
    if (global_liveArchiveCount >= liveArchivesMost) {
        for (int i = 0; i < count; ++i)
            noteLiveRefusal(entries[i].copy->game, "32 live archives are mounted this session");
        free(entries);
        return;
    }
    count = openLiveEntries(entries, count, retry);
    if (!count) {
        free(entries);
        return;
    }
    const int number = global_liveArchiveCount + 1;
    wchar_t archivePath[MAX_PATH];
    wchar_t shownName[64];
    PackFile* files = (PackFile*)calloc((size_t)count, sizeof(PackFile));
    LiveArchive* archive = (LiveArchive*)calloc(1, sizeof(LiveArchive));
    wchar_t* disabled = pathFromParts(global_ownFolderWide, L"disabled", 0, nullptr);
    const int named = _snwprintf_s(shownName, _countof(shownName), _TRUNCATE, L"%s%d%s",
                                   liveFileNameBegin, number, liveArchiveEnding) >= 0;
    const int pathMade = named && disabled
        && _snwprintf_s(archivePath, MAX_PATH, _TRUNCATE, L"%s\\%s", disabled, shownName) >= 0;
    const int memoryLeft = files && archive && disabled;
    if (disabled) CreateDirectoryW(disabled, nullptr);
    free(disabled);
    if (!memoryLeft || !pathMade || wcslen(archivePath) > partTwoPathMost) {
        for (int i = 0; i < count; ++i)
            noteLiveRefusal(entries[i].copy->game, memoryLeft
                            ? "the live archive's path is too long" : noMemoryReason);
        closeEntries(entries, count);
        free(files);
        free(archive);
        free(entries);
        return;
    }
    LooseFolder folder;
    memset(&folder, 0, sizeof(folder));
    folder.path = global_sharedEditsFolder;
    folder.archivePath = archivePath;
    folder.files = files;
    folder.fileCount = count;
    for (int i = 0; i < count; ++i) {
        files[i].relative = entries[i].copy->relative;
        files[i].recordName = entries[i].copy->full;
        files[i].gameName = (char*)entries[i].copy->game;
        files[i].folder = &folder;
        files[i].size = entries[i].size;
        files[i].held = entries[i].held;
    }
    const int written = writePackedArchive(&folder);
    closeEntries(entries, count);
    char* gamePath = written ? utf8Copy(archivePath) : nullptr;
    char* nameText = utf8Copy(shownName);
    if (!written || !gamePath) {
        int writerHeldOne = 0;
        for (int i = 0; i < count; ++i)
            writerHeldOne |= entries[i].flushed && entries[i].copy->writers;
        if (writerHeldOne) {
#if LOADER_LIVE_EDITS_BETA_LINES
            writeLog(LOADER_TAG_LIVE_EDITS "%s waits for the next change: a file changed while "
                     "its writer held it open", nameText ? nameText : "a live archive");
#endif
        } else {
            writeLog("ERROR " LOADER_TAG_LIVE_EDITS "%s could not be built, so %d edited file(s) "
                     "reach the game only after a later change or at the next start: %s",
                     nameText ? nameText : "a live archive", count,
                     written ? noMemoryReason : folder.failure);
        }
        markEntriesAgain(entries, count);
        free(gamePath);
        free(nameText);
        free(files);
        free(archive);
        free(entries);
        return;
    }
    global_liveArchiveCount = number;
    slashesToForward(gamePath);
    archive->gamePath = gamePath;
    archive->name = _wcsdup(shownName);
    archive->entries = entries;
    archive->count = count;
    for (int i = 0; i < count; ++i) {
        LiveCopy* copy = entries[i].copy;
        copy->servedSize = entries[i].size;
        copy->servedTime = entries[i].time;
        copy->hasServedFacts = 1;
#if LOADER_LIVE_EDITS_BETA_LINES
        writeLog(LOADER_TAG_LIVE_EDITS "%s holds %s, %llu bytes%s", nameText, copy->game,
                 (unsigned long long)entries[i].size,
                 entries[i].flushed && copy->writers ? ", read while its writer held it open" : "");
#endif
    }
#if LOADER_RELOAD_MODULE_TEST
    prepareReloadFromArchive(archive, &folder, archivePath);
#endif
#if LOADER_LIVE_EDITS_BETA_LINES
    writeLog(LOADER_TAG_LIVE_EDITS "%s was built in %llu ms", nameText,
             (unsigned long long)(GetTickCount64() - began));
#endif
    free(nameText);
    free(files);
    AcquireSRWLockExclusive(&global_liveReadyLock);
    if (global_liveReadyLast) global_liveReadyLast->next = archive;
    else global_liveReadyFirst = archive;
    global_liveReadyLast = archive;
    ReleaseSRWLockExclusive(&global_liveReadyLock);
    armLiveTick();
}

static void prepareMarkedReloads(int* retry) {
    for (LiveCopy* copy = global_liveCopies; copy; copy = copy->next) {
        if (!InterlockedExchange(&copy->marked, 0)) continue;
#if LOADER_RELOAD_MODULE_TEST
        prepareReloadFromCopy(copy, retry);
#else
        (void)retry;
#endif
    }
}

static DWORD WINAPI watchLiveEdits(LPVOID) {
    DWORD waitMs = INFINITE;
    while (WaitForSingleObject(global_liveEvent, waitMs) != WAIT_FAILED) {
        int retry = 0;
        LOADER_GUARD_TRY {
            if (inPartOne()) prepareMarkedReloads(&retry);
            else buildLiveArchive(&retry);
        } LOADER_GUARD_EXCEPT {
            writeLog("ERROR " LOADER_TAG_LIVE_EDITS "the work on edits made during play stopped "
                     "at a fault (see the ERROR report)");
        }
        waitMs = retry ? liveRetryMs : INFINITE;
    }
    return 0;
}

static void addLiveOverlay(LiveCopy* copy) {
    char prefix[sizeof(global_dataFolder) + MAX_PATH * 3 + 2];
    const int prefixMade = formatInto(prefix, sizeof(prefix), "%s/%s", global_dataFolder,
                                      copy->game);
    wchar_t* path = pathFromParts(global_sharedEditsFolder, copy->relative, 0, nullptr);
    char* replacement = path ? utf8Copy(pathHasPrefix(path) ? path + 4 : path) : nullptr;
    free(path);
    if (!prefixMade || !replacement) {
        noteLiveRefusal(copy->game, noMemoryReason);
        InterlockedExchange(&copy->overlayState, LOADER_LIVE_OVERLAY_REFUSED);
        free(replacement);
        return;
    }
    slashesToForward(replacement);
    const char* refused = nullptr;
    char words[128];
    if (strlen(prefix) >= fiosOverlayPathMost || strlen(replacement) >= fiosOverlayPathMost) {
        refused = "its path is too long for FIOS2";
    } else if (global_liveOverlayCount >= liveOverlaysMost) {
        refused = "FIOS2's limit of 64 overlays is reached";
    } else {
        FiosOverlay overlay;
        memset(&overlay, 0, sizeof(overlay));
        overlay.type = fiosOverlayOpaque;
        overlay.order = movieOverlayOrder;
        memcpy(overlay.prefix, prefix, strlen(prefix) + 1);
        memcpy(overlay.replacement, replacement, strlen(replacement) + 1);
        int32_t id = 0;
        const int32_t result = global_fiosOverlayAdd(&overlay, &id);
        if (result == 0) {
            ++global_liveOverlayCount;
            InterlockedExchange(&copy->overlayState, LOADER_LIVE_OVERLAY_ADDED);
#if LOADER_LIVE_EDITS_BETA_LINES
            writeLog(LOADER_TAG_LIVE_EDITS "overlay %d added: %s reads %s", id, prefix,
                     replacement);
#endif
        } else if ((uint32_t)result == 0x80820019u) {
            refused = "FIOS2's limit of 64 overlays is reached";
        } else {
            char errorName[64];
            fiosErrorName(result, errorName, sizeof(errorName));
            formatInto(words, sizeof(words), "FIOS2 refused its overlay (%s)", errorName);
            refused = words;
        }
    }
    if (refused) {
        noteLiveRefusal(copy->game, refused);
        InterlockedExchange(&copy->overlayState, LOADER_LIVE_OVERLAY_REFUSED);
    }
    free(replacement);
}

static void serveLiveCopiesPartOne() {
    for (LiveCopy* copy = global_liveCopies; copy; copy = copy->next) {
        if (InterlockedExchange(&copy->overlayWanted, 0)
            && copy->overlayState == LOADER_LIVE_OVERLAY_NONE) {
            if (global_fiosOverlayAdd) addLiveOverlay(copy);
            else InterlockedExchange(&copy->overlayState, LOADER_LIVE_OVERLAY_REFUSED);
        }
        if (InterlockedExchange(&copy->servePending, 0)
            && copy->overlayState == LOADER_LIVE_OVERLAY_ADDED)
            noteLiveEditServed(copy);
    }
}

static void addLiveMovieOverlay() {
    if (!InterlockedExchange(&global_liveMovieWanted, 0) || global_liveMovieAdded) return;
    global_liveMovieAdded = 1;
    for (int i = 0; i < global_movieFolderCount; ++i)
        if (wideNamesMatch(global_movieFolders[i].wideName, sharedEditsName)) return;
    static const char movieName[] = "movie1";
    wchar_t path[MAX_PATH];
    char prefix[sizeof(global_dataFolder) + 16];
    const int made = sharedEditsMoviePath(path, MAX_PATH);
    char* replacement = made ? utf8Copy(path) : nullptr;
    if (!global_fiosOverlayAdd || !replacement
        || !formatInto(prefix, sizeof(prefix), "%s/%ls", global_dataFolder, movieFolderName)) {
        noteLiveRefusal(movieName, !global_fiosOverlayAdd
                        ? "FIOS2's overlay function was not found" : noMemoryReason);
        free(replacement);
        return;
    }
    slashesToForward(replacement);
    if (strlen(prefix) >= fiosOverlayPathMost || strlen(replacement) >= fiosOverlayPathMost) {
        noteLiveRefusal(movieName, "its path is too long for FIOS2");
        free(replacement);
        return;
    }
    FiosOverlay overlay;
    memset(&overlay, 0, sizeof(overlay));
    overlay.type = fiosOverlayTranslucent;
    overlay.order = movieOverlayOrder;
    memcpy(overlay.prefix, prefix, strlen(prefix) + 1);
    memcpy(overlay.replacement, replacement, strlen(replacement) + 1);
    int32_t id = 0;
    const int32_t result = global_fiosOverlayAdd(&overlay, &id);
    if (result != 0) {
        char errorName[64], text[128];
        fiosErrorName(result, errorName, sizeof(errorName));
        formatInto(text, sizeof(text), "FIOS2 refused its overlay (%s)", errorName);
        noteLiveRefusal(movieName, text);
    } else {
#if LOADER_LIVE_EDITS_BETA_LINES
        writeLog(LOADER_TAG_LIVE_EDITS "overlay %d added: %s also reads %s", id, prefix,
                 replacement);
#endif
    }
    free(replacement);
}

static int archiveUpdateIsIdle(long long* jobs, int* step) {
    *jobs = 0;
    *step = -1;
    int idle = 0;
    LOADER_GUARD_TRY {
        const uint64_t counter = *global_archiveUpdateJobs;
        if (counter) *jobs = *(const long long*)(counter + archiveUpdateCountAt);
        const uint64_t steps = *global_archiveUpdateSteps;
        if (steps) *step = *(const int32_t*)(steps + archiveUpdateCountAt);
        idle = *jobs <= 0 && *step == 0;
    } LOADER_GUARD_EXCEPT {
        idle = 0;
    }
    return idle;
}

static void takeLiveArchive(LiveArchive* archive) {
    AcquireSRWLockExclusive(&global_liveReadyLock);
    global_liveReadyFirst = archive->next;
    if (!global_liveReadyFirst) global_liveReadyLast = nullptr;
    const int more = global_liveReadyFirst != nullptr;
    ReleaseSRWLockExclusive(&global_liveReadyLock);
    if (more) armLiveTick();
}

static void freeLiveArchive(LiveArchive* archive) {
#if LOADER_RELOAD_MODULE_TEST
    for (int i = 0; i < archive->count; ++i)
        if (archive->entries[i].reload) freeReload(archive->entries[i].reload);
#endif
    free(archive->gamePath);
    free(archive->name);
    free(archive->entries);
    free(archive);
}

static void refuseLiveArchive(LiveArchive* archive, const char* why) {
    for (int i = 0; i < archive->count; ++i) noteLiveRefusal(archive->entries[i].copy->game, why);
    freeLiveArchive(archive);
}

static void mountReadyLiveArchive() {
    AcquireSRWLockShared(&global_liveReadyLock);
    LiveArchive* archive = global_liveReadyFirst;
    ReleaseSRWLockShared(&global_liveReadyLock);
    if (!archive) return;
    long long jobs = 0;
    int step = -1;
    if (!archiveUpdateIsIdle(&jobs, &step)) {
#if LOADER_LIVE_EDITS_BETA_LINES
        if (!archive->deferrals)
            writeLog(LOADER_TAG_LIVE_EDITS "%ls waits: the archive update has %lld job(s) pending "
                     "and stands at step %d", archive->name, jobs, step);
#endif
        ++archive->deferrals;
        armLiveTick();
        return;
    }
    takeLiveArchive(archive);
    uint32_t held = 0, room = 0;
    const uint64_t system = (uint64_t)global_archiveSystem;
    if (!readDwordGuarded(system, &held) || !readDwordGuarded(system + 4, &room)
        || room < gameArchiveRoomLeast || room > gameArchiveRoomMost || held > room
        || held + gameArchiveRoomKept >= room) {
        refuseLiveArchive(archive, "the game's archive list has no room left");
        return;
    }
    const uint64_t id = global_archiveAdd(global_archiveSystem, archive->gamePath,
                                          global_dataFolder, modsPriorityGroup);
    if (!id) {
        refuseLiveArchive(archive, "the game's ArchiveSystem::Add did not add its live archive");
        return;
    }
#if LOADER_LIVE_EDITS_BETA_LINES
    writeLog(LOADER_TAG_LIVE_EDITS "%ls mounted, as archive %llu, after waiting %d frame(s); the "
             "archive update had %lld job(s) pending and stood at step %d", archive->name,
             (unsigned long long)id, archive->deferrals, jobs, step);
#endif
    for (int i = 0; i < archive->count; ++i) {
        noteLiveEditServed(archive->entries[i].copy);
#if LOADER_RELOAD_MODULE_TEST
        if (archive->entries[i].reload) {
            queueReload(archive->entries[i].reload);
            archive->entries[i].reload = nullptr;
        }
#endif
    }
    freeLiveArchive(archive);
}

static void startLiveBuildAfterFrames() {
    if (!global_liveBuildFrames) return;
    if (InterlockedDecrement(&global_liveBuildFrames)) {
        armLiveTick();
    } else if (global_liveEvent) {
        SetEvent(global_liveEvent);
    }
}

static void runLiveTick() {
    InterlockedExchange(&global_liveWork, 0);
    LOADER_GUARD_TRY {
#if LOADER_RELOAD_MODULE_TEST
        noteReloadFolderOnce();
#endif
        if (!global_dataFolder[0] && (global_firstMountSeen || !global_archiveHookPlaced)) {
            if (!global_liveNoFolderNoted) {
                global_liveNoFolderNoted = 1;
                writeLog("ERROR " LOADER_TAG_LIVE_EDITS "edits made during play reach the game "
                         "only at the next start: the game's data folder is not known");
            }
        } else if (!global_firstMountFinished) {
            armLiveTick();
        } else {
            if (inPartOne()) {
                serveLiveCopiesPartOne();
            } else {
                addLiveMovieOverlay();
                startLiveBuildAfterFrames();
                mountReadyLiveArchive();
            }
#if LOADER_RELOAD_MODULE_TEST
            runNextReload();
#endif
        }
    } LOADER_GUARD_EXCEPT {
        writeLog("ERROR " LOADER_TAG_LIVE_EDITS "the work on edits made during play stopped at a "
                 "fault in the game's frame (see the ERROR report)");
    }
}

static void onLiveTick(void*, void*) {
    if (global_liveWork) runLiveTick();
}

static void findArchiveUpdateCounters() {
    int matches = 0;
    const uint8_t* found = findPatternOnce(archiveUpdatePattern, &matches);
    if (!found) {
        formatInto(global_liveNoMountReason, sizeof(global_liveNoMountReason), "the game's archive "
                   "update was %s in the game's code", matches ? "found at more than one place"
                                                               : "not found");
        return;
    }
    int ok = 0;
    int32_t jobsDistance = 0, stepsDistance = 0;
    LOADER_GUARD_TRY {
        const uint8_t* steps = found + archiveUpdateStepsAt;
        memcpy(&jobsDistance, found + archiveUpdateJobsDistanceAt, 4);
        memcpy(&stepsDistance, steps + 3, 4);
        ok = memcmp(steps, archiveUpdateStepsOpening, sizeof(archiveUpdateStepsOpening)) == 0
          && memcmp(steps + 7, archiveUpdateStepsUse, sizeof(archiveUpdateStepsUse)) == 0;
    } LOADER_GUARD_EXCEPT {
        ok = 0;
    }
    if (!ok) {
        formatInto(global_liveNoMountReason, sizeof(global_liveNoMountReason), "the game's archive "
                   "update is not the code the loader was built for");
        return;
    }
    global_archiveUpdateJobs = (uint64_t*)(found + archiveUpdateJobsDistanceAt + 4 + jobsDistance);
    global_archiveUpdateSteps = (uint64_t*)(found + archiveUpdateStepsAt + 7 + stepsDistance);
}

static void placeLiveTick() {
    if (!inPartOne()) findArchiveUpdateCounters();
#if LOADER_RELOAD_MODULE_TEST
    findReloadCode();
#endif
    const int wantsThread = !inPartOne() || LOADER_RELOAD_MODULE_TEST;
    if (wantsThread) {
        global_liveEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        const HANDLE thread = global_liveEvent
            ? CreateThread(nullptr, 0, watchLiveEdits, nullptr, 0, nullptr) : nullptr;
        if (thread) {
            CloseHandle(thread);
        } else {
            const DWORD error = GetLastError();
            char words[768];
            windowsErrorTextUtf8(error, words, sizeof(words));
            writeLog("ERROR " LOADER_TAG_LIVE_EDITS "edits made during play reach the game only "
                     "at the next start: the loader's thread for them could not be started "
                     "(Windows error %lu: %s)", error, words);
            if (global_liveEvent) CloseHandle(global_liveEvent);
            global_liveEvent = nullptr;
            if (!inPartOne()) return;
        }
    }
    if (!LoaderHookFunction(nullptr, "ScriptManager::ListenerUpdate", listenerUpdateSignature,
                            onLiveTick, nullptr)) {
        writeLog("ERROR " LOADER_TAG_LIVE_EDITS "edits made during play reach the game only at "
                 "the next start: the game's ScriptManager::ListenerUpdate could not be hooked");
        return;
    }
    InterlockedExchange(&global_liveTickPlaced, 1);
#if LOADER_RELOAD_MODULE_TEST
    armLiveTick();
#endif
}

static void clearPendingNames(MappedName* name) {
    free(name->recordPath);
    name->recordPath = nullptr;
    free(name->removedPath);
    name->removedPath = nullptr;
    free(name->writtenPath);
    name->writtenPath = nullptr;
    free(name->placeholderPath);
    name->placeholderPath = nullptr;
    if (name->pendingSearch) {
        releaseSourceSearch(name->pendingSearch);
        free(name->pendingSearch);
        name->pendingSearch = nullptr;
    }
}

static void finishMappedName(int folder, MappedName* name, int succeeded) {
    if (name->recordPath && succeeded) {
        enterCopyLock();
        noteCopyWriter(name->recordPath, folder, name->pendingSearch, 0, 1);
        leaveCopyLock();
    }
    if (name->removedPath && succeeded) {
        enterCopyLock();
        CopyRecord* record = findCopyRecord(name->removedPath);
        if (record) {
            removeCopyRecord(record);
            saveCopyRecords();
        }
        leaveCopyLock();
    }
    if (name->writtenPath && succeeded) markWrittenPath(name->writtenPath);
    if (name->placeholderPath && !succeeded) DeleteFileW(name->placeholderPath);
    clearPendingNames(name);
}

static void noteCopyMade(int folder, const DataPath* data, const SourceSearch* search,
                         uint64_t total) {
#if LOADER_SHARED_EDITS_BETA_LINES
    char timeText[64];
    fileTimeText(&search->winner.time, timeText, sizeof(timeText));
    writeLog(LOADER_TAG_SHARED_EDITS "%s: a copy of %s was made from %s, %llu bytes, source "
             "time %s", global_redirectFolders[folder].nameText, data->full,
             search->winner.name, (unsigned long long)total, timeText);
#else
    (void)folder; (void)data; (void)search; (void)total;
#endif
}

static void noteFirstReadFromCopy(int folder, const DataPath* data) {
#if LOADER_SHARED_EDITS_BETA_LINES
    if (pathNotedBefore(hashOfPath(folder, 7, data->copy))) return;
    const DWORD kept = GetLastError();
    writeLog(LOADER_TAG_SHARED_EDITS "%s: %s is read from Shared Edits",
             global_redirectFolders[folder].nameText, data->full);
    SetLastError(kept);
#else
    (void)folder; (void)data;
#endif
}

static void failFirstCopy(int folder, const DataPath* data, const char* sourceName,
                          const char* reason, DWORD windowsError, DWORD failure, MappedName* out) {
    char text[1536];
    if (reason) {
        formatInto(text, sizeof(text), "ERROR SHARED EDITS %s: no copy of %s was made: %s %s",
                   global_redirectFolders[folder].nameText, data->full, sourceName, reason);
        if (windowsError == ERROR_SUCCESS) writeLog("%s", text);
        else deferWindowsLine(windowsError, text);
    } else {
        formatInto(text, sizeof(text), "ERROR SHARED EDITS %s: no copy of %s was made: %s could "
                   "not be copied", global_redirectFolders[folder].nameText, data->full,
                   sourceName);
        deferWindowsLine(windowsError, text);
    }
    out->failure = failure;
}

static int prepareCopyForWrite(int folder, const char* callName, const PathFacts* facts,
                               DataPath* data, int use, MappedName* out) {
    const int wantsContents = use == LOADER_USE_KEEP || use == LOADER_USE_CHANGE
                           || use == LOADER_USE_KEEP_DELETABLE;
    enterCopyLock();
    int ready = 1;
    if (!pathExists(data->copy)) {
        SourceSearch* search = (SourceSearch*)calloc(1, sizeof(SourceSearch));
        if (!search) {
            leaveCopyLock();
            failMapping(folder, callName, facts->full, use, noMemoryReason,
                        ERROR_NOT_ENOUGH_MEMORY, out);
            return 0;
        }
        searchSources(data->game, search);
        const char* failed = nullptr;
        if (search->winner.kind
            && !respellDataPath(data, search->winner.spelled, facts->extended, &failed)) {
            releaseSourceSearch(search);
            free(search);
            leaveCopyLock();
            failMapping(folder, callName, facts->full, use, failed ? failed : noMemoryReason,
                        ERROR_NOT_ENOUGH_MEMORY, out);
            return 0;
        }
        if (!search->winner.kind && wantsContents && heldOnlyInsideArchive(data->game)) {
            failFirstCopy(folder, data, "startup-dc-files.psarc",
                          "cannot be read: the file lies only inside that archive",
                          ERROR_SUCCESS, ERROR_FILE_NOT_FOUND, out);
            releaseSourceSearch(search);
            free(search);
            leaveCopyLock();
            return 0;
        }
        const int madeFolders = use != LOADER_USE_TRUNCATE || search->winner.kind;
        if (madeFolders) makeSharedEditsFolders(data->relative);
        if (use == LOADER_USE_TRUNCATE && search->winner.kind) {
            const HANDLE made = CreateFileW(data->copy, GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                            FILE_ATTRIBUTE_NORMAL, nullptr);
            if (made != INVALID_HANDLE_VALUE) {
                CloseHandle(made);
                out->placeholderPath = _wcsdup(data->copy);
            }
        }
        if (wantsContents && search->winner.kind) {
            uint64_t total = 0;
            const char* reason = nullptr;
            const DWORD error = makeCopyFromHit(&search->winner, data->copy, &total, &reason);
            if (error != ERROR_SUCCESS) {
                char reasonText[512];
                if (reason) formatInto(reasonText, sizeof(reasonText), "could not be read: %s",
                                       reason);
                failFirstCopy(folder, data, search->winner.name,
                              reason ? reasonText : nullptr,
                              reason ? ERROR_SUCCESS : error, ERROR_ACCESS_DENIED, out);
                ready = 0;
            } else {
                noteCopyWriter(data->full, folder, search, 1, 1);
                noteCopyMade(folder, data, search, total);
            }
            releaseSourceSearch(search);
            free(search);
            search = nullptr;
        } else {
            out->recordPath = _strdup(data->full);
            out->pendingSearch = search;
            search = nullptr;
        }
        if (search) {
            releaseSourceSearch(search);
            free(search);
        }
    } else if (use != LOADER_USE_DELETE && use != LOADER_USE_MOVE_SOURCE) {
        out->recordPath = _strdup(data->full);
    }
    leaveCopyLock();
    return ready;
}

static void mapDataPath(int folder, const char* callName, const PathFacts* facts, int use,
                        int mayCreate, MappedName* out) {
    static const char linkWhy[] = "a link into the game's folder would let writes "
                                  "change a game file";
    static const char staysWhy[] = "the game or a mod archive holds this file, and Shared "
                                   "Edits can only add";
    static const char archiveWhy[] = "a game archive cannot be replaced whole";
    if (!global_sharedEditsFolder[0]) {
        failMapping(folder, callName, facts->full, use, tooLongReason,
                    ERROR_FILENAME_EXCED_RANGE, out);
        return;
    }
    const char* failed = nullptr;
    DataPath data;
    if (!readDataPath(facts->relative, facts->extended, &data, &failed)) {
        failMapping(folder, callName, facts->full, use, failed ? failed : tooLongReason,
                    failed == noMemoryReason ? ERROR_NOT_ENOUGH_MEMORY
                                             : ERROR_FILENAME_EXCED_RANGE, out);
        releaseDataPath(&data);
        return;
    }
    const int gameFileExists = pathExists(facts->full);
    const int copyExists = pathExists(data.copy);
    const size_t length = wcslen(facts->relative);
    const int archive = gameFileExists && length > 6
                     && wideNamesMatch(facts->relative + length - 6, L".psarc");
    const char* refused = nullptr;
    int makeFolders = 0;
    int done = 0;
    int writes = 0;
    switch (use) {
        case LOADER_USE_READ:
            if (archive) {
                ArchiveStore* store = nullptr;
                wchar_t* archivePath = pathFromParts(global_gameFolderWide, facts->relative, 0,
                                                     nullptr);
                if (archivePath) {
                    store = findStoreByPath(archivePath);
                    free(archivePath);
                }
                if (store) {
                    out->store = store;
                    keepGamePath(facts, out);
                    done = 1;
                    break;
                }
            }
            if (copyExists) {
                noteFirstReadFromCopy(folder, &data);
                break;
            }
            if (gameFileExists) {
                keepGamePath(facts, out);
                done = 1;
                break;
            }
            if (mayCreate) {
                if (!prepareCopyForWrite(folder, callName, facts, &data, LOADER_USE_KEEP, out))
                    done = 1;
            }
            break;
        case LOADER_USE_LINK_TARGET:
            if (!copyExists && gameFileExists) refused = linkWhy;
            break;
        case LOADER_USE_FOLDER:
            makeFolders = 1;
            break;
        case LOADER_USE_REMOVE_FOLDER:
            if (gameFileExists) refused = staysWhy;
            break;
        case LOADER_USE_WRITE:
        case LOADER_USE_TRUNCATE:
            if (archive) {
                refused = archiveWhy;
                break;
            }
            if (!prepareCopyForWrite(folder, callName, facts, &data, use, out)) done = 1;
            writes = 1;
            break;
        case LOADER_USE_KEEP:
            if (archive) {
                ArchiveStore* store = storeForArchive(facts->relative);
                if (!store) {
                    failMapping(folder, callName, facts->full, use,
                                "its change store could not be made",
                                ERROR_NOT_ENOUGH_MEMORY, out);
                    done = 1;
                    break;
                }
                out->store = store;
                keepGamePath(facts, out);
                done = 1;
                break;
            }
            if (!prepareCopyForWrite(folder, callName, facts, &data, use, out)) done = 1;
            writes = 1;
            break;
        case LOADER_USE_CHANGE:
        case LOADER_USE_KEEP_DELETABLE:
            if (archive) {
                refused = archiveWhy;
                break;
            }
            if (!prepareCopyForWrite(folder, callName, facts, &data, use, out)) done = 1;
            writes = use != LOADER_USE_CHANGE || callChangesContents(callName);
            break;
        case LOADER_USE_DELETE_ON_CLOSE:
        case LOADER_USE_DELETE:
        case LOADER_USE_MOVE_SOURCE: {
            if (archive) {
                refused = use == LOADER_USE_DELETE_ON_CLOSE ? archiveWhy : staysWhy;
                break;
            }
            int held = gameFileExists;
            if (!held) {
                SourceSearch search;
                searchSources(data.game, &search);
                held = search.winner.kind != LOADER_WINNER_NONE;
                releaseSourceSearch(&search);
            }
            if (held) {
                refused = staysWhy;
            } else {
                out->removedPath = _strdup(data.full);
                makeFolders = use == LOADER_USE_DELETE_ON_CLOSE;
            }
            break;
        }
        default:
            break;
    }
    if (refused) {
        refuseMapping(folder, callName, facts->full, refused, out);
        clearPendingNames(out);
        releaseDataPath(&data);
        return;
    }
    if (done) {
        releaseDataPath(&data);
        return;
    }
    if (makeFolders) makeSharedEditsFolders(data.relative);
    if (writes) noteWrittenCopy(&data, out);
    out->path = data.copy;
    data.copy = nullptr;
    noteMapping(folder, callName, facts->full, out->path, "goes to");
    releaseDataPath(&data);
}

static void mapFileName(int folder, const char* callName, const wchar_t* name, int use,
                        int mayCreate, MappedName* out) {
    out->path = nullptr;
    out->failure = ERROR_SUCCESS;
    out->store = nullptr;
    out->recordPath = nullptr;
    out->removedPath = nullptr;
    out->pendingSearch = nullptr;
    out->writtenPath = nullptr;
    out->placeholderPath = nullptr;
    PathFacts facts;
    readPathFacts(name, &facts);
    if (facts.failed) {
        failMapping(folder, callName, name, use, facts.failed, facts.error, out);
        return;
    }
    switch (facts.place) {
        case LOADER_PLACE_OUTSIDE:
        case LOADER_PLACE_MODS:
            keepGamePath(&facts, out);
            break;
        case LOADER_PLACE_ABOVE_GAME_INI:
            out->path = pathFromParts(global_hostedFolders[folder], L"modloader.ini",
                                      facts.extended, nullptr);
            if (out->path) noteMapping(folder, callName, facts.full, out->path, "goes to");
            else failMapping(folder, callName, facts.full, use, noMemoryReason,
                             ERROR_NOT_ENOUGH_MEMORY, out);
            break;
        case LOADER_PLACE_DATA:
            mapDataPath(folder, callName, &facts, use, mayCreate, out);
            break;
        case LOADER_PLACE_OTHER:
            mapOtherPath(folder, callName, &facts, use, mayCreate, out);
            break;
        default:
            break;
    }
    releasePathFacts(&facts);
}

static uint64_t callPassedOn(void* function, const uint64_t* arguments, int count) {
    uint64_t sent[LOADER_ARGUMENTS_PASSED] = {};
    for (int i = 0; i < count && i < LOADER_ARGUMENTS_PASSED; ++i) sent[i] = arguments[i];
    return ((PassOnFunction)function)(sent[0], sent[1], sent[2], sent[3], sent[4], sent[5],
                                      sent[6], sent[7]);
}

static uint64_t passOnAsGiven(const StandInContext* context) {
    return callPassedOn(context->passOn, context->arguments,
                        context->call->argumentCount);
}

static HMODULE moduleHolding(const void* address) {
    HMODULE module = nullptr;
    if (!address || !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS
                                            | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                        (LPCWSTR)address, &module))
        return nullptr;
    return module;
}

static void* functionBesidePassOn(const void* passOn, const char* name) {
    const HMODULE module = moduleHolding(passOn);
    return module ? (void*)GetProcAddress(module, name) : nullptr;
}

static int errorNumberOf(DWORD error) {
    switch (error) {
        case ERROR_ACCESS_DENIED:        return EACCES;
        case ERROR_NOT_ENOUGH_MEMORY:    return ENOMEM;
        case ERROR_FILENAME_EXCED_RANGE: return ENAMETOOLONG;
        case ERROR_FILE_NOT_FOUND:
        case ERROR_PATH_NOT_FOUND:       return ENOENT;
        default:                         return EINVAL;
    }
}

static void setRuntimeError(const StandInContext* context, int number) {
    const RuntimeErrorFunction errorSlot =
        (RuntimeErrorFunction)functionBesidePassOn(context->passOn, "_errno");
    if (errorSlot) *errorSlot() = number;
}

static uint64_t failStandIn(const StandInContext* context, DWORD error) {
    const StandInCall* call = context->call;
    const int number = errorNumberOf(error);
    switch (call->failure) {
        case LOADER_FAILS_HANDLE:
            SetLastError(error);
            return (uint64_t)INVALID_HANDLE_VALUE;
        case LOADER_FAILS_HRESULT:
            SetLastError(error);
            return (uint64_t)(uint32_t)HRESULT_FROM_WIN32(error);
        case LOADER_FAILS_ATTRIBUTES:
            SetLastError(error);
            return (uint64_t)INVALID_FILE_ATTRIBUTES;
        case LOADER_FAILS_NULL:
            setRuntimeError(context, number);
            SetLastError(error);
            return 0;
        case LOADER_FAILS_MINUS_ONE:
            setRuntimeError(context, number);
            SetLastError(error);
            return ~0ull;
        case LOADER_FAILS_ERROR_NUMBER:
            if (call->outAt != LOADER_NO_ARGUMENT && context->arguments[call->outAt]) {
                if (call->shape == 1) *(FILE**)context->arguments[call->outAt] = nullptr;
                else *(int*)context->arguments[call->outAt] = -1;
            }
            setRuntimeError(context, number);
            SetLastError(error);
            return (uint64_t)number;
        default:
            SetLastError(error);
            return 0;
    }
}

static int nameIsReadable(const void* name, int narrow) {
    int readable = 0;
    LOADER_GUARD_TRY {
        volatile size_t length = narrow ? strnlen((const char*)name, LOADER_PATH_MOST + 1)
                                        : wcsnlen((const wchar_t*)name, LOADER_PATH_MOST + 1);
        (void)length;
        readable = 1;
    } LOADER_GUARD_EXCEPT { readable = 0; }
    return readable;
}

static UINT fileNameCodePage() {
    return AreFileApisANSI() ? CP_ACP : CP_OEMCP;
}

static wchar_t* wideOfNarrow(const char* text, UINT codePage, wchar_t* shortBuffer, size_t room) {
    if (MultiByteToWideChar(codePage, 0, text, -1, shortBuffer, (int)room)) return shortBuffer;
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) return nullptr;
    const int need = MultiByteToWideChar(codePage, 0, text, -1, nullptr, 0);
    if (need <= 0) return nullptr;
    wchar_t* out = (wchar_t*)malloc((size_t)need * sizeof(wchar_t));
    if (out && !MultiByteToWideChar(codePage, 0, text, -1, out, need)) {
        free(out);
        return nullptr;
    }
    return out;
}

static char* narrowOfWide(const wchar_t* text, UINT codePage) {
    const UINT resolved = codePage == CP_ACP ? GetACP()
                        : codePage == CP_OEMCP ? GetOEMCP() : codePage;
    const int utf8 = resolved == CP_UTF8;
    BOOL replaced = FALSE;
    const DWORD flags = utf8 ? 0 : WC_NO_BEST_FIT_CHARS;
    const int need = WideCharToMultiByte(codePage, flags, text, -1, nullptr, 0, nullptr,
                                         utf8 ? nullptr : &replaced);
    if (need <= 0 || replaced) return nullptr;
    char* out = (char*)malloc((size_t)need);
    if (out && !WideCharToMultiByte(codePage, flags, text, -1, out, need, nullptr,
                                    utf8 ? nullptr : &replaced)) {
        free(out);
        return nullptr;
    }
    return out;
}

static int pathHasPrefix(const wchar_t* path) {
    return path[0] == L'\\' && path[1] == L'\\' && path[2] == L'?' && path[3] == L'\\';
}

static uint64_t runProfileWide(const StandInContext* context, void* twin,
                               const wchar_t* fileName) {
    static const struct {
        uint8_t stringMask;
        int8_t  listAt;
        int8_t  bufferAt;
        int8_t  sizeAt;
        int8_t  fileAt;
    } shapes[] = {
        { 7, -1,  3,  4, 5 }, { 3, -1, -1, -1, 3 }, { 1, -1,  1,  2, 3 },
        { 0, -1,  0,  1, 2 }, { 3, -1, -1, -1, 4 }, { 7, -1, -1, -1, 3 },
        { 1,  1, -1, -1, 2 }, { 3, -1, -1, -1, 4 }
    };
    const auto* shape = &shapes[context->call->shape];
    const UINT codePage = fileNameCodePage();
    uint64_t sent[LOADER_ARGUMENTS_PASSED] = {};
    for (int i = 0; i < context->call->argumentCount; ++i) sent[i] = context->arguments[i];
    wchar_t* owned[4] = {};
    int ownedCount = 0;
    int ready = 1;
    for (int i = 0; i < 3; ++i) {
        if (!(shape->stringMask & (1 << i)) || !context->arguments[i]) continue;
        const int need = MultiByteToWideChar(codePage, 0, (const char*)context->arguments[i],
                                             -1, nullptr, 0);
        wchar_t* wide = need > 0 ? (wchar_t*)malloc((size_t)need * sizeof(wchar_t)) : nullptr;
        if (!wide) { ready = 0; break; }
        MultiByteToWideChar(codePage, 0, (const char*)context->arguments[i], -1, wide, need);
        owned[ownedCount++] = wide;
        sent[i] = (uint64_t)wide;
    }
    wchar_t* list = nullptr;
    if (ready && shape->listAt >= 0 && context->arguments[shape->listAt]) {
        const char* text = (const char*)context->arguments[shape->listAt];
        size_t length = 0;
        while (text[length] || text[length + 1]) ++length;
        length += 2;
        const int need = MultiByteToWideChar(codePage, 0, text, (int)length, nullptr, 0);
        list = need > 0 ? (wchar_t*)malloc((size_t)need * sizeof(wchar_t)) : nullptr;
        if (list) {
            MultiByteToWideChar(codePage, 0, text, (int)length, list, need);
            sent[shape->listAt] = (uint64_t)list;
        } else {
            ready = 0;
        }
    }
    wchar_t* buffer = nullptr;
    size_t bufferRoom = 0;
    if (ready && shape->bufferAt >= 0) {
        bufferRoom = (size_t)(uint32_t)context->arguments[shape->sizeAt];
        buffer = bufferRoom ? (wchar_t*)malloc(bufferRoom * sizeof(wchar_t)) : nullptr;
        if (bufferRoom && !buffer) ready = 0;
        else sent[shape->bufferAt] = (uint64_t)buffer;
    }
    sent[shape->fileAt] = (uint64_t)fileName;
    uint64_t result = 0;
    DWORD error = ERROR_NOT_ENOUGH_MEMORY;
    if (ready) {
        result = callPassedOn(twin, sent, context->call->argumentCount);
        error = GetLastError();
        if (buffer) {
            char* out = (char*)context->arguments[shape->bufferAt];
            const int converted = WideCharToMultiByte(codePage, 0, buffer,
                                                      (int)((uint32_t)result + 1), out,
                                                      (int)bufferRoom, nullptr, nullptr);
            result = converted > 0 ? (uint64_t)(converted - 1) : 0;
        }
    }
    for (int i = 0; i < ownedCount; ++i) free(owned[i]);
    free(list);
    free(buffer);
    SetLastError(error);
    return result;
}

static void adjustTrackedOpen(const StandInContext* context, uint64_t* sent, int useTwin);
static void noteTrackedOpen(const StandInContext* context, uint64_t result, ArchiveStore* store);
static int callSucceeded(const StandInCall* call, uint64_t result);
static int callIsOpen(const StandInCall* call);
static void dropTrackedStream(uint64_t stream);
static void noteWriterOpened(const StandInContext* context, uint64_t result, const char* full);
static void dropWriterStream(uint64_t stream);

static uint64_t runNamedCall(const StandInContext* context, const NameRequest* requests,
                             int requestCount) {
    const StandInCall* call = context->call;
    const char* callName = plainCallName(call);
    const DWORD entryError = GetLastError();
    WorkName names[LOADER_CALL_NAMES_MOST];
    for (int i = 0; i < requestCount; ++i) {
        names[i].wideOwned = nullptr;
        names[i].wide = nullptr;
        names[i].mapped.path = nullptr;
        names[i].mapped.failure = ERROR_SUCCESS;
        names[i].mapped.store = nullptr;
        names[i].mapped.recordPath = nullptr;
        names[i].mapped.removedPath = nullptr;
        names[i].mapped.pendingSearch = nullptr;
        names[i].mapped.writtenPath = nullptr;
        names[i].mapped.placeholderPath = nullptr;
        names[i].narrowMapped = nullptr;
    }
    const UINT codePage = call->narrow ? fileNameCodePage() : CP_ACP;
    DWORD failure = ERROR_SUCCESS;
    int anyMapped = 0;
    for (int i = 0; i < requestCount && failure == ERROR_SUCCESS; ++i) {
        const void* raw = (const void*)context->arguments[requests[i].at];
        if (!raw || !nameIsReadable(raw, call->narrow)) continue;
        WorkName* name = &names[i];
        if (call->narrow) {
            name->wideOwned = wideOfNarrow((const char*)raw, codePage, name->shortBuffer,
                                           LOADER_PATH_SMALL);
            if (!name->wideOwned) {
                noteUnmappedPath(context->folder, callName, L"(a name in the PC's code page)",
                                 noMemoryReason);
                if (requests[i].use != LOADER_USE_READ) failure = ERROR_NOT_ENOUGH_MEMORY;
                continue;
            }
            name->wide = name->wideOwned;
        } else {
            name->wide = (const wchar_t*)raw;
        }
        mapFileName(context->folder, callName, name->wide, requests[i].use,
                    requests[i].mayCreate, &name->mapped);
        if (name->mapped.failure != ERROR_SUCCESS) failure = name->mapped.failure;
        if (name->mapped.path) anyMapped = 1;
    }
    uint64_t result = 0;
    DWORD resultError = failure;
    int succeeded = 0;
    if (failure == ERROR_SUCCESS) {
        uint64_t sent[LOADER_ARGUMENTS_PASSED] = {};
        for (int i = 0; i < call->argumentCount; ++i) sent[i] = context->arguments[i];
        void* target = context->passOn;
        int useTwin = 0;
        if (call->narrow && anyMapped) {
            for (int i = 0; i < requestCount; ++i) {
                if (!names[i].mapped.path) continue;
                if (!pathHasPrefix(names[i].mapped.path))
                    names[i].narrowMapped = narrowOfWide(names[i].mapped.path, codePage);
                if (!names[i].narrowMapped) useTwin = 1;
            }
        }
        wchar_t modeWide[32];
        if (useTwin) {
            target = call->wideTwin ? functionBesidePassOn(context->passOn, call->wideTwin)
                                    : nullptr;
            if (!target) {
                int writes = 0;
                for (int i = 0; i < requestCount; ++i)
                    writes |= requests[i].use != LOADER_USE_READ;
                noteUnmappedPath(context->folder, callName, names[0].wide ? names[0].wide : L"",
                                 "its path cannot be written in the PC's code page and "
                                 "the same DLL has no wide form of the call");
                if (writes) resultError = ERROR_PROC_NOT_FOUND;
                target = context->passOn;
                useTwin = 0;
                for (int i = 0; i < requestCount; ++i) {
                    free(names[i].mapped.path);
                    names[i].mapped.path = nullptr;
                }
            }
        }
        if (resultError != ERROR_SUCCESS) {
            result = failStandIn(context, resultError);
        } else if (useTwin && call->kind == LOADER_KIND_PROFILE) {
            result = runProfileWide(context, target, names[0].mapped.path);
            resultError = GetLastError();
        } else {
            for (int i = 0; i < requestCount; ++i) {
                if (!names[i].wide) continue;
                if (useTwin) {
                    sent[requests[i].at] = (uint64_t)(names[i].mapped.path
                                                      ? names[i].mapped.path : names[i].wide);
                } else if (names[i].mapped.path) {
                    sent[requests[i].at] = call->narrow ? (uint64_t)names[i].narrowMapped
                                                        : (uint64_t)names[i].mapped.path;
                }
            }
            if (useTwin && call->kind == LOADER_KIND_FILE_MODE) {
                const char* mode = (const char*)context->arguments[call->extraAt];
                if (!MultiByteToWideChar(CP_ACP, 0, mode, -1, modeWide, _countof(modeWide)))
                    modeWide[0] = 0;
                sent[call->extraAt] = (uint64_t)modeWide;
            }
            ArchiveStore* trackedStore = requestCount == 1 && callIsOpen(call)
                                       ? names[0].mapped.store : nullptr;
            if (trackedStore) adjustTrackedOpen(context, sent, useTwin);
            SetLastError(entryError);
            result = callPassedOn(target, sent, call->argumentCount);
            resultError = GetLastError();
            succeeded = callSucceeded(call, result);
            if (!succeeded
                && (resultError == ERROR_SHARING_VIOLATION || resultError == ERROR_ACCESS_DENIED)) {
                int waited = 0;
                for (int i = 0; i < requestCount; ++i)
                    if (names[i].mapped.writtenPath && waitForLiveRead(names[i].mapped.writtenPath))
                        waited = 1;
                if (waited) {
                    SetLastError(entryError);
                    result = callPassedOn(target, sent, call->argumentCount);
                    resultError = GetLastError();
                    succeeded = callSucceeded(call, result);
                }
            }
            if (succeeded && trackedStore) noteTrackedOpen(context, result, trackedStore);
            if (succeeded && requestCount == 1 && callIsOpen(call) && names[0].mapped.writtenPath) {
                noteWriterOpened(context, result, names[0].mapped.writtenPath);
                free(names[0].mapped.writtenPath);
                names[0].mapped.writtenPath = nullptr;
            }
        }
    }
    for (int i = 0; i < requestCount; ++i) {
        if (names[i].wideOwned && names[i].wideOwned != names[i].shortBuffer)
            free(names[i].wideOwned);
        free(names[i].mapped.path);
        free(names[i].narrowMapped);
        finishMappedName(context->folder, &names[i].mapped, succeeded);
    }
    if (failure != ERROR_SUCCESS) return failStandIn(context, failure);
    SetLastError(resultError);
    return result;
}

static uint64_t runRowNames(const StandInContext* context) {
    NameRequest requests[LOADER_CALL_NAMES_MOST];
    for (int i = 0; i < context->call->nameCount; ++i) {
        requests[i].at = context->call->nameAt[i];
        requests[i].use = context->call->nameUse[i];
        requests[i].mayCreate = 0;
    }
    return runNamedCall(context, requests, context->call->nameCount);
}

static void requestFromAccess(DWORD access, DWORD flags, DWORD disposition,
                              NameRequest* request) {
    static const DWORD writingAccess = GENERIC_WRITE | GENERIC_ALL | MAXIMUM_ALLOWED
                                     | FILE_WRITE_DATA | FILE_APPEND_DATA | DELETE
                                     | FILE_WRITE_ATTRIBUTES | FILE_WRITE_EA | WRITE_DAC
                                     | WRITE_OWNER;
    request->at = 0;
    request->mayCreate = 0;
    const int creates = disposition == CREATE_ALWAYS || disposition == CREATE_NEW;
    if (creates) {
        request->use = LOADER_USE_WRITE;
        return;
    }
    if (disposition == TRUNCATE_EXISTING) {
        request->use = LOADER_USE_TRUNCATE;
        return;
    }
    if (flags & FILE_FLAG_DELETE_ON_CLOSE) {
        request->use = LOADER_USE_DELETE_ON_CLOSE;
        return;
    }
    if (access & DELETE) {
        request->use = LOADER_USE_KEEP_DELETABLE;
        return;
    }
    if (access & writingAccess) {
        request->use = LOADER_USE_KEEP;
        return;
    }
    request->use = LOADER_USE_READ;
    request->mayCreate = disposition == OPEN_ALWAYS;
}

static uint64_t runCreateFile(const StandInContext* context) {
    NameRequest request;
    requestFromAccess((DWORD)context->arguments[1], (DWORD)context->arguments[5],
                      (DWORD)context->arguments[4], &request);
    return runNamedCall(context, &request, 1);
}

static uint64_t runCreateFile2(const StandInContext* context) {
    const CREATEFILE2_EXTENDED_PARAMETERS* parameters =
        (const CREATEFILE2_EXTENDED_PARAMETERS*)context->arguments[4];
    NameRequest request;
    requestFromAccess((DWORD)context->arguments[1],
                      parameters ? parameters->dwFileFlags : 0,
                      (DWORD)context->arguments[3], &request);
    return runNamedCall(context, &request, 1);
}

static uint64_t runFileMode(const StandInContext* context) {
    const StandInCall* call = context->call;
    const void* mode = (const void*)context->arguments[call->extraAt];
    NameRequest request;
    request.at = call->nameAt[0];
    request.use = LOADER_USE_READ;
    request.mayCreate = 0;
    if (mode && nameIsReadable(mode, call->narrow)) {
        int first = 0, plus = 0, temporary = 0;
        for (int i = 0;; ++i) {
            const int letter = call->narrow ? ((const char*)mode)[i]
                                            : ((const wchar_t*)mode)[i];
            if (!letter || letter == ',') break;
            if (!first && letter != ' ') first = letter;
            if (letter == '+') plus = 1;
            if (letter == 'D') temporary = 1;
        }
        if (first == 'w') request.use = LOADER_USE_WRITE;
        else if (temporary) request.use = LOADER_USE_DELETE_ON_CLOSE;
        else if (first == 'a' || plus) request.use = LOADER_USE_KEEP;
    }
    const int reopens = strstr(call->name, "reopen") != nullptr;
    if (reopens) {
        const uint64_t old = context->arguments[call->outAt != LOADER_NO_ARGUMENT ? 3 : 2];
        if (old) {
            dropTrackedStream(old);
            dropWriterStream(old);
        }
    }
    return runNamedCall(context, &request, 1);
}

static uint64_t runLowOpen(const StandInContext* context) {
    static const int writeOnly = 0x0001, readWrite = 0x0002, append = 0x0008,
                     temporary = 0x0040, create = 0x0100, truncate = 0x0200,
                     exclusive = 0x0400;
    const int flags = context->call->extraAt != LOADER_NO_ARGUMENT
                    ? (int)context->arguments[context->call->extraAt]
                    : readWrite | create | truncate;
    NameRequest request;
    request.at = context->call->nameAt[0];
    request.mayCreate = 0;
    const int creatingAlone = (flags & create) && (flags & exclusive);
    if ((flags & truncate) || creatingAlone) {
        request.use = LOADER_USE_WRITE;
    } else if (flags & temporary) {
        request.use = LOADER_USE_DELETE_ON_CLOSE;
    } else if (flags & (writeOnly | readWrite | append)) {
        request.use = LOADER_USE_KEEP;
    } else {
        request.use = LOADER_USE_READ;
        request.mayCreate = (flags & create) != 0;
    }
    return runNamedCall(context, &request, 1);
}

static uint64_t runLibraryOpen(const StandInContext* context) {
    static const int openIn = 0x01, openOut = 0x02, openAppend = 0x08, openTruncate = 0x10;
    const int mode = (int)context->arguments[context->call->extraAt];
    NameRequest request;
    request.at = 0;
    request.mayCreate = 0;
    if (!(mode & (openOut | openAppend))) {
        request.use = LOADER_USE_READ;
    } else {
        const int truncates = (mode & openTruncate)
                           || ((mode & openOut) && !(mode & openIn) && !(mode & openAppend));
        request.use = truncates ? LOADER_USE_WRITE : LOADER_USE_KEEP;
    }
    return runNamedCall(context, &request, 1);
}

static uint64_t runSymbolicLink(const StandInContext* context) {
    const StandInCall* call = context->call;
    const void* rawLink = (const void*)context->arguments[0];
    const void* rawTarget = (const void*)context->arguments[1];
    if (!rawLink || !rawTarget || !nameIsReadable(rawLink, call->narrow)
        || !nameIsReadable(rawTarget, call->narrow))
        return passOnAsGiven(context);
    wchar_t targetSmall[LOADER_PATH_SMALL];
    wchar_t* targetOwned = nullptr;
    const wchar_t* target = (const wchar_t*)rawTarget;
    if (call->narrow) {
        targetOwned = wideOfNarrow((const char*)rawTarget, fileNameCodePage(), targetSmall,
                                   LOADER_PATH_SMALL);
        if (!targetOwned) return failStandIn(context, ERROR_NOT_ENOUGH_MEMORY);
        target = targetOwned;
    }
    uint64_t result = 0;
    NameRequest requests[2];
    requests[0].at = 0;
    requests[0].use = LOADER_USE_WRITE;
    requests[0].mayCreate = 0;
    requests[1].at = 1;
    requests[1].use = LOADER_USE_LINK_TARGET;
    requests[1].mayCreate = 0;
    int requestCount = 2;
    if (nameIsRelative(target)) {
        requestCount = 1;
        const DWORD entryError = GetLastError();
        wchar_t linkSmall[LOADER_PATH_SMALL];
        const wchar_t* linkName = (const wchar_t*)rawLink;
        wchar_t* linkOwned = nullptr;
        if (call->narrow) {
            linkOwned = wideOfNarrow((const char*)rawLink, fileNameCodePage(), linkSmall,
                                     LOADER_PATH_SMALL);
            linkName = linkOwned ? linkOwned : L"";
        }
        MappedName link = { nullptr, ERROR_SUCCESS };
        mapFileName(context->folder, plainCallName(call), linkName, LOADER_USE_WRITE, 0,
                    &link);
        int refused = 0;
        if (link.failure == ERROR_SUCCESS) {
            const wchar_t* linkPath = link.path ? link.path : linkName;
            const wchar_t* slash = wcsrchr(linkPath, L'\\');
            if (slash) {
                const size_t folderLength = (size_t)(slash - linkPath);
                const size_t targetLength = wcslen(target);
                wchar_t* joined = (wchar_t*)malloc((folderLength + targetLength + 2)
                                                   * sizeof(wchar_t));
                if (joined) {
                    memcpy(joined, linkPath, folderLength * sizeof(wchar_t));
                    joined[folderLength] = L'\\';
                    memcpy(joined + folderLength + 1, target,
                           (targetLength + 1) * sizeof(wchar_t));
                    PathFacts facts;
                    readPathFacts(joined, &facts);
                    if (!facts.failed && (facts.place == LOADER_PLACE_DATA
                                          || facts.place == LOADER_PLACE_OTHER)) {
                        refused = 1;
                        noteRefusedPath(context->folder, plainCallName(call), facts.full,
                                        "a link into the game's folder would let writes "
                                        "change a game file");
                    }
                    releasePathFacts(&facts);
                    free(joined);
                }
            }
        }
        free(link.path);
        finishMappedName(context->folder, &link, 0);
        if (linkOwned && linkOwned != linkSmall) free(linkOwned);
        SetLastError(entryError);
        if (refused) {
            if (targetOwned && targetOwned != targetSmall) free(targetOwned);
            return failStandIn(context, ERROR_ACCESS_DENIED);
        }
    }
    result = runNamedCall(context, requests, requestCount);
    if (targetOwned && targetOwned != targetSmall) free(targetOwned);
    return result;
}

static uint64_t runCurrentDirectory(const StandInContext* context) {
#if LOADER_REDIRECT_BETA_LINES
    const void* raw = (const void*)context->arguments[0];
    if (raw && nameIsReadable(raw, context->call->narrow)) {
        const DWORD kept = GetLastError();
        wchar_t shortBuffer[LOADER_PATH_SMALL];
        wchar_t* owned = nullptr;
        const wchar_t* name = (const wchar_t*)raw;
        if (context->call->narrow) {
            owned = wideOfNarrow((const char*)raw, fileNameCodePage(), shortBuffer,
                                 LOADER_PATH_SMALL);
            name = owned ? owned : L"(a name in the PC's code page)";
        }
        if (!pathNotedBefore(hashOfPath(context->folder, 5, name))) {
            char text[1400];
            pathTextForLog(name, text, sizeof(text));
            writeLog(LOADER_TAG_REDIRECT "%s: %s to %s is passed on unchanged",
                     global_redirectFolders[context->folder].nameText,
                     plainCallName(context->call), text);
        }
        if (owned && owned != shortBuffer) free(owned);
        SetLastError(kept);
    }
#endif
    return passOnAsGiven(context);
}

static uint64_t runLoadLibrary(const StandInContext* context) {
    static const DWORD searchFlags = LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR
                                   | LOAD_LIBRARY_SEARCH_APPLICATION_DIR
                                   | LOAD_LIBRARY_SEARCH_USER_DIRS
                                   | LOAD_LIBRARY_SEARCH_SYSTEM32
                                   | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS;
    const StandInCall* call = context->call;
    const void* raw = (const void*)context->arguments[0];
    if (!raw || !nameIsReadable(raw, call->narrow)) return passOnAsGiven(context);
    const DWORD given = call->extraAt != LOADER_NO_ARGUMENT
                      ? (DWORD)context->arguments[call->extraAt] : 0;
    wchar_t shortBuffer[LOADER_PATH_SMALL];
    wchar_t* owned = nullptr;
    const wchar_t* name = (const wchar_t*)raw;
    if (call->narrow) {
        owned = wideOfNarrow((const char*)raw, fileNameCodePage(), shortBuffer, LOADER_PATH_SMALL);
        if (!owned) return passOnAsGiven(context);
        name = owned;
    }
    const DWORD entryError = GetLastError();
    wchar_t* chosen = nullptr;
    const wchar_t* slash = wcspbrk(name, L"\\/:");
    if (slash) {
        MappedName mapped;
        mapFileName(context->folder, plainCallName(call), name, LOADER_USE_READ, 0, &mapped);
        chosen = mapped.path;
    } else if (name[0]) {
        size_t length = wcslen(name);
        const int dotted = wcschr(name, L'.') != nullptr;
        wchar_t* candidate = (wchar_t*)malloc((length + 5) * sizeof(wchar_t));
        if (candidate) {
            memcpy(candidate, name, (length + 1) * sizeof(wchar_t));
            if (!dotted) wcscat_s(candidate, length + 5, L".dll");
            wchar_t* own = pathFromParts(global_hostedFolders[context->folder], candidate, 0,
                                         nullptr);
            free(candidate);
            if (own && pathExists(own)) {
                chosen = own;
                noteMapping(context->folder, plainCallName(call), name, own, "loads from");
            } else {
                free(own);
            }
        }
    }
    uint64_t result = 0;
    if (chosen) {
        const DWORD flags = (given & ~searchFlags) | LOAD_WITH_ALTERED_SEARCH_PATH;
        SetLastError(entryError);
        result = (uint64_t)LoadLibraryExW(chosen, nullptr, flags);
        const DWORD error = GetLastError();
        free(chosen);
        if (owned && owned != shortBuffer) free(owned);
        SetLastError(error);
        return result;
    }
    if (owned && owned != shortBuffer) free(owned);
    SetLastError(entryError);
    return passOnAsGiven(context);
}

static uint64_t runGetProcedure(const StandInContext* context) {
    const HMODULE module = (HMODULE)context->arguments[0];
    const char* name = (const char*)context->arguments[1];
    const uint64_t real = passOnAsGiven(context);
    if (!real || (uint64_t)name <= 0xFFFF || !nameIsReadable(name, 1)) return real;
    const DWORD kept = GetLastError();
    const int call = findStandInCall(name);
    uint64_t result = real;
    if (call >= 0) {
        char path[MAX_PATH];
        const DWORD length = GetModuleFileNameA(module, path, MAX_PATH);
        if (length && length < MAX_PATH) {
            const char* slash = strrchr(path, '\\');
            if (familyOfDll(slash ? slash + 1 : path) == standInCalls[call].family) {
                const uint64_t standIn = standInFor(context->folder, call, (void*)real);
                if (standIn) result = standIn;
            }
        }
    }
    SetLastError(kept);
    return result;
}

enum TrackedKeyKind {
    LOADER_TRACK_HANDLE,
    LOADER_TRACK_STREAM,
    LOADER_TRACK_DESCRIPTOR,
    LOADER_TRACK_MAPPING,
    LOADER_TRACK_VIEW
};

struct TrackedFile {
    ArchiveStore* store;
    uint64_t      position;
    uint64_t      fileId;
    DWORD         volume;
    int           folder;
    int           canRead;
    int           canWrite;
    int           append;
    int           overlapped;
    int           atEnd;
    int           failed;
    int           pushedCount;
    uint8_t       pushed[16];
    uint64_t      handleValue;
    int           descriptor;
    uint64_t      mappingSize;
    uint64_t      viewLength;
    uint64_t      viewOffset;
    int           viewWrites;
    uint8_t**     viewPages;
    uint64_t      viewPageCount;
    uint64_t      bytesRead;
    uint64_t      bytesWritten;
    LONG          keys;
};

struct TrackedKey {
    TrackedKey*  next;
    int          kind;
    uint64_t     value;
    TrackedFile* file;
};

struct TrackedUse {
    TrackedFile* file;
};

struct CompletionCall {
    LPOVERLAPPED_COMPLETION_ROUTINE routine;
    DWORD                           error;
    DWORD                           bytes;
    OVERLAPPED*                     overlapped;
};

static const DWORD statusFailed = 0xC0000001u;
static const DWORD statusEndOfFile = 0xC0000011u;

static TrackedKey* volatile global_trackedKeys = nullptr;
static SRWLOCK              global_trackedLock = SRWLOCK_INIT;

static TrackedKey* findKeyLocked(int kind, uint64_t value) {
    TrackedKey* key = global_trackedKeys;
    while (key && !(key->kind == kind && key->value == value)) key = key->next;
    return key;
}

static void identityOfHandle(HANDLE handle, DWORD* volume, uint64_t* fileId, int* known) {
    BY_HANDLE_FILE_INFORMATION facts;
    *known = GetFileInformationByHandle(handle, &facts);
    if (*known) {
        *volume = facts.dwVolumeSerialNumber;
        *fileId = ((uint64_t)facts.nFileIndexHigh << 32) | facts.nFileIndexLow;
    }
}

static TrackedFile* newTrackedFile(ArchiveStore* store, int folder) {
    TrackedFile* file = (TrackedFile*)calloc(1, sizeof(TrackedFile));
    if (!file) return nullptr;
    file->store = store;
    file->folder = folder;
    file->descriptor = -1;
    EnterCriticalSection(&store->lock);
    ++store->open;
    LeaveCriticalSection(&store->lock);
    return file;
}

static int addTrackedKey(TrackedFile* file, int kind, uint64_t value) {
    TrackedKey* key = (TrackedKey*)malloc(sizeof(TrackedKey));
    if (!key) return 0;
    key->kind = kind;
    key->value = value;
    key->file = file;
    AcquireSRWLockExclusive(&global_trackedLock);
    key->next = global_trackedKeys;
    global_trackedKeys = key;
    ++file->keys;
    ReleaseSRWLockExclusive(&global_trackedLock);
    return 1;
}

static const uint64_t viewPageBytes = 4096;

static void releaseViewPages(TrackedFile* view) {
    if (!view->viewPages) return;
    for (uint64_t page = 0; page < view->viewPageCount; ++page) free(view->viewPages[page]);
    free(view->viewPages);
    view->viewPages = nullptr;
}

static int startViewPages(TrackedFile* view) {
    view->viewPageCount = (view->viewLength + viewPageBytes - 1) / viewPageBytes;
    view->viewPages = (uint8_t**)calloc((size_t)view->viewPageCount + 1, sizeof(uint8_t*));
    return view->viewPages != nullptr;
}

static int holdViewPages(TrackedFile* view, uint64_t first, uint64_t last) {
    for (uint64_t page = first / viewPageBytes; page * viewPageBytes < last; ++page) {
        if (view->viewPages[page]) continue;
        view->viewPages[page] = (uint8_t*)malloc((size_t)viewPageBytes);
        if (!view->viewPages[page]) return 0;
    }
    return 1;
}

static void copyViewPage(TrackedFile* view, const uint8_t* base, uint64_t page) {
    const uint64_t at = page * viewPageBytes;
    const uint64_t left = view->viewLength - at;
    memcpy(view->viewPages[page], base + (size_t)at,
           (size_t)(left < viewPageBytes ? left : viewPageBytes));
}

static void overlayViewPages(const TrackedFile* view, uint64_t at, uint8_t* out, uint32_t length) {
    const uint64_t end = at + length;
    for (uint64_t page = at / viewPageBytes; page * viewPageBytes < end; ++page) {
        const uint8_t* kept = view->viewPages[page];
        if (!kept) continue;
        const uint64_t pageAt = page * viewPageBytes;
        const uint64_t first = pageAt > at ? pageAt : at;
        const uint64_t pageEnd = pageAt + viewPageBytes;
        const uint64_t last = pageEnd < end ? pageEnd : end;
        memcpy(out + (size_t)(first - at), kept + (size_t)(first - pageAt), (size_t)(last - first));
    }
}

static void trackedFileClosed(TrackedFile* file) {
    ArchiveStore* store = file->store;
    EnterCriticalSection(&store->lock);
    const DWORD saved = saveStore(store);
    const int last = --store->open == 0;
    const int wanted = last && store->changedSinceRun;
    LeaveCriticalSection(&store->lock);
    if (saved != ERROR_SUCCESS) {
        char text[768];
        windowsErrorTextUtf8(saved, text, sizeof(text));
        writeLog("ERROR SHARED EDITS the changes written into %s could not be saved "
                 "(Windows error %lu: %s)", store->archiveName, saved, text);
    }
#if LOADER_SHARED_EDITS_BETA_LINES
    writeLog(LOADER_TAG_SHARED_EDITS "%s: %s closed: %llu bytes read, %llu bytes written, the "
             "changes hold %lu ranges", global_redirectFolders[file->folder].nameText,
             store->archiveName, (unsigned long long)file->bytesRead,
             (unsigned long long)file->bytesWritten, (unsigned long)store->rangeCount);
#endif
    if (wanted) requestStoreRun(store);
    releaseViewPages(file);
    free(file);
}

static int removeTrackedKey(int kind, uint64_t value, TrackedFile** closed) {
    *closed = nullptr;
    AcquireSRWLockExclusive(&global_trackedLock);
    TrackedKey* volatile* link = &global_trackedKeys;
    while (*link && !((*link)->kind == kind && (*link)->value == value))
        link = &(*link)->next;
    TrackedKey* key = *link;
    int found = 0;
    if (key) {
        found = 1;
        *link = key->next;
        if (--key->file->keys == 0) *closed = key->file;
    }
    ReleaseSRWLockExclusive(&global_trackedLock);
    free(key);
    return found;
}

static int beginTracked(int kind, uint64_t value, TrackedUse* use) {
    if (!global_trackedKeys) return 0;
    AcquireSRWLockShared(&global_trackedLock);
    TrackedKey* key = findKeyLocked(kind, value);
    if (!key) {
        ReleaseSRWLockShared(&global_trackedLock);
        return 0;
    }
    if (kind == LOADER_TRACK_HANDLE) {
        DWORD volume = 0;
        uint64_t fileId = 0;
        int known = 0;
        identityOfHandle((HANDLE)value, &volume, &fileId, &known);
        if (!known || volume != key->file->volume || fileId != key->file->fileId) {
            ReleaseSRWLockShared(&global_trackedLock);
            TrackedFile* closed = nullptr;
            removeTrackedKey(kind, value, &closed);
            if (closed) trackedFileClosed(closed);
            return 0;
        }
    }
    use->file = key->file;
    return 1;
}

static void endTracked() {
    ReleaseSRWLockShared(&global_trackedLock);
}

static void noteStoreWriter(ArchiveStore* store, int folder) {
    addWriterName(&store->writers, global_redirectFolders[folder].nameText);
}

static DWORD fileRead(TrackedFile* file, uint64_t at, void* into, uint32_t length, uint32_t* got) {
    *got = 0;
    if (!file->canRead) return ERROR_ACCESS_DENIED;
    ArchiveStore* store = file->store;
    DWORD error = ERROR_SUCCESS;
    EnterCriticalSection(&store->lock);
    if (at < store->logicalSize) {
        const uint64_t left = store->logicalSize - at;
        const uint32_t take = left < length ? (uint32_t)left : length;
        if (storeReadLocked(store, at, (uint8_t*)into, take)) *got = take;
        else error = GetLastError() ? GetLastError() : ERROR_READ_FAULT;
    }
    LeaveCriticalSection(&store->lock);
    file->bytesRead += *got;
    return error;
}

static DWORD fileWrite(TrackedFile* file, uint64_t* at, const void* from, uint32_t length) {
    if (!file->canWrite) return ERROR_ACCESS_DENIED;
    ArchiveStore* store = file->store;
    EnterCriticalSection(&store->lock);
    if (file->append) *at = store->logicalSize;
    noteStoreWriter(store, file->folder);
    const DWORD error = storeWriteBytes(store, *at, (const uint8_t*)from, length);
    LeaveCriticalSection(&store->lock);
    if (error == ERROR_SUCCESS) file->bytesWritten += length;
    return error;
}

static DWORD flushTracked(TrackedFile* file) {
    ArchiveStore* store = file->store;
    EnterCriticalSection(&store->lock);
    const DWORD error = saveStore(store);
    const int changed = store->changedSinceRun;
    LeaveCriticalSection(&store->lock);
    if (error == ERROR_SUCCESS && file->canWrite && changed) requestStoreRun(store);
    return error;
}

static uint64_t logicalSizeOf(TrackedFile* file) {
    EnterCriticalSection(&file->store->lock);
    const uint64_t size = file->store->logicalSize;
    LeaveCriticalSection(&file->store->lock);
    return size;
}

static void closedAfterCall(int kind, uint64_t value) {
    TrackedFile* closed = nullptr;
    removeTrackedKey(kind, value, &closed);
    if (closed) trackedFileClosed(closed);
}

static void finishOverlapped(OVERLAPPED* overlapped, DWORD status, DWORD bytes) {
    overlapped->Internal = status;
    overlapped->InternalHigh = bytes;
    if (overlapped->hEvent)
        SetEvent((HANDLE)((uintptr_t)overlapped->hEvent & ~(uintptr_t)1));
}

static VOID CALLBACK runCompletionCall(ULONG_PTR parameter) {
    CompletionCall* call = (CompletionCall*)parameter;
    const LPOVERLAPPED_COMPLETION_ROUTINE routine = call->routine;
    const DWORD error = call->error;
    const DWORD bytes = call->bytes;
    OVERLAPPED* overlapped = call->overlapped;
    free(call);
    routine(error, bytes, overlapped);
}

static uint64_t refuseTrackedCall(const StandInContext* context, TrackedFile* file, DWORD error,
                                  const char* why) {
    noteRefusedPath(context->folder, plainCallName(context->call), file->store->archivePath, why);
    endTracked();
    SetLastError(error);
    return 0;
}

static uint64_t runTrackedReadFile(const StandInContext* context, int ex) {
    TrackedUse use;
    if (!beginTracked(LOADER_TRACK_HANDLE, context->arguments[0], &use))
        return passOnAsGiven(context);
    TrackedFile* file = use.file;
    void* into = (void*)context->arguments[1];
    const uint32_t length = (uint32_t)context->arguments[2];
    DWORD* gotOut = ex ? nullptr : (DWORD*)context->arguments[3];
    OVERLAPPED* overlapped = (OVERLAPPED*)context->arguments[ex ? 3 : 4];
    uint64_t at = file->position;
    if (overlapped) at = ((uint64_t)overlapped->OffsetHigh << 32) | overlapped->Offset;
    uint32_t got = 0;
    DWORD error = fileRead(file, at, into, length, &got);
    if (gotOut) *gotOut = got;
    if (ex) {
        CompletionCall* call = (CompletionCall*)malloc(sizeof(CompletionCall));
        if (!call) {
            endTracked();
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            return 0;
        }
        call->routine = (LPOVERLAPPED_COMPLETION_ROUTINE)context->arguments[4];
        call->error = error != ERROR_SUCCESS ? error : (length && !got ? ERROR_HANDLE_EOF : 0);
        call->bytes = got;
        call->overlapped = overlapped;
        if (overlapped) {
            overlapped->Internal = call->error;
            overlapped->InternalHigh = got;
        }
        if (!file->overlapped) file->position = at + got;
        endTracked();
        if (!QueueUserAPC(runCompletionCall, GetCurrentThread(), (ULONG_PTR)call)) {
            const DWORD queued = GetLastError();
            free(call);
            SetLastError(queued);
            return 0;
        }
        SetLastError(ERROR_SUCCESS);
        return 1;
    }
    if (error != ERROR_SUCCESS) {
        if (overlapped) finishOverlapped(overlapped, statusFailed, 0);
        endTracked();
        SetLastError(error);
        return 0;
    }
    if (overlapped) {
        if (!got && length) {
            finishOverlapped(overlapped, statusEndOfFile, 0);
            endTracked();
            SetLastError(ERROR_HANDLE_EOF);
            return 0;
        }
        finishOverlapped(overlapped, 0, got);
    }
    if (!overlapped || !file->overlapped) file->position = at + got;
    endTracked();
    SetLastError(ERROR_SUCCESS);
    return 1;
}

static uint64_t runTrackedWriteFile(const StandInContext* context, int ex) {
    TrackedUse use;
    if (!beginTracked(LOADER_TRACK_HANDLE, context->arguments[0], &use))
        return passOnAsGiven(context);
    TrackedFile* file = use.file;
    const void* from = (const void*)context->arguments[1];
    const uint32_t length = (uint32_t)context->arguments[2];
    DWORD* wroteOut = ex ? nullptr : (DWORD*)context->arguments[3];
    OVERLAPPED* overlapped = (OVERLAPPED*)context->arguments[ex ? 3 : 4];
    uint64_t at = file->position;
    if (overlapped) {
        at = ((uint64_t)overlapped->OffsetHigh << 32) | overlapped->Offset;
        if (overlapped->Offset == 0xFFFFFFFFu && overlapped->OffsetHigh == 0xFFFFFFFFu)
            at = logicalSizeOf(file);
    }
    const DWORD error = fileWrite(file, &at, from, length);
    if (wroteOut) *wroteOut = error == ERROR_SUCCESS ? length : 0;
    if (ex) {
        CompletionCall* call = (CompletionCall*)malloc(sizeof(CompletionCall));
        if (!call) {
            endTracked();
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            return 0;
        }
        call->routine = (LPOVERLAPPED_COMPLETION_ROUTINE)context->arguments[4];
        call->error = error;
        call->bytes = error == ERROR_SUCCESS ? length : 0;
        call->overlapped = overlapped;
        if (overlapped) {
            overlapped->Internal = call->error;
            overlapped->InternalHigh = call->bytes;
        }
        if (!file->overlapped && error == ERROR_SUCCESS) file->position = at + length;
        endTracked();
        if (!QueueUserAPC(runCompletionCall, GetCurrentThread(), (ULONG_PTR)call)) {
            const DWORD queued = GetLastError();
            free(call);
            SetLastError(queued);
            return 0;
        }
        SetLastError(ERROR_SUCCESS);
        return 1;
    }
    if (error != ERROR_SUCCESS) {
        if (overlapped) finishOverlapped(overlapped, statusFailed, 0);
        endTracked();
        SetLastError(error);
        return 0;
    }
    if (overlapped) finishOverlapped(overlapped, 0, length);
    if (!overlapped || !file->overlapped) file->position = at + length;
    endTracked();
    SetLastError(ERROR_SUCCESS);
    return 1;
}

static int movePosition(TrackedFile* file, int64_t distance, DWORD method, uint64_t* result) {
    uint64_t base = 0;
    if (method == FILE_CURRENT) base = file->position;
    else if (method == FILE_END) base = logicalSizeOf(file);
    else if (method != FILE_BEGIN) return 0;
    const int64_t target = (int64_t)base + distance;
    if (target < 0) return 0;
    file->position = (uint64_t)target;
    file->atEnd = 0;
    file->pushedCount = 0;
    *result = (uint64_t)target;
    return 1;
}

static uint64_t runTrackedSetPointer(const StandInContext* context) {
    TrackedUse use;
    if (!beginTracked(LOADER_TRACK_HANDLE, context->arguments[0], &use))
        return passOnAsGiven(context);
    LONG* highOut = (LONG*)context->arguments[2];
    const LONG low = (LONG)context->arguments[1];
    int64_t distance = highOut ? (int64_t)(((uint64_t)(uint32_t)*highOut << 32) | (uint32_t)low)
                               : (int64_t)low;
    uint64_t result = 0;
    if (!movePosition(use.file, distance, (DWORD)context->arguments[3], &result)) {
        endTracked();
        SetLastError(ERROR_NEGATIVE_SEEK);
        return INVALID_SET_FILE_POINTER;
    }
    if (highOut) *highOut = (LONG)(result >> 32);
    endTracked();
    SetLastError(ERROR_SUCCESS);
    return (uint32_t)result;
}

static uint64_t runTrackedSetPointerEx(const StandInContext* context) {
    TrackedUse use;
    if (!beginTracked(LOADER_TRACK_HANDLE, context->arguments[0], &use))
        return passOnAsGiven(context);
    uint64_t result = 0;
    const int ok = movePosition(use.file, (int64_t)context->arguments[1],
                                (DWORD)context->arguments[3], &result);
    if (ok && context->arguments[2]) ((LARGE_INTEGER*)context->arguments[2])->QuadPart = (LONGLONG)result;
    endTracked();
    SetLastError(ok ? ERROR_SUCCESS : ERROR_NEGATIVE_SEEK);
    return (uint64_t)ok;
}

static uint64_t runTrackedGetSize(const StandInContext* context, int ex) {
    TrackedUse use;
    if (!beginTracked(LOADER_TRACK_HANDLE, context->arguments[0], &use))
        return passOnAsGiven(context);
    const uint64_t size = logicalSizeOf(use.file);
    endTracked();
    SetLastError(ERROR_SUCCESS);
    if (ex) {
        if (!context->arguments[1]) return 0;
        ((LARGE_INTEGER*)context->arguments[1])->QuadPart = (LONGLONG)size;
        return 1;
    }
    if (context->arguments[1]) *(DWORD*)context->arguments[1] = (DWORD)(size >> 32);
    return (uint32_t)size;
}

static uint64_t runTrackedGetInformation(const StandInContext* context, int ex) {
    TrackedUse use;
    const int tracked = beginTracked(LOADER_TRACK_HANDLE, context->arguments[0], &use);
    uint64_t size = 0;
    if (tracked) {
        size = logicalSizeOf(use.file);
        endTracked();
    }
    const uint64_t result = passOnAsGiven(context);
    if (!tracked || !result) return result;
    if (ex) {
        if ((int)context->arguments[1] == 1 && context->arguments[2]
            && (DWORD)context->arguments[3] >= sizeof(FILE_STANDARD_INFO))
            ((FILE_STANDARD_INFO*)context->arguments[2])->EndOfFile.QuadPart = (LONGLONG)size;
    } else if (context->arguments[1]) {
        BY_HANDLE_FILE_INFORMATION* facts = (BY_HANDLE_FILE_INFORMATION*)context->arguments[1];
        facts->nFileSizeHigh = (DWORD)(size >> 32);
        facts->nFileSizeLow = (DWORD)size;
    }
    return result;
}

static uint64_t runTrackedSetEnd(const StandInContext* context) {
    TrackedUse use;
    if (!beginTracked(LOADER_TRACK_HANDLE, context->arguments[0], &use))
        return passOnAsGiven(context);
    TrackedFile* file = use.file;
    DWORD error = ERROR_ACCESS_DENIED;
    if (file->canWrite) {
        EnterCriticalSection(&file->store->lock);
        noteStoreWriter(file->store, file->folder);
        error = storeSetLogicalSize(file->store, file->position) ? ERROR_SUCCESS
                                                                 : ERROR_NOT_ENOUGH_MEMORY;
        LeaveCriticalSection(&file->store->lock);
    }
    endTracked();
    SetLastError(error);
    return error == ERROR_SUCCESS;
}

static uint64_t runTrackedFlushHandle(const StandInContext* context) {
    TrackedUse use;
    if (!beginTracked(LOADER_TRACK_HANDLE, context->arguments[0], &use))
        return passOnAsGiven(context);
    const DWORD error = flushTracked(use.file);
    endTracked();
    SetLastError(error);
    return error == ERROR_SUCCESS;
}

static uint64_t runTrackedCloseHandle(const StandInContext* context) {
    const uint64_t handle = context->arguments[0];
    const uint64_t result = passOnAsGiven(context);
    const DWORD error = GetLastError();
    if (result && global_trackedKeys) {
        closedAfterCall(LOADER_TRACK_HANDLE, handle);
        closedAfterCall(LOADER_TRACK_MAPPING, handle);
    }
    SetLastError(error);
    return result;
}

static int handleIsThisProcess(HANDLE process) {
    return process == GetCurrentProcess()
        || GetProcessId(process) == GetCurrentProcessId();
}

static uint64_t runTrackedDuplicate(const StandInContext* context) {
    const uint64_t source = context->arguments[1];
    const DWORD options = (DWORD)context->arguments[6];
    int kind = LOADER_TRACK_HANDLE;
    TrackedUse use = {};
    int tracked = 0;
    if (handleIsThisProcess((HANDLE)context->arguments[0])
        && handleIsThisProcess((HANDLE)context->arguments[2])) {
        tracked = beginTracked(LOADER_TRACK_HANDLE, source, &use);
        if (!tracked) {
            tracked = beginTracked(LOADER_TRACK_MAPPING, source, &use);
            if (tracked) kind = LOADER_TRACK_MAPPING;
        }
    }
    if (!tracked) return passOnAsGiven(context);
    TrackedFile* file = use.file;
    uint64_t sent[LOADER_ARGUMENTS_PASSED] = {};
    for (int i = 0; i < context->call->argumentCount; ++i) sent[i] = context->arguments[i];
    if (!(options & DUPLICATE_SAME_ACCESS) && kind == LOADER_TRACK_HANDLE) sent[4] = GENERIC_READ;
    const uint64_t result = callPassedOn(context->passOn, sent, context->call->argumentCount);
    const DWORD error = GetLastError();
    endTracked();
    if (result) {
        if (context->arguments[3]) addTrackedKey(file, kind, *(uint64_t*)context->arguments[3]);
        if (options & DUPLICATE_CLOSE_SOURCE) closedAfterCall(kind, source);
    }
    SetLastError(error);
    return result;
}

static uint64_t runTrackedMapping(const StandInContext* context) {
    TrackedUse use;
    if (!beginTracked(LOADER_TRACK_HANDLE, context->arguments[0], &use))
        return passOnAsGiven(context);
    TrackedFile* file = use.file;
    ArchiveStore* store = file->store;
    const uint64_t asked = ((uint64_t)(uint32_t)context->arguments[3] << 32)
                         | (uint32_t)context->arguments[4];
    const uint64_t logical = logicalSizeOf(file);
    if (asked > store->vanillaSize || (!asked && logical > store->vanillaSize))
        return refuseTrackedCall(context, file, ERROR_NOT_SUPPORTED,
                                 "a mapping larger than the game's archive cannot be served");
    const DWORD protection = (DWORD)context->arguments[2];
    const DWORD low = protection & 0xFFu;
    const int writing = low == PAGE_READWRITE || low == PAGE_EXECUTE_READWRITE;
    if (writing && !file->canWrite)
        return refuseTrackedCall(context, file, ERROR_ACCESS_DENIED,
                                 "a handle that cannot write cannot be mapped for writing");
    uint64_t sent[LOADER_ARGUMENTS_PASSED] = {};
    for (int i = 0; i < context->call->argumentCount; ++i) sent[i] = context->arguments[i];
    sent[2] = (protection & ~0xFFu) | PAGE_WRITECOPY;
    const uint64_t result = callPassedOn(context->passOn, sent, context->call->argumentCount);
    const DWORD error = GetLastError();
    const int folder = file->folder;
    endTracked();
    if (result) {
        TrackedFile* mapping = newTrackedFile(store, folder);
        if (mapping) {
            mapping->mappingSize = asked ? asked : store->vanillaSize;
            mapping->canWrite = writing;
            addTrackedKey(mapping, LOADER_TRACK_MAPPING, result);
        }
    }
    SetLastError(error);
    return result;
}

static uint64_t runTrackedMapView(const StandInContext* context) {
    TrackedUse use;
    if (!beginTracked(LOADER_TRACK_MAPPING, context->arguments[0], &use))
        return passOnAsGiven(context);
    TrackedFile* mapping = use.file;
    ArchiveStore* store = mapping->store;
    const DWORD access = (DWORD)context->arguments[1];
    const int writable = (access & FILE_MAP_WRITE) != 0;
    const int copyOnWrite = !writable && (access & FILE_MAP_COPY) != 0;
    if (writable && !mapping->canWrite)
        return refuseTrackedCall(context, mapping, ERROR_ACCESS_DENIED,
                                 "a view for writing needs a mapping made for writing");
    const uint64_t offset = ((uint64_t)(uint32_t)context->arguments[2] << 32)
                          | (uint32_t)context->arguments[3];
    const uint64_t asked = context->arguments[4];
    const uint64_t length = asked ? asked : mapping->mappingSize - offset;
    uint64_t sent[LOADER_ARGUMENTS_PASSED] = {};
    for (int i = 0; i < context->call->argumentCount; ++i) sent[i] = context->arguments[i];
    sent[1] = FILE_MAP_COPY;
    const uint64_t view = callPassedOn(context->passOn, sent, context->call->argumentCount);
    const DWORD error = GetLastError();
    const int folder = mapping->folder;
    endTracked();
    if (view) {
        TrackedFile* file = newTrackedFile(store, folder);
        if (file) {
            file->viewLength = length;
            file->viewOffset = offset;
            file->viewWrites = writable;
            file->canWrite = writable;
        }
        int laid = !writable || (file && startViewPages(file));
        uint64_t last = offset + length;
        EnterCriticalSection(&store->lock);
        for (uint32_t i = storeFirstExtentEndingAfter(store, offset);
             laid && i < store->extentCount; ++i) {
            const StoreExtent* extent = &store->extents[i];
            if (extent->start >= last) break;
            const uint64_t first = extent->start > offset ? extent->start : offset;
            const uint64_t extentEnd = extent->start + extent->length;
            const uint64_t end = extentEnd < last ? extentEnd : last;
            uint64_t done = first;
            while (done < end) {
                const uint64_t left = end - done;
                const uint32_t take = left < LOADER_STORE_CHUNK_BYTES
                                    ? (uint32_t)left : LOADER_STORE_CHUNK_BYTES;
                storeReadLocked(store, done, (uint8_t*)view + (size_t)(done - offset), take);
                done += take;
            }
            if (writable) laid = holdViewPages(file, first - offset, end - offset);
        }
        LeaveCriticalSection(&store->lock);
        if (!laid) {
            if (file) trackedFileClosed(file);
            UnmapViewOfFile((void*)view);
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            return 0;
        }
        if (writable)
            for (uint64_t page = 0; page < file->viewPageCount; ++page)
                if (file->viewPages[page]) copyViewPage(file, (const uint8_t*)view, page);
        if (!writable && !copyOnWrite) {
            DWORD ignored = 0;
            VirtualProtect((void*)view, (SIZE_T)length, PAGE_READONLY, &ignored);
        }
        if (file) addTrackedKey(file, LOADER_TRACK_VIEW, view);
    }
    SetLastError(error);
    return view;
}

static DWORD collectViewChanges(TrackedFile* view, uint8_t* base) {
    if (!view->viewWrites) return ERROR_SUCCESS;
    ArchiveStore* store = view->store;
    uint8_t* compared = (uint8_t*)malloc(LOADER_STORE_CHUNK_BYTES);
    if (!compared) return ERROR_NOT_ENOUGH_MEMORY;
    DWORD error = ERROR_SUCCESS;
    uint64_t at = 0;
    EnterCriticalSection(&store->lock);
    while (error == ERROR_SUCCESS && at < view->viewLength) {
        MEMORY_BASIC_INFORMATION facts;
        if (!VirtualQuery(base + (size_t)at, &facts, sizeof(facts))) break;
        const uint64_t regionEnd = ((uint64_t)((uint8_t*)facts.BaseAddress - base))
                                 + facts.RegionSize;
        const uint64_t end = regionEnd < view->viewLength ? regionEnd : view->viewLength;
        if (facts.Protect == PAGE_READWRITE || facts.Protect == PAGE_EXECUTE_READWRITE) {
            while (error == ERROR_SUCCESS && at < end) {
                const uint64_t left = end - at;
                const uint32_t take = left < LOADER_STORE_CHUNK_BYTES
                                    ? (uint32_t)left : LOADER_STORE_CHUNK_BYTES;
                const uint64_t place = view->viewOffset + at;
                if (!storeReadBase(store, place, compared, take)) {
                    error = GetLastError() ? GetLastError() : ERROR_READ_FAULT;
                    break;
                }
                overlayViewPages(view, at, compared, take);
                uint32_t i = 0;
                while (i < take && error == ERROR_SUCCESS) {
                    if (base[at + i] == compared[i]) {
                        ++i;
                        continue;
                    }
                    uint32_t run = i + 1;
                    while (run < take && base[at + run] != compared[run]) ++run;
                    noteStoreWriter(store, view->folder);
                    error = storeWriteBytes(store, place + i, base + (size_t)at + i, run - i);
                    if (error == ERROR_SUCCESS && !holdViewPages(view, at + i, at + run))
                        error = ERROR_NOT_ENOUGH_MEMORY;
                    if (error == ERROR_SUCCESS)
                        for (uint64_t page = (at + i) / viewPageBytes;
                             page * viewPageBytes < at + run; ++page)
                            copyViewPage(view, base, page);
                    i = run;
                }
                at += take;
            }
        } else {
            at = end;
        }
    }
    LeaveCriticalSection(&store->lock);
    free(compared);
    return error;
}

static uint64_t runTrackedUnmap(const StandInContext* context) {
    TrackedUse use;
    uint64_t view = context->arguments[0];
    const int tracked = beginTracked(LOADER_TRACK_VIEW, view, &use);
    DWORD saved = ERROR_SUCCESS;
    if (tracked) {
        saved = collectViewChanges(use.file, (uint8_t*)view);
        endTracked();
    }
    const uint64_t result = passOnAsGiven(context);
    const DWORD error = GetLastError();
    if (tracked) {
        closedAfterCall(LOADER_TRACK_VIEW, view);
        if (saved != ERROR_SUCCESS) {
            char text[768];
            windowsErrorTextUtf8(saved, text, sizeof(text));
            writeLog("ERROR SHARED EDITS changes made through a mapped view could not be kept "
                     "(Windows error %lu: %s)", saved, text);
        }
    }
    SetLastError(error);
    return result;
}

static uint64_t runTrackedFlushView(const StandInContext* context) {
    const uint64_t address = context->arguments[0];
    if (!global_trackedKeys) return passOnAsGiven(context);
    AcquireSRWLockShared(&global_trackedLock);
    TrackedKey* key = global_trackedKeys;
    while (key && !(key->kind == LOADER_TRACK_VIEW && address >= key->value
                    && address < key->value + key->file->viewLength))
        key = key->next;
    if (!key) {
        ReleaseSRWLockShared(&global_trackedLock);
        return passOnAsGiven(context);
    }
    DWORD error = collectViewChanges(key->file, (uint8_t*)key->value);
    if (error == ERROR_SUCCESS) error = flushTracked(key->file);
    ReleaseSRWLockShared(&global_trackedLock);
    SetLastError(error);
    return error == ERROR_SUCCESS;
}

static uint64_t runTrackedUnsupported(const StandInContext* context) {
    TrackedUse use;
    if (!beginTracked(LOADER_TRACK_HANDLE, context->arguments[0], &use))
        return passOnAsGiven(context);
    return refuseTrackedCall(context, use.file, ERROR_NOT_SUPPORTED,
                             "this kind of input and output is not served on a game archive");
}

static int streamTakeByte(TrackedFile* file, uint8_t* value) {
    if (file->pushedCount) {
        *value = file->pushed[--file->pushedCount];
        return 1;
    }
    uint32_t got = 0;
    const DWORD error = fileRead(file, file->position, value, 1, &got);
    if (error != ERROR_SUCCESS) {
        file->failed = 1;
        return 0;
    }
    if (!got) {
        file->atEnd = 1;
        return 0;
    }
    file->position += 1;
    return 1;
}

static uint64_t streamReadMany(TrackedFile* file, uint8_t* into, uint64_t length) {
    uint64_t done = 0;
    while (done < length && file->pushedCount)
        into[done++] = file->pushed[--file->pushedCount];
    while (done < length) {
        const uint64_t left = length - done;
        const uint32_t ask = left < 0x7FFFF000ull ? (uint32_t)left : 0x7FFFF000u;
        uint32_t got = 0;
        const DWORD error = fileRead(file, file->position, into + done, ask, &got);
        if (error != ERROR_SUCCESS) {
            file->failed = 1;
            break;
        }
        if (!got) {
            file->atEnd = 1;
            break;
        }
        done += got;
        file->position += got;
    }
    return done;
}

static uint64_t streamWriteMany(TrackedFile* file, const uint8_t* from, uint64_t length) {
    file->pushedCount = 0;
    uint64_t done = 0;
    while (done < length) {
        const uint64_t left = length - done;
        const uint32_t take = left < 0x7FFFF000ull ? (uint32_t)left : 0x7FFFF000u;
        uint64_t at = file->position;
        const DWORD error = fileWrite(file, &at, from + done, take);
        if (error != ERROR_SUCCESS) {
            file->failed = 1;
            break;
        }
        file->position = at + take;
        done += take;
    }
    return done;
}

static void* runtimeFunctionBeside(const StandInContext* context, const char* name) {
    void* found = functionBesidePassOn(context->passOn, name);
    if (found) return found;
    const HMODULE runtime = GetModuleHandleW(L"ucrtbase.dll");
    return runtime ? (void*)GetProcAddress(runtime, name) : nullptr;
}

typedef int (__cdecl* RuntimeFormatFunction)(uint64_t, char*, size_t, const char*, void*, void*);
typedef int (__cdecl* RuntimeWideFormatFunction)(uint64_t, wchar_t*, size_t, const wchar_t*, void*,
                                                 void*);

static uint64_t runTrackedFormat(const StandInContext* context, TrackedFile* file, int wide,
                                 int positional) {
    const uint64_t options = context->arguments[0];
    void* format = (void*)context->arguments[2];
    void* locale = (void*)context->arguments[3];
    void* arguments = (void*)context->arguments[4];
    const char* name = wide ? (positional ? "__stdio_common_vswprintf_p" : "__stdio_common_vswprintf")
                            : (positional ? "__stdio_common_vsprintf_p" : "__stdio_common_vsprintf");
    void* function = runtimeFunctionBeside(context, name);
    if (!function) return (uint64_t)(int64_t)-1;
    int need = wide ? ((RuntimeWideFormatFunction)function)(options, nullptr, 0,
                                                            (const wchar_t*)format, locale, arguments)
                    : ((RuntimeFormatFunction)function)(options, nullptr, 0, (const char*)format,
                                                        locale, arguments);
    if (need < 0) return (uint64_t)(int64_t)need;
    const size_t unit = wide ? sizeof(wchar_t) : 1;
    uint8_t* text = (uint8_t*)malloc(((size_t)need + 1) * unit);
    if (!text) return (uint64_t)(int64_t)-1;
    if (wide)
        ((RuntimeWideFormatFunction)function)(options, (wchar_t*)text, (size_t)need + 1,
                                              (const wchar_t*)format, locale, arguments);
    else
        ((RuntimeFormatFunction)function)(options, (char*)text, (size_t)need + 1,
                                          (const char*)format, locale, arguments);
    const uint64_t wrote = streamWriteMany(file, text, (uint64_t)need * unit);
    free(text);
    return wrote == (uint64_t)need * unit ? (uint64_t)(int64_t)need : (uint64_t)(int64_t)-1;
}

static uint64_t runTrackedStream(const StandInContext* context, int operation) {
    int streamIndex = 0;
    switch (operation) {
        case LOADER_TRACKED_FREAD:
        case LOADER_TRACKED_FWRITE:     streamIndex = 3; break;
        case LOADER_TRACKED_FREAD_S:    streamIndex = 4; break;
        case LOADER_TRACKED_FPUTC:
        case LOADER_TRACKED_FPUTS:
        case LOADER_TRACKED_UNGETC:
        case LOADER_TRACKED_FPUTWC:
        case LOADER_TRACKED_FPUTWS:
        case LOADER_TRACKED_UNGETWC:    streamIndex = 1; break;
        case LOADER_TRACKED_FGETS:
        case LOADER_TRACKED_FGETWS:     streamIndex = 2; break;
        case LOADER_TRACKED_VFPRINTF:
        case LOADER_TRACKED_VFPRINTF_P:
        case LOADER_TRACKED_VFWPRINTF:
        case LOADER_TRACKED_VFWPRINTF_P:
        case LOADER_TRACKED_VFSCANF:    streamIndex = 1; break;
        default:                        streamIndex = 0; break;
    }
    TrackedUse use;
    if (!beginTracked(LOADER_TRACK_STREAM, context->arguments[streamIndex], &use))
        return passOnAsGiven(context);
    TrackedFile* file = use.file;
    uint64_t result = 0;
    const uint64_t* given = context->arguments;
    switch (operation) {
        case LOADER_TRACKED_FREAD: {
            const uint64_t size = given[1], count = given[2];
            const uint64_t total = size * count;
            const uint64_t got = total ? streamReadMany(file, (uint8_t*)given[0], total) : 0;
            result = size ? got / size : 0;
            break;
        }
        case LOADER_TRACKED_FREAD_S: {
            const uint64_t room = given[1], size = given[2], count = given[3];
            if (!size || !count) break;
            if (!given[0] || count > UINT64_MAX / size) {
                setRuntimeError(context, EINVAL);
                break;
            }
            const uint64_t total = size * count;
            const uint64_t got = streamReadMany(file, (uint8_t*)given[0], total < room ? total : room);
            if (total > room && got == room && file->position < logicalSizeOf(file)) {
                memset((void*)given[0], 0, (size_t)room);
                setRuntimeError(context, ERANGE);
                break;
            }
            result = got / size;
            break;
        }
        case LOADER_TRACKED_FWRITE: {
            const uint64_t size = given[1], count = given[2];
            const uint64_t total = size * count;
            const uint64_t wrote = total ? streamWriteMany(file, (const uint8_t*)given[0], total) : 0;
            result = size ? wrote / size : 0;
            break;
        }
        case LOADER_TRACKED_FGETC: {
            uint8_t value = 0;
            result = streamTakeByte(file, &value) ? (uint64_t)value : (uint64_t)(int64_t)-1;
            break;
        }
        case LOADER_TRACKED_FPUTC: {
            const uint8_t value = (uint8_t)given[0];
            result = streamWriteMany(file, &value, 1) == 1 ? (uint64_t)value
                                                           : (uint64_t)(int64_t)-1;
            break;
        }
        case LOADER_TRACKED_FGETS: {
            char* out = (char*)given[0];
            const int room = (int)given[1];
            int used = 0;
            uint8_t value = 0;
            while (used < room - 1 && streamTakeByte(file, &value)) {
                out[used++] = (char)value;
                if (value == '\n') break;
            }
            if (!used) {
                result = 0;
                break;
            }
            out[used] = 0;
            result = (uint64_t)out;
            break;
        }
        case LOADER_TRACKED_FPUTS: {
            const char* text = (const char*)given[0];
            const uint64_t length = strlen(text);
            result = streamWriteMany(file, (const uint8_t*)text, length) == length
                   ? 0 : (uint64_t)(int64_t)-1;
            break;
        }
        case LOADER_TRACKED_UNGETC: {
            const int value = (int)given[0];
            if (value == EOF || file->pushedCount >= (int)sizeof(file->pushed)) {
                result = (uint64_t)(int64_t)-1;
                break;
            }
            file->pushed[file->pushedCount++] = (uint8_t)value;
            file->atEnd = 0;
            result = (uint8_t)value;
            break;
        }
        case LOADER_TRACKED_FGETWC: {
            uint8_t bytes[2] = {};
            result = streamReadMany(file, bytes, 2) == 2 ? (uint64_t)(bytes[0] | (bytes[1] << 8))
                                                         : (uint64_t)WEOF;
            break;
        }
        case LOADER_TRACKED_FPUTWC: {
            const uint16_t value = (uint16_t)given[0];
            result = streamWriteMany(file, (const uint8_t*)&value, 2) == 2 ? value : (uint64_t)WEOF;
            break;
        }
        case LOADER_TRACKED_FGETWS: {
            wchar_t* out = (wchar_t*)given[0];
            const int room = (int)given[1];
            int used = 0;
            uint8_t bytes[2] = {};
            while (used < room - 1 && streamReadMany(file, bytes, 2) == 2) {
                const wchar_t value = (wchar_t)(bytes[0] | (bytes[1] << 8));
                out[used++] = value;
                if (value == L'\n') break;
            }
            if (!used) {
                result = 0;
                break;
            }
            out[used] = 0;
            result = (uint64_t)out;
            break;
        }
        case LOADER_TRACKED_FPUTWS: {
            const wchar_t* text = (const wchar_t*)given[0];
            const uint64_t length = wcslen(text) * sizeof(wchar_t);
            result = streamWriteMany(file, (const uint8_t*)text, length) == length
                   ? 0 : (uint64_t)(int64_t)-1;
            break;
        }
        case LOADER_TRACKED_UNGETWC: {
            const wint_t value = (wint_t)given[0];
            if (value == WEOF || file->pushedCount + 2 > (int)sizeof(file->pushed)) {
                result = (uint64_t)WEOF;
                break;
            }
            file->pushed[file->pushedCount++] = (uint8_t)(value >> 8);
            file->pushed[file->pushedCount++] = (uint8_t)value;
            file->atEnd = 0;
            result = value;
            break;
        }
        case LOADER_TRACKED_VFPRINTF:
            result = runTrackedFormat(context, file, 0, 0);
            break;
        case LOADER_TRACKED_VFPRINTF_P:
            result = runTrackedFormat(context, file, 0, 1);
            break;
        case LOADER_TRACKED_VFWPRINTF:
            result = runTrackedFormat(context, file, 1, 0);
            break;
        case LOADER_TRACKED_VFWPRINTF_P:
            result = runTrackedFormat(context, file, 1, 1);
            break;
        case LOADER_TRACKED_VFSCANF:
            noteRefusedPath(context->folder, plainCallName(context->call),
                            file->store->archivePath,
                            "reading formatted text from a game archive is not served");
            file->failed = 1;
            result = (uint64_t)(int64_t)-1;
            break;
        case LOADER_TRACKED_FSEEK:
        case LOADER_TRACKED_FSEEK64: {
            const int64_t distance = operation == LOADER_TRACKED_FSEEK ? (int64_t)(long)given[1]
                                                                       : (int64_t)given[1];
            const int origin = (int)given[2];
            const DWORD method = origin == 0 ? FILE_BEGIN : origin == 1 ? FILE_CURRENT : FILE_END;
            uint64_t moved = 0;
            int64_t adjusted = distance;
            if (origin == 1) adjusted -= file->pushedCount;
            result = movePosition(file, adjusted, method, &moved) ? 0 : (uint64_t)(int64_t)-1;
            break;
        }
        case LOADER_TRACKED_FTELL:
            result = (uint64_t)(int64_t)(long)(file->position - (uint64_t)file->pushedCount);
            break;
        case LOADER_TRACKED_FTELL64:
            result = file->position - (uint64_t)file->pushedCount;
            break;
        case LOADER_TRACKED_FGETPOS:
            *(int64_t*)given[1] = (int64_t)(file->position - (uint64_t)file->pushedCount);
            result = 0;
            break;
        case LOADER_TRACKED_FSETPOS: {
            uint64_t moved = 0;
            result = movePosition(file, *(const int64_t*)given[1], FILE_BEGIN, &moved)
                   ? 0 : (uint64_t)(int64_t)-1;
            break;
        }
        case LOADER_TRACKED_REWIND: {
            uint64_t moved = 0;
            movePosition(file, 0, FILE_BEGIN, &moved);
            file->failed = 0;
            result = 0;
            break;
        }
        case LOADER_TRACKED_FFLUSH:
            result = flushTracked(file) == ERROR_SUCCESS ? 0 : (uint64_t)(int64_t)-1;
            break;
        case LOADER_TRACKED_SETVBUF:
            result = 0;
            break;
        case LOADER_TRACKED_FEOF:
            result = file->atEnd != 0;
            break;
        case LOADER_TRACKED_FERROR:
            result = file->failed != 0;
            break;
        case LOADER_TRACKED_CLEARERR:
            file->atEnd = 0;
            file->failed = 0;
            result = 0;
            break;
        default:
            break;
    }
    endTracked();
    return result;
}

static uint64_t runTrackedFclose(const StandInContext* context) {
    const uint64_t stream = context->arguments[0];
    TrackedUse use;
    if (!beginTracked(LOADER_TRACK_STREAM, stream, &use)) return passOnAsGiven(context);
    const int descriptor = use.file->descriptor;
    const uint64_t handle = use.file->handleValue;
    endTracked();
    const uint64_t result = passOnAsGiven(context);
    const DWORD error = GetLastError();
    closedAfterCall(LOADER_TRACK_STREAM, stream);
    if (descriptor >= 0) closedAfterCall(LOADER_TRACK_DESCRIPTOR, (uint64_t)(int64_t)descriptor);
    if (handle) closedAfterCall(LOADER_TRACK_HANDLE, handle);
    SetLastError(error);
    return result;
}

static uint64_t runTrackedFdopen(const StandInContext* context) {
    const uint64_t descriptor = (uint64_t)(int64_t)(int)context->arguments[0];
    TrackedUse use;
    const int tracked = beginTracked(LOADER_TRACK_DESCRIPTOR, descriptor, &use);
    TrackedFile* file = tracked ? use.file : nullptr;
    if (tracked) endTracked();
    const uint64_t result = passOnAsGiven(context);
    const DWORD error = GetLastError();
    if (file && result) {
        typedef int (__cdecl* SetBufferFunction)(FILE*, char*, int, size_t);
        const SetBufferFunction setBuffer =
            (SetBufferFunction)runtimeFunctionBeside(context, "setvbuf");
        if (setBuffer) setBuffer((FILE*)result, nullptr, _IONBF, 0);
        addTrackedKey(file, LOADER_TRACK_STREAM, result);
    }
    SetLastError(error);
    return result;
}

static uint64_t runTrackedDescriptor(const StandInContext* context, int operation) {
    const uint64_t descriptor = (uint64_t)(int64_t)(int)context->arguments[0];
    TrackedUse use;
    if (!beginTracked(LOADER_TRACK_DESCRIPTOR, descriptor, &use))
        return passOnAsGiven(context);
    TrackedFile* file = use.file;
    uint64_t result = 0;
    const uint64_t* given = context->arguments;
    switch (operation) {
        case LOADER_TRACKED_READ: {
            const uint32_t length = (uint32_t)given[2];
            uint32_t got = 0;
            const DWORD error = fileRead(file, file->position, (void*)given[1], length, &got);
            if (error != ERROR_SUCCESS) {
                setRuntimeError(context, errorNumberOf(error));
                result = (uint64_t)(int64_t)-1;
            } else {
                file->position += got;
                result = got;
            }
            break;
        }
        case LOADER_TRACKED_WRITE: {
            const uint32_t length = (uint32_t)given[2];
            uint64_t at = file->position;
            const DWORD error = fileWrite(file, &at, (const void*)given[1], length);
            if (error != ERROR_SUCCESS) {
                setRuntimeError(context, errorNumberOf(error));
                result = (uint64_t)(int64_t)-1;
            } else {
                file->position = at + length;
                result = length;
            }
            break;
        }
        case LOADER_TRACKED_LSEEK:
        case LOADER_TRACKED_LSEEK64: {
            const int64_t distance = operation == LOADER_TRACKED_LSEEK ? (int64_t)(long)given[1]
                                                                       : (int64_t)given[1];
            const int origin = (int)given[2];
            const DWORD method = origin == 0 ? FILE_BEGIN : origin == 1 ? FILE_CURRENT : FILE_END;
            uint64_t moved = 0;
            if (movePosition(file, distance, method, &moved)) {
                result = operation == LOADER_TRACKED_LSEEK
                       ? (uint64_t)(int64_t)(long)moved : moved;
            } else {
                setRuntimeError(context, EINVAL);
                result = (uint64_t)(int64_t)-1;
            }
            break;
        }
        case LOADER_TRACKED_TELL:
            result = (uint64_t)(int64_t)(long)file->position;
            break;
        case LOADER_TRACKED_TELL64:
            result = file->position;
            break;
        case LOADER_TRACKED_CHSIZE:
        case LOADER_TRACKED_CHSIZE_S: {
            int number = 0;
            if (!file->canWrite) {
                number = EACCES;
            } else {
                EnterCriticalSection(&file->store->lock);
                noteStoreWriter(file->store, file->folder);
                if (!storeSetLogicalSize(file->store, given[1])) number = ENOMEM;
                LeaveCriticalSection(&file->store->lock);
            }
            if (operation == LOADER_TRACKED_CHSIZE_S) {
                result = (uint64_t)number;
            } else if (number) {
                setRuntimeError(context, number);
                result = (uint64_t)(int64_t)-1;
            }
            break;
        }
        case LOADER_TRACKED_FILELENGTH:
            result = (uint64_t)(int64_t)(long)logicalSizeOf(file);
            break;
        case LOADER_TRACKED_FILELENGTH64:
            result = logicalSizeOf(file);
            break;
        case LOADER_TRACKED_COMMIT:
            result = flushTracked(file) == ERROR_SUCCESS ? 0 : (uint64_t)(int64_t)-1;
            break;
        default:
            break;
    }
    endTracked();
    return result;
}

static uint64_t runTrackedFileFacts(const StandInContext* context, int operation) {
    const uint64_t descriptor = (uint64_t)(int64_t)(int)context->arguments[0];
    TrackedUse use;
    if (!beginTracked(LOADER_TRACK_DESCRIPTOR, descriptor, &use)) return passOnAsGiven(context);
    const uint64_t size = logicalSizeOf(use.file);
    endTracked();
    const uint64_t result = passOnAsGiven(context);
    void* facts = (void*)context->arguments[1];
    if ((int)result != 0 || !facts) return result;
    switch (operation) {
        case LOADER_TRACKED_FSTAT32:
            ((struct _stat32*)facts)->st_size = (_off_t)size;
            break;
        case LOADER_TRACKED_FSTAT32I64:
            ((struct _stat32i64*)facts)->st_size = (__int64)size;
            break;
        case LOADER_TRACKED_FSTAT64:
            ((struct _stat64*)facts)->st_size = (__int64)size;
            break;
        default:
            ((struct _stat64i32*)facts)->st_size = (_off_t)size;
            break;
    }
    return result;
}

static uint64_t runTrackedClose(const StandInContext* context) {
    const uint64_t descriptor = (uint64_t)(int64_t)(int)context->arguments[0];
    TrackedUse use;
    if (!beginTracked(LOADER_TRACK_DESCRIPTOR, descriptor, &use)) return passOnAsGiven(context);
    const uint64_t handle = use.file->handleValue;
    endTracked();
    const uint64_t result = passOnAsGiven(context);
    const DWORD error = GetLastError();
    closedAfterCall(LOADER_TRACK_DESCRIPTOR, descriptor);
    if (handle) closedAfterCall(LOADER_TRACK_HANDLE, handle);
    SetLastError(error);
    return result;
}

static uint64_t runTrackedSetInformation(const StandInContext* context, TrackedFile* file,
                                         int informationClass) {
    static const int basicClass = 0, renameClass = 3, dispositionClass = 4, allocationClass = 5,
                     endOfFileClass = 6, dispositionExtendedClass = 21, renameExtendedClass = 22;
    if (informationClass == renameClass || informationClass == renameExtendedClass
        || informationClass == dispositionClass || informationClass == dispositionExtendedClass)
        return refuseTrackedCall(context, file, ERROR_ACCESS_DENIED,
                                 "a game archive cannot be renamed or deleted");
    if (informationClass == basicClass || informationClass == allocationClass) {
        endTracked();
        SetLastError(ERROR_SUCCESS);
        return 1;
    }
    if (informationClass != endOfFileClass) {
        endTracked();
        return passOnAsGiven(context);
    }
    DWORD error = ERROR_ACCESS_DENIED;
    if (file->canWrite && context->arguments[2]
        && (DWORD)context->arguments[3] >= sizeof(FILE_END_OF_FILE_INFO)) {
        const FILE_END_OF_FILE_INFO* size = (const FILE_END_OF_FILE_INFO*)context->arguments[2];
        EnterCriticalSection(&file->store->lock);
        noteStoreWriter(file->store, file->folder);
        error = storeSetLogicalSize(file->store, (uint64_t)size->EndOfFile.QuadPart)
              ? ERROR_SUCCESS : ERROR_NOT_ENOUGH_MEMORY;
        LeaveCriticalSection(&file->store->lock);
    }
    endTracked();
    SetLastError(error);
    return error == ERROR_SUCCESS;
}

static void dropTrackedStream(uint64_t stream) {
    TrackedUse use;
    if (!beginTracked(LOADER_TRACK_STREAM, stream, &use)) return;
    const int descriptor = use.file->descriptor;
    const uint64_t handle = use.file->handleValue;
    endTracked();
    closedAfterCall(LOADER_TRACK_STREAM, stream);
    if (descriptor >= 0) closedAfterCall(LOADER_TRACK_DESCRIPTOR, (uint64_t)(int64_t)descriptor);
    if (handle) closedAfterCall(LOADER_TRACK_HANDLE, handle);
}

struct LiveWriter {
    LiveCopy* copy;
    LONG      keys;
    int       descriptor;
    uint64_t  handleValue;
    uint64_t  fileId;
    DWORD     volume;
    int       identityKnown;
};

struct WriterKey {
    WriterKey*  next;
    int         kind;
    uint64_t    value;
    uint64_t    length;
    LiveWriter* writer;
};

static WriterKey* volatile global_writerKeys = nullptr;
static SRWLOCK             global_writerLock = SRWLOCK_INIT;

static WriterKey* findWriterKeyLocked(int kind, uint64_t value) {
    WriterKey* key = global_writerKeys;
    while (key && !(key->kind == kind && key->value == value)) key = key->next;
    return key;
}

static int addWriterKey(LiveWriter* writer, int kind, uint64_t value, uint64_t length) {
    WriterKey* key = (WriterKey*)malloc(sizeof(WriterKey));
    if (!key) return 0;
    key->kind = kind;
    key->value = value;
    key->length = length;
    key->writer = writer;
    AcquireSRWLockExclusive(&global_writerLock);
    key->next = global_writerKeys;
    global_writerKeys = key;
    ++writer->keys;
    ReleaseSRWLockExclusive(&global_writerLock);
    return 1;
}

static void writerFinished(LiveWriter* writer) {
    LiveCopy* copy = writer->copy;
    free(writer);
    if (InterlockedDecrement(&copy->writers) == 0) markLiveCopy(copy, 0);
}

static void removeWriterKey(int kind, uint64_t value) {
    LiveWriter* finished = nullptr;
    AcquireSRWLockExclusive(&global_writerLock);
    WriterKey* volatile* link = &global_writerKeys;
    while (*link && !((*link)->kind == kind && (*link)->value == value))
        link = &(*link)->next;
    WriterKey* key = *link;
    if (key) {
        *link = key->next;
        if (--key->writer->keys == 0) finished = key->writer;
    }
    ReleaseSRWLockExclusive(&global_writerLock);
    free(key);
    if (finished) writerFinished(finished);
}

static LiveWriter* writerOfKey(int kind, uint64_t value) {
    if (!global_writerKeys) return nullptr;
    AcquireSRWLockShared(&global_writerLock);
    const WriterKey* key = findWriterKeyLocked(kind, value);
    LiveWriter* writer = key ? key->writer : nullptr;
    int stale = 0;
    if (writer && kind == LOADER_TRACK_HANDLE && writer->identityKnown) {
        DWORD volume = 0;
        uint64_t fileId = 0;
        int known = 0;
        identityOfHandle((HANDLE)value, &volume, &fileId, &known);
        stale = !known || volume != writer->volume || fileId != writer->fileId;
    }
    ReleaseSRWLockShared(&global_writerLock);
    if (stale) {
        removeWriterKey(kind, value);
        return nullptr;
    }
    return writer;
}

static void markStreamWriters() {
    if (!global_writerKeys) return;
    AcquireSRWLockShared(&global_writerLock);
    for (WriterKey* key = global_writerKeys; key; key = key->next)
        if (key->kind == LOADER_TRACK_STREAM) markLiveCopy(key->writer->copy, 1);
    ReleaseSRWLockShared(&global_writerLock);
}

static void addWriterDescriptor(const StandInContext* context, LiveWriter* writer, int descriptor) {
    typedef intptr_t (__cdecl* OsHandleFunction)(int);
    writer->descriptor = descriptor;
    addWriterKey(writer, LOADER_TRACK_DESCRIPTOR, (uint64_t)(int64_t)descriptor, 0);
    const OsHandleFunction osHandle = (OsHandleFunction)runtimeFunctionBeside(context, "_get_osfhandle");
    if (!osHandle) return;
    const intptr_t handle = osHandle(descriptor);
    if (handle == -1) return;
    writer->handleValue = (uint64_t)handle;
    identityOfHandle((HANDLE)handle, &writer->volume, &writer->fileId, &writer->identityKnown);
    if (writer->identityKnown) addWriterKey(writer, LOADER_TRACK_HANDLE, (uint64_t)handle, 0);
}

static void addWriterStream(const StandInContext* context, LiveWriter* writer, FILE* stream) {
    typedef int (__cdecl* FileNumberFunction)(FILE*);
    addWriterKey(writer, LOADER_TRACK_STREAM, (uint64_t)stream, 0);
    const FileNumberFunction fileNumber = (FileNumberFunction)runtimeFunctionBeside(context, "_fileno");
    if (!fileNumber) return;
    const int descriptor = fileNumber(stream);
    if (descriptor >= 0) addWriterDescriptor(context, writer, descriptor);
}

static void noteWriterOpened(const StandInContext* context, uint64_t result, const char* full) {
    LiveCopy* copy = liveCopyFor(full);
    if (!copy) return;
    LiveWriter* writer = (LiveWriter*)calloc(1, sizeof(LiveWriter));
    if (!writer) {
        noteLiveRefusal(copy->game, noMemoryReason);
        return;
    }
    const StandInCall* call = context->call;
    const uint64_t* given = context->arguments;
    writer->copy = copy;
    writer->descriptor = -1;
    InterlockedIncrement(&copy->writers);
    switch (call->kind) {
        case LOADER_KIND_CREATE_FILE:
        case LOADER_KIND_CREATE_FILE_2:
            writer->handleValue = result;
            identityOfHandle((HANDLE)result, &writer->volume, &writer->fileId,
                             &writer->identityKnown);
            addWriterKey(writer, LOADER_TRACK_HANDLE, result, 0);
            break;
        case LOADER_KIND_FILE_MODE: {
            FILE* stream = call->outAt != LOADER_NO_ARGUMENT
                         ? (FILE*)(*(uint64_t*)given[call->outAt]) : (FILE*)result;
            if (stream) addWriterStream(context, writer, stream);
            break;
        }
        case LOADER_KIND_LOW_OPEN: {
            const int descriptor = call->outAt != LOADER_NO_ARGUMENT
                                 ? *(int*)given[call->outAt] : (int)result;
            if (descriptor >= 0) addWriterDescriptor(context, writer, descriptor);
            break;
        }
        case LOADER_KIND_LIBRARY_OPEN:
            if (result) addWriterStream(context, writer, (FILE*)result);
            break;
        default:
            break;
    }
    if (!writer->keys) {
        free(writer);
        InterlockedDecrement(&copy->writers);
        markLiveCopy(copy, 0);
        return;
    }
#if LOADER_LIVE_EDITS_BETA_LINES
    writeLog(LOADER_TAG_LIVE_EDITS "%s: %s opened for writing through %s%s",
             global_redirectFolders[context->folder].nameText, copy->game, plainCallName(call),
             global_sharedEditsListTaken ? "" : ", before the start-time list was taken");
#endif
    if (global_sharedEditsListTaken && global_liveTickPlaced) queueLiveWrite(copy);
}

static void dropWriterStream(uint64_t stream) {
    const LiveWriter* writer = writerOfKey(LOADER_TRACK_STREAM, stream);
    if (!writer) return;
    const int descriptor = writer->descriptor;
    const uint64_t handle = writer->handleValue;
    removeWriterKey(LOADER_TRACK_STREAM, stream);
    if (descriptor >= 0) removeWriterKey(LOADER_TRACK_DESCRIPTOR, (uint64_t)(int64_t)descriptor);
    if (handle) removeWriterKey(LOADER_TRACK_HANDLE, handle);
}

static int runWriterClose(const StandInContext* context, uint64_t* result) {
    const uint64_t value = context->arguments[0];
    const int isHandle = writerOfKey(LOADER_TRACK_HANDLE, value) != nullptr;
    if (!isHandle && !writerOfKey(LOADER_TRACK_MAPPING, value)) return 0;
    *result = passOnAsGiven(context);
    const DWORD error = GetLastError();
    if (*result) removeWriterKey(isHandle ? LOADER_TRACK_HANDLE : LOADER_TRACK_MAPPING, value);
    SetLastError(error);
    return 1;
}

static int runWriterDuplicate(const StandInContext* context, uint64_t* result) {
    const uint64_t* given = context->arguments;
    if (!handleIsThisProcess((HANDLE)given[0]) || !handleIsThisProcess((HANDLE)given[2]))
        return 0;
    const uint64_t source = given[1];
    int kind = LOADER_TRACK_HANDLE;
    LiveWriter* writer = writerOfKey(kind, source);
    if (!writer) {
        kind = LOADER_TRACK_MAPPING;
        writer = writerOfKey(kind, source);
    }
    if (!writer) return 0;
    const DWORD options = (DWORD)given[6];
    const DWORD access = (DWORD)given[4];
    const int writes = (options & DUPLICATE_SAME_ACCESS) != 0
                    || (access & (GENERIC_WRITE | GENERIC_ALL | FILE_WRITE_DATA
                                  | FILE_APPEND_DATA | FILE_MAP_WRITE)) != 0;
    *result = passOnAsGiven(context);
    const DWORD error = GetLastError();
    if (*result) {
        if (writes && given[3]) addWriterKey(writer, kind, *(uint64_t*)given[3], 0);
        if (options & DUPLICATE_CLOSE_SOURCE) removeWriterKey(kind, source);
    }
    SetLastError(error);
    return 1;
}

static int runWriterMapping(const StandInContext* context, uint64_t* result) {
    LiveWriter* writer = writerOfKey(LOADER_TRACK_HANDLE, context->arguments[0]);
    if (!writer) return 0;
    const DWORD low = (DWORD)context->arguments[2] & 0xFFu;
    *result = passOnAsGiven(context);
    const DWORD error = GetLastError();
    if (*result && (low == PAGE_READWRITE || low == PAGE_EXECUTE_READWRITE))
        addWriterKey(writer, LOADER_TRACK_MAPPING, *result, 0);
    SetLastError(error);
    return 1;
}

static int runWriterMapView(const StandInContext* context, uint64_t* result) {
    LiveWriter* writer = writerOfKey(LOADER_TRACK_MAPPING, context->arguments[0]);
    if (!writer) return 0;
    const DWORD access = (DWORD)context->arguments[1];
    *result = passOnAsGiven(context);
    const DWORD error = GetLastError();
    if (*result && (access & FILE_MAP_WRITE)) {
        MEMORY_BASIC_INFORMATION facts;
        memset(&facts, 0, sizeof(facts));
        VirtualQuery((const void*)*result, &facts, sizeof(facts));
        addWriterKey(writer, LOADER_TRACK_VIEW, *result, facts.RegionSize);
    }
    SetLastError(error);
    return 1;
}

static void stampCopyTime(const LiveCopy* copy) {
    wchar_t* path = pathFromParts(global_sharedEditsFolder, copy->relative, 0, nullptr);
    if (!path) return;
    const HANDLE file = CreateFileW(path, FILE_WRITE_ATTRIBUTES,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    free(path);
    if (file == INVALID_HANDLE_VALUE) return;
    FILETIME now;
    GetSystemTimePreciseAsFileTime(&now);
    SetFileTime(file, nullptr, nullptr, &now);
    CloseHandle(file);
}

static LiveWriter* writerOfViewAddress(uint64_t address) {
    if (!global_writerKeys) return nullptr;
    AcquireSRWLockShared(&global_writerLock);
    const WriterKey* key = global_writerKeys;
    while (key && !(key->kind == LOADER_TRACK_VIEW && address >= key->value
                    && address < key->value + key->length))
        key = key->next;
    LiveWriter* writer = key ? key->writer : nullptr;
    ReleaseSRWLockShared(&global_writerLock);
    return writer;
}

static int runWriterCall(const StandInContext* context, int operation, uint64_t* result) {
    const uint64_t first = context->arguments[0];
    LiveWriter* writer = nullptr;
    DWORD error = ERROR_SUCCESS;
    switch (operation) {
        case LOADER_TRACKED_CLOSE_HANDLE: return runWriterClose(context, result);
        case LOADER_TRACKED_DUPLICATE:    return runWriterDuplicate(context, result);
        case LOADER_TRACKED_MAPPING:      return runWriterMapping(context, result);
        case LOADER_TRACKED_MAP_VIEW:     return runWriterMapView(context, result);
        case LOADER_TRACKED_FLUSH_HANDLE:
            writer = writerOfKey(LOADER_TRACK_HANDLE, first);
            if (!writer) return 0;
            *result = passOnAsGiven(context);
            error = GetLastError();
            if (*result) markLiveCopy(writer->copy, 1);
            SetLastError(error);
            return 1;
        case LOADER_TRACKED_UNMAP: {
            writer = writerOfKey(LOADER_TRACK_VIEW, first);
            if (!writer) return 0;
            LiveCopy* copy = writer->copy;
            *result = passOnAsGiven(context);
            error = GetLastError();
            if (*result) {
                stampCopyTime(copy);
                markLiveCopy(copy, 1);
                removeWriterKey(LOADER_TRACK_VIEW, first);
            }
            SetLastError(error);
            return 1;
        }
        case LOADER_TRACKED_FLUSH_VIEW:
            writer = writerOfViewAddress(first);
            if (!writer) return 0;
            *result = passOnAsGiven(context);
            error = GetLastError();
            if (*result) {
                stampCopyTime(writer->copy);
                markLiveCopy(writer->copy, 1);
            }
            SetLastError(error);
            return 1;
        case LOADER_TRACKED_FFLUSH:
            if (first) {
                writer = writerOfKey(LOADER_TRACK_STREAM, first);
                if (!writer) return 0;
                *result = passOnAsGiven(context);
                error = GetLastError();
                if ((int)*result == 0) markLiveCopy(writer->copy, 1);
                SetLastError(error);
                return 1;
            }
            *result = passOnAsGiven(context);
            error = GetLastError();
            markStreamWriters();
            SetLastError(error);
            return 1;
        case LOADER_TRACKED_COMMIT:
            writer = writerOfKey(LOADER_TRACK_DESCRIPTOR, (uint64_t)(int64_t)(int)first);
            if (!writer) return 0;
            *result = passOnAsGiven(context);
            error = GetLastError();
            if ((int)*result == 0) markLiveCopy(writer->copy, 1);
            SetLastError(error);
            return 1;
        case LOADER_TRACKED_FDOPEN:
            writer = writerOfKey(LOADER_TRACK_DESCRIPTOR, (uint64_t)(int64_t)(int)first);
            if (!writer) return 0;
            *result = passOnAsGiven(context);
            error = GetLastError();
            if (*result) addWriterKey(writer, LOADER_TRACK_STREAM, *result, 0);
            SetLastError(error);
            return 1;
        case LOADER_TRACKED_FCLOSE: {
            writer = writerOfKey(LOADER_TRACK_STREAM, first);
            if (!writer) return 0;
            const int descriptor = writer->descriptor;
            const uint64_t handle = writer->handleValue;
            *result = passOnAsGiven(context);
            error = GetLastError();
            removeWriterKey(LOADER_TRACK_STREAM, first);
            if (descriptor >= 0)
                removeWriterKey(LOADER_TRACK_DESCRIPTOR, (uint64_t)(int64_t)descriptor);
            if (handle) removeWriterKey(LOADER_TRACK_HANDLE, handle);
            SetLastError(error);
            return 1;
        }
        case LOADER_TRACKED_CLOSE: {
            const uint64_t descriptor = (uint64_t)(int64_t)(int)first;
            writer = writerOfKey(LOADER_TRACK_DESCRIPTOR, descriptor);
            if (!writer) return 0;
            const uint64_t handle = writer->handleValue;
            *result = passOnAsGiven(context);
            error = GetLastError();
            removeWriterKey(LOADER_TRACK_DESCRIPTOR, descriptor);
            if (handle) removeWriterKey(LOADER_TRACK_HANDLE, handle);
            SetLastError(error);
            return 1;
        }
        default:
            return 0;
    }
}

static uint64_t runTrackedCall(const StandInContext* context) {
    const int operation = context->call->shape;
    if (global_writerKeys) {
        uint64_t writerResult = 0;
        if (runWriterCall(context, operation, &writerResult)) return writerResult;
    }
    if (!global_trackedKeys) return passOnAsGiven(context);
    switch (operation) {
        case LOADER_TRACKED_READ_FILE:       return runTrackedReadFile(context, 0);
        case LOADER_TRACKED_READ_FILE_EX:    return runTrackedReadFile(context, 1);
        case LOADER_TRACKED_WRITE_FILE:      return runTrackedWriteFile(context, 0);
        case LOADER_TRACKED_WRITE_FILE_EX:   return runTrackedWriteFile(context, 1);
        case LOADER_TRACKED_SET_POINTER:     return runTrackedSetPointer(context);
        case LOADER_TRACKED_SET_POINTER_EX:  return runTrackedSetPointerEx(context);
        case LOADER_TRACKED_GET_SIZE:        return runTrackedGetSize(context, 0);
        case LOADER_TRACKED_GET_SIZE_EX:     return runTrackedGetSize(context, 1);
        case LOADER_TRACKED_GET_INFORMATION: return runTrackedGetInformation(context, 0);
        case LOADER_TRACKED_GET_INFORMATION_EX: return runTrackedGetInformation(context, 1);
        case LOADER_TRACKED_SET_END:         return runTrackedSetEnd(context);
        case LOADER_TRACKED_FLUSH_HANDLE:    return runTrackedFlushHandle(context);
        case LOADER_TRACKED_CLOSE_HANDLE:    return runTrackedCloseHandle(context);
        case LOADER_TRACKED_DUPLICATE:       return runTrackedDuplicate(context);
        case LOADER_TRACKED_MAPPING:         return runTrackedMapping(context);
        case LOADER_TRACKED_MAP_VIEW:        return runTrackedMapView(context);
        case LOADER_TRACKED_UNMAP:           return runTrackedUnmap(context);
        case LOADER_TRACKED_FLUSH_VIEW:      return runTrackedFlushView(context);
        case LOADER_TRACKED_UNSUPPORTED:     return runTrackedUnsupported(context);
        case LOADER_TRACKED_FCLOSE:          return runTrackedFclose(context);
        case LOADER_TRACKED_FDOPEN:          return runTrackedFdopen(context);
        case LOADER_TRACKED_READ:
        case LOADER_TRACKED_WRITE:
        case LOADER_TRACKED_LSEEK:
        case LOADER_TRACKED_LSEEK64:
        case LOADER_TRACKED_TELL:
        case LOADER_TRACKED_TELL64:
        case LOADER_TRACKED_CHSIZE:
        case LOADER_TRACKED_CHSIZE_S:
        case LOADER_TRACKED_FILELENGTH:
        case LOADER_TRACKED_FILELENGTH64:
        case LOADER_TRACKED_COMMIT:          return runTrackedDescriptor(context, operation);
        case LOADER_TRACKED_CLOSE:           return runTrackedClose(context);
        case LOADER_TRACKED_FSTAT32:
        case LOADER_TRACKED_FSTAT32I64:
        case LOADER_TRACKED_FSTAT64:
        case LOADER_TRACKED_FSTAT64I32:      return runTrackedFileFacts(context, operation);
        default:                             return runTrackedStream(context, operation);
    }
}

static void adjustTrackedOpen(const StandInContext* context, uint64_t* sent, int useTwin) {
    const StandInCall* call = context->call;
    switch (call->kind) {
        case LOADER_KIND_CREATE_FILE:
            sent[1] = GENERIC_READ;
            sent[2] = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
            sent[4] = OPEN_EXISTING;
            sent[5] &= ~(uint64_t)FILE_FLAG_DELETE_ON_CLOSE;
            break;
        case LOADER_KIND_CREATE_FILE_2:
            sent[1] = GENERIC_READ;
            sent[2] = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
            sent[3] = OPEN_EXISTING;
            break;
        case LOADER_KIND_FILE_MODE:
            sent[call->extraAt] = useTwin || !call->narrow ? (uint64_t)L"rb" : (uint64_t)"rb";
            if (strstr(call->name, "sopen")) sent[2] = 0x40;
            break;
        case LOADER_KIND_LOW_OPEN:
            sent[call->extraAt] = 0x8000;
            if (strstr(call->name, "sopen")) sent[(size_t)call->extraAt + 1] = 0x40;
            break;
        case LOADER_KIND_LIBRARY_OPEN:
            sent[call->extraAt] = 0x21;
            sent[(size_t)call->extraAt + 1] = 0x40;
            break;
        default:
            break;
    }
}

static int callIsOpen(const StandInCall* call) {
    return call->kind == LOADER_KIND_CREATE_FILE || call->kind == LOADER_KIND_CREATE_FILE_2
        || call->kind == LOADER_KIND_FILE_MODE || call->kind == LOADER_KIND_LOW_OPEN
        || call->kind == LOADER_KIND_LIBRARY_OPEN;
}

static int callSucceeded(const StandInCall* call, uint64_t result) {
    switch (call->failure) {
        case LOADER_FAILS_HANDLE:       return result != (uint64_t)INVALID_HANDLE_VALUE;
        case LOADER_FAILS_HRESULT:      return SUCCEEDED((HRESULT)(uint32_t)result);
        case LOADER_FAILS_ATTRIBUTES:   return (uint32_t)result != INVALID_FILE_ATTRIBUTES;
        case LOADER_FAILS_MINUS_ONE:    return (int)result != -1;
        case LOADER_FAILS_ERROR_NUMBER: return (int)result == 0;
        default:                        return result != 0;
    }
}

static void trackRuntimeStream(const StandInContext* context, TrackedFile* file, FILE* stream) {
    typedef int (__cdecl* FileNumberFunction)(FILE*);
    typedef intptr_t (__cdecl* OsHandleFunction)(int);
    typedef int (__cdecl* SetBufferFunction)(FILE*, char*, int, size_t);
    const SetBufferFunction setBuffer = (SetBufferFunction)runtimeFunctionBeside(context, "setvbuf");
    if (setBuffer) setBuffer(stream, nullptr, _IONBF, 0);
    addTrackedKey(file, LOADER_TRACK_STREAM, (uint64_t)stream);
    const FileNumberFunction fileNumber = (FileNumberFunction)runtimeFunctionBeside(context, "_fileno");
    if (!fileNumber) return;
    const int descriptor = fileNumber(stream);
    if (descriptor < 0) return;
    file->descriptor = descriptor;
    addTrackedKey(file, LOADER_TRACK_DESCRIPTOR, (uint64_t)(int64_t)descriptor);
    const OsHandleFunction osHandle = (OsHandleFunction)runtimeFunctionBeside(context, "_get_osfhandle");
    if (!osHandle) return;
    const intptr_t handle = osHandle(descriptor);
    if (handle == -1) return;
    file->handleValue = (uint64_t)handle;
    int known = 0;
    identityOfHandle((HANDLE)handle, &file->volume, &file->fileId, &known);
    if (known) addTrackedKey(file, LOADER_TRACK_HANDLE, (uint64_t)handle);
}

static void trackRuntimeDescriptor(const StandInContext* context, TrackedFile* file, int descriptor) {
    typedef intptr_t (__cdecl* OsHandleFunction)(int);
    file->descriptor = descriptor;
    addTrackedKey(file, LOADER_TRACK_DESCRIPTOR, (uint64_t)(int64_t)descriptor);
    const OsHandleFunction osHandle = (OsHandleFunction)runtimeFunctionBeside(context, "_get_osfhandle");
    if (!osHandle) return;
    const intptr_t handle = osHandle(descriptor);
    if (handle == -1) return;
    file->handleValue = (uint64_t)handle;
    int known = 0;
    identityOfHandle((HANDLE)handle, &file->volume, &file->fileId, &known);
    if (known) addTrackedKey(file, LOADER_TRACK_HANDLE, (uint64_t)handle);
}

static void noteTrackedOpen(const StandInContext* context, uint64_t result, ArchiveStore* store) {
    const StandInCall* call = context->call;
    TrackedFile* file = newTrackedFile(store, context->folder);
    if (!file) return;
    const uint64_t* given = context->arguments;
    switch (call->kind) {
        case LOADER_KIND_CREATE_FILE:
        case LOADER_KIND_CREATE_FILE_2: {
            const DWORD access = (DWORD)given[1];
            file->canRead = (access & (GENERIC_READ | GENERIC_ALL | FILE_READ_DATA
                                       | MAXIMUM_ALLOWED)) != 0;
            file->canWrite = (access & (GENERIC_WRITE | GENERIC_ALL | FILE_WRITE_DATA
                                        | FILE_APPEND_DATA | MAXIMUM_ALLOWED)) != 0;
            file->append = (access & FILE_APPEND_DATA)
                        && !(access & (GENERIC_WRITE | GENERIC_ALL | FILE_WRITE_DATA));
            const DWORD flags = call->kind == LOADER_KIND_CREATE_FILE
                ? (DWORD)given[5]
                : (given[4] ? ((const CREATEFILE2_EXTENDED_PARAMETERS*)given[4])->dwFileFlags : 0);
            file->overlapped = (flags & FILE_FLAG_OVERLAPPED) != 0;
            file->handleValue = result;
            int known = 0;
            identityOfHandle((HANDLE)result, &file->volume, &file->fileId, &known);
            addTrackedKey(file, LOADER_TRACK_HANDLE, result);
            break;
        }
        case LOADER_KIND_FILE_MODE: {
            const void* mode = (const void*)given[call->extraAt];
            int first = 0, plus = 0;
            for (int i = 0;; ++i) {
                const int letter = call->narrow ? ((const char*)mode)[i] : ((const wchar_t*)mode)[i];
                if (!letter || letter == ',') break;
                if (!first && letter != ' ') first = letter;
                if (letter == '+') plus = 1;
            }
            file->canRead = first == 'r' || plus;
            file->canWrite = first != 'r' || plus;
            file->append = first == 'a';
            FILE* stream = call->outAt != LOADER_NO_ARGUMENT
                         ? (FILE*)(*(uint64_t*)given[call->outAt]) : (FILE*)result;
            if (stream) trackRuntimeStream(context, file, stream);
            break;
        }
        case LOADER_KIND_LOW_OPEN: {
            const int flags = (int)given[call->extraAt];
            const int kind = flags & 3;
            file->canRead = kind == 0 || kind == 2;
            file->canWrite = kind == 1 || kind == 2;
            file->append = (flags & 0x0008) != 0;
            const int descriptor = call->outAt != LOADER_NO_ARGUMENT
                                 ? *(int*)given[call->outAt] : (int)result;
            if (descriptor >= 0) trackRuntimeDescriptor(context, file, descriptor);
            break;
        }
        case LOADER_KIND_LIBRARY_OPEN: {
            const int mode = (int)given[call->extraAt];
            file->canRead = (mode & 0x01) != 0;
            file->canWrite = (mode & (0x02 | 0x08)) != 0;
            file->append = (mode & 0x08) != 0;
            if (result) trackRuntimeStream(context, file, (FILE*)result);
            break;
        }
        default:
            break;
    }
    if (!file->keys) {
        trackedFileClosed(file);
        return;
    }
#if LOADER_SHARED_EDITS_BETA_LINES
    writeLog(LOADER_TAG_SHARED_EDITS "%s: %s opened through %s, %s",
             global_redirectFolders[context->folder].nameText, store->archiveName,
             plainCallName(call), file->canWrite ? "writing into its change store"
                                                 : "reading through its change store");
#endif
}

static uint64_t runSetInformation(const StandInContext* context) {
    static const int renameClass = 3, renameExtendedClass = 22;
    const int informationClass = (int)context->arguments[1];
    TrackedUse use;
    if (beginTracked(LOADER_TRACK_HANDLE, context->arguments[0], &use))
        return runTrackedSetInformation(context, use.file, informationClass);
    const FILE_RENAME_INFO* renameBlock = (const FILE_RENAME_INFO*)context->arguments[2];
    const DWORD size = (DWORD)context->arguments[3];
    if ((informationClass != renameClass && informationClass != renameExtendedClass) || !renameBlock
        || size < offsetof(FILE_RENAME_INFO, FileName) || renameBlock->RootDirectory)
        return passOnAsGiven(context);
    const size_t length = renameBlock->FileNameLength / sizeof(wchar_t);
    if (!length || offsetof(FILE_RENAME_INFO, FileName) + renameBlock->FileNameLength > size)
        return passOnAsGiven(context);
    wchar_t* name = (wchar_t*)malloc((length + 1) * sizeof(wchar_t));
    if (!name) return failStandIn(context, ERROR_NOT_ENOUGH_MEMORY);
    memcpy(name, renameBlock->FileName, length * sizeof(wchar_t));
    name[length] = 0;
    if (!wcspbrk(name, L"\\/:")) {
        free(name);
        return passOnAsGiven(context);
    }
    const int internal = wcsncmp(name, L"\\??\\", 4) == 0;
    const DWORD entryError = GetLastError();
    MappedName mapped;
    mapFileName(context->folder, plainCallName(context->call), internal ? name + 4 : name,
                LOADER_USE_WRITE, 0, &mapped);
    free(name);
    if (mapped.failure != ERROR_SUCCESS) {
        finishMappedName(context->folder, &mapped, 0);
        return failStandIn(context, mapped.failure);
    }
    if (!mapped.path) {
        finishMappedName(context->folder, &mapped, 0);
        SetLastError(entryError);
        return passOnAsGiven(context);
    }
    const wchar_t* body = pathHasPrefix(mapped.path) ? mapped.path + 4 : mapped.path;
    const size_t bodyLength = wcslen(body);
    const size_t headerBytes = offsetof(FILE_RENAME_INFO, FileName);
    const size_t nameBytes = (bodyLength + 4) * sizeof(wchar_t);
    FILE_RENAME_INFO* changed = (FILE_RENAME_INFO*)malloc(headerBytes + nameBytes
                                                          + sizeof(wchar_t));
    if (!changed) {
        free(mapped.path);
        finishMappedName(context->folder, &mapped, 0);
        return failStandIn(context, ERROR_NOT_ENOUGH_MEMORY);
    }
    memcpy(changed, renameBlock, headerBytes);
    memcpy(changed->FileName, L"\\??\\", 4 * sizeof(wchar_t));
    memcpy(changed->FileName + 4, body, (bodyLength + 1) * sizeof(wchar_t));
    changed->FileNameLength = (DWORD)nameBytes;
    uint64_t sent[LOADER_ARGUMENTS_PASSED] = {};
    for (int i = 0; i < context->call->argumentCount; ++i) sent[i] = context->arguments[i];
    sent[2] = (uint64_t)changed;
    sent[3] = headerBytes + nameBytes + sizeof(wchar_t);
    SetLastError(entryError);
    const uint64_t result = callPassedOn(context->passOn, sent, context->call->argumentCount);
    const DWORD error = GetLastError();
    free(changed);
    free(mapped.path);
    finishMappedName(context->folder, &mapped, result != 0);
    SetLastError(error);
    return result;
}

static void planSearch(int folder, const char* callName, const wchar_t* pattern,
                       SearchPlan* plan) {
    plan->one = nullptr;
    plan->game = nullptr;
    plan->ownFolder = nullptr;
    if (nameIsDevice(pattern)) return;
    const size_t length = wcsnlen(pattern, LOADER_PATH_MOST + 1);
    if (!length || length > LOADER_PATH_MOST) return;
    size_t split = length;
    while (split && pattern[split - 1] != L'\\' && pattern[split - 1] != L'/'
           && !(split == 2 && pattern[1] == L':'))
        --split;
    const wchar_t* last = pattern + split;
    if (!last[0]) return;
    if (wideNamesMatch(last, L"modloader.ini")) {
        PathFacts whole;
        readPathFacts(pattern, &whole);
        const int above = !whole.failed && whole.place == LOADER_PLACE_ABOVE_GAME_INI;
        releasePathFacts(&whole);
        if (above) {
            plan->one = pathFromParts(global_hostedFolders[folder], L"modloader.ini", 0,
                                      nullptr);
            return;
        }
    }
    wchar_t folderSmall[LOADER_PATH_SMALL];
    wchar_t* folderOwned = nullptr;
    const wchar_t* folderName = L".";
    if (split) {
        size_t folderLength = split;
        if (folderLength > 1 && pattern[folderLength - 1] != L':'
            && pattern[folderLength - 2] != L':')
            --folderLength;
        wchar_t* into = folderLength < LOADER_PATH_SMALL
                      ? folderSmall
                      : (folderOwned = (wchar_t*)malloc((folderLength + 1) * sizeof(wchar_t)));
        if (!into) return;
        memcpy(into, pattern, folderLength * sizeof(wchar_t));
        into[folderLength] = 0;
        folderName = into;
    }
    PathFacts facts;
    readPathFacts(folderName, &facts);
    free(folderOwned);
    if (facts.failed) {
        noteUnmappedPath(folder, callName, pattern, facts.failed);
        return;
    }
    if (facts.place != LOADER_PLACE_DATA && facts.place != LOADER_PLACE_OTHER) {
        if (facts.completed) plan->one = pathFromParts(facts.full, last, facts.extended, nullptr);
        releasePathFacts(&facts);
        return;
    }
    const wchar_t* ownRoot = facts.place == LOADER_PLACE_DATA ? global_sharedEditsFolder
                                                              : global_hostedFolders[folder];
    wchar_t* ownFolder = pathFromParts(ownRoot, facts.relative, facts.extended, nullptr);
    wchar_t* ownPattern = ownFolder ? pathFromParts(ownFolder, last, 0, nullptr) : nullptr;
    wchar_t* gamePattern = pathFromParts(facts.full, last, facts.extended, nullptr);
    if (ownFolder && ownPattern && gamePattern) {
        const int ownThere = folderExists(ownFolder);
        const int gameThere = folderExists(facts.full);
        if (ownThere && gameThere) {
            plan->one = ownPattern;
            plan->game = gamePattern;
            plan->ownFolder = ownFolder;
            noteMapping(folder, callName, gamePattern, ownPattern, "lists first");
        } else if (gameThere) {
            free(ownPattern);
            free(ownFolder);
            if (facts.completed) plan->one = gamePattern;
            else free(gamePattern);
        } else {
            free(gamePattern);
            free(ownFolder);
            plan->one = ownPattern;
            noteMapping(folder, callName, facts.full, ownPattern, "lists");
        }
    } else {
        free(ownFolder);
        free(ownPattern);
        free(gamePattern);
        noteUnmappedPath(folder, callName, pattern, noMemoryReason);
    }
    releasePathFacts(&facts);
}

static void releaseSearchPlan(SearchPlan* plan) {
    free(plan->one);
    free(plan->game);
    free(plan->ownFolder);
}

static MergedSearch* takeMergedSearch(uint64_t handle) {
    if (!global_mergedSearches) return nullptr;
    AcquireSRWLockShared(&global_mergedSearchLock);
    MergedSearch* found = global_mergedSearches;
    while (found && found->ownHandle != handle) found = found->next;
    ReleaseSRWLockShared(&global_mergedSearchLock);
    return found;
}

static void removeMergedSearch(MergedSearch* search) {
    AcquireSRWLockExclusive(&global_mergedSearchLock);
    MergedSearch** link = &global_mergedSearches;
    while (*link && *link != search) link = &(*link)->next;
    if (*link) *link = search->next;
    ReleaseSRWLockExclusive(&global_mergedSearchLock);
    free(search->gamePattern);
    free(search->ownFolder);
    free(search);
}

static int searchNameIsRepeated(const MergedSearch* search, const wchar_t* name) {
    if (wcscmp(name, L".") == 0 || wcscmp(name, L"..") == 0) return 1;
    wchar_t* own = pathFromParts(search->ownFolder, name, 0, nullptr);
    const int repeated = own && pathExists(own);
    free(own);
    return repeated;
}

static int advanceMergedSearch(MergedSearch* search, void* data) {
    const int runtime = search->runtime;
    uint64_t sent[LOADER_ARGUMENTS_PASSED];
    for (;;) {
        if (search->stage == 2) {
            SetLastError(ERROR_NO_MORE_FILES);
            return 0;
        }
        const uint64_t handle = search->stage ? search->gameHandle : search->ownHandle;
        sent[0] = handle;
        sent[1] = (uint64_t)data;
        const uint64_t moved = callPassedOn(search->nextFunction, sent, 2);
        const int found = runtime ? (int)moved == 0 : (int)moved != 0;
        if (found && !search->stage) return 1;
        if (found) {
            const wchar_t* name = runtime
                ? (const wchar_t*)((const char*)data + search->nameOffset)
                : ((const WIN32_FIND_DATAW*)data)->cFileName;
            if (!searchNameIsRepeated(search, name)) return 1;
            continue;
        }
        if (search->stage) {
            search->stage = 2;
            continue;
        }
        memcpy(sent, search->openArguments, sizeof(sent));
        sent[0] = (uint64_t)search->gamePattern;
        sent[search->dataAt] = (uint64_t)data;
        search->gameHandle = callPassedOn(search->firstFunction, sent, search->argumentCount);
        if (search->gameHandle == (uint64_t)INVALID_HANDLE_VALUE) {
            search->gameHandle = 0;
            search->stage = 2;
            continue;
        }
        search->stage = 1;
        const wchar_t* name = runtime
            ? (const wchar_t*)((const char*)data + search->nameOffset)
            : ((const WIN32_FIND_DATAW*)data)->cFileName;
        if (!searchNameIsRepeated(search, name)) return 1;
    }
}

static void closeMergedSearch(MergedSearch* search, void* closeFunction) {
    if (search->gameHandle) {
        uint64_t sent[LOADER_ARGUMENTS_PASSED] = { search->gameHandle };
        callPassedOn(closeFunction, sent, 1);
    }
}

static void findDataToNarrow(const WIN32_FIND_DATAW* wide, WIN32_FIND_DATAA* narrow) {
    const UINT codePage = fileNameCodePage();
    memcpy(narrow, wide, offsetof(WIN32_FIND_DATAW, cFileName));
    WideCharToMultiByte(codePage, 0, wide->cFileName, -1, narrow->cFileName, MAX_PATH,
                        nullptr, nullptr);
    WideCharToMultiByte(codePage, 0, wide->cAlternateFileName, -1,
                        narrow->cAlternateFileName, 14, nullptr, nullptr);
}

static size_t runtimeNameOffset(int dataKind) {
    switch (dataKind) {
        case LOADER_FIND_DATA_32:       return offsetof(_finddata32_t, name);
        case LOADER_FIND_DATA_32_LARGE: return offsetof(_finddata32i64_t, name);
        case LOADER_FIND_DATA_64_SMALL: return offsetof(_finddata64i32_t, name);
        default:                        return offsetof(__finddata64_t, name);
    }
}

static void runtimeDataToNarrow(const void* wide, void* narrow, size_t nameOffset) {
    memcpy(narrow, wide, nameOffset);
    WideCharToMultiByte(fileNameCodePage(), 0,
                        (const wchar_t*)((const char*)wide + nameOffset), -1,
                        (char*)narrow + nameOffset, MAX_PATH, nullptr, nullptr);
}

static MergedSearch* addMergedSearch(const StandInContext* context, SearchPlan* plan,
                                     uint64_t ownHandle, void* firstFunction,
                                     void* nextFunction, void* closeFunction,
                                     int dataAt, size_t nameOffset, int runtime) {
    MergedSearch* search = (MergedSearch*)calloc(1, sizeof(MergedSearch));
    if (!search) return nullptr;
    search->ownHandle = ownHandle;
    search->firstFunction = firstFunction;
    search->nextFunction = nextFunction;
    search->closeFunction = closeFunction;
    search->gamePattern = plan->game;
    search->ownFolder = plan->ownFolder;
    plan->game = nullptr;
    plan->ownFolder = nullptr;
    for (int i = 0; i < context->call->argumentCount; ++i)
        search->openArguments[i] = context->arguments[i];
    search->argumentCount = context->call->argumentCount;
    search->dataAt = (uint8_t)dataAt;
    search->nameOffset = nameOffset;
    search->runtime = (uint8_t)runtime;
    AcquireSRWLockExclusive(&global_mergedSearchLock);
    search->next = global_mergedSearches;
    global_mergedSearches = search;
    ReleaseSRWLockExclusive(&global_mergedSearchLock);
    return search;
}

static uint64_t runFindFirst(const StandInContext* context) {
    const StandInCall* call = context->call;
    const void* raw = (const void*)context->arguments[0];
    if (!raw || !nameIsReadable(raw, call->narrow)) return passOnAsGiven(context);
    const DWORD entryError = GetLastError();
    wchar_t shortBuffer[LOADER_PATH_SMALL];
    wchar_t* owned = nullptr;
    const wchar_t* pattern = (const wchar_t*)raw;
    if (call->narrow) {
        owned = wideOfNarrow((const char*)raw, fileNameCodePage(), shortBuffer, LOADER_PATH_SMALL);
        if (!owned) return passOnAsGiven(context);
        pattern = owned;
    }
    SearchPlan plan;
    planSearch(context->folder, plainCallName(call), pattern, &plan);
    if (owned && owned != shortBuffer) free(owned);
    void* first = !plan.one ? nullptr
                : call->narrow ? functionBesidePassOn(context->passOn, call->wideTwin)
                               : context->passOn;
    if (!first) {
        releaseSearchPlan(&plan);
        SetLastError(entryError);
        return passOnAsGiven(context);
    }
    WIN32_FIND_DATAW wideData;
    void* given = (void*)context->arguments[call->extraAt];
    WIN32_FIND_DATAW* into = call->narrow ? &wideData : (WIN32_FIND_DATAW*)given;
    uint64_t sent[LOADER_ARGUMENTS_PASSED] = {};
    for (int i = 0; i < call->argumentCount; ++i) sent[i] = context->arguments[i];
    sent[0] = (uint64_t)plan.one;
    sent[call->extraAt] = (uint64_t)into;
    SetLastError(entryError);
    uint64_t handle = callPassedOn(first, sent, call->argumentCount);
    DWORD error = GetLastError();
    if (plan.game) {
        if (handle == (uint64_t)INVALID_HANDLE_VALUE) {
            sent[0] = (uint64_t)plan.game;
            SetLastError(entryError);
            handle = callPassedOn(first, sent, call->argumentCount);
            error = GetLastError();
        } else if (!addMergedSearch(context, &plan, handle, first, (void*)FindNextFileW,
                                    (void*)FindClose, call->extraAt, 0, 0)) {
            noteUnmappedPath(context->folder, plainCallName(call), plan.one, noMemoryReason);
        }
    }
    if (call->narrow && handle != (uint64_t)INVALID_HANDLE_VALUE)
        findDataToNarrow(&wideData, (WIN32_FIND_DATAA*)given);
    releaseSearchPlan(&plan);
    SetLastError(error);
    return handle;
}

static uint64_t runFindNext(const StandInContext* context) {
    MergedSearch* search = takeMergedSearch(context->arguments[0]);
    if (!search) return passOnAsGiven(context);
    WIN32_FIND_DATAW wideData;
    void* given = (void*)context->arguments[1];
    WIN32_FIND_DATAW* into = context->call->narrow ? &wideData : (WIN32_FIND_DATAW*)given;
    const int found = advanceMergedSearch(search, into);
    const DWORD error = GetLastError();
    if (found && context->call->narrow) findDataToNarrow(&wideData, (WIN32_FIND_DATAA*)given);
    SetLastError(error);
    return (uint64_t)found;
}

static uint64_t runFindClose(const StandInContext* context) {
    MergedSearch* search = takeMergedSearch(context->arguments[0]);
    if (search) {
        closeMergedSearch(search, search->closeFunction);
        removeMergedSearch(search);
    }
    return passOnAsGiven(context);
}

static void wideNextName(const char* wideFirstName, char* out, size_t room) {
    formatInto(out, room, "%s", wideFirstName);
    char* first = strstr(out, "first");
    if (first) {
        char rest[32];
        strcpy_s(rest, first + 5);
        sprintf_s(first, room - (size_t)(first - out), "next%s", rest);
    }
}

static uint64_t runRuntimeFindFirst(const StandInContext* context) {
    const StandInCall* call = context->call;
    const void* raw = (const void*)context->arguments[0];
    if (!raw || !nameIsReadable(raw, call->narrow)) return passOnAsGiven(context);
    const DWORD entryError = GetLastError();
    wchar_t shortBuffer[LOADER_PATH_SMALL];
    wchar_t* owned = nullptr;
    const wchar_t* pattern = (const wchar_t*)raw;
    if (call->narrow) {
        owned = wideOfNarrow((const char*)raw, fileNameCodePage(), shortBuffer, LOADER_PATH_SMALL);
        if (!owned) return passOnAsGiven(context);
        pattern = owned;
    }
    SearchPlan plan;
    planSearch(context->folder, plainCallName(call), pattern, &plan);
    if (owned && owned != shortBuffer) free(owned);
    const char* wideName = call->narrow ? call->wideTwin : call->name;
    void* first = !plan.one ? nullptr
                : call->narrow ? functionBesidePassOn(context->passOn, wideName)
                               : context->passOn;
    if (!first) {
        releaseSearchPlan(&plan);
        SetLastError(entryError);
        return passOnAsGiven(context);
    }
    const size_t nameOffset = runtimeNameOffset(call->shape);
    _wfinddata64_t wideData;
    void* given = (void*)context->arguments[1];
    void* into = call->narrow ? (void*)&wideData : given;
    uint64_t sent[LOADER_ARGUMENTS_PASSED] = {};
    sent[0] = (uint64_t)plan.one;
    sent[1] = (uint64_t)into;
    SetLastError(entryError);
    uint64_t handle = callPassedOn(first, sent, 2);
    if (plan.game) {
        if (handle == (uint64_t)INVALID_HANDLE_VALUE) {
            sent[0] = (uint64_t)plan.game;
            handle = callPassedOn(first, sent, 2);
        } else {
            char nextName[48];
            wideNextName(wideName, nextName, sizeof(nextName));
            void* next = functionBesidePassOn(context->passOn, nextName);
            void* close = functionBesidePassOn(context->passOn, "_findclose");
            if (!next || !close
                || !addMergedSearch(context, &plan, handle, first, next, close, 1, nameOffset,
                                    1))
                noteUnmappedPath(context->folder, plainCallName(call), plan.one,
                                 noMemoryReason);
        }
    }
    if (call->narrow && handle != (uint64_t)INVALID_HANDLE_VALUE)
        runtimeDataToNarrow(&wideData, given, nameOffset);
    const DWORD error = GetLastError();
    releaseSearchPlan(&plan);
    SetLastError(error);
    return handle;
}

static uint64_t runRuntimeFindNext(const StandInContext* context) {
    MergedSearch* search = takeMergedSearch(context->arguments[0]);
    if (!search) return passOnAsGiven(context);
    _wfinddata64_t wideData;
    void* given = (void*)context->arguments[1];
    void* into = context->call->narrow ? (void*)&wideData : given;
    const int found = advanceMergedSearch(search, into);
    if (!found) return ~0ull;
    if (context->call->narrow) runtimeDataToNarrow(&wideData, given, search->nameOffset);
    return 0;
}

static uint64_t runRuntimeFindClose(const StandInContext* context) {
    MergedSearch* search = takeMergedSearch(context->arguments[0]);
    if (search) {
        closeMergedSearch(search, search->closeFunction);
        removeMergedSearch(search);
    }
    return passOnAsGiven(context);
}

static void* resolveDelayedImport(StandInEntry* entry, const StandInCall* call) {
    if (!entry->delayedDll) return nullptr;
    const HMODULE module = LoadLibraryA(global_delayedDllNames[entry->delayedDll - 1]);
    void* found = module ? (void*)GetProcAddress(module, call->name) : nullptr;
    if (found)
        InterlockedCompareExchangePointer((void* volatile*)&entry->passOn, found, nullptr);
    return entry->passOn;
}

extern "C" uint64_t standInCalled(uint32_t index, const uint64_t* arguments) {
    StandInEntry* entry = &global_standIns[index];
    const uint32_t numbered = LOADER_MAX_HOSTED_FOLDERS * LOADER_STAND_IN_CALLS;
    StandInContext context;
    context.folder = index < numbered ? (int)(index / LOADER_STAND_IN_CALLS) : entry->folder;
    context.call = &standInCalls[index < numbered ? index % LOADER_STAND_IN_CALLS
                                                  : entry->call];
    context.arguments = arguments;
    context.passOn = entry->passOn;
    if (!context.passOn) context.passOn = resolveDelayedImport(entry, context.call);
    if (!context.passOn) return failStandIn(&context, ERROR_PROC_NOT_FOUND);
    switch (context.call->kind) {
        case LOADER_KIND_NAMES:
        case LOADER_KIND_PROFILE:              return runRowNames(&context);
        case LOADER_KIND_CREATE_FILE:          return runCreateFile(&context);
        case LOADER_KIND_CREATE_FILE_2:        return runCreateFile2(&context);
        case LOADER_KIND_FILE_MODE:            return runFileMode(&context);
        case LOADER_KIND_LOW_OPEN:             return runLowOpen(&context);
        case LOADER_KIND_LIBRARY_OPEN:         return runLibraryOpen(&context);
        case LOADER_KIND_SYMBOLIC_LINK:        return runSymbolicLink(&context);
        case LOADER_KIND_FIND_FIRST:           return runFindFirst(&context);
        case LOADER_KIND_FIND_NEXT:            return runFindNext(&context);
        case LOADER_KIND_FIND_CLOSE:           return runFindClose(&context);
        case LOADER_KIND_RUNTIME_FIND_FIRST:   return runRuntimeFindFirst(&context);
        case LOADER_KIND_RUNTIME_FIND_NEXT:    return runRuntimeFindNext(&context);
        case LOADER_KIND_RUNTIME_FIND_CLOSE:   return runRuntimeFindClose(&context);
        case LOADER_KIND_SET_INFORMATION:      return runSetInformation(&context);
        case LOADER_KIND_LOAD_LIBRARY:         return runLoadLibrary(&context);
        case LOADER_KIND_GET_PROCEDURE:        return runGetProcedure(&context);
        case LOADER_KIND_CURRENT_DIRECTORY:    return runCurrentDirectory(&context);
        case LOADER_KIND_TRACKED:              return runTrackedCall(&context);
        default:                               return passOnAsGiven(&context);
    }
}

#if LOADER_HOSTING_BETA_LINES
static const char* hostingThreadWords() {
    const DWORD process = GetCurrentProcessId();
    DWORD earliest = 0;
    unsigned long long earliestTime = ~0ull;
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot != INVALID_HANDLE_VALUE) {
        THREADENTRY32 entry;
        entry.dwSize = sizeof(entry);
        if (Thread32First(snapshot, &entry)) {
            do {
                if (entry.th32OwnerProcessID != process) continue;
                const HANDLE thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION,
                                                 FALSE, entry.th32ThreadID);
                if (!thread) continue;
                FILETIME created, ended, kernel, user;
                if (GetThreadTimes(thread, &created, &ended, &kernel, &user)
                    && fileTimeNumber(created) < earliestTime) {
                    earliestTime = fileTimeNumber(created);
                    earliest = entry.th32ThreadID;
                }
                CloseHandle(thread);
            } while (Thread32Next(snapshot, &entry));
        }
        CloseHandle(snapshot);
    }
    return earliest == GetCurrentThreadId() ? "on the game's main thread"
                                            : "on the loader's own thread";
}
#endif

static int loadHostedFile(HostedFile* file, int ultimateAsiLoader,
                          const char* threadWords) {
    if (file->reason[0] || hostedFileHasCopy(file, ultimateAsiLoader)) return 0;
    if (!file->path[0]) {
        noteHostedLoadFailure(file, ERROR_FILENAME_EXCED_RANGE);
        return 0;
    }
    const HMODULE module = LoadLibraryExW(file->path, nullptr,
                                          LOAD_WITH_ALTERED_SEARCH_PATH);
    const DWORD loadError = GetLastError();
    drainPlacementNotes();
    if (!module) {
        noteHostedLoadFailure(file, loadError);
        return 0;
    }
    const HostedStartFunction startUp =
        (HostedStartFunction)GetProcAddress(module, "InitializeASI");
    if (startUp && !callHostedStart(startUp, file->fileText)) {
        writeLog(LOADER_TAG_HOSTED "%s\\%s FAILED: its InitializeASI stopped at "
                 "a fault (see the ERROR report)", file->folderText,
                 file->fileText);
        formatInto(file->reason, sizeof(file->reason),
                   "its start-up stopped at a fault");
        return 0;
    }
    noteHookedStandIns();
    if (GetProcAddress(module, "Init") && !pathFitsCodePage(file->path))
        writeLog(LOADER_TAG_HOSTED "%s\\%s is loaded but not started as a "
                 "plugin: its path cannot be written in the PC's code page",
                 file->folderText, file->fileText);
#if LOADER_HOSTING_BETA_LINES
    writeLog(LOADER_TAG_HOSTED "%s\\%s loaded %llu ms after the game started, "
             "%s; %s", file->folderText, file->fileText,
             millisecondsSinceGameStarted(), threadWords,
             startUp ? "its InitializeASI was called" : "it has no InitializeASI");
#else
    (void)threadWords;
#endif
    return 1;
}

static void showHostedFailures() {
    static const char lead[] = "These .asi mods in the Mods folder could not be "
                               "loaded:\n\n";
    static const char goesOn[] = "\nThe game goes on without them. Details are "
                                 "in Mods\\";
    static const char logName[] = "\\endure_and_survive.log.";
    size_t room = sizeof(lead) + sizeof(goesOn) + sizeof(logName)
                + strlen(ownFolderName);
    int failed = 0;
    for (int i = 0; i < global_hostedFileCount; ++i) {
        const HostedFile* file = &global_hostedFiles[i];
        if (!file->reason[0]) continue;
        room += strlen(file->folderText) + strlen(file->fileText)
              + strlen(file->reason) + 4;
        ++failed;
    }
    if (!failed) return;
    char* text = (char*)malloc(room);
    if (!text) {
        writeLog(LOADER_TAG_HOSTED "the message naming the .asi mods that could "
                 "not be loaded was not shown: no memory was left");
        return;
    }
    size_t used = (size_t)sprintf_s(text, room, "%s", lead);
    for (int i = 0; i < global_hostedFileCount; ++i) {
        const HostedFile* file = &global_hostedFiles[i];
        if (file->reason[0])
            used += (size_t)sprintf_s(text + used, room - used, "%s\\%s: %s\n",
                                      file->folderText, file->fileText,
                                      file->reason);
    }
    sprintf_s(text + used, room - used, "%s%s%s", goesOn, ownFolderName, logName);
    const int need = MultiByteToWideChar(CP_UTF8, 0, text, -1, nullptr, 0);
    wchar_t* wide = need > 0 ? (wchar_t*)malloc(sizeof(wchar_t) * (size_t)need)
                             : nullptr;
    if (wide && MultiByteToWideChar(CP_UTF8, 0, text, -1, wide, need))
        MessageBoxW(nullptr, wide, L"Endure and Survive: Universal Mod Loader",
                    MB_OK | MB_ICONWARNING);
    else
        writeLog(LOADER_TAG_HOSTED "the message naming the .asi mods that could "
                 "not be loaded was not shown: no memory was left");
    free(wide);
    free(text);
}

static int ultimateAsiLoaderLoaded() {
    HMODULE modules[modulesListedMost];
    DWORD bytes = 0;
    if (!K32EnumProcessModules(GetCurrentProcess(), modules, (DWORD)sizeof(modules),
                               &bytes))
        return 0;
    DWORD count = bytes / (DWORD)sizeof(HMODULE);
    if (count > modulesListedMost) count = modulesListedMost;
    for (DWORD i = 0; i < count; ++i)
        if (GetProcAddress(modules[i], "IsUltimateASILoader")) return 1;
    return 0;
}

static void hostAsiMods(const char* lateBecause) {
    if (InterlockedCompareExchange(&global_hostingBegun, 1, 0) != 0) return;
    const char* threadWords = "";
#if LOADER_HOSTING_BETA_LINES
    const ULONGLONG began = GetTickCount64();
    threadWords = hostingThreadWords();
    if (!lateBecause)
        writeLog(LOADER_TAG_HOSTED "the loader's InitializeASI was called %llu "
                 "ms after the game started, %s", millisecondsSinceGameStarted(),
                 threadWords);
#endif
    registerDllLoadNotice();
    prepareSharedEdits();
    listHostedFiles();
    orderHostedFiles();
    keepHostedFolders();
    askAboutRefusedNotice();
    prepareRedirection();
    if (lateBecause && global_hostedFileCount)
        writeLog(LOADER_TAG_HOSTED "the .asi mods in Mods were loaded late, on "
                 "the loader's own thread, because %s: mods that change the "
                 "game's start-up may not work", lateBecause);
    const int ultimateAsiLoader = ultimateAsiLoaderLoaded();
    int loaded = 0;
    for (int i = 0; i < global_hostedFileCount; ++i)
        loaded += loadHostedFile(&global_hostedFiles[i], ultimateAsiLoader,
                                 threadWords);
    showHostedFailures();
    if (loaded) {
        findOverlayForHostedMods();
        placeLiveTick();
    }
#if LOADER_HOSTING_BETA_LINES
    writeLog(LOADER_TAG_HOSTED "%d of %d .asi mods loaded, in loadorder.txt's "
             "order, in %llu ms", loaded, global_hostedFileCount,
             (unsigned long long)(GetTickCount64() - began));
#else
    (void)loaded;
#endif
    InterlockedExchange(&global_hostingFinished, 1);
    startPacking();
}

LOADER_EXPORT void InitializeASI(void) {
    if (!global_hostingAllowed) return;
    hostAsiMods(nullptr);
}

static void waitForHosting() {
    if (!ultimateAsiLoaderLoaded())
        hostAsiMods("the program that loaded the loader is not Ultimate ASI "
                    "Loader");
    const ULONGLONG began = GetTickCount64();
    while (!global_hostingFinished) {
        if (!global_hostingBegun
            && (global_firstMountSeen
                || GetTickCount64() - began >= LOADER_GAME_CODE_CAP_MS))
            hostAsiMods("Ultimate ASI Loader did not call InitializeASI");
        else
            Sleep(hostingPollMs);
    }
}



static const char refreshVersionTextName[] = "Menu2::RootGame::RefreshVersionText";
static const char refreshVersionTextSignature[] =
    "void __cdecl Menu2::RootGame::RefreshVersionText(void)";
static const char menuVersionTextHookName[] = "the Options menu's version text";
static const char menuVersionCheckHookName[] =
    "the Options menu's version text check";
static const char loaderVersionTextLead[] = "ENDURE AND SURVIVE ";
static const char gameVersionTextLead[] = "VER ";
static const char menuVersionSeparator[] = "  -  ";
static const char menuVersionRefusedCharacters[] = "|<>&[]";
static const size_t menuVersionTextBytes = 256;
static const size_t menuVersionPartMost = 225;
static const size_t loaderVersionTextMost = 64;
static const uint32_t partOneVersionTextAt = 0xE4;
static const uint32_t partOneVersionCapacityAt = 0xCC;
static const uint32_t partTwoVersionTextAt = 0xD8;
static const uint32_t partTwoVersionCapacityAt = 0xB9;
static const uint8_t partOneVersionTextBytes[] = { 0x48, 0x8D, 0x8B, 0x2C, 0xCC,
                                                   0x03, 0x00, 0xE8 };
static const uint8_t partTwoVersionTextBytes[] = { 0x48, 0x8D, 0x8F, 0x0C, 0x13,
                                                   0x0B, 0x00, 0xE8 };
static const uint8_t versionCapacityBytes[] = { 0xBA, 0x00, 0x01, 0x00, 0x00 };
static const uint8_t versionCheckCallBytes[] = { 0x74, 0x08, 0x48, 0x8B, 0xCF,
                                                 0xE8 };
static const uint8_t instructionPrefixBytes[] = { 0x26, 0x2E, 0x36, 0x3E, 0x64,
                                                  0x65, 0x66, 0x67, 0xF0, 0xF2,
                                                  0xF3 };
static const int versionTextLoadLength = 7;
static const int versionCheckCompareLength = 6;
static const int versionCheckLength = 16;

struct MenuVersionPart {
    HMODULE module;
    int32_t place;
    char    text[menuVersionPartMost + 1];
};

static MenuVersionPart global_menuVersionParts[LOADER_MAX_PLUGINS];
static int             global_menuVersionPartCount = 0;
static int32_t         global_menuVersionLatePlace = LOADER_MAX_PLUGINS;
static SRWLOCK         global_menuVersionLock = SRWLOCK_INIT;
static char            global_loaderVersionText[loaderVersionTextMost];
static int             global_menuVersionTextRegister = 0;
static uint32_t        global_menuVersionTextOffset = 0;
static int             global_menuVersionCheckRegister = 0;
static uint32_t        global_menuVersionCheckOffset = 0;
static volatile LONG   global_menuVersionTextPlaced = 0;
static volatile LONG   global_menuVersionCheckPlaced = 0;
static volatile LONG   global_menuVersionRebuildWanted = 0;
static volatile LONG   global_menuVersionMade = 0;
static volatile LONG   global_menuVersionGameLength = 0;
static volatile LONG   global_menuVersionExpectedGameLength = 0;
static volatile LONG   global_menuVersionTextFaulted = 0;
static volatile LONG   global_menuVersionCheckFaulted = 0;
static volatile LONG   global_menuVersionNoRoom = 0;

static int menuVersionCharacterAllowed(unsigned int character) {
    return character >= 0x20 && character <= 0x7E
        && !strchr(menuVersionRefusedCharacters, (int)character);
}

static uint64_t registerByProcessorNumber(const SavedRegisters* saved, int number) {
    switch (number) {
        case 0: return saved->rax;
        case 1: return saved->rcx;
        case 2: return saved->rdx;
        case 3: return saved->rbx;
        case 5: return saved->rbp;
        case 6: return saved->rsi;
        case 7: return saved->rdi;
        default: return 0;
    }
}

static const char* readLoaderVersionText() {
    wchar_t path[MAX_PATH];
    const DWORD length = GetModuleFileNameW(global_selfModule, path, MAX_PATH);
    if (!length || length >= MAX_PATH) return "the loader's own path could not be read";
    DWORD ignored = 0;
    const DWORD size = GetFileVersionInfoSizeW(path, &ignored);
    if (!size) return "the loader's file holds none";
    void* data = malloc(size);
    if (!data) return "no memory was left";
    const char* failure = nullptr;
    WORD* translations = nullptr;
    UINT bytes = 0;
    wchar_t query[64];
    wchar_t* value = nullptr;
    UINT valueLength = 0;
    if (!GetFileVersionInfoW(path, 0, size, data)
        || !VerQueryValueW(data, L"\\VarFileInfo\\Translation",
                           (LPVOID*)&translations, &bytes)
        || !translations || bytes < 4) {
        failure = "it names no language";
    } else if (_snwprintf_s(query, _countof(query), _TRUNCATE,
                            L"\\StringFileInfo\\%04x%04x\\ProductVersion",
                            translations[0], translations[1]) < 0
               || !VerQueryValueW(data, query, (LPVOID*)&value, &valueLength)
               || !value || !valueLength || !value[0]) {
        failure = "it holds no ProductVersion";
    } else {
        size_t at = 0;
        for (; value[at] && !failure; ++at) {
            if (at + 1 >= loaderVersionTextMost)
                failure = "its ProductVersion is longer than 63 characters";
            else if (!menuVersionCharacterAllowed(value[at]))
                failure = "its ProductVersion holds a character other than "
                          "printable ASCII, or one of | < > & [ ]";
            else
                global_loaderVersionText[at] = (char)value[at];
        }
        if (!failure) global_loaderVersionText[at] = 0;
    }
    free(data);
    return failure;
}

static size_t expectedGameVersionTextLength() {
    unsigned int numbers[4] = { 0, 0, 0, 0 };
    wchar_t path[MAX_PATH];
    const DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH);
    DWORD ignored = 0;
    const DWORD size = length && length < MAX_PATH
                     ? GetFileVersionInfoSizeW(path, &ignored) : 0;
    void* data = size ? malloc(size) : nullptr;
    VS_FIXEDFILEINFO* fixed = nullptr;
    UINT bytes = 0;
    if (data && GetFileVersionInfoW(path, 0, size, data)
        && VerQueryValueW(data, L"\\", (LPVOID*)&fixed, &bytes) && fixed
        && bytes >= sizeof(VS_FIXEDFILEINFO)) {
        numbers[0] = HIWORD(fixed->dwProductVersionMS);
        numbers[1] = LOWORD(fixed->dwProductVersionMS);
        numbers[2] = HIWORD(fixed->dwProductVersionLS);
        numbers[3] = LOWORD(fixed->dwProductVersionLS);
    }
    free(data);
    char text[64];
    formatInto(text, sizeof(text), "%s%u.%u.%u.%u", gameVersionTextLead, numbers[0],
               numbers[1], numbers[2], numbers[3]);
    return strlen(text);
}

static size_t composeMenuVersionAddition(char* out, size_t room, int wanted,
                                         int* wantedShown, int* partsShown,
                                         int* partsLeftOut) {
    const size_t separator = sizeof(menuVersionSeparator) - 1;
    const size_t lead = sizeof(loaderVersionTextLead) - 1;
    const size_t version = strlen(global_loaderVersionText);
    if (wantedShown) *wantedShown = 0;
    if (partsShown) *partsShown = 0;
    if (partsLeftOut) *partsLeftOut = 0;
    out[0] = 0;
    if (separator + lead + version > room) return 0;
    size_t used = 0;
    memcpy(out + used, menuVersionSeparator, separator);
    used += separator;
    memcpy(out + used, loaderVersionTextLead, lead);
    used += lead;
    memcpy(out + used, global_loaderVersionText, version);
    used += version;
    for (int i = 0; i < global_menuVersionPartCount; ++i) {
        const size_t length = strlen(global_menuVersionParts[i].text);
        if (used + separator + length > room) {
            if (partsLeftOut) ++*partsLeftOut;
            continue;
        }
        memcpy(out + used, menuVersionSeparator, separator);
        used += separator;
        memcpy(out + used, global_menuVersionParts[i].text, length);
        used += length;
        if (partsShown) ++*partsShown;
        if (i == wanted && wantedShown) *wantedShown = 1;
    }
    out[used] = 0;
    return used;
}

static void noteMenuVersionTextFault() {
    if (InterlockedExchange(&global_menuVersionTextFaulted, 1)) return;
    writeLog(LOADER_TAG_VERSION_TEXT "the Options menu's version text was left as "
             "the game made it: the loader's addition stopped at a fault (see "
             "the ERROR report)");
}

static void onMenuVersionTextMade(void* registers, void*) {
    const SavedRegisters* saved = (const SavedRegisters*)registers;
    char* buffer = (char*)(registerByProcessorNumber(saved,
                                                     global_menuVersionTextRegister)
                           + global_menuVersionTextOffset);
    size_t length = 0;
    int faulted = 0;
    LOADER_GUARD_TRY {
        while (length < menuVersionTextBytes && buffer[length]) ++length;
    } LOADER_GUARD_EXCEPT { faulted = 1; }
    if (faulted) {
        noteMenuVersionTextFault();
        return;
    }
    if (length >= menuVersionTextBytes) {
        if (!InterlockedExchange(&global_menuVersionNoRoom, 1))
            writeLog(LOADER_TAG_VERSION_TEXT "the loader's version was not added "
                     "to the Options menu's version text: the game's own text "
                     "fills all %zu bytes of its place", menuVersionTextBytes);
        return;
    }
    char addition[menuVersionTextBytes];
    int partsShown = 0;
    int partsLeftOut = 0;
    AcquireSRWLockShared(&global_menuVersionLock);
    const size_t added = composeMenuVersionAddition(
        addition, menuVersionTextBytes - 1 - length, -1, nullptr, &partsShown,
        &partsLeftOut);
    ReleaseSRWLockShared(&global_menuVersionLock);
    InterlockedExchange(&global_menuVersionGameLength, (LONG)length);
    InterlockedExchange(&global_menuVersionMade, 1);
    if (!added) {
        if (!InterlockedExchange(&global_menuVersionNoRoom, 1))
            writeLog(LOADER_TAG_VERSION_TEXT "the loader's version was not added "
                     "to the Options menu's version text: the game's own text "
                     "is %zu characters long, which leaves too little of the %zu "
                     "the text may hold", length, menuVersionTextBytes - 1);
        return;
    }
#if LOADER_VERSION_TEXT_BETA_LINES
    char shown[menuVersionTextBytes];
#endif
    LOADER_GUARD_TRY {
        memcpy(buffer + length + 1, addition + 1, added - 1);
        buffer[length + added] = 0;
        buffer[length] = addition[0];
#if LOADER_VERSION_TEXT_BETA_LINES
        memcpy(shown, buffer, length + added + 1);
#endif
    } LOADER_GUARD_EXCEPT { faulted = 1; }
    if (faulted) {
        noteMenuVersionTextFault();
        return;
    }
#if LOADER_VERSION_TEXT_BETA_LINES
    writeLog(LOADER_TAG_VERSION_TEXT "the Options menu's version text was made: "
             "\"%s\" (%zu of at most %zu characters; %d plugin part(s) added, %d "
             "left out for lack of room)", shown, length + added,
             menuVersionTextBytes - 1, partsShown, partsLeftOut);
#endif
}

static void onMenuVersionCheck(void* registers, void*) {
    if (!global_menuVersionRebuildWanted) return;
    if (!InterlockedExchange(&global_menuVersionRebuildWanted, 0)) return;
    const SavedRegisters* saved = (const SavedRegisters*)registers;
    const uint32_t current =
        (uint32_t)registerByProcessorNumber(saved, global_menuVersionCheckRegister);
    volatile uint32_t* made =
        (volatile uint32_t*)(saved->rdi + global_menuVersionCheckOffset);
    int faulted = 0;
    LOADER_GUARD_TRY { *made = ~current; } LOADER_GUARD_EXCEPT { faulted = 1; }
    if (faulted && !InterlockedExchange(&global_menuVersionCheckFaulted, 1))
        writeLog(LOADER_TAG_VERSION_TEXT "the Options menu's version text was not "
                 "made again: the loader's request stopped at a fault (see the "
                 "ERROR report)");
}

static const char* placeOwnHookAt(const char* name, uint8_t* address, int length,
                                  LoaderHookCallback callback) {
    if (slotOverlapping(address, (size_t)length) >= 0)
        return "another hook already covers its place";
    MovedPrologue moved;
    if (movablePrologue(address, &moved) != length)
        return "the instruction at its place cannot be moved";
    const int slot = freeSlot();
    if (slot < 0) return "no hook slot is free";
    FunctionSite site;
    memset(&site, 0, sizeof(site));
    site.address = address;
    site.rva = (unsigned int)((uint64_t)address
                              - (uint64_t)GetModuleHandleW(nullptr));
    if (!installEntryHook(slot, name, &site, length, 1, &__ImageBase)
        || !addSubscriber(slot, name, callback, nullptr, &__ImageBase))
        return "its hook could not be placed";
    return nullptr;
}

static const char* hookMenuVersionText(const uint8_t** function) {
    FunctionSite site;
    if (!FindFunctionByName(refreshVersionTextName, refreshVersionTextSignature,
                            &site))
        return "Menu2::RootGame::RefreshVersionText was not found";
    MarkFunctionVerified(refreshVersionTextName, &site);
    const int partOne = inPartOne();
    const uint32_t at = partOne ? partOneVersionTextAt : partTwoVersionTextAt;
    const uint32_t capacityAt = partOne ? partOneVersionCapacityAt
                                        : partTwoVersionCapacityAt;
    const uint8_t* expected = partOne ? partOneVersionTextBytes
                                      : partTwoVersionTextBytes;
    if (site.size < at + sizeof(partOneVersionTextBytes))
        return "Menu2::RootGame::RefreshVersionText is shorter than this loader "
               "knows it";
    uint8_t* place = site.address + at;
    int same = 0;
    LOADER_GUARD_TRY {
        same = memcmp(place, expected, sizeof(partOneVersionTextBytes)) == 0
            && memcmp(site.address + capacityAt, versionCapacityBytes,
                      sizeof(versionCapacityBytes)) == 0;
    } LOADER_GUARD_EXCEPT { same = 0; }
    if (!same)
        return "the bytes of Menu2::RootGame::RefreshVersionText are not those "
               "this loader knows (a game update, or another mod's change)";
    global_menuVersionTextRegister = place[2] & 7;
    memcpy(&global_menuVersionTextOffset, place + 3, 4);
    const char* failure = placeOwnHookAt(menuVersionTextHookName, place,
                                         versionTextLoadLength,
                                         onMenuVersionTextMade);
    if (failure) return failure;
    *function = site.address;
    return nullptr;
}

static uint8_t* findMenuVersionCheck(const uint8_t* function, int* matches) {
    uint8_t* text = nullptr;
    size_t size = 0;
    *matches = 0;
    if (!gameSection(".text", &text, &size) || size < (size_t)versionCheckLength + 1)
        return nullptr;
    const uint32_t field = global_menuVersionTextOffset - 4;
    uint8_t* found = nullptr;
    int count = 0;
    LOADER_GUARD_TRY {
        for (size_t at = 1; at + versionCheckLength <= size && count < 2; ++at) {
            if (text[at] != 0x39) continue;
            const uint8_t modrm = text[at + 1];
            if ((modrm >> 6) != 2 || (modrm & 7) != 7 || ((modrm >> 3) & 7) == 4)
                continue;
            uint32_t displacement = 0;
            memcpy(&displacement, text + at + 2, 4);
            if (displacement != field) continue;
            if (memcmp(text + at + versionCheckCompareLength, versionCheckCallBytes,
                       sizeof(versionCheckCallBytes)) != 0)
                continue;
            int32_t distance = 0;
            memcpy(&distance, text + at + versionCheckLength - 4, 4);
            if (text + at + versionCheckLength + distance != function) continue;
            if ((text[at - 1] & 0xF0) == 0x40
                || memchr(instructionPrefixBytes, text[at - 1],
                          sizeof(instructionPrefixBytes)))
                continue;
            ++count;
            found = text + at;
        }
    } LOADER_GUARD_EXCEPT {
        count = 0;
    }
    *matches = count;
    return count == 1 ? found : nullptr;
}

static const char* hookMenuVersionCheck(const uint8_t* function) {
    int matches = 0;
    uint8_t* place = findMenuVersionCheck(function, &matches);
    if (!place)
        return matches ? "the game's check that makes the text again was found "
                         "at more than one place"
                       : "the game's check that makes the text again was not "
                         "found";
    global_menuVersionCheckRegister = (place[1] >> 3) & 7;
    global_menuVersionCheckOffset = global_menuVersionTextOffset - 4;
    return placeOwnHookAt(menuVersionCheckHookName, place,
                          versionCheckCompareLength, onMenuVersionCheck);
}

static void placeMenuVersionHooks() {
    InterlockedExchange(&global_menuVersionExpectedGameLength,
                        (LONG)expectedGameVersionTextLength());
    const char* unread = readLoaderVersionText();
    if (unread) {
        formatInto(global_loaderVersionText, sizeof(global_loaderVersionText), "%s",
                   LOADER_VERSION);
        writeLog(LOADER_TAG_VERSION_TEXT "the loader's version could not be read "
                 "from its version resource (%s), so its built-in version "
                 LOADER_VERSION " is taken instead", unread);
    }
    const uint8_t* function = nullptr;
    EnterCriticalSection(&global_hookLock);
    const char* failure = hookMenuVersionText(&function);
    const char* checkFailure = failure ? nullptr : hookMenuVersionCheck(function);
    LeaveCriticalSection(&global_hookLock);
    if (failure) {
        writeLog(LOADER_TAG_VERSION_TEXT "the Options menu's version text will not "
                 "show the loader's version: %s", failure);
        return;
    }
    InterlockedExchange(&global_menuVersionTextPlaced, 1);
    if (checkFailure) {
        writeLog(LOADER_TAG_VERSION_TEXT "the Options menu's version text shows the "
                 "loader's version, but a plugin's part shows only when the game "
                 "makes the text again by itself: %s", checkFailure);
        return;
    }
    InterlockedExchange(&global_menuVersionCheckPlaced, 1);
    InterlockedExchange(&global_menuVersionRebuildWanted, 1);
}

static int candidateOfModule(HMODULE module) {
    if (!module) return -1;
    for (int i = 0; i < global_candCount; ++i)
        if (GetModuleHandleA(global_cand[i].file) == module) return i;
    return -1;
}

LOADER_EXPORT int LoaderSetVersionTextPart(LoaderHandle, const char* text) {
    const void* from = _ReturnAddress();
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS
                                | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCWSTR)from, &module))
        module = nullptr;
    const int candidate = candidateOfModule(module);
    char given[menuVersionPartMost + 1];
    size_t length = 0;
    const char* refusal = nullptr;
    if (text) {
        LOADER_GUARD_TRY {
            for (; text[length] && !refusal; ++length) {
                if (length >= menuVersionPartMost)
                    refusal = "it is longer than 225 characters, so it could never "
                              "fit";
                else if (!menuVersionCharacterAllowed((unsigned char)text[length]))
                    refusal = "it holds a character other than printable ASCII, or "
                              "one of | < > & [ ], which the game's text code acts "
                              "on";
                else
                    given[length] = text[length];
            }
        } LOADER_GUARD_EXCEPT {
            refusal = "it could not be read";
        }
    }
    if (refusal) length = 0;
    given[length] = 0;

    int shown = 0;
    int changed = 0;
    int noRoom = 0;
    AcquireSRWLockExclusive(&global_menuVersionLock);
    int index = -1;
    for (int i = 0; i < global_menuVersionPartCount && index < 0; ++i)
        if (global_menuVersionParts[i].module == module) index = i;
    if (!length) {
        if (index >= 0) {
            memmove(&global_menuVersionParts[index], &global_menuVersionParts[index + 1],
                    sizeof(MenuVersionPart)
                        * (size_t)(global_menuVersionPartCount - index - 1));
            --global_menuVersionPartCount;
            changed = 1;
        }
    } else if (index < 0 && global_menuVersionPartCount >= LOADER_MAX_PLUGINS) {
        noRoom = 1;
    } else {
        if (index < 0) {
            const int32_t place = candidate >= 0 ? candidate
                                                 : global_menuVersionLatePlace++;
            index = 0;
            while (index < global_menuVersionPartCount
                   && global_menuVersionParts[index].place <= place)
                ++index;
            memmove(&global_menuVersionParts[index + 1], &global_menuVersionParts[index],
                    sizeof(MenuVersionPart)
                        * (size_t)(global_menuVersionPartCount - index));
            ++global_menuVersionPartCount;
            global_menuVersionParts[index].module = module;
            global_menuVersionParts[index].place = place;
            global_menuVersionParts[index].text[0] = 0;
        }
        if (strcmp(global_menuVersionParts[index].text, given) != 0) {
            memcpy(global_menuVersionParts[index].text, given, length + 1);
            changed = 1;
        }
        char addition[menuVersionTextBytes];
        const size_t gameLength = global_menuVersionMade
                                ? (size_t)global_menuVersionGameLength
                                : (size_t)global_menuVersionExpectedGameLength;
        composeMenuVersionAddition(addition, menuVersionTextBytes - 1 - gameLength,
                                   index, &shown, nullptr, nullptr);
    }
    ReleaseSRWLockExclusive(&global_menuVersionLock);
    if (changed) InterlockedExchange(&global_menuVersionRebuildWanted, 1);
    if (refusal)
        writeHookLine(from, LOADER_TAG_VERSION_TEXT "the part it gave for the Options "
                      "menu's version text was refused, so it has no part there: "
                      "%s", refusal);
    else if (noRoom)
        writeHookLine(from, LOADER_TAG_VERSION_TEXT "the part it gave for the Options "
                      "menu's version text was not kept: %d modules already have "
                      "a part there", LOADER_MAX_PLUGINS);
    return global_menuVersionTextPlaced && shown
        && (global_menuVersionCheckPlaced || !global_menuVersionMade);
}

static DWORD WINAPI start(LPVOID) {
    writeDefaultSettings(global_selfModule, global_iniPath);
    waitForHosting();
    noteHookedStandIns();
    if (global_modLoaderIniPath[0]) {
        const HANDLE watch = CreateThread(nullptr, 0, watchArchiveOrders,
                                          nullptr, 0, nullptr);
        if (watch) CloseHandle(watch);
        else writeLog("ARCHIVES loadorder.txt's archives and MountOrder in ND "
                      "Mod Loader's modloader.ini are matched only at the "
                      "game's start: the thread that matches them while the "
                      "game runs could not be started (Windows error %lu)",
                      GetLastError());
    }
    if (!describeGame()) { writeLog("could not describe the game module"); return 1; }

    if (!waitForGameCode()) {
        writeLog("the game's code was not in place within %d s: its read-only "
                 "data never held the signature \"%s\", so no plugins are loaded "
                 "into this process", LOADER_GAME_CODE_CAP_MS / 1000,
                 listenerUpdateSignature);
        logThisProcess("  ");
        logSections("  ");
        return 0;
    }
    watchGameStops();
    placeMenuVersionHooks();
    loadPluginsOnce();
    return 0;
}

static int wideModsFolder(wchar_t* out, size_t room) {
    static const wchar_t mods[] = L"\\Mods";
    const DWORD length = GetModuleFileNameW(nullptr, out, (DWORD)room);
    if (length == 0 || length >= room) { out[0] = 0; return 0; }
    wchar_t* slash = wcsrchr(out, L'\\');
    if (slash) *slash = 0;
    const size_t folderLength = wcslen(out);
    if (folderLength + sizeof(mods) / sizeof(wchar_t) > room) {
        out[0] = 0;
        return 0;
    }
    memcpy(out + folderLength, mods, sizeof(mods));
    return 1;
}

static int setPaths() {
    return moduleFolder(nullptr, global_gameDir, sizeof(global_gameDir))
        && formatInto(global_modsDir, sizeof(global_modsDir), "%s\\Mods",
                      global_gameDir)
        && formatInto(global_ownFolder, sizeof(global_ownFolder),
                      "%s\\%s", global_modsDir, ownFolderName)
        && formatInto(global_oldOwnFolder, sizeof(global_oldOwnFolder),
                      "%s\\%s", global_modsDir, oldOwnFolderName)
        && formatInto(global_loadorderPath, sizeof(global_loadorderPath),
                      "%s\\loadorder.txt", global_ownFolder)
        && formatInto(global_logPath, sizeof(global_logPath),
                      "%s\\endure_and_survive.log", global_ownFolder)
        && formatInto(global_iniPath, sizeof(global_iniPath),
                      "%s\\endure_and_survive.ini", global_ownFolder)
        && wideModsFolder(global_modsFolderWide, MAX_PATH);
}

#define LOADER_MAX_LISTED_MODULES 1024

static int otherLoaderCopy(HMODULE self, char* out, size_t room) {
    out[0] = 0;
    HMODULE modules[LOADER_MAX_LISTED_MODULES];
    DWORD bytes = 0;
    if (!K32EnumProcessModules(GetCurrentProcess(), modules,
                               (DWORD)sizeof(modules), &bytes))
        return 0;
    DWORD count = bytes / (DWORD)sizeof(HMODULE);
    if (count > LOADER_MAX_LISTED_MODULES) count = LOADER_MAX_LISTED_MODULES;
    for (DWORD i = 0; i < count; ++i) {
        if (modules[i] == self) continue;
        if (!GetProcAddress(modules[i], "LoaderHookFunction")
            || !GetProcAddress(modules[i], "LoaderLog"))
            continue;
        const DWORD length = GetModuleFileNameA(modules[i], out, (DWORD)room);
        if (length == 0 || length >= room) out[0] = 0;
        return 1;
    }
    return 0;
}

BOOL APIENTRY DllMain(HMODULE self, DWORD reason, LPVOID) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;

    if (!inTheGame()) {
#if LOADER_BETA_LINES
        if (setPaths()) {
            const HANDLE note = CreateThread(nullptr, 0, noteOtherProgram,
                                             nullptr, 0, nullptr);
            if (note) CloseHandle(note);
        }
#endif
        return TRUE;
    }

    DisableThreadLibraryCalls(self);
    global_selfModule = self;

    if (!setPaths()) return TRUE;

    char other[MAX_PATH];
    if (otherLoaderCopy(self, other, sizeof(other))) {
        CreateDirectoryA(global_modsDir, nullptr);
        CreateDirectoryA(global_ownFolder, nullptr);
        char mine[MAX_PATH];
        const DWORD length = GetModuleFileNameA(self, mine, MAX_PATH);
        if (length == 0 || length >= MAX_PATH) mine[0] = 0;
        const char* slash = strrchr(other, '\\');
        const char* otherName = slash ? slash + 1 : other;
        if (sameName(otherName, loaderAsiName) || sameName(otherName, loaderDllName))
            writeLog("Endure and Survive: Universal Mod Loader " LOADER_VERSION
                     " at %s does nothing: %s, the old TLOU Plugin Loader, was "
                     "loaded into the game first and loads the plugins. Remove "
                     "it so that this loader loads them",
                     mine[0] ? mine : "(path not readable)", other);
        else
            writeLog("Endure and Survive: Universal Mod Loader " LOADER_VERSION
                     " at %s does nothing: another copy of the loader, %s, was "
                     "loaded into the game first and loads the plugins. Remove "
                     "one of the two", mine[0] ? mine : "(path not readable)",
                     other[0] ? other : "(path not readable)");
        return TRUE;
    }

    CreateDirectoryA(global_modsDir, nullptr);
    CreateDirectoryA(global_ownFolder, nullptr);
    wchar_t ownFolderWide[MAX_PATH];
    CreateDirectoryW(global_modsFolderWide, nullptr);
    if (_snwprintf_s(ownFolderWide, MAX_PATH, _TRUNCATE, L"%s\\%s", global_modsFolderWide,
                     ownFolderNameWide) >= 0)
        CreateDirectoryW(ownFolderWide, nullptr);
    InitializeCriticalSection(&global_logLock);
    global_logLockReady = true;
    InitializeCriticalSection(&global_orderLock);
    global_orderLockReady = true;
    InitializeCriticalSection(&global_copyLock);
    global_copyLockReady = true;
    watchForCrashes();

    moveOldFiles();
    replaceOldLoadOrderHeader();
    writeDefaultOrderFile(global_selfModule, "DEFAULT_LOAD_ORDER",
                          global_loadorderPath, "load order",
                          "the mods load in alphabetical order, plugins by "
                          "their file names");

    prepareHookSlots();
    SetLog(hookFinderLogSink);
    SetCacheFolder(global_ownFolder);
    SetOriginalBytesSource(originalBytesAt);
    if (inPartOne()) {
        placeArchiveHook();
    } else {
        placePartTwoArchiveHook();
        prepareMovieOverlays();
    }

    global_hostingAllowed = 1;
    const HANDLE thread = CreateThread(nullptr, 0, start, nullptr, 0, nullptr);
    if (thread) CloseHandle(thread);
    return TRUE;
}
