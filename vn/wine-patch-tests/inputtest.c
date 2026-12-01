/* Checks vn/wine/win32u-async-key.patch (GetAsyncKeyState and process_driver_events answered from one shared-memory
 * read), win32u-getmessage-masks.patch (check_for_driver_events keeps the queue masks) and win32u-monitor-map.patch
 * (a cursor position that maps to itself skips the monitor mapping). Run by hand like spitest, twice: as is, and with
 * the URL options cheapAsyncKey=0 and cheapGetMessage=0 (the plain Wine paths). Every line must say ok in both runs,
 * and it must end with fails=0. Needs the window to keep the focus (do not click elsewhere); takes about 15 s. It also
 * passes on plain host Wine (xvfb-run wine inputtest.exe), where the hung check fails if the target only sleeps.
 * Bugs it catches:
 *   - the fast path saying "nothing to do" while input is pending: an injected key or button, a tap between two reads
 *     (low bit), or input injected by another thread is not seen on the next call;
 *   - filtered PeekMessage / GetMessage / MsgWaitForMultipleObjects missing pending input or a posted message, or
 *     waking with none pending;
 *   - a queue that polls only GetAsyncKeyState with a message pending reading as hung (the 3 s access_time refresh);
 *   - SetCursorPos / GetCursorPos not round-tripping, in every DPI awareness context and after a display mode change.
 * Build: i686-w64-mingw32-gcc -O2 -D_WIN32_WINNT=0x0A00 -o inputtest.exe inputtest.c */
#include <windows.h>
#include <stdio.h>

static int fails;
static HWND win;

static void check( int ok, const char *what )
{
    printf( "[input] %s %s\n", ok ? "ok" : "FAIL", what );
    fflush( stdout );
    if (!ok) fails++;
}

static void key( int vk, int up )
{
    keybd_event( vk, 0, up ? KEYEVENTF_KEYUP : 0, 0 );
}

static void pump( DWORD ms )
{
    DWORD start = GetTickCount();
    MSG msg;

    do
    {
        while (PeekMessageA( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageA( &msg );
        Sleep( 1 );
    } while (GetTickCount() - start < ms);
}

static HANDLE go, done;

static DWORD WINAPI injector( void *arg )
{
    WaitForSingleObject( go, INFINITE );
    key( 'B', 0 );
    SetEvent( done );
    WaitForSingleObject( go, INFINITE );
    key( 'B', 1 );
    SetEvent( done );
    return 0;
}

static void async_keys(void)
{
    HANDLE thread;
    int i;

    check( !(GetAsyncKeyState( 'A' ) & 0x8000), "A up at start" );
    key( 'A', 0 );
    check( (GetAsyncKeyState( 'A' ) & 0x8000) != 0, "A down seen on the next call" );
    check( (GetAsyncKeyState( 'A' ) & 0x8000) != 0, "A still down" );
    key( 'A', 1 );
    check( !(GetAsyncKeyState( 'A' ) & 0x8000), "A up seen on the next call" );
    GetAsyncKeyState( 'A' );

    key( 'A', 0 );
    key( 'A', 1 );
    check( GetAsyncKeyState( 'A' ) == 1, "A tapped between two reads: low bit only" );
    check( GetAsyncKeyState( 'A' ) == 0, "A tap reported once" );

    mouse_event( MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0 );
    check( (GetAsyncKeyState( VK_LBUTTON ) & 0x8000) != 0, "left button down seen" );
    mouse_event( MOUSEEVENTF_LEFTUP, 0, 0, 0, 0 );
    check( !(GetAsyncKeyState( VK_LBUTTON ) & 0x8000), "left button up seen" );

    key( VK_LSHIFT, 0 );
    check( (GetAsyncKeyState( VK_SHIFT ) & 0x8000) && (GetAsyncKeyState( VK_LSHIFT ) & 0x8000), "left shift: shift and lshift down" );
    key( VK_LSHIFT, 1 );
    check( !(GetAsyncKeyState( VK_SHIFT ) & 0x8000), "left shift up" );

    go = CreateEventA( NULL, FALSE, FALSE, NULL );
    done = CreateEventA( NULL, FALSE, FALSE, NULL );
    thread = CreateThread( NULL, 0, injector, NULL, 0, NULL );
    GetAsyncKeyState( 'B' );
    SetEvent( go );
    WaitForSingleObject( done, INFINITE );
    check( (GetAsyncKeyState( 'B' ) & 0x8000) != 0, "B down from another thread seen" );
    SetEvent( go );
    WaitForSingleObject( done, INFINITE );
    check( !(GetAsyncKeyState( 'B' ) & 0x8000), "B up from another thread seen" );
    WaitForSingleObject( thread, INFINITE );
    CloseHandle( thread );

    /* a game loop that never pumps: polls across several 3 s queue refreshes, then input still shows at once */
    for (i = 0; i < 2; i++)
    {
        DWORD start = GetTickCount();
        while (GetTickCount() - start < 1700) GetAsyncKeyState( 'C' );
    }
    key( 'C', 0 );
    check( (GetAsyncKeyState( 'C' ) & 0x8000) != 0, "C down seen after 3.4 s of polling" );
    key( 'C', 1 );
    check( !(GetAsyncKeyState( 'C' ) & 0x8000), "C up seen" );
    pump( 50 );
}

static void message_masks(void)
{
    DWORD status, start;
    BOOL found;
    MSG msg;

    pump( 50 );
    check( MsgWaitForMultipleObjects( 0, NULL, FALSE, 30, QS_ALLINPUT ) == WAIT_TIMEOUT, "MsgWait with nothing pending times out" );

    key( 'D', 0 );
    status = GetQueueStatus( QS_KEY );
    check( (status & (QS_KEY << 16)) != 0, "GetQueueStatus sees the key" );
    check( !PeekMessageA( &msg, 0, WM_MOUSEFIRST, WM_MOUSELAST, PM_REMOVE ) || msg.message == WM_MOUSEMOVE,
           "mouse-filtered PeekMessage leaves the key" );
    check( PeekMessageA( &msg, 0, WM_KEYFIRST, WM_KEYLAST, PM_REMOVE ) && msg.message == WM_KEYDOWN && msg.wParam == 'D',
           "key-filtered PeekMessage returns the key" );
    key( 'D', 1 );
    check( MsgWaitForMultipleObjects( 0, NULL, FALSE, 1000, QS_KEY ) == WAIT_OBJECT_0, "MsgWait QS_KEY wakes for the key up" );
    check( PeekMessageA( &msg, 0, WM_KEYUP, WM_KEYUP, PM_REMOVE ) && msg.wParam == 'D', "WM_KEYUP peeked" );

    PostMessageA( win, WM_USER + 1, 0, 0 );
    PostMessageA( win, WM_USER, 0, 0 );
    check( MsgWaitForMultipleObjects( 0, NULL, FALSE, 1000, QS_POSTMESSAGE ) == WAIT_OBJECT_0, "MsgWait wakes for a posted message" );
    check( GetMessageA( &msg, win, WM_USER, WM_USER ) > 0 && msg.message == WM_USER, "filtered GetMessage skips to WM_USER" );
    check( GetMessageA( &msg, win, 0, 0 ) > 0 && msg.message == WM_USER + 1, "GetMessage then returns WM_USER + 1" );

    /* repeated peeks across 8 kHz driver ticks (check_for_driver_events) still see new input */
    key( 'E', 0 );
    key( 'E', 1 );
    found = FALSE;
    start = GetTickCount();
    while (!found && GetTickCount() - start < 1000)
        found = PeekMessageA( &msg, 0, WM_KEYUP, WM_KEYUP, PM_REMOVE ) && msg.wParam == 'E';
    check( found, "peek loop finds the key up" );
    pump( 50 );
}

/* the queue polls GetAsyncKeyState with a wake mask set and a posted message it never reads: only the access_time
 * refresh in process_driver_events keeps it from reading as hung after 5 s */
static HWND hung_win;
static HANDLE hung_ready, hung_posted, hung_end;

static DWORD WINAPI hung_target( void *arg )
{
    DWORD start;

    hung_win = CreateWindowA( "inputtest", "hung", WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL, NULL );
    pump( 200 );
    SetEvent( hung_ready );
    WaitForSingleObject( hung_posted, INFINITE );
    MsgWaitForMultipleObjectsEx( 0, NULL, 0, QS_ALLINPUT, MWMO_INPUTAVAILABLE );
    start = GetTickCount();
    while (GetTickCount() - start < 7000 && WaitForSingleObject( hung_end, 0 ) == WAIT_TIMEOUT) GetAsyncKeyState( 'A' );
    WaitForSingleObject( hung_end, INFINITE );
    DestroyWindow( hung_win );
    return 0;
}

static void not_hung(void)
{
    HANDLE thread;
    BOOL hung = FALSE;
    int i;

    hung_ready = CreateEventA( NULL, FALSE, FALSE, NULL );
    hung_posted = CreateEventA( NULL, FALSE, FALSE, NULL );
    hung_end = CreateEventA( NULL, TRUE, FALSE, NULL );
    thread = CreateThread( NULL, 0, hung_target, NULL, 0, NULL );
    WaitForSingleObject( hung_ready, INFINITE );
    PostMessageA( hung_win, WM_USER, 0, 0 );
    SetEvent( hung_posted );
    for (i = 0; i < 13; i++)
    {
        Sleep( 500 );
        hung |= IsHungAppWindow( hung_win );
    }
    check( !hung, "a queue polling GetAsyncKeyState with a message pending never reads as hung" );
    SetEvent( hung_end );
    WaitForSingleObject( thread, INFINITE );
    CloseHandle( thread );
}

static void cursor_round_trip( const char *what )
{
    static const POINT pts[] = { { 0, 0 }, { 1, 1 }, { 37, 211 }, { 300, 150 } };
    int w = GetSystemMetrics( SM_CXSCREEN ), h = GetSystemMetrics( SM_CYSCREEN ), i, ok = 1;
    char line[160];

    for (i = 0; i < ARRAYSIZE(pts) + 1; i++)
    {
        POINT want = i < ARRAYSIZE(pts) ? pts[i] : (POINT){ w - 1, h - 1 }, got = { -1, -1 };
        SetCursorPos( want.x, want.y );
        GetCursorPos( &got );
        if (got.x != want.x || got.y != want.y)
        {
            printf( "[input] %s: SetCursorPos(%ld,%ld) -> GetCursorPos(%ld,%ld)\n", what, want.x, want.y, got.x, got.y );
            ok = 0;
        }
    }
    snprintf( line, sizeof(line), "cursor round trip, %s (%dx%d)", what, w, h );
    check( ok, line );
}

static void cursor_positions(void)
{
    typedef HANDLE (WINAPI *setctx_t)( HANDLE );
    static const struct { HANDLE ctx; const char *name; } ctxs[] = {
        { DPI_AWARENESS_CONTEXT_UNAWARE, "unaware" }, { DPI_AWARENESS_CONTEXT_SYSTEM_AWARE, "system aware" },
        { DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2, "per monitor v2" } };
    setctx_t set_ctx = (setctx_t)GetProcAddress( GetModuleHandleA( "user32" ), "SetThreadDpiAwarenessContext" );
    DEVMODEA cur = { .dmSize = sizeof(cur) }, mode = { .dmSize = sizeof(mode) };
    DWORD i;

    cursor_round_trip( "start" );
    for (i = 0; set_ctx && i < ARRAYSIZE(ctxs); i++)
    {
        HANDLE old = set_ctx( ctxs[i].ctx );
        cursor_round_trip( ctxs[i].name );
        set_ctx( old );
    }

    /* a smaller mode: the virtual mode no longer matches the physical one, so the mapping is not the identity */
    EnumDisplaySettingsA( NULL, ENUM_CURRENT_SETTINGS, &cur );
    for (i = 0; EnumDisplaySettingsA( NULL, i, &mode ); i++)
        if (mode.dmPelsWidth < cur.dmPelsWidth && mode.dmPelsHeight < cur.dmPelsHeight && mode.dmPelsWidth >= 400) break;
    mode.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT;
    if (!mode.dmPelsWidth || mode.dmPelsWidth >= cur.dmPelsWidth ||
        ChangeDisplaySettingsA( &mode, CDS_FULLSCREEN ) != DISP_CHANGE_SUCCESSFUL)
    {
        printf( "[input] no smaller display mode to switch to, mode change part skipped\n" );
        return;
    }
    cursor_round_trip( "smaller mode" );
    ChangeDisplaySettingsA( NULL, 0 );
    cursor_round_trip( "mode restored" );
}

int main(void)
{
    WNDCLASSA wc = { .lpfnWndProc = DefWindowProcA, .hInstance = GetModuleHandleA( NULL ), .lpszClassName = "inputtest" };

    RegisterClassA( &wc );
    win = CreateWindowA( "inputtest", "inputtest", WS_POPUP | WS_VISIBLE, 0, 0, 400, 300, NULL, NULL, wc.hInstance, NULL );
    SetForegroundWindow( win );
    pump( 500 );
    check( GetForegroundWindow() == win, "test window has the focus" );

    async_keys();
    message_masks();
    not_hung();
    cursor_positions();
    printf( "[input] done fails=%d\n", fails );
    fflush( stdout );
    return fails != 0;
}
