#pragma once

#include <windows.h>
#include <stdexcept>
#include <string>
#include <string_view>
#include "resource.h"

namespace djmeta_foobar {

// Auxiliary owned help only. The product preview remains modeless.
// A standard readonly multiline edit provides native scrolling, selection,
// and accessibility, without depending on MessageBox text layout.
inline INT_PTR CALLBACK workspace_help_dialog_proc(HWND window,UINT message,
                                                    WPARAM wp,LPARAM lp) {
    if(message==WM_INITDIALOG) {
        const auto* text=reinterpret_cast<const std::wstring*>(lp);
        const HWND content=GetDlgItem(window,IDC_WORKSPACE_HELP_TEXT);
        if(!text || !content || !GetDlgItem(window,IDOK) ||
           !SetWindowTextW(content,text->c_str()) ||
           GetWindowTextLengthW(content)!=static_cast<int>(text->size())) {
            EndDialog(window,-1);
            return TRUE;
        }
        SendMessageW(content,EM_SETSEL,0,0);
        SendMessageW(content,EM_SCROLLCARET,0,0);
        return TRUE;
    }
    if(message==WM_CLOSE ||
       (message==WM_COMMAND && (LOWORD(wp)==IDOK || LOWORD(wp)==IDCANCEL))) {
        EndDialog(window,IDOK);
        return TRUE;
    }
    return FALSE;
}

inline void show_native_workspace_help(HWND owner,HINSTANCE instance,
                                       std::wstring_view guide) {
    if(!owner || !IsWindow(owner) || guide.empty() || guide.size()>16384)
        throw std::invalid_argument("Invalid workspace help.");
    std::wstring text;
    text.reserve(guide.size()+64);
    for(wchar_t ch:guide) {
        if(ch==L'\n' && (text.empty() || text.back()!=L'\r')) text+=L'\r';
        text+=ch;
    }
    if(DialogBoxParamW(instance,MAKEINTRESOURCEW(IDD_WORKSPACE_HELP),owner,
           workspace_help_dialog_proc,reinterpret_cast<LPARAM>(&text))!=IDOK)
        throw std::runtime_error("Unable to display workspace help.");
}

} // namespace djmeta_foobar
