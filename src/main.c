/*
 * FileTimeTool — 文件时间批量修改工具（Windows GUI，Win32 API / C）
 *
 * 功能：
 *   - 添加文件 / 文件夹（可递归）/ 拖放文件到窗口
 *   - 把创建时间、修改时间、访问时间设置为指定的本地日期时间
 *   - 或在每个文件原有时间的基础上整体加/减偏移量（天/时/分/秒，可填负数）
 *   - 只修改勾选的时间项，未勾选的保持不变
 *
 * 用 llvm-mingw 从 Linux 交叉编译，见 Makefile。
 */

#define WIN32_LEAN_AND_MEAN
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define _WIN32_WINNT 0x0A00
#define WINVER 0x0A00

#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shlobj.h>
#include <shellapi.h>
#include <objbase.h>
#include <uxtheme.h>

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>

#include "resource.h"

#define APP_TITLE L"文件时间批量修改工具v1.0"
#define APP_DEV L"开发者:道九杂货铺"
#define MAX_FILE_PATH 4096
#define NELEMS(a) (sizeof(a) / sizeof((a)[0]))

#ifndef FW_SEMIBOLD
#define FW_SEMIBOLD 600
#endif
#ifndef ODS_NOFOCUSRECT
#define ODS_NOFOCUSRECT 0x0100
#endif

/* 界面配色（浅色主题） */
#define COL_PRIMARY      RGB(37, 99, 235)
#define COL_PRIMARY_HOT  RGB(29, 78, 216)
#define COL_PRIMARY_DOWN RGB(30, 64, 175)
#define COL_PRIMARY_DIS  RGB(165, 180, 252)
#define COL_SEC          RGB(255, 255, 255)
#define COL_SEC_HOT      RGB(243, 244, 246)
#define COL_SEC_DOWN     RGB(229, 231, 235)
#define COL_SEC_DIS      RGB(249, 250, 251)
#define COL_TEXT         RGB(52, 64, 84)
#define COL_TEXT_DIS     RGB(156, 163, 175)
#define COL_BORDER       RGB(208, 213, 221)
#define COL_BORDER_DIS   RGB(229, 231, 235)
#define COL_LABEL        RGB(71, 84, 103)
#define COL_STATUS       RGB(102, 112, 133)

/* ------------------------------------------------------------------ */
/* 全局状态                                                            */
/* ------------------------------------------------------------------ */

typedef struct {
    HWND hwnd;
    HWND list;
    HWND status;
    HWND lblDev;
    HWND btnApply;
    HWND btnAddFiles;
    HWND btnAddFolder;
    HWND chkRecurse;
    HWND btnRemove;
    HWND btnClear;
    HWND grpTime;
    HWND radioAbs;
    HWND radioOffset;
    HWND dtpDate;
    HWND dtpTime;
    HWND btnNow;
    HWND edits[4];        /* 天 时 分 秒 */
    HWND unitLabels[4];   /* 天 时 分 秒 的单位标签 */
    HWND lblHint;
    HWND lblFields;
    HWND chkC;
    HWND chkM;
    HWND chkA;
    HFONT font;
    HFONT fontBold;
    HBRUSH brSec, brSecHot, brSecDown, brSecDis;
    HBRUSH brPrimary, brPrimaryHot, brPrimaryDown, brPrimaryDis;
    HBRUSH brCard;          /* 分组框内部使用的白底 */
    HPEN penSecBorder, penSecBorderDis;
    HIMAGELIST rowImages;
    int hoverId;
    UINT dpi;
    wchar_t **paths;      /* 与 ListView 行一一对应 */
    size_t count;
    size_t cap;
} AppState;

static AppState g = {0};
static HINSTANCE g_inst = NULL;

/* ------------------------------------------------------------------ */
/* 小工具                                                              */
/* ------------------------------------------------------------------ */

static int SX(int v)
{
    return MulDiv(v, (int)g.dpi, 96);
}

/* 总是以 NUL 结尾的格式化（_vsnwprintf 截断时不保证结尾） */
static int FormatBuf(wchar_t *buf, size_t c, const wchar_t *fmt, ...)
{
    if (c == 0)
        return -1;
    va_list ap;
    va_start(ap, fmt);
    int n = _vsnwprintf(buf, c - 1, fmt, ap);
    va_end(ap);
    buf[c - 1] = 0;
    return n;
}

static void SetStatus(const wchar_t *fmt, ...)
{
    if (!g.status)
        return;
    wchar_t buf[1024];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf(buf, NELEMS(buf) - 1, fmt, ap);
    va_end(ap);
    buf[NELEMS(buf) - 1] = 0;
    SetWindowTextW(g.status, buf);
}

static void WinErrorText(DWORD code, wchar_t *buf, size_t c)
{
    buf[0] = 0;
    DWORD n = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                             NULL, code, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
                             buf, (DWORD)c, NULL);
    if (n == 0) {
        FormatBuf(buf, c, L"Windows 错误码 %lu", (unsigned long)code);
        return;
    }
    while (n > 0 && (buf[n - 1] == L'\r' || buf[n - 1] == L'\n' ||
                     buf[n - 1] == L'.' || buf[n - 1] == L' ')) {
        buf[--n] = 0;
    }
}

static void MsgBox(UINT icon, const wchar_t *text)
{
    MessageBoxW(g.hwnd, text, APP_TITLE, MB_OK | icon);
}

/* ------------------------------------------------------------------ */
/* 时间辅助                                                            */
/* ------------------------------------------------------------------ */

/* FILETIME（UTC）→ 本地时间字符串 */
static void FormatFileTimeLocal(const FILETIME *ft, wchar_t *buf, size_t c)
{
    FILETIME local;
    SYSTEMTIME st;
    if (FileTimeToLocalFileTime(ft, &local) && FileTimeToSystemTime(&local, &st)) {
        FormatBuf(buf, c, L"%04u-%02u-%02u %02u:%02u:%02u",
                  (unsigned)st.wYear, (unsigned)st.wMonth, (unsigned)st.wDay,
                  (unsigned)st.wHour, (unsigned)st.wMinute, (unsigned)st.wSecond);
    } else {
        FormatBuf(buf, c, L"—");
    }
}

static void FormatFileSize(ULONGLONG size, wchar_t *buf, size_t c)
{
    if (size < 1024ULL) {
        FormatBuf(buf, c, L"%llu B", size);
    } else if (size < 1024ULL * 1024ULL) {
        FormatBuf(buf, c, L"%.1f KB", (double)size / 1024.0);
    } else if (size < 1024ULL * 1024ULL * 1024ULL) {
        FormatBuf(buf, c, L"%.1f MB", (double)size / (1024.0 * 1024.0));
    } else {
        FormatBuf(buf, c, L"%.1f GB", (double)size / (1024.0 * 1024.0 * 1024.0));
    }
}

/* FILETIME 加减 ticks（100ns），结果越界返回 FALSE */
static BOOL FileTimeAddTicks(const FILETIME *in, LONGLONG ticks, FILETIME *out)
{
    ULARGE_INTEGER u;
    u.LowPart = in->dwLowDateTime;
    u.HighPart = in->dwHighDateTime;
    if (ticks >= 0) {
        unsigned long long t = (unsigned long long)ticks;
        if (u.QuadPart > ~0ULL - t)
            return FALSE;
        u.QuadPart += t;
    } else {
        unsigned long long t = (unsigned long long)(-ticks);
        if (u.QuadPart < t)
            return FALSE;
        u.QuadPart -= t;
    }
    out->dwLowDateTime = u.LowPart;
    out->dwHighDateTime = u.HighPart;
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* 列表管理                                                            */
/* ------------------------------------------------------------------ */

static void SetListSubItem(int item, int sub, const wchar_t *text)
{
    ListView_SetItemText(g.list, item, sub, (LPWSTR)text);
}

static void RefreshRow(size_t i)
{
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (i >= g.count || !GetFileAttributesExW(g.paths[i], GetFileExInfoStandard, &fad))
        return;
    wchar_t t1[40], t2[40], t3[40], sz[40];
    FormatFileTimeLocal(&fad.ftCreationTime, t1, NELEMS(t1));
    FormatFileTimeLocal(&fad.ftLastWriteTime, t2, NELEMS(t2));
    FormatFileTimeLocal(&fad.ftLastAccessTime, t3, NELEMS(t3));
    ULARGE_INTEGER us;
    us.LowPart = fad.nFileSizeLow;
    us.HighPart = fad.nFileSizeHigh;
    FormatFileSize(us.QuadPart, sz, NELEMS(sz));
    SetListSubItem((int)i, 1, t1);
    SetListSubItem((int)i, 2, t2);
    SetListSubItem((int)i, 3, t3);
    SetListSubItem((int)i, 4, sz);
}

static BOOL PathInList(const wchar_t *path)
{
    for (size_t i = 0; i < g.count; i++) {
        if (_wcsicmp(g.paths[i], path) == 0)
            return TRUE;
    }
    return FALSE;
}

static BOOL EnsurePathCapacity(void)
{
    if (g.count < g.cap)
        return TRUE;
    size_t ncap = g.cap ? g.cap * 2 : 256;
    wchar_t **np = (wchar_t **)realloc(g.paths, ncap * sizeof(*np));
    if (!np)
        return FALSE;
    g.paths = np;
    g.cap = ncap;
    return TRUE;
}

/* 添加一个文件：有效、不重复、不是目录才加入。返回是否新增。 */
static BOOL AddPath(const wchar_t *path)
{
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (!path || !*path)
        return FALSE;
    if (!GetFileAttributesExW(path, GetFileExInfoStandard, &fad))
        return FALSE;
    if (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        return FALSE;
    if (PathInList(path))
        return FALSE;
    if (!EnsurePathCapacity())
        return FALSE;

    size_t len = wcslen(path) + 1;
    wchar_t *copy = (wchar_t *)malloc(len * sizeof(wchar_t));
    if (!copy)
        return FALSE;
    memcpy(copy, path, len * sizeof(wchar_t));

    int item = (int)g.count;
    LVITEMW it;
    memset(&it, 0, sizeof(it));
    it.mask = LVIF_TEXT;
    it.iItem = item;
    it.pszText = copy;
    if (ListView_InsertItem(g.list, &it) == -1) {
        free(copy);
        return FALSE;
    }
    g.paths[g.count] = copy;
    g.count++;

    wchar_t t1[40], t2[40], t3[40], sz[40];
    FormatFileTimeLocal(&fad.ftCreationTime, t1, NELEMS(t1));
    FormatFileTimeLocal(&fad.ftLastWriteTime, t2, NELEMS(t2));
    FormatFileTimeLocal(&fad.ftLastAccessTime, t3, NELEMS(t3));
    ULARGE_INTEGER us;
    us.LowPart = fad.nFileSizeLow;
    us.HighPart = fad.nFileSizeHigh;
    FormatFileSize(us.QuadPart, sz, NELEMS(sz));
    SetListSubItem(item, 1, t1);
    SetListSubItem(item, 2, t2);
    SetListSubItem(item, 3, t3);
    SetListSubItem(item, 4, sz);
    return TRUE;
}

static void RemovePathAt(size_t idx)
{
    free(g.paths[idx]);
    memmove(&g.paths[idx], &g.paths[idx + 1], (g.count - idx - 1) * sizeof(wchar_t *));
    g.count--;
}

static void FreeAllPaths(void)
{
    for (size_t i = 0; i < g.count; i++)
        free(g.paths[i]);
    free(g.paths);
    g.paths = NULL;
    g.count = 0;
    g.cap = 0;
}

static void OnRemoveSelected(void)
{
    int n = ListView_GetItemCount(g.list);
    int removed = 0;
    for (int i = n - 1; i >= 0; i--) {
        if (ListView_GetItemState(g.list, i, LVIS_SELECTED) & LVIS_SELECTED) {
            ListView_DeleteItem(g.list, i);
            RemovePathAt((size_t)i);
            removed++;
        }
    }
    if (removed > 0) {
        SetStatus(L"已移除 %d 个文件，当前共 %llu 个",
                  removed, (unsigned long long)g.count);
    }
}

static void OnClearList(void)
{
    ListView_DeleteAllItems(g.list);
    FreeAllPaths();
    SetStatus(L"已清空列表");
}

/* ------------------------------------------------------------------ */
/* 添加文件 / 文件夹 / 拖放                                            */
/* ------------------------------------------------------------------ */

typedef struct {
    unsigned long long added;
} EnumCtx;


static void EnumerateFolder(const wchar_t *dir, BOOL recurse, EnumCtx *ctx, int depth)
{
    if (depth > 64)
        return;
    wchar_t pattern[MAX_FILE_PATH];
    size_t dl = wcslen(dir);
    BOOL dirSep = (dl > 0 && (dir[dl - 1] == L'\\' || dir[dl - 1] == L'/'));
    int n = FormatBuf(pattern, NELEMS(pattern), dirSep ? L"%s*" : L"%s\\*", dir);
    if (n < 0 || (size_t)n >= NELEMS(pattern))
        return;

    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE)
        return;

    do {
        if (fd.cFileName[0] == L'.' &&
            (fd.cFileName[1] == 0 || (fd.cFileName[1] == L'.' && fd.cFileName[2] == 0))) {
            continue;
        }
        /* 跳过符号链接 / 挂载点，避免递归环与意外修改 */
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
            continue;

        wchar_t full[MAX_FILE_PATH];
        int m = FormatBuf(full, NELEMS(full), L"%s", dir);
        if (m < 0 || (size_t)m >= NELEMS(full) - 1)
            continue;
        wchar_t *tail = full + m;
        size_t remain = NELEMS(full) - (size_t)m;
        if (m > 0 && full[m - 1] != L'\\' && full[m - 1] != L'/') {
            if (remain < 2)
                continue;
            *tail++ = L'\\';
            *tail = 0;
        }
        if (wcslen(fd.cFileName) + (size_t)(tail - full) + 1 > NELEMS(full))
            continue;
        wcscpy(tail, fd.cFileName);

        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (recurse)
                EnumerateFolder(full, TRUE, ctx, depth + 1);
        } else {
            if (AddPath(full))
                ctx->added++;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

static void OnAddFolder(void)
{
    BROWSEINFOW bi;
    memset(&bi, 0, sizeof(bi));
    bi.hwndOwner = g.hwnd;
    bi.lpszTitle = L"选择要添加的文件夹";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
    if (!pidl)
        return;

    wchar_t dir[MAX_FILE_PATH];
    dir[0] = 0;
    BOOL ok = SHGetPathFromIDListW(pidl, dir);
    CoTaskMemFree(pidl);
    if (!ok || dir[0] == 0) {
        MsgBox(MB_ICONWARNING, L"无法获取所选文件夹的路径。");
        return;
    }

    BOOL recurse = (IsDlgButtonChecked(g.hwnd, IDC_CHK_RECURSE) == BST_CHECKED);
    size_t before = g.count;
    EnumCtx ctx = {0};
    SendMessageW(g.list, WM_SETREDRAW, FALSE, 0);
    EnumerateFolder(dir, recurse, &ctx, 0);
    SendMessageW(g.list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g.list, NULL, TRUE);

    if (g.count == before) {
        SetStatus(L"未找到可添加的文件：%s", dir);
    } else {
        SetStatus(L"已从文件夹添加 %llu 个文件，当前共 %llu 个",
                  (unsigned long long)(g.count - before), (unsigned long long)g.count);
    }
}

static void OnAddFiles(void)
{
    const DWORD maxChars = 65536;
    wchar_t *buf = (wchar_t *)calloc(maxChars, sizeof(wchar_t));
    if (!buf) {
        MsgBox(MB_ICONERROR, L"内存不足。");
        return;
    }

    OPENFILENAMEW ofn;
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g.hwnd;
    ofn.lpstrFilter = L"所有文件 (*.*)\0*.*\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = maxChars;
    ofn.lpstrTitle = L"选择要修改时间的文件";
    ofn.Flags = OFN_ALLOWMULTISELECT | OFN_EXPLORER | OFN_FILEMUSTEXIST |
                OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;

    if (GetOpenFileNameW(&ofn)) {
        size_t before = g.count;
        SendMessageW(g.list, WM_SETREDRAW, FALSE, 0);

        wchar_t *p = buf;
        size_t len = wcslen(p);
        p += len + 1;
        if (*p == 0) {
            /* 单选：缓冲区就是完整路径 */
            AddPath(buf);
        } else {
            /* 多选：buf 是目录，后面依次是文件名 */
            wchar_t full[MAX_FILE_PATH];
            while (*p) {
                int n = FormatBuf(full, NELEMS(full), L"%s", buf);
                if (n >= 0 && (size_t)n < NELEMS(full) - 1) {
                    size_t used = (size_t)n;
                    BOOL sep = (used > 0 && (full[used - 1] == L'\\' || full[used - 1] == L'/'));
                    if (!sep) {
                        if (used + 1 < NELEMS(full)) {
                            full[used++] = L'\\';
                            full[used] = 0;
                        } else {
                            used = 0;
                        }
                    }
                    if (used > 0 && wcslen(p) + used + 1 <= NELEMS(full)) {
                        wcscpy(full + used, p);
                        AddPath(full);
                    }
                }
                p += wcslen(p) + 1;
            }
        }

        SendMessageW(g.list, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(g.list, NULL, TRUE);
        SetStatus(L"已添加 %llu 个文件，当前共 %llu 个",
                  (unsigned long long)(g.count - before), (unsigned long long)g.count);
    }
    free(buf);
}

static void OnDropFiles(HDROP hDrop)
{
    UINT n = DragQueryFileW(hDrop, 0xFFFFFFFF, NULL, 0);
    BOOL recurse = (IsDlgButtonChecked(g.hwnd, IDC_CHK_RECURSE) == BST_CHECKED);
    size_t before = g.count;

    SendMessageW(g.list, WM_SETREDRAW, FALSE, 0);
    for (UINT i = 0; i < n; i++) {
        UINT len = DragQueryFileW(hDrop, i, NULL, 0);
        if (len == 0)
            continue;
        wchar_t *path = (wchar_t *)malloc(((size_t)len + 1) * sizeof(wchar_t));
        if (!path)
            continue;
        DragQueryFileW(hDrop, i, path, len + 1);
        DWORD attrs = GetFileAttributesW(path);
        if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY)) {
            EnumCtx ctx = {0};
            EnumerateFolder(path, recurse, &ctx, 0);
        } else {
            AddPath(path);
        }
        free(path);
    }
    DragFinish(hDrop);
    SendMessageW(g.list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g.list, NULL, TRUE);

    if (g.count == before)
        SetStatus(L"拖入的项目中没有可添加的文件");
    else
        SetStatus(L"已添加 %llu 个文件，当前共 %llu 个",
                  (unsigned long long)(g.count - before), (unsigned long long)g.count);
}

/* ------------------------------------------------------------------ */
/* 修改时间                                                            */
/* ------------------------------------------------------------------ */

/* 读取有符号整数输入框。空 → 0；非法或越界返回 FALSE。 */
static BOOL ReadIntEdit(HWND edit, LONGLONG lo, LONGLONG hi, LONGLONG *out,
                        const wchar_t *name, wchar_t *err, size_t errc)
{
    wchar_t text[64];
    GetWindowTextW(edit, text, NELEMS(text));
    wchar_t *p = text;
    while (iswspace(*p))
        p++;
    if (*p == 0) {
        *out = 0;
        return TRUE;
    }
    errno = 0;
    wchar_t *end = NULL;
    long long v = wcstoll(p, &end, 10);
    if (end == p) {
        FormatBuf(err, errc, L"“%s”的数值无效，请填写整数（可带负号）。", name);
        return FALSE;
    }
    while (iswspace(*end))
        end++;
    if (*end != 0 || errno == ERANGE) {
        FormatBuf(err, errc, L"“%s”的数值无效，请填写整数（可带负号）。", name);
        return FALSE;
    }
    if (v < lo || v > hi) {
        FormatBuf(err, errc, L"“%s”超出允许范围（%lld ～ %lld）。", name, lo, hi);
        return FALSE;
    }
    *out = v;
    return TRUE;
}

static BOOL GetOffsetTicks(LONGLONG *ticks, wchar_t *err, size_t errc)
{
    LONGLONG d = 0, h = 0, m = 0, s = 0;
    if (!ReadIntEdit(g.edits[0], -3000000, 3000000, &d, L"天", err, errc))
        return FALSE;
    if (!ReadIntEdit(g.edits[1], -1000000, 1000000, &h, L"时", err, errc))
        return FALSE;
    if (!ReadIntEdit(g.edits[2], -1000000, 1000000, &m, L"分", err, errc))
        return FALSE;
    if (!ReadIntEdit(g.edits[3], -1000000, 1000000, &s, L"秒", err, errc))
        return FALSE;
    LONGLONG secs = d * 86400LL + h * 3600LL + m * 60LL + s;
    *ticks = secs * 10000000LL;
    return TRUE;
}

/* 读取“指定时间”的日期 + 时间控件，转成 UTC FILETIME */
static BOOL GetAbsoluteFileTime(FILETIME *utcOut, wchar_t *err, size_t errc)
{
    SYSTEMTIME sd, st;
    if (DateTime_GetSystemtime(g.dtpDate, &sd) != GDT_VALID) {
        FormatBuf(err, errc, L"请选择有效的日期。");
        return FALSE;
    }
    if (DateTime_GetSystemtime(g.dtpTime, &st) != GDT_VALID) {
        FormatBuf(err, errc, L"请选择有效的时间。");
        return FALSE;
    }
    SYSTEMTIME local = sd;
    local.wHour = st.wHour;
    local.wMinute = st.wMinute;
    local.wSecond = st.wSecond;
    local.wMilliseconds = 0;

    FILETIME ftLocal, ftUtc;
    if (!SystemTimeToFileTime(&local, &ftLocal)) {
        FormatBuf(err, errc, L"日期时间无效。");
        return FALSE;
    }
    if (!LocalFileTimeToFileTime(&ftLocal, &ftUtc)) {
        WinErrorText(GetLastError(), err, errc);
        return FALSE;
    }
    *utcOut = ftUtc;
    return TRUE;
}

static BOOL ApplyOneFile(const wchar_t *path, BOOL offsetMode, LONGLONG offsetTicks,
                         const FILETIME *absTime, BOOL doC, BOOL doM, BOOL doA,
                         wchar_t *err, size_t errc)
{
    /* 偏移模式需要先读原时间，所以同时申请 FILE_READ_ATTRIBUTES */
    HANDLE h = CreateFileW(path, FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        WinErrorText(GetLastError(), err, errc);
        return FALSE;
    }

    FILETIME curC, curA, curM, newC, newM, newA;
    const FILETIME *pC = NULL, *pM = NULL, *pA = NULL;
    BOOL ok = TRUE;

    if (offsetMode) {
        if (!GetFileTime(h, &curC, &curA, &curM)) {
            DWORD e = GetLastError();
            CloseHandle(h);
            WinErrorText(e, err, errc);
            return FALSE;
        }
        if (doC) {
            if (!FileTimeAddTicks(&curC, offsetTicks, &newC)) {
                FormatBuf(err, errc, L"新的创建时间超出可表示范围。");
                ok = FALSE;
            } else {
                pC = &newC;
            }
        }
        if (ok && doM) {
            if (!FileTimeAddTicks(&curM, offsetTicks, &newM)) {
                FormatBuf(err, errc, L"新的修改时间超出可表示范围。");
                ok = FALSE;
            } else {
                pM = &newM;
            }
        }
        if (ok && doA) {
            if (!FileTimeAddTicks(&curA, offsetTicks, &newA)) {
                FormatBuf(err, errc, L"新的访问时间超出可表示范围。");
                ok = FALSE;
            } else {
                pA = &newA;
            }
        }
    } else {
        if (doC)
            pC = absTime;
        if (doM)
            pM = absTime;
        if (doA)
            pA = absTime;
    }

    if (ok) {
        if (!SetFileTime(h, pC, pA, pM)) {
            WinErrorText(GetLastError(), err, errc);
            ok = FALSE;
        }
    }
    CloseHandle(h);
    return ok;
}

static void OnApply(void)
{
    if (g.count == 0) {
        MsgBox(MB_ICONINFORMATION, L"请先添加要修改的文件。");
        return;
    }
    BOOL doC = (IsDlgButtonChecked(g.hwnd, IDC_CHK_CTIME) == BST_CHECKED);
    BOOL doM = (IsDlgButtonChecked(g.hwnd, IDC_CHK_MTIME) == BST_CHECKED);
    BOOL doA = (IsDlgButtonChecked(g.hwnd, IDC_CHK_ATIME) == BST_CHECKED);
    if (!doC && !doM && !doA) {
        MsgBox(MB_ICONWARNING, L"请至少勾选一个要修改的时间项（创建时间 / 修改时间 / 访问时间）。");
        return;
    }

    BOOL offsetMode = (IsDlgButtonChecked(g.hwnd, IDC_RADIO_OFFSET) == BST_CHECKED);
    wchar_t err[512] = L"";
    FILETIME absTime;
    memset(&absTime, 0, sizeof(absTime));
    LONGLONG ticks = 0;

    if (offsetMode) {
        if (!GetOffsetTicks(&ticks, err, NELEMS(err))) {
            MsgBox(MB_ICONWARNING, err);
            return;
        }
        if (ticks == 0) {
            MsgBox(MB_ICONINFORMATION, L"偏移量为 0，没有需要修改的内容。");
            return;
        }
    } else {
        if (!GetAbsoluteFileTime(&absTime, err, NELEMS(err))) {
            MsgBox(MB_ICONWARNING, err);
            return;
        }
    }

    EnableWindow(g.btnApply, FALSE);
    SetCursor(LoadCursorW(NULL, IDC_WAIT));

    unsigned long long okCount = 0, failCount = 0;
    wchar_t firstFailPath[MAX_FILE_PATH] = L"";
    wchar_t firstFailReason[512] = L"";

    for (size_t i = 0; i < g.count; i++) {
        if (ApplyOneFile(g.paths[i], offsetMode, ticks, &absTime, doC, doM, doA,
                         err, NELEMS(err))) {
            okCount++;
            RefreshRow(i);
        } else {
            failCount++;
            if (firstFailPath[0] == 0) {
                wcsncpy(firstFailPath, g.paths[i], NELEMS(firstFailPath) - 1);
                firstFailPath[NELEMS(firstFailPath) - 1] = 0;
                wcsncpy(firstFailReason, err, NELEMS(firstFailReason) - 1);
                firstFailReason[NELEMS(firstFailReason) - 1] = 0;
            }
        }
    }

    SetCursor(LoadCursorW(NULL, IDC_ARROW));
    EnableWindow(g.btnApply, TRUE);

    SetStatus(L"完成：成功 %llu 个，失败 %llu 个", okCount, failCount);

    if (failCount > 0) {
        wchar_t msg[2048];
        FormatBuf(msg, NELEMS(msg),
                  L"有 %llu 个文件修改失败。\n\n第一个失败的文件：\n%s\n\n原因：%s",
                  failCount, firstFailPath, firstFailReason);
        MsgBox(MB_ICONWARNING, msg);
    }
}

/* ------------------------------------------------------------------ */
/* 自绘按钮与配色                                                      */
/* ------------------------------------------------------------------ */

static void InitGdiObjects(void)
{
    g.brSec = CreateSolidBrush(COL_SEC);
    g.brSecHot = CreateSolidBrush(COL_SEC_HOT);
    g.brSecDown = CreateSolidBrush(COL_SEC_DOWN);
    g.brSecDis = CreateSolidBrush(COL_SEC_DIS);
    g.brPrimary = CreateSolidBrush(COL_PRIMARY);
    g.brPrimaryHot = CreateSolidBrush(COL_PRIMARY_HOT);
    g.brPrimaryDown = CreateSolidBrush(COL_PRIMARY_DOWN);
    g.brPrimaryDis = CreateSolidBrush(COL_PRIMARY_DIS);
    g.penSecBorder = CreatePen(PS_SOLID, 1, COL_BORDER);
    g.penSecBorderDis = CreatePen(PS_SOLID, 1, COL_BORDER_DIS);
    g.brCard = CreateSolidBrush(RGB(255, 255, 255));
}

static void FreeGdiObjects(void)
{
    if (g.brSec) DeleteObject(g.brSec);
    if (g.brSecHot) DeleteObject(g.brSecHot);
    if (g.brSecDown) DeleteObject(g.brSecDown);
    if (g.brSecDis) DeleteObject(g.brSecDis);
    if (g.brPrimary) DeleteObject(g.brPrimary);
    if (g.brPrimaryHot) DeleteObject(g.brPrimaryHot);
    if (g.brPrimaryDown) DeleteObject(g.brPrimaryDown);
    if (g.brPrimaryDis) DeleteObject(g.brPrimaryDis);
    if (g.penSecBorder) DeleteObject(g.penSecBorder);
    if (g.penSecBorderDis) DeleteObject(g.penSecBorderDis);
    if (g.brCard) DeleteObject(g.brCard);
    g.brSec = g.brSecHot = g.brSecDown = g.brSecDis = NULL;
    g.brPrimary = g.brPrimaryHot = g.brPrimaryDown = g.brPrimaryDis = NULL;
    g.penSecBorder = g.penSecBorderDis = NULL;
    g.brCard = NULL;
}

static LRESULT CALLBACK ButtonSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                           UINT_PTR uid, DWORD_PTR ref)
{
    (void)ref;
    (void)wParam;
    (void)lParam;
    int id = GetDlgCtrlID(hwnd);
    switch (msg) {
    case WM_MOUSEMOVE:
        if (g.hoverId != id) {
            if (g.hoverId) {
                HWND old = GetDlgItem(g.hwnd, g.hoverId);
                if (old)
                    InvalidateRect(old, NULL, FALSE);
            }
            g.hoverId = id;
            TRACKMOUSEEVENT tme;
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = hwnd;
            tme.dwHoverTime = 0;
            TrackMouseEvent(&tme);
            InvalidateRect(hwnd, NULL, FALSE);
        }
        break;
    case WM_MOUSELEAVE:
        if (g.hoverId == id) {
            g.hoverId = 0;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        break;
    case WM_NCDESTROY:
        if (g.hoverId == id)
            g.hoverId = 0;
        RemoveWindowSubclass(hwnd, ButtonSubclassProc, uid);
        break;
    default:
        break;
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

/* 分组框内部（白底）的控件需要用白色画刷填底，否则会出现灰块 */
static BOOL IsCardCtrl(int id)
{
    switch (id) {
    case IDC_GROUP_TIME:
    case IDC_RADIO_ABSOLUTE:
    case IDC_RADIO_OFFSET:
    case IDC_CHK_CTIME:
    case IDC_CHK_MTIME:
    case IDC_CHK_ATIME:
    case IDC_LBL_FIELDS:
    case IDC_LBL_HINT:
    case 0: /* 天 / 时 / 分 / 秒 的单位标签 */
        return TRUE;
    default:
        return FALSE;
    }
}

static void DrawOwnerButton(const DRAWITEMSTRUCT *dis)
{
    if (!dis || !dis->hwndItem)
        return;
    int id = (int)dis->CtlID;
    RECT rc = dis->rcItem;
    if (rc.right <= rc.left || rc.bottom <= rc.top)
        return;

    BOOL primary = (id == IDC_BTN_APPLY);
    BOOL pressed = (dis->itemState & ODS_SELECTED) != 0;
    BOOL disabled = (dis->itemState & ODS_DISABLED) != 0;
    BOOL focused = (dis->itemState & ODS_FOCUS) != 0;
    BOOL hideFocus = (dis->itemState & ODS_NOFOCUSRECT) != 0;
    BOOL hot = (!disabled && g.hoverId == id);

    HBRUSH fill;
    HPEN pen;
    COLORREF textCol;
    if (primary) {
        fill = disabled ? g.brPrimaryDis : (pressed ? g.brPrimaryDown : (hot ? g.brPrimaryHot : g.brPrimary));
        pen = (HPEN)GetStockObject(NULL_PEN);
        textCol = disabled ? RGB(239, 246, 255) : COL_SEC;
    } else {
        fill = disabled ? g.brSecDis : (pressed ? g.brSecDown : (hot ? g.brSecHot : g.brSec));
        pen = disabled ? g.penSecBorderDis : g.penSecBorder;
        textCol = disabled ? COL_TEXT_DIS : COL_TEXT;
    }

    HDC hdc = dis->hDC;
    BOOL inCard = (id == IDC_BTN_NOW || id == IDC_BTN_APPLY);
    FillRect(hdc, &rc, inCard && g.brCard ? g.brCard : GetSysColorBrush(COLOR_BTNFACE));

    int oldMode = SetBkMode(hdc, TRANSPARENT);
    HBRUSH oldBrush = (HBRUSH)SelectObject(hdc, fill);
    HPEN oldPen = (HPEN)SelectObject(hdc, pen);
    int r = SX(6);
    RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, r * 2, r * 2);
    SelectObject(hdc, oldPen);
    SelectObject(hdc, oldBrush);

    wchar_t text[128];
    GetWindowTextW(dis->hwndItem, text, NELEMS(text));
    RECT tr = rc;
    tr.left += SX(8);
    tr.right -= SX(8);
    if (pressed)
        OffsetRect(&tr, 0, SX(1));
    HFONT useFont = (primary && g.fontBold) ? g.fontBold : g.font;
    HFONT oldFont = (HFONT)SelectObject(hdc, useFont);
    SetTextColor(hdc, textCol);
    /* 注意：这里必须仍处于透明背景模式，否则 DrawText 会给文字填背景块 */
    DrawTextW(hdc, text, -1, &tr,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    SelectObject(hdc, oldFont);
    SetBkMode(hdc, oldMode);

    if (focused && !hideFocus && !disabled) {
        RECT fr = rc;
        InflateRect(&fr, -SX(4), -SX(4));
        DrawFocusRect(hdc, &fr);
    }
}

static void TryRoundCorners(HWND hwnd)
{
    HMODULE hDwm = LoadLibraryW(L"dwmapi.dll");
    if (!hDwm)
        return;
    typedef HRESULT(WINAPI * PfnDwmSetWindowAttribute)(HWND, DWORD, LPCVOID, DWORD);
    PfnDwmSetWindowAttribute fn =
        (PfnDwmSetWindowAttribute)(void *)GetProcAddress(hDwm, "DwmSetWindowAttribute");
    if (fn) {
        int pref = 2; /* DWMWCP_ROUND */
        fn(hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &pref, sizeof(pref));
    }
    FreeLibrary(hDwm);
}

/* ------------------------------------------------------------------ */
/* 界面创建与布局                                                      */
/* ------------------------------------------------------------------ */

static UINT DetectDpi(HWND hwnd)
{
    typedef UINT(WINAPI * PfnGetDpiForWindow)(HWND);
    UINT dpi = 96;
    HMODULE hUser = GetModuleHandleW(L"user32.dll");
    if (hUser) {
        PfnGetDpiForWindow fn =
            (PfnGetDpiForWindow)(void *)GetProcAddress(hUser, "GetDpiForWindow");
        if (fn) {
            UINT d = fn(hwnd);
            if (d >= 48 && d <= 480)
                dpi = d;
        }
    }
    return dpi;
}

static HWND MakeCtrl(const wchar_t *cls, DWORD style, DWORD exStyle, int id,
                     const wchar_t *text)
{
    return CreateWindowExW(exStyle, cls, text, WS_CHILD | WS_VISIBLE | style,
                           0, 0, 10, 10, g.hwnd, (HMENU)(INT_PTR)id, g_inst, NULL);
}

static HWND CreateButtonCtrl(int id, const wchar_t *text)
{
    HWND h = MakeCtrl(L"BUTTON", BS_OWNERDRAW | WS_TABSTOP, 0, id, text);
    if (h)
        SetWindowSubclass(h, ButtonSubclassProc, (UINT_PTR)id, 0);
    return h;
}

static void CreateControls(void)
{
    g.btnAddFiles = CreateButtonCtrl(IDC_BTN_ADD_FILES, L"添加文件...");
    g.btnAddFolder = CreateButtonCtrl(IDC_BTN_ADD_FOLDER, L"添加文件夹...");
    g.chkRecurse = MakeCtrl(L"BUTTON", BS_AUTOCHECKBOX | WS_TABSTOP, 0,
                            IDC_CHK_RECURSE, L"包含子文件夹");
    g.btnRemove = CreateButtonCtrl(IDC_BTN_REMOVE, L"移除选中");
    g.btnClear = CreateButtonCtrl(IDC_BTN_CLEAR, L"清空");

    g.list = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT |
                                 LVS_SHOWSELALWAYS,
                             0, 0, 100, 100, g.hwnd, (HMENU)(INT_PTR)IDC_LIST_FILES,
                             g_inst, NULL);

    g.grpTime = MakeCtrl(L"BUTTON", BS_GROUPBOX, 0, IDC_GROUP_TIME, L"时间设置");

    g.radioAbs = MakeCtrl(L"BUTTON", BS_AUTORADIOBUTTON | WS_GROUP | WS_TABSTOP, 0,
                          IDC_RADIO_ABSOLUTE, L"设置为指定时间：");
    g.dtpDate = CreateWindowExW(0, DATETIMEPICK_CLASSW, L"",
                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | DTS_SHORTDATEFORMAT,
                                0, 0, 100, 24, g.hwnd, (HMENU)(INT_PTR)IDC_DTP_DATE,
                                g_inst, NULL);
    g.dtpTime = CreateWindowExW(0, DATETIMEPICK_CLASSW, L"",
                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | DTS_TIMEFORMAT,
                                0, 0, 100, 24, g.hwnd, (HMENU)(INT_PTR)IDC_DTP_TIME,
                                g_inst, NULL);
    g.btnNow = CreateButtonCtrl(IDC_BTN_NOW, L"现在");

    g.radioOffset = MakeCtrl(L"BUTTON", BS_AUTORADIOBUTTON | WS_TABSTOP, 0,
                             IDC_RADIO_OFFSET, L"在原时间基础上偏移：");

    static const int editIds[4] = {IDC_EDIT_DAYS, IDC_EDIT_HOURS,
                                   IDC_EDIT_MINUTES, IDC_EDIT_SECONDS};
    static const wchar_t *units[4] = {L"天", L"时", L"分", L"秒"};
    for (int i = 0; i < 4; i++) {
        g.edits[i] = MakeCtrl(L"EDIT", ES_AUTOHSCROLL | ES_RIGHT | WS_TABSTOP,
                              WS_EX_CLIENTEDGE, editIds[i], L"0");
        g.unitLabels[i] = MakeCtrl(L"STATIC", SS_LEFT, 0, 0, units[i]);
    }
    g.lblHint = MakeCtrl(L"STATIC", SS_LEFT, 0, 0, L"（可填负数）");

    g.lblFields = MakeCtrl(L"STATIC", SS_LEFT, 0, 0, L"修改哪些时间：");
    g.chkC = MakeCtrl(L"BUTTON", BS_AUTOCHECKBOX | WS_TABSTOP, 0,
                      IDC_CHK_CTIME, L"创建时间");
    g.chkM = MakeCtrl(L"BUTTON", BS_AUTOCHECKBOX | WS_TABSTOP, 0,
                      IDC_CHK_MTIME, L"修改时间");
    g.chkA = MakeCtrl(L"BUTTON", BS_AUTOCHECKBOX | WS_TABSTOP, 0,
                      IDC_CHK_ATIME, L"访问时间");

    g.btnApply = CreateButtonCtrl(IDC_BTN_APPLY, L"应用更改");

    g.status = MakeCtrl(L"STATIC", SS_LEFT, 0, IDC_STATUS, L"就绪");
    g.lblDev = MakeCtrl(L"STATIC", SS_RIGHT, 0, IDC_DEV, APP_DEV);
}

static BOOL CALLBACK SetFontProc(HWND hwnd, LPARAM lParam)
{
    SendMessageW(hwnd, WM_SETFONT, (WPARAM)lParam, TRUE);
    return TRUE;
}

static void InitListView(void)
{
    ListView_SetExtendedListViewStyle(g.list,
                                      LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER |
                                          LVS_EX_LABELTIP);
    SetWindowTheme(g.list, L"Explorer", NULL);

    /* 用一个 1px 宽的图像列表撑高行高，让列表更透气 */
    g.rowImages = ImageList_Create(SX(1), SX(26), ILC_COLOR32, 1, 1);
    if (g.rowImages)
        ListView_SetImageList(g.list, g.rowImages, LVSIL_SMALL);

    static const wchar_t *names[] = {L"文件路径", L"创建时间", L"修改时间",
                                     L"访问时间", L"大小"};
    static const int widths[] = {320, 150, 150, 150, 80};
    for (int i = 0; i < (int)NELEMS(names); i++) {
        LVCOLUMNW col;
        memset(&col, 0, sizeof(col));
        col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
        col.fmt = (i == 4) ? LVCFMT_RIGHT : LVCFMT_LEFT;
        col.cx = SX(widths[i]);
        col.pszText = (LPWSTR)names[i];
        ListView_InsertColumn(g.list, i, &col);
    }

    HWND hdr = ListView_GetHeader(g.list);
    if (hdr)
        SendMessageW(hdr, WM_SETFONT, (WPARAM)g.font, TRUE);
}

static void InitValues(void)
{
    CheckDlgButton(g.hwnd, IDC_CHK_RECURSE, BST_CHECKED);
    CheckDlgButton(g.hwnd, IDC_RADIO_ABSOLUTE, BST_CHECKED);
    CheckDlgButton(g.hwnd, IDC_CHK_CTIME, BST_CHECKED);
    CheckDlgButton(g.hwnd, IDC_CHK_MTIME, BST_CHECKED);
    CheckDlgButton(g.hwnd, IDC_CHK_ATIME, BST_CHECKED);

    SYSTEMTIME now;
    GetLocalTime(&now);
    DateTime_SetSystemtime(g.dtpDate, GDT_VALID, &now);
    DateTime_SetSystemtime(g.dtpTime, GDT_VALID, &now);
}

static void UpdateModeControls(void)
{
    BOOL offset = (IsDlgButtonChecked(g.hwnd, IDC_RADIO_OFFSET) == BST_CHECKED);
    EnableWindow(g.dtpDate, !offset);
    EnableWindow(g.dtpTime, !offset);
    EnableWindow(g.btnNow, !offset);
    for (int i = 0; i < 4; i++)
        EnableWindow(g.edits[i], offset);
}

static void LayoutControls(void)
{
    if (!g.list || !g.status)
        return;

    RECT rc;
    GetClientRect(g.hwnd, &rc);
    int W = rc.right, H = rc.bottom;
    if (W <= 0 || H <= 0)
        return;

    int m = SX(14), gap = SX(8);
    int hBtn = SX(30);
    int y = m;
    int x = m;
    MoveWindow(g.btnAddFiles, x, y, SX(100), hBtn, TRUE);
    x += SX(100) + gap;
    MoveWindow(g.btnAddFolder, x, y, SX(124), hBtn, TRUE);
    x += SX(124) + gap;
    MoveWindow(g.chkRecurse, x, y, SX(124), hBtn, TRUE);
    x += SX(124) + gap;
    MoveWindow(g.btnRemove, x, y, SX(88), hBtn, TRUE);
    x += SX(88) + gap;
    MoveWindow(g.btnClear, x, y, SX(64), hBtn, TRUE);

    int statusH = SX(22);
    int statusY = H - m - statusH;
    int devW = SX(170);
    MoveWindow(g.status, m + SX(2), statusY, W - 2 * m - devW - SX(8), statusH, TRUE);
    MoveWindow(g.lblDev, W - m - devW, statusY, devW, statusH, TRUE);

    int groupH = SX(190);
    int groupY = statusY - SX(10) - groupH;
    MoveWindow(g.grpTime, m, groupY, W - 2 * m, groupH, TRUE);

    int listY = y + hBtn + SX(12);
    int listH = groupY - SX(12) - listY;
    if (listH < SX(60))
        listH = SX(60);
    MoveWindow(g.list, m, listY, W - 2 * m, listH, TRUE);

    int gx = m + SX(16);
    int gy = groupY + SX(30);
    int rowH = SX(28);

    MoveWindow(g.radioAbs, gx, gy + SX(2), SX(150), rowH, TRUE);
    int vx = gx + SX(158);
    MoveWindow(g.dtpDate, vx, gy, SX(108), rowH, TRUE);
    vx += SX(108) + gap;
    MoveWindow(g.dtpTime, vx, gy, SX(92), rowH, TRUE);
    vx += SX(92) + gap;
    MoveWindow(g.btnNow, vx, gy, SX(60), rowH, TRUE);

    int y2 = gy + SX(40);
    MoveWindow(g.radioOffset, gx, y2 + SX(2), SX(150), rowH, TRUE);
    vx = gx + SX(158);
    int edW = SX(52), lblW = SX(18);
    for (int i = 0; i < 4; i++) {
        MoveWindow(g.edits[i], vx, y2, edW, rowH, TRUE);
        vx += edW + SX(4);
        MoveWindow(g.unitLabels[i], vx, y2 + SX(6), lblW, rowH, TRUE);
        vx += lblW + SX(10);
    }
    MoveWindow(g.lblHint, vx + SX(2), y2 + SX(6), SX(150), rowH, TRUE);

    int y3 = y2 + SX(40);
    MoveWindow(g.lblFields, gx, y3 + SX(6), SX(112), rowH, TRUE);
    int fx = gx + SX(118);
    MoveWindow(g.chkC, fx, y3, SX(104), rowH, TRUE);
    fx += SX(104) + gap;
    MoveWindow(g.chkM, fx, y3, SX(104), rowH, TRUE);
    fx += SX(104) + gap;
    MoveWindow(g.chkA, fx, y3, SX(104), rowH, TRUE);

    int applyW = SX(124), applyH = SX(34);
    int applyX = W - m - SX(16) - applyW;
    int applyY = groupY + groupH - SX(14) - applyH;
    MoveWindow(g.btnApply, applyX, applyY, applyW, applyH, TRUE);

    RECT lrc;
    GetClientRect(g.list, &lrc);
    int others = SX(150) * 3 + SX(80) + SX(4);
    int pathW = lrc.right - others;
    if (pathW < SX(160))
        pathW = SX(160);
    ListView_SetColumnWidth(g.list, 0, pathW);
}

static INT_PTR OnInitDialog(HWND hwnd)
{
    g.hwnd = hwnd;
    g.dpi = DetectDpi(hwnd);

    SetWindowTextW(hwnd, APP_TITLE);

    /* 图标 */
    HICON hBig = (HICON)LoadImageW(g_inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON,
                                   SX(32), SX(32), 0);
    HICON hSmall = (HICON)LoadImageW(g_inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON,
                                     SX(16), SX(16), 0);
    if (hBig)
        SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)hBig);
    if (hSmall)
        SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)hSmall);

    /* 字体：微软雅黑 UI 10pt，按 DPI 缩放 */
    int fontH = -MulDiv(10, (int)g.dpi, 72);
    g.font = CreateFontW(fontH, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                         DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                         CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
    g.fontBold = CreateFontW(fontH, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");

    InitGdiObjects();
    CreateControls();
    if (g.font)
        EnumChildWindows(hwnd, SetFontProc, (LPARAM)g.font);
    InitListView();
    InitValues();
    UpdateModeControls();
    DragAcceptFiles(hwnd, TRUE);

    /* 初始窗口大小并居中 */
    int w = SX(980), h = SX(690);
    RECT wa;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int sw = wa.right - wa.left, sh = wa.bottom - wa.top;
    if (sw > 0 && w > sw)
        w = sw;
    if (sh > 0 && h > sh)
        h = sh;
    int wx = (sw - w) / 2, wy = (sh - h) / 2;
    if (wx < wa.left)
        wx = wa.left;
    if (wy < wa.top)
        wy = wa.top;
    SetWindowPos(hwnd, NULL, wx, wy, w, h, SWP_NOZORDER);
    TryRoundCorners(hwnd);
    LayoutControls();

    SetStatus(L"就绪：添加文件或把文件拖到窗口中");

    SetFocus(g.btnAddFiles);
    return FALSE;
}

/* ------------------------------------------------------------------ */
/* 对话框过程                                                          */
/* ------------------------------------------------------------------ */

static void OnNow(void)
{
    SYSTEMTIME st;
    GetLocalTime(&st);
    DateTime_SetSystemtime(g.dtpDate, GDT_VALID, &st);
    DateTime_SetSystemtime(g.dtpTime, GDT_VALID, &st);
}

static INT_PTR CALLBACK DlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_INITDIALOG:
        return OnInitDialog(hwnd);

    case WM_SIZE:
        LayoutControls();
        return TRUE;

    case WM_GETMINMAXINFO: {
        MINMAXINFO *mmi = (MINMAXINFO *)lParam;
        mmi->ptMinTrackSize.x = SX(820);
        mmi->ptMinTrackSize.y = SX(580);
        return 0;
    }

    case WM_COMMAND: {
        int id = LOWORD(wParam);
        int code = HIWORD(wParam);
        if (code == BN_CLICKED) {
            switch (id) {
            case IDC_BTN_ADD_FILES:
                OnAddFiles();
                return TRUE;
            case IDC_BTN_ADD_FOLDER:
                OnAddFolder();
                return TRUE;
            case IDC_BTN_REMOVE:
                OnRemoveSelected();
                return TRUE;
            case IDC_BTN_CLEAR:
                OnClearList();
                return TRUE;
            case IDC_BTN_NOW:
                OnNow();
                return TRUE;
            case IDC_BTN_APPLY:
                OnApply();
                return TRUE;
            case IDC_RADIO_ABSOLUTE:
            case IDC_RADIO_OFFSET:
                UpdateModeControls();
                return TRUE;
            default:
                break;
            }
        }
        if (id == IDCANCEL) {
            EndDialog(hwnd, 0);
            return TRUE;
        }
        return FALSE;
    }

    case WM_NOTIFY: {
        NMHDR *nm = (NMHDR *)lParam;
        if (nm->idFrom == IDC_LIST_FILES && nm->code == LVN_KEYDOWN) {
            NMLVKEYDOWN *kd = (NMLVKEYDOWN *)lParam;
            if (kd->wVKey == VK_DELETE) {
                OnRemoveSelected();
                return TRUE;
            }
        }
        return FALSE;
    }

    case WM_DRAWITEM:
        DrawOwnerButton((const DRAWITEMSTRUCT *)lParam);
        return TRUE;

    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN: {
        HDC hdc = (HDC)wParam;
        HWND ctl = (HWND)lParam;
        int id = GetDlgCtrlID(ctl);
        SetBkMode(hdc, TRANSPARENT);
        if (id == IDC_STATUS || id == IDC_DEV) {
            SetTextColor(hdc, COL_STATUS);
            return (INT_PTR)GetSysColorBrush(COLOR_BTNFACE);
        }
        if (IsCardCtrl(id)) {
            /* 分组框内部是白底，这里的单选/复选/文字都用白刷，跟分组框对齐 */
            if (id == IDC_LBL_FIELDS || id == IDC_LBL_HINT || id == 0)
                SetTextColor(hdc, COL_LABEL);
            else
                SetTextColor(hdc, COL_TEXT);
            return (INT_PTR)g.brCard;
        }
        if (id == IDC_CHK_RECURSE)
            SetTextColor(hdc, COL_TEXT);
        return (INT_PTR)GetSysColorBrush(COLOR_BTNFACE);
    }

    case WM_DROPFILES:
        OnDropFiles((HDROP)wParam);
        return TRUE;

    case WM_CLOSE:
        EndDialog(hwnd, 0);
        return TRUE;

    case WM_DESTROY:
        DragAcceptFiles(hwnd, FALSE);
        return TRUE;

    default:
        return FALSE;
    }
}

/* ------------------------------------------------------------------ */
/* 入口                                                                */
/* ------------------------------------------------------------------ */

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE hPrev, PWSTR lpCmdLine, int nShowCmd)
{
    (void)hPrev;
    (void)lpCmdLine;
    (void)nShowCmd;

    g_inst = hInst;

    INITCOMMONCONTROLSEX icc;
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_LISTVIEW_CLASSES | ICC_DATE_CLASSES | ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&icc);

    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    INT_PTR ret = DialogBoxParamW(hInst, MAKEINTRESOURCEW(IDD_MAIN), NULL, DlgProc, 0);
    if (ret == -1) {
        wchar_t msg[256];
        FormatBuf(msg, NELEMS(msg), L"无法创建主窗口（错误码 %lu）。", (unsigned long)GetLastError());
        MessageBoxW(NULL, msg, APP_TITLE, MB_OK | MB_ICONERROR);
    }

    FreeAllPaths();
    /* 行高用的图像列表由 ListView 在销毁时负责释放，不能在这里再销毁 */
    g.rowImages = NULL;
    if (g.font)
        DeleteObject(g.font);
    if (g.fontBold)
        DeleteObject(g.fontBold);
    FreeGdiObjects();
    if (SUCCEEDED(hr))
        CoUninitialize();

    return (ret == -1) ? 1 : 0;
}
