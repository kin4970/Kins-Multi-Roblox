// https://github.com/kin4970/Kins-Multi-Roblox
// 12/3/2026 v1.0

#include <windows.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

typedef struct {
    USHORT length;
    USHORT max_length;
    PWSTR text;
} UString;

// layout of SYSTEM_HANDLE_TABLE_ENTRY_INFO_EX (64-bit, so build this as 64-bit)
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

static int get_name(HANDLE h, ULONG kind, wchar_t *out, size_t max)
{
    union {
        UString str;
        BYTE raw[2048];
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

static Table *read_handles(void)
{
    ULONG size = 4 * 1024 * 1024;

    for (int tries = 0; tries < 12; tries++) {
        ULONG needed = 0;
        void *data = malloc(size);
        if (data == NULL)
            return NULL;

        // 0x40 = SystemExtendedHandleInformation
        LONG status = query_system(0x40, data, size, &needed);
        // STATUS_INFO_LENGTH_MISMATCH: the buffer was too small, try again with a bigger one
        if (status == (LONG)0xC0000004L) {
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

static int close_event(DWORD pid, Table *table)
{
    HANDLE process = OpenProcess(PROCESS_DUP_HANDLE, FALSE, pid);
    if (process == NULL)
        return 0;

    HANDLE self = GetCurrentProcess();
    // cache per object type: 0 = not checked yet, 1 = Event, 2 = something else
    unsigned char types[65536] = {0};
    int closed = 0;

    for (ULONG_PTR i = 0; i < table->count; i++) {
        Entry *e = &table->entries[i];
        if (e->pid != pid)
            continue;

        HANDLE copy = NULL;
        if (!DuplicateHandle(process, (HANDLE)e->handle, self, &copy, 0, FALSE, DUPLICATE_SAME_ACCESS))
            continue;

        wchar_t name[1024];

        // kind 2 = type name, kind 1 = object name
        if (types[e->type] == 0) {
            int is_event = get_name(copy, 2, name, 1024) && wcscmp(name, L"Event") == 0;
            types[e->type] = is_event ? 1 : 2;
        }

        if (types[e->type] == 1 && get_name(copy, 1, name, 1024) && wcsstr(name, L"ROBLOX_singletonEvent")) {
            // DUPLICATE_CLOSE_SOURCE closes the handle inside the Roblox process itself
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
            if (_wcsicmp(entry.szExeFile, L"RobloxPlayerBeta.exe") == 0 && found < max)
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

    DWORD pids[256];
    int count = find_roblox(pids, 256);
    if (count == 0) {
        show(L"Roblox is not running.");
        return 0;
    }

    Table *table = read_handles();
    if (table == NULL) {
        show(L"Could not read the system handle list.");
        return 1;
    }

    int total = 0;
    for (int i = 0; i < count; i++)
        total += close_event(pids[i], table);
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
