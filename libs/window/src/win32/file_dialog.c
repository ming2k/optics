/* win32/file_dialog.c — file picker via the Windows common item dialogs.
 *
 * IFileOpenDialog / IFileSaveDialog driven through the C COM
 * vtables (->lpVtbl->), matching the blocking contract of file_dialog.h:
 * Show() runs the modal loop and returns when the user confirms or cancels.
 * Results are converted to file:// URIs (UTF-16 -> UTF-8, backslashes to
 * forward slashes, percent-encoding) — the same shape the portal backend
 * returns on Linux.
 *
 * The dialogs are owned by the active window when one exists
 * (optics_window_win32__dialog_owner, provided by win32/state.c) so they stay modal to
 * the app; without a running app they are top-level.
 *
 * NOT YET VERIFIED ON A REAL WINDOWS MACHINE (zig compile-check only). The
 * URI encoding/decoding round-trip with non-ASCII paths and the multi-select
 * IShellItemArray walk are the parts most worth an on-hardware pass.
 */

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

/* meson supplies -DOPTICS_WINDOW_BUILDING=1; define it here for standalone compilation. */
#ifndef OPTICS_WINDOW_BUILDING
#define OPTICS_WINDOW_BUILDING 1
#endif

#include <windows.h>

#include <objbase.h>
#include <shobjidl.h>

#include "picker.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Provided by win32/state.c: the active app window, or NULL when no app runs. */
HWND optics_window_win32__dialog_owner(void);

/* ------------------------------------------------------------------ */
/*  String / URI helpers                                              */
/* ------------------------------------------------------------------ */

/* UTF-8 -> freshly allocated NUL-terminated WCHAR (NULL on failure). */
static WCHAR *wide_from_utf8(const char *utf8) {
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, nullptr, 0);
    if (n <= 0)
        return nullptr;
    WCHAR *w = malloc((size_t)n * sizeof *w);
    if (!w)
        return nullptr;
    MultiByteToWideChar(CP_UTF8, 0, utf8, -1, w, n);
    return w;
}

/* WCHAR -> freshly allocated NUL-terminated UTF-8 (NULL on failure). */
static char *utf8_from_wide(const WCHAR *w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 0)
        return nullptr;
    char *u8 = malloc((size_t)n);
    if (!u8)
        return nullptr;
    WideCharToMultiByte(CP_UTF8, 0, w, -1, u8, n, nullptr, nullptr);
    return u8;
}

static bool uri_byte_unreserved(unsigned char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' ||
           c == '.' || c == '_' || c == '~';
}

/* Native path (C:\dir\file.txt) -> freshly allocated file URI
 * (file:///C:/dir/file.txt). Backslashes become forward slashes; everything
 * outside the RFC 3986 unreserved set (plus the structural '/' and the drive
 * ':') is percent-encoded, so spaces and non-ASCII UTF-8 bytes survive the
 * trip. */
static char *path_to_file_uri(const WCHAR *wpath) {
    char *u8 = utf8_from_wide(wpath);
    if (!u8)
        return nullptr;
    size_t len = strlen(u8);
    char *uri = malloc(strlen("file:///") + len * 3 + 1); /* worst case all %XX */
    if (!uri) {
        free(u8);
        return nullptr;
    }
    char *p = uri;
    memcpy(p, "file:///", strlen("file:///"));
    p += strlen("file:///");
    static const char hexdig[] = "0123456789ABCDEF";
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)u8[i];
        if (c == '\\') {
            *p++ = '/';
        } else if (uri_byte_unreserved(c) || c == '/' || c == ':') {
            *p++ = (char)c;
        } else {
            p[0] = '%';
            p[1] = hexdig[c >> 4];
            p[2] = hexdig[c & 0xF];
            p += 3;
        }
    }
    *p = '\0';
    free(u8);
    return uri;
}

/* Reuse the public URI decoder before normalizing Windows drive paths. */
static WCHAR *initial_folder(const char *uri) {
    const size_t cap = strlen(uri) + 1;
    char *path = malloc(cap);
    if (!path)
        return nullptr;
    const optics_window_file_uri_to_path_opts opts = {.uri = uri, .out_path = path, .out_cap = cap};
    if (optics_window_file_uri_to_path(&opts) != 0) {
        free(path);
        return nullptr;
    }
    for (char *p = path; *p; ++p)
        if (*p == '/')
            *p = '\\';
    /* file:///C:/dir has a leading separator before the drive letter. */
    const bool drive = path[0] == '\\' && isalpha((unsigned char)path[1]) && path[2] == ':';
    WCHAR *wide = wide_from_utf8(drive ? path + 1 : path);
    free(path);
    return wide;
}

/* ------------------------------------------------------------------ */
/*  Dialog option plumbing                                             */
/* ------------------------------------------------------------------ */

/* Convert the public filter list into a COMDLG_FILTERSPEC array. The list
 * is terminated by an entry with name == NULL (same convention the portal
 * backend uses). An empty/NULL pattern means "any file" (*.*). */
static HRESULT set_filters(IFileDialog *dlg, const optics_window_file_filter *filters) {
    if (!filters || !filters->name)
        return S_OK; /* no filters: the dialog defaults to *.* */
    UINT count = 0;
    while (filters[count].name)
        count++;

    COMDLG_FILTERSPEC *specs = calloc(count, sizeof *specs);
    if (!specs)
        return E_OUTOFMEMORY;
    HRESULT hr = S_OK;
    for (UINT i = 0; i < count; i++) {
        const char *name = filters[i].name;
        const char *pattern =
            (filters[i].pattern && filters[i].pattern[0]) ? filters[i].pattern : "*.*";
        /* The Win32 spec string accepts the portal's "*.txt;*.md" list as-is. */
        specs[i].pszName = wide_from_utf8(name);
        specs[i].pszSpec = wide_from_utf8(pattern);
        if (!specs[i].pszName || !specs[i].pszSpec) {
            hr = E_OUTOFMEMORY;
            break;
        }
    }
    if (SUCCEEDED(hr))
        hr = dlg->lpVtbl->SetFileTypes(dlg, count, specs);
    for (UINT i = 0; i < count; i++) {
        free((void *)specs[i].pszName);
        free((void *)specs[i].pszSpec);
    }
    free(specs);
    return hr;
}

/* SetTitle + SetDefaultFolder from the public options. Both are optional;
 * an initial URI that doesn't parse or doesn't exist is simply ignored. */
static void apply_common_options(IFileDialog *dlg, const optics_window_file_dialog_opts *opts) {
    if (!opts)
        return;
    if (opts->title) {
        WCHAR *title = wide_from_utf8(opts->title);
        if (title) {
            (void)dlg->lpVtbl->SetTitle(dlg, title);
            free(title);
        }
    }
    if (opts->initial_uri) {
        WCHAR *path = initial_folder(opts->initial_uri);
        if (path) {
            IShellItem *folder = nullptr;
            if (SHCreateItemFromParsingName(path, nullptr, &IID_IShellItem, (void **)&folder) ==
                S_OK) {
                (void)dlg->lpVtbl->SetDefaultFolder(dlg, folder);
                folder->lpVtbl->Release(folder);
            }
            free(path);
        }
    }
}

/* One shell item -> its file-system path string (CoTaskMemFree'd by the
 * caller). FOS_FORCEFILESYSTEM is set on every dialog, so SIGDN_FILESYSPATH
 * is always available. */
static WCHAR *shell_item_path(IShellItem *item) {
    LPWSTR path = nullptr;
    if (item->lpVtbl->GetDisplayName(item, SIGDN_FILESYSPATH, &path) != S_OK || !path)
        return nullptr;
    /* CoTaskMemFree happens in the caller-facing wrapper below. */
    return path;
}

/* ------------------------------------------------------------------ */
/*  Public entry points                                                */
/* ------------------------------------------------------------------ */

static void append_item(picker_selection *selection, IShellItem *item) {
    LPWSTR path = shell_item_path(item);
    char *uri = path ? path_to_file_uri(path) : nullptr;
    picker_append(selection, uri);
    free(uri);
    CoTaskMemFree(path);
}

static int pick_open(const optics_window_file_dialog_opts *opts, bool multiple, bool folder) {
    if (!opts || !opts->out_path || !opts->out_cap)
        return OPTICS_WINDOW_PICK_UNAVAILABLE;
    opts->out_path[0] = '\0';

    /* Every successful CoInitializeEx (S_OK or S_FALSE) pairs with one
     * CoUninitialize; RPC_E_CHANGED_MODE (someone else required MTA) means
     * we must not. */
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (FAILED(hr))
        return OPTICS_WINDOW_PICK_UNAVAILABLE;

    int result = OPTICS_WINDOW_PICK_UNAVAILABLE;
    picker_selection selection = {.opts = opts, .multiple = multiple};
    IFileOpenDialog *dlg = nullptr;
    hr = CoCreateInstance(&CLSID_FileOpenDialog, nullptr, CLSCTX_ALL, &IID_IFileOpenDialog,
                          (void **)&dlg);
    if (FAILED(hr) || !dlg)
        goto done;

    DWORD opts_flags = 0;
    if (dlg->lpVtbl->GetOptions(dlg, &opts_flags) != S_OK)
        goto done;
    opts_flags |= FOS_FORCEFILESYSTEM;
    if (multiple)
        opts_flags |= FOS_ALLOWMULTISELECT;
    if (folder || opts->directory_only)
        opts_flags |= FOS_PICKFOLDERS;
    if (dlg->lpVtbl->SetOptions(dlg, opts_flags) != S_OK)
        goto done;

    apply_common_options((IFileDialog *)dlg, opts);
    if (set_filters((IFileDialog *)dlg, opts->filters) != S_OK)
        goto done;

    hr = dlg->lpVtbl->Show(dlg, optics_window_win32__dialog_owner());
    if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED))
        result = OPTICS_WINDOW_PICK_CANCELLED;
    if (FAILED(hr))
        goto done;

    if (multiple) {
        IShellItemArray *arr = nullptr;
        if (dlg->lpVtbl->GetResults(dlg, &arr) != S_OK || !arr)
            goto done;
        DWORD n = 0;
        (void)arr->lpVtbl->GetCount(arr, &n);
        for (DWORD i = 0; i < n; i++) {
            IShellItem *item = nullptr;
            if (arr->lpVtbl->GetItemAt(arr, i, &item) != S_OK || !item) {
                selection.invalid = true;
                break;
            }
            append_item(&selection, item);
            item->lpVtbl->Release(item);
        }
        arr->lpVtbl->Release(arr);
    } else {
        IShellItem *item = nullptr;
        if (dlg->lpVtbl->GetResult(dlg, &item) == S_OK && item) {
            append_item(&selection, item);
            item->lpVtbl->Release(item);
        }
    }
    result = picker_finish(&selection);

done:
    if (dlg)
        dlg->lpVtbl->Release(dlg);
    CoUninitialize();
    return result;
}

OPTICS_WINDOW_API int optics_window_pick_file(const optics_window_file_dialog_opts *opts) {
    return pick_open(opts, false, false);
}

OPTICS_WINDOW_API int optics_window_pick_folder(const optics_window_file_dialog_opts *opts) {
    return pick_open(opts, false, true);
}

OPTICS_WINDOW_API int optics_window_pick_save_path(const optics_window_file_dialog_opts *opts) {
    if (!opts || !opts->out_path || opts->out_cap == 0)
        return OPTICS_WINDOW_PICK_UNAVAILABLE;
    char *out_path = opts->out_path;
    const char *default_name = opts->default_name;
    out_path[0] = '\0';

    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (FAILED(hr))
        return OPTICS_WINDOW_PICK_UNAVAILABLE;

    int result = OPTICS_WINDOW_PICK_UNAVAILABLE;
    IFileSaveDialog *dlg = nullptr;
    hr = CoCreateInstance(&CLSID_FileSaveDialog, nullptr, CLSCTX_ALL, &IID_IFileSaveDialog,
                          (void **)&dlg);
    if (FAILED(hr) || !dlg)
        goto done;

    DWORD opts_flags = 0;
    if (dlg->lpVtbl->GetOptions(dlg, &opts_flags) != S_OK)
        goto done;
    /* FOS_OVERWRITEPROMPT is the Explorer default and stays on. */
    if (dlg->lpVtbl->SetOptions(dlg, opts_flags | FOS_FORCEFILESYSTEM) != S_OK)
        goto done;

    apply_common_options((IFileDialog *)dlg, opts);
    if (set_filters((IFileDialog *)dlg, opts->filters) != S_OK)
        goto done;
    if (default_name) {
        WCHAR *name = wide_from_utf8(default_name);
        if (name) {
            (void)dlg->lpVtbl->SetFileName(dlg, name);
            free(name);
        }
    }

    hr = dlg->lpVtbl->Show(dlg, optics_window_win32__dialog_owner());
    if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED))
        result = OPTICS_WINDOW_PICK_CANCELLED;
    if (FAILED(hr))
        goto done;

    IShellItem *item = nullptr;
    if (dlg->lpVtbl->GetResult(dlg, &item) == S_OK && item) {
        picker_selection selection = {.opts = opts};
        append_item(&selection, item);
        result = picker_finish(&selection);
        item->lpVtbl->Release(item);
    }

done:
    if (dlg)
        dlg->lpVtbl->Release(dlg);
    CoUninitialize();
    return result;
}

OPTICS_WINDOW_API int optics_window_pick_files(const optics_window_file_dialog_opts *opts) {
    return pick_open(opts, true, false);
}
