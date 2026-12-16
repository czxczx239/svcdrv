/*
 * svcdrv - a service and driver browser.
 *
 * Lists the services and drivers registered with the Service Control
 * Manager and shows the state, start type and binary path of each one.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wout.h"

typedef enum {
    KIND_ALL,
    KIND_SERVICE,   /* win32 own-process / share-process services */
    KIND_DRIVER     /* kernel and file system drivers */
} Kind;

static void usage(void) {
    fprintf(stderr,
        "svcdrv - Windows service and driver browser\n\n"
        "Usage:\n"
        "  svcdrv list [all|services|drivers]\n"
        "      list the registered services or drivers\n\n"
        "  svcdrv info <name>\n"
        "      show the full record of one service or driver\n\n"
        "Options:\n"
        "  --help   show this help\n");
}

static const wchar_t *type_name(DWORD t) {
    switch (t) {
    case SERVICE_KERNEL_DRIVER:            return L"kernel driver";
    case SERVICE_FILE_SYSTEM_DRIVER:       return L"file system driver";
    case SERVICE_WIN32_OWN_PROCESS:        return L"own process";
    case SERVICE_WIN32_SHARE_PROCESS:      return L"share process";
    default:                               return L"other";
    }
}

static const wchar_t *state_name(DWORD s) {
    switch (s) {
    case SERVICE_STOPPED:          return L"stopped";
    case SERVICE_START_PENDING:    return L"start pending";
    case SERVICE_STOP_PENDING:     return L"stop pending";
    case SERVICE_RUNNING:          return L"running";
    case SERVICE_CONTINUE_PENDING: return L"continue pending";
    case SERVICE_PAUSE_PENDING:    return L"pause pending";
    case SERVICE_PAUSED:           return L"paused";
    default:                       return L"unknown";
    }
}

static const wchar_t *start_name(DWORD s) {
    switch (s) {
    case SERVICE_BOOT_START:               return L"boot";
    case SERVICE_SYSTEM_START:             return L"system";
    case SERVICE_AUTO_START:               return L"auto";
    case SERVICE_DEMAND_START:             return L"manual";
    case SERVICE_DISABLED:                 return L"disabled";
    default:                               return L"unknown";
    }
}

/* Reads the "Start" value from the service's registry key (start type). */
static int read_start_type(const wchar_t *name, DWORD *out) {
    HKEY svc = NULL;
    wchar_t key_path[512];
    swprintf_s(key_path, 512, L"SYSTEM\\CurrentControlSet\\Services\\%s", name);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, key_path, 0, KEY_READ, &svc) != ERROR_SUCCESS)
        return 0;
    DWORD type = 0, len = sizeof(*out);
    LONG rc = RegQueryValueExW(svc, L"Start", NULL, &type, (LPBYTE)out, &len);
    RegCloseKey(svc);
    return rc == ERROR_SUCCESS;
}

/* Reads the "Description" value from the service's registry key. */
static int read_description(const wchar_t *name, wchar_t *out, size_t n) {
    HKEY svc = NULL;
    wchar_t key_path[512];
    swprintf_s(key_path, 512, L"SYSTEM\\CurrentControlSet\\Services\\%s", name);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, key_path, 0, KEY_READ, &svc) != ERROR_SUCCESS)
        return 0;
    DWORD type = 0, len = (DWORD)(n * sizeof(wchar_t));
    LONG rc = RegQueryValueExW(svc, L"Description", NULL, &type, (LPBYTE)out, &len);
    RegCloseKey(svc);
    if (rc != ERROR_SUCCESS) { out[0] = L'\0'; return 0; }
    return 1;
}

/* Reads the ImagePath / ServiceDll value from the service's own key. */
static int read_registry_path(const wchar_t *name, wchar_t *out, size_t out_n) {
    HKEY svc = NULL;
    wchar_t key_path[512];
    swprintf_s(key_path, 512, L"SYSTEM\\CurrentControlSet\\Services\\%s", name);

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, key_path, 0, KEY_READ, &svc) != ERROR_SUCCESS)
        return 0;

    DWORD type = 0, len = (DWORD)(out_n * sizeof(wchar_t));
    LONG rc = RegQueryValueExW(svc, L"ImagePath", NULL, &type,
                               (LPBYTE)out, &len);
    RegCloseKey(svc);
    if (rc != ERROR_SUCCESS) {
        out[0] = L'\0';
        return 0;
    }
    if (type != REG_SZ && type != REG_EXPAND_SZ) {
        out[0] = L'\0';
        return 0;
    }
    return 1;
}

static int list(Kind kind) {
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_ENUMERATE_SERVICE);
    if (!scm) {
        wout_printf(L"error: OpenSCManager failed (error %lu)\n", GetLastError());
        return 1;
    }

    DWORD service_type = 0;
    if (kind == KIND_SERVICE) service_type = SERVICE_WIN32_OWN_PROCESS | SERVICE_WIN32_SHARE_PROCESS;
    else if (kind == KIND_DRIVER) service_type = SERVICE_KERNEL_DRIVER | SERVICE_FILE_SYSTEM_DRIVER;

    /*
     * EnumServicesStatusExW is the modern entry point, but on some systems
     * it fails with ERROR_MORE_DATA no matter how large the buffer is, while
     * the older EnumServicesStatusW works fine. Try the Ex form first and
     * fall back to the classic one.
     */
    ENUM_SERVICE_STATUS_PROCESSW *ex = NULL;
    ENUM_SERVICE_STATUSW *old = NULL;
    DWORD count = 0;

    DWORD bytes_needed = 0, returned = 0, resume = 0, need = 0;
    if (EnumServicesStatusExW(scm, SERVICE_WIN32, service_type, SERVICE_STATE_ALL,
                              NULL, 0, &bytes_needed, &returned, &resume, NULL)) {
        /* A zero-sized probe is not expected to succeed; ignore it. */
    }

    if (bytes_needed > 0) {
        BYTE *buf = (BYTE *)malloc(bytes_needed);
        if (buf) {
            resume = 0;
            returned = 0;
            if (EnumServicesStatusExW(scm, SERVICE_WIN32, service_type,
                                      SERVICE_STATE_ALL, buf, bytes_needed,
                                      &bytes_needed, &returned, &resume, NULL)) {
                ex = (ENUM_SERVICE_STATUS_PROCESSW *)buf;
                count = returned;
            } else {
                free(buf);
            }
        }
    }

    if (!ex) {
        /*
         * Classic path. The classic API reports the required buffer size
         * through pcbBytesNeeded, so probe first and then allocate.
         */
        need = 0;
        returned = 0;
        resume = 0;
        EnumServicesStatusW(scm, service_type, SERVICE_STATE_ALL,
                            NULL, 0, &need, &returned, &resume);

        if (need == 0) {
            need = 64 * 1024;
        }
        old = (ENUM_SERVICE_STATUSW *)calloc(1, need);
        if (!old) {
            CloseServiceHandle(scm);
            wout_printf(L"error: out of memory\n");
            return 1;
        }
        resume = 0;
        returned = 0;
        /* The classic API has no InfoLevel parameter, so it takes 8 args. */
        if (!EnumServicesStatusW(scm, service_type, SERVICE_STATE_ALL,
                                 old, need, &need, &returned, &resume)) {
            free(old);
            CloseServiceHandle(scm);
            wout_printf(L"error: EnumServicesStatus failed (error %lu)\n",
                        GetLastError());
            return 1;
        }
        count = returned;
    }

    wout_printf(L"%-42s %-20s %-10s %-8s %s\n",
                L"NAME", L"TYPE", L"STATE", L"START", L"PID");
    wout_printf(L"----------------------------------------------------------------------\n");

    for (DWORD i = 0; i < count; i++) {
        const wchar_t *svc_name;
        DWORD type, state, pid;

        if (ex) {
            const SERVICE_STATUS_PROCESS *ssp = &ex[i].ServiceStatusProcess;
            svc_name = ex[i].lpServiceName;
            type = ssp->dwServiceType;
            state = ssp->dwCurrentState;
            pid = ssp->dwProcessId;
        } else {
            svc_name = old[i].lpServiceName;
            type = old[i].ServiceStatus.dwServiceType;
            state = old[i].ServiceStatus.dwCurrentState;
            pid = 0;
        }
        if (!svc_name) continue;

        wchar_t path[512];
        if (!read_registry_path(svc_name, path, 512)) path[0] = L'\0';

        DWORD start_type = 0;
        if (!read_start_type(svc_name, &start_type)) start_type = 0xFFFFFFFF;

        wout_printf(L"%-42s %-20s %-10s %-8s %lu\n",
                    svc_name,
                    type_name(type),
                    state_name(state),
                    (start_type == 0xFFFFFFFF) ? L"?" : start_name(start_type),
                    pid);
        if (path[0]) {
            wout_printf(L"    %s\n", path);
        }
    }

    wout_printf(L"\n%lu entries\n", count);
    free(ex);
    free(old);
    CloseServiceHandle(scm);
    return 0;
}

static int info(const wchar_t *name) {
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (!scm) {
        wout_printf(L"error: OpenSCManager failed (error %lu)\n", GetLastError());
        return 1;
    }
    SC_HANDLE svc = OpenServiceW(scm, name, SC_MANAGER_CONNECT | SERVICE_QUERY_STATUS);
    if (!svc) {
        wout_printf(L"error: cannot open service '%s' (error %lu)\n",
                    name, GetLastError());
        CloseServiceHandle(scm);
        return 1;
    }

    SERVICE_STATUS_PROCESS st;
    DWORD need = 0;
    if (!QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, (LPBYTE)&st,
                              sizeof(st), &need)) {
        wout_printf(L"error: QueryServiceStatusEx failed (error %lu)\n",
                    GetLastError());
        CloseServiceHandle(svc);
        CloseServiceHandle(scm);
        return 1;
    }

    DWORD config = 0;
    QueryServiceConfigW(svc, NULL, 0, &config);
    if (config) {
        BYTE *cb = (BYTE *)malloc(config);
        if (cb) {
            QUERY_SERVICE_CONFIGW *qsc = (QUERY_SERVICE_CONFIGW *)cb;
            if (QueryServiceConfigW(svc, qsc, config, &need)) {
                wchar_t desc[1024];
                if (!read_description(name, desc, 1024)) wcscpy_s(desc, 1024, L"(none)");
                wout_printf(L"display name    : %s\n", qsc->lpDisplayName);
                wout_printf(L"description     : %s\n", desc);
                wout_printf(L"binary path     : %s\n", qsc->lpBinaryPathName);
                wout_printf(L"load order group: %s\n",
                            qsc->lpLoadOrderGroup ? qsc->lpLoadOrderGroup : L"(none)");
                wout_printf(L"dependencies    : %s\n",
                            qsc->lpDependencies ? qsc->lpDependencies : L"(none)");
                wout_printf(L"start type      : %s\n", start_name(qsc->dwStartType));
                wout_printf(L"account         : %s\n",
                            qsc->lpServiceStartName ? qsc->lpServiceStartName : L"(none)");
                wout_printf(L"tag id          : 0x%08lX\n", qsc->dwTagId);
            }
            free(cb);
        }
    }

    wout_printf(L"current state   : %s\n", state_name(st.dwCurrentState));
    wout_printf(L"process id      : %lu\n", st.dwProcessId);
    wout_printf(L"exit code       : %lu\n", st.dwWin32ExitCode);
    wout_printf(L"service exit    : %lu\n", st.dwServiceSpecificExitCode);
    wout_printf(L"checkpoint      : %lu\n", st.dwCheckPoint);
    wout_printf(L"wait hint       : %lu ms\n", st.dwWaitHint);

    wchar_t path[512];
    if (read_registry_path(name, path, 512) && path[0]) {
        wout_printf(L"registry path   : %s\n", path);
    }

    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return 0;
}

int wmain(int argc, wchar_t **argv) {
    wout_init();

    if (argc < 2 || wcscmp(argv[1], L"--help") == 0) {
        usage();
        return (argc < 2) ? 1 : 0;
    }

    if (wcscmp(argv[1], L"list") == 0) {
        Kind kind = KIND_ALL;
        if (argc > 2) {
            if (_wcsicmp(argv[2], L"services") == 0) kind = KIND_SERVICE;
            else if (_wcsicmp(argv[2], L"drivers") == 0) kind = KIND_DRIVER;
            else if (_wcsicmp(argv[2], L"all") != 0) {
                wout_printf(L"error: unknown filter '%s'\n", argv[2]);
                return 1;
            }
        }
        return list(kind);
    }

    if (wcscmp(argv[1], L"info") == 0) {
        if (argc < 3) { usage(); return 1; }
        return info(argv[2]);
    }

    wout_printf(L"error: unknown command '%s'\n", argv[1]);
    usage();
    return 1;
}
