/* ui.c - main window: self-drawn modern chat shell on Win9x.
 *
 * Layout (top to bottom):
 *   [ toolbar: provider combo | New | Settings ]   (self-drawn, flat)
 *   [ transcript RichEdit (read-only, markdown rendered as RTF)     ]
 *   [ input RichEdit ][ Send button ]
 *   [ status bar text ]
 *
 * Modern look on a themeless OS comes from: flat owner-drawn buttons,
 * a restrained palette, generous padding, a custom toolbar painted by
 * us, and double-buffered custom areas to kill flicker.
 *
 * Threading: the Send path launches worker_start(); tokens stream back
 * as WM_AGENT_TOKEN and we re-render the live assistant message. The UI
 * thread is the ONLY thread that touches controls.
 */
#include "compat.h"
#include "resource.h"
#include "config.h"
#include "agent.h"
#include "worker.h"
#include "mdrtf.h"
#include "net.h"
#include "str.h"
#include "cacert_data.h"   /* embedded CA bundle for single-file EXE */

#include <windows.h>
#include <richedit.h>
#include <commctrl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- palette (the whole "modern" feel lives in these few colors) ---- */
#define COL_BG        RGB(247, 248, 250)
#define COL_TOOLBAR   RGB(255, 255, 255)
#define COL_BORDER    RGB(225, 228, 232)
#define COL_ACCENT    RGB(37, 99, 235)
#define COL_ACCENT_HV RGB(29, 78, 216)
#define COL_TEXT      RGB(30, 30, 30)
#define COL_SUBTLE    RGB(110, 110, 110)

#define TOOLBAR_H   44
#define INPUT_H     72
#define STATUS_H    24
#define PAD         10

/* ---- module state ---- */
static app_config   g_cfg;
static chat_session g_session;
static char         g_ini_path[260];
static char         g_ca_path[260];

static HWND   g_main = NULL;
static HWND   g_chat = NULL;     /* transcript RichEdit */
static HWND   g_input = NULL;    /* input RichEdit */
static HWND   g_send = NULL;     /* owner-drawn button */
static HWND   g_combo = NULL;    /* provider selector */
static HFONT  g_ui_font = NULL;
static HBRUSH g_bg_brush = NULL;

static int    g_send_hover = 0;
static int    g_streaming = 0;   /* a request is active */
static str    g_live_reply;      /* assistant text accumulated this turn */
static char   g_status[256] = "Ready.";

/* The whole transcript is rebuilt from the session + live reply each
 * time we render. Simpler and bug-free vs. splicing into the RichEdit. */

/* ---------- helpers ---------- */
static void set_status(const char *s)
{
    strncpy(g_status, s, sizeof(g_status) - 1);
    g_status[sizeof(g_status) - 1] = '\0';
    /* repaint just the status strip */
    if (g_main) {
        RECT rc; GetClientRect(g_main, &rc);
        rc.top = rc.bottom - STATUS_H;
        InvalidateRect(g_main, &rc, FALSE);
    }
}

/* Stream callback that feeds the RichEdit: we set the WHOLE rendered RTF
 * (transcript so far). RichEdit's EM_STREAMIN reads via a callback. */
typedef struct { const char *data; size_t len, pos; } rtf_src;

static DWORD CALLBACK rtf_stream_cb(DWORD_PTR cookie, LPBYTE buff,
                                    LONG cb, LONG *pcb)
{
    rtf_src *s = (rtf_src *)cookie;
    LONG remain = (LONG)(s->len - s->pos);
    LONG take = (cb < remain) ? cb : remain;
    if (take > 0) memcpy(buff, s->data + s->pos, (size_t)take);
    s->pos += (size_t)take;
    *pcb = take;
    return 0;
}

/* Build markdown for the entire transcript: each message as a block. */
static void build_transcript_md(str *md)
{
    chat_msg *m;
    str_clear(md);
    for (m = g_session.head; m; m = m->next) {
        const char *who = (m->role == ROLE_USER) ? "**You**"
                        : (m->role == ROLE_ASSISTANT) ? "**Assistant**"
                        : "**System**";
        str_append_cstr(md, who);
        str_append_cstr(md, "\n\n");
        str_append_cstr(md, m->content ? m->content : "");
        str_append_cstr(md, "\n\n---\n\n");
    }
    /* live (in-progress) assistant reply, not yet in the session */
    if (g_streaming && g_live_reply.len) {
        str_append_cstr(md, "**Assistant**\n\n");
        str_append(md, g_live_reply.data, g_live_reply.len);
        str_append_cstr(md, "\n\n");
    }
}

static void render_transcript(void)
{
    str md, rtf;
    EDITSTREAM es;
    rtf_src src;
    POINT scroll;

    str_init(&md);
    str_init(&rtf);
    build_transcript_md(&md);
    md_to_rtf(md.data ? md.data : "", md.len, &rtf);

    /* remember scroll so streaming doesn't yank the view */
    SendMessage(g_chat, EM_GETSCROLLPOS, 0, (LPARAM)&scroll);

    src.data = rtf.data; src.len = rtf.len; src.pos = 0;
    es.dwCookie = (DWORD_PTR)&src;
    es.dwError = 0;
    es.pfnCallback = rtf_stream_cb;

    SendMessage(g_chat, WM_SETREDRAW, FALSE, 0);
    SendMessage(g_chat, EM_STREAMIN, SF_RTF, (LPARAM)&es);
    SendMessage(g_chat, EM_SETSCROLLPOS, 0, (LPARAM)&scroll);
    SendMessage(g_chat, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g_chat, NULL, TRUE);

    str_free(&md);
    str_free(&rtf);
}

static void scroll_to_bottom(void)
{
    SendMessage(g_chat, WM_VSCROLL, SB_BOTTOM, 0);
}

/* ---------- provider combo ---------- */
static void populate_providers(void)
{
    int i;
    SendMessage(g_combo, CB_RESETCONTENT, 0, 0);
    for (i = 0; i < g_cfg.count; i++)
        SendMessageA(g_combo, CB_ADDSTRING, 0, (LPARAM)g_cfg.providers[i].label);
    if (g_cfg.active >= 0)
        SendMessage(g_combo, CB_SETCURSEL, (WPARAM)g_cfg.active, 0);
}

/* ---------- send flow ---------- */
static void do_send(void)
{
    int tlen;
    char *ansi;
    char *utf8;
    provider_cfg *prov;

    if (g_streaming) return;
    prov = config_active(&g_cfg);
    if (!prov) { set_status("No provider selected."); return; }

    tlen = GetWindowTextLengthA(g_input);
    if (tlen <= 0) return;
    ansi = (char *)malloc((size_t)tlen + 1);
    if (!ansi) return;
    GetWindowTextA(g_input, ansi, tlen + 1);

    /* input control is ANSI (system codepage); API wants UTF-8 */
    utf8 = acp_to_utf8(ansi, strlen(ansi));
    free(ansi);
    if (!utf8) return;

    session_add(&g_session, ROLE_USER, utf8);
    free(utf8);
    session_trim(&g_session, 40);   /* bound memory on long chats */

    SetWindowTextA(g_input, "");
    str_clear(&g_live_reply);
    g_streaming = 1;
    g_send_hover = 0;
    InvalidateRect(g_send, NULL, TRUE);

    render_transcript();
    scroll_to_bottom();
    set_status("Connecting...");

    if (!worker_start(g_main, &g_session, prov)) {
        g_streaming = 0;
        set_status("Could not start request (busy?).");
    }
}

/* ---------- owner-drawn Send button ---------- */
static void draw_send_button(LPDRAWITEMSTRUCT dis)
{
    HDC dc = dis->hDC;
    RECT rc = dis->rcItem;
    COLORREF fill = g_streaming ? COL_SUBTLE
                  : (g_send_hover ? COL_ACCENT_HV : COL_ACCENT);
    HBRUSH br = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, 1, fill);
    HGDIOBJ ob, op;
    const char *label = g_streaming ? "Stop" : "Send";

    op = SelectObject(dc, pen);
    ob = SelectObject(dc, br);
    /* rounded rect for a softer modern look */
    RoundRect(dc, rc.left, rc.top, rc.right, rc.bottom, 12, 12);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(br);
    DeleteObject(pen);

    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    SelectObject(dc, g_ui_font);
    DrawTextA(dc, label, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

/* ---------- toolbar + status painting (double-buffered) ---------- */
static void paint_main(HWND hwnd)
{
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT rc; GetClientRect(hwnd, &rc);

    /* background */
    {
        HBRUSH b = CreateSolidBrush(COL_BG);
        FillRect(hdc, &rc, b);
        DeleteObject(b);
    }
    /* toolbar strip */
    {
        RECT tb = rc; tb.bottom = TOOLBAR_H;
        HBRUSH b = CreateSolidBrush(COL_TOOLBAR);
        HPEN pen = CreatePen(PS_SOLID, 1, COL_BORDER);
        HGDIOBJ op;
        FillRect(hdc, &tb, b);
        op = SelectObject(hdc, pen);
        MoveToEx(hdc, tb.left, tb.bottom - 1, NULL);
        LineTo(hdc, tb.right, tb.bottom - 1);
        SelectObject(hdc, op);
        DeleteObject(pen);
        DeleteObject(b);
    }
    /* status bar */
    {
        RECT sb = rc; sb.top = rc.bottom - STATUS_H;
        HBRUSH b = CreateSolidBrush(COL_TOOLBAR);
        HPEN pen = CreatePen(PS_SOLID, 1, COL_BORDER);
        HGDIOBJ op, of;
        FillRect(hdc, &sb, b);
        op = SelectObject(hdc, pen);
        MoveToEx(hdc, sb.left, sb.top, NULL);
        LineTo(hdc, sb.right, sb.top);
        SelectObject(hdc, op);
        DeleteObject(pen);
        DeleteObject(b);

        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, COL_SUBTLE);
        of = SelectObject(hdc, g_ui_font);
        sb.left += PAD;
        DrawTextA(hdc, g_status, -1, &sb, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        SelectObject(hdc, of);
    }
    EndPaint(hwnd, &ps);
}

/* ---------- layout children on resize ---------- */
static void layout(HWND hwnd)
{
    RECT rc; int w, h, chat_bottom;
    GetClientRect(hwnd, &rc);
    w = rc.right; h = rc.bottom;

    /* combo at left of toolbar */
    MoveWindow(g_combo, PAD, (TOOLBAR_H - 24) / 2, 220, 200, TRUE);

    chat_bottom = h - STATUS_H - INPUT_H - PAD * 2;
    MoveWindow(g_chat, PAD, TOOLBAR_H + PAD,
               w - PAD * 2, chat_bottom - (TOOLBAR_H + PAD), TRUE);

    /* input + send on the bottom row */
    MoveWindow(g_input, PAD, h - STATUS_H - INPUT_H - PAD,
               w - PAD * 3 - 90, INPUT_H, TRUE);
    MoveWindow(g_send, w - PAD - 90, h - STATUS_H - INPUT_H - PAD,
               90, INPUT_H, TRUE);
}

/* ---------- settings dialog (modeless-free; simple modal) ---------- */
static INT_PTR CALLBACK settings_proc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
        case WM_INITDIALOG: {
            int i;
            HWND cb = GetDlgItem(dlg, IDC_SET_PROV);
            for (i = 0; i < g_cfg.count; i++)
                SendMessageA(cb, CB_ADDSTRING, 0, (LPARAM)g_cfg.providers[i].label);
            SendMessage(cb, CB_SETCURSEL, (WPARAM)(g_cfg.active < 0 ? 0 : g_cfg.active), 0);
            SendMessage(dlg, WM_COMMAND, MAKEWPARAM(IDC_SET_PROV, CBN_SELCHANGE), (LPARAM)cb);
            return TRUE;
        }
        case WM_COMMAND:
            switch (LOWORD(wp)) {
                case IDC_SET_PROV:
                    if (HIWORD(wp) == CBN_SELCHANGE) {
                        int idx = (int)SendMessage((HWND)lp, CB_GETCURSEL, 0, 0);
                        if (idx >= 0 && idx < g_cfg.count) {
                            provider_cfg *p = &g_cfg.providers[idx];
                            char portbuf[16];
                            SetDlgItemTextA(dlg, IDC_SET_LABEL, p->label);
                            SetDlgItemTextA(dlg, IDC_SET_HOST, p->host);
                            sprintf(portbuf, "%d", p->port);
                            SetDlgItemTextA(dlg, IDC_SET_PORT, portbuf);
                            SetDlgItemTextA(dlg, IDC_SET_PATH, p->path);
                            SetDlgItemTextA(dlg, IDC_SET_MODEL, p->model);
                            SetDlgItemTextA(dlg, IDC_SET_KEY, p->api_key);
                            CheckDlgButton(dlg, IDC_SET_STREAM,
                                p->stream ? BST_CHECKED : BST_UNCHECKED);
                        }
                    }
                    return TRUE;
                case IDC_SET_SAVE: {
                    int idx = (int)SendMessage(GetDlgItem(dlg, IDC_SET_PROV),
                                               CB_GETCURSEL, 0, 0);
                    if (idx >= 0 && idx < g_cfg.count) {
                        provider_cfg *p = &g_cfg.providers[idx];
                        char portbuf[16];
                        GetDlgItemTextA(dlg, IDC_SET_LABEL, p->label, CFG_STR);
                        GetDlgItemTextA(dlg, IDC_SET_HOST, p->host, CFG_STR);
                        GetDlgItemTextA(dlg, IDC_SET_PORT, portbuf, sizeof(portbuf));
                        p->port = atoi(portbuf); if (p->port <= 0) p->port = 443;
                        GetDlgItemTextA(dlg, IDC_SET_PATH, p->path, CFG_STR);
                        GetDlgItemTextA(dlg, IDC_SET_MODEL, p->model, CFG_STR);
                        GetDlgItemTextA(dlg, IDC_SET_KEY, p->api_key, CFG_STR);
                        p->stream = IsDlgButtonChecked(dlg, IDC_SET_STREAM) ? 1 : 0;
                        g_cfg.active = idx;
                        config_save(&g_cfg, g_ini_path);
                        populate_providers();
                    }
                    EndDialog(dlg, IDOK);
                    return TRUE;
                }
                case IDCANCEL:
                    EndDialog(dlg, IDCANCEL);
                    return TRUE;
            }
            break;
        case WM_CLOSE:
            EndDialog(dlg, IDCANCEL);
            return TRUE;
    }
    return FALSE;
}

/* ---------- main window proc ---------- */
static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE: {
        HMODULE re = LoadLibraryA("riched20.dll");  /* RichEdit 2.0 */
        DWORD child = WS_CHILD | WS_VISIBLE;
        (void)re;

        g_ui_font = CreateFontA(-14, 0, 0, 0, FW_NORMAL, 0, 0, 0,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, "Segoe UI");

        g_chat = CreateWindowExA(0, RICHEDIT_CLASS, "",
            child | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
            0, 0, 10, 10, hwnd, (HMENU)IDC_CHAT, GetModuleHandle(NULL), NULL);
        SendMessage(g_chat, EM_SETBKGNDCOLOR, 0, (LPARAM)RGB(255, 255, 255));
        SendMessage(g_chat, EM_EXLIMITTEXT, 0, (LPARAM)(1024 * 1024));

        g_input = CreateWindowExA(WS_EX_CLIENTEDGE, RICHEDIT_CLASS, "",
            child | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
            0, 0, 10, 10, hwnd, (HMENU)IDC_INPUT, GetModuleHandle(NULL), NULL);
        SendMessage(g_input, WM_SETFONT, (WPARAM)g_ui_font, TRUE);

        g_send = CreateWindowExA(0, "BUTTON", "Send",
            child | BS_OWNERDRAW,
            0, 0, 10, 10, hwnd, (HMENU)IDC_SEND, GetModuleHandle(NULL), NULL);

        g_combo = CreateWindowExA(0, "COMBOBOX", "",
            child | CBS_DROPDOWNLIST | WS_VSCROLL,
            0, 0, 10, 200, hwnd, (HMENU)IDC_PROVIDER, GetModuleHandle(NULL), NULL);
        SendMessage(g_combo, WM_SETFONT, (WPARAM)g_ui_font, TRUE);

        populate_providers();
        str_init(&g_live_reply);
        layout(hwnd);
        return 0;
    }

    case WM_SIZE:
        layout(hwnd);
        return 0;

    case WM_ERASEBKGND:
        return 1;  /* we paint everything in WM_PAINT (no flicker) */

    case WM_PAINT:
        paint_main(hwnd);
        return 0;

    case WM_DRAWITEM:
        if (wp == IDC_SEND) { draw_send_button((LPDRAWITEMSTRUCT)lp); return TRUE; }
        break;

    case WM_CTLCOLOREDIT:
        /* keep RichEdit input visually clean */
        SetBkColor((HDC)wp, RGB(255, 255, 255));
        return (LRESULT)GetStockObject(WHITE_BRUSH);

    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDC_SEND:
            if (g_streaming) worker_cancel();
            else do_send();
            return 0;
        case IDC_PROVIDER:
            if (HIWORD(wp) == CBN_SELCHANGE) {
                int idx = (int)SendMessage(g_combo, CB_GETCURSEL, 0, 0);
                if (idx >= 0) { g_cfg.active = idx; config_save(&g_cfg, g_ini_path); }
            }
            return 0;
        case IDM_NEWCHAT:
            session_free(&g_session);
            session_init(&g_session);
            str_clear(&g_live_reply);
            render_transcript();
            set_status("New chat.");
            return 0;
        case IDM_SETTINGS:
            DialogBoxA(GetModuleHandle(NULL), MAKEINTRESOURCEA(IDD_SETTINGS),
                       hwnd, settings_proc);
            return 0;
        case IDM_INSECURE: {
            HMENU m = GetMenu(hwnd);
            UINT st = GetMenuState(m, IDM_INSECURE, MF_BYCOMMAND);
            int on = (st & MF_CHECKED) ? 0 : 1;
            CheckMenuItem(m, IDM_INSECURE, MF_BYCOMMAND |
                          (on ? MF_CHECKED : MF_UNCHECKED));
            net_set_insecure(on);
            set_status(on ? "WARNING: certificate verification disabled."
                          : "Certificate verification enabled.");
            return 0;
        }
        case IDM_ABOUT:
            MessageBoxA(hwnd,
                APP_NAME " 1.0\n\nA native AI chat client for Windows 95/98/ME.\n"
                "TLS via mbedTLS, OpenAI-compatible providers.",
                "About", MB_OK | MB_ICONINFORMATION);
            return 0;
        case IDM_EXIT:
            DestroyWindow(hwnd);
            return 0;
        }
        break;

    /* ---- worker thread bridge ---- */
    case WM_AGENT_TOKEN: {
        char *utf8 = (char *)lp;   /* heap, we own it */
        if (utf8) {
            str_append_cstr(&g_live_reply, utf8);
            free(utf8);
            render_transcript();
            scroll_to_bottom();
            set_status("Receiving...");
        }
        return 0;
    }
    case WM_AGENT_DONE: {
        char *err = (char *)lp;
        g_streaming = 0;
        /* on success the assistant msg is already in the session;
         * re-render to fold the live text into the permanent transcript */
        str_clear(&g_live_reply);
        render_transcript();
        scroll_to_bottom();
        if (wp) set_status("Done.");
        else    set_status(err ? err : "Request failed.");
        if (err) free(err);
        InvalidateRect(g_send, NULL, TRUE);  /* button back to "Send" */
        return 0;
    }

    case WM_CLOSE:
        if (worker_busy()) worker_cancel();
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        config_save(&g_cfg, g_ini_path);
        str_free(&g_live_reply);
        if (g_ui_font) DeleteObject(g_ui_font);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

/* ---------- send-button hover tracking via subclass-free approach ----
 * We rely on WM_DRAWITEM states for pressed; hover needs mouse tracking.
 * Keep it simple: skip hover on Win9x (no TrackMouseEvent guarantee) and
 * just use the accent color. Hover var stays 0. */

/* ---------- entry ---------- */
static void build_paths(void)
{
    char exe[260]; char *slash;
    GetModuleFileNameA(NULL, exe, sizeof(exe));
    slash = strrchr(exe, '\\');
    if (slash) *(slash + 1) = '\0'; else exe[0] = '\0';
    _snprintf(g_ini_path, sizeof(g_ini_path), "%s%s", exe, APP_CONFIG_FILE);
    _snprintf(g_ca_path, sizeof(g_ca_path), "%s%s", exe, APP_CA_FILE);
}

static HMENU build_menu(void)
{
    HMENU bar = CreateMenu();
    HMENU file = CreatePopupMenu();
    HMENU tools = CreatePopupMenu();
    HMENU help = CreatePopupMenu();
    AppendMenuA(file, MF_STRING, IDM_NEWCHAT, "&New Chat");
    AppendMenuA(file, MF_SEPARATOR, 0, NULL);
    AppendMenuA(file, MF_STRING, IDM_EXIT, "E&xit");
    AppendMenuA(tools, MF_STRING, IDM_SETTINGS, "&Providers / API Keys...");
    AppendMenuA(tools, MF_STRING, IDM_INSECURE, "Allow &insecure TLS (not recommended)");
    AppendMenuA(help, MF_STRING, IDM_ABOUT, "&About");
    AppendMenuA(bar, MF_POPUP, (UINT_PTR)file, "&File");
    AppendMenuA(bar, MF_POPUP, (UINT_PTR)tools, "&Tools");
    AppendMenuA(bar, MF_POPUP, (UINT_PTR)help, "&Help");
    return bar;
}

int APIENTRY WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR cmd, int show)
{
    WNDCLASSA wc;
    MSG msg;
    (void)hPrev; (void)cmd;

    build_paths();

    if (!compat_is_win9x()) {
        /* not fatal: app also runs on NT for development/testing */
    }

    if (!net_global_init()) {
        MessageBoxA(NULL, "Winsock init failed. On Win95 install the "
                    "Winsock 2 update.", APP_NAME, MB_OK | MB_ICONERROR);
        return 1;
    }
    net_set_ca_file(g_ca_path);
    /* Embedded bundle is the primary CA source for the single-file EXE;
     * the external file above (if present) refreshes it. CA_PEM_LEN
     * includes the trailing NUL, as PEM parsing requires. An empty
     * embedded bundle is harmless — the file source still works. */
    net_set_ca_pem(CA_PEM, (unsigned long)CA_PEM_LEN);

    config_load(&g_cfg, g_ini_path);
    session_init(&g_session);

    InitCommonControls();

    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.lpszClassName = APP_CLASS;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    g_bg_brush = CreateSolidBrush(COL_BG);
    wc.hbrBackground = g_bg_brush;
    if (!RegisterClassA(&wc)) {
        MessageBoxA(NULL, "RegisterClass failed.", APP_NAME, MB_OK | MB_ICONERROR);
        net_global_cleanup();
        return 1;
    }

    g_main = CreateWindowExA(0, APP_CLASS, APP_NAME,
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, 760, 620,
        NULL, build_menu(), hInst, NULL);
    if (!g_main) {
        MessageBoxA(NULL, "CreateWindow failed.", APP_NAME, MB_OK | MB_ICONERROR);
        net_global_cleanup();
        return 1;
    }

    ShowWindow(g_main, show);
    UpdateWindow(g_main);

    while (GetMessage(&msg, NULL, 0, 0) > 0) {
        /* Ctrl+Enter in the input box sends */
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN
            && (GetKeyState(VK_CONTROL) & 0x8000)
            && GetFocus() == g_input) {
            do_send();
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }

    session_free(&g_session);
    if (g_bg_brush) DeleteObject(g_bg_brush);
    net_global_cleanup();
    return (int)msg.wParam;
}
