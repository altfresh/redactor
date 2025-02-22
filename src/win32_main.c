#include <Windows.h>
#include <stdint.h>
#include <stdio.h>
#include "red.h"

// Event handler.
LRESULT CALLBACK WndProc(
    HWND   hWnd,    // Window the event was assigned to.
    UINT   Msg,     // Message type.
    WPARAM wParam,  // 1st parameter to the message passed by Windows.
    LPARAM lParam   // 2nd parameter to the message passed by Windows. 
)
{
    red_event(Msg, wParam, lParam);
    
    switch (Msg) {
    case WM_CLOSE:
        PostQuitMessage(0);
        return 0;
    case WM_NCHITTEST:
        return HTCAPTION;
    case WM_PAINT:
        {
            PAINTSTRUCT paint;
            HDC dc = BeginPaint(hWnd, &paint);
            red_draw(dc);
            EndPaint(hWnd, &paint);
        }
        return 0;
    case WM_DESTROY: // On window destroy.
        PostQuitMessage(0);
        return 0;
    }

    // Let Windows handle the rest.
    return DefWindowProcA(hWnd, Msg, wParam, lParam);
}


// Entry point.
int main()
{
    HINSTANCE hInstance = GetModuleHandle(NULL);

    fflush(stdout);
    // Window classes are to identify types of windows.
    WNDCLASSA WindowClass = { 0 };
    WindowClass.lpszClassName = "YourWindowClassName";
    WindowClass.lpfnWndProc = WndProc;

    if (!RegisterClassA(&WindowClass)) {
        MessageBoxA(NULL, "Couldn't register window class", "Windows app", MB_ICONERROR);
    }

    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE);

    // Create the window.
    HWND Window = CreateWindowA(
        WindowClass.lpszClassName,    
        "Your title",                 
        WS_POPUP,          // How window appears. This value will show default window appearance.
        100, 100, // X and Y, CW_USEDEFAULT will put the window wherever the system chooses.
        800, 600,                     // Window size.
        NULL,                         // Parent window, we have none.
        NULL,                         // Menu, we have none (this is also a bit outdated nowadays).
        hInstance,                    // Current .exe instance.
        NULL                          // Your custom parameter to WndProc upon creation.
    );

    if (Window == NULL) {
        MessageBoxA(NULL, "Couldn't create a window.", "Windows app", MB_ICONERROR);
    }

    ShowWindow(Window, 1);
    
    red_init(Window);

    // Poll for events.
    // This will block the thread until a message is received, such as moving the mouse.
    MSG Msg = { 0 };
    while (GetMessageA(&Msg, NULL, 0, 0)) {
        TranslateMessage(&Msg); // Translates key messages to character output. 
        DispatchMessage(&Msg);  // Runs our WndProc function!
    }

    return 0;
}