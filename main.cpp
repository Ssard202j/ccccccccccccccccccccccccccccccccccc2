#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <string>
#include <vector>
#include <algorithm>
#include <cstring>

#pragma comment(lib, "User32.lib")
#pragma comment(lib, "Shell32.lib")

namespace {
constexpr wchar_t CLASS_NAME[] = L"LayoutFixerV2Window";
constexpr wchar_t MUTEX_NAME[] = L"Local\\LayoutFixerV2_SingleInstance";
constexpr UINT WM_TRAY = WM_APP + 1, WM_CONVERT = WM_APP + 2, WM_BACKSLASH = WM_APP + 3;
constexpr UINT ID_EXIT = 1001, VK_LAYOUT_KEY = VK_OEM_5;
HWND windowHandle = nullptr;
HHOOK keyboardHook = nullptr;
HANDLE instanceMutex = nullptr;
NOTIFYICONDATAW tray{};
bool busy = false;
std::wstring lastOutput;
HKL lastOutputLayout = nullptr;

std::vector<HKL> OrderedLayouts() {
    int n = GetKeyboardLayoutList(0, nullptr);
    std::vector<HKL> all(n > 0 ? n : 0);
    if (!all.empty()) { int got = GetKeyboardLayoutList((int)all.size(), all.data()); all.resize(got > 0 ? got : 0); }
    const LANGID order[] = {0x0422, 0x0419, 0x0409, 0x0407}; // uk, ru, en-US, de-DE
    std::vector<HKL> result;
    for (LANGID wanted : order) for (HKL h : all) {
        LANGID id = LOWORD(reinterpret_cast<ULONG_PTR>(h));
        if (id == wanted && std::find(result.begin(), result.end(), h) == result.end()) result.push_back(h);
    }
    return result;
}
HKL ForegroundLayout() {
    HWND fg = GetForegroundWindow();
    DWORD tid = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
    return GetKeyboardLayout(tid);
}
std::wstring ClipboardText() {
    if (!OpenClipboard(windowHandle)) return {};
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    const wchar_t* p = h ? (const wchar_t*)GlobalLock(h) : nullptr;
    std::wstring s = p ? p : L"";
    if (p) GlobalUnlock(h);
    CloseClipboard();
    return s;
}
bool SetClipboardText(const std::wstring& s) {
    if (!OpenClipboard(windowHandle)) return false;
    EmptyClipboard();
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, (s.size() + 1) * sizeof(wchar_t));
    if (!h) { CloseClipboard(); return false; }
    void* p = GlobalLock(h);
    if (!p) { GlobalFree(h); CloseClipboard(); return false; }
    memcpy(p, s.c_str(), (s.size() + 1) * sizeof(wchar_t));
    GlobalUnlock(h);
    if (!SetClipboardData(CF_UNICODETEXT, h)) { GlobalFree(h); CloseClipboard(); return false; }
    CloseClipboard();
    return true;
}
void Paste() {
    INPUT a[4]{};
    a[0].type=INPUT_KEYBOARD; a[0].ki.wVk=VK_CONTROL;
    a[1].type=INPUT_KEYBOARD; a[1].ki.wVk='V';
    a[2].type=INPUT_KEYBOARD; a[2].ki.wVk='V'; a[2].ki.dwFlags=KEYEVENTF_KEYUP;
    a[3].type=INPUT_KEYBOARD; a[3].ki.wVk=VK_CONTROL; a[3].ki.dwFlags=KEYEVENTF_KEYUP;
    SendInput(4,a,sizeof(INPUT));
}
void SendCopy() {
    INPUT a[4]{};
    a[0].type=INPUT_KEYBOARD; a[0].ki.wVk=VK_CONTROL;
    a[1].type=INPUT_KEYBOARD; a[1].ki.wVk='C';
    a[2].type=INPUT_KEYBOARD; a[2].ki.wVk='C'; a[2].ki.dwFlags=KEYEVENTF_KEYUP;
    a[3].type=INPUT_KEYBOARD; a[3].ki.wVk=VK_CONTROL; a[3].ki.dwFlags=KEYEVENTF_KEYUP;
    SendInput(4,a,sizeof(INPUT));
}
int Score(const std::wstring& s, LANGID id) {
    int score=0;
    for (wchar_t c:s) {
        if (id==0x0422 && (c==L'і'||c==L'І'||c==L'є'||c==L'Є'||c==L'ї'||c==L'Ї'||c==L'ґ'||c==L'Ґ')) score+=10;
        if (id==0x0419 && (c==L'ы'||c==L'Ы'||c==L'э'||c==L'Э'||c==L'ё'||c==L'Ё'||c==L'ъ'||c==L'Ъ')) score+=10;
        if (id==0x0407 && (c==L'ä'||c==L'Ä'||c==L'ö'||c==L'Ö'||c==L'ü'||c==L'Ü'||c==L'ß')) score+=10;
        if (id==0x0409 && ((c>=L'a'&&c<=L'z')||(c>=L'A'&&c<=L'Z'))) score+=1;
    }
    return score;
}
HKL DetectSource(const std::wstring& s,const std::vector<HKL>& layouts) {
    if (s==lastOutput && lastOutputLayout && std::find(layouts.begin(),layouts.end(),lastOutputLayout)!=layouts.end()) return lastOutputLayout;
    int best=-1; HKL chosen=nullptr;
    for (HKL h:layouts) { int v=Score(s,LOWORD(reinterpret_cast<ULONG_PTR>(h))); if(v>best){best=v;chosen=h;} }
    // Without language-specific letters (e.g. "Hallo"), exact detection is impossible.
    if(best<=0) { HKL active=ForegroundLayout(); if(std::find(layouts.begin(),layouts.end(),active)!=layouts.end()) return active; }
    return chosen ? chosen : layouts.front();
}
std::wstring Convert(const std::wstring& s,HKL from,HKL to) {
    std::wstring out; out.reserve(s.size());
    for(wchar_t c:s) {
        SHORT mapped=VkKeyScanExW(c,from);
        if(mapped==-1){out.push_back(c);continue;}
        UINT vk=LOBYTE(mapped); BYTE mods=HIBYTE(mapped);
        if(mods&0x06){out.push_back(c);continue;} // avoid Ctrl/Alt/AltGr mappings
        UINT scan=MapVirtualKeyExW(vk,MAPVK_VK_TO_VSC,from);
        if(!scan){out.push_back(c);continue;}
        BYTE state[256]{}; if(mods&1) state[VK_SHIFT]=0x80;
        WCHAR buf[8]{}; int count=ToUnicodeEx(vk,scan,state,buf,8,0,to);
        if(count==1) out.push_back(buf[0]);
        else {
            out.push_back(c);
            if(count<0){BYTE clear[256]{}; WCHAR discard[8]{}; ToUnicodeEx(vk,scan,clear,discard,8,0,to);}
        }
    }
    return out;
}
void RestoreClipboard(const std::wstring& oldText) { if(!oldText.empty()) SetClipboardText(oldText); }
void ConvertSelection() {
    if(busy) return; busy=true;
    std::wstring old=ClipboardText();
    SendCopy(); Sleep(130);
    std::wstring selected=ClipboardText();
    if(selected.empty()){RestoreClipboard(old);busy=false;return;}
    auto layouts=OrderedLayouts();
    if(layouts.empty()){
        RestoreClipboard(old);
        MessageBoxW(windowHandle,L"Потрібно встановити українську, російську, англійську (США) та/або німецьку розкладку.",L"LayoutFixer",MB_OK|MB_ICONWARNING);
        busy=false;return;
    }
    HKL from=DetectSource(selected,layouts);
    auto it=std::find(layouts.begin(),layouts.end(),from);
    if(it==layouts.end()) it=layouts.begin();
    size_t i=(size_t)std::distance(layouts.begin(),it);
    HKL to=layouts[(i+1)%layouts.size()];
    std::wstring converted=Convert(selected,from,to);
    if(converted!=selected && SetClipboardText(converted)){
        Sleep(30); Paste(); lastOutput=converted; lastOutputLayout=to;
    }
    Sleep(130); RestoreClipboard(old); busy=false;
}
void InsertBackslash() {
    std::wstring old=ClipboardText();
    if(SetClipboardText(L"\\")){Sleep(30);Paste();Sleep(130);RestoreClipboard(old);}
}
LRESULT CALLBACK Hook(int code,WPARAM wp,LPARAM lp) {
    if(code==HC_ACTION && (wp==WM_KEYDOWN||wp==WM_SYSKEYDOWN)) {
        auto* k=(KBDLLHOOKSTRUCT*)lp;
        if(k->vkCode==VK_LAYOUT_KEY) {
            bool ctrl=(GetAsyncKeyState(VK_CONTROL)&0x8000)!=0;
            bool alt=(GetAsyncKeyState(VK_MENU)&0x8000)!=0;
            bool shift=(GetAsyncKeyState(VK_SHIFT)&0x8000)!=0;
            if(!alt&&!shift) {
                PostMessageW(windowHandle,ctrl?WM_BACKSLASH:WM_CONVERT,0,0);
                return 1;
            }
        }
    }
    return CallNextHookEx(keyboardHook,code,wp,lp);
}
void TrayMenu(HWND hwnd) {
    POINT p{}; GetCursorPos(&p); HMENU m=CreatePopupMenu();
    AppendMenuW(m,MF_STRING|MF_GRAYED,0,L"LayoutFixer працює");
    AppendMenuW(m,MF_SEPARATOR,0,nullptr); AppendMenuW(m,MF_STRING,ID_EXIT,L"Вийти");
    SetForegroundWindow(hwnd); TrackPopupMenu(m,TPM_RIGHTBUTTON,p.x,p.y,0,hwnd,nullptr); DestroyMenu(m);
}
LRESULT CALLBACK WindowProc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp) {
    switch(msg) {
    case WM_TRAY: if(lp==WM_RBUTTONUP||lp==WM_CONTEXTMENU) TrayMenu(hwnd); return 0;
    case WM_CONVERT: ConvertSelection(); return 0;
    case WM_BACKSLASH: InsertBackslash(); return 0;
    case WM_COMMAND: if(LOWORD(wp)==ID_EXIT) DestroyWindow(hwnd); return 0;
    case WM_DESTROY:
        Shell_NotifyIconW(NIM_DELETE,&tray);
        if(keyboardHook) UnhookWindowsHookEx(keyboardHook);
        if(instanceMutex){ReleaseMutex(instanceMutex);CloseHandle(instanceMutex);}
        PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}
}
int WINAPI wWinMain(HINSTANCE inst,HINSTANCE,PWSTR,int) {
    instanceMutex=CreateMutexW(nullptr,TRUE,MUTEX_NAME);
    if(!instanceMutex||GetLastError()==ERROR_ALREADY_EXISTS){if(instanceMutex)CloseHandle(instanceMutex);return 0;}
    WNDCLASSW wc{}; wc.lpfnWndProc=WindowProc; wc.hInstance=inst; wc.lpszClassName=CLASS_NAME; RegisterClassW(&wc);
    windowHandle=CreateWindowExW(0,CLASS_NAME,L"LayoutFixer",0,0,0,0,0,HWND_MESSAGE,nullptr,inst,nullptr);
    if(!windowHandle){ReleaseMutex(instanceMutex);CloseHandle(instanceMutex);return 1;}
    tray.cbSize=sizeof(tray); tray.hWnd=windowHandle; tray.uID=1; tray.uFlags=NIF_ICON|NIF_MESSAGE|NIF_TIP;
    tray.uCallbackMessage=WM_TRAY; tray.hIcon=LoadIconW(nullptr,IDI_APPLICATION);
    wcscpy_s(tray.szTip,L"LayoutFixer — \\ для конвертації, Ctrl+\\ для символу");
    Shell_NotifyIconW(NIM_ADD,&tray);
    keyboardHook=SetWindowsHookExW(WH_KEYBOARD_LL,Hook,inst,0);
    if(!keyboardHook){DestroyWindow(windowHandle);return 1;}
    MSG msg{}; while(GetMessageW(&msg,nullptr,0,0)>0){TranslateMessage(&msg);DispatchMessageW(&msg);}
    return 0;
}
