// Mimic a host numeric locale without relying on installed OS languages.
class PrecisionQaGroupedNumbers final : public std::numpunct<char> {
    char do_thousands_sep() const override { return '.'; }
    std::string do_grouping() const override { return "\3"; }
};

// Scoped fault injection on the original COMBOBOX, not a replacement UI.
struct PrecisionCatalogQaInsertionFault {
    std::size_t calls=0,fail_at=0;
    LRESULT failure=CB_ERRSPACE;
};
LRESULT CALLBACK precision_catalog_qa_insertion_proc(HWND window,UINT message,
    WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR data) {
    auto& fault=*reinterpret_cast<PrecisionCatalogQaInsertionFault*>(data);
    if(message==CB_ADDSTRING && ++fault.calls==fault.fail_at) return fault.failure;
    return DefSubclassProc(window,message,wp,lp);
}

struct PrecisionCompletionQaReentry {
    HWND dialog=nullptr;
    int mode=0;
    unsigned calls=0;
};
LRESULT CALLBACK precision_completion_qa_reentry(HWND window,UINT message,
    WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR data) {
    auto& probe=*reinterpret_cast<PrecisionCompletionQaReentry*>(data);
    const auto result=DefSubclassProc(window,message,wp,lp);
    if(message==CB_ADDSTRING && ++probe.calls==1) {
        if(probe.mode==0) SendMessageW(probe.dialog,WM_TIMER,kPollTimer,0);
        else if(probe.mode==1) SendMessageW(probe.dialog,WM_COMMAND,
            MAKEWPARAM(IDC_PRECISION_CANCEL_LOOKUP,BN_CLICKED),0);
        else DestroyWindow(probe.dialog);
    }
    return result;
}

struct PrecisionRenderQaReentry { HWND dialog=nullptr; unsigned calls=0; bool retarget=false; };
LRESULT CALLBACK precision_render_qa_reentry(HWND window,UINT message,
    WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR data) {
    auto& probe=*reinterpret_cast<PrecisionRenderQaReentry*>(data);
    const auto result=DefSubclassProc(window,message,wp,lp);
    if(message==WM_SETTEXT && ++probe.calls==1) {
        if(probe.retarget)
            SendMessageW(probe.dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_ALBUM_RESULTS,CBN_SELCHANGE),0);
        else
            SendMessageW(probe.dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_PREVIEW_ASSIGNED,BN_CLICKED),0);
    }
    return result;
}

struct PrecisionActionQaReentry { HWND dialog=nullptr; UINT trigger=0; bool fired=false; };
LRESULT CALLBACK precision_action_qa_reentry(HWND window,UINT message,
    WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR data) {
    auto& probe=*reinterpret_cast<PrecisionActionQaReentry*>(data);
    const auto result=DefSubclassProc(window,message,wp,lp);
    if(message==probe.trigger && !probe.fired && (message!=WM_ENABLE || wp)) {
        probe.fired=true;
        CheckDlgButton(probe.dialog,IDC_PRECISION_EDITION_CONFIRMED,BST_UNCHECKED);
        SendMessageW(probe.dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_EDITION_CONFIRMED,BN_CLICKED),0);
    }
    return result;
}

struct PrecisionNavigationQaReentry { HWND dialog=nullptr; UINT trigger=0; bool fired=false; };
LRESULT CALLBACK precision_navigation_qa_reentry(HWND window,UINT message,
    WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR data) {
    auto& probe=*reinterpret_cast<PrecisionNavigationQaReentry*>(data);
    const auto result=DefSubclassProc(window,message,wp,lp);
    if(message==probe.trigger && !probe.fired) {
        probe.fired=true;
        SendMessageW(probe.dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_PREVIEW_ASSIGNED,BN_CLICKED),0);
    }
    return result;
}

struct PrecisionMappingQaReentry { HWND dialog=nullptr; bool fired=false; };
LRESULT CALLBACK precision_mapping_qa_reentry(HWND window,UINT message,
    WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR data) {
    auto& probe=*reinterpret_cast<PrecisionMappingQaReentry*>(data);
    const auto result=DefSubclassProc(window,message,wp,lp);
    if(message==CB_RESETCONTENT && !probe.fired) {
        probe.fired=true;
        SendMessageW(probe.dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_ALBUM_RESULTS,CBN_SELCHANGE),0);
    }
    return result;
}

struct PrecisionClipboardQaReentry { HWND dialog=nullptr; bool revoke=false; unsigned calls=0; };
LRESULT CALLBACK precision_clipboard_qa_reentry(HWND window,UINT message,
    WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR data) {
    auto& probe=*reinterpret_cast<PrecisionClipboardQaReentry*>(data);
    if(message==WM_DESTROYCLIPBOARD && ++probe.calls==1) {
        if(probe.revoke) {
            CheckDlgButton(probe.dialog,IDC_PRECISION_EDITION_CONFIRMED,BST_UNCHECKED);
            SendMessageW(probe.dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_EDITION_CONFIRMED,BN_CLICKED),0);
        } else {
            SendMessageW(probe.dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_COPY_CUE,BN_CLICKED),0);
        }
    }
    return DefSubclassProc(window,message,wp,lp);
}

// Observe the actual native tooltip's TTM_POP dispatch; never simulate a
// separate tooltip or infer visibility from the model.
struct PrecisionTooltipQaProbe { unsigned pops=0; };
LRESULT CALLBACK precision_tooltip_qa_probe(HWND window,UINT message,
    WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR data) {
    auto& probe=*reinterpret_cast<PrecisionTooltipQaProbe*>(data);
    if(message==TTM_POP) ++probe.pops;
    return DefSubclassProc(window,message,wp,lp);
}

// Observe real commands and forward every message to the production HWND.
struct PrecisionKeyboardQaCommands { unsigned searches=0, lookups=0, cancels=0; };
LRESULT CALLBACK precision_keyboard_qa_probe(HWND window,UINT message,
    WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR data) {
    auto& seen=*reinterpret_cast<PrecisionKeyboardQaCommands*>(data);
    if(message==WM_COMMAND && HIWORD(wp)==BN_CLICKED) {
        if(LOWORD(wp)==IDC_PRECISION_SEARCH) ++seen.searches;
        if(LOWORD(wp)==IDC_PRECISION_LOOKUP) ++seen.lookups;
        if(LOWORD(wp)==IDCANCEL) ++seen.cancels;
    }
    return DefSubclassProc(window,message,wp,lp);
}

std::wstring precision_qa_clipboard_text(HWND owner) {
    if(!OpenClipboard(owner)) throw std::runtime_error("Precision QA clipboard unavailable");
    struct ClipboardScope {
        HGLOBAL locked=nullptr;
        ~ClipboardScope() { if(locked) GlobalUnlock(locked); CloseClipboard(); }
    } clipboard;
    const HGLOBAL memory=GetClipboardData(CF_UNICODETEXT);
    const auto count=memory?GlobalSize(memory)/sizeof(wchar_t):0;
    const auto* text=memory?static_cast<const wchar_t*>(GlobalLock(memory)):nullptr;
    if(text) clipboard.locked=memory;
    if(!text || count==0 || count>1024u*1024u)
        throw std::runtime_error("Precision QA clipboard text invalid");
    const auto* end=std::find(text,text+count,L'\0');
    if(end==text+count) throw std::runtime_error("Precision QA clipboard text unterminated");
    return std::wstring(text,end);
}

// Runs in the real foobar SDK process against precision_dialog_proc, without
// HTTP workers or productive media writes. Clipboard checks use synthetic CUE text only.
void run_precision_dialog_qa_impl(HWND studio, void (*invalidate)(HWND),
                                  const std::function<std::wstring(bool)>& check_plan,
                                  StudioCuePreviewNotice preview_notice,
                                  const std::function<void(std::size_t,bool)>& history_qa,
                                  const std::function<std::wstring()>& audit_qa) {
    std::size_t assertion=0;
    const auto require=[&](bool ok,
        const std::source_location where=std::source_location::current()) {
        ++assertion;
        if(!ok) throw std::runtime_error("Precision QA assertion "+std::to_string(assertion)+
            " at line "+std::to_string(where.line()));
    };
    auto pending=std::make_unique<Workspace>();
    auto* state=pending.get();
    state->studio_preview_notice=std::move(preview_notice);
    bool file_plan_current = true;
    state->studio_review_check = [&]() -> std::wstring {
        return check_plan(file_plan_current);
    };
    const HWND dialog=create_precision_dialog(studio,std::move(pending));
    try {
        require(GetParent(dialog)==studio && GetAncestor(dialog,GA_ROOT)==studio);
        require((GetWindowLongPtrW(dialog,GWL_STYLE)&WS_CHILD)!=0);
        require((GetWindowLongPtrW(dialog,GWL_STYLE)&(WS_POPUP|WS_CAPTION))==0);
        require((GetWindowLongPtrW(dialog,GWL_EXSTYLE)&WS_EX_CONTROLPARENT)!=0);
        require(IsWindowEnabled(studio)); // Ownership must not turn this modal.
        close_studio_precision_cue_generator(nullptr);
        require(IsWindow(dialog)); // A foreign/absent owner cannot close it.
        require(GetDlgItem(dialog,IDC_PRECISION_CANCEL_LOOKUP)!=nullptr);
        const HWND mapping_actions=GetDlgItem(dialog,IDC_PRECISION_MAPPING_ACTIONS);
        require(mapping_actions && (GetWindowLongPtrW(mapping_actions,GWL_STYLE)&WS_TABSTOP)!=0 &&
            !IsWindowEnabled(mapping_actions) && !capture_precision_mapping_menu(*state));
        SetDlgItemTextW(dialog,IDC_PRECISION_APPLE_LINK,L"Synthetic album");
        const HWND tabs=GetDlgItem(studio,IDC_BATCH_TABS);
        const auto select_tab=[&](int index) {
            TabCtrl_SetCurSel(tabs,index);
            NMHDR notification{tabs,IDC_BATCH_TABS,TCN_SELCHANGE};
            SendMessageW(studio,WM_NOTIFY,IDC_BATCH_TABS,reinterpret_cast<LPARAM>(&notification));
        };
        require(TabCtrl_GetItemCount(tabs)==5);
        select_tab(4);
        require(IsWindowVisible(dialog) && IsWindowVisible(tabs));
        require(!IsWindowVisible(GetDlgItem(studio,IDC_METADATA_TRACK_LIST)));
        require(GetFocus()==GetDlgItem(dialog,IDC_PRECISION_APPLE_LINK));
        // Returning to the original child must refresh parent blockers even
        // with no reviewed CUE, without clearing the user's lookup input.
        select_tab(1);
        file_plan_current=false;
        select_tab(4);
        wchar_t shared_hint[512]{};
        GetDlgItemTextW(dialog,IDC_PRECISION_SOURCE_HINT,shared_hint,512);
        require(std::wstring(shared_hint)==L"BLOCKED: file plan stale; preview again.");
        require(!IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
        select_tab(2);
        file_plan_current=true;
        select_tab(4);
        GetDlgItemTextW(dialog,IDC_PRECISION_SOURCE_HINT,shared_hint,512);
        require(std::wstring(shared_hint)==L"BLOCKED: CUE preview stale or missing; review again.");
        const HWND next=GetNextDlgTabItem(studio,tabs,FALSE);
        require(next && IsChild(dialog,next));
        for (const int page:{0,1,2,3}) {
            select_tab(page);
            require(!IsWindowVisible(dialog) && IsWindowEnabled(studio));
            select_tab(4);
            require(IsWindowVisible(dialog) && studio_precision_cue_view(studio)==dialog);
            wchar_t input[100]{};
            GetDlgItemTextW(dialog,IDC_PRECISION_APPLE_LINK,input,100);
            require(std::wstring(input)==L"Synthetic album");
        }
        // The real embedded tooltip must obey the outer modeless window
        // lifecycle as well as local child events. Check actual native POP
        // messages without opening a network job or changing review state.
        {
            require(state->tooltips && IsWindow(state->tooltips));
            const HWND tip=state->tooltips;
            require((GetWindowLongPtrW(tip,GWL_STYLE)&TTS_ALWAYSTIP)==0);
            require(SendMessageW(tip,TTM_GETDELAYTIME,TTDT_INITIAL,0)==600);
            require(SendMessageW(tip,TTM_GETDELAYTIME,TTDT_RESHOW,0)==200);
            require(SendMessageW(tip,TTM_GETDELAYTIME,TTDT_AUTOPOP,0)==5200);
            PrecisionTooltipQaProbe seen;
            struct TooltipProbeCleanup {
                HWND tip;
                ~TooltipProbeCleanup() {
                    if(IsWindow(tip)) RemoveWindowSubclass(tip,precision_tooltip_qa_probe,74);
                }
            } cleanup{tip};
            require(SetWindowSubclass(tip,precision_tooltip_qa_probe,74,
                reinterpret_cast<DWORD_PTR>(&seen))!=FALSE);
            const auto before_review=state->review_revision,before_action=state->action_revision;
            const auto negative=seen.pops;
            dismiss_studio_precision_cue_tooltips(nullptr);
            dismiss_studio_precision_cue_tooltips(dialog);
            SendMessageW(studio,WM_NULL,0,0);
            SendMessageW(dialog,WM_NULL,0,0);
            require(seen.pops==negative);
            const auto expect_pop=[&](HWND target,UINT message,WPARAM wp) {
                const auto before=seen.pops;
                SendMessageW(target,message,wp,0);
                require(seen.pops>before);
            };
            expect_pop(studio,WM_ACTIVATE,WA_INACTIVE);
            expect_pop(studio,WM_CANCELMODE,0);
            expect_pop(dialog,WM_CANCELMODE,0);
            expect_pop(dialog,WM_SIZE,SIZE_MINIMIZED);
            require(state->review_revision==before_review && state->action_revision==before_action &&
                !state->job && !state->release);
            const auto before_hide=seen.pops;
            select_tab(0);
            require(seen.pops>before_hide && !IsWindowVisible(dialog));
            select_tab(4);
            require(IsWindowVisible(dialog) && state->tooltips==tip);
            wchar_t preserved[100]{};
            GetDlgItemTextW(dialog,IDC_PRECISION_APPLE_LINK,preserved,100);
            require(std::wstring(preserved)==L"Synthetic album");
        }
        // Actual native child control geometry, including the collapsed
        // COMBOBOXINFO item rectangle rather than the dropdown extent.
        const auto require_precision_alignment=[&] {
            const auto field_rect=[&](int id,bool combo) {
                RECT result{};
                const HWND field=GetDlgItem(dialog,id);
                require(field && GetWindowRect(field,&result)!=FALSE);
                if(combo) {
                    COMBOBOXINFO info{}; info.cbSize=sizeof(info);
                    require(GetComboBoxInfo(field,&info)!=FALSE);
                    result=info.rcItem;
                    MapWindowPoints(field,HWND_DESKTOP,reinterpret_cast<POINT*>(&result),2);
                }
                return result;
            };
            const auto middle=[](RECT r) {return r.top+(r.bottom-r.top)/2;};
            const auto edit=field_rect(IDC_PRECISION_APPLE_LINK,false);
            const auto search=field_rect(IDC_PRECISION_SEARCH,false);
            const auto optical=native_edit_padding_for_dpi(4,native_window_dpi(dialog))/2;
            require(std::abs(middle(edit)-middle(search)-optical)<=1 &&
                edit.right<search.left && edit.bottom>edit.top);
            for(const auto& [input,action]:std::array<std::pair<int,int>,3>{{
                    {IDC_PRECISION_ALBUM_RESULTS,IDC_PRECISION_LOOKUP},
                    {IDC_PRECISION_DISC_PICKER,IDC_PRECISION_ASSIGN_DISC},
                    {IDC_PRECISION_MP3_PICKER,IDC_PRECISION_ASSIGN_DISC}}}) {
                const auto a=field_rect(input,true),b=field_rect(action,false);
                require(std::abs(middle(a)-middle(b))<=1 && a.right<b.left);
            }
            for(const auto& [label,input]:std::array<std::pair<int,int>,6>{{
                    {IDC_PRECISION_QUERY_LABEL,IDC_PRECISION_APPLE_LINK},
                    {IDC_PRECISION_ALBUM_LABEL,IDC_PRECISION_ALBUM_RESULTS},
                    {IDC_PRECISION_DISC_LABEL,IDC_PRECISION_DISC_PICKER},
                    {IDC_PRECISION_MP3_LABEL,IDC_PRECISION_MP3_PICKER},
                    {IDC_PRECISION_FILTER_LABEL,IDC_PRECISION_TRACK_FILTER},
                    {IDC_PRECISION_PICKER_LABEL,IDC_PRECISION_TRACK_PICKER}}}) {
                const auto caption=field_rect(label,false);
                const auto field=field_rect(input,input!=IDC_PRECISION_APPLE_LINK);
                require(std::abs(middle(caption)-middle(field))<=1 &&
                    caption.right<=field.left);
            }
        };
        require_precision_alignment();
        RECT original{},pane{},client{},initial_inner{};
        require(GetWindowRect(studio,&original)!=FALSE);
        require(GetClientRect(dialog,&initial_inner)!=FALSE);
        const auto local_bounds=[&](int id) {
            RECT rect{};
            require(GetWindowRect(GetDlgItem(dialog,id),&rect)!=FALSE);
            MapWindowPoints(HWND_DESKTOP,dialog,reinterpret_cast<POINT*>(&rect),2);
            return rect;
        };
        struct StatusPair { int field,action; };
        const std::array<StatusPair,3> status_pairs{{
            {IDC_PRECISION_TRACK_STATUS,IDC_PRECISION_CLEAR_DISC},
            {IDC_PRECISION_OPTIONAL_STATUS,IDC_PRECISION_SAVE_ALL_CUES},
            {IDC_PRECISION_EDITION_CONFIRMED,IDC_PRECISION_COPY_CUE}}};
        std::array<RECT,3> status_fields{},status_actions{};
        for(std::size_t i=0;i<status_pairs.size();++i) {
            status_fields[i]=local_bounds(status_pairs[i].field);
            status_actions[i]=local_bounds(status_pairs[i].action);
            require(status_fields[i].right<=status_actions[i].left);
        }
        const auto layout_review=state->review_revision,layout_action=state->action_revision;
        for (const int delta:{160,0,320,0}) {
            SetWindowPos(studio,nullptr,0,0,original.right-original.left+delta,
                original.bottom-original.top+delta,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
            GetClientRect(studio,&client);
            GetWindowRect(dialog,&pane);
            MapWindowPoints(HWND_DESKTOP,studio,reinterpret_cast<POINT*>(&pane),2);
            require(pane.left>=0 && pane.top>0 && pane.right<=client.right && pane.bottom<=client.bottom);
            RECT button{},inner{};
            GetClientRect(dialog,&inner);
            GetWindowRect(GetDlgItem(dialog,IDCANCEL),&button);
            MapWindowPoints(HWND_DESKTOP,dialog,reinterpret_cast<POINT*>(&button),2);
            require(button.left>=0 && button.top>=0 && button.right<=inner.right && button.bottom<=inner.bottom);
            const auto grown=inner.right-initial_inner.right;
            for(std::size_t i=0;i<status_pairs.size();++i) {
                const auto field=local_bounds(status_pairs[i].field);
                const auto action=local_bounds(status_pairs[i].action);
                require(field.left==status_fields[i].left &&
                    field.right==status_fields[i].right+grown &&
                    action.left==status_actions[i].left+grown &&
                    action.left-field.right==status_actions[i].left-status_fields[i].right);
            }
            require(state->review_revision==layout_review && state->action_revision==layout_action);
            require_precision_alignment();
        }
        // Repeated native re-alignment must be idempotent and not change
        // the search text or keyboard focus.
        const auto focus_before_alignment=GetFocus();
        RECT aligned_before{},aligned_after{};
        GetWindowRect(GetDlgItem(dialog,IDC_PRECISION_APPLE_LINK),&aligned_before);
        align_precision_form(*state);
        align_precision_form(*state);
        GetWindowRect(GetDlgItem(dialog,IDC_PRECISION_APPLE_LINK),&aligned_after);
        require(EqualRect(&aligned_before,&aligned_after)!=FALSE && GetFocus()==focus_before_alignment);
        require_precision_alignment();
        // Only the visible owned CUE child can navigate back. Wrong or
        // absent sender and a delayed hidden child close are inert.
        SendMessageW(studio,kPrecisionCueBackToStudio,0,0);
        SendMessageW(studio,kPrecisionCueBackToStudio,0,reinterpret_cast<LPARAM>(tabs));
        require(IsWindowVisible(dialog) && TabCtrl_GetCurSel(tabs)==4);
        select_tab(1);
        SendMessageW(dialog,WM_CLOSE,0,0);
        require(IsWindow(dialog) && !IsWindowVisible(dialog) && TabCtrl_GetCurSel(tabs)==1);
        select_tab(4);
        // Back navigates in the original parent; it does not discard CUE input.
        SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDCANCEL,BN_CLICKED),
            reinterpret_cast<LPARAM>(GetDlgItem(dialog,IDCANCEL)));
        require(IsWindow(dialog) && !IsWindowVisible(dialog) && TabCtrl_GetCurSel(tabs)==0);
        select_tab(4);
        // Original EDIT -> shared subclass -> original child handler ->
        // existing guarded command. No HTTP worker is started: valid text
        // reaches the original bounded-pool rejection, URLs keep API fences.
        {
            PrecisionKeyboardQaCommands seen;
            struct KeyboardCleanup {
                HWND dialog;
                BYTE saved[256]{};
                bool captured=false;
                bool owns_pool=false;
                ~KeyboardCleanup() {
                    if(captured) SetKeyboardState(saved);
                    if(IsWindow(dialog))
                        RemoveWindowSubclass(dialog,precision_keyboard_qa_probe,73);
                    if(owns_pool) g_lookup_pool.jobs.clear(); // worker-free QA placeholders only
                }
            } cleanup{dialog};
            require(GetKeyboardState(cleanup.saved)!=FALSE);
            cleanup.captured=true;
            BYTE keys[256]{};
            require(SetKeyboardState(keys)!=FALSE);
            require(g_lookup_pool.jobs.empty());
            cleanup.owns_pool=true;
            for(std::size_t i=0;i<djmeta::kPrecisionCueMaxOutstandingLookups;++i)
                g_lookup_pool.jobs.push_back(std::make_shared<LookupJob>());
            require(SetWindowSubclass(dialog,precision_keyboard_qa_probe,73,
                reinterpret_cast<DWORD_PTR>(&seen))!=FALSE);
            const HWND query=GetDlgItem(dialog,IDC_PRECISION_APPLE_LINK);
            DWORD_PTR keyboard_state=0;
            require(GetWindowSubclass(query,native_query_edit_keyboard_proc,1,&keyboard_state)!=FALSE);
            require(keyboard_state==reinterpret_cast<DWORD_PTR>(&state->query_keyboard));
            require(state->tooltips && IsWindow(state->tooltips));
            wchar_t tooltip[512]{};
            TOOLINFOW help{};
            help.cbSize=sizeof(help);
            help.hwnd=dialog;
            help.uId=reinterpret_cast<UINT_PTR>(query);
            help.lpszText=tooltip;
            SendMessageW(state->tooltips,TTM_GETTEXTW,512,reinterpret_cast<LPARAM>(&help));
            require(std::wstring(tooltip).find(L"Enter searches")!=std::wstring::npos);
            require(std::wstring(tooltip).find(L"Escape cancels")!=std::wstring::npos);
            require(std::wstring(tooltip).find(L"IME")!=std::wstring::npos);
            require(SendMessageW(state->tooltips,TTM_GETMAXTIPWIDTH,0,0)==
                MulDiv(360,native_window_dpi(dialog),96));
            for(const auto& [id,marker]:std::array<std::pair<int,const wchar_t*>,4>{{
                    {IDC_PRECISION_SOURCE_HINT,L"not permission to write"},
                    {IDC_PRECISION_TRACK_STATUS,L"assignment progress only"},
                    {IDC_PRECISION_PREVIEW_TEXT,L"not sample-exact"},
                    {IDC_PRECISION_OPTIONAL_STATUS,L"not guessed"}}}) {
                help.uId=reinterpret_cast<UINT_PTR>(GetDlgItem(dialog,id));
                tooltip[0]=L'\0';
                SendMessageW(state->tooltips,TTM_GETTEXTW,512,reinterpret_cast<LPARAM>(&help));
                require(std::wstring_view(tooltip).find(marker)!=std::wstring_view::npos);
            }
            require((SendMessageW(query,WM_GETDLGCODE,VK_RETURN,0)&DLGC_WANTMESSAGE)!=0);
            require((SendMessageW(query,WM_GETDLGCODE,VK_ESCAPE,0)&DLGC_WANTMESSAGE)!=0);
            SendMessageW(query,WM_KEYDOWN,VK_RETURN,0);
            SendMessageW(query,WM_CHAR,L'\r',0);
            wchar_t keyboard_text[2048]{};
            GetDlgItemTextW(dialog,IDC_PRECISION_PREVIEW_TEXT,keyboard_text,2048);
            require(seen.searches==1 && seen.lookups==0 && !state->job);
            require(std::wstring(keyboard_text).find(L"Four Precision CUE catalog lookups")!=std::wstring::npos);
            require(g_lookup_pool.jobs.size()==djmeta::kPrecisionCueMaxOutstandingLookups);
            const auto marker=[&] { show_text(dialog,L"Keyboard no-action marker"); };
            const auto unchanged=[&] {
                GetDlgItemTextW(dialog,IDC_PRECISION_PREVIEW_TEXT,keyboard_text,2048);
                require(std::wstring(keyboard_text)==L"Keyboard no-action marker");
                require(seen.searches==1 && seen.lookups==0 && seen.cancels==0 && !state->job);
            };
            marker();
            EnableWindow(GetDlgItem(dialog,IDC_PRECISION_SEARCH),FALSE);
            SendMessageW(query,WM_KEYDOWN,VK_RETURN,0);
            unchanged();
            EnableWindow(GetDlgItem(dialog,IDC_PRECISION_SEARCH),TRUE);
            SendMessageW(query,WM_IME_STARTCOMPOSITION,0,0);
            require(state->query_keyboard.ime_composing);
            SendMessageW(query,WM_KEYDOWN,VK_RETURN,0);
            SendMessageW(query,WM_KEYDOWN,VK_ESCAPE,0);
            unchanged();
            require(IsWindowVisible(dialog) && TabCtrl_GetCurSel(tabs)==4);
            SendMessageW(query,WM_IME_ENDCOMPOSITION,0,0);
            for(const auto modifier:{VK_CONTROL,VK_SHIFT,VK_MENU}) {
                keys[modifier]=0x80;
                require(SetKeyboardState(keys)!=FALSE);
                SendMessageW(query,WM_KEYDOWN,VK_RETURN,0);
                SendMessageW(query,WM_KEYDOWN,VK_ESCAPE,0);
                unchanged();
                keys[modifier]=0;
            }
            require(SetKeyboardState(keys)!=FALSE);
            SendMessageW(dialog,kNativeQueryKeyMessage,VK_RETURN,
                reinterpret_cast<LPARAM>(GetDlgItem(dialog,IDC_PRECISION_SEARCH)));
            unchanged();
            select_tab(0);
            marker();
            SendMessageW(query,WM_KEYDOWN,VK_RETURN,0);
            SendMessageW(query,WM_KEYDOWN,VK_ESCAPE,0);
            unchanged();
            require(TabCtrl_GetCurSel(tabs)==0 && !IsWindowVisible(dialog));
            select_tab(4);
            SetDlgItemTextW(dialog,IDC_PRECISION_APPLE_LINK,L"https://www.deezer.com/album/123");
            marker();
            EnableWindow(GetDlgItem(dialog,IDC_PRECISION_LOOKUP),FALSE);
            SendMessageW(query,WM_KEYDOWN,VK_RETURN,0);
            unchanged();
            EnableWindow(GetDlgItem(dialog,IDC_PRECISION_LOOKUP),TRUE);
            SendMessageW(query,WM_KEYDOWN,VK_RETURN,0);
            SendMessageW(query,WM_CHAR,L'\r',0);
            GetDlgItemTextW(dialog,IDC_PRECISION_PREVIEW_TEXT,keyboard_text,2048);
            require(seen.searches==1 && seen.lookups==1 && !state->job);
            require(std::wstring(keyboard_text).find(L"no Deezer request was sent")!=std::wstring::npos);
            SetDlgItemTextW(dialog,IDC_PRECISION_APPLE_LINK,L"Synthetic album");
            state->input_revision.begin_request();
            state->job=std::make_shared<LookupJob>();
            update_lookup_ui(*state,true);
            SetFocus(query);
            SendMessageW(query,WM_KEYDOWN,VK_RETURN,0);
            require(state->job && seen.searches==1 && seen.lookups==1);
            EnableWindow(GetDlgItem(dialog,IDC_PRECISION_CANCEL_LOOKUP),FALSE);
            SendMessageW(query,WM_KEYDOWN,VK_ESCAPE,0);
            require(state->job && seen.cancels==0 && IsWindowVisible(dialog));
            EnableWindow(GetDlgItem(dialog,IDC_PRECISION_CANCEL_LOOKUP),TRUE);
            SendMessageW(query,WM_KEYDOWN,VK_ESCAPE,0);
            SendMessageW(query,WM_CHAR,L'\x1b',0);
            require(!state->job && !state->input_revision.request_is_current());
            require(seen.cancels==1 && IsWindowVisible(dialog) && TabCtrl_GetCurSel(tabs)==4);
            SendMessageW(query,WM_KEYDOWN,VK_ESCAPE,0);
            SendMessageW(query,WM_CHAR,L'\x1b',0);
            require(seen.cancels==2 && IsWindow(dialog) && !IsWindowVisible(dialog));
            require(TabCtrl_GetCurSel(tabs)==0);
            select_tab(4);
            // Invalid input stays inside the existing command error boundary;
            // it can never prevent Escape from returning to the main page.
            for(const auto& invalid:std::array<std::wstring,2>{L"",std::wstring(513,L'x')}) {
                SetDlgItemTextW(dialog,IDC_PRECISION_APPLE_LINK,invalid.c_str());
                const auto before=seen.searches;
                SendMessageW(query,WM_KEYDOWN,VK_RETURN,0);
                GetDlgItemTextW(dialog,IDC_PRECISION_PREVIEW_TEXT,keyboard_text,2048);
                require(seen.searches==before+1 && !state->job);
                require(std::wstring(keyboard_text).find(L"up to 512 characters")!=std::wstring::npos);
                SendMessageW(query,WM_KEYDOWN,VK_ESCAPE,0);
                require(IsWindow(dialog) && !IsWindowVisible(dialog) && TabCtrl_GetCurSel(tabs)==0);
                select_tab(4);
            }
            SetDlgItemTextW(dialog,IDC_PRECISION_APPLE_LINK,L"Synthetic album");
        }
        // Original parser -> worker-shaped completion -> actual timer/result
        // HWND. Synthetic JSON only: no HTTP, credentials or provider QA claim.
        {
            const auto publish_catalog=[&](const std::string& json,bool deezer=false) {
                SetDlgItemTextW(dialog,IDC_PRECISION_APPLE_LINK,L"Synthetic album");
                state->lookup_url="Synthetic album";
                reset_disc_controls(*state); clear_search_results(*state); state->deezer_reference.reset();
                state->input_revision.begin_request();
                state->job=std::make_shared<LookupJob>();
                state->job->kind=deezer?PrecisionCueJobKind::DeezerSearch:PrecisionCueJobKind::AppleSearch;
                try {
                    if(deezer) state->job->deezer_reference=djmeta::parse_deezer_precision_cue_album(json,"12345");
                    else state->job->hits=djmeta::parse_apple_precision_cue_album_search(json);
                } catch(const std::exception& error) {state->job->error=error.what();}
                update_lookup_ui(*state,true);
                state->job->ready.store(true);
                SendMessageW(dialog,WM_TIMER,kPollTimer,0);
            };
            const std::string title="Über 東京 Café 👩‍🎤 می‌کس";
            const auto safe_json=std::string(R"({"resultCount":1,"results":[{"wrapperType":"collection","collectionId":12345,"collectionName":")")+
                title+R"(","artistName":"Artist","trackCount":4}]})";
            publish_catalog(safe_json);
            require(!state->job && state->search_hits.size()==1 && state->search_hits[0].title==title);
            const auto combo=GetDlgItem(dialog,IDC_PRECISION_ALBUM_RESULTS);
            const auto expected=from_utf8(title+" / Artist (4 tracks; Apple 12345)");
            const auto length=SendMessageW(combo,CB_GETLBTEXTLEN,0,0);
            require(length==static_cast<LRESULT>(expected.size()));
            std::wstring label(expected.size()+1,L'\0');
            require(SendMessageW(combo,CB_GETLBTEXT,0,reinterpret_cast<LPARAM>(label.data()))==length);
            label.resize(expected.size()); require(label==expected);
            for(const auto* control:{R"(\u202e)",R"(\u0085)"}) {
                // A later poisoned hit must not publish the earlier safe hit.
                const auto poisoned=std::string(R"({"resultCount":2,"results":[{"wrapperType":"collection","collectionId":12345,"collectionName":"Safe","artistName":"Artist","trackCount":4},{"wrapperType":"collection","collectionId":67890,"collectionName":"Unsafe)")+
                    control+R"(","artistName":"Artist","trackCount":4}]})";
                publish_catalog(poisoned);
                require(!state->job && state->search_hits.empty() &&
                        SendMessageW(combo,CB_GETCOUNT,0,0)==0 && !state->reviewed_preview_ready &&
                        SendMessageW(combo,CB_GETCURSEL,0,0)==CB_ERR &&
                        !IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
                wchar_t error[1024]{}; GetDlgItemTextW(dialog,IDC_PRECISION_PREVIEW_TEXT,error,1024);
                require(std::wstring(error).find(L"malformed Unicode or hidden controls")!=std::wstring::npos);
            }
            publish_catalog(R"({"id":12345,"title":"Unsafe\u202e","artist":{"name":"Artist"},"nb_tracks":1,"tracks":{"data":[{"id":1,"title":"Track","artist":{"name":"Artist"},"disk_number":1,"track_position":1,"duration":60}],"total":1}})",true);
            require(!state->job && !state->deezer_reference && state->search_hits.empty() &&
                    SendMessageW(combo,CB_GETCOUNT,0,0)==0 && !state->reviewed_preview_ready);
        }
        // A failed native insertion must publish neither a prefix of visible
        // editions nor a hidden complete model. Retry stays source-ordered.
        {
            const HWND albums=GetDlgItem(dialog,IDC_PRECISION_ALBUM_RESULTS);
            PrecisionCatalogQaInsertionFault fault;
            require(SetWindowSubclass(albums,precision_catalog_qa_insertion_proc,75,
                reinterpret_cast<DWORD_PTR>(&fault))!=FALSE);
            struct RemoveInsertionFault {
                HWND albums;
                ~RemoveInsertionFault() {if(IsWindow(albums)) RemoveWindowSubclass(albums,precision_catalog_qa_insertion_proc,75);}
            } remove_fault{albums};
            const std::string json=R"({"resultCount":2,"results":[{"wrapperType":"collection","collectionId":12345,"collectionName":"First edition","artistName":"Artist","trackCount":4},{"wrapperType":"collection","collectionId":67890,"collectionName":"Second edition","artistName":"Artist","trackCount":5}]})";
            const auto complete=[&](bool deezer) {
                SetDlgItemTextW(dialog,IDC_PRECISION_APPLE_LINK,L"Synthetic album");
                state->lookup_url="Synthetic album";
                reset_disc_controls(*state); clear_search_results(*state); state->deezer_reference.reset();
                state->input_revision.begin_request();
                state->job=std::make_shared<LookupJob>();
                state->job->kind=deezer?PrecisionCueJobKind::DeezerSearch:PrecisionCueJobKind::AppleSearch;
                state->job->hits=djmeta::parse_apple_precision_cue_album_search(json);
                if(deezer) {
                    djmeta::PrecisionCueRelease reference;
                    reference.provider="deezer"; reference.provider_release_id="synthetic-publication-reference";
                    state->job->deezer_reference=std::move(reference); // cached synthetic identity, not API proof
                }
                update_lookup_ui(*state,true);
                state->job->ready.store(true);
                SendMessageW(dialog,WM_TIMER,kPollTimer,0);
            };
            for(const bool deezer:{false,true})
                for(const LRESULT error:std::array<LRESULT,2>{CB_ERR,CB_ERRSPACE})
                    for(const auto fail_at:{std::size_t{1},std::size_t{2}}) {
                        fault={0,fail_at,error}; complete(deezer);
                        require(fault.calls==fail_at && !state->job && state->search_hits.empty() &&
                                state->search_query.empty() && !state->deezer_reference &&
                                SendMessageW(albums,CB_GETCOUNT,0,0)==0 &&
                                SendMessageW(albums,CB_GETCURSEL,0,0)==CB_ERR &&
                                !state->reviewed_preview_ready &&
                                !IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
                        wchar_t error_text[1024]{}; GetDlgItemTextW(dialog,IDC_PRECISION_PREVIEW_TEXT,error_text,1024);
                        require(std::wstring(error_text).find(L"complete Apple candidate list; retry")!=std::wstring::npos);
                        fault={0,0,error}; complete(deezer);
                        require(fault.calls==2 && !state->job && state->search_hits.size()==2 &&
                                state->search_hits[0].collection_id=="12345" && state->search_hits[1].collection_id=="67890" &&
                                state->search_query=="Synthetic album" && state->deezer_reference.has_value()==deezer &&
                                SendMessageW(albums,CB_GETCOUNT,0,0)==2 && !state->reviewed_preview_ready);
                    }
            clear_search_results(*state); state->deezer_reference.reset();
        }
        // A current synthetic search response must populate the real COMBOBOX.
        state->lookup_url="Synthetic album";
        state->input_revision.begin_request();
        state->job=std::make_shared<LookupJob>();
        state->job->kind=PrecisionCueJobKind::AppleSearch;
        state->job->hits.push_back({"123", "Synthetic album", "Synthetic artist", 2});
        state->job->ready.store(true);
        SendMessageW(dialog,WM_TIMER,kPollTimer,0);
        require(!state->job && state->search_hits.size()==1 &&
            SendDlgItemMessageW(dialog,IDC_PRECISION_ALBUM_RESULTS,CB_GETCOUNT,0,0)==1);
        // A real native album combo activates only a selected, current
        // candidate. The original Lookup handler is reached, but its bounded
        // pool rejects before any HTTP worker can be created.
        {
            PrecisionKeyboardQaCommands seen;
            const auto hits=state->search_hits;
            struct AlbumKeyboardCleanup {
                HWND dialog;
                BYTE saved[256]{};
                bool captured=false, owns_pool=false;
                ~AlbumKeyboardCleanup() {
                    if(captured) SetKeyboardState(saved);
                    if(IsWindow(dialog)) RemoveWindowSubclass(dialog,precision_keyboard_qa_probe,74);
                    if(owns_pool) g_lookup_pool.jobs.clear();
                }
            } cleanup{dialog};
            require(GetKeyboardState(cleanup.saved)!=FALSE);
            cleanup.captured=true;
            BYTE keys[256]{};
            require(SetKeyboardState(keys)!=FALSE);
            require(g_lookup_pool.jobs.empty());
            cleanup.owns_pool=true;
            for(std::size_t i=0;i<djmeta::kPrecisionCueMaxOutstandingLookups;++i)
                g_lookup_pool.jobs.push_back(std::make_shared<LookupJob>());
            require(SetWindowSubclass(dialog,precision_keyboard_qa_probe,74,
                reinterpret_cast<DWORD_PTR>(&seen))!=FALSE);
            const HWND albums=GetDlgItem(dialog,IDC_PRECISION_ALBUM_RESULTS);
            DWORD_PTR keyboard_state=0;
            require(GetWindowSubclass(albums,native_query_combo_keyboard_proc,1,&keyboard_state)!=FALSE);
            require(keyboard_state==reinterpret_cast<DWORD_PTR>(&state->album_keyboard));
            wchar_t text[2048]{};
            TOOLINFOW help{};
            help.cbSize=sizeof(help); help.hwnd=dialog;
            help.uId=reinterpret_cast<UINT_PTR>(albums); help.lpszText=text;
            SendMessageW(state->tooltips,TTM_GETTEXTW,2048,reinterpret_cast<LPARAM>(&help));
            require(std::wstring(text).find(L"exact album edition")!=std::wstring::npos);
            require(std::wstring(text).find(L"open list")!=std::wstring::npos);
            SetFocus(albums);
            SendMessageW(albums,CB_SETCURSEL,static_cast<WPARAM>(-1),0);
            SendMessageW(albums,WM_KEYDOWN,VK_RETURN,0);
            require(seen.lookups==0 && !state->job);
            GetDlgItemTextW(dialog,IDC_PRECISION_PREVIEW_TEXT,text,2048);
            require(std::wstring(text).find(L"Choose one exact album candidate")!=std::wstring::npos);
            SendMessageW(albums,CB_SETCURSEL,0,0);
            SendMessageW(albums,WM_KEYDOWN,VK_RETURN,0);
            SendMessageW(albums,WM_CHAR,L'\r',0);
            GetDlgItemTextW(dialog,IDC_PRECISION_PREVIEW_TEXT,text,2048);
            require(seen.lookups==1 && seen.searches==0 && !state->job);
            require(std::wstring(text).find(L"Four Precision CUE catalog lookups")!=std::wstring::npos);
            const auto marker=[&] { show_text(dialog,L"Album keyboard no-action marker"); };
            const auto unchanged=[&] {
                GetDlgItemTextW(dialog,IDC_PRECISION_PREVIEW_TEXT,text,2048);
                require(std::wstring(text)==L"Album keyboard no-action marker");
                require(seen.lookups==1 && seen.searches==0 && seen.cancels==0 && !state->job);
            };
            marker();
            EnableWindow(GetDlgItem(dialog,IDC_PRECISION_LOOKUP),FALSE);
            SendMessageW(albums,WM_KEYDOWN,VK_RETURN,0); unchanged();
            EnableWindow(GetDlgItem(dialog,IDC_PRECISION_LOOKUP),TRUE);
            EnableWindow(albums,FALSE);
            SendMessageW(albums,WM_KEYDOWN,VK_RETURN,0); unchanged();
            EnableWindow(albums,TRUE);
            SendMessageW(albums,WM_IME_STARTCOMPOSITION,0,0);
            SendMessageW(albums,WM_KEYDOWN,VK_RETURN,0);
            SendMessageW(albums,WM_KEYDOWN,VK_ESCAPE,0); unchanged();
            SendMessageW(albums,WM_IME_ENDCOMPOSITION,0,0);
            for(const auto modifier:{VK_CONTROL,VK_SHIFT,VK_MENU}) {
                keys[modifier]=0x80;
                require(SetKeyboardState(keys)!=FALSE);
                SendMessageW(albums,WM_KEYDOWN,VK_RETURN,0);
                SendMessageW(albums,WM_KEYDOWN,VK_ESCAPE,0); unchanged();
                keys[modifier]=0;
            }
            require(SetKeyboardState(keys)!=FALSE);
            for(const auto key:{VK_RETURN,VK_ESCAPE}) {
                SetFocus(albums);
                SendMessageW(albums,CB_SHOWDROPDOWN,TRUE,0);
                require(SendMessageW(albums,CB_GETDROPPEDSTATE,0,0)!=FALSE);
                require((SendMessageW(albums,WM_GETDLGCODE,key,0)&DLGC_WANTMESSAGE)!=0);
                SendMessageW(dialog,kNativeQueryKeyMessage,key,reinterpret_cast<LPARAM>(albums));
                unchanged(); // even a forged parent notification cannot bypass the open list
                SendMessageW(albums,WM_KEYDOWN,key,0);
                SendMessageW(albums,WM_CHAR,key==VK_RETURN?L'\r':L'\x1b',0);
                require(SendMessageW(albums,CB_GETDROPPEDSTATE,0,0)==FALSE);
                unchanged();
                require(IsWindowVisible(dialog) && TabCtrl_GetCurSel(tabs)==4);
            }
            // A stale native projection cannot authorize an arbitrary row.
            SendMessageW(albums,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"Unmapped candidate"));
            SendMessageW(albums,WM_KEYDOWN,VK_RETURN,0);
            require(seen.lookups==1 && !state->job);
            SendMessageW(albums,CB_DELETESTRING,1,0);
            SendMessageW(albums,CB_SETCURSEL,0,0);
            select_tab(0); marker();
            SendMessageW(albums,WM_KEYDOWN,VK_RETURN,0);
            SendMessageW(albums,WM_KEYDOWN,VK_ESCAPE,0); unchanged();
            require(TabCtrl_GetCurSel(tabs)==0 && !IsWindowVisible(dialog));
            select_tab(4);
            state->input_revision.begin_request();
            state->job=std::make_shared<LookupJob>();
            update_lookup_ui(*state,true);
            SendMessageW(albums,WM_KEYDOWN,VK_RETURN,0);
            require(state->job && seen.lookups==1);
            SendMessageW(albums,WM_KEYDOWN,VK_ESCAPE,0);
            SendMessageW(albums,WM_CHAR,L'\x1b',0);
            require(!state->job && seen.cancels==1 && IsWindowVisible(dialog));
            SendMessageW(albums,WM_KEYDOWN,VK_ESCAPE,0);
            require(seen.cancels==2 && !IsWindowVisible(dialog) && TabCtrl_GetCurSel(tabs)==0);
            select_tab(4);
            // Restore the original synthetic response through production publication.
            state->lookup_url="Synthetic album";
            state->input_revision.begin_request();
            state->job=std::make_shared<LookupJob>();
            state->job->kind=PrecisionCueJobKind::AppleSearch;
            state->job->hits=hits;
            state->job->ready.store(true);
            SendMessageW(dialog,WM_TIMER,kPollTimer,0);
            require(!state->job && state->search_hits.size()==hits.size());
        }
        // Candidate changes invalidate the original revision even with equal text.
        state->input_revision.begin_request();
        SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_ALBUM_RESULTS,CBN_SELCHANGE),0);
        require(!state->input_revision.request_is_current());
        state->job=std::make_shared<LookupJob>();
        state->job->kind=PrecisionCueJobKind::AppleSearch;
        state->job->hits.push_back({"999", "Stale album", "Synthetic artist", 2});
        state->job->ready.store(true);
        SendMessageW(dialog,WM_TIMER,kPollTimer,0);
        require(!state->job && state->search_hits.empty());
        require(SendDlgItemMessageW(dialog,IDC_PRECISION_ALBUM_RESULTS,CB_GETCOUNT,0,0)==0);
        state->input_revision.begin_request();
        state->job=std::make_shared<LookupJob>();
        SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_CANCEL_LOOKUP,BN_CLICKED),0);
        require(!state->job && !state->input_revision.request_is_current());
        // Synthetic positive/negative review states through the real HWND.
        // Copy readiness requires actual selected disc evidence; no writer runs.
        state->reviewed_preview_ready=false;
        update_reviewed_actions(*state);
        wchar_t cue_hint[256]{};
        GetDlgItemTextW(dialog,IDC_PRECISION_SOURCE_HINT,cue_hint,256);
        require(std::wstring(cue_hint).find(L"preview stale")!=std::wstring::npos);
        require(!IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
        state->reviewed_preview_ready=true;
        if(state->release) bind_precision_release_review(*state,*state->release);
        CheckDlgButton(dialog,IDC_PRECISION_EDITION_CONFIRMED,BST_CHECKED);
        SendMessageW(dialog,WM_COMMAND,
            MAKEWPARAM(IDC_PRECISION_EDITION_CONFIRMED,BN_CLICKED),0);
        require(!IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
        require(!IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_SAVE_CUE)));
        GetDlgItemTextW(dialog,IDC_PRECISION_SOURCE_HINT,cue_hint,256);
        require(std::wstring(cue_hint)==L"BLOCKED: reviewed edition or source evidence changed; preview again.");
        // Dispatch and controls consume the identical fresh decision.
        const auto reviewed_without_export=current_cue_review_decision(*state);
        require(!reviewed_without_export.copy_ready);
        require(!reviewed_without_export.single_ready && !reviewed_without_export.batch_ready);
        require(!djmeta::precision_cue_native_operation_allowed(
            djmeta::PrecisionCueNativeOperation::CreateExternalSingle));
        require(!djmeta::precision_cue_native_operation_allowed(
            djmeta::PrecisionCueNativeOperation::CreateExternalBatch));
        // Original child preview -> production parent History observer ->
        // actual History mouse/Enter dispatch -> this same live HWND report.
        // Disposable bytes exercise UI identity, not an audio decoder.
        {
            namespace fs=std::filesystem;
            const auto directory=fs::canonical(fs::temp_directory_path()) /
                (L"studio-cue-history-"+std::to_wstring(GetCurrentProcessId())+
                 L"-"+std::to_wstring(GetTickCount64()));
            require(fs::create_directory(directory));
            struct HistoryFixtureCleanup {
                Workspace* model; fs::path directory;
                ~HistoryFixtureCleanup() {
                    reset_disc_controls(*model); model->files.clear();
                    std::error_code ec; fs::remove_all(directory,ec);
                }
            } history_cleanup{state,directory};
            reset_disc_controls(*state);
            LocalFile physical{};
            physical.basename="Synthetic-history.mp3";
            physical.studio_source_index=0;
            physical.duration_ms=60000;
            physical.physical_absolute_path=directory/physical.basename;
            { std::ofstream out(physical.physical_absolute_path,std::ios::binary);
              out<<"synthetic history source bytes"; require(out.good()); }
            const auto source_snapshot=djmeta::precision_cue_external_detail::physical_source_snapshot(
                physical.physical_absolute_path,directory,physical.basename);
            require(source_snapshot.has_value());
            physical.snapshot=*source_snapshot;
            physical.embedded_crosscheck=djmeta::crosscheck_precision_cue_embedded(
                physical.embedded_text,djmeta::inspect_precision_cue_embedded_file(
                    physical.physical_absolute_path,djmeta::PrecisionCueEmbeddedCarrier::Mp3));
            state->files.push_back(physical);
            djmeta::PrecisionCueRelease history_release{};
            history_release.provider="apple";
            history_release.provider_release_id="synthetic-history";
            history_release.album_title="Synthetic history album";
            history_release.album_performer="Synthetic artist";
            history_release.tracks={{1,1,"Synthetic track","Synthetic artist",60000}};
            state->release=history_release;
            initialize_disc_controls(*state);
            const auto history_mapping_status=[&] {
                wchar_t text[128]{};
                GetDlgItemTextW(dialog,IDC_PRECISION_TRACK_STATUS,text,128);
                return std::wstring(text);
            };
            require(history_mapping_status()==L"0/1 discs assigned. Choose and assign MP3s.");
            SendDlgItemMessageW(dialog,IDC_PRECISION_DISC_PICKER,CB_SETCURSEL,0,0);
            SendDlgItemMessageW(dialog,IDC_PRECISION_MP3_PICKER,CB_SETCURSEL,0,0);
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_ASSIGN_DISC,BN_CLICKED),0);
            require(history_mapping_status()==L"1/1 discs assigned. Preview mapping." &&
                !state->reviewed_preview_ready && !IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
            const auto preview_history_report=[&] {
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_PREVIEW_ASSIGNED,BN_CLICKED),0);
                require(state->reviewed_preview_ready && state->history_preview_sequence>0);
                return state->history_preview_sequence;
            };
            const auto first_history_sequence=preview_history_report();
            const HWND track_filter=GetDlgItem(dialog,IDC_PRECISION_TRACK_FILTER);
            const HWND track_picker=GetDlgItem(dialog,IDC_PRECISION_TRACK_PICKER);
            const HWND track_report=GetDlgItem(dialog,IDC_PRECISION_PREVIEW_TEXT);
            const HWND track_table=GetDlgItem(dialog,IDC_PRECISION_TRACK_TABLE);
            // Preserve all original conditions but report each native value
            // if the initial projection cannot be populated.
            const auto table_style=GetWindowLongPtrW(track_table,GWL_STYLE);
            const auto table_extended=SendMessageW(track_table,LVM_GETEXTENDEDLISTVIEWSTYLE,0,0);
            const auto table_rows=SendMessageW(track_table,LVM_GETITEMCOUNT,0,0);
            if(!track_table || !state->track_table_initialized || !IsWindowEnabled(track_table) ||
               !(table_style&WS_TABSTOP) || !(table_extended&LVS_EX_FULLROWSELECT) ||
               table_rows!=1) {
                throw std::runtime_error(std::string("Precision track table first projection: stage=")+
                    state->track_table_stage+" row="+std::to_string(state->track_table_diagnostic_row)+
                    " column="+std::to_string(state->track_table_diagnostic_column)+
                    " hwnd="+std::to_string(track_table!=nullptr)+
                    " initialized="+std::to_string(state->track_table_initialized)+
                    " enabled="+std::to_string(IsWindowEnabled(track_table)!=FALSE)+
                    " tabstop="+std::to_string((table_style&WS_TABSTOP)!=0)+
                    " fullrow="+std::to_string((table_extended&LVS_EX_FULLROWSELECT)!=0)+
                    " rows="+std::to_string(table_rows)+
                    " order="+std::to_string(state->track_view_order.size()));
            }
            require(track_table && IsWindowEnabled(track_table) &&
                (table_style&WS_TABSTOP)!=0 && (table_extended&LVS_EX_FULLROWSELECT)!=0 &&
                table_rows==1);
            // Rebuilding the same nonempty projection must not duplicate
            // rows or change the reviewed model or native identity.
            const auto first_table_cues=state->reviewed_cues;
            rebuild_precision_track_navigation(*state);
            require(SendMessageW(track_table,LVM_GETITEMCOUNT,0,0)==1 &&
                state->track_view_order==std::vector<std::size_t>{0} &&
                state->reviewed_cues==first_table_cues &&
                state->history_preview_sequence==first_history_sequence);
            // The dialog must not veto an ordinary native selection-change
            // notification, including when a projection is being rebuilt.
            NMLISTVIEW changing{};
            changing.hdr.hwndFrom=track_table;
            changing.hdr.idFrom=IDC_PRECISION_TRACK_TABLE;
            changing.hdr.code=LVN_ITEMCHANGING;
            changing.iItem=0; changing.uChanged=LVIF_STATE;
            changing.uNewState=LVIS_SELECTED;
            require(SendMessageW(dialog,WM_NOTIFY,IDC_PRECISION_TRACK_TABLE,
                reinterpret_cast<LPARAM>(&changing))==0);
            state->track_navigation_busy=true;
            const auto busy_result=SendMessageW(dialog,WM_NOTIFY,IDC_PRECISION_TRACK_TABLE,
                reinterpret_cast<LPARAM>(&changing));
            state->track_navigation_busy=false;
            require(busy_result==0);
            const auto track_cell=[&](int row,int column) {
                wchar_t buffer[256]{};
                LVITEMW item{}; item.iSubItem=column; item.pszText=buffer; item.cchTextMax=256;
                SendMessageW(track_table,LVM_GETITEMTEXTW,row,reinterpret_cast<LPARAM>(&item));
                return std::wstring(buffer);
            };
            const auto sort_table=[&](int column) {
                NMLISTVIEW click{}; click.hdr.hwndFrom=track_table;
                click.hdr.idFrom=IDC_PRECISION_TRACK_TABLE; click.hdr.code=LVN_COLUMNCLICK;
                click.iSubItem=column;
                SendMessageW(dialog,WM_NOTIFY,IDC_PRECISION_TRACK_TABLE,reinterpret_cast<LPARAM>(&click));
            };
            const auto select_table=[&](int row) {
                LVITEMW item{}; item.stateMask=LVIS_SELECTED; item.state=0;
                SendMessageW(track_table,LVM_SETITEMSTATE,static_cast<WPARAM>(-1),reinterpret_cast<LPARAM>(&item));
                item.state=LVIS_SELECTED;
                SendMessageW(track_table,LVM_SETITEMSTATE,row,reinterpret_cast<LPARAM>(&item));
            };
            require(track_cell(0,0)==L"1" && track_cell(0,2)==L"00:00:00" &&
                track_cell(0,7)==L"No reference");
            require(state->structured_review && state->structured_review->rows.size()==1);
            const auto first_cells=precision_track_cells(state->structured_review->rows.front());
            for(int col=0;col<kPrecisionTrackColumns;++col)
                require(track_cell(0,col)==first_cells[col]);
            LVITEMW stored_identity{};
            stored_identity.mask=LVIF_PARAM;
            stored_identity.iItem=0;
            require(SendMessageW(track_table,LVM_GETITEMW,0,
                reinterpret_cast<LPARAM>(&stored_identity))!=0 && stored_identity.lParam==0);
            require(track_filter && track_picker &&
                (GetWindowLongPtrW(track_filter,GWL_STYLE)&WS_TABSTOP)!=0 &&
                (GetWindowLongPtrW(track_picker,GWL_STYLE)&WS_TABSTOP)!=0 &&
                IsWindowEnabled(track_filter) && IsWindowEnabled(track_picker));
            const auto filter_tracks=[&](int mode) {
                SendMessageW(track_filter,CB_SETCURSEL,static_cast<WPARAM>(mode),0);
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_TRACK_FILTER,CBN_SELCHANGE),
                    reinterpret_cast<LPARAM>(track_filter));
            };
            const auto jump_track=[&](std::size_t selection,std::size_t expected_row) {
                require(SendMessageW(track_picker,CB_SETCURSEL,selection,0)==static_cast<LRESULT>(selection));
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_TRACK_PICKER,CBN_SELCHANGE),
                    reinterpret_cast<LPARAM>(track_picker));
                DWORD start=0,end=0;
                SendMessageW(track_report,EM_GETSEL,reinterpret_cast<WPARAM>(&start),reinterpret_cast<LPARAM>(&end));
                require(expected_row<state->track_report_positions.size() &&
                    start==state->track_report_positions[expected_row] && end==start);
            };
            require(SendMessageW(track_filter,CB_GETCOUNT,0,0)==6);
            require(state->track_view_order==std::vector<std::size_t>{0});
            filter_tracks(4);
            require(state->track_view_order.empty() && !IsWindowEnabled(track_table));
            filter_tracks(5);
            require(state->track_view_order.empty() && !IsWindowEnabled(track_table));
            filter_tracks(0);
            // Exercise the real table's visual profile without persisting
            // any review evidence. Restore the exact previous cfg afterwards.
            const auto prior_grid_cfg=load_precision_track_grid_layout();
            const auto original_grid=capture_precision_track_grid(*state);
            require(original_grid.has_value());
            const auto table_dpi=native_window_dpi(track_table);
            auto custom_order=original_grid->order;
            std::swap(custom_order[1],custom_order[2]);
            require(SendMessageW(track_table,LVM_SETCOLUMNORDERARRAY,kPrecisionTrackColumns,
                reinterpret_cast<LPARAM>(custom_order.data()))!=0);
            require(SendMessageW(track_table,LVM_SETCOLUMNWIDTH,1,MulDiv(240,table_dpi,96))!=0);
            sort_table(3);
            const auto captured=capture_precision_track_grid(*state);
            require(captured && captured->order==custom_order && captured->widths[1]==240 &&
                captured->sort_column==3 && !captured->sort_descending);
            store_precision_track_grid_layout(*captured);
            const auto restored=load_precision_track_grid_layout();
            store_precision_track_grid_layout(prior_grid_cfg);
            require(restored.order==captured->order && restored.widths==captured->widths &&
                restored.sort_column==3 && !restored.sort_descending && restored.visible_mask==255u);
            require(SendMessageW(track_table,LVM_SETCOLUMNORDERARRAY,kPrecisionTrackColumns,
                reinterpret_cast<LPARAM>(original_grid->order.data()))!=0);
            require(SendMessageW(track_table,LVM_SETCOLUMNWIDTH,1,MulDiv(original_grid->widths[1],table_dpi,96))!=0);
            filter_tracks(0);
            require(state->reviewed_cues==first_table_cues &&
                state->history_preview_sequence==first_history_sequence);
            filter_tracks(2); // No actual reference is not an observed reference conflict.
            require(state->track_view_order.empty() && !IsWindowEnabled(track_picker) &&
                !IsWindowEnabled(track_table) && SendMessageW(track_table,LVM_GETITEMCOUNT,0,0)==0);
            filter_tracks(3);
            require(state->track_view_order==std::vector<std::size_t>{0} && IsWindowEnabled(track_picker));
            jump_track(1,0);
            filter_tracks(0);
            require(state->history_preview_sequence==first_history_sequence &&
                IsDlgButtonChecked(dialog,IDC_PRECISION_EDITION_CONFIRMED)==BST_UNCHECKED &&
                !IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
            // The actual parent audit receives a source-bound advisory row
            // before edition confirmation; it cannot enable Copy or Save.
            require(audit_qa().find(L"Precision CUE source #1 / disc 1: 1 tracks; REVIEW required; reference not provided 1")!=std::wstring::npos &&
                    !IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
            require(state->structured_review.has_value() &&
                    state->structured_review->state==djmeta::PrecisionCueStudioHandoffState::RowsRequireReview &&
                    state->structured_review->rows.size()==1);
            const auto& structured_row=state->structured_review->rows.front();
            require(structured_row.provider=="apple" && structured_row.corroborating_provider.empty() &&
                    structured_row.physical_selection_index==0 && structured_row.catalog_track_duration_ms==60000 &&
                    structured_row.reference_state==djmeta::PrecisionCueStudioReferenceState::NotProvided);
            require(state->disc_report_text.find(L"STRUCTURED TRACK REVIEW")!=std::wstring::npos &&
                    state->disc_report_text.find(L"Apple catalog duration 60000 ms")!=std::wstring::npos &&
                    state->disc_report_text.find(L"Captured reference: not supplied")!=std::wstring::npos);
            const auto audit_status=[&](std::wstring_view expected) {
                const auto status=studio_precision_cue_audit_summary(studio);
                require(status==expected);
                require(audit_qa().find(status)!=std::wstring::npos);
                require(status.find(L"Synthetic")==std::wstring::npos);
            };
            const std::wstring_view blocked_audit=L"Precision CUE: blocked or not confirmed; inspect the Precision CUE tab.";
            const std::wstring_view ready_audit=L"Precision CUE: all disc postimages verified; read-only.";
            audit_status(blocked_audit);
            require(studio_precision_cue_audit_summary(nullptr)==L"Precision CUE: no active preview.");
            const auto history_cues=state->reviewed_cues;
            const auto history_mapping=state->reviewed_mapping;
            const auto history_report=state->disc_report_text;
            history_qa(first_history_sequence,true);
            require(GetFocus()==GetDlgItem(dialog,IDC_PRECISION_PREVIEW_TEXT) &&
                    state->reviewed_cues==history_cues && state->reviewed_mapping==history_mapping &&
                    state->disc_report_text==history_report);
            require(IsDlgButtonChecked(dialog,IDC_PRECISION_EDITION_CONFIRMED)==BST_UNCHECKED);
            require(!studio_precision_cue_history_view(nullptr,first_history_sequence));
            CheckDlgButton(dialog,IDC_PRECISION_EDITION_CONFIRMED,BST_CHECKED);
            update_reviewed_actions(*state);
            require(IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
            history_qa(first_history_sequence,true);
            filter_tracks(1); jump_track(1,0); filter_tracks(0);
            require(IsDlgButtonChecked(dialog,IDC_PRECISION_EDITION_CONFIRMED)==BST_CHECKED &&
                    IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)) &&
                    state->history_preview_sequence==first_history_sequence && state->reviewed_cues==history_cues &&
                    state->disc_report_text==history_report);
            select_tab(2); // Audit is read while the CUE child is hidden.
            audit_status(ready_audit);
            require(audit_qa().find(L"Precision CUE structured review: 1 track rows, 1 physical sources; REVIEW required")!=std::wstring::npos);
            ++state->files[0].duration_ms;
            const auto stale_structured=audit_qa();
            require(stale_structured.find(L"Precision CUE structured review: stale or unavailable")!=std::wstring::npos &&
                    stale_structured.find(L"Precision CUE source #")==std::wstring::npos);
            --state->files[0].duration_ms;
            {
                // The actual CUE callback reenters the parent File locations
                // command. Even a same-filter rebuild retires the old audit.
                const auto original_check=state->studio_review_check;
                bool rebuilt=false, blocked=false;
                state->studio_review_check=[&]() -> std::wstring {
                    if(!rebuilt) {
                        rebuilt=true;
                        SendMessageW(studio,WM_COMMAND,MAKEWPARAM(IDC_BATCH_LOCATION_FILTER,CBN_SELCHANGE),
                            reinterpret_cast<LPARAM>(GetDlgItem(studio,IDC_BATCH_LOCATION_FILTER)));
                    }
                    return original_check();
                };
                try { (void)audit_qa(); }
                catch(const std::invalid_argument& error) {
                    blocked=std::string_view(error.what())=="Workflow audit changed during validation; retry.";
                }
                state->studio_review_check=original_check;
                require(rebuilt && blocked && state->reviewed_preview_ready &&
                    state->history_preview_sequence==first_history_sequence && state->reviewed_cues==history_cues);
                audit_status(ready_audit); // Fresh audit succeeds without a new CUE preview.
            }
            require(!IsWindowVisible(dialog) && state->reviewed_cues==history_cues);
            file_plan_current=false;
            audit_status(blocked_audit);
            require(audit_qa().find(L"Precision CUE source #")==std::wstring::npos);
            file_plan_current=true;
            select_tab(4);
            audit_status(ready_audit);
            // Positive native Copy uses the current exact release, canonical
            // plan and assigned physical source; no external CUE is created.
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_COPY_CUE,BN_CLICKED),0);
            require(precision_qa_clipboard_text(dialog)==from_utf8(history_cues[0]));
            // A denied external creation is not a review failure. Even the
            // queued original command must retain the actual report and CUE.
            const auto operation_revision=state->review_revision,operation_action=state->action_revision;
            const auto report_before_failure=state->disc_report_text;
            const auto projection_before_failure=state->track_view_order;
            const auto assert_review_retained=[&] {
                require(state->review_revision==operation_revision &&
                    state->reviewed_preview_ready && state->structured_review &&
                    state->history_preview_sequence==first_history_sequence &&
                    state->reviewed_cues==history_cues &&
                    state->disc_report_text==report_before_failure &&
                    state->track_view_order==projection_before_failure &&
                    IsDlgButtonChecked(dialog,IDC_PRECISION_EDITION_CONFIRMED)==BST_CHECKED &&
                    IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)) &&
                    !IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_SAVE_CUE)) &&
                    !IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_SAVE_ALL_CUES)));
                std::wstring actual(report_before_failure.size()+1,L'\0');
                require(GetDlgItemTextW(dialog,IDC_PRECISION_PREVIEW_TEXT,actual.data(),
                    static_cast<int>(actual.size()))==report_before_failure.size());
                actual.resize(report_before_failure.size());
                require(actual==report_before_failure);
            };
            for(const int id:{IDC_PRECISION_SAVE_CUE,IDC_PRECISION_SAVE_ALL_CUES}) {
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(id,BN_CLICKED),0);
                assert_review_retained();
                wchar_t failure[512]{};
                GetDlgItemTextW(dialog,IDC_PRECISION_SOURCE_HINT,failure,512);
                require(std::wstring_view(failure).find(L"Create blocked: ")==0 &&
                    std::wstring_view(failure).find(L"locked pending separate owner")!=std::wstring_view::npos);
                require(precision_qa_clipboard_text(dialog)==from_utf8(history_cues[0]));
            }
            // Inject only an operation-failure result at its production
            // presentation boundary; actual clipboard contention is tested
            // separately by the shared bounded acquisition contract.
            show_precision_operation_failure(*state,operation_revision,operation_action,true,
                L"Copy failed: ","Synthetic clipboard contention");
            assert_review_retained();
            wchar_t operation_hint[512]{};
            GetDlgItemTextW(dialog,IDC_PRECISION_SOURCE_HINT,operation_hint,512);
            require(std::wstring_view(operation_hint)==L"Copy failed: Synthetic clipboard contention");
            CheckDlgButton(dialog,IDC_PRECISION_EDITION_CONFIRMED,BST_UNCHECKED);
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_EDITION_CONFIRMED,BN_CLICKED),0);
            show_precision_operation_failure(*state,operation_revision,operation_action,true,
                L"Copy failed: ","Obsolete operation");
            GetDlgItemTextW(dialog,IDC_PRECISION_SOURCE_HINT,operation_hint,512);
            require(std::wstring_view(operation_hint)==L"BLOCKED: confirm the reviewed edition and disc mapping." &&
                state->history_preview_sequence==first_history_sequence && state->reviewed_cues==history_cues);
            CheckDlgButton(dialog,IDC_PRECISION_EDITION_CONFIRMED,BST_CHECKED);
            update_reviewed_actions(*state);
            // Real previous-owner notification during EmptyClipboard:
            // a duplicate Copy is ignored; revoked consent publishes no CUE.
            for(const bool revoke:{false,true}) {
                native_copy_audit_text_to_clipboard(studio,L"Synthetic previous clipboard owner");
                require(GetClipboardOwner()==studio);
                PrecisionClipboardQaReentry probe{dialog,revoke,0};
                require(SetWindowSubclass(studio,precision_clipboard_qa_reentry,80,
                    reinterpret_cast<DWORD_PTR>(&probe))!=FALSE);
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_COPY_CUE,BN_CLICKED),0);
                RemoveWindowSubclass(studio,precision_clipboard_qa_reentry,80);
                require(probe.calls==1 && !state->copying_cue &&
                    state->reviewed_preview_ready && state->reviewed_cues==history_cues);
                if(revoke) {
                    require(!IsClipboardFormatAvailable(CF_UNICODETEXT) &&
                        !IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
                    CheckDlgButton(dialog,IDC_PRECISION_EDITION_CONFIRMED,BST_CHECKED);
                    update_reviewed_actions(*state);
                    SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_COPY_CUE,BN_CLICKED),0);
                }
                require(precision_qa_clipboard_text(dialog)==from_utf8(history_cues[0]));
            }
            {
                // Audit the actual dialog's detached reviewed plan. A corrupt
                // sub-frame origin is invalid, even if INDEX remains 00:00:00.
                require(state->reviewed_exports.size()==1 && state->reviewed_exports[0]);
                const auto reviewed=state->reviewed_exports[0]->request.plan;
                std::vector<djmeta::PrecisionCueReferenceBoundary> reference;
                for(const auto& boundary:reviewed.boundaries)
                    reference.push_back({boundary.track_number,boundary.cue_frame});
                require(djmeta::audit_precision_cue_boundaries(reviewed,reference).state==
                        djmeta::PrecisionCueAuditState::ExactFrames);
                for(std::int64_t start_ms=1;start_ms<=6;++start_ms) {
                    auto shifted=reviewed; shifted.boundaries[0].elapsed_ms=start_ms;
                    const auto audit=djmeta::audit_precision_cue_boundaries(shifted,reference);
                    require(audit.state==djmeta::PrecisionCueAuditState::Rejected && audit.differences.empty() &&
                            audit.exact_count==0 && audit.within_one_frame_count==0 && audit.review_count==0);
                }
                require(state->reviewed_cues==history_cues && current_cue_review_decision(*state).copy_ready &&
                        precision_qa_clipboard_text(dialog)==from_utf8(history_cues[0]));
            }
            TOOLINFOW release_copy_help{}; wchar_t release_copy_tip[512]{};
            release_copy_help.cbSize=sizeof(release_copy_help); release_copy_help.hwnd=dialog;
            release_copy_help.uId=reinterpret_cast<UINT_PTR>(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE));
            release_copy_help.lpszText=release_copy_tip;
            SendMessageW(state->tooltips,TTM_GETTEXTW,512,reinterpret_cast<LPARAM>(&release_copy_help));
            require(std::wstring(release_copy_tip).find(L"tracklist")!=std::wstring::npos &&
                    std::wstring(release_copy_tip).find(L"Preview again")!=std::wstring::npos);
            {
                // Synthetic long captured duration, not a decoded long MP3.
                // Exercise actual assigned Preview and Copy under a grouped
                // host locale, then revalidate after that locale is restored.
                struct RestoreNumericLocale {
                    std::locale previous=std::locale();
                    ~RestoreNumericLocale() { std::locale::global(previous); }
                } numeric_locale;
                state->files[0].duration_ms=60001000;
                state->release->tracks={{1,1,"Long synthetic opening","Synthetic artist",60000000},
                                        {1,2,"Synthetic finale","Synthetic artist",1000}};
                std::locale::global(std::locale(std::locale::classic(),new PrecisionQaGroupedNumbers));
                (void)preview_history_report();
                require(state->reviewed_cues.size()==1 &&
                        state->reviewed_cues[0].find("INDEX 01 1000:00:00")!=std::string::npos &&
                        state->reviewed_cues[0].find("1.000:")==std::string::npos &&
                        IsDlgButtonChecked(dialog,IDC_PRECISION_EDITION_CONFIRMED)==BST_UNCHECKED &&
                        !IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
                const auto locale_cue=state->reviewed_cues[0];
                CheckDlgButton(dialog,IDC_PRECISION_EDITION_CONFIRMED,BST_CHECKED);
                update_reviewed_actions(*state);
                require(IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_COPY_CUE,BN_CLICKED),0);
                require(precision_qa_clipboard_text(dialog)==from_utf8(locale_cue));
                std::locale::global(numeric_locale.previous);
                update_reviewed_actions(*state);
                require(state->reviewed_preview_ready && state->reviewed_cues[0]==locale_cue &&
                        IsDlgButtonChecked(dialog,IDC_PRECISION_EDITION_CONFIRMED)==BST_CHECKED &&
                        IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
                require(!fs::exists(directory/"Synthetic-history.cue"));
                std::ifstream source_bytes(physical.physical_absolute_path,std::ios::binary);
                require(std::string(std::istreambuf_iterator<char>(source_bytes),std::istreambuf_iterator<char>())==
                        "synthetic history source bytes");
                state->files[0].duration_ms=physical.duration_ms;
                state->release=history_release;
                (void)preview_history_report(); // New plan never inherits confirmation.
                require(IsDlgButtonChecked(dialog,IDC_PRECISION_EDITION_CONFIRMED)==BST_UNCHECKED);
            }
            const std::array<std::function<void()>,4> edition_changes{{
                [&]{state->release->provider_release_id+="-other";},
                [&]{++state->release->tracks[0].duration_ms;},
                [&]{state->release->tracks[0].title+=" other mix";},
                [&]{state->deezer_reference=history_release; state->deezer_reference->provider="deezer";}
            }};
            for(const auto& change:edition_changes) {
                select_tab(4);
                const auto changed_sequence=preview_history_report();
                CheckDlgButton(dialog,IDC_PRECISION_EDITION_CONFIRMED,BST_CHECKED);
                update_reviewed_actions(*state);
                require(IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
                native_copy_audit_text_to_clipboard(dialog,L"Synthetic edition clipboard marker");
                change(); update_reviewed_actions(*state);
                require(!state->reviewed_preview_ready && state->history_preview_sequence==0 &&
                        !state->reviewed_release && !state->structured_review && state->reviewed_cues.empty() &&
                        IsDlgButtonChecked(dialog,IDC_PRECISION_EDITION_CONFIRMED)==BST_UNCHECKED &&
                        !IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)) &&
                        !IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_SAVE_CUE)));
                const auto edition_block=current_cue_review_decision(*state).reason;
                require(edition_block==L"BLOCKED: reviewed edition or source evidence changed; preview again.");
                state->release=history_release; state->deezer_reference.reset();
                update_reviewed_actions(*state);
                require(!current_cue_review_decision(*state).copy_ready); // changing back is not review
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_COPY_CUE,BN_CLICKED),0);
                require(precision_qa_clipboard_text(dialog)==L"Synthetic edition clipboard marker");
                history_qa(changed_sequence,false);
            }
            // History may inspect an unconfirmed current report, but cannot
            // reopen one whose edition facts changed after preview.
            select_tab(4);
            const auto unconfirmed_sequence=preview_history_report();
            require(IsDlgButtonChecked(dialog,IDC_PRECISION_EDITION_CONFIRMED)==BST_UNCHECKED);
            state->release->album_title+=" changed";
            history_qa(unconfirmed_sequence,false);
            require(!state->reviewed_preview_ready && state->history_preview_sequence==0);
            state->release=history_release;
            select_tab(4);
            const auto forged_sequence=preview_history_report();
            CheckDlgButton(dialog,IDC_PRECISION_EDITION_CONFIRMED,BST_CHECKED);
            update_reviewed_actions(*state);
            native_copy_audit_text_to_clipboard(dialog,L"Synthetic plan clipboard marker");
            djmeta::PrecisionCueDisc forged_disc;
            forged_disc.album_title=history_release.album_title;
            forged_disc.album_performer=history_release.album_performer;
            forged_disc.audio_file_basename=physical.basename;
            forged_disc.tracks={{"Different track",history_release.album_performer,60000}};
            const auto forged_plan=djmeta::make_precision_cue(forged_disc);
            require(djmeta::plan_precision_cue_external_export(forged_plan,physical.basename).eligible);
            {
                auto& forged_request=state->reviewed_exports[0]->request;
                forged_request.plan=forged_plan;
                forged_request.reviewed_cue_sha256=djmeta::precision_cue_sha256(forged_plan.external_cue_utf8);
                state->reviewed_cues[0]=forged_plan.external_cue_utf8;
            }
            update_reviewed_actions(*state);
            require(!state->reviewed_preview_ready && state->history_preview_sequence==0 &&
                    current_cue_review_decision(*state).reason==
                        L"BLOCKED: reviewed CUE no longer matches the edition; preview again.");
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_COPY_CUE,BN_CLICKED),0);
            require(precision_qa_clipboard_text(dialog)==L"Synthetic plan clipboard marker");
            history_qa(forged_sequence,false);
            // Continue the existing parent/source/target regressions from a
            // freshly rebuilt report, never by resurrecting an old approval.
            select_tab(4); (void)preview_history_report();
            CheckDlgButton(dialog,IDC_PRECISION_EDITION_CONFIRMED,BST_CHECKED);
            update_reviewed_actions(*state);
            require(IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
            file_plan_current=false;
            history_qa(state->history_preview_sequence,false);
            require(!state->reviewed_preview_ready && state->history_preview_sequence==0 &&
                    IsDlgButtonChecked(dialog,IDC_PRECISION_EDITION_CONFIRMED)==BST_UNCHECKED);
            file_plan_current=true;
            auto second_history_sequence=preview_history_report();
            require(second_history_sequence>first_history_sequence);
            history_qa(first_history_sequence,false); // older event never substitutes a newer report
            require(state->reviewed_preview_ready && state->history_preview_sequence==second_history_sequence &&
                    IsDlgButtonChecked(dialog,IDC_PRECISION_EDITION_CONFIRMED)==BST_UNCHECKED);
            history_qa(second_history_sequence,true);
            // A new preview inside the original control call supersedes
            // the old History navigation without destroying the new report.
            for(const UINT trigger:{static_cast<UINT>(CB_GETCOUNT),static_cast<UINT>(EM_SETSEL)}) {
                const HWND target=GetDlgItem(dialog,trigger==CB_GETCOUNT?IDC_PRECISION_DISC_PICKER:IDC_PRECISION_PREVIEW_TEXT);
                PrecisionNavigationQaReentry probe{dialog,trigger,false};
                require(SetWindowSubclass(target,precision_navigation_qa_reentry,79,
                    reinterpret_cast<DWORD_PTR>(&probe))!=FALSE);
                const auto old_sequence=second_history_sequence;
                const auto result=studio_precision_cue_history_view(studio,old_sequence);
                RemoveWindowSubclass(target,precision_navigation_qa_reentry,79);
                require(probe.fired && !result && state->reviewed_preview_ready &&
                    state->history_preview_sequence>old_sequence && !state->disc_report_text.empty());
                second_history_sequence=state->history_preview_sequence;
                require(studio_precision_cue_history_view(studio,second_history_sequence)==dialog);
            }
            const auto cue_target=directory/"Synthetic-history.cue";
            { std::ofstream out(cue_target,std::ios::binary); out<<"synthetic existing target"; require(out.good()); }
            CheckDlgButton(dialog,IDC_PRECISION_EDITION_CONFIRMED,BST_CHECKED);
            history_qa(second_history_sequence,false);
            require(!state->reviewed_preview_ready && state->history_preview_sequence==0 &&
                    IsDlgButtonChecked(dialog,IDC_PRECISION_EDITION_CONFIRMED)==BST_UNCHECKED);
            require(fs::remove(cue_target));
            // The same native preview consumes a real observed sibling CUE,
            // not a fabricated provider reference. Extra structure stays REVIEW.
            {
                const auto clean=preview_history_report();
                auto reference=state->reviewed_cues.front();
                const auto index=reference.find("    INDEX 01");
                require(index!=std::string::npos);
                reference.insert(index,"    PREGAP 00:01:00\n");
                { std::ofstream out(cue_target,std::ios::binary); out<<reference; require(out.good()); }
                const auto compared=preview_history_report();
                require(compared>clean && state->structured_review &&
                        state->structured_review->rows.size()==1 &&
                        state->structured_review->rows[0].reference_state==djmeta::PrecisionCueStudioReferenceState::ReviewRequired &&
                        state->structured_review->rows[0].reference_track_structure &&
                        state->structured_review->rows[0].reference_track_structure->pregap_frames==75 &&
                        state->disc_report_text.find(L"PREGAP: 75 frame(s)")!=std::wstring::npos);
                require(!IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_SAVE_CUE)));
                const auto reference_audit=audit_qa();
                require(reference_audit.find(L"Precision CUE source #1 / disc 1: 1 tracks; REVIEW required")!=std::wstring::npos &&
                        reference_audit.find(L"structure review 1")!=std::wstring::npos);
                // Replace the same sibling with different reference bytes.
                { std::ofstream out(cue_target,std::ios::binary|std::ios::app); out<<"REM changed\n"; require(out.good()); }
                const auto changed_reference=audit_qa();
                require(changed_reference.find(L"Precision CUE structured review: stale or unavailable")!=std::wstring::npos &&
                        changed_reference.find(L"Precision CUE source #")==std::wstring::npos);
                require(fs::remove(cue_target));
            }
            // Real two-track sibling with a displaced second start. The
            // reference filter/sort is a native view, not another CUE plan.
            {
                state->release->tracks={{1,1,"First track","Synthetic artist",30000},
                                        {1,2,"Second track","Synthetic artist",30000}};
                const auto clean=preview_history_report();
                auto reference=state->reviewed_cues.front();
                const auto marker=reference.find("INDEX 01 00:30:00");
                require(marker!=std::string::npos);
                reference.replace(marker,std::string("INDEX 01 00:30:00").size(),"INDEX 01 00:30:03");
                {std::ofstream out(cue_target,std::ios::binary); out<<reference; require(out.good());}
                const auto compared=preview_history_report();
                const auto bytes=state->reviewed_cues;
                const auto report_text=state->disc_report_text;
                require(compared>clean && state->structured_review &&
                    state->structured_review->rows.size()==2 &&
                    state->structured_review->rows[0].reference_state==djmeta::PrecisionCueStudioReferenceState::ExactFrameNotAudioProof &&
                    state->structured_review->rows[1].reference_state==djmeta::PrecisionCueStudioReferenceState::ReviewRequired);
                filter_tracks(0);
                require(state->track_view_order==std::vector<std::size_t>({0,1}));
                require(SendMessageW(track_table,LVM_GETITEMCOUNT,0,0)==2 &&
                    track_cell(0,7)==L"Exact frame" && track_cell(1,7)==L"REVIEW");
                sort_table(7);
                require(state->track_view_order==std::vector<std::size_t>({1,0}) && track_cell(0,0)==L"2");
                select_table(0);
                DWORD table_start=0,table_end=0;
                SendMessageW(track_report,EM_GETSEL,reinterpret_cast<WPARAM>(&table_start),reinterpret_cast<LPARAM>(&table_end));
                require(table_start==state->track_report_positions[1] && table_end==table_start &&
                    SendMessageW(track_picker,CB_GETCURSEL,0,0)==1);
                sort_table(7);
                require(state->track_view_order==std::vector<std::size_t>({0,1}) &&
                    SendMessageW(track_picker,CB_GETCURSEL,0,0)==2 &&
                    SendMessageW(track_table,LVM_GETNEXTITEM,static_cast<WPARAM>(-1),LVNI_SELECTED)==1);
                SendMessageW(track_report,EM_GETSEL,reinterpret_cast<WPARAM>(&table_start),reinterpret_cast<LPARAM>(&table_end));
                require(table_start==state->track_report_positions[1] && table_end==table_start);
                sort_table(2);
                require(state->track_view_order==std::vector<std::size_t>({0,1}));
                sort_table(2);
                require(state->track_view_order==std::vector<std::size_t>({1,0}));
                filter_tracks(1);
                require(state->track_view_order==std::vector<std::size_t>({1,0}) &&
                    SendMessageW(track_picker,CB_GETCURSEL,0,0)==1 &&
                    SendMessageW(track_table,LVM_GETNEXTITEM,static_cast<WPARAM>(-1),LVNI_SELECTED)==0);
                jump_track(1,1); jump_track(2,0);
                filter_tracks(2);
                require(state->track_view_order==std::vector<std::size_t>{1} &&
                    SendMessageW(track_picker,CB_GETCURSEL,0,0)==0 &&
                    SendMessageW(track_table,LVM_GETNEXTITEM,static_cast<WPARAM>(-1),LVNI_SELECTED)==-1);
                SendMessageW(track_report,EM_GETSEL,reinterpret_cast<WPARAM>(&table_start),reinterpret_cast<LPARAM>(&table_end));
                require(table_start==state->disc_report_positions[0] && table_end==table_start);
                wchar_t track_status[128]{};
                GetDlgItemTextW(dialog,IDC_PRECISION_TRACK_STATUS,track_status,128);
                require(std::wstring_view(track_status)==L"Showing 1 of 2 tracks on this disc.");
                jump_track(1,1);
                filter_tracks(3);
                require(state->track_view_order.empty() && !IsWindowEnabled(track_picker));
                GetDlgItemTextW(dialog,IDC_PRECISION_TRACK_STATUS,track_status,128);
                require(std::wstring_view(track_status)==L"Showing 0 of 2 tracks on this disc.");
                filter_tracks(0);
                require(state->reviewed_cues==bytes && state->disc_report_text==report_text &&
                    state->history_preview_sequence==compared &&
                    IsDlgButtonChecked(dialog,IDC_PRECISION_EDITION_CONFIRMED)==BST_UNCHECKED &&
                    !IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_SAVE_CUE)));
                // The native table cannot navigate a tampered identity either.
                LVITEMW wrong_identity{}; wrong_identity.mask=LVIF_PARAM;
                wrong_identity.iItem=0; wrong_identity.lParam=1;
                require(SendMessageW(track_table,LVM_SETITEMW,0,reinterpret_cast<LPARAM>(&wrong_identity))!=0);
                select_table(0);
                require(!state->reviewed_preview_ready && !IsWindowEnabled(track_table) &&
                    SendMessageW(track_table,LVM_GETITEMCOUNT,0,0)==0);
                (void)preview_history_report();
                filter_tracks(0);
                // Tampered item data cannot navigate a different structured row.
                SendMessageW(track_picker,CB_SETITEMDATA,1,1);
                SendMessageW(track_picker,CB_SETCURSEL,1,0);
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_TRACK_PICKER,CBN_SELCHANGE),
                    reinterpret_cast<LPARAM>(track_picker));
                require(!state->reviewed_preview_ready && state->track_view_order.empty() &&
                    state->track_report_positions.empty() && !IsWindowEnabled(track_picker));
                require(fs::remove(cue_target));
                state->release=history_release;
            }
            {
                const auto before=preview_history_report();
                const auto original_bytes=state->reviewed_cues;
                const HWND importer=GetDlgItem(dialog,IDC_PRECISION_OPTIONAL_IMPORT);
                const HWND clear=GetDlgItem(dialog,IDC_PRECISION_OPTIONAL_CLEAR);
                const HWND format=GetDlgItem(dialog,IDC_PRECISION_OPTIONAL_FORMAT);
                require(importer && clear && format && IsWindowEnabled(importer) &&
                        !IsWindowEnabled(clear) && (GetWindowLongPtrW(importer,GWL_STYLE)&WS_TABSTOP)!=0);
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_OPTIONAL_FORMAT,BN_CLICKED),
                    reinterpret_cast<LPARAM>(format));
                require(precision_qa_clipboard_text(dialog).find(L"@precision-cue-offline-v1\tspotify-web-ms")==0 &&
                        state->history_preview_sequence==before && state->reviewed_cues==original_bytes);
                const std::wstring spotify=
                    L"@precision-cue-offline-v1\tspotify-web-ms\r\n"
                    L"album\tsynthetic-spotify\tSynthetic history album\tSynthetic artist\t\t\r\n"
                    L"track\t1\t1\t60001\tSynthetic track\tSynthetic artist\r\n";
                const std::wstring amazon=
                    L"@precision-cue-offline-v1\tamazon-web-s\r\n"
                    L"album\tsynthetic-amazon\tSynthetic history album\tSynthetic artist\t\t\r\n"
                    L"track\t1\t1\t60\tSynthetic track\tSynthetic artist\r\n";
                const auto import=[&](const std::wstring& text) {
                    native_copy_audit_text_to_clipboard(dialog,text);
                    SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_OPTIONAL_IMPORT,BN_CLICKED),
                        reinterpret_cast<LPARAM>(importer));
                    require(precision_qa_clipboard_text(dialog)==text);
                };
                CheckDlgButton(dialog,IDC_PRECISION_EDITION_CONFIRMED,BST_CHECKED);
                update_reviewed_actions(*state);
                require(IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
                import(spotify);
                require(state->optional_sources.size()==1 && state->optional_sources[0].offline_user_reviewed &&
                        state->optional_basis && !state->reviewed_preview_ready &&
                        !state->history_preview_sequence && IsWindowEnabled(clear) &&
                        IsDlgButtonChecked(dialog,IDC_PRECISION_EDITION_CONFIRMED)==BST_UNCHECKED &&
                        !IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
                const auto reviewed=preview_history_report();
                require(reviewed>before && state->reviewed_cues==original_bytes &&
                        state->structured_review && state->structured_review->rows[0].optional_track_evidence.size()==1 &&
                        state->structured_review->rows[0].optional_track_evidence[0].disc_tail_duration_disagreement &&
                        state->disc_report_text.find(L"Offline spotify / synthetic-spotify")!=std::wstring::npos &&
                        state->disc_report_text.find(L"disc tail REVIEW")!=std::wstring::npos);
                require(audit_qa().find(L"Offline references: 1 (review only)")!=std::wstring::npos);
                require(track_cell(0,5)==L"+1 !" && track_cell(0,6)==L"n/a");
                filter_tracks(4);
                require(state->track_view_order==std::vector<std::size_t>{0});
                filter_tracks(5);
                require(state->track_view_order==std::vector<std::size_t>{0});
                filter_tracks(2); // Optional findings are not captured CUE findings.
                require(state->track_view_order.empty() && !IsWindowEnabled(track_table));
                filter_tracks(0);
                require(state->reviewed_cues==original_bytes && state->history_preview_sequence==reviewed);
                CheckDlgButton(dialog,IDC_PRECISION_EDITION_CONFIRMED,BST_CHECKED);
                update_reviewed_actions(*state);
                const auto old=state->optional_sources;
                import(spotify); // exact no-op does not discard a confirmed preview
                auto wrong=spotify;
                wrong.replace(wrong.find(L"Synthetic track"),std::wstring(L"Synthetic track").size(),L"Different mix");
                import(wrong); // invalid evidence must leave current review intact
                import(L"https://example.invalid/album"); // not a transport request
                file_plan_current=false;
                import(amazon); // blocked parent cannot attach new evidence
                file_plan_current=true;
                require(djmeta::same_precision_cue_optional_sources(old,state->optional_sources) &&
                        state->history_preview_sequence==reviewed && state->reviewed_cues==original_bytes &&
                        IsDlgButtonChecked(dialog,IDC_PRECISION_EDITION_CONFIRMED)==BST_CHECKED &&
                        IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
                import(amazon);
                require(state->optional_sources.size()==2 && !state->reviewed_preview_ready &&
                        IsDlgButtonChecked(dialog,IDC_PRECISION_EDITION_CONFIRMED)==BST_UNCHECKED);
                const auto both=preview_history_report();
                require(both>reviewed && state->reviewed_cues==original_bytes &&
                        state->structured_review->rows[0].optional_track_evidence.size()==2 &&
                        state->disc_report_text.find(L"Offline amazon_music / synthetic-amazon")!=std::wstring::npos &&
                        state->disc_report_text.find(L"comparison resolution 1000 ms")!=std::wstring::npos &&
                        state->disc_report_text.find(L"Coarse catalog only")!=std::wstring::npos);
                require(track_cell(0,5)==L"+1 !" && track_cell(0,6)==L"+0 (coarse)");
                auto changed=spotify;
                changed.replace(changed.find(L"60001"),5,L"60002");
                import(changed); // same provider replaces, never duplicates
                require(state->optional_sources.size()==2 && state->optional_sources[0].release.tracks[0].duration_ms==60002 &&
                        !state->reviewed_preview_ready);
                (void)preview_history_report();
                CheckDlgButton(dialog,IDC_PRECISION_EDITION_CONFIRMED,BST_CHECKED);
                update_reviewed_actions(*state);
                // Even a direct unexpected mutation of the reviewed evidence
                // cannot retain Copy readiness or publish old source rows.
                ++state->optional_sources[0].release.tracks[0].duration_ms;
                update_reviewed_actions(*state);
                require(!state->reviewed_preview_ready &&
                        !IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)) &&
                        audit_qa().find(L"Offline references: 2 (review only)")==std::wstring::npos);
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_OPTIONAL_CLEAR,BN_CLICKED),
                    reinterpret_cast<LPARAM>(clear));
                require(state->optional_sources.empty() && !state->optional_basis &&
                        !state->reviewed_preview_ready && !IsWindowEnabled(clear));
                (void)preview_history_report();
                require(state->reviewed_cues==original_bytes && state->structured_review->rows[0].optional_track_evidence.empty());
                // A new album/source selection cannot inherit optional evidence.
                import(spotify);
                require(state->optional_sources.size()==1);
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_APPLE_LINK,EN_CHANGE),
                    reinterpret_cast<LPARAM>(GetDlgItem(dialog,IDC_PRECISION_APPLE_LINK)));
                require(state->optional_sources.empty() && !state->optional_basis &&
                        !state->release && !IsWindowEnabled(importer) && !IsWindowEnabled(clear));
                state->release=history_release;
                initialize_disc_controls(*state);
                SendDlgItemMessageW(dialog,IDC_PRECISION_DISC_PICKER,CB_SETCURSEL,0,0);
                SendDlgItemMessageW(dialog,IDC_PRECISION_MP3_PICKER,CB_SETCURSEL,0,0);
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_ASSIGN_DISC,BN_CLICKED),0);
            }
            // A rejected Assign replaces the report, so its previous CUE,
            // History identity and consent must all retire together.
            (void)preview_history_report();
            CheckDlgButton(dialog,IDC_PRECISION_EDITION_CONFIRMED,BST_CHECKED);
            update_reviewed_actions(*state);
            require(IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
            const auto before_bad_assign=state->reviewed_mapping;
            SendDlgItemMessageW(dialog,IDC_PRECISION_MP3_PICKER,CB_SETCURSEL,static_cast<WPARAM>(-1),0);
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_ASSIGN_DISC,BN_CLICKED),0);
            require(!state->reviewed_preview_ready && !state->structured_review &&
                state->reviewed_cues.empty() && state->reviewed_exports.empty() &&
                state->history_preview_sequence==0 && state->reviewed_mapping==before_bad_assign &&
                IsDlgButtonChecked(dialog,IDC_PRECISION_EDITION_CONFIRMED)==BST_UNCHECKED &&
                !IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
            wchar_t retired_hint[512]{};
            GetDlgItemTextW(dialog,IDC_PRECISION_SOURCE_HINT,retired_hint,512);
            require(std::wstring_view(retired_hint)==L"BLOCKED: CUE preview stale or missing; review again.");
            SendDlgItemMessageW(dialog,IDC_PRECISION_MP3_PICKER,CB_SETCURSEL,0,0);
            const auto third_history_sequence=preview_history_report();
            { std::ofstream out(physical.physical_absolute_path,std::ios::binary|std::ios::app);
              out<<"changed"; require(out.good()); }
            history_qa(third_history_sequence,false);
            require(!state->reviewed_preview_ready && state->history_preview_sequence==0);
            history_qa(first_history_sequence,false); // no report can be recreated from History
        }
        select_tab(4);
        require(IsWindowVisible(dialog)); // Return from the rejected History jump before disc navigation QA.
        // Original multi-disc mapping -> generated report -> real selector
        // notification. Disposable byte fixtures are not audio-decoder proof.
        {
            namespace fs=std::filesystem;
            const auto dir=fs::canonical(fs::temp_directory_path()) /
                (L"studio-disc-report-"+std::to_wstring(GetCurrentProcessId())+
                 L"-"+std::to_wstring(GetTickCount64()));
            require(fs::create_directory(dir));
            std::size_t preview_notices=0;
            struct DiscReportCleanup {
                Workspace* state;
                fs::path path;
                StudioCuePreviewNotice previous_notice;
                ~DiscReportCleanup() {
                    reset_disc_controls(*state);
                    state->files.clear();
                    state->studio_preview_notice=std::move(previous_notice);
                    std::error_code ec; fs::remove_all(path,ec);
                }
            } cleanup{state,dir,std::move(state->studio_preview_notice)};
            state->studio_preview_notice=[&](std::size_t discs,std::size_t tracks) {
                require(discs==2 && tracks==2);
                return ++preview_notices;
            };
            reset_disc_controls(*state);
            require(state->files.empty());
            const std::array<std::string,2> names{
                "Disc-two.mp3","Disc-\xF0\x9F\x8E\xB5-one.mp3"};
            for(std::size_t i=0;i<names.size();++i) {
                LocalFile file{};
                file.basename=names[i];
                file.studio_source_index=i==0?7:3; // distinct parent ordinals, not sorted slots
                file.duration_ms=i==0?120000:60000;
                file.physical_absolute_path=dir /
                    djmeta::precision_cue_external_detail::utf8_path(file.basename);
                { std::ofstream out(file.physical_absolute_path,std::ios::binary);
                  out<<"synthetic disc report source "<<i; require(out.good()); }
                const auto snapshot=djmeta::precision_cue_external_detail::physical_source_snapshot(
                    file.physical_absolute_path,dir,file.basename);
                require(snapshot.has_value());
                file.snapshot=*snapshot;
                state->files.push_back(std::move(file));
            }
            djmeta::PrecisionCueRelease release{};
            release.provider="apple";
            release.provider_release_id="synthetic-report";
            // Deliberately resembles a section heading: navigation must use
            // captured positions, never find() in provider-controlled text.
            release.album_title="Synthetic === DISC 2 === album";
            release.album_performer="Synthetic artist";
            release.tracks={{1,1,"First",release.album_performer,60000},
                            {2,1,"Second",release.album_performer,120000}};
            state->release=release;
            initialize_disc_controls(*state);
            const HWND discs=GetDlgItem(dialog,IDC_PRECISION_DISC_PICKER);
            const HWND report=GetDlgItem(dialog,IDC_PRECISION_PREVIEW_TEXT);
            const HWND clear_disc=GetDlgItem(dialog,IDC_PRECISION_CLEAR_DISC);
            require(clear_disc && (GetWindowLongPtrW(clear_disc,GWL_STYLE)&WS_TABSTOP)!=0);
            require(!IsWindowEnabled(clear_disc));
            TOOLINFOW clear_help{}; wchar_t clear_tooltip[512]{};
            clear_help.cbSize=sizeof(clear_help); clear_help.hwnd=dialog;
            clear_help.uId=reinterpret_cast<UINT_PTR>(clear_disc); clear_help.lpszText=clear_tooltip;
            SendMessageW(state->tooltips,TTM_GETTEXTW,512,reinterpret_cast<LPARAM>(&clear_help));
            require(std::wstring(clear_tooltip).find(L"selected disc-to-MP3")!=std::wstring::npos &&
                    std::wstring(clear_tooltip).find(L"confirmation")!=std::wstring::npos);
            require(IsWindowEnabled(mapping_actions));
            const auto initial_menu=capture_precision_mapping_menu(*state);
            require(initial_menu && !initial_menu->undo && !initial_menu->redo && !initial_menu->swap);
            require(!dispatch_precision_mapping_menu_choice(*state,*initial_menu,kPrecisionMappingUndoCommand));
            RECT clear_rect{},actions_rect{},assign_rect{},preview_rect{},clear_client{};
            GetClientRect(dialog,&clear_client);
            GetWindowRect(clear_disc,&clear_rect);
            GetWindowRect(mapping_actions,&actions_rect);
            GetWindowRect(GetDlgItem(dialog,IDC_PRECISION_ASSIGN_DISC),&assign_rect);
            GetWindowRect(GetDlgItem(dialog,IDC_PRECISION_PREVIEW_ASSIGNED),&preview_rect);
            MapWindowPoints(HWND_DESKTOP,dialog,reinterpret_cast<POINT*>(&clear_rect),2);
            MapWindowPoints(HWND_DESKTOP,dialog,reinterpret_cast<POINT*>(&actions_rect),2);
            MapWindowPoints(HWND_DESKTOP,dialog,reinterpret_cast<POINT*>(&assign_rect),2);
            MapWindowPoints(HWND_DESKTOP,dialog,reinterpret_cast<POINT*>(&preview_rect),2);
            require(clear_rect.left==assign_rect.left && actions_rect.right==assign_rect.right &&
                    clear_rect.top==preview_rect.top && clear_rect.bottom==preview_rect.bottom &&
                    actions_rect.top==clear_rect.top && actions_rect.bottom==clear_rect.bottom &&
                    clear_rect.left>preview_rect.right && clear_rect.right<actions_rect.left &&
                    actions_rect.right<=clear_client.right);

            const auto choose_disc=[&](int row) {
                require(SendMessageW(discs,CB_SETCURSEL,static_cast<WPARAM>(row),0)==row);
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_DISC_PICKER,CBN_SELCHANGE),
                    reinterpret_cast<LPARAM>(discs));
            };
            choose_disc(0);
            const auto read_choice_report=[&] {
                const int length=GetWindowTextLengthW(report);
                std::wstring text(static_cast<std::size_t>(length)+1,L'\0');
                require(GetWindowTextW(report,text.data(),length+1)==length);
                text.resize(static_cast<std::size_t>(length)); return text;
            };
            const auto inspect_choice=[&] {
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_MP3_PICKER,CBN_SELCHANGE),
                    reinterpret_cast<LPARAM>(GetDlgItem(dialog,IDC_PRECISION_MP3_PICKER)));
            };
            SendDlgItemMessageW(dialog,IDC_PRECISION_MP3_PICKER,CB_SETCURSEL,0,0);
            const auto unassigned_before=state->reviewed_mapping;
            SetFocus(GetDlgItem(dialog,IDC_PRECISION_MP3_PICKER));
            inspect_choice();
            require(GetFocus()==GetDlgItem(dialog,IDC_PRECISION_MP3_PICKER));
            const auto inspected_choices=read_choice_report();
            require(inspected_choices.find(L"catalog total: 60000 ms")!=std::wstring::npos &&
                    inspected_choices.find(L"captured MP3 duration: 120000 ms")!=std::wstring::npos &&
                    inspected_choices.find(L"MP3 minus catalog: +60000 ms")!=std::wstring::npos &&
                    inspected_choices.find(L"Blocked: incompatible captured duration")!=std::wstring::npos &&
                    inspected_choices.find(L"Possible completion; disc identity still requires review")!=std::wstring::npos &&
                    state->reviewed_mapping==unassigned_before && state->reviewed_cues.empty() &&
                    !state->reviewed_preview_ready && preview_notices==0 &&
                    IsDlgButtonChecked(dialog,IDC_PRECISION_EDITION_CONFIRMED)==BST_UNCHECKED);
            TOOLINFOW choice_help{}; wchar_t choice_tooltip[1024]{};
            choice_help.cbSize=sizeof(choice_help); choice_help.hwnd=dialog;
            choice_help.uId=reinterpret_cast<UINT_PTR>(GetDlgItem(dialog,IDC_PRECISION_MP3_PICKER));
            choice_help.lpszText=choice_tooltip;
            SendMessageW(state->tooltips,TTM_GETTEXTW,1024,reinterpret_cast<LPARAM>(&choice_help));
            require(std::wstring(choice_tooltip).find(L"does not assign")!=std::wstring::npos &&
                    std::wstring(choice_tooltip).find(L"reviewed CUE is retained")!=std::wstring::npos &&
                    std::wstring(choice_tooltip).find(L"Undo/Redo")!=std::wstring::npos);
            const auto choice_blocked=[&] {
                inspect_choice(); wchar_t hint[512]{};
                GetDlgItemTextW(dialog,IDC_PRECISION_SOURCE_HINT,hint,512);
                require(std::wstring(hint).find(L"Mapping choices blocked:")==0 &&
                        read_choice_report()==inspected_choices && state->reviewed_mapping==unassigned_before &&
                        !state->reviewed_preview_ready && preview_notices==0);
            };
            SendDlgItemMessageW(dialog,IDC_PRECISION_MP3_PICKER,CB_SETCURSEL,static_cast<WPARAM>(-1),0);
            choice_blocked();
            SendDlgItemMessageW(dialog,IDC_PRECISION_MP3_PICKER,CB_SETCURSEL,0,0);
            const auto previous_choice_check=state->studio_review_check;
            state->studio_review_check=[] { return std::wstring(L"BLOCKED: Synthetic stale Studio source"); };
            choice_blocked(); state->studio_review_check=previous_choice_check;
            SendDlgItemMessageW(dialog,IDC_PRECISION_MP3_PICKER,CB_DELETESTRING,1,0);
            choice_blocked();
            const auto restored_choice_name=from_utf8(names[1]);
            require(SendDlgItemMessageW(dialog,IDC_PRECISION_MP3_PICKER,CB_ADDSTRING,0,
                reinterpret_cast<LPARAM>(restored_choice_name.c_str()))==1);
            SendDlgItemMessageW(dialog,IDC_PRECISION_MP3_PICKER,CB_SETCURSEL,0,0);
            inspect_choice(); require(read_choice_report()==inspected_choices);
            SendDlgItemMessageW(dialog,IDC_PRECISION_MP3_PICKER,CB_SETCURSEL,1,0);
            {
                // The original Assign command must use the same fresh parent
                // and captured physical context as other mapping commits.
                const auto before=state->reviewed_mapping;
                const auto notices=preview_notices;
                const auto parent_check=state->studio_review_check;
                const auto assign_blocked=[&] {
                    SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_ASSIGN_DISC,BN_CLICKED),0);
                    require(state->reviewed_mapping==before && !state->mapping_undo && !state->mapping_redo &&
                            state->reviewed_cues.empty() && !state->reviewed_preview_ready && preview_notices==notices);
                };
                state->job=std::make_shared<LookupJob>(); assign_blocked(); state->job.reset();
                require(SendMessageW(discs,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"Stale extra disc"))==2);
                assign_blocked(); SendMessageW(discs,CB_DELETESTRING,2,0);
                state->studio_review_check={}; assign_blocked();
                state->studio_review_check=[] {return std::wstring(L"BLOCKED: Synthetic stale parent");}; assign_blocked();
                state->studio_review_check=[]() -> std::wstring {throw 42;}; assign_blocked();
                state->studio_review_check=[&] {++state->release->tracks[0].duration_ms; return std::wstring{};};
                assign_blocked(); --state->release->tracks[0].duration_ms;
                state->studio_review_check=[&] {
                    SendDlgItemMessageW(dialog,IDC_PRECISION_MP3_PICKER,CB_SETCURSEL,0,0);
                    return std::wstring{};
                };
                assign_blocked(); SendDlgItemMessageW(dialog,IDC_PRECISION_MP3_PICKER,CB_SETCURSEL,1,0);
                state->studio_review_check=[&] {state->job=std::make_shared<LookupJob>(); return std::wstring{};};
                assign_blocked(); state->job.reset();
                state->studio_review_check=parent_check;
                const auto path=state->files[1].physical_absolute_path;
                state->files[1].physical_absolute_path+=L".unavailable";
                assign_blocked(); state->files[1].physical_absolute_path=path;
            }
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_ASSIGN_DISC,BN_CLICKED),0);
            choose_disc(1);
            SendDlgItemMessageW(dialog,IDC_PRECISION_MP3_PICKER,CB_SETCURSEL,0,0);
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_ASSIGN_DISC,BN_CLICKED),0);
            require(state->reviewed_mapping==std::vector<std::size_t>({1,0}));
            const auto preview=[&](bool recorded=true) {
                const auto before=preview_notices;
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_PREVIEW_ASSIGNED,BN_CLICKED),0);
                if(!state->reviewed_preview_ready || state->disc_report_positions.size()!=2) {
                    wchar_t diagnostic[1024]{};
                    GetDlgItemTextW(dialog,IDC_PRECISION_PREVIEW_TEXT,diagnostic,1024);
                    throw std::runtime_error("Original disc report preview failed: "+to_utf8(diagnostic));
                }
                require(preview_notices==before+(recorded?1:0));
            };
            preview();
            require(state->structured_review && state->structured_review->rows.size()==2 &&
                    state->structured_review->rows[0].physical_selection_index==1 &&
                    state->structured_review->rows[1].physical_selection_index==0 &&
                    state->structured_review->rows[0].cue_frame==0 &&
                    state->structured_review->rows[1].cue_frame==0);
            {
                std::vector<StudioCueSourceAuditRow> rows;
                std::wstring structured;
                (void)studio_precision_cue_audit_summary(studio,&structured,&rows);
                require(rows.size()==2 && rows[0].source_index==3 && rows[0].disc_number==1 &&
                        rows[1].source_index==7 && rows[1].disc_number==2 &&
                        rows[0].tracks==1 && rows[1].tracks==1);
                for(const std::size_t changed:{3u,9u}) {
                    state->files[0].studio_source_index=changed;
                    (void)studio_precision_cue_audit_summary(studio,&structured,&rows);
                    require(rows.empty() && structured.find(L"stale or unavailable")!=std::wstring::npos);
                }
                state->files[0].studio_source_index=7;
            }
            {
                // Native EDIT notifications can reenter Preview or retire the
                // reviewed album during publication of the outer report.
                const auto saved_release=state->release;
                const auto saved_mapping=state->reviewed_mapping;
                const auto saved_undo=state->mapping_undo;
                const auto saved_redo=state->mapping_redo;
                for(const bool retarget:{false,true}) {
                    const auto before=preview_notices;
                    PrecisionRenderQaReentry probe{dialog,0,retarget};
                    require(SetWindowSubclass(report,precision_render_qa_reentry,77,
                        reinterpret_cast<DWORD_PTR>(&probe))!=FALSE);
                    SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_PREVIEW_ASSIGNED,BN_CLICKED),0);
                    RemoveWindowSubclass(report,precision_render_qa_reentry,77);
                    require(probe.calls==1 && !state->rendering_candidate);
                    if(!retarget) {
                        require(state->reviewed_preview_ready && preview_notices==before+1 &&
                            state->reviewed_mapping==saved_mapping && state->disc_report_positions.size()==2);
                    } else {
                        require(!state->release && !state->reviewed_preview_ready &&
                            state->reviewed_cues.empty() && state->reviewed_exports.empty() && !state->structured_review &&
                            state->disc_report_positions.empty() && state->history_preview_sequence==0 &&
                            preview_notices==before && !IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
                    }
                }
                state->release=saved_release;
                initialize_disc_controls(*state);
                state->reviewed_mapping=saved_mapping;
                state->mapping_undo=saved_undo;
                state->mapping_redo=saved_redo;
                choose_disc(1);
                preview(); // New deliberate preview recovers normally.
            }
            const auto original_cues=state->reviewed_cues;
            require(original_cues.size()==2 && original_cues[0].find("\r\n")==std::string::npos);
            const auto read_report=[&] {
                const int length=GetWindowTextLengthW(report);
                std::wstring text(static_cast<std::size_t>(length)+1,L'\0');
                require(GetWindowTextW(report,text.data(),length+1)==length);
                text.resize(static_cast<std::size_t>(length));
                return text;
            };
            const auto rendered=read_report();
            require(rendered==state->disc_report_text);
            const auto retained_sequence=state->history_preview_sequence;
            const auto retained_mapping=state->reviewed_mapping;
            const auto retained_confirmation=IsDlgButtonChecked(dialog,IDC_PRECISION_EDITION_CONFIRMED);
            SendDlgItemMessageW(dialog,IDC_PRECISION_MP3_PICKER,CB_SETCURSEL,1,0);
            inspect_choice();
            require(read_report()==rendered && state->disc_report_text==rendered &&
                    state->reviewed_cues==original_cues && state->reviewed_mapping==retained_mapping &&
                    state->history_preview_sequence==retained_sequence && state->reviewed_preview_ready &&
                    IsDlgButtonChecked(dialog,IDC_PRECISION_EDITION_CONFIRMED)==retained_confirmation);
            const auto second=state->disc_report_positions[1];
            require(rendered.find(L"=== DISC 2 ===")<second);
            require(rendered.substr(second,11)==L"=== DISC 2 ");
            require(rendered.find(from_utf8(names[1]))<second); // surrogate pair precedes offset
            for(std::size_t i=0;i<rendered.size();++i)
                if(rendered[i]==L'\n') require(i>0 && rendered[i-1]==L'\r');
            TOOLINFOW help{};
            wchar_t tooltip[512]{};
            help.cbSize=sizeof(help); help.hwnd=dialog;
            help.uId=reinterpret_cast<UINT_PTR>(discs); help.lpszText=tooltip;
            SendMessageW(state->tooltips,TTM_GETTEXTW,512,reinterpret_cast<LPARAM>(&help));
            require(std::wstring(tooltip).find(L"exact section")!=std::wstring::npos);
            SetFocus(discs);
            const auto before_navigation=preview_notices;
            for(const auto disc:{1,0,1}) {
                choose_disc(disc);
                DWORD start=0,end=0;
                SendMessageW(report,EM_GETSEL,reinterpret_cast<WPARAM>(&start),reinterpret_cast<LPARAM>(&end));
                require(state->disc_report_positions.size()==2);
                require(start==state->disc_report_positions[static_cast<std::size_t>(disc)] && end==start);
                const auto position=SendMessageW(report,EM_POSFROMCHAR,start,0);
                RECT viewport{};
                require(GetClientRect(report,&viewport)!=FALSE);
                const auto y=static_cast<short>(HIWORD(position));
                require(position!=-1 && y>=0 && y<viewport.bottom);
                require(GetFocus()==discs && read_report()==rendered);
                require(state->track_view_order==std::vector<std::size_t>{static_cast<std::size_t>(disc)});
                require(state->reviewed_mapping==std::vector<std::size_t>({1,0}));
                require(state->reviewed_cues==original_cues);
                require(IsDlgButtonChecked(dialog,IDC_PRECISION_EDITION_CONFIRMED)==BST_UNCHECKED);
                require(!IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_SAVE_CUE)));
            }
            require(preview_notices==before_navigation); // navigation is not a new preview
            // Even a same-assignment action invalidates the old report map.
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_ASSIGN_DISC,BN_CLICKED),0);
            require(state->disc_report_text.empty() && state->disc_report_positions.empty() &&
                state->track_report_positions.empty() && state->track_view_order.empty() &&
                !IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_TRACK_PICKER)));
            SendMessageW(report,EM_SETSEL,0,0);
            choose_disc(0);
            DWORD start=9,end=9;
            SendMessageW(report,EM_GETSEL,reinterpret_cast<WPARAM>(&start),reinterpret_cast<LPARAM>(&end));
            require(start==0 && end==0 && !state->reviewed_preview_ready);
            preview();
            CheckDlgButton(dialog,IDC_PRECISION_EDITION_CONFIRMED,BST_CHECKED);
            update_reviewed_actions(*state);
            // The default unqualified embedded-container state must keep
            // Copy blocked, even after explicit edition confirmation.
            require(!IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
            for(auto& file:state->files) {
                const auto raw=djmeta::inspect_precision_cue_embedded_file(
                    file.physical_absolute_path,djmeta::PrecisionCueEmbeddedCarrier::Mp3);
                file.embedded_crosscheck=djmeta::crosscheck_precision_cue_embedded(
                    file.embedded_text,raw);
                require(file.embedded_crosscheck.state==
                    djmeta::PrecisionCueEmbeddedCrosscheckState::NoCueObserved);
            }
            preview();
            require(state->reviewed_cues==original_cues);
            CheckDlgButton(dialog,IDC_PRECISION_EDITION_CONFIRMED,BST_CHECKED);
            update_reviewed_actions(*state);
            require(IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
            choose_disc(1);
            require(IsDlgButtonChecked(dialog,IDC_PRECISION_EDITION_CONFIRMED)==BST_CHECKED);
            require(IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
            require(state->reviewed_cues==original_cues);
            // A nested native control message can revoke consent while a
            // decision is being computed or applied. Never re-enable Copy.
            {
                const HWND copy_button=GetDlgItem(dialog,IDC_PRECISION_COPY_CUE);
                for(const UINT trigger:{static_cast<UINT>(CB_GETCURSEL),static_cast<UINT>(WM_ENABLE)}) {
                    const HWND target=trigger==CB_GETCURSEL?discs:copy_button;
                    if(trigger==WM_ENABLE) EnableWindow(copy_button,FALSE);
                    PrecisionActionQaReentry probe{dialog,trigger,false};
                    require(SetWindowSubclass(target,precision_action_qa_reentry,78,
                        reinterpret_cast<DWORD_PTR>(&probe))!=FALSE);
                    update_reviewed_actions(*state);
                    RemoveWindowSubclass(target,precision_action_qa_reentry,78);
                    require(probe.fired && !IsWindowEnabled(copy_button) &&
                        IsDlgButtonChecked(dialog,IDC_PRECISION_EDITION_CONFIRMED)==BST_UNCHECKED &&
                        state->reviewed_preview_ready && state->reviewed_cues==original_cues);
                    CheckDlgButton(dialog,IDC_PRECISION_EDITION_CONFIRMED,BST_CHECKED);
                    update_reviewed_actions(*state);
                    require(IsWindowEnabled(copy_button));
                }
            }
            // A valid selected disc must not imply all other postimages are
            // verified. Audit must stay path-free and not revive publication.
            require(studio_precision_cue_audit_summary(studio)==
                L"Precision CUE: all disc postimages verified; read-only.");
            state->reviewed_cues[0]+="synthetic mismatch";
            require(studio_precision_cue_audit_summary(studio)==
                L"Precision CUE: selected disc verified; full disc set not verified.");
            state->reviewed_cues[0]=original_cues[0];
            require(studio_precision_cue_audit_summary(studio)==
                L"Precision CUE: all disc postimages verified; read-only.");
            require(!IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_SAVE_CUE)) &&
                    !IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_SAVE_ALL_CUES)));
            // Original Clear button: only this disc becomes unassigned. A queued
            // invalid click must neither change a mapping nor revive CUE consent.
            const auto before_clear_notices=preview_notices;
            const auto before_clear_mapping=state->reviewed_mapping;
            const auto before_clear_report=read_report();
            const auto clear_command=[&] {
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_CLEAR_DISC,BN_CLICKED),
                    reinterpret_cast<LPARAM>(clear_disc));
            };
            const auto require_clear_rejected=[&] {
                clear_command();
                require(state->reviewed_mapping==before_clear_mapping && state->reviewed_cues==original_cues &&
                        read_report()==before_clear_report && preview_notices==before_clear_notices);
                wchar_t clear_hint[512]{};
                GetDlgItemTextW(dialog,IDC_PRECISION_SOURCE_HINT,clear_hint,512);
                require(std::wstring(clear_hint).find(L"Assignment unchanged:")==0);
            };
            require(IsWindowEnabled(clear_disc));
            SendMessageW(discs,CB_SETCURSEL,static_cast<WPARAM>(-1),0);
            require_clear_rejected();
            SendMessageW(discs,CB_SETCURSEL,1,0);
            require(SendMessageW(discs,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"Stale extra disc"))==2);
            require_clear_rejected();
            SendMessageW(discs,CB_DELETESTRING,2,0);
            state->job=std::make_shared<LookupJob>();
            require_clear_rejected(); state->job.reset();
            state->release.reset(); require_clear_rejected(); state->release=release;
            SendMessageW(clear_disc,BM_CLICK,0,0);
            require(state->reviewed_mapping==std::vector<std::size_t>({1,2}) &&
                    state->reviewed_cues.empty() && state->reviewed_exports.empty() &&
                    state->disc_report_text.empty() && state->disc_report_positions.empty() &&
                    state->history_preview_sequence==0 && !state->reviewed_preview_ready);
            require(state->release->provider_release_id==release.provider_release_id && state->files.size()==2 &&
                    SendDlgItemMessageW(dialog,IDC_PRECISION_MP3_PICKER,CB_GETCURSEL,0,0)==CB_ERR);
            require(!IsWindowEnabled(clear_disc) &&
                    !IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_PREVIEW_ASSIGNED)) &&
                    !IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)) &&
                    !IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_SAVE_CUE)) &&
                    !IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_SAVE_ALL_CUES)) &&
                    IsDlgButtonChecked(dialog,IDC_PRECISION_EDITION_CONFIRMED)==BST_UNCHECKED);
            require(read_report().find(L"Disc 2: (choose an MP3)")!=std::wstring::npos &&
                    read_report().find(from_utf8(names[1]))!=std::wstring::npos);
            const auto read_mapping_status=[&] {
                wchar_t text[128]{};
                GetDlgItemTextW(dialog,IDC_PRECISION_TRACK_STATUS,text,128);
                return std::wstring(text);
            };
            require(read_mapping_status()==L"1/2 discs assigned. Choose and assign MP3s.");
            const auto cleared_report=read_report();
            clear_command(); // disabled/queued repeated click: no second state change
            require(read_report()==cleared_report && state->reviewed_mapping==std::vector<std::size_t>({1,2}) &&
                    preview_notices==before_clear_notices && !state->reviewed_preview_ready);
            choose_disc(0); require(IsWindowEnabled(clear_disc));
            SendMessageW(clear_disc,BM_CLICK,0,0);
            require(state->reviewed_mapping==std::vector<std::size_t>({2,2}) &&
                read_mapping_status()==L"0/2 discs assigned. Choose and assign MP3s.");
            // Correct the complete mapping using the existing Assign controls,
            // without a new provider lookup; old preview/confirmation cannot return.
            choose_disc(1);
            SendDlgItemMessageW(dialog,IDC_PRECISION_MP3_PICKER,CB_SETCURSEL,0,0);
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_ASSIGN_DISC,BN_CLICKED),0);
            choose_disc(0);
            SendDlgItemMessageW(dialog,IDC_PRECISION_MP3_PICKER,CB_SETCURSEL,1,0);
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_ASSIGN_DISC,BN_CLICKED),0);
            require(state->reviewed_mapping==before_clear_mapping && !state->reviewed_preview_ready &&
                    IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_PREVIEW_ASSIGNED)) &&
                    IsDlgButtonChecked(dialog,IDC_PRECISION_EDITION_CONFIRMED)==BST_UNCHECKED);
            require(read_mapping_status()==L"2/2 discs assigned. Preview mapping.");
            preview();
            require(state->reviewed_cues==original_cues &&
                    !IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
            require(read_mapping_status()==L"Showing 1 of 1 tracks on this disc.");
            for(const auto& clear_source:state->files)
                require(djmeta::precision_cue_external_detail::physical_source_unchanged(
                    clear_source.snapshot,clear_source.physical_absolute_path,dir,clear_source.basename));
            CheckDlgButton(dialog,IDC_PRECISION_EDITION_CONFIRMED,BST_CHECKED);
            update_reviewed_actions(*state);
            require(IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
            // Original mapping-only Undo dispatch: a previewed and confirmed
            // edit can restore the old mapping, never its CUE or consent.
            const auto mapping_undo_command=[&] {
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(kPrecisionMappingUndoCommand,0),0);
            };
            const auto mapping_redo_command=[&] {
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(kPrecisionMappingRedoCommand,0),0);
            };
            const auto mapping_redo_blocked=[&] {
                const auto before=state->reviewed_mapping;
                const auto report_before=read_report();
                const auto consent_before=IsDlgButtonChecked(dialog,IDC_PRECISION_EDITION_CONFIRMED);
                mapping_redo_command(); wchar_t hint[512]{};
                GetDlgItemTextW(dialog,IDC_PRECISION_SOURCE_HINT,hint,512);
                require(std::wstring(hint).find(L"Mapping redo blocked:")==0 &&
                        state->reviewed_mapping==before && read_report()==report_before &&
                        IsDlgButtonChecked(dialog,IDC_PRECISION_EDITION_CONFIRMED)==consent_before);
            };
            const auto mapping_undo_blocked=[&] {
                const auto before=state->reviewed_mapping;
                const auto report_before=read_report();
                const auto consent_before=IsDlgButtonChecked(dialog,IDC_PRECISION_EDITION_CONFIRMED);
                mapping_undo_command(); wchar_t hint[512]{};
                GetDlgItemTextW(dialog,IDC_PRECISION_SOURCE_HINT,hint,512);
                require(std::wstring(hint).find(L"Mapping undo blocked:")==0 &&
                        state->reviewed_mapping==before && read_report()==report_before &&
                        IsDlgButtonChecked(dialog,IDC_PRECISION_EDITION_CONFIRMED)==consent_before);
            };
            require(disc_mapping_undo_current(*state));
            const HMENU undo_menu=create_disc_mapping_undo_menu(true);
            require(undo_menu && GetMenuItemCount(undo_menu)==3 &&
                    GetMenuItemID(undo_menu,0)==kPrecisionMappingUndoCommand &&
                    (GetMenuState(undo_menu,0,MF_BYPOSITION)&MF_GRAYED)==0);
            DestroyMenu(undo_menu);
            const auto notices_before_undo=preview_notices;
            const auto undo_ticket=capture_precision_mapping_menu(*state);
            require(undo_ticket && undo_ticket->undo);
            // A popup created for another selection cannot dispatch even
            // when the underlying Undo operation would otherwise be valid.
            const auto original_file=SendDlgItemMessageW(dialog,IDC_PRECISION_MP3_PICKER,CB_GETCURSEL,0,0);
            SendDlgItemMessageW(dialog,IDC_PRECISION_MP3_PICKER,CB_SETCURSEL,
                original_file==0?1:0,0);
            const auto mapping_before_menu=state->reviewed_mapping;
            require(!dispatch_precision_mapping_menu_choice(*state,*undo_ticket,kPrecisionMappingUndoCommand) &&
                state->reviewed_mapping==mapping_before_menu && state->reviewed_preview_ready &&
                IsDlgButtonChecked(dialog,IDC_PRECISION_EDITION_CONFIRMED)==BST_CHECKED);
            SendDlgItemMessageW(dialog,IDC_PRECISION_MP3_PICKER,CB_SETCURSEL,
                static_cast<WPARAM>(original_file),0);
            require(dispatch_precision_mapping_menu_choice(*state,*undo_ticket,kPrecisionMappingUndoCommand));
            require(!dispatch_precision_mapping_menu_choice(*state,*undo_ticket,kPrecisionMappingUndoCommand));
            require(state->reviewed_mapping==std::vector<std::size_t>({2,0}) && !state->mapping_undo &&
                    state->reviewed_cues.empty() && state->reviewed_exports.empty() &&
                    state->disc_report_text.empty() && state->disc_report_positions.empty() &&
                    state->history_preview_sequence==0 && !state->reviewed_preview_ready &&
                    IsDlgButtonChecked(dialog,IDC_PRECISION_EDITION_CONFIRMED)==BST_UNCHECKED &&
                    !IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)) &&
                    !IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_PREVIEW_ASSIGNED)) &&
                    preview_notices==notices_before_undo);
            require(read_mapping_status()==L"1/2 discs assigned. Choose and assign MP3s.");
            mapping_undo_blocked(); // queued/repeated Undo cannot replay the edit
            const HMENU disabled_undo_menu=create_disc_mapping_undo_menu(false);
            require(disabled_undo_menu && (GetMenuState(disabled_undo_menu,0,MF_BYPOSITION)&MF_GRAYED)!=0);
            DestroyMenu(disabled_undo_menu);
            require(state->mapping_redo && disc_mapping_redo_current(*state));
            const HMENU redo_menu=create_disc_mapping_undo_menu(false,true);
            require(redo_menu && GetMenuItemCount(redo_menu)==3 &&
                    GetMenuItemID(redo_menu,1)==kPrecisionMappingRedoCommand &&
                    (GetMenuState(redo_menu,0,MF_BYPOSITION)&MF_GRAYED)!=0 &&
                    (GetMenuState(redo_menu,1,MF_BYPOSITION)&MF_GRAYED)==0);
            DestroyMenu(redo_menu);
            ++state->release->tracks[0].duration_ms; mapping_redo_blocked(); --state->release->tracks[0].duration_ms;
            const auto previous_redo_check=state->studio_review_check;
            state->studio_review_check=[] { return std::wstring(L"BLOCKED: Synthetic stale parent"); };
            mapping_redo_blocked(); state->studio_review_check=previous_redo_check;
            state->job=std::make_shared<LookupJob>(); mapping_redo_blocked(); state->job.reset();
            state->reviewed_mapping={2,2}; mapping_redo_blocked(); state->reviewed_mapping={2,0};
            state->files[0].duration_ms+=1; mapping_redo_blocked(); state->files[0].duration_ms-=1;
            const auto redo_ticket=capture_precision_mapping_menu(*state);
            require(redo_ticket && redo_ticket->redo && !redo_ticket->undo);
            require(dispatch_precision_mapping_menu_choice(*state,*redo_ticket,kPrecisionMappingRedoCommand));
            require(!dispatch_precision_mapping_menu_choice(*state,*redo_ticket,kPrecisionMappingRedoCommand));
            require(state->reviewed_mapping==std::vector<std::size_t>({1,0}) && state->mapping_undo &&
                    !state->mapping_redo && !state->reviewed_preview_ready && state->reviewed_cues.empty() &&
                    state->history_preview_sequence==0 &&
                    IsDlgButtonChecked(dialog,IDC_PRECISION_EDITION_CONFIRMED)==BST_UNCHECKED &&
                    preview_notices==notices_before_undo);
            require(read_mapping_status()==L"2/2 discs assigned. Preview mapping.");
            mapping_redo_blocked(); // queued/repeated Redo cannot replay the step
            mapping_undo_command();
            require(state->reviewed_mapping==std::vector<std::size_t>({2,0}) && state->mapping_redo &&
                    !state->mapping_undo && preview_notices==notices_before_undo);
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_CLEAR_DISC,BN_CLICKED),0);
            require(disc_mapping_redo_current(*state)); // a no-op Clear preserves the forward step
            choose_disc(0);
            SendDlgItemMessageW(dialog,IDC_PRECISION_MP3_PICKER,CB_SETCURSEL,1,0);
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_ASSIGN_DISC,BN_CLICKED),0);
            require(state->reviewed_mapping==std::vector<std::size_t>({1,0}) && state->mapping_undo && !state->mapping_redo);
            const auto genuine_undo_previous=state->mapping_undo->previous;
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_ASSIGN_DISC,BN_CLICKED),0);
            require(state->mapping_undo && state->mapping_undo->previous==genuine_undo_previous);
            SendMessageW(clear_disc,BM_CLICK,0,0);
            require(state->reviewed_mapping==std::vector<std::size_t>({2,0}) && disc_mapping_undo_current(*state));
            const auto mapping_undo_source_fixture=*state->mapping_undo;
            ++state->release->tracks[0].duration_ms; mapping_undo_blocked(); --state->release->tracks[0].duration_ms;
            const auto previous_undo_check=state->studio_review_check;
            state->studio_review_check=[] { return std::wstring(L"BLOCKED: Synthetic stale parent"); };
            mapping_undo_blocked(); state->studio_review_check=previous_undo_check;
            state->job=std::make_shared<LookupJob>(); mapping_undo_blocked(); state->job.reset();
            state->reviewed_mapping={2,2}; mapping_undo_blocked(); state->reviewed_mapping={2,0};
            state->files[0].duration_ms+=1; mapping_undo_blocked(); state->files[0].duration_ms-=1;
            mapping_undo_command();
            require(state->reviewed_mapping==std::vector<std::size_t>({1,0}) && !state->mapping_undo &&
                    !state->reviewed_preview_ready && state->reviewed_cues.empty() &&
                    IsDlgButtonChecked(dialog,IDC_PRECISION_EDITION_CONFIRMED)==BST_UNCHECKED &&
                    IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_PREVIEW_ASSIGNED)));
            // Redo survives a no-op Assign and a fresh review, but must retire
            // even a genuinely previewed/confirmed report when dispatched.
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_ASSIGN_DISC,BN_CLICKED),0);
            require(disc_mapping_redo_current(*state));
            SendMessageW(clear_disc,BM_CLICK,0,0);
            require(!state->mapping_redo && disc_mapping_undo_current(*state));
            mapping_undo_command();
            require(disc_mapping_redo_current(*state) && state->reviewed_mapping==std::vector<std::size_t>({1,0}));
            preview(); CheckDlgButton(dialog,IDC_PRECISION_EDITION_CONFIRMED,BST_CHECKED);
            update_reviewed_actions(*state);
            require(IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
            const auto before_reviewed_redo=preview_notices;
            mapping_redo_command();
            require(state->reviewed_mapping==std::vector<std::size_t>({2,0}) && state->mapping_undo &&
                    !state->mapping_redo && state->reviewed_cues.empty() && state->reviewed_exports.empty() &&
                    !state->reviewed_preview_ready && state->history_preview_sequence==0 &&
                    IsDlgButtonChecked(dialog,IDC_PRECISION_EDITION_CONFIRMED)==BST_UNCHECKED &&
                    !IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)) &&
                    preview_notices==before_reviewed_redo);
            mapping_undo_command();
            require(state->reviewed_mapping==std::vector<std::size_t>({1,0}) && state->mapping_redo &&
                    !state->mapping_undo && !state->reviewed_preview_ready);
            preview(); CheckDlgButton(dialog,IDC_PRECISION_EDITION_CONFIRMED,BST_CHECKED);
            update_reviewed_actions(*state);
            require(IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
            choose_disc(1);
            // A replaced display must never scroll using stale character IDs
            // or retain an old confirmation for an unseen report.
            auto same_length_report=read_report();
            same_length_report[0]=L'X';
            for(const auto& changed:std::array<std::wstring,2>{same_length_report,L"Unrelated display"}) {
                SetDlgItemTextW(dialog,IDC_PRECISION_PREVIEW_TEXT,changed.c_str());
                SendMessageW(report,EM_SETSEL,0,0);
                choose_disc(1);
                require(read_report()==changed);
                require(state->disc_report_positions.empty() && !state->reviewed_preview_ready);
                require(IsDlgButtonChecked(dialog,IDC_PRECISION_EDITION_CONFIRMED)==BST_UNCHECKED);
                require(!IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
                preview();
                CheckDlgButton(dialog,IDC_PRECISION_EDITION_CONFIRMED,BST_CHECKED);
                update_reviewed_actions(*state);
                require(IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
            }
            preview();
            state->disc_report_positions[1]=(std::numeric_limits<std::size_t>::max)();
            SendMessageW(report,EM_SETSEL,0,0);
            choose_disc(1);
            SendMessageW(report,EM_GETSEL,reinterpret_cast<WPARAM>(&start),reinterpret_cast<LPARAM>(&end));
            require(start==0 && end==0 && !state->reviewed_preview_ready);
            file_plan_current=false;
            preview(false); // a blocked parent cannot publish a success History event
            require(!IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
            file_plan_current=true;
            const auto before_failed_preview=preview_notices;
            state->reviewed_mapping={0,0};
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_PREVIEW_ASSIGNED,BN_CLICKED),0);
            require(!state->reviewed_preview_ready && preview_notices==before_failed_preview);
            // Explicit atomic exchange through the original context command.
            // Different-duration discs reject the swap without retiring review.
            state->reviewed_mapping={1,0};
            choose_disc(0);
            SendDlgItemMessageW(dialog,IDC_PRECISION_MP3_PICKER,CB_SETCURSEL,0,0);
            const auto swap_command=[&] {
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(kPrecisionMappingSwapCommand,0),0);
            };
            const auto swap_blocked=[&] {
                const auto before=state->reviewed_mapping;
                const auto report_before=read_report();
                const auto cues_before=state->reviewed_cues;
                const auto ready_before=state->reviewed_preview_ready;
                const auto consent_before=IsDlgButtonChecked(dialog,IDC_PRECISION_EDITION_CONFIRMED);
                swap_command();
                wchar_t hint[512]{}; GetDlgItemTextW(dialog,IDC_PRECISION_SOURCE_HINT,hint,512);
                require(std::wstring(hint).find(L"Mapping swap blocked: ")==0 &&
                        state->reviewed_mapping==before && read_report()==report_before &&
                        state->reviewed_cues==cues_before && state->reviewed_preview_ready==ready_before &&
                        IsDlgButtonChecked(dialog,IDC_PRECISION_EDITION_CONFIRMED)==consent_before);
            };
            require(!disc_mapping_swap_available(*state)); swap_blocked();
            // Compatible synthetic durations permit an exchange; physical bytes
            // and identities stay the same throughout all successful operations.
            state->release->tracks[1].duration_ms=60000;
            state->files[0].duration_ms=60000;
            preview(); CheckDlgButton(dialog,IDC_PRECISION_EDITION_CONFIRMED,BST_CHECKED);
            update_reviewed_actions(*state);
            choose_disc(0);
            SendDlgItemMessageW(dialog,IDC_PRECISION_MP3_PICKER,CB_SETCURSEL,0,0);
            require(disc_mapping_swap_available(*state));
            const auto swap_menu=create_disc_mapping_undo_menu(false,false,true);
            require(swap_menu && GetMenuItemCount(swap_menu)==3 &&
                    GetMenuItemID(swap_menu,2)==kPrecisionMappingSwapCommand &&
                    (GetMenuState(swap_menu,2,MF_BYPOSITION)&MF_GRAYED)==0);
            DestroyMenu(swap_menu);
            const auto swap_parent_check=state->studio_review_check;
            state->studio_review_check=[] {return std::wstring(L"BLOCKED: Synthetic stale parent");};
            swap_blocked(); state->studio_review_check=swap_parent_check;
            state->job=std::make_shared<LookupJob>(); swap_blocked(); state->job.reset();
            state->studio_review_check=[&] {++state->release->tracks[0].duration_ms; return std::wstring{};};
            swap_blocked(); --state->release->tracks[0].duration_ms; state->studio_review_check=swap_parent_check;
            state->studio_review_check=[&] {
                SendDlgItemMessageW(dialog,IDC_PRECISION_MP3_PICKER,CB_SETCURSEL,1,0); return std::wstring{};
            };
            swap_blocked(); state->studio_review_check=swap_parent_check;
            SendDlgItemMessageW(dialog,IDC_PRECISION_MP3_PICKER,CB_SETCURSEL,0,0);
            const auto swap_notices=preview_notices;
            swap_command();
            require(state->reviewed_mapping==std::vector<std::size_t>({0,1}) &&
                    state->mapping_undo && !state->mapping_redo &&
                    !state->reviewed_preview_ready && state->reviewed_cues.empty() && state->reviewed_exports.empty() &&
                    state->disc_report_positions.empty() && state->history_preview_sequence==0 &&
                    IsDlgButtonChecked(dialog,IDC_PRECISION_EDITION_CONFIRMED)==BST_UNCHECKED &&
                    !IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)) &&
                    preview_notices==swap_notices &&
                    SendDlgItemMessageW(dialog,IDC_PRECISION_MP3_PICKER,CB_GETCURSEL,0,0)==0);
            swap_blocked(); // queued repetition now selects this disc's own file
            mapping_undo_command();
            require(state->reviewed_mapping==std::vector<std::size_t>({1,0}) && state->mapping_redo);
            mapping_redo_command();
            require(state->reviewed_mapping==std::vector<std::size_t>({0,1}) && state->mapping_undo);
            mapping_undo_command();
            require(state->reviewed_mapping==std::vector<std::size_t>({1,0}) && state->mapping_redo);
            // A new explicit exchange retires the previous Redo step.
            SendDlgItemMessageW(dialog,IDC_PRECISION_MP3_PICKER,CB_SETCURSEL,0,0);
            swap_command();
            require(state->reviewed_mapping==std::vector<std::size_t>({0,1}) && !state->mapping_redo);
            mapping_undo_command();
            // The real track COMBOBOX may synchronously retarget the album
            // while a mapping edit is invalidating old review controls.
            // Every command must leave the nested reset authoritative.
            {
                const auto saved_release=state->release;
                const auto saved_mapping=state->reviewed_mapping;
                const auto saved_undo=state->mapping_undo;
                const auto saved_redo=state->mapping_redo;
                const auto restore=[&] {
                    state->release=saved_release;
                    initialize_disc_controls(*state);
                    state->reviewed_mapping=saved_mapping;
                    state->mapping_undo=saved_undo;
                    state->mapping_redo=saved_redo;
                    choose_disc(0);
                };
                const auto picker=GetDlgItem(dialog,IDC_PRECISION_TRACK_PICKER);
                require(picker && saved_mapping==std::vector<std::size_t>({1,0}));
                const auto step=prepare_disc_mapping_undo(*state,std::vector<std::size_t>{0,1});
                require(step.has_value());
                for(const int command:{IDC_PRECISION_ASSIGN_DISC,IDC_PRECISION_CLEAR_DISC,
                    static_cast<int>(kPrecisionMappingSwapCommand),
                    static_cast<int>(kPrecisionMappingUndoCommand),static_cast<int>(kPrecisionMappingRedoCommand)}) {
                    reset_disc_controls(*state);
                    restore();
                    if(command==static_cast<int>(kPrecisionMappingUndoCommand)) {
                        state->reviewed_mapping=step->applied;
                        state->mapping_undo=step; state->mapping_redo.reset();
                        choose_disc(0);
                    } else if(command==static_cast<int>(kPrecisionMappingRedoCommand)) {
                        state->mapping_redo=step; state->mapping_undo.reset();
                    } else if(command==static_cast<int>(kPrecisionMappingSwapCommand)) {
                        SendDlgItemMessageW(dialog,IDC_PRECISION_MP3_PICKER,CB_SETCURSEL,0,0);
                    }
                    PrecisionMappingQaReentry probe{dialog,false};
                    require(SetWindowSubclass(picker,precision_mapping_qa_reentry,81,
                        reinterpret_cast<DWORD_PTR>(&probe))!=FALSE);
                    SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(command,BN_CLICKED),0);
                    RemoveWindowSubclass(picker,precision_mapping_qa_reentry,81);
                    require(probe.fired && !state->release && state->reviewed_mapping.empty() &&
                        !state->mapping_undo && !state->mapping_redo && !state->reviewed_preview_ready &&
                        !state->structured_review && state->reviewed_cues.empty() &&
                        state->history_preview_sequence==0 &&
                        IsDlgButtonChecked(dialog,IDC_PRECISION_EDITION_CONFIRMED)==BST_UNCHECKED &&
                        !IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)) &&
                        !IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_PREVIEW_ASSIGNED)));
                }
                restore();
            }
            state->release->tracks[1].duration_ms=120000;
            state->files[0].duration_ms=120000;
            state->mapping_undo=mapping_undo_source_fixture;
            state->reviewed_mapping=mapping_undo_source_fixture.applied;
            require(disc_mapping_undo_current(*state));
            { std::ofstream out(state->files[0].physical_absolute_path,std::ios::binary|std::ios::app);
              out<<"changed after mapping edit"; require(out.good()); }
            mapping_undo_blocked(); // changed physical bytes cannot regain a past mapping
            state->mapping_undo.reset(); state->mapping_redo=mapping_undo_source_fixture;
            state->reviewed_mapping=mapping_undo_source_fixture.previous;
            require(disc_mapping_redo_current(*state));
            mapping_redo_blocked(); // the same fresh-source guard is mandatory in the forward direction
            state->release->tracks[1].duration_ms=60000; state->files[0].duration_ms=60000;
            state->reviewed_mapping={1,0}; choose_disc(0);
            SendDlgItemMessageW(dialog,IDC_PRECISION_MP3_PICKER,CB_SETCURSEL,0,0);
            require(disc_mapping_swap_available(*state));
            swap_blocked(); // fresh physical source check also guards an exchange

        }
        require(!state->mapping_undo && !state->mapping_redo); // reset/close/new lookup cannot retain an Undo across releases
        // Restore the synthetic empty-review state expected by later guards.
        state->reviewed_preview_ready=true;
        if(state->release) bind_precision_release_review(*state,*state->release);
        CheckDlgButton(dialog,IDC_PRECISION_EDITION_CONFIRMED,BST_CHECKED);
        // A new sibling CUE after review must invalidate both the visible
        // action and a queued click, even while source identity stays current.
        {
            namespace fs = std::filesystem;
            const auto dir = fs::canonical(fs::temp_directory_path()) /
                (L"studio-cue-target-" + std::to_wstring(GetCurrentProcessId()) +
                 L"-" + std::to_wstring(GetTickCount64()));
            require(fs::create_directory(dir));
            struct Cleanup {
                fs::path path;
                ~Cleanup() { std::error_code ec; fs::remove_all(path, ec); }
            } cleanup{dir};
            djmeta::PrecisionCueDisc disc;
            disc.album_title = "Synthetic album";
            disc.album_performer = "Synthetic artist";
            disc.audio_file_basename = "Synthetic.mp3";
            disc.tracks = {{"Synthetic track", "Synthetic artist", 60000}};
            const auto physical = dir / disc.audio_file_basename;
            { std::ofstream out(physical, std::ios::binary); out << "synthetic source"; require(out.good()); }
            const auto snapshot = djmeta::precision_cue_external_detail::physical_source_snapshot(
                physical, dir, disc.audio_file_basename);
            require(snapshot.has_value());
            const auto plan = djmeta::make_precision_cue(disc);
            const auto reviewed = djmeta::capture_precision_cue_external_review(
                plan, physical, disc.audio_file_basename, *snapshot);
            require(reviewed.has_value());
            LocalFile source{};
            source.basename = disc.audio_file_basename;
            source.physical_absolute_path = physical;
            source.snapshot = *snapshot;
            state->files.push_back(source);
            state->reviewed_exports.push_back(reviewed);
            state->reviewed_mapping.push_back(0);
            state->reviewed_cues.push_back(plan.external_cue_utf8);
            djmeta::PrecisionCueRelease release{};
            release.provider="apple";
            release.provider_release_id="synthetic-native-review";
            release.genre=disc.genre; release.release_date=disc.release_date;
            for(std::size_t native_track=0;native_track<disc.tracks.size();++native_track)
                release.tracks.push_back({1,static_cast<unsigned>(native_track+1),disc.tracks[native_track].title,
                    disc.tracks[native_track].performer,disc.tracks[native_track].duration_ms});
            release.album_title=disc.album_title;
            release.album_performer=disc.album_performer;
            state->release=release;
            bind_precision_release_review(*state,release);
            require(SendDlgItemMessageW(dialog,IDC_PRECISION_DISC_PICKER,CB_ADDSTRING,0,
                reinterpret_cast<LPARAM>(L"Disc 1"))>=0);
            require(SendDlgItemMessageW(dialog,IDC_PRECISION_DISC_PICKER,CB_SETCURSEL,0,0)==0);
            update_reviewed_actions(*state);
            require(IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
            // A missing reviewed release must not retain clipboard or batch
            // readiness even if the physical source and CUE bytes still match.
            // This exercises the actual child HWND before restoring the
            // synthetic release, without invoking any external writer.
            const auto saved_release = state->release;
            state->release.reset();
            const auto missing_release = current_cue_review_decision(*state);
            require(!missing_release.copy_ready && !missing_release.single_ready &&
                    !missing_release.batch_ready);
            update_reviewed_actions(*state);
            GetDlgItemTextW(dialog,IDC_PRECISION_SOURCE_HINT,cue_hint,256);
            require(std::wstring(cue_hint) ==
                L"BLOCKED: reviewed edition or source evidence changed; preview again.");
            require(!IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
            state->release = saved_release;
            // Restoring a pointer is not a new review. Rebuild only this
            // explicitly synthetic fixture to continue the remaining guards.
            require(!state->reviewed_preview_ready);
            state->reviewed_exports={reviewed}; state->reviewed_cues={plan.external_cue_utf8};
            state->reviewed_preview_ready=true;
            bind_precision_release_review(*state,*state->release);
            CheckDlgButton(dialog,IDC_PRECISION_EDITION_CONFIRMED,BST_CHECKED);
            update_reviewed_actions(*state);
            require(current_cue_review_decision(*state).copy_ready);
            require(IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
            // Even a still-valid source and unchanged CUE bytes cannot
            // authorize a disc whose reviewed physical mapping was replaced.
            state->reviewed_mapping[0] = state->files.size();
            const auto stale_mapping = current_cue_review_decision(*state);
            require(!stale_mapping.copy_ready && !stale_mapping.single_ready &&
                    !stale_mapping.batch_ready);
            require(stale_mapping.reason ==
                L"BLOCKED: reviewed disc mapping changed; review again.");
            update_reviewed_actions(*state);
            GetDlgItemTextW(dialog,IDC_PRECISION_SOURCE_HINT,cue_hint,256);
            require(std::wstring(cue_hint) == stale_mapping.reason);
            require(!IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_COPY_CUE,BN_CLICKED),0);
            require(!state->reviewed_preview_ready && state->reviewed_exports.empty());
            state->reviewed_mapping[0] = 0;
            state->reviewed_exports.push_back(reviewed);
            state->reviewed_cues.push_back(plan.external_cue_utf8);
            state->reviewed_preview_ready = true;
            if(state->release) bind_precision_release_review(*state,*state->release);
            CheckDlgButton(dialog,IDC_PRECISION_EDITION_CONFIRMED,BST_CHECKED);
            update_reviewed_actions(*state);
            require(current_cue_review_decision(*state).copy_ready);
            // Same basename in another directory is a different physical MP3.
            // The visible decision and queued Copy command must reject a
            // reviewed request whose absolute source binding has changed.
            state->reviewed_exports[0]->request.physical_mp3_absolute_path =
                state->files[0].physical_absolute_path.parent_path() /
                L"another-directory" / state->files[0].basename;
            const auto moved_review = current_cue_review_decision(*state);
            require(!moved_review.copy_ready && !moved_review.single_ready &&
                    !moved_review.batch_ready);
            require(moved_review.reason ==
                L"BLOCKED: reviewed disc mapping changed; review again.");
            update_reviewed_actions(*state);
            GetDlgItemTextW(dialog,IDC_PRECISION_SOURCE_HINT,cue_hint,256);
            require(std::wstring(cue_hint) == moved_review.reason);
            require(!IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
            state->reviewed_exports[0] = reviewed;
            update_reviewed_actions(*state);
            require(current_cue_review_decision(*state).copy_ready);
            // A duplicated physical file cannot stand in for two discs,
            // even when both cached reviews and CUE bytes are unchanged.
            state->reviewed_exports.push_back(reviewed);
            state->reviewed_mapping.push_back(0);
            state->reviewed_cues.push_back(plan.external_cue_utf8);
            const auto duplicated_disc = current_cue_review_decision(*state);
            require(!duplicated_disc.copy_ready && !duplicated_disc.single_ready &&
                    !duplicated_disc.batch_ready);
            require(duplicated_disc.reason ==
                L"BLOCKED: reviewed disc mapping changed; review again.");
            update_reviewed_actions(*state);
            GetDlgItemTextW(dialog,IDC_PRECISION_SOURCE_HINT,cue_hint,256);
            require(std::wstring(cue_hint) == duplicated_disc.reason);
            require(!IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
            state->reviewed_exports.pop_back();
            state->reviewed_mapping.pop_back();
            state->reviewed_cues.pop_back();
            update_reviewed_actions(*state);
            require(current_cue_review_decision(*state).copy_ready);
            select_tab(1);
            select_tab(4);
            require(IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
            require(state->reviewed_preview_ready);
            // A nonempty altered CUE cache is not the reviewed postimage.
            // The real HWND and queued dispatch must both refuse it.
            state->reviewed_cues[0] = "tampered CUE";
            const auto altered_postimage = current_cue_review_decision(*state);
            require(!altered_postimage.copy_ready && !altered_postimage.single_ready &&
                    !altered_postimage.batch_ready);
            require(altered_postimage.reason ==
                L"BLOCKED: CUE text differs from reviewed postimage; review again.");
            update_reviewed_actions(*state);
            GetDlgItemTextW(dialog,IDC_PRECISION_SOURCE_HINT,cue_hint,256);
            require(std::wstring(cue_hint).find(L"BLOCKED")!=std::wstring::npos);
            require(!IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_COPY_CUE,BN_CLICKED),0);
            require(!state->reviewed_preview_ready && state->reviewed_cues.empty());
            state->reviewed_exports.push_back(reviewed);
            state->reviewed_cues.push_back(plan.external_cue_utf8);
            state->reviewed_preview_ready = true;
            if(state->release) bind_precision_release_review(*state,*state->release);
            CheckDlgButton(dialog,IDC_PRECISION_EDITION_CONFIRMED,BST_CHECKED);
            update_reviewed_actions(*state);
            require(IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
            // A same-count selection replacement is not the reviewed source.
            // Exercise the original Studio callback, native hint and queued
            // Copy dispatch without clipboard or external CUE publication.
            const auto original_studio_check = state->studio_review_check;
            const std::vector<std::wstring> reviewed_ids{L"Synthetic.mp3"};
            std::vector<std::wstring> selected_ids = reviewed_ids;
            state->studio_review_check = [&]() -> std::wstring {
                if (selected_ids != reviewed_ids)
                    return L"BLOCKED: physical selection changed; review again.";
                return original_studio_check();
            };
            require(current_cue_review_decision(*state).copy_ready);
            selected_ids = {L"Different.mp3"}; // same number, different identity
            require(!current_cue_review_decision(*state).copy_ready);
            select_tab(0);
            select_tab(4); // visibility, not a helper-only repaint
            GetDlgItemTextW(dialog,IDC_PRECISION_SOURCE_HINT,cue_hint,256);
            require(std::wstring(cue_hint)==L"BLOCKED: physical selection changed; review again.");
            require(!IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
            // Even a previously queued click must not use the old approval.
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_COPY_CUE,BN_CLICKED),0);
            require(!state->reviewed_preview_ready);
            require(state->reviewed_exports.empty() && state->reviewed_cues.empty());
            GetDlgItemTextW(dialog,IDC_PRECISION_SOURCE_HINT,cue_hint,256);
            require(std::wstring(cue_hint)==L"BLOCKED: physical selection changed; review again.");
            // Restore only synthetic evidence to continue the target-race test.
            selected_ids = reviewed_ids;
            state->studio_review_check = original_studio_check;
            state->reviewed_exports.push_back(reviewed);
            state->reviewed_cues.push_back(plan.external_cue_utf8);
            state->reviewed_preview_ready = true;
            if(state->release) bind_precision_release_review(*state,*state->release);
            CheckDlgButton(dialog,IDC_PRECISION_EDITION_CONFIRMED,BST_CHECKED);
            update_reviewed_actions(*state);
            require(IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
            // Stale file-plan regression begins from a genuinely READY disc,
            // not a state whose export evidence was already cleared.
            file_plan_current = false;
            require(!current_cue_review_decision(*state).copy_ready);
            update_reviewed_actions(*state);
            GetDlgItemTextW(dialog,IDC_PRECISION_SOURCE_HINT,cue_hint,256);
            require(std::wstring(cue_hint)==L"BLOCKED: file plan stale; preview again.");
            require(!IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_COPY_CUE,BN_CLICKED),0);
            require(!state->reviewed_preview_ready && state->reviewed_exports.empty());
            GetDlgItemTextW(dialog,IDC_PRECISION_SOURCE_HINT,cue_hint,256);
            require(std::wstring(cue_hint)==L"BLOCKED: file plan stale; preview again.");
            file_plan_current = true;
            // Only restore synthetic review evidence; a fresh review would be
            // required for any real selection or file plan.
            state->reviewed_exports.push_back(reviewed);
            state->reviewed_cues.push_back(plan.external_cue_utf8);
            state->reviewed_preview_ready = true;
            if(state->release) bind_precision_release_review(*state,*state->release);
            CheckDlgButton(dialog,IDC_PRECISION_EDITION_CONFIRMED,BST_CHECKED);
            update_reviewed_actions(*state);
            require(IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
            const auto proposal = djmeta::plan_precision_cue_external_export(plan, source.basename);
            require(proposal.eligible);
            const auto target = dir / proposal.target_cue_basename;
            { std::ofstream out(target, std::ios::binary); out << "existing target"; require(out.good()); }
            // The UI still displays the previously valid review. A queued
            // command must reobserve the target BEFORE any clipboard action.
            require(IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
            require(!current_cue_review_decision(*state).copy_ready);
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_COPY_CUE,BN_CLICKED),0);
            require(!state->reviewed_preview_ready);
            GetDlgItemTextW(dialog,IDC_PRECISION_SOURCE_HINT,cue_hint,256);
            require(std::wstring(cue_hint)==L"BLOCKED: reviewed CUE target changed.");
            require(!IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
            // A fresh read-only paint must also explain the collision, not
            // merely leave a disabled button with an obsolete READY caption.
            // Dispatch intentionally invalidates and clears the reviewed exports.
            // Reinstall the original synthetic review evidence to exercise a
            // fresh read-only paint against the same now-existing target.
            state->reviewed_exports.push_back(reviewed);
            state->reviewed_preview_ready=true;
        if(state->release) bind_precision_release_review(*state,*state->release);
            CheckDlgButton(dialog,IDC_PRECISION_EDITION_CONFIRMED,BST_CHECKED);
            update_reviewed_actions(*state);
            GetDlgItemTextW(dialog,IDC_PRECISION_SOURCE_HINT,cue_hint,256);
            require(std::wstring(cue_hint)==L"BLOCKED: reviewed CUE target changed.");
            require(!IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
            require(djmeta::precision_cue_external_detail::physical_source_unchanged(
                *snapshot,physical,dir,source.basename));
            state->files.pop_back();
            state->reviewed_exports.clear();
            state->reviewed_cues.clear();
            state->release.reset();
            SendDlgItemMessageW(dialog,IDC_PRECISION_DISC_PICKER,CB_RESETCONTENT,0,0);
            state->reviewed_preview_ready=true;
        if(state->release) bind_precision_release_review(*state,*state->release);
            CheckDlgButton(dialog,IDC_PRECISION_EDITION_CONFIRMED,BST_CHECKED);
        }
        // An unexpected non-standard SDK exception must not escape the
        // original child HWND. Display and dispatch must share the blocker.
        const auto normal_review=state->studio_review_check;
        state->studio_review_check=[]() -> std::wstring { throw 42; };
        update_reviewed_actions(*state);
        GetDlgItemTextW(dialog,IDC_PRECISION_SOURCE_HINT,cue_hint,256);
        require(std::wstring(cue_hint)==L"BLOCKED: physical selection or review evidence unavailable.");
        require(!IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
        const auto exception_decision=current_cue_review_decision(*state);
        require(!exception_decision.copy_ready && !exception_decision.single_ready &&
            !exception_decision.batch_ready);
        SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_COPY_CUE,BN_CLICKED),0);
        require(!state->reviewed_preview_ready);
        state->studio_review_check=normal_review;
        state->reviewed_preview_ready=true;
        if(state->release) bind_precision_release_review(*state,*state->release);
        CheckDlgButton(dialog,IDC_PRECISION_EDITION_CONFIRMED,BST_CHECKED);
        update_reviewed_actions(*state);
        require(!IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
        // Even a synthetic command sent to a disabled control must recheck
        // the stale Studio plan without accessing the clipboard.
        file_plan_current=false;
        SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_COPY_CUE,BN_CLICKED),0);
        GetDlgItemTextW(dialog,IDC_PRECISION_SOURCE_HINT,cue_hint,256);
        require(std::wstring(cue_hint)==L"BLOCKED: file plan stale; preview again.");
        require(!IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
        require(!state->reviewed_preview_ready);
        file_plan_current=true;
        CheckDlgButton(dialog,IDC_PRECISION_EDITION_CONFIRMED,BST_UNCHECKED);
        update_reviewed_actions(*state);
        require(!IsWindowEnabled(GetDlgItem(dialog,IDC_PRECISION_COPY_CUE)));
        state->reviewed_preview_ready=false;
        update_reviewed_actions(*state);
        // Disabled buttons alone are insufficient: invoke the original handlers.
        for(const int id:{IDC_PRECISION_SAVE_CUE,IDC_PRECISION_SAVE_ALL_CUES}) {
            require(!IsWindowEnabled(GetDlgItem(dialog,id)));
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(id,BN_CLICKED),0);
            wchar_t text[2048]{};
            GetDlgItemTextW(dialog,IDC_PRECISION_PREVIEW_TEXT,text,2048);
            require(std::wstring(text).find(L"locked pending separate owner")!=std::wstring::npos);
        }
        SetDlgItemTextW(dialog,IDC_PRECISION_APPLE_LINK,L"https://www.deezer.com/album/123");
        SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_PRECISION_LOOKUP,BN_CLICKED),0);
        wchar_t text[2048]{};
        GetDlgItemTextW(dialog,IDC_PRECISION_PREVIEW_TEXT,text,2048);
        require(!state->job && std::wstring(text).find(L"no Deezer request was sent")!=std::wstring::npos);
    } catch (...) { DestroyWindow(dialog); throw; }
    SendMessageW(dialog,WM_CLOSE,0,0);
    require(IsWindow(dialog) && !IsWindowVisible(dialog));
    close_studio_precision_cue_generator(studio);
    require(g_precision_workspace==nullptr && IsWindow(studio) && IsWindowEnabled(studio));
    // Reopen through the production factory, retain a synthetic worker in the
    // real pool and prove close requests stop without waiting on that worker.
    auto again=std::make_unique<Workspace>();
    auto* active=again.get();
    const HWND reopened=create_precision_dialog(studio,std::move(again));
    auto job=std::make_shared<LookupJob>();
    // A stop source is sufficient here: no network, timing or sleeps in QA.
    job->worker=std::jthread([](std::stop_token) {});
    const auto stop=job->worker.get_stop_token();
    g_lookup_pool.jobs.push_back(job);
    active->job=job;
    close_studio_precision_cue_generator(studio);
    require(!IsWindow(reopened) && g_precision_workspace==nullptr);
    require(stop.stop_requested() && IsWindowEnabled(studio));
    job->ready.store(true);
    reap_finished_jobs();
    // Native ownership itself also handles forced owner destruction without
    // WM_CLOSE (host teardown), using the exact same production dialog path.
    const HWND owner=CreateWindowExW(0,L"STATIC",L"Synthetic Studio owner",
        WS_OVERLAPPED,0,0,100,100,nullptr,nullptr,core_api::get_my_instance(),nullptr);
    require(owner!=nullptr);
    const HWND orphan_check=create_precision_dialog(owner,std::make_unique<Workspace>());
    DestroyWindow(owner);
    require(!IsWindow(orphan_check) && g_precision_workspace==nullptr);
    bool rejected=false;
    try { create_precision_dialog(nullptr,std::make_unique<Workspace>()); }
    catch(const std::invalid_argument&) { rejected=true; }
    require(rejected && g_precision_workspace==nullptr);
    // Exercise the actual Studio stale handler, not a duplicate test helper.
    const HWND stale_panel=create_precision_dialog(studio,std::make_unique<Workspace>());
    const HWND tabs=GetDlgItem(studio,IDC_BATCH_TABS);
    TabCtrl_SetCurSel(tabs,4);
    NMHDR notification{tabs,IDC_BATCH_TABS,TCN_SELCHANGE};
    SendMessageW(studio,WM_NOTIFY,IDC_BATCH_TABS,reinterpret_cast<LPARAM>(&notification));
    require(IsWindowVisible(stale_panel));
    invalidate(studio);
    require(!IsWindow(stale_panel) && studio_precision_cue_view(studio)==nullptr);
    require(TabCtrl_GetCurSel(tabs)==0 && IsWindowEnabled(studio));
    // Reentrant parent review may synchronously destroy the real child and
    // its Workspace. Each read-only consumer must own the callable until it
    // returns and refuse the retired frame before touching any more state.
    for(const int consumer:{0,1,2,3,4,5,6,7,8,9}) {
      for(const bool throw_callback:{false,true}) {
        if((consumer<4 || consumer==9) && throw_callback) continue;
        auto retiring=std::make_unique<Workspace>();
        auto* retiring_state=retiring.get();
        const HWND retiring_dialog=create_precision_dialog(studio,std::move(retiring));
        if(consumer>=4) {
            // Only synthetic mapping inputs: the parent gate must reject
            // before any physical source probe or mapping commit is reached.
            for(const auto* name:{"Synthetic-a.mp3","Synthetic-b.mp3"}) {
                LocalFile file{}; file.basename=name; file.duration_ms=60000;
                retiring_state->files.push_back(std::move(file));
            }
            djmeta::PrecisionCueRelease release{};
            release.provider="apple"; release.provider_release_id="synthetic-lifetime";
            release.album_title="Synthetic mapping lifetime";
            release.album_performer="Synthetic artist";
            release.tracks={{1,1,"First",release.album_performer,60000},
                            {2,1,"Second",release.album_performer,60000}};
            retiring_state->release=release;
            initialize_disc_controls(*retiring_state);
            retiring_state->reviewed_mapping={0,1};
            auto history=capture_disc_mapping_context(*retiring_state);
            history.previous={1,0}; history.applied={0,1};
            if(consumer==5) retiring_state->mapping_undo=history;
            if(consumer==6) {
                retiring_state->reviewed_mapping=history.previous;
                retiring_state->mapping_redo=history;
            }
            if(consumer==8) retiring_state->reviewed_mapping={2,2};
            SendDlgItemMessageW(retiring_dialog,IDC_PRECISION_DISC_PICKER,CB_SETCURSEL,0,0);
            SendDlgItemMessageW(retiring_dialog,IDC_PRECISION_MP3_PICKER,CB_SETCURSEL,
                consumer==7?1:0,0);
        }
        const auto initial_mapping=retiring_state->reviewed_mapping;
        if(consumer==9) {
            retiring_state->reviewed_preview_ready=true;
            retiring_state->history_preview_sequence=17;
        }
        bool called=false,callback_survived=false;
        auto lifetime=std::make_shared<int>(42);
        const std::weak_ptr<int> observed=lifetime;
        retiring_state->studio_review_check=[&,lifetime,retiring_dialog]() -> std::wstring {
            called=true;
            if(throw_callback) throw 42; // must not escape native WM_COMMAND
            DestroyWindow(retiring_dialog); // actual WM_NCDESTROY deletes Workspace
            callback_survived=!observed.expired();
            return {};
        };
        lifetime.reset();
        try {
            if(consumer==0) {
                const auto decision=current_cue_review_decision(*retiring_state);
                require(!decision.copy_ready && !decision.single_ready &&
                    !decision.batch_ready && !decision.all_postimages_current &&
                    decision.reason==L"BLOCKED: Precision CUE workspace changed.");
            } else if(consumer==1) {
                update_reviewed_actions(*retiring_state);
            } else if(consumer==2) {
                require(studio_precision_cue_audit_summary(studio)==
                    L"Precision CUE: blocked or not confirmed; inspect the Precision CUE tab.");
            } else if(consumer==3) {
                native_copy_audit_text_to_clipboard(studio,L"Synthetic retired CUE marker");
                SendMessageW(retiring_dialog,WM_COMMAND,
                    MAKEWPARAM(IDC_PRECISION_COPY_CUE,BN_CLICKED),0);
                require(precision_qa_clipboard_text(studio)==L"Synthetic retired CUE marker");
            } else if(consumer==9) {
                require(studio_precision_cue_history_view(studio,17)==nullptr);
            } else {
                const int command=consumer==4?IDC_PRECISION_MP3_PICKER:
                    consumer==5?kPrecisionMappingUndoCommand:
                    consumer==6?kPrecisionMappingRedoCommand:
                    consumer==7?kPrecisionMappingSwapCommand:IDC_PRECISION_ASSIGN_DISC;
                const int notification_code=consumer==4?CBN_SELCHANGE:
                    consumer==8?BN_CLICKED:0;
                SendMessageW(retiring_dialog,WM_COMMAND,
                    MAKEWPARAM(command,notification_code),0);
            }
            if(throw_callback) {
                require(called && IsWindow(retiring_dialog) &&
                    retiring_state->reviewed_mapping==initial_mapping &&
                    !retiring_state->reviewed_preview_ready && !observed.expired());
                wchar_t hint[512]{};
                GetDlgItemTextW(retiring_dialog,IDC_PRECISION_SOURCE_HINT,hint,512);
                // Assign reports its bounded error in the original report control.
                if(consumer==8)
                    GetDlgItemTextW(retiring_dialog,IDC_PRECISION_PREVIEW_TEXT,hint,512);
                require(std::wstring(hint).find(L"Studio selection could not be rechecked.")!=std::wstring::npos);
                DestroyWindow(retiring_dialog);
            } else {
                require(called && callback_survived);
            }
            require(observed.expired());
            require(!IsWindow(retiring_dialog) && g_precision_workspace==nullptr &&
                    IsWindow(studio) && IsWindowEnabled(studio));
        } catch(...) {
            if(IsWindow(retiring_dialog)) DestroyWindow(retiring_dialog);
            throw;
        }
      }
    }
    // Measure callback counts and closure lifetime on the actual History
    // publisher used by Preview; no provider request or filesystem fixture.
    for(const int mode:{0,1,2,3,4,5,6}) {
        auto model=std::make_unique<Workspace>();
        auto* current=model.get();
        const HWND panel=create_precision_dialog(studio,std::move(model));
        unsigned checks=0,notices=0;
        bool closure_survived=false;
        auto token=std::make_shared<int>(17);
        const std::weak_ptr<int> observed=token;
        current->studio_review_check=[&,token,panel]() -> std::wstring {
            ++checks;
            if(mode==1) return L"BLOCKED: Synthetic parent";
            if(mode==2) throw 42;
            if(mode==4) {
                DestroyWindow(panel);
                closure_survived=!observed.expired();
            }
            return {};
        };
        current->studio_preview_notice=[&,token,panel](std::size_t discs,std::size_t tracks) {
            require(discs==2 && tracks==3); ++notices;
            if(mode==3) throw 42;
            if(mode==5) {
                DestroyWindow(panel);
                closure_survived=!observed.expired();
            }
            if(mode==6) invalidate_cue_copy(*current);
            return std::size_t{17};
        };
        token.reset();
        try {
            publish_precision_preview_history(*current,2,3);
            require(checks==1 && notices==((mode==1 || mode==2 || mode==4)?0u:1u));
            if(mode==4 || mode==5) {
                require(!IsWindow(panel) && closure_survived && observed.expired());
            } else {
                require(IsWindow(panel) && current->history_preview_sequence==(mode==0?17u:0u));
                DestroyWindow(panel);
                require(observed.expired());
            }
            require(g_precision_workspace==nullptr && IsWindowEnabled(studio));
        } catch(...) {
            if(IsWindow(panel)) DestroyWindow(panel);
            throw;
        }
    }
    // Actual catalog COMBOBOX insertion reenters the timer, cancels the
    // owned request or destroys the child.
    for(const int mode:{0,1,2}) {
        auto model=std::make_unique<Workspace>();
        auto* current=model.get();
        const HWND panel=create_precision_dialog(studio,std::move(model));
        const std::weak_ptr<Workspace> observed=g_precision_owner;
        const HWND albums=GetDlgItem(panel,IDC_PRECISION_ALBUM_RESULTS);
        PrecisionCompletionQaReentry probe{panel,mode,0};
        try {
            SetDlgItemTextW(panel,IDC_PRECISION_APPLE_LINK,L"Synthetic completion");
            current->lookup_url="Synthetic completion";
            current->input_revision.begin_request();
            current->job=std::make_shared<LookupJob>();
            current->job->kind=PrecisionCueJobKind::AppleSearch;
            current->job->hits={{"123","First","Artist",2},{"456","Second","Artist",3}};
            current->job->ready.store(true,std::memory_order_release);
            require(SetWindowSubclass(albums,precision_completion_qa_reentry,76,
                reinterpret_cast<DWORD_PTR>(&probe))!=FALSE);
            SendMessageW(panel,WM_TIMER,kPollTimer,0);
            if(mode==2) {
                require(probe.calls==1 && observed.expired() && !IsWindow(panel) &&
                    !g_precision_owner && !g_precision_workspace);
            } else {
                require(!current->job && !current->completing_lookup && IsWindow(panel));
                require(current->search_hits.size()==(mode==0?2u:0u) &&
                    SendMessageW(albums,CB_GETCOUNT,0,0)==(mode==0?2:0));
                require(probe.calls==(mode==0?2u:1u));
                RemoveWindowSubclass(albums,precision_completion_qa_reentry,76);
                DestroyWindow(panel);
                require(observed.expired() && !g_precision_owner && !g_precision_workspace);
            }
            require(IsWindow(studio) && IsWindowEnabled(studio));
        } catch(...) {
            if(IsWindow(panel)) DestroyWindow(panel);
            throw;
        }
    }

}
