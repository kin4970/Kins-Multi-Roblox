// https://github.com/kin4970/Kins-Multi-Roblox
// 12/3/2026 v1.0

#include <windows.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define ROBLOX_EXE L"RobloxPlayerBeta.exe"
#define SINGLETON_EVENT_NAME L"ROBLOX_singletonEvent"

#define SYSTEM_EXTENDED_HANDLE_INFORMATION 0x40
#define OBJECT_NAME_INFORMATION 1
#define OBJECT_TYPE_INFORMATION 2
#define STATUS_INFO_LENGTH_MISMATCH ((LONG)0xC0000004L)

#define OBJECT_QUERY_BUFFER_SIZE 2048
#define HANDLE_TABLE_INITIAL_SIZE (4 * 1024 * 1024)
#define HANDLE_TABLE_MAX_TRIES 12
#define NAME_MAX_CHARS 1024
#define MAX_ROBLOX_PROCESSES 256

typedef struct {
    USHORT length;
    USHORT max_length;
    PWSTR text;
} UString;

// this layout only matches x64 builds
typedef struct {
    PVOID object;
    ULONG_PTR pid;
    ULONG_PTR handle;
    ULONG access;
    USHORT backtrace;
    USHORT type;
    ULONG attributes;
    ULONG reserved;
} Entry;

typedef struct {
    ULONG_PTR count;
    ULONG_PTR reserved;
    Entry entries[1];
} Table;

typedef LONG (NTAPI *QuerySystemFn)(ULONG, PVOID, ULONG, PULONG);
typedef LONG (NTAPI *QueryObjectFn)(HANDLE, ULONG, PVOID, ULONG, PULONG);

static QuerySystemFn query_system;
static QueryObjectFn query_object;

static void show(const wchar_t *text)
{
    MessageBoxW(NULL, text, L"Close Roblox singleton", MB_OK | MB_ICONINFORMATION);
}

static int query_object_name(HANDLE h, ULONG kind, wchar_t *out, size_t max)
{
    union {
        UString str;
        BYTE raw[OBJECT_QUERY_BUFFER_SIZE];
    } buf;
    ULONG ret = 0;
    size_t len;

    out[0] = 0;
    if (query_object(h, kind, buf.raw, sizeof(buf.raw), &ret) != 0)
        return 0;
    if (buf.str.length == 0 || buf.str.text == NULL)
        return 0;

    len = buf.str.length / sizeof(wchar_t);
    if (len >= max)
        len = max - 1;
    memcpy(out, buf.str.text, len * sizeof(wchar_t));
    out[len] = 0;
    return 1;
}

static Table *get_handles(void)
{
    ULONG size = HANDLE_TABLE_INITIAL_SIZE;

    for (int tries = 0; tries < HANDLE_TABLE_MAX_TRIES; tries++) {
        ULONG needed = 0;
        void *data = malloc(size);
        if (data == NULL)
            return NULL;

        LONG status = query_system(SYSTEM_EXTENDED_HANDLE_INFORMATION, data, size, &needed);
        if (status == STATUS_INFO_LENGTH_MISMATCH) {
            free(data);
            size = (needed > size ? needed : size) * 2;
            continue;
        }
        if (status != 0) {
            free(data);
            return NULL;
        }
        return (Table *)data;
    }
    return NULL;
}

static int close_singleton(DWORD pid, Table *table)
{
    HANDLE process = OpenProcess(PROCESS_DUP_HANDLE, FALSE, pid);
    if (process == NULL)
        return 0;

    HANDLE self = GetCurrentProcess();
    int event_type = -1;
    int closed = 0;

    for (ULONG_PTR i = 0; i < table->count; i++) {
        Entry *e = &table->entries[i];
        if (e->pid != pid)
            continue;
        if (event_type != -1 && e->type != event_type)
            continue;

        HANDLE copy = NULL;
        if (!DuplicateHandle(process, (HANDLE)e->handle, self, &copy, 0, FALSE, DUPLICATE_SAME_ACCESS))
            continue;

        wchar_t name[NAME_MAX_CHARS];

        if (event_type == -1 && query_object_name(copy, OBJECT_TYPE_INFORMATION, name, NAME_MAX_CHARS) && wcscmp(name, L"Event") == 0)
            event_type = e->type;

        if (e->type == event_type && query_object_name(copy, OBJECT_NAME_INFORMATION, name, NAME_MAX_CHARS) && wcsstr(name, SINGLETON_EVENT_NAME)) {
            if (DuplicateHandle(process, (HANDLE)e->handle, NULL, NULL, 0, FALSE, DUPLICATE_CLOSE_SOURCE))
                closed++;
        }

        CloseHandle(copy);
    }

    CloseHandle(process);
    return closed;
}

static int find_roblox(DWORD *pids, int max)
{
    int found = 0;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return 0;

    PROCESSENTRY32W entry;
    entry.dwSize = sizeof(entry);

    if (Process32FirstW(snapshot, &entry)) {
        do {
            if (_wcsicmp(entry.szExeFile, ROBLOX_EXE) == 0 && found < max)
                pids[found++] = entry.th32ProcessID;
        } while (Process32NextW(snapshot, &entry));
    }

    CloseHandle(snapshot);
    return found;
}

int WINAPI WinMain(HINSTANCE instance, HINSTANCE previous, LPSTR args, int show_cmd)
{
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    query_system = (QuerySystemFn)GetProcAddress(ntdll, "NtQuerySystemInformation");
    query_object = (QueryObjectFn)GetProcAddress(ntdll, "NtQueryObject");
    if (query_system == NULL || query_object == NULL) {
        show(L"Could not load the ntdll functions.");
        return 1;
    }

    DWORD pids[MAX_ROBLOX_PROCESSES];
    int count = find_roblox(pids, MAX_ROBLOX_PROCESSES);
    if (count == 0) {
        show(L"Roblox is not running.");
        return 0;
    }

    Table *table = get_handles();
    if (table == NULL) {
        show(L"Could not read the system handle list.");
        return 1;
    }

    int total = 0;
    for (int i = 0; i < count; i++)
        total += close_singleton(pids[i], table);
    free(table);

    if (total > 0) {
        wchar_t text[200];
        swprintf(text, 200, L"Closed the singleton event in %d Roblox process(es).\nYou can open another Roblox now.", total);
        show(text);
    } else {
        show(L"Roblox is running but the singleton event wasn't found. It may already be closed.");
    }
    return 0;
}
