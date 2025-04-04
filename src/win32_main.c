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
    switch (Msg) {
    case WM_CLOSE:
        PostQuitMessage(0);
        return 0;
    case WM_DESTROY: // On window destroy.
        PostQuitMessage(0);
        return 0;
    default:
        red_event(Msg, wParam, lParam);
        break;
    }

    // Let Windows handle the rest.
    return DefWindowProcA(hWnd, Msg, wParam, lParam);
}


// Entry point.
int main(int argc, char *argv[])
{
    HINSTANCE hInstance = GetModuleHandle(NULL);

    fflush(stdout);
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
        "Red",                 
        WS_POPUP, 
        100, 100, 
        1280, 720,
        NULL,     
        NULL,     
        hInstance,
        NULL      
    );

    if (Window == NULL) {
        MessageBoxA(NULL, "Couldn't create a window.", "Windows app", MB_ICONERROR);
    }

    ShowWindow(Window, 1);
    
    red_init(Window, argc, argv);

    // Poll for events.
    // This will block the thread until a message is received, such as moving the mouse.
    MSG Msg = { 0 };
    while (GetMessageA(&Msg, NULL, 0, 0)) {
        TranslateMessage(&Msg); // Translates key messages to character output. 
        DispatchMessage(&Msg);  // Runs our WndProc function!
    }

    return 0;
}