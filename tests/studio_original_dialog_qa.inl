// Compiled only into the disposable real-foobar QA component. Deliberately
// included in the production TU: messages reach batch_dialog_proc itself.
// Disposable QA only: intercept this thread's real review/route MessageBox activation.
// Mutations execute on the original UI thread while MessageBox pumps messages;
// production approval and error handling are not replaced with a fake dialog.
thread_local std::function<void(HWND)> qa_bulk_review_dialog_action;
thread_local std::wstring_view qa_review_modal_title=L"Confirm bulk metadata review";
LRESULT CALLBACK qa_bulk_review_dialog_hook(int code,WPARAM wp,LPARAM lp) {
    if(code==HCBT_ACTIVATE && qa_bulk_review_dialog_action) {
        const auto window=reinterpret_cast<HWND>(wp);
        wchar_t title[128]{};
        GetWindowTextW(window,title,128);
        if(std::wstring_view(title)==qa_review_modal_title) {
            auto action=std::move(qa_bulk_review_dialog_action);
            qa_bulk_review_dialog_action={};
            action(window); // Callback itself catches every exception.
        }
    }
    return CallNextHookEx(nullptr,code,wp,lp);
}

// Help QA binds to the real dialog after WM_INITDIALOG rather than
// foreground activation or an unowned thread timer. The dialog's own
// timer delivers the test action in its modal loop. Diagnostic phases
// are restricted to the disposable QA workspace title.
thread_local HWND qa_help_modal_owner=nullptr;
thread_local HWND qa_help_modal_window=nullptr;
constexpr UINT_PTR kQaHelpTimer=0x4D4D53;
void qa_help_phase(const wchar_t* phase) {
    if(qa_help_modal_owner && IsWindow(qa_help_modal_owner))
        SetWindowTextW(qa_help_modal_owner,phase);
}
void CALLBACK qa_visible_help_modal_tick(HWND window,UINT,UINT_PTR timer,DWORD) {
    if(window!=qa_help_modal_window || timer!=kQaHelpTimer ||
       !qa_help_modal_owner || !qa_bulk_review_dialog_action) return;
    if(!IsWindowVisible(window)) return;
    const HWND button=GetDlgItem(window,IDOK);
    if(!button) {
        qa_help_phase(L"Studio QA Help: missing Close control");
        return;
    }
    if(!IsWindowEnabled(button)) {
        qa_help_phase(L"Studio QA Help: disabled Close control");
        return;
    }
    KillTimer(window,timer);
    qa_help_phase(L"Studio QA Help: running modal assertions");
    auto action=std::move(qa_bulk_review_dialog_action);
    qa_bulk_review_dialog_action={};
    action(window);
}
LRESULT CALLBACK qa_help_modal_init_hook(int code,WPARAM wp,LPARAM lp) {
    if(code>=0 && qa_help_modal_owner && qa_bulk_review_dialog_action &&
       !qa_help_modal_window && lp) {
        const auto& notice=*reinterpret_cast<const CWPRETSTRUCT*>(lp);
        if(notice.message==WM_INITDIALOG) {
            const HWND window=notice.hwnd;
            wchar_t title[128]{},class_name[32]{};
            GetWindowTextW(window,title,128);
            GetClassNameW(window,class_name,32);
            if(std::wstring_view(title)==qa_review_modal_title &&
               std::wstring_view(class_name)==L"#32770") {
                if(GetWindow(window,GW_OWNER)!=qa_help_modal_owner &&
                   GetAncestor(window,GA_ROOTOWNER)!=qa_help_modal_owner) {
                    qa_help_phase(L"Studio QA Help: unexpected modal owner");
                } else {
                    qa_help_modal_window=window;
                    qa_help_phase(L"Studio QA Help: dialog initialized");
                    if(!SetTimer(window,kQaHelpTimer,15,qa_visible_help_modal_tick))
                        qa_help_phase(L"Studio QA Help: modal timer failed");
                }
            }
        }
    }
    return CallNextHookEx(nullptr,code,wp,lp);
}

// Real synchronous control callbacks on the original dialog.
struct StudioPresentationQaReentry {
    PreviewState* state=nullptr;
    UINT trigger=0;
    bool fired=false;
    bool file_scope=false;
};
LRESULT CALLBACK studio_presentation_qa_reentry(HWND window,UINT message,
    WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR data) {
    auto& probe=*reinterpret_cast<StudioPresentationQaReentry*>(data);
    const auto result=DefSubclassProc(window,message,wp,lp);
    if(message==probe.trigger && !probe.fired && (message!=WM_ENABLE || wp)) {
        probe.fired=true;
        if(probe.file_scope) {
            probe.state->refreshing=true;
            update_workflow_audit_hint(*probe.state);
        } else {
            set_joint_preview_hint(*probe.state,L"Newer synthetic review status.");
        }
    }
    return result;
}

void run_studio_original_dialog_qa(HWND dialog) {
    auto* state=reinterpret_cast<PreviewState*>(GetWindowLongPtrW(dialog,GWLP_USERDATA));
    // Each original HWND assertion gets a stable ordinal in the failure
    // title. The host-smoke runner can identify the failing native check
    // without uploading logs, binaries, or test artifacts.
    std::size_t assertion_number=0;
    const auto require=[&](bool ok,
        const std::source_location where=std::source_location::current()) {
        ++assertion_number;
        if(!ok) throw std::runtime_error(
            "Studio QA assertion "+std::to_string(assertion_number)+
            " at line "+std::to_string(where.line()));
    };
    require(state && !state->entries.empty() && !state->stale);
    run_native_preferences_original_qa();
    run_native_review_grid_settings_original_qa();
    run_native_shared_rules_reader_original_qa();
    // Actual rules parser in the original host must agree with the strict
    // persisted JSON grammar, without rewriting the captured active rules.
    {
        const auto integer_rules_before=state->captured_rules.json;
        const auto integer_decisions_before=state->review_decisions;
        const auto integer_history_before=state->preview_history.events().size();
        const auto integer_priority_json=[](std::string_view number) {
            return std::string(R"({"schema_version":1,"ruleset_id":"integer","revision":"r","rules":[{"id":"review.integer","enabled":true,"priority":)")+
                std::string(number)+R"(,"fields":["TITLE"],"match":{"kind":"always"},"transform":{"kind":"trim_whitespace"},"safety":"REVIEW","source":{"kind":"manual","rationale":"integer fixture"}}]})";
        };
        for(const auto& [number,expected]:std::vector<std::pair<std::string,int>>{
                {"0",0},{"-0",0},{"1",1},{"-1",-1},{"10",10},{"-10",-10},
                {"2147483647",2147483647},{"-2147483648",(-2147483647-1)}}) {
            const auto integer_rules=djmeta::parse_ruleset_json(integer_priority_json(number));
            require(integer_rules.rules.size()==1 && integer_rules.rules[0].priority==expected);
        }
        for(const auto* number:{"00","01","-01","-00","0001","+1","1.0","1e0",
                                "2147483648","-2147483649"}) {
            bool integer_refused=false;
            try {(void)djmeta::parse_ruleset_json(integer_priority_json(number));}
            catch(const std::invalid_argument&) {integer_refused=true;}
            require(integer_refused);
        }
        for(const auto* number:{"01","02","00","-01"}) {
            bool schema_integer_refused=false;
            try {(void)djmeta::parse_ruleset_json(std::string(R"({"schema_version":)")+number+
                R"(,"ruleset_id":"integer","revision":"r","rules":[]})");}
            catch(const std::invalid_argument&) {schema_integer_refused=true;}
            require(schema_integer_refused);
        }
        require(state->captured_rules.json==integer_rules_before &&
            state->review_decisions==integer_decisions_before &&
            state->preview_history.events().size()==integer_history_before && !state->stale);
    }
    // Metadata/rules identity is byte-defined, independent of other plugins'
    // process-global C++ number formatting. Exercise actual SDK snapshots and
    // the production full source verifier in both adverse grouping locales.
    {
        struct FingerprintHostGrouping final : std::numpunct<char> {
            std::string grouping;
            explicit FingerprintHostGrouping(std::string value):grouping(std::move(value)) {}
            char do_thousands_sep() const override { return '.'; }
            std::string do_grouping() const override { return grouping; }
        };
        struct RestoreFingerprintHostLocale {
            std::locale saved=std::locale();
            ~RestoreFingerprintHostLocale() { std::locale::global(saved); }
        } restore;
        const auto locale_entry=state->entries.front();
        const auto locale_original=metadata_from_file_info(locale_entry.handle->get_info_ref()->info());
        const auto locale_hash=djmeta::fingerprint(locale_original);
        require(locale_hash.size()==64 && locale_hash==locale_entry.input_fingerprint);
        auto locale_changed=locale_original;
        locale_changed.fields.push_back({"QA_DISTINCT_SOURCE",{"changed"}});
        const auto locale_changed_hash=djmeta::fingerprint(locale_changed);
        const auto locale_decisions=state->review_decisions;
        const auto locale_history=state->preview_history.events().size();
        for(const auto* grouping:{"\3","\1"}) {
            std::locale::global(std::locale(std::locale::classic(),new FingerprintHostGrouping(grouping)));
            require(djmeta::fingerprint(locale_original)==locale_hash &&
                djmeta::fingerprint(locale_changed)==locale_changed_hash && locale_changed_hash!=locale_hash);
            verify_snapshot(locale_entry); // Unchanged original host source.
            auto locale_stale=locale_entry;
            locale_stale.input_fingerprint=locale_changed_hash;
            bool stale_refused=false;
            try {verify_snapshot(locale_stale);}
            catch(const std::runtime_error&) {stale_refused=true;}
            require(stale_refused);
            revalidate_workspace(*state,true);
            require(!state->stale && !state->retired && state->review_decisions==locale_decisions &&
                state->preview_history.events().size()==locale_history &&
                metadata_from_file_info(locale_entry.handle->get_info_ref()->info())==locale_original);
        }
    }
    // Actual production worker destruction must stop before joining. A
    // bounded rescue prevents a regression from hanging the original host;
    // using that rescue is a failure, never an accepted cancellation path.
    {
        std::atomic<int> calls{0};
        std::atomic<bool> saw_stop{false},destroyed{false},rescued{false};
        auto pending=start_readonly_network(dialog,[&](std::stop_token stop) {
            ++calls;
            while(!stop.stop_requested()) Sleep(1);
            saw_stop.store(true,std::memory_order_release);
            return std::string("cancelled synthetic response");
        });
        auto rescue_source=pending->worker.get_stop_source();
        std::jthread rescue([&](std::stop_token stop) {
            for(int n=0;n<1500;++n) {
                if(stop.stop_requested()) return;
                Sleep(2);
            }
            if(!destroyed.load(std::memory_order_acquire)) {
                rescued.store(true,std::memory_order_release);
                rescue_source.request_stop();
            }
        });
        // No explicit cancel call: scope/exception cleanup itself owns stop.
        pending.reset();
        destroyed.store(true,std::memory_order_release);
        rescue.request_stop();
        rescue.join();
        require(calls==1 && saw_stop.load(std::memory_order_acquire) &&
            !rescued.load(std::memory_order_acquire));
        // Empty and already-joined jobs must remain harmless as well.
        auto empty=std::make_shared<ReadOnlyNetworkJob>();
        empty.reset();
        auto complete=start_readonly_network(dialog,[](std::stop_token) {
            return std::string("synthetic completed response");
        });
        complete->worker.join();
        require(readonly_network_finished(*complete) &&
            complete->response=="synthetic completed response" && complete->error.empty());
        complete.reset();
    }
    // Actual Win32 clipboard memory must be unlocked on copy failure, not
    // only on success. Exercise the original reader and reopen the same
    // clipboard after every failure; no mock handle or production profile.
    {
        const auto lock_count=[&] {
            require(native_open_clipboard_bounded(dialog));
            const HANDLE value=GetClipboardData(CF_UNICODETEXT);
            const UINT flags=value?GlobalFlags(value):GMEM_INVALID_HANDLE;
            CloseClipboard();
            require(value && flags!=GMEM_INVALID_HANDLE);
            return flags & GMEM_LOCKCOUNT;
        };
        struct RestoreCaptureFailure {
            bool saved=g_qa_fail_manual_clipboard_capture;
            ~RestoreCaptureFailure() { g_qa_fail_manual_clipboard_capture=saved; }
        } restore;
        native_copy_audit_text_to_clipboard(dialog,L"Synthetic clipboard capture marker");
        const auto initial_locks=lock_count();
        require(read_manual_clipboard_text(dialog)=="Synthetic clipboard capture marker" &&
            lock_count()==initial_locks);
        for(int pass=0;pass<8;++pass) {
            g_qa_fail_manual_clipboard_capture=true;
            bool refused=false;
            try { (void)read_manual_clipboard_text(dialog); }
            catch(const std::bad_alloc&) { refused=true; }
            g_qa_fail_manual_clipboard_capture=false;
            require(refused && lock_count()==initial_locks);
            require(read_manual_clipboard_text(dialog)=="Synthetic clipboard capture marker" &&
                lock_count()==initial_locks);
        }
        // Invalid UTF-16 fails during conversion after storage was released.
        const std::wstring invalid(1,static_cast<wchar_t>(0xD800));
        native_copy_audit_text_to_clipboard(dialog,invalid);
        const auto invalid_locks=lock_count();
        bool invalid_refused=false;
        try { (void)read_manual_clipboard_text(dialog); }
        catch(const std::invalid_argument&) { invalid_refused=true; }
        require(invalid_refused && lock_count()==invalid_locks);
        native_copy_audit_text_to_clipboard(dialog,L"Synthetic clipboard capture marker");
        require(read_manual_clipboard_text(dialog)=="Synthetic clipboard capture marker");
    }
    // Exercise the actual comparison renderer with isolated real HWNDs,
    // independent of the installed profile and any provider credentials.
    {
        struct FieldPriorityParent {
            HWND window=CreateWindowExW(0,L"STATIC",L"",WS_POPUP,0,0,800,400,
                nullptr,nullptr,core_api::get_my_instance(),nullptr);
            ~FieldPriorityParent() { if(window) DestroyWindow(window); }
        } parent;
        require(parent.window!=nullptr);
        PreviewState projection;
        projection.metadata_list=CreateWindowExW(0,WC_LISTVIEWW,L"",
            WS_CHILD|LVS_REPORT|LVS_OWNERDATA,0,0,400,160,
            parent.window,nullptr,core_api::get_my_instance(),nullptr);
        projection.musicbrainz_details=CreateWindowExW(0,WC_LISTVIEWW,L"",
            WS_CHILD|LVS_REPORT,0,170,700,160,
            parent.window,nullptr,core_api::get_my_instance(),nullptr);
        require(projection.metadata_list && projection.musicbrainz_details);
        add_column(projection.metadata_list,0,L"Candidate",180);
        constexpr std::array<const wchar_t*,4> headings{L"Field",L"Original",L"Evidence",L"Status"};
        for(int col=0;col<4;++col)
            add_column(projection.musicbrainz_details,col,headings[static_cast<std::size_t>(col)],160);
        const djmeta::MetadataDocument original{{{"TITLE",{"Original"}}}};
        const std::vector<djmeta::online::FieldEvidence> evidence{
            {"TITLE",{"MusicBrainz suggestion"},"musicbrainz","qa:mb"},
            {"TITLE",{"Discogs suggestion"},"discogs","qa:dg"},
            {"TITLE",{},"discogs","qa:blocked"}};
        projection.musicbrainz_detail_groups={djmeta::online::review_online_fields(original,evidence)};
        projection.candidate_rows.resize(1);
        projection.candidate_view_order={0};
        projection.show_candidate=true;
        projection.musicbrainz_live_view=true;
        projection.selected_track_index=0;
        projection.candidate_source_index=0;
        projection.online_detail_grid.sort_column=0;
        projection.provider_preferences.field_first["TITLE"]="musicbrainz";
        ListView_SetItemCountEx(projection.metadata_list,1,LVSICF_NOSCROLL);
        ListView_SetItemState(projection.metadata_list,0,LVIS_SELECTED,LVIS_SELECTED);
        require(native_online_selected_candidate_index(projection.metadata_list,
            projection.candidate_view_order,1)==std::optional<std::size_t>{0});
        const auto status_for=[&](std::size_t source) {
            for(int i=0;i<ListView_GetItemCount(projection.musicbrainz_details);++i) {
                if(native_evidence_source_row(projection.musicbrainz_details,i,3)==
                        std::optional<std::size_t>{source}) {
                    wchar_t text[512]{};
                    ListView_GetItemText(projection.musicbrainz_details,i,3,text,512);
                    return std::wstring(text);
                }
            }
            return std::wstring{};
        };
        refresh_musicbrainz_detail_rows(projection);
        require(ListView_GetItemCount(projection.musicbrainz_details)==3 &&
            status_for(0)==L"Review | Field preference #1 (musicbrainz first; advisory only)" &&
            status_for(1)==L"Review | Field preference #4 (musicbrainz first; advisory only)" &&
            status_for(2)==L"Blocked");
        projection.provider_preferences.field_allowed["TITLE"]=16u;
        refresh_musicbrainz_detail_rows(projection);
        require(status_for(0)==L"Review | Field preference #1 (musicbrainz first; advisory only)" &&
            status_for(1)==L"Review | Physical tag preview excluded by field policy" &&
            status_for(2)==L"Blocked" && ListView_GetItemCount(projection.musicbrainz_details)==3);
        projection.provider_preferences.field_allowed["TITLE"]=0u;
        refresh_musicbrainz_detail_rows(projection);
        require(status_for(0)==L"Review | Physical tag preview excluded by field policy" &&
            status_for(1)==L"Review | Physical tag preview excluded by field policy" &&
            status_for(2)==L"Blocked" && ListView_GetItemCount(projection.musicbrainz_details)==3);
        projection.provider_preferences.field_allowed.clear();
        projection.provider_preferences.field_first.clear();
        refresh_musicbrainz_detail_rows(projection);
        require(status_for(0)==L"Review" && status_for(1)==L"Review" &&
            status_for(2)==L"Blocked" && projection.online_included_fields.empty() &&
            !projection.online_field_preview && projection.musicbrainz_detail_groups[0][0].candidate==evidence[0]);
    }
    // Real native controls and the production resize implementation.
    // The test uses an explicit client-size delta, independent of the
    // disposable host's monitor bounds or saved maximized placement.
    {
        RECT client{};
        require(GetClientRect(dialog,&client)!=FALSE);
        const auto bounds=[&](int id) {
            RECT rect{};
            require(GetWindowRect(GetDlgItem(dialog,id),&rect)!=FALSE);
            MapWindowPoints(HWND_DESKTOP,dialog,reinterpret_cast<POINT*>(&rect),2);
            return rect;
        };
        struct Row { int field,action; };
        const std::array<Row,9> rows{{
            {IDC_METADATA_MB_QUERY,IDC_METADATA_MB_SEARCH},
            {IDC_METADATA_NAME_QUERY,IDC_METADATA_NAME_CLEAR},
            {IDC_METADATA_TAG_QUERY,IDC_METADATA_TAG_CLEAR},
            {IDC_METADATA_TRACK_FILTER,IDC_METADATA_VISIBLE_WHITESPACE},
            {IDC_BATCH_LOCATION_FILTER,IDC_BATCH_LOCATION_NOTE},
            {IDC_BATCH_HISTORY_FILTER,IDC_BATCH_HISTORY_SOURCE_LABEL},
            {IDC_METADATA_MANUAL_INPUT,IDC_METADATA_USE_VALUE},
            {IDC_RULE_BROWSER_QUERY,IDC_RULE_BROWSER_SEARCH},
            {IDC_RULE_DRAFT_REPLACEMENT,IDC_RULE_DRAFT_PREVIEW}
        }};
        const std::array<int,5> search_actions{{IDC_METADATA_INSPECT_CUE,
            IDC_METADATA_GENERATE_CUE,IDC_METADATA_IMPORT_CANDIDATE,
            IDC_RULE_DRAFT_RESET,IDC_RULE_DRAFT_COPY}};
        std::array<RECT,9> fields{},actions{};
        std::array<RECT,5> search{};
        for(std::size_t i=0;i<rows.size();++i) {
            fields[i]=bounds(rows[i].field);
            actions[i]=bounds(rows[i].action);
            require(fields[i].right<=actions[i].left);
        }
        for(std::size_t i=0;i<search.size();++i) search[i]=bounds(search_actions[i]);
        const auto hint=bounds(IDC_BATCH_HINT),guide=bounds(IDC_BATCH_GUIDE);
        const auto token=bounds(IDC_METADATA_DISCOGS_TOKEN);
        const auto hint_text=read_control(dialog,IDC_BATCH_HINT);
        const auto query_text=read_control(dialog,IDC_METADATA_MB_QUERY);
        const auto revision=state->workflow_revision;
        const auto context=state->online_context_version.current();
        const int dx=MulDiv(160,state->active_dpi,96);
        const int dy=MulDiv(40,state->active_dpi,96);
        for(int repeat=0;repeat<2;++repeat) {
            resize_batch_dialog(*state,client.right+dx,client.bottom+dy);
            for(std::size_t i=0;i<rows.size();++i) {
                const auto f=bounds(rows[i].field),b=bounds(rows[i].action);
                require(f.left==fields[i].left && f.right==fields[i].right+dx &&
                    b.left==actions[i].left+dx && b.right==actions[i].right+dx &&
                    b.left-f.right==actions[i].left-fields[i].right);
            }
            for(std::size_t i=0;i<search.size();++i) {
                const auto b=bounds(search_actions[i]);
                require(b.left==search[i].left+dx && b.right==search[i].right+dx);
            }
            const auto grown_hint=bounds(IDC_BATCH_HINT),grown_guide=bounds(IDC_BATCH_GUIDE);
            const auto grown_token=bounds(IDC_METADATA_DISCOGS_TOKEN);
            require(grown_hint.left==hint.left && grown_hint.right==hint.right+dx &&
                grown_hint.top==hint.top+dy && grown_hint.bottom==hint.bottom+dy &&
                grown_guide.left==guide.left && grown_guide.right==guide.right+dx &&
                grown_guide.top==guide.top && grown_token.left==token.left &&
                grown_token.right==token.right+dx);
            resize_batch_dialog(*state,client.right,client.bottom);
            for(std::size_t i=0;i<rows.size();++i) {
                const auto f=bounds(rows[i].field),b=bounds(rows[i].action);
                require(f.left==fields[i].left && f.right==fields[i].right &&
                    b.left==actions[i].left && b.right==actions[i].right);
            }
            const auto restored=bounds(IDC_BATCH_HINT);
            require(EqualRect(&restored,&hint)!=FALSE);
        }
        require(read_control(dialog,IDC_BATCH_HINT)==hint_text &&
            read_control(dialog,IDC_METADATA_MB_QUERY)==query_text &&
            state->workflow_revision==revision && state->online_context_version.matches(context));
    }
    // Original foobar translation unit: the same edition review, staging
    // and grouped presentation used by the live Discogs completion path.
    // Detached synthetic metadata, not an authenticated provider response.
    {
        using namespace djmeta::online;
        const auto edition=discogs::parse_release(R"JSON({
            "id":4243,"title":"Synthetic edition","artists":[{"name":"Artist"}],
            "tracklist":[{"position":"1","title":"Track One (Extended Mix)","duration":"4:02"},
                         {"position":"2","title":"Track Two","duration":"4:02"}]
        })JSON",4243);
        djmeta::MetadataDocument doc;
        doc.fields={{"TITLE",{"Track One (Extended Mix)"}},{"ARTIST",{"Artist"}},
                    {"TRACKNUMBER",{"1/2"}},{"CUSTOM",{"Keep","Both"}}};
        const auto before=doc;
        const auto verified=review_discogs_physical_edition(doc,edition,242000);
        const auto good=group_musicbrainz_release_rows(verified);
        require(!physical_discogs_stageable_evidence(edition,doc,242000,verified).empty() &&
            !good.summary.empty() && native_candidate_status_label(good.summary.front())=="Review" &&
            doc==before);
        for(const auto* raw:{"2/2","1/3","1junk"}) {
            doc.fields[2].values={raw};
            const auto preserved=doc;
            const auto refused=review_discogs_physical_edition(doc,edition,242000);
            const auto grouped=group_musicbrainz_release_rows(refused);
            require(!grouped.summary.empty() &&
                native_candidate_status_label(grouped.summary.front())=="Unmatched" &&
                physical_discogs_stageable_evidence(edition,doc,242000,verified).empty() &&
                doc==preserved);
        }
        doc.fields[2].values={"1"};
        doc.fields.push_back({"TOTALTRACKS",{"2"}});
        auto separate=review_discogs_physical_edition(doc,edition,242000);
        require(!physical_discogs_stageable_evidence(edition,doc,242000,separate).empty() &&
            native_candidate_status_label(group_musicbrainz_release_rows(separate).summary.front())=="Review");
        doc.fields.push_back({"TRACKTOTAL",{"3"}});
        const auto preserved=doc;
        auto inconsistent=review_discogs_physical_edition(doc,edition,242000);
        require(native_candidate_status_label(group_musicbrainz_release_rows(inconsistent).summary.front())=="Unmatched" &&
            physical_discogs_stageable_evidence(edition,doc,242000,separate).empty() &&
            doc==preserved);
    }
    const auto modal_review=[&](std::wstring_view title,int answer,const std::function<void()>& mutation,
                                const std::function<void()>& invoke) {
        require(!qa_bulk_review_dialog_action);
        qa_review_modal_title=title;
        unsigned activations=0;
        std::exception_ptr callback_error;
        qa_bulk_review_dialog_action=[&](HWND modal) {
            ++activations;
            int reply=answer;
            try {
                if(answer==IDOK) {
                    const HWND guide=GetDlgItem(modal,IDC_WORKSPACE_HELP_TEXT);
                    const HWND close=GetDlgItem(modal,IDOK);
                    require(guide && close && IsWindowVisible(guide) &&
                        IsWindowEnabled(guide) && IsWindowVisible(close) && IsWindowEnabled(close));
                    const auto style=GetWindowLongPtrW(guide,GWL_STYLE);
                    require((style&(ES_MULTILINE|ES_READONLY|WS_VSCROLL|WS_TABSTOP))==
                        (ES_MULTILINE|ES_READONLY|WS_VSCROLL|WS_TABSTOP));
                    require(LOWORD(SendMessageW(modal,DM_GETDEFID,0,0))==IDOK);
                    const auto guide_text=read_control(modal,IDC_WORKSPACE_HELP_TEXT);
                    for(const auto* heading:{L"1. Find & compare",L"2. Review proposals",
                        L"3. Plan file locations",L"4. History",L"Precision CUE (optional)",
                        L"ALL FIVE WORKSPACE VIEWS ARE PREVIEW-ONLY"})
                        require(guide_text.find(heading)!=std::wstring::npos);
                    require(guide_text.size()>3000);
                    SendMessageW(guide,WM_CHAR,L'X',0);
                    require(read_control(modal,IDC_WORKSPACE_HELP_TEXT)==guide_text);
                } else {
                    require(GetDlgItem(modal,IDYES) && GetDlgItem(modal,IDNO));
                    require(LOWORD(SendMessageW(modal,DM_GETDEFID,0,0))==IDNO);
                }
                mutation();
            } catch(...) {callback_error=std::current_exception(); reply=answer==IDOK?IDOK:IDNO;}
            if(answer==IDOK) {
                qa_help_phase(L"Studio QA Help: closing through native command");
                SendMessageW(modal,WM_COMMAND,MAKEWPARAM(reply,BN_CLICKED),
                    reinterpret_cast<LPARAM>(GetDlgItem(modal,reply)));
                qa_help_phase(L"Studio QA Help: close command returned");
            } else {
                PostMessageW(modal,WM_COMMAND,MAKEWPARAM(reply,BN_CLICKED),
                    reinterpret_cast<LPARAM>(GetDlgItem(modal,reply)));
            }
        };
        HHOOK hook=nullptr;
        wchar_t original_title[512]{};
        if(answer==IDOK) {
            GetWindowTextW(dialog,original_title,512);
            qa_help_modal_owner=dialog;
            qa_help_phase(L"Studio QA Help: observer armed");
            hook=SetWindowsHookExW(WH_CALLWNDPROCRET,qa_help_modal_init_hook,nullptr,GetCurrentThreadId());
        } else {
            hook=SetWindowsHookExW(WH_CBT,qa_bulk_review_dialog_hook,nullptr,GetCurrentThreadId());
        }
        if(!hook) {
            if(qa_help_modal_owner && IsWindow(dialog)) SetWindowTextW(dialog,original_title);
            qa_help_modal_owner=nullptr;
            qa_bulk_review_dialog_action={};
            qa_review_modal_title=L"Confirm bulk metadata review";
            throw std::runtime_error("Native modal QA observer unavailable");
        }
        std::exception_ptr application_error;
        try {invoke();}
        catch(...) {application_error=std::current_exception();}
        UnhookWindowsHookEx(hook);
        if(qa_help_modal_window && IsWindow(qa_help_modal_window))
            KillTimer(qa_help_modal_window,kQaHelpTimer);
        qa_help_modal_window=nullptr;
        if(qa_help_modal_owner && IsWindow(dialog)) SetWindowTextW(dialog,original_title);
        qa_help_modal_owner=nullptr;
        qa_bulk_review_dialog_action={};
        qa_review_modal_title=L"Confirm bulk metadata review";
        if(callback_error) std::rethrow_exception(callback_error);
        if(activations==0 && application_error) std::rethrow_exception(application_error);
        require(activations==1);
        if(application_error) std::rethrow_exception(application_error);
    };
    const auto require_owned_modal_tab_veto=[&] {
        const int tab=TabCtrl_GetCurSel(state->tabs);
        const auto context=state->online_context_version.current();
        const auto revision=state->workflow_revision;
        const auto hint=read_control(dialog,IDC_BATCH_HINT);
        require(state->receipt_modal_active && state->receipt_modal_tab==tab && tab>=0 && tab<=4);
        NMHDR notice{state->tabs,IDC_BATCH_TABS,TCN_SELCHANGING};
        require(SendMessageW(dialog,WM_NOTIFY,IDC_BATCH_TABS,
            reinterpret_cast<LPARAM>(&notice))==TRUE);
        // Simulate an already-changed native selection and deliver the
        // original notification, not a call to a test-only guard.
        const int other=tab==3?0:3;
        TabCtrl_SetCurSel(state->tabs,other);
        require(TabCtrl_GetCurSel(state->tabs)==other);
        notice.code=TCN_SELCHANGE;
        SendMessageW(dialog,WM_NOTIFY,IDC_BATCH_TABS,reinterpret_cast<LPARAM>(&notice));
        require(TabCtrl_GetCurSel(state->tabs)==tab && state->plan_review_visible &&
            state->online_context_version.matches(context) && state->workflow_revision==revision &&
            read_control(dialog,IDC_BATCH_HINT)==hint);
    };
    {
        const auto sources=state->entries.size();
        const auto first=state->entries[0].handle;
        const auto fingerprint=state->entries[0].input_fingerprint;
        const auto refresh_version=state->online_context_version.current();
        state->cue_value_preview.emplace();
        // Seed source-bound evidence and explicit staging independently of
        // the current physical capture. No provider or writer is invoked.
        state->online_field_snapshot.emplace();
        state->online_physical_edition.emplace();
        state->online_field_preview.emplace();
        state->online_edition_source=0;
        state->online_included_fields={0};
        state->online_date_targets={{0,"DATE"}};
        state->cue_return=PreviewState::CueReturnIdentity{0,"synthetic-key","synthetic-guard"};
        state->next_cue_cursor=9;
        state->cue_inspections.receipts.emplace(0,djmeta::CueQueueReceipt{});
        const auto queue_epoch=state->cue_inspections.epoch;
        state->musicbrainz_page_identity="synthetic-old-source";
        state->musicbrainz_page_one_path="/old-page";
        state->musicbrainz_page_strategy="synthetic";
        state->musicbrainz_result_page=2;
        state->musicbrainz_page_attempt_total=3;
        state->musicbrainz_more_pages=true;
        const auto old_evidence_retained=[&] {
            return state->online_field_snapshot && state->online_physical_edition &&
                state->online_field_preview && state->online_edition_source==0 &&
                state->online_included_fields==std::vector<std::size_t>{0} &&
                state->online_date_targets.size()==1 && state->cue_return &&
                state->next_cue_cursor==9 && state->cue_inspections.receipts.count(0)==1 &&
                state->cue_inspections.epoch==queue_epoch &&
                state->musicbrainz_page_identity=="synthetic-old-source" &&
                state->musicbrainz_result_page==2 && state->musicbrainz_more_pages;
        };
        require(old_evidence_retained());
        // Exercise the real WM_COMMAND, not only the refresh helper: the
        // generic command cancellation must not preempt the No decision.
        require(!g_cue_target_job && !state->cue_target_job);
        auto refreshing_job=std::make_shared<ExternalCueTargetJob>();
        g_cue_target_job=state->cue_target_job=refreshing_job->cancel;
        const auto dispatch_refresh=[&] {
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_BATCH_REFRESH,BN_CLICKED),0);
        };
        modal_review(L"Refresh preview only",IDNO,[&] {
            require(!refreshing_job->cancel->stop_requested());
        },dispatch_refresh);
        require(state->online_context_version.matches(refresh_version) && state->cue_value_preview &&
                !state->refreshing && !refreshing_job->cancel->stop_requested() &&
                old_evidence_retained());
        modal_review(L"Refresh preview only",IDYES,[&] {
            require(!refreshing_job->cancel->stop_requested());
        },dispatch_refresh);
        require(refreshing_job->cancel->stop_requested());
        const auto refreshed_hint=read_control(dialog,IDC_BATCH_HINT);
        consume_external_cue_target_job(dialog,state->workspace_generation,refresh_version,refreshing_job,false);
        require(!g_cue_target_job && !state->cue_target_job &&
                read_control(dialog,IDC_BATCH_HINT)==refreshed_hint);
        require(!state->online_context_version.matches(refresh_version) && !state->cue_value_preview &&
                !state->refreshing && !state->stale && !state->last_preview_undo &&
                state->entries.size()==sources && state->entries[0].handle==first &&
                state->entries[0].input_fingerprint==fingerprint);
        require(!state->online_field_snapshot && !state->online_physical_edition &&
            !state->online_field_preview && state->online_included_fields.empty() &&
            state->online_date_targets.empty() &&
            state->online_edition_source==(std::numeric_limits<std::size_t>::max)() &&
            !state->online_raw_route_valid && !state->cue_return &&
            state->next_cue_cursor==0 && state->cue_inspections.receipts.empty() &&
            state->cue_inspections.epoch>queue_epoch &&
            state->cue_inspections.plan==current_cue_plan_rows(*state,current_batch_route_inputs(*state)) &&
            state->musicbrainz_page_identity.empty() && state->musicbrainz_page_one_path.empty() &&
            state->musicbrainz_page_strategy.empty() && state->musicbrainz_result_page==0 &&
            state->musicbrainz_page_attempt_total==0 && !state->musicbrainz_more_pages);
        const auto after_refresh=current_unified_preview_decision(*state,state->entries.size());
        require(after_refresh.preview_allowed &&
            refreshed_hint.find(after_refresh.reason)!=std::wstring::npos);
        // Force a real invalid route on the Refresh helper after consent.
        // Its failure must lock the old capture, then a valid refresh must
        // restore all read-only controls previously disabled by stale.
        const auto prior_pattern=read_control(dialog,IDC_BATCH_PATTERN);
        SetDlgItemTextW(dialog,IDC_BATCH_PATTERN,L"");
        bool refresh_refused=false;
        try {
            modal_review(L"Refresh preview only",IDYES,[] {},
                [&] {refresh_workspace_snapshot(*state);});
        } catch(const std::invalid_argument&) {refresh_refused=true;}
        require(refresh_refused && state->stale && !state->refreshing &&
            !IsWindowEnabled(GetDlgItem(dialog,IDC_BATCH_COPY_AUDIT)) &&
            !IsWindowEnabled(GetDlgItem(dialog,IDC_BATCH_COPY_ISSUES)));
        SetDlgItemTextW(dialog,IDC_BATCH_PATTERN,prior_pattern.c_str());
        modal_review(L"Refresh preview only",IDYES,[] {},dispatch_refresh);
        require(!state->stale && !state->refreshing &&
            IsWindowEnabled(GetDlgItem(dialog,IDC_BATCH_COPY_AUDIT)) &&
            IsWindowEnabled(GetDlgItem(dialog,IDC_BATCH_COPY_ISSUES)) &&
            current_unified_preview_decision(*state,state->entries.size()).preview_allowed &&
            state->entries[0].handle==first && state->entries[0].input_fingerprint==fingerprint);
    }
    // Deliver actual HWND network completion messages while a source check
    // is active. Each provider keeps its finished job until the original
    // validator reposts the notification; duplicates never republish.
    {
        const auto hint=read_control(dialog,IDC_BATCH_HINT);
        const auto context=state->online_context_version.current();
        const auto history=state->preview_history.events().size();
        const auto selected=state->selected_track_index;
        const auto candidates=state->candidate_rows.size();
        for(auto* slot:{&state->discogs_request,&state->musicbrainz_request,
                &state->beatport_public_request}) {
            require(!state->discogs_request && !state->musicbrainz_request &&
                !state->beatport_public_request && !state->provider_completion_deferred);
            auto job=std::make_shared<ReadOnlyNetworkJob>();
            job->finished.store(true,std::memory_order_release);
            *slot=job;
            state->online_user_cancel_requested=true;
            state->checking_snapshot=true;
            for(int i=0;i<3;++i)
                SendMessageW(dialog,kReadOnlyNetworkDoneMessage,0,0);
            require(*slot==job && state->provider_completion_deferred &&
                state->online_user_cancel_requested &&
                read_control(dialog,IDC_BATCH_HINT)==hint &&
                state->online_context_version.matches(context) &&
                state->candidate_rows.size()==candidates &&
                state->selected_track_index==selected);
            MSG wake{};
            require(!PeekMessageW(&wake,dialog,kReadOnlyNetworkDoneMessage,
                kReadOnlyNetworkDoneMessage,PM_REMOVE));
            state->checking_snapshot=false;
            revalidate_workspace(*state,true);
            require(!state->stale && *slot==job && !state->provider_completion_deferred);
            require(PeekMessageW(&wake,dialog,kReadOnlyNetworkDoneMessage,
                kReadOnlyNetworkDoneMessage,PM_REMOVE)!=FALSE);
            DispatchMessageW(&wake);
            require(!*slot && !state->online_user_cancel_requested &&
                read_control(dialog,IDC_BATCH_HINT).find(L"Lookup cancelled.")==0 &&
                state->online_context_version.matches(context) &&
                state->candidate_rows.size()==candidates &&
                state->preview_history.events().size()==history);
            require(!PeekMessageW(&wake,dialog,kReadOnlyNetworkDoneMessage,
                kReadOnlyNetworkDoneMessage,PM_REMOVE));
            const auto cancellation_hint=read_control(dialog,IDC_BATCH_HINT);
            SendMessageW(dialog,kReadOnlyNetworkDoneMessage,0,0);
            require(read_control(dialog,IDC_BATCH_HINT)==cancellation_hint);
            SetDlgItemTextW(dialog,IDC_BATCH_HINT,hint.c_str());
            // At the original completion's control publication boundary a
            // newer finished job can deliver a real nested HWND completion.
            // The old cancellation may not overwrite its status or consume it.
            auto old=std::make_shared<ReadOnlyNetworkJob>();
            auto replacement=std::make_shared<ReadOnlyNetworkJob>();
            old->finished.store(true,std::memory_order_release);
            replacement->finished.store(true,std::memory_order_release);
            *slot=old;
            state->online_user_cancel_requested=true;
            bool nested=false;
            g_qa_provider_completion_hook=[&](PreviewState& live) {
                *slot=replacement;
                live.online_user_cancel_requested=true;
                SetDlgItemTextW(dialog,IDC_BATCH_HINT,L"Synthetic newer lookup status");
                SendMessageW(dialog,kReadOnlyNetworkDoneMessage,0,0);
                nested=*slot==replacement && live.provider_completion_active &&
                    live.provider_completion_deferred;
            };
            SendMessageW(dialog,kReadOnlyNetworkDoneMessage,0,0);
            require(!g_qa_provider_completion_hook && nested && *slot==replacement &&
                !state->provider_completion_active && !state->provider_completion_deferred &&
                read_control(dialog,IDC_BATCH_HINT)==L"Synthetic newer lookup status" &&
                state->preview_history.events().size()==history);
            require(PeekMessageW(&wake,dialog,kReadOnlyNetworkDoneMessage,
                kReadOnlyNetworkDoneMessage,PM_REMOVE)!=FALSE);
            DispatchMessageW(&wake);
            require(!*slot && !state->provider_completion_active &&
                !state->online_user_cancel_requested &&
                read_control(dialog,IDC_BATCH_HINT).find(L"Lookup cancelled.")==0 &&
                state->online_context_version.matches(context) &&
                state->candidate_rows.size()==candidates &&
                state->preview_history.events().size()==history);
            SetDlgItemTextW(dialog,IDC_BATCH_HINT,hint.c_str());
        }
    }
    // Deliver the actual three native navigation commands with an occupied
    // worker slot. No navigation may be consumed until Inspect can run.
    // Synthetic job identity only; the real SDK worker is exercised below.
    for(const bool same_workspace:{true,false}) {
        for(const int command:{41301,IDC_BATCH_NEXT_CUE,IDC_BATCH_BACK_TO_CUE}) {
            require(!g_cue_target_job && !state->cue_target_job);
            const auto prior_source=state->selected_track_index;
            const auto prior_cursor=state->next_cue_cursor;
            const auto prior_page=TabCtrl_GetCurSel(state->tabs);
            const auto prior_context=state->online_context_version.current();
            const auto prior_return=state->cue_return.has_value();
            const auto prior_candidates=state->candidate_rows.size();
            const auto prior_hint=read_control(dialog,IDC_BATCH_HINT);
            const auto occupied=std::make_shared<std::stop_source>();
            g_cue_target_job=occupied;
            if(same_workspace) state->cue_target_job=occupied;
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(command,BN_CLICKED),0);
            const bool preserved=g_cue_target_job==occupied &&
                (same_workspace?state->cue_target_job==occupied:!state->cue_target_job) &&
                occupied->stop_requested()==same_workspace &&
                state->selected_track_index==prior_source &&
                state->next_cue_cursor==prior_cursor &&
                TabCtrl_GetCurSel(state->tabs)==prior_page &&
                state->online_context_version.matches(prior_context) &&
                state->cue_return.has_value()==prior_return &&
                state->candidate_rows.size()==prior_candidates &&
                read_control(dialog,IDC_BATCH_HINT).find(L"Retry this navigation")!=std::wstring::npos;
            state->cue_target_job.reset();
            g_cue_target_job.reset();
            SetDlgItemTextW(dialog,IDC_BATCH_HINT,prior_hint.c_str());
            require(preserved);
        }
    }
    // Native cancellation completion must release the occupied slot exactly
    // once, and must never overwrite a later view's hint. The SDK worker's
    // real completion and physical target observations are tested below.
    {
        const auto saved_hint=read_control(dialog,IDC_BATCH_HINT);
        const auto saved_caption=read_control(dialog,IDC_METADATA_INSPECT_CUE);
        const bool saved_candidate=state->show_candidate;
        const bool saved_closing=state->online_close_requested;
        const bool saved_precision=state->precision_page_visible;
        const bool saved_plan=state->plan_review_visible;
        state->show_candidate=true;
        const auto candidate_count=state->candidate_rows.size();
        const auto queue_before=state->cue_inspections.export_tsv(captured_cue_carriers(*state));
        for(const int scenario:{0,1,2,3,4,5}) {
            require(!g_cue_target_job && !state->cue_target_job);
            state->online_close_requested=scenario==3;
            state->precision_page_visible=scenario==4;
            state->plan_review_visible=scenario==5;
            auto cancelled_job=std::make_shared<ExternalCueTargetJob>();
            g_cue_target_job=state->cue_target_job=cancelled_job->cancel;
            const auto context=state->online_context_version.current();
            SetDlgItemTextW(dialog,IDC_METADATA_INSPECT_CUE,L"Cancel CUE");
            SetDlgItemTextW(dialog,IDC_BATCH_HINT,kCueTargetCheckingHint);
            if(scenario==0) {
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_METADATA_INSPECT_CUE,BN_CLICKED),0);
                require(cancelled_job->cancel->stop_requested() &&
                    read_control(dialog,IDC_BATCH_HINT)==kCueTargetCancellingHint);
            } else if(scenario!=2) {
                cancelled_job->cancel->request_stop();
            }
            if(scenario==1)
                SetDlgItemTextW(dialog,IDC_BATCH_HINT,L"Newer native review notice");
            const auto hint_before=read_control(dialog,IDC_BATCH_HINT);
            consume_external_cue_target_job(dialog,state->workspace_generation,context,cancelled_job,scenario==2);
            const auto expected_hint=(scenario==0 || scenario==2)
                ? std::wstring(kCueTargetCancelledHint):hint_before;
            require(!g_cue_target_job && !state->cue_target_job &&
                read_control(dialog,IDC_METADATA_INSPECT_CUE)==L"Inspect CUE" &&
                read_control(dialog,IDC_BATCH_HINT)==expected_hint &&
                state->candidate_rows.size()==candidate_count &&
                state->cue_inspections.export_tsv(captured_cue_carriers(*state))==queue_before);
            // A duplicate callback cannot release a newly occupied slot.
            auto newer_job=std::make_shared<std::stop_source>();
            g_cue_target_job=state->cue_target_job=newer_job;
            consume_external_cue_target_job(dialog,state->workspace_generation,context,cancelled_job,false);
            require(g_cue_target_job==newer_job && state->cue_target_job==newer_job &&
                !newer_job->stop_requested() && read_control(dialog,IDC_BATCH_HINT)==expected_hint);
            g_cue_target_job.reset();
            state->cue_target_job.reset();
        }
        state->show_candidate=saved_candidate;
        state->online_close_requested=saved_closing;
        state->precision_page_visible=saved_precision;
        state->plan_review_visible=saved_plan;
        SetDlgItemTextW(dialog,IDC_METADATA_INSPECT_CUE,saved_caption.c_str());
        SetDlgItemTextW(dialog,IDC_BATCH_HINT,saved_hint.c_str());
    }
    // The real parent History observer must not record a successful CUE
    // preview after its own reentrant review retires the captured context.
    for(const int mutation:{0,1,2,3}) {
        const auto generation=g_workspace_generation;
        const bool stale=state->stale,refreshing=state->refreshing;
        struct RestoreHistoryOwner {
            PreviewState* state; std::uint64_t generation; bool stale,refreshing;
            ~RestoreHistoryOwner() {
                g_workspace_generation=generation;
                state->stale=stale; state->refreshing=refreshing;
            }
        } restore{state,generation,stale,refreshing};
        const auto events=state->preview_history.events().size();
        unsigned checks=0;
        const auto recorder=make_precision_history_recorder(dialog,{0},[&] {
            ++checks;
            if(mutation==0) ++g_workspace_generation;
            if(mutation==1) state->refreshing=true;
            if(mutation==2) state->stale=true;
            return std::wstring{};
        });
        if(mutation==3) ++g_workspace_generation; // already retired before dispatch
        require(recorder(1,1)==0 && checks==(mutation==3?0u:1u) &&
            state->preview_history.events().size()==events);
    }
    const auto seed=[&] {
        state->online_raw_route_valid=true;
        state->online_raw_route_before="synthetic-before";
        state->online_raw_route_after="synthetic-after";
        state->cue_postimage_snapshot.emplace();
        state->cue_value_preview.emplace();
        state->cue_value_preview_indices={0};
        // Detect a missing actual owner-data refresh, not just helper calls.
        ListView_SetItemCountEx(state->list,777,LVSICF_NOSCROLL);
    };
    seed();
    auto version=state->online_context_version.current();
    SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_METADATA_MB_QUERY,EN_SETFOCUS),0);
    require(state->online_context_version.matches(version) && state->online_raw_route_valid);
    SetDlgItemTextW(dialog,IDC_METADATA_MB_QUERY,L"Synthetic original query edit");
    require(!state->online_context_version.matches(version));
    require(!state->online_raw_route_valid && state->online_raw_route_after.empty());
    require(!state->cue_postimage_snapshot && !state->cue_value_preview &&
            state->cue_value_preview_indices.empty());
    require(ListView_GetItemCount(state->list)==static_cast<int>(state->view_order.size()));
    require(state->table.rows.size()==state->entries.size() && !state->stale);
    // Editing back cannot re-authorize a response captured before the edit.
    SetDlgItemTextW(dialog,IDC_METADATA_MB_QUERY,L"");
    require(!state->online_context_version.matches(version));
    seed();
    version=state->online_context_version.current();
    SendDlgItemMessageW(dialog,IDC_METADATA_ONLINE_PROVIDER,CB_SETCURSEL,1,0);
    SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_METADATA_ONLINE_PROVIDER,CBN_SELCHANGE),
        reinterpret_cast<LPARAM>(GetDlgItem(dialog,IDC_METADATA_ONLINE_PROVIDER)));
    require(state->discogs_provider_selected && !state->online_context_version.matches(version));
    require(!state->online_raw_route_valid && !state->cue_postimage_snapshot &&
            !state->cue_value_preview && state->cue_value_preview_indices.empty());
    require(ListView_GetItemCount(state->list)==static_cast<int>(state->view_order.size()));
    require(!state->stale);
    // This gate is mandatory: a hidden/non-Find grid must not skip scope QA.
    require(state->metadata_track_list != nullptr);
    const auto original_entries=state->entries;
    const auto original_table=state->table;
    const auto original_analyses=state->analyses;
    const auto original_decisions=state->review_decisions;
    const auto original_order=state->track_view_order;
    const auto original_summaries=state->track_summaries;
    const auto original_labels=state->cached_track_sort_labels;
    const auto original_ascending=state->cached_name_order_ascending;
    const auto original_descending=state->cached_name_order_descending;
    const auto original_discovery=state->track_discovery;
    const auto original_grid=state->track_grid;
    const auto original_detail=state->selected_track_index;
    const auto original_selected=selected_native_view_ids(
        state->metadata_track_list,state->track_view_order);
    const bool original_candidate=state->show_candidate;
    const bool original_updating=state->updating_track_selection;
    const auto restore=[&] {
        state->updating_track_selection=true;
        state->entries=original_entries;
        state->table=original_table;
        state->analyses=original_analyses;
        state->review_decisions=original_decisions;
        state->track_view_order=original_order;
        state->track_summaries=original_summaries;
        state->cached_track_sort_labels=original_labels;
        state->cached_name_order_ascending=original_ascending;
        state->cached_name_order_descending=original_descending;
        state->track_discovery=original_discovery;
        state->track_grid=original_grid;
        state->selected_track_index=original_detail;
        state->show_candidate=original_candidate;
        state->stale=false;
        ListView_SetItemCountEx(state->metadata_track_list,
            static_cast<int>(original_order.size()),LVSICF_NOSCROLL);
        restore_native_view_selection(state->metadata_track_list,original_order,
            original_selected,state->selected_track_index);
        state->updating_track_selection=original_updating;
        publish_marked_precision_cue_gate(*state);
    };
    try {
        // Synthetic captured records only. SDK handles are identities; no
        // files are created/read, and no writer is invoked. A later negative
        // Generate dispatch must reject the joint plan before physical I/O.
        state->updating_track_selection=true;
        state->show_candidate=true;
        state->entries.resize(12);
        for(std::size_t i=0;i<state->entries.size();++i) {
            auto& entry=state->entries[i];
            entry.input.source_path="file://C:/mms-synthetic-scope/track-"+
                std::to_string(i)+".mp3";
            metadb::get()->handle_create(entry.handle,
                make_playable_location(entry.input.source_path.c_str(),0));
            entry.input.physical_source_qualified=true;
            entry.observed_physical_key="synthetic-id-"+std::to_string(i);
            entry.observed_source_guard="synthetic-guard-"+std::to_string(i);
        }
        // Scope-only fixtures must still present a consistent joint plan.
        // These are synthetic analysis/route values, not host observations.
        state->analyses.assign(12,original_analyses.front());
        state->review_decisions.assign(12,original_decisions.front());
        state->table=djmeta::describe_batch_preview(current_batch_route_inputs(*state));
        const auto project=[&](std::vector<std::size_t> order,
                               std::vector<std::size_t> selected,
                               bool notify=true) {
            // Suppress all interim owner-data notifications, including
            // SetItemCountEx. The fixture's outer setup flag is not a user
            // event: explicitly leave rebuilding for the final notification.
            const bool was_updating=state->updating_track_selection;
            state->updating_track_selection=true;
            state->track_view_order=std::move(order);
            ListView_SetItemCountEx(state->metadata_track_list,
                static_cast<int>(state->track_view_order.size()),LVSICF_NOSCROLL);
            restore_native_view_selection(state->metadata_track_list,
                state->track_view_order,selected,state->selected_track_index);
            state->updating_track_selection=false;
            if(notify) {
                // A mark-only event does not retarget a synthetic source or
                // probe a file. It must publish the real completed gate.
                NMLISTVIEW changed{};
                changed.hdr.hwndFrom=state->metadata_track_list;
                changed.hdr.idFrom=IDC_METADATA_TRACK_LIST;
                changed.hdr.code=LVN_ITEMCHANGED;
                SendMessageW(dialog,WM_NOTIFY,IDC_METADATA_TRACK_LIST,
                    reinterpret_cast<LPARAM>(&changed));
            }
            state->updating_track_selection=was_updating;
        };
        const auto accepted=[&](std::vector<std::size_t> expected) {
            // A failed host gate must identify the scenario and exact state,
            // rather than being mistaken for a source-identity regression.
            std::vector<std::size_t> actual;
            try { actual=marked_precision_cue_sources(*state); }
            catch(const std::invalid_argument& error) {
                throw std::runtime_error(
                    "Studio QA accepted #"+std::to_string(assertion_number+1)+
                    " stale="+std::to_string(state->stale)+
                    " refreshing="+std::to_string(state->refreshing)+
                    " grid="+std::to_string(state->metadata_track_list!=nullptr)+
                    " candidate="+std::to_string(state->show_candidate)+
                    ": "+error.what());
            }
            require(actual==expected);
            require(IsWindowEnabled(GetDlgItem(dialog,IDC_METADATA_GENERATE_CUE))!=FALSE);
        };
        const auto rejected=[&] {
            bool blocked=false;
            try { (void)marked_precision_cue_sources(*state); }
            catch(const std::invalid_argument&) { blocked=true; }
            require(blocked && !marked_precision_cue_ready(*state));
        };
        // More than eight captured records, exactly two marked. The returned
        // identities follow the visible projection, never the entire batch.
        project({0,1,2,3,4,5,6,7,8,9,10,11},{2,10}); accepted({2,10});
        // Programmatic remaps have no committed user event. Explicitly
        // publish once after the final projection, as CUE navigation does.
        project({2,10},{},false);
        require(!publish_marked_precision_cue_gate(*state).preview_allowed &&
            !IsWindowEnabled(GetDlgItem(dialog,IDC_METADATA_GENERATE_CUE)));
        project({2,10},{2,10},false);
        require(publish_marked_precision_cue_gate(*state).preview_allowed);
        accepted({2,10});
        project({11,10,9,8,7,6,5,4,3,2,1,0},{2,10}); accepted({10,2});
        project({10,7,2},{2,10}); accepted({10,2});
        project({7,2},{2,10}); accepted({2}); // hidden identity 10 excluded
        project({7,2},{}); rejected();
        require(!IsWindowEnabled(GetDlgItem(dialog,IDC_METADATA_GENERATE_CUE)));
        // Owner-data range events update the real native admission without
        // selecting an arbitrary detail source or invoking the SDK.
        const auto range_notice=[&](int first,int last,UINT old_state,UINT new_state) {
            NMLVODSTATECHANGE change{};
            change.hdr.hwndFrom=state->metadata_track_list;
            change.hdr.idFrom=IDC_METADATA_TRACK_LIST;
            change.hdr.code=LVN_ODSTATECHANGED;
            change.iFrom=first; change.iTo=last;
            change.uOldState=old_state; change.uNewState=new_state;
            const bool was_updating=state->updating_track_selection;
            state->updating_track_selection=false;
            SendMessageW(dialog,WM_NOTIFY,IDC_METADATA_TRACK_LIST,
                reinterpret_cast<LPARAM>(&change));
            state->updating_track_selection=was_updating;
        };
        const auto detail_before_range=state->selected_track_index;
        project({2,10},{2,10},false);
        range_notice(0,1,0,LVIS_SELECTED);
        accepted({2,10});
        require(state->selected_track_index==detail_before_range);
        project({2,10},{},false);
        range_notice(0,1,LVIS_SELECTED,0);
        rejected();
        require(!IsWindowEnabled(GetDlgItem(dialog,IDC_METADATA_GENERATE_CUE)) &&
            state->selected_track_index==detail_before_range);
        // Existing provider includes pin the current detail source. The
        // actual owner-data notification is post-change, so restore its
        // prohibited marks instead of silently discarding the evidence.
        {
            const auto saved_included=state->online_included_fields;
            const auto saved_detail=state->selected_track_index;
            const auto epoch=state->online_context_version.current();
            state->selected_track_index=2;
            state->online_included_fields={0};
            project({2,10},{2,10},false);
            range_notice(1,1,0,LVIS_SELECTED);
            require(selected_native_view_ids(state->metadata_track_list,state->track_view_order)==
                    std::vector<std::size_t>{2} &&
                state->selected_track_index==2 &&
                state->online_included_fields==std::vector<std::size_t>{0} &&
                state->online_context_version.matches(epoch));
            project({2,10},{},false);
            range_notice(0,1,LVIS_SELECTED,0);
            require(selected_native_view_ids(state->metadata_track_list,state->track_view_order)==
                    std::vector<std::size_t>{2} &&
                state->online_context_version.matches(epoch));
            // Exercise the real ITEMCHANGED fallback too: no ITEMCHANGING
            // veto is guaranteed for a virtual ListView.
            project({2,10},{2,10},false);
            NMLISTVIEW change{};
            change.hdr.hwndFrom=state->metadata_track_list;
            change.hdr.idFrom=IDC_METADATA_TRACK_LIST;
            change.hdr.code=LVN_ITEMCHANGED;
            change.iItem=1; change.uChanged=LVIF_STATE;
            change.uOldState=0; change.uNewState=LVIS_SELECTED;
            state->updating_track_selection=false;
            SendMessageW(dialog,WM_NOTIFY,IDC_METADATA_TRACK_LIST,
                reinterpret_cast<LPARAM>(&change));
            state->updating_track_selection=true;
            require(selected_native_view_ids(state->metadata_track_list,state->track_view_order)==
                    std::vector<std::size_t>{2} &&
                state->selected_track_index==2 &&
                state->online_included_fields==std::vector<std::size_t>{0} &&
                state->online_context_version.matches(epoch));
            state->online_included_fields=saved_included;
            state->selected_track_index=saved_detail;
        }
        // Exercise the new common native CUE selection transaction against
        // the ORIGINAL owner-data HWND, independent of physical SDK probes.
        const auto saved_navigation_detail=state->selected_track_index;
        project({2,10},{2},false);
        const auto navigation_entry=state->entries[10];
        require(cue_navigation_source_current(*state,10,navigation_entry));
        require(select_cue_navigation_target(*state,10) &&
            state->selected_track_index==10 &&
            selected_native_view_ids(state->metadata_track_list,state->track_view_order)==
                std::vector<std::size_t>{10});
        project({2,10,10},{2},false);
        require(!select_cue_navigation_target(*state,10) &&
            state->selected_track_index==10 &&
            selected_native_view_ids(state->metadata_track_list,state->track_view_order)==
                std::vector<std::size_t>{2});
        project({2,10,12},{2},false);
        require(!select_cue_navigation_target(*state,10) &&
            selected_native_view_ids(state->metadata_track_list,state->track_view_order)==
                std::vector<std::size_t>{2});
        state->entries[10].observed_source_guard="new-version";
        require(!cue_navigation_source_current(*state,10,navigation_entry));
        state->entries[10].observed_source_guard=navigation_entry.observed_source_guard;
        require(cue_navigation_source_current(*state,10,navigation_entry) &&
            !cue_navigation_source_current(*state,12,navigation_entry));
        state->selected_track_index=saved_navigation_detail;
        project({0,1,2,3,4,5,6,7,8},{0,1,2,3,4,5,6,7,8}); rejected();
        project({2,2},{2}); rejected(); // ambiguous row-to-source mapping
        project({2,10},{2,10}); accepted({2,10});
        state->entries[10].observed_physical_key=state->entries[2].observed_physical_key;
        rejected();
        state->entries[10].observed_physical_key="synthetic-id-10";
        state->entries[10].observed_source_guard.clear(); rejected();
        state->entries[10].observed_source_guard="synthetic-guard-10";
        state->entries[10].input.source_path="file://C:/mms-synthetic-scope/not-mp3.flac";
        rejected();
        state->entries[10].input.source_path="file://C:/mms-synthetic-scope/track-10.mp3";
        metadb::get()->handle_create(state->entries[10].handle,
            make_playable_location(state->entries[10].input.source_path.c_str(),1));
        rejected(); // a virtual subsong must never become a physical CUE input
        metadb::get()->handle_create(state->entries[10].handle,
            make_playable_location(state->entries[10].input.source_path.c_str(),0));
        state->stale=true; rejected(); state->stale=false;
        state->show_candidate=false; rejected(); state->show_candidate=true;
        project({2,10},{2,10}); accepted({2,10});
        // A nested command must never interpret the already-running source
        // validator's no-op return as a successful fresh physical check.
        const auto in_flight_marks=selected_native_view_ids(state->metadata_track_list,state->track_view_order);
        state->checking_snapshot=true;
        const auto checking_gate=publish_marked_precision_cue_gate(*state);
        require(!checking_gate.preview_allowed &&
            checking_gate.reason==kSourceValidationPending &&
            !IsWindowEnabled(GetDlgItem(dialog,IDC_METADATA_GENERATE_CUE)));
        SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_METADATA_GENERATE_CUE,BN_CLICKED),0);
        require(!state->precision_page_visible &&
            read_control(dialog,IDC_BATCH_HINT)==checking_gate.reason &&
            selected_native_view_ids(state->metadata_track_list,state->track_view_order)==in_flight_marks);
        // A real owner-data mark notification during checking may not
        // replace the captured detail source or invalidate its evidence.
        const auto checking_detail=state->selected_track_index;
        const auto checking_context=state->online_context_version.current();
        project({2,10},{2},false);
        state->selected_track_index=2;
        state->updating_track_selection=false;
        ListView_SetItemState(state->metadata_track_list,1,LVIS_SELECTED,LVIS_SELECTED);
        NMLISTVIEW checking_mark{};
        checking_mark.hdr={state->metadata_track_list,IDC_METADATA_TRACK_LIST,LVN_ITEMCHANGED};
        checking_mark.iItem=1; checking_mark.uChanged=LVIF_STATE;
        checking_mark.uOldState=0; checking_mark.uNewState=LVIS_SELECTED;
        SendMessageW(dialog,WM_NOTIFY,IDC_METADATA_TRACK_LIST,reinterpret_cast<LPARAM>(&checking_mark));
        require(state->selected_track_index==2 &&
            selected_native_view_ids(state->metadata_track_list,state->track_view_order)==
                std::vector<std::size_t>{2} &&
            state->online_context_version.matches(checking_context));
        state->selected_track_index=checking_detail;
        state->checking_snapshot=false;
        project({2,10},{2,10}); accepted({2,10});
        // A physically admissible marked scope is not enough when the
        // original joint route audit rejects the current table. Exercise
        // the actual native notification and disabled command dispatch.
        ++state->table.raw_collision_items;
        project({2,10},{2,10});
        const auto denied_gate=marked_precision_cue_decision(*state);
        require(!denied_gate.preview_allowed &&
            denied_gate.reason.find(L"file plan stale")!=std::wstring::npos &&
            !IsWindowEnabled(GetDlgItem(dialog,IDC_METADATA_GENERATE_CUE)) &&
            read_control(dialog,IDC_BATCH_HINT).find(denied_gate.reason)!=std::wstring::npos);
        // The real disabled-button command must return synchronously,
        // report the same denial inline, and never enter a modal loop or
        // open the child. No hook or simulated approval is needed.
        SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_METADATA_GENERATE_CUE,BN_CLICKED),0);
        require(!state->precision_page_visible &&
            !IsWindowEnabled(GetDlgItem(dialog,IDC_METADATA_GENERATE_CUE)) &&
            read_control(dialog,IDC_BATCH_HINT)==denied_gate.reason);
        project({2,10},{});
        const auto empty_gate=marked_precision_cue_decision(*state);
        require(!empty_gate.preview_allowed);
        SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_METADATA_GENERATE_CUE,BN_CLICKED),0);
        require(!state->precision_page_visible &&
            !IsWindowEnabled(GetDlgItem(dialog,IDC_METADATA_GENERATE_CUE)) &&
            read_control(dialog,IDC_BATCH_HINT)==empty_gate.reason);
        --state->table.raw_collision_items;
        project({2,10},{2,10}); accepted({2,10});
        // Same-count selection replacement must invalidate the captured
        // CUE review, even though the file-plan row count is unchanged.
        metadb_handle_list captured_handles;
        captured_handles.add_item(state->entries[2].handle);
        captured_handles.add_item(state->entries[10].handle);
        const std::vector<std::size_t> captured_ids{2,10};
        require(precision_cue_marked_identity_blocker(
            *state,captured_ids,captured_handles).empty());
        state->show_candidate=false;
        require(precision_cue_marked_identity_blocker(
            *state,captured_ids,captured_handles).empty());
        rejected(); // opening a NEW child still requires Find
        state->show_candidate=true;
        project({2,3},{2,3}); accepted({2,3});
        require(ListView_GetSelectedCount(state->metadata_track_list)==2);
        const auto displayed=marked_precision_cue_sources(*state);
        require(displayed==std::vector<std::size_t>({2,3}));
        const auto replaced=precision_cue_marked_identity_blocker(
            *state,captured_ids,captured_handles);
        require(replaced.find(L"marked physical selection changed")!=std::wstring::npos);
        bool replacement_denied=false;
        try { require_precision_cue_entry_review(replaced); }
        catch(const std::invalid_argument&) { replacement_denied=true; }
        require(replacement_denied);
        project({2,10},{2,10}); accepted({2,10});
        require(precision_cue_marked_identity_blocker(
            *state,captured_ids,captured_handles).empty());
        // Real production table rebuild: two explicitly marked MP3s are
        // filtered away while other qualified MP3s remain visible.
        // A visible detail/focus fallback is NOT a new CUE selection.
        state->track_summaries.resize(12);
        state->cached_track_sort_labels.clear();
        for(std::size_t i=0;i<12;++i) {
            state->track_summaries[i].source_index=i;
            state->track_summaries[i].music_changes=(i==2 || i==10)?0:1;
            state->track_summaries[i].extended_changes=0;
            state->cached_track_sort_labels.push_back(
                "synthetic-track-"+std::to_string(100+i));
        }
        state->cached_name_order_ascending.clear();
        state->cached_name_order_descending.clear();
        state->track_grid.sort_column=0;
        state->track_grid.sort_descending=false;
        state->track_discovery=djmeta::TrackDiscovery::All;
        project({0,1,2,3,4,5,6,7,8,9,10,11},{2,10});
        update_master_table(*state);
        accepted({2,10});
        state->track_discovery=djmeta::TrackDiscovery::Changed;
        update_master_table(*state);
        require(!state->track_view_order.empty());
        require(std::find(state->track_view_order.begin(),
                          state->track_view_order.end(),std::size_t{2})==state->track_view_order.end());
        require(std::find(state->track_view_order.begin(),
                          state->track_view_order.end(),std::size_t{10})==state->track_view_order.end());
        require(ListView_GetSelectedCount(state->metadata_track_list)==0);
        rejected();
        require(!IsWindowEnabled(GetDlgItem(dialog,IDC_METADATA_GENERATE_CUE)));
        // A user mark after filtering, not automatic focus, authorizes scope.
        const auto newly_visible=state->track_view_order.front();
        project(state->track_view_order,{newly_visible});
        accepted({newly_visible});
        // A partial intersection retains only the explicitly marked visible
        // identity, including across descending sort.
        state->track_discovery=djmeta::TrackDiscovery::All;
        project({0,1,2,3,4,5,6,7,8,9,10,11},{2,10});
        state->track_summaries[2].music_changes=1;
        state->track_grid.sort_descending=true;
        update_master_table(*state);
        state->track_discovery=djmeta::TrackDiscovery::Changed;
        update_master_table(*state);
        accepted({2});
        // A visible explicit detail source must survive a sort/rebuild
        // even when a different track is marked for a batch action.
        state->track_discovery=djmeta::TrackDiscovery::All;
        state->selected_track_index=2;
        project({0,1,2,3,4,5,6,7,8,9,10,11},{10});
        update_master_table(*state);
        require(state->selected_track_index==2 &&
                selected_native_view_ids(state->metadata_track_list,state->track_view_order)==
                    std::vector<std::size_t>{10});
        // Simulate included provider evidence on the current source, not a
        // real OAuth/physical proof. Hiding it must never move that identity
        // to the remaining marked row or invalidate the captured generation.
        {
            const auto saved_included=state->online_included_fields;
            const auto saved_edition_source=state->online_edition_source;
            const auto epoch=state->online_context_version.current();
            state->online_included_fields={0};
            state->online_edition_source=2;
            state->track_summaries[2].music_changes=0;
            state->track_summaries[10].music_changes=1;
            project(state->track_view_order,{2,10},false);
            state->track_discovery=djmeta::TrackDiscovery::Changed;
            update_master_table(*state);
            require(state->selected_track_index==2 &&
                std::find(state->track_view_order.begin(),state->track_view_order.end(),
                    std::size_t{2})==state->track_view_order.end() &&
                selected_native_view_ids(state->metadata_track_list,state->track_view_order)==
                    std::vector<std::size_t>{10} &&
                state->online_included_fields==std::vector<std::size_t>{0} &&
                state->online_edition_source==2 &&
                state->online_context_version.matches(epoch) &&
                !master_detail_filter_notice(*state).empty());
            state->track_discovery=djmeta::TrackDiscovery::All;
            update_master_table(*state);
            require(state->selected_track_index==2 &&
                selected_native_view_ids(state->metadata_track_list,state->track_view_order)==
                    std::vector<std::size_t>{10} &&
                state->online_context_version.matches(epoch) &&
                master_detail_filter_notice(*state).empty());
            state->online_included_fields=saved_included;
            state->online_edition_source=saved_edition_source;
        }
        // A normal hidden source with no provider context can use a visible
        // fallback; the current source is not implicitly marked.
        state->track_discovery=djmeta::TrackDiscovery::Changed;
        update_master_table(*state);
        require(state->selected_track_index==10 &&
                selected_native_view_ids(state->metadata_track_list,state->track_view_order)==
                    std::vector<std::size_t>{10});
        // Refresh-like empty mark: rebuilding must never invent selection.
        project(state->track_view_order,{});
        update_master_table(*state);
        require(ListView_GetSelectedCount(state->metadata_track_list)==0);
        rejected();
    } catch (...) { restore(); throw; }
    restore();
    // Native HWND fixture: a physically qualified selected source must be
    // revalidated by exact host identity and version, independently of the
    // shared review/file-plan gate. No filesystem probe or writer is used.
    {
        const auto& entry=state->entries.at(0);
        HostFileObservation observed;
        observed.state=HostFileState::ExistingFile;
        observed.host_physical_key=entry.observed_physical_key;
        observed.source_guard=entry.observed_source_guard;
        require(precision_cue_source_evidence_current(entry,observed));
        observed.source_guard+="-changed";
        require(!precision_cue_source_evidence_current(entry,observed));
        observed.source_guard=entry.observed_source_guard;
        observed.host_physical_key+="-replaced";
        require(!precision_cue_source_evidence_current(entry,observed));
        observed.host_physical_key=entry.observed_physical_key;
        observed.state=HostFileState::Missing;
        require(!precision_cue_source_evidence_current(entry,observed));
        // Native original-host regression for an unexpected observation
        // exception: no exception escapes the review callback and no
        // source/target writer is reached.
        const auto failed=precision_cue_recheck_source_blocker(
            entry,[]() -> HostFileObservation {
                throw std::runtime_error("synthetic host observation failure");
            });
        require(failed.find(L"could not be rechecked")!=std::wstring::npos);
        require_precision_cue_entry_review(std::wstring{});
        bool denied_probe=false;
        try { require_precision_cue_entry_review(failed); }
        catch(const std::invalid_argument& error) {
            denied_probe=std::string(error.what()).find(to_utf8(failed))!=std::string::npos;
        }
        require(denied_probe);
        observed.state=HostFileState::ExistingFile;
        require(precision_cue_recheck_source_blocker(
            entry,[&] { return observed; }).empty());
    }
    // Exercise the production two-boundary validator on the original live
    // parent HWND with synthetic host observations (no physical file I/O).
    // Same-context workflow revisions can change without changing marks.
    {
        const auto entry=state->entries.at(0);
        HostFileObservation observed;
        observed.state=HostFileState::ExistingFile;
        observed.host_physical_key=entry.observed_physical_key;
        observed.source_guard=entry.observed_source_guard;
        const auto revision=state->workflow_revision;
        const auto context=state->online_context_version.current();
        struct RestoreRevision {
            PreviewState& state;
            std::uint64_t revision;
            ~RestoreRevision() { state.workflow_revision=revision; }
        } restore_revision{*state,revision};
        const NativeWorkflowAuditFence fence(*state);
        require(fence.current());
        int verified=0,probed=0;
        const auto verify=[&] { ++verified; };
        const auto observe=[&] { ++probed; return observed; };
        require(precision_cue_validate_captured_source(fence,entry,verify,observe).empty());
        require(verified==1 && probed==1);
        // A valid source and unchanged online generation do not permit a
        // new host probe if the local review/file plan was rebuilt.
        require(precision_cue_validate_captured_source(fence,entry,[&] {
            ++verified;
            ++state->workflow_revision;
        },observe)==kPrecisionParentChangedDuringValidation);
        require(verified==2 && probed==1 &&
            state->online_context_version.matches(context));
        require(precision_cue_validate_captured_source(fence,entry,verify,observe)
            ==kPrecisionParentChangedDuringValidation);
        require(verified==2 && probed==1);
        state->workflow_revision=revision;
        const NativeWorkflowAuditFence next(*state);
        require(precision_cue_validate_captured_source(next,entry,verify,[&] {
            ++probed;
            ++state->workflow_revision;
            return observed;
        })==kPrecisionParentChangedDuringValidation);
        require(verified==3 && probed==2 &&
            state->online_context_version.matches(context));
        state->workflow_revision=revision;
        const NativeWorkflowAuditFence restored(*state);
        require(precision_cue_validate_captured_source(restored,entry,verify,observe).empty());
        require(verified==4 && probed==3);
    }
    // The actual Studio callback wrapper must accept a valid decision and
    // convert unexpected selection/owner-data failures into a dispatch blocker.
    require(precision_cue_review_callback_blocker([] { return std::wstring{}; }).empty());
    const auto unexpected=precision_cue_review_callback_blocker([]() -> std::wstring {
        throw std::runtime_error("synthetic owner-data selection failure");
    });
    require(unexpected.find(L"could not be rechecked")!=std::wstring::npos);
    bool unexpected_denied=false;
    try { require_precision_cue_entry_review(unexpected); }
    catch(const std::invalid_argument&) { unexpected_denied=true; }
    require(unexpected_denied);
    // The same entry gate used by the real Generate CUE command must
    // accept a valid review and preserve the original stale-plan reason.
    // No CUE export or media writer is invoked.
    require_precision_cue_entry_review(std::wstring{});
    const auto saved_collisions=state->table.raw_collision_items;
    try {
        ++state->table.raw_collision_items;
        const auto blocked=current_unified_preview_decision(
            *state,state->entries.size());
        require(!blocked.preview_allowed && !blocked.reason.empty());
        bool refused=false;
        try { require_precision_cue_entry_review(blocked.reason); }
        catch(const std::invalid_argument& error) {
            const std::string diagnostic=error.what();
            refused=diagnostic.find(to_utf8(blocked.reason))!=std::string::npos;
        }
        require(refused);
    } catch (...) {
        state->table.raw_collision_items=saved_collisions;
        throw;
    }
    state->table.raw_collision_items=saved_collisions;
    // Native original HWND: the Review and File plan pages must expose
    // the exact same joint decision as the dispatch gate. Exercise the
    // positive selection and a deliberately stale synthetic file plan.
    const auto before_tab=TabCtrl_GetCurSel(state->tabs);
    const auto before_metadata=state->show_metadata;
    const auto assert_display=[&](const NativeUnifiedPreviewDecision& decision) {
        wchar_t hint[4096]{};
        GetDlgItemTextW(dialog,IDC_BATCH_HINT,hint,4096);
        require(std::wstring_view(hint).find(decision.reason)!=std::wstring_view::npos);
    };
    try {
        const auto ready=current_unified_preview_decision(*state,state->entries.size());
        TabCtrl_SetCurSel(state->tabs,1);
        show_preview_page(dialog,*state,true,false);
        assert_display(ready);
        require(read_control(dialog,IDC_BATCH_GUIDE)==
            L"2. Review: choose scope, accept/reject proposals, then Plan file locations.");
        require(read_control(dialog,IDC_METADATA_GENERATE_CUE)==L"Preview CUE");
        // Ordinary Review repaint (selection, decisions and Undo all use
        // this path) must not erase the joint dispatch reason.
        update_metadata_table(*state);
        assert_display(ready);
        {
            const auto scope=GetDlgItem(dialog,IDC_METADATA_REVIEW_SCOPE);
            StudioPresentationQaReentry probe{state,CB_GETCURSEL,false,false};
            require(SetWindowSubclass(scope,studio_presentation_qa_reentry,91,
                reinterpret_cast<DWORD_PTR>(&probe))!=FALSE);
            update_local_review_hint(*state);
            RemoveWindowSubclass(scope,studio_presentation_qa_reentry,91);
            require(probe.fired && read_control(dialog,IDC_BATCH_HINT).find(
                L"Newer synthetic review status.")==0);
            update_local_review_hint(*state);
            assert_display(ready);
        }
        TabCtrl_SetCurSel(state->tabs,2);
        show_preview_page(dialog,*state,false,false);
        assert_display(ready);
        require(read_control(dialog,IDC_BATCH_GUIDE)==
            L"3. File plan: choose profile and action; preview selected, visible or all tracks.");
        // Original owner-data File plan: show actual scope eligibility on
        // native controls, including mark loss after a real filter rebuild.
        // None of these gestures authorizes a file or metadata writer.
        require(ready.preview_allowed);
        const auto previous_queue=state->location_queue;
        const auto previous_file_marks=selected_native_view_ids(state->list,state->view_order);
        const auto previous_sort=state->layout.sort_descending;
        std::vector<djmeta::FileAction> previous_actions;
        for(auto& entry:state->entries) {
            previous_actions.push_back(entry.file_action);
            entry.file_action=djmeta::FileAction::Move;
        }
        const auto file_scope_buttons=[&](bool selected,bool visible,bool all) {
            require((IsWindowEnabled(GetDlgItem(dialog,IDC_BATCH_APPLY_SELECTED))!=FALSE)==selected);
            require((IsWindowEnabled(GetDlgItem(dialog,IDC_BATCH_APPLY_VISIBLE))!=FALSE)==visible);
            require((IsWindowEnabled(GetDlgItem(dialog,IDC_BATCH_APPLY_ALL))!=FALSE)==all);
        };
        state->location_queue=djmeta::BatchLocationQueue::All;
        update_table(*state);
        require(!state->view_order.empty());
        ListView_SetItemState(state->list,-1,0,LVIS_SELECTED);
        file_scope_buttons(false,true,true);
        const auto marked_source=state->view_order.front();
        ListView_SetItemState(state->list,0,LVIS_SELECTED,LVIS_SELECTED);
        file_scope_buttons(true,true,true);
        {
            const auto selected_button=GetDlgItem(dialog,IDC_BATCH_APPLY_SELECTED);
            EnableWindow(selected_button,FALSE);
            StudioPresentationQaReentry probe{state,WM_ENABLE,false,true};
            require(SetWindowSubclass(selected_button,studio_presentation_qa_reentry,92,
                reinterpret_cast<DWORD_PTR>(&probe))!=FALSE);
            update_workflow_audit_hint(*state);
            RemoveWindowSubclass(selected_button,studio_presentation_qa_reentry,92);
            require(probe.fired && state->refreshing);
            file_scope_buttons(false,false,false);
            assert_display(current_unified_preview_decision(*state,state->entries.size()));
            state->refreshing=false;
            update_workflow_audit_hint(*state);
            file_scope_buttons(true,true,true);
            assert_display(ready);
        }
        state->layout.sort_descending=!previous_sort;
        update_table(*state);
        require(selected_native_view_ids(state->list,state->view_order)==
            std::vector<std::size_t>{marked_source});
        file_scope_buttons(true,true,true);
        state->location_queue=djmeta::BatchLocationQueue::FileActionSkipped;
        update_table(*state);
        require(state->view_order.empty() && ListView_GetSelectedCount(state->list)==0);
        file_scope_buttons(false,false,true);
        const auto empty_filter_hint=read_control(dialog,IDC_BATCH_HINT);
        require(empty_filter_hint.find(L"File plan: 0/"+
            std::to_wstring(state->table.rows.size())+L" visible;")==0 &&
            empty_filter_hint.find(L"Audit batch: all tracks. No writes.")!=std::wstring::npos);
        state->location_queue=djmeta::BatchLocationQueue::All;
        update_table(*state);
        file_scope_buttons(false,true,true); // no synthetic mark after filter
        ListView_SetItemState(state->list,0,LVIS_SELECTED,LVIS_SELECTED);
        file_scope_buttons(true,true,true);
        state->refreshing=true;
        update_workflow_audit_hint(*state);
        file_scope_buttons(false,false,false);
        state->refreshing=false;
        update_workflow_audit_hint(*state);
        file_scope_buttons(true,true,true);
        // Keep a valid cached display decision, then simulate a source
        // check already in progress on the original UI thread. Selection
        // repaint and fresh dispatch must both refuse without a modal.
        const auto checking_marks=selected_native_view_ids(state->list,state->view_order);
        const auto checking_history=state->preview_history.events().size();
        const auto checking_undo=state->last_preview_undo.has_value();
        const auto checking_route=state->entries[0].input.raw_relative_path;
        const auto checking_decisions=state->review_decisions;
        const auto checking_cursor=state->next_issue_cursor;
        const auto checking_context=state->online_context_version.current();
        state->checking_snapshot=true;
        state->validation_tab=2;
        update_file_preview_scope_controls(*state);
        file_scope_buttons(false,false,false);
        const auto checking_decision=current_unified_preview_decision(*state,state->entries.size());
        require(!checking_decision.preview_allowed && checking_decision.reason==kSourceValidationPending);
        for(const int command:{IDC_BATCH_APPLY_SELECTED,IDC_BATCH_APPLY_VISIBLE,
                IDC_BATCH_APPLY_ALL,IDC_BATCH_UNDO,IDC_BATCH_NEXT_ISSUE,IDC_BATCH_NEXT_CUE,
                IDC_BATCH_REFRESH}) {
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(command,BN_CLICKED),0);
            require(read_control(dialog,IDC_BATCH_HINT)==checking_decision.reason &&
                TabCtrl_GetCurSel(state->tabs)==2 && !state->stale &&
                state->preview_history.events().size()==checking_history &&
                state->last_preview_undo.has_value()==checking_undo &&
                state->entries[0].input.raw_relative_path==checking_route &&
                state->review_decisions==checking_decisions &&
                state->next_issue_cursor==checking_cursor &&
                selected_native_view_ids(state->list,state->view_order)==checking_marks);
        }
        // The original tab veto, fallback after a native selection has
        // already changed, and owned child Back message must preserve the
        // live File locations page and its current online generation.
        NMHDR tab_check{state->tabs,IDC_BATCH_TABS,TCN_SELCHANGING};
        require(SendMessageW(dialog,WM_NOTIFY,IDC_BATCH_TABS,
            reinterpret_cast<LPARAM>(&tab_check))==TRUE);
        TabCtrl_SetCurSel(state->tabs,4);
        tab_check.code=TCN_SELCHANGE;
        SendMessageW(dialog,WM_NOTIFY,IDC_BATCH_TABS,reinterpret_cast<LPARAM>(&tab_check));
        require(TabCtrl_GetCurSel(state->tabs)==2 && !state->show_metadata &&
            !state->precision_page_visible &&
            state->online_context_version.matches(checking_context));
        SendMessageW(dialog,kPrecisionCueBackToStudio,0,0);
        require(TabCtrl_GetCurSel(state->tabs)==2 &&
            state->online_context_version.matches(checking_context));
        SendMessageW(dialog,WM_CLOSE,0,0);
        require(IsWindow(dialog) &&
            GetWindowLongPtrW(dialog,GWLP_USERDATA)==reinterpret_cast<LONG_PTR>(state) &&
            state->checking_snapshot &&
            read_control(dialog,IDC_BATCH_HINT).find(L"close again")!=std::wstring::npos);
        update_workflow_audit_hint(*state);
        assert_display(checking_decision);
        require(read_control(dialog,IDC_BATCH_HINT)==
            checking_decision.reason+L" No writes.");
        state->validation_tab=-1;
        state->checking_snapshot=false;
        update_workflow_audit_hint(*state);
        file_scope_buttons(true,true,true);
        state->layout.sort_descending=previous_sort;
        state->location_queue=previous_queue;
        for(std::size_t i=0;i<state->entries.size();++i)
            state->entries[i].file_action=previous_actions[i];
        update_table(*state);
        ListView_SetItemState(state->list,-1,0,LVIS_SELECTED);
        for(std::size_t i=0;i<state->view_order.size();++i)
            if(std::find(previous_file_marks.begin(),previous_file_marks.end(),
                         state->view_order[i])!=previous_file_marks.end())
                ListView_SetItemState(state->list,static_cast<int>(i),LVIS_SELECTED,LVIS_SELECTED);
        ++state->table.raw_collision_items;
        const auto stale=current_unified_preview_decision(*state,state->entries.size());
        require(!stale.preview_allowed && stale.reason.find(L"file plan stale")!=std::wstring::npos);
        update_workflow_audit_hint(*state);
        assert_display(stale);
        require(read_control(dialog,IDC_BATCH_HINT)==stale.reason+L" No writes.");
        file_scope_buttons(false,false,false);
        TabCtrl_SetCurSel(state->tabs,1);
        show_preview_page(dialog,*state,true,false);
        assert_display(stale);
        update_metadata_table(*state);
        assert_display(stale);
        require(read_control(dialog,IDC_BATCH_HINT)==stale.reason+L" No writes.");
        bool denied=false;
        try { require_precision_cue_entry_review(stale.reason); }
        catch(const std::invalid_argument& error) {
            denied=std::string(error.what()).find(to_utf8(stale.reason))!=std::string::npos;
        }
        require(denied);
        --state->table.raw_collision_items;
        update_metadata_table(*state);
        assert_display(ready);
        // Actual native Undo command restores in-memory route state and
        // recomputes the File plan footer. No writer is available here.
        for(const int undo_page:{1,2}) {
            TabCtrl_SetCurSel(state->tabs,undo_page);
            show_preview_page(dialog,*state,undo_page==1,false);
            PreviewUndoFrame undo;
            undo.kind=PreviewUndoFrame::Kind::Route;
            undo.previous_entries.emplace(0,state->entries.at(0));
            undo.previous_choice=state->current_choice;
            const auto original_action=state->entries.at(0).file_action;
            state->entries.at(0).file_action=original_action==djmeta::FileAction::Copy
                ? djmeta::FileAction::Move : djmeta::FileAction::Copy;
            state->last_preview_undo=std::move(undo);
            update_table(*state);
            // A queued Undo against a stale workspace cannot consume the saved
            // frame or restore an obsolete approval, even with an enabled HWND.
            state->stale=true;
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_BATCH_UNDO,BN_CLICKED),0);
            require(state->last_preview_undo.has_value());
            require(state->entries.at(0).file_action!=original_action);
            state->stale=false;
            EnableWindow(GetDlgItem(dialog,IDC_BATCH_UNDO),TRUE);
            const auto undo_history=state->preview_history.events().size();
            g_qa_rebuild_during_undo_check=true;
            bool superseded=false;
            try {undo_last_preview_action(dialog,*state);}
            catch(const std::invalid_argument& error) {
                superseded=std::string_view(error.what())=="Undo context changed during validation; retry.";
            }
            require(!g_qa_rebuild_during_undo_check && superseded && state->last_preview_undo &&
                    state->entries.at(0).file_action!=original_action &&
                    state->preview_history.events().size()==undo_history);
            SetDlgItemTextW(dialog,IDC_BATCH_HINT,L"obsolete pre-Undo status");
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_BATCH_UNDO,BN_CLICKED),0);
            require(!state->last_preview_undo);
            require(state->entries.at(0).file_action==original_action);
            assert_display(current_unified_preview_decision(*state,state->entries.size()));
        }
        // A nonempty History must render the actual Undo rows, not just
        // accept insertion into an otherwise blank original-host ListView.
        TabCtrl_SetCurSel(state->tabs,3);
        show_history_page(dialog,*state);
        require(read_control(dialog,IDC_BATCH_GUIDE)==
            L"4. History: filter actions, open current evidence, or copy receipts. Nothing is replayed.");
        require(state->history_view_order.size()>=2);
        require(native_history_rows_match(state->history_list,state->history_visible_sequences));
        for(std::size_t row=0;row<state->history_view_order.size();++row) {
            const auto& event=state->preview_history.events().at(state->history_view_order[row]);
            const std::array<std::wstring,6> expected{
                std::to_wstring(event.sequence),preview_history_action(event.kind),
                preview_history_scope(event),std::to_wstring(event.sources),
                std::to_wstring(event.items),preview_history_source_label(event,state->entries.size())};
            for(int column=0;column<6;++column) {
                wchar_t text[129]{};
                LVITEMW cell{};
                cell.mask=LVIF_TEXT;
                cell.iItem=static_cast<int>(row);
                cell.iSubItem=column;
                cell.pszText=text;
                cell.cchTextMax=129;
                require(SendMessageW(state->history_list,LVM_GETITEMW,0,
                    reinterpret_cast<LPARAM>(&cell))!=FALSE);
                require(std::wstring(text)==expected[static_cast<std::size_t>(column)]);
            }
        }
        // Original parent observer and native filter: no paths, metadata,
        // consent replay or physical operation are part of a preview event.
        const auto before_cue=state->preview_history.total_actions();
        bool cue_scope_current=true;
        auto cue_check=[&]() -> std::wstring {
            return cue_scope_current?std::wstring{}:L"BLOCKED: synthetic scope changed";
        };
        auto notice=make_precision_history_recorder(dialog,{0},cue_check);
        require(notice(1,2)==before_cue+1);
        require(state->preview_history.total_actions()==before_cue+1);
        const auto& cue_event=state->preview_history.events().back();
        require(cue_event.kind==PreviewHistoryKind::PrecisionCuePreview &&
                cue_event.sources==1 && cue_event.items==2 && cue_event.source_index==0);
        state->stale=true; notice(1,2); state->stale=false;
        cue_scope_current=false; notice(1,2); cue_scope_current=true;
        notice(2,2); notice(1,0); notice(1,1000001);
        make_precision_history_recorder(dialog,{0,0},cue_check)(2,2);
        make_precision_history_recorder(dialog,{state->entries.size()},cue_check)(1,1);
        make_precision_history_recorder(dialog,{0},[]() -> std::wstring {throw 7;})(1,1);
        require(state->preview_history.total_actions()==before_cue+1);
        const HWND filter=GetDlgItem(dialog,IDC_BATCH_HISTORY_FILTER);
        require(SendMessageW(filter,CB_GETCOUNT,0,0)==9);
        const auto cue_filter=static_cast<int>(PreviewHistoryFilter::PrecisionCue);
        SendMessageW(filter,CB_SETCURSEL,cue_filter,0);
        SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_BATCH_HISTORY_FILTER,CBN_SELCHANGE),
                     reinterpret_cast<LPARAM>(filter));
        require(state->history_filter==PreviewHistoryFilter::PrecisionCue &&
                state->history_view_order.size()==1 &&
                native_history_rows_match(state->history_list,state->history_visible_sequences));
        wchar_t cue_action[128]{};
        LVITEMW cue_cell{};
        cue_cell.mask=LVIF_TEXT; cue_cell.iItem=0; cue_cell.iSubItem=1;
        cue_cell.pszText=cue_action; cue_cell.cchTextMax=128;
        require(SendMessageW(state->history_list,LVM_GETITEMW,0,
                            reinterpret_cast<LPARAM>(&cue_cell))!=FALSE);
        require(std::wstring(cue_action)==L"Preview Precision CUE");
        const auto receipt=preview_history_export_tsv(state->preview_history,
            PreviewHistoryFilter::PrecisionCue,0,state->entries.size());
        require(receipt && receipt->find(L"Reviewed disc mapping")!=std::wstring::npos &&
                receipt->find(L"CUE preview 1")!=std::wstring::npos);
        ListView_SetItemState(state->history_list,0,LVIS_SELECTED|LVIS_FOCUSED,
                              LVIS_SELECTED|LVIS_FOCUSED);
        navigate_preview_history(dialog,*state,0);
        wchar_t cue_hint[256]{};
        GetDlgItemTextW(dialog,IDC_BATCH_HINT,cue_hint,256);
        require(std::wstring(cue_hint).find(L"never restores")!=std::wstring::npos &&
                TabCtrl_GetCurSel(state->tabs)==3);
        TOOLINFOW help{};
        wchar_t tooltip[512]{};
        help.cbSize=sizeof(help); help.hwnd=dialog;
        help.uId=reinterpret_cast<UINT_PTR>(filter); help.lpszText=tooltip;
        SendMessageW(state->help_tooltips,TTM_GETTEXTW,512,reinterpret_cast<LPARAM>(&help));
        require(std::wstring(tooltip).find(L"still-current report")!=std::wstring::npos);
        SendMessageW(filter,CB_SETCURSEL,0,0);
        SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_BATCH_HISTORY_FILTER,CBN_SELCHANGE),0);
        // Original HWND name-only template editing in the disposable host
        // profile. Restore all saved UX settings; never invoke media writers.
        {
            struct RestoreProfiles {
                HWND dialog;
                PreviewState* state;
                std::vector<djmeta::NamedRouteProfile> profiles;
                std::wstring name,root,pattern;
                std::optional<djmeta::NamedRouteProfile> selected;
                ~RestoreProfiles() {
                    store_named_routes(profiles);
                    rebuild_route_picker(dialog,name);
                    SetDlgItemTextW(dialog,IDC_BATCH_DESTINATION,root.c_str());
                    SetDlgItemTextW(dialog,IDC_BATCH_PATTERN,pattern.c_str());
                    state->selected_route_template=selected;
                    EnableWindow(GetDlgItem(dialog,IDC_BATCH_PROFILE_RENAME),selected?TRUE:FALSE);
                }
            } restore_profiles{dialog,state,load_named_routes(),
                read_control(dialog,IDC_BATCH_PROFILE_PICKER),
                read_control(dialog,IDC_BATCH_DESTINATION),read_control(dialog,IDC_BATCH_PATTERN),
                state->selected_route_template};
            const std::vector<djmeta::NamedRouteProfile> fixtures{
                {"Synthetic route A",R"(C:\Synthetic\A)","%artist% - %title%"},
                {"Synthetic route B",R"(C:\Synthetic\B)","%album%/%title%"}};
            const auto batch_snapshot=[&] {
                std::vector<std::string> values{state->current_choice.display_name,
                    state->current_choice.destination_root,state->current_choice.titleformat_expression,
                    std::to_string(state->preview_history.total_actions()),
                    std::to_string(state->last_preview_undo.has_value())};
                for(const auto& entry:state->entries) {
                    for(const auto& value:{entry.input.profile,entry.input.destination_root,
                        entry.input.raw_relative_path,entry.input_fingerprint,
                        entry.route_expression,djmeta::fingerprint(entry.staged)}) values.push_back(value);
                    values.push_back(std::to_string(static_cast<int>(entry.file_action)));
                }
                for(const auto& row:state->review_decisions) for(const auto& decision:row) {
                    values.push_back(std::to_string(static_cast<int>(decision.action)));
                    values.push_back(decision.manual_value);
                }
                return values;
            };
            const auto before_batch=batch_snapshot();
            store_named_routes(fixtures);
            rebuild_route_picker(dialog,L"Synthetic route A");
            TabCtrl_SetCurSel(state->tabs,2);
            show_preview_page(dialog,*state,false,false);
            const HWND picker=GetDlgItem(dialog,IDC_BATCH_PROFILE_PICKER);
            const HWND rename=GetDlgItem(dialog,IDC_BATCH_PROFILE_RENAME);
            require(rename && IsWindowVisible(rename) && !IsWindowEnabled(rename));
            const auto choose=[&](int row) {
                require(SendMessageW(picker,CB_SETCURSEL,row,0)==row);
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_BATCH_PROFILE_PICKER,CBN_SELCHANGE),
                             reinterpret_cast<LPARAM>(picker));
            };
            const auto click=[&] {
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_BATCH_PROFILE_RENAME,BN_CLICKED),
                             reinterpret_cast<LPARAM>(rename));
            };
            const auto hint=[&] { return read_control(dialog,IDC_BATCH_HINT); };
            choose(0); // immutable built-in; a forged disabled click fails inline
            require(!IsWindowEnabled(rename));
            click(); require(load_named_routes()==fixtures && hint().find(L"blocked")!=std::wstring::npos);
            store_named_routes({fixtures[1],fixtures[0]});
            choose(static_cast<int>(legacy_move_route_count));
            require(state->selected_route_template==fixtures[0] &&
                    read_control(dialog,IDC_BATCH_DESTINATION)==from_utf8(fixtures[0].destination_root));
            store_named_routes({fixtures[1]});
            choose(static_cast<int>(legacy_move_route_count));
            require(!state->selected_route_template && !IsWindowEnabled(rename) &&
                    hint().find(L"selection changed")!=std::wstring::npos);
            store_named_routes(fixtures);
            choose(static_cast<int>(legacy_move_route_count));
            require(IsWindowEnabled(rename) && state->selected_route_template==fixtures[0]);
            click(); require(load_named_routes()==fixtures && hint().find(L"unchanged")!=std::wstring::npos);
            for(const auto* name:{L"sInGlEs",L"SYNTHETIC ROUTE B",L""}) {
                SetWindowTextW(picker,name); click();
                require(load_named_routes()==fixtures && hint().find(L"blocked")!=std::wstring::npos);
            }
            auto revised=fixtures;
            revised[0].destination_root=R"(C:\Synthetic\Changed)";
            store_named_routes(revised);
            SetWindowTextW(picker,L"Synthetic renamed"); click();
            require(load_named_routes()==revised && hint().find(L"select it again")!=std::wstring::npos);
            choose(static_cast<int>(legacy_move_route_count));
            revised[1].titleformat_expression="%title% - unrelated new setting";
            store_named_routes(revised); // preserve an unrelated later setting
            SetDlgItemTextW(dialog,IDC_BATCH_DESTINATION,L"D:\\Unsaved batch destination");
            SetWindowTextW(picker,L"Synthetic Ω renamed"); click();
            auto expected=revised; expected[0].name="Synthetic Ω renamed";
            require(load_named_routes()==expected);
            require(read_control(dialog,IDC_BATCH_PROFILE_PICKER)==L"Synthetic Ω renamed");
            require(read_control(dialog,IDC_BATCH_DESTINATION)==L"D:\\Unsaved batch destination");
            require(hint().find(L"current batch unchanged")!=std::wstring::npos);
            require(batch_snapshot()==before_batch && !IsWindowEnabled(rename));
            click(); require(load_named_routes()==expected); // no inherited rename target
            TOOLINFOW rename_help{};
            wchar_t rename_tooltip[512]{};
            rename_help.cbSize=sizeof(rename_help); rename_help.hwnd=dialog;
            rename_help.uId=reinterpret_cast<UINT_PTR>(rename); rename_help.lpszText=rename_tooltip;
            SendMessageW(state->help_tooltips,TTM_GETTEXTW,512,reinterpret_cast<LPARAM>(&rename_help));
            require(std::wstring(rename_tooltip).find(L"edit its name")!=std::wstring::npos &&
                    std::wstring(rename_tooltip).find(L"current batch stay unchanged")!=std::wstring::npos);
            RECT previous{};
            require(GetWindowRect(picker,&previous)!=FALSE);
            LONG action_top=0;
            for(const int id:{IDC_BATCH_PROFILE_SAVE,IDC_BATCH_PROFILE_RENAME,
                              IDC_BATCH_PROFILE_DELETE,IDC_BATCH_PROFILE_COPY,IDC_BATCH_PROFILE_PASTE}) {
                RECT current{}; require(GetWindowRect(GetDlgItem(dialog,id),&current)!=FALSE);
                require(current.left>=previous.right);
                if(action_top) require(current.top==action_top);
                action_top=current.top; previous=current;
            }
            // Actual route Undo replaces the picker context and retires its
            // rename target, without renaming or restoring a saved template.
            choose(static_cast<int>(legacy_move_route_count));
            require(IsWindowEnabled(rename) && state->selected_route_template.has_value());
            PreviewUndoFrame route_undo;
            route_undo.kind=PreviewUndoFrame::Kind::Route;
            route_undo.previous_entries.emplace(0,state->entries.at(0));
            route_undo.previous_choice=state->current_choice;
            state->entries.at(0).file_action=state->entries.at(0).file_action==djmeta::FileAction::Copy
                ? djmeta::FileAction::Move:djmeta::FileAction::Copy;
            state->last_preview_undo=std::move(route_undo);
            update_table(*state);
            EnableWindow(GetDlgItem(dialog,IDC_BATCH_UNDO),TRUE);
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_BATCH_UNDO,BN_CLICKED),0);
            require(!state->last_preview_undo && !state->selected_route_template &&
                    !IsWindowEnabled(rename) && load_named_routes()==expected);
            TabCtrl_SetCurSel(state->tabs,1); show_preview_page(dialog,*state,true,false);
            require(!IsWindowVisible(rename));
            TabCtrl_SetCurSel(state->tabs,3); show_history_page(dialog,*state);
            require(!IsWindowVisible(rename));
        }
        // Original Review HWND -> current proposal IDs -> real Unicode
        // clipboard. The isolated host source stays unchanged; only synthetic
        // analysis/decision fixtures and a separately generated tagged WAV are restored.
        {
            struct RestoreReviewCopy {
                PreviewState* model;
                std::vector<PreviewEntry> entries;
                std::filesystem::path temporary_directory;
                std::vector<djmeta::AnalysisResult> analyses;
                std::vector<std::vector<djmeta::ReviewDecision>> decisions;
                std::vector<djmeta::MetadataDiffRow> rows;
                djmeta::TrackDiffIndex index;
                djmeta::ReviewGridLayout<5> layout;
                djmeta::MetadataFocus focus;
                std::array<bool,3> expanded;
                std::size_t source;
                bool inventory;
                bool pending_only;
                bool saved_pending_only;
                std::vector<djmeta::TrackReviewSummary> summaries;
                djmeta::BatchPreviewTable table;
                std::vector<std::size_t> file_order;
                SessionPreviewHistory history;
                std::optional<PreviewUndoFrame> undo;
                std::vector<std::string> source_labels,sort_labels;
                std::vector<std::wstring> track_names;
                std::vector<std::size_t> ascending,descending;
                djmeta::BatchLocationQueue location_queue;
                RoutePreviewChoice choice;
                BYTE keys[256]{};
                ~RestoreReviewCopy() {
                    SetKeyboardState(keys);
                    model->entries=std::move(entries);
                    model->analyses=std::move(analyses); model->review_decisions=std::move(decisions);
                    model->metadata_rows=std::move(rows); model->metadata_row_index=std::move(index);
                    model->detail_grid=layout; model->metadata_focus=focus; model->review_group_expanded=expanded;
                    model->selected_track_index=source; model->existing_tags_view=inventory;
                    model->review_pending_only=pending_only;
                    store_review_pending_only(saved_pending_only);
                    model->track_summaries=std::move(summaries); model->table=std::move(table);
                    model->view_order=std::move(file_order); model->preview_history=std::move(history);
                    model->last_preview_undo=std::move(undo);
                    model->source_labels=std::move(source_labels);
                    model->cached_track_sort_labels=std::move(sort_labels);
                    model->cached_track_names=std::move(track_names);
                    model->cached_name_order_ascending=std::move(ascending);
                    model->cached_name_order_descending=std::move(descending);
                    model->location_queue=location_queue; model->current_choice=std::move(choice);
                    SendDlgItemMessageW(model->dialog,IDC_BATCH_LOCATION_FILTER,CB_SETCURSEL,
                        static_cast<WPARAM>(location_queue),0);
                    refresh_preview_history_list(*model);
                    update_master_table(*model);
                    SendDlgItemMessageW(model->dialog,IDC_METADATA_FILTER,CB_SETCURSEL,
                        inventory?3:static_cast<WPARAM>(focus),0);
                    model->focused_track_index=static_cast<std::size_t>(-1);
                    update_metadata_table(*model);
                    std::error_code cleanup_error;
                    std::filesystem::remove_all(temporary_directory,cleanup_error);
                }
            } restore_review_copy{state,state->entries,{},state->analyses,state->review_decisions,state->metadata_rows,
                state->metadata_row_index,state->detail_grid,state->metadata_focus,state->review_group_expanded,
                state->selected_track_index,state->existing_tags_view,state->review_pending_only,
                load_review_pending_only(),state->track_summaries,state->table,state->view_order,
                state->preview_history,state->last_preview_undo,state->source_labels,state->cached_track_sort_labels,
                state->cached_track_names,state->cached_name_order_ascending,state->cached_name_order_descending,
                state->location_queue,state->current_choice};
            require(GetKeyboardState(restore_review_copy.keys)!=FALSE);
            state->review_pending_only=false;
            // Generate initial fixture bytes; never write tags to a selected host source.
            const auto copy_directory=std::filesystem::temp_directory_path()/
                (L"studio-review-receipt-"+std::to_wstring(GetCurrentProcessId())+L"-"+
                    std::to_wstring(GetTickCount64()));
            require(std::filesystem::create_directory(copy_directory));
            restore_review_copy.temporary_directory=copy_directory;
            // Exercise the same native read-only rule-file acquisition used
            // by the production fallback, using only isolated fixture bytes.
            const auto rule_path=copy_directory/L"isolated-rules.json";
            std::string rule_bytes;
            require(!read_shared_rules_file(rule_path.wstring(),rule_bytes));
            { std::ofstream out(rule_path,std::ios::binary); out<<"{}"; require(out.good()); }
            require(read_shared_rules_file(rule_path.wstring(),rule_bytes) && rule_bytes=="{}");
            const HANDLE exclusive_rule=CreateFileW(rule_path.c_str(),GENERIC_READ,0,
                nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
            require(exclusive_rule!=INVALID_HANDLE_VALUE);
            bool rule_access_refused=false;
            try { (void)read_shared_rules_file(rule_path.wstring(),rule_bytes); }
            catch(const std::runtime_error&) {rule_access_refused=true;}
            CloseHandle(exclusive_rule);
            require(rule_access_refused && read_shared_rules_file(rule_path.wstring(),rule_bytes) && rule_bytes=="{}");
            std::filesystem::remove(rule_path);
            const auto copy_path=copy_directory/L"Synthetic-review.wav";
            std::string copy_wave;
            const auto copy_append_number=[&](std::uint32_t value,unsigned width) {
                for(unsigned byte=0;byte<width;++byte) copy_wave.push_back(static_cast<char>((value>>(8*byte))&255u));
            };
            copy_wave="RIFF"; copy_append_number(0,4); copy_wave+="WAVEfmt "; copy_append_number(16,4);
            copy_append_number(1,2); copy_append_number(1,2); copy_append_number(8000,4);
            copy_append_number(16000,4); copy_append_number(2,2); copy_append_number(16,2);
            copy_wave+="data"; copy_append_number(16000,4); copy_wave.append(16000,'\0');
            std::string copy_info="INFO";
            for(const auto& copy_tag:std::array<std::pair<std::string,std::string>,2>{{
                {"INAM","Synthetic review title"},{"IART","Synthetic review artist"}}}) {
                copy_info+=copy_tag.first;
                const auto copy_length=static_cast<std::uint32_t>(copy_tag.second.size()+1);
                for(unsigned byte=0;byte<4;++byte) copy_info.push_back(static_cast<char>((copy_length>>(8*byte))&255u));
                copy_info+=copy_tag.second; copy_info.push_back('\0');
                if(copy_length%2) copy_info.push_back('\0');
            }
            copy_wave+="LIST"; copy_append_number(static_cast<std::uint32_t>(copy_info.size()),4); copy_wave+=copy_info;
            const auto copy_riff_size=static_cast<std::uint32_t>(copy_wave.size()-8);
            for(unsigned byte=0;byte<4;++byte) copy_wave[4+byte]=static_cast<char>((copy_riff_size>>(8*byte))&255u);
            { std::ofstream copy_output(copy_path,std::ios::binary);
              copy_output.write(copy_wave.data(),static_cast<std::streamsize>(copy_wave.size()));
              require(copy_output.good()); }
            const auto copy_path_u8=copy_path.u8string();
            const std::string copy_raw_path(reinterpret_cast<const char*>(copy_path_u8.data()),copy_path_u8.size());
            pfc::string8 copy_canonical;
            filesystem::g_get_canonical_path(copy_raw_path.c_str(),copy_canonical);
            const std::string copy_url=copy_canonical.c_str();
            metadb_handle_ptr copy_handle;
            metadb::get()->handle_create(copy_handle,make_playable_location(copy_url.c_str(),0));
            // Cache only original decoder results; finalize actual SDK hints on the UI thread.
            auto copy_hints=std::async(std::launch::async,[copy_url] {
                input_info_reader::ptr copy_reader;
                input_entry::g_open_for_info_read(copy_reader,nullptr,copy_url.c_str(),fb2k::noAbort);
                auto copy_result=metadb_hint_list::create();
                copy_result->add_hint_reader(copy_url.c_str(),copy_reader,fb2k::noAbort);
                return copy_result;
            }).get();
            copy_hints->on_done();
            const auto copy_observation=probe_host_file_readonly(copy_url);
            require(copy_observation.state==HostFileState::ExistingFile);
            auto& copy_entry=state->entries.at(0);
            copy_entry.handle=copy_handle;
            copy_entry.input.source_path=copy_url; copy_entry.input.physical_id=copy_url;
            copy_entry.observed_physical_key=copy_observation.host_physical_key;
            copy_entry.observed_source_guard=copy_observation.source_guard;
            copy_entry.input.source_physical_key=copy_observation.host_physical_key;
            copy_entry.input.physical_source_qualified=true;
            const auto copy_original_doc=metadata_from_file_info(copy_handle->get_info_ref()->info());
            copy_entry.input_fingerprint=djmeta::fingerprint(copy_original_doc);
            copy_entry.staged=copy_original_doc;
            std::vector<djmeta::Rule> copy_rules;
            for(const auto& copy_field:copy_original_doc.fields) {
                if(copy_field.values.empty() || (_stricmp(copy_field.name.c_str(),"TITLE")!=0 &&
                    _stricmp(copy_field.name.c_str(),"ARTIST")!=0)) continue;
                djmeta::Rule copy_rule;
                copy_rule.id="qa.review-receipt."+std::to_string(copy_rules.size());
                copy_rule.fields={copy_field.name}; copy_rule.transform=djmeta::TransformKind::ReplaceWith;
                copy_rule.replacement="Synthetic proposal "+std::to_string(copy_rules.size());
                copy_rule.safety=copy_rules.empty()?djmeta::SafetyClass::Review:djmeta::SafetyClass::Confident;
                copy_rule.rationale="Synthetic original-dialog evidence";
                copy_rules.push_back(copy_rule);
                if(copy_rules.size()==2) break;
            }
            if(copy_rules.size()!=2) {
                std::string copy_fields;
                for(const auto& copy_field:copy_original_doc.fields) copy_fields+=" ["+copy_field.name+"]";
                throw std::runtime_error("Synthetic WAV decoder must expose TITLE and ARTIST; actual fields:"+copy_fields);
            }
            require(copy_rules.size()==2);
            state->analyses[0]=djmeta::Engine{}.analyze(copy_original_doc,copy_rules,"qa-review-receipt");
            require(state->analyses[0].proposals.size()>=2);
            state->review_decisions[0].assign(state->analyses[0].proposals.size(),{});
            state->review_decisions[0][0]={djmeta::ReviewAction::ManualValue,"Manual Ω value"};
            state->review_decisions[0][1]={djmeta::ReviewAction::Reject,{}};
            state->metadata_rows=djmeta::describe_metadata_diffs(state->analyses);
            state->metadata_row_index=djmeta::index_track_diffs(state->metadata_rows,state->entries.size());
            state->selected_track_index=0; state->focused_track_index=static_cast<std::size_t>(-1);
            state->existing_tags_view=false; state->metadata_focus=djmeta::MetadataFocus::All;
            state->review_group_expanded={true,true,true};
            TabCtrl_SetCurSel(state->tabs,1); show_preview_page(dialog,*state,true,false);
            SendDlgItemMessageW(dialog,IDC_METADATA_FILTER,CB_SETCURSEL,2,0);
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_METADATA_FILTER,CBN_SELCHANGE),0);
            const auto select_copy_proposals=[&] {
                ListView_SetItemState(state->metadata_list,-1,0,LVIS_SELECTED|LVIS_FOCUSED);
                int copy_selected=0;
                for(std::size_t copy_row=0;copy_row<state->metadata_view_order.size();++copy_row) {
                    if(state->metadata_view_group[copy_row]!=-1) continue;
                    const auto copy_index=state->metadata_view_order[copy_row];
                    if(state->focused_metadata_rows[copy_index].proposal_index>=2) continue;
                    ListView_SetItemState(state->metadata_list,static_cast<int>(copy_row),LVIS_SELECTED,LVIS_SELECTED);
                    ++copy_selected;
                }
                require(copy_selected==2);
            };
            select_copy_proposals();
            // Original Review command: explicit manual correction -> detached
            // disabled REVIEW draft + full captured-batch impact on clipboard.
            const auto correction_rules_before=state->captured_rules.json;
            const auto correction_staged_before=state->entries[0].staged;
            const auto correction_proposals_before=state->analyses[0].proposals;
            const auto correction_select_manual=[&] {
                ListView_SetItemState(state->metadata_list,-1,0,LVIS_SELECTED|LVIS_FOCUSED);
                for(std::size_t row=0;row<state->metadata_view_order.size();++row) {
                    if(state->metadata_view_group[row]!=-1) continue;
                    if(state->focused_metadata_rows[state->metadata_view_order[row]].proposal_index==0)
                        ListView_SetItemState(state->metadata_list,static_cast<int>(row),
                            LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);
                }
                require(ListView_GetSelectedCount(state->metadata_list)==1);
            };
            const auto correction_command=[&] {
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(kNativeCorrectionRuleDraftCommand,0),0);
            };
            correction_select_manual();
            correction_command();
            const auto correction_report=from_utf8(read_manual_clipboard_text(dialog));
            require(correction_report==capture_correction_rule_report(*state) &&
                    correction_report.find(L"Safety: REVIEW")!=std::wstring::npos &&
                    correction_report.find(L"Enabled: false (not installed)")!=std::wstring::npos &&
                    correction_report.find(L"Manual Ω value")!=std::wstring::npos &&
                    correction_report.find(L"Exact original matches: 1")!=std::wstring::npos &&
                    correction_report.find(L"Source #: 1\r\nImpact: Exact original match: draft changes active preview")!=std::wstring::npos &&
                    correction_report.find(L"Original value: "+from_utf8(state->analyses[0].proposals[0].original_value))!=std::wstring::npos &&
                    correction_report.find(L"Active rules: "+from_utf8(state->analyses[0].proposals[0].original_value))!=std::wstring::npos &&
                    correction_report.find(L"With draft: Manual Ω value")!=std::wstring::npos &&
                    correction_report.find(L"With draft, second pass: Manual Ω value")!=std::wstring::npos &&
                    correction_report.find(L"Second-pass changes with draft: 0")!=std::wstring::npos &&
                    read_control(dialog,IDC_BATCH_HINT).find(L"Disabled REVIEW rule draft")==0);
            // View uses the same checked impact, but does not touch the clipboard.
            const auto draft_view_decisions=state->review_decisions;
            const auto draft_view_history=state->preview_history.events().size();
            native_copy_audit_text_to_clipboard(dialog,L"Keep correction clipboard");
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(kNativeCorrectionRuleViewCommand,0),0);
            require(state->rule_report_visible && state->plan_review_visible &&
                read_control(dialog,IDC_BATCH_PLAN_REVIEW)==correction_report &&
                read_manual_clipboard_text(dialog)=="Keep correction clipboard");
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_METADATA_ACCEPT,BN_CLICKED),0);
            require(state->review_decisions==draft_view_decisions);
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_BATCH_AUDIT,BN_CLICKED),0);
            require(!state->rule_report_visible && !state->plan_review_visible &&
                ListView_GetSelectedCount(state->metadata_list)==1 &&
                state->review_decisions==draft_view_decisions &&
                state->preview_history.events().size()==draft_view_history &&
                state->captured_rules.json==correction_rules_before);
            const HMENU correction_menu=create_normalization_review_copy_menu(false,false,false,false,true);
            require(correction_menu && GetMenuItemCount(correction_menu)==14 &&
                    GetMenuItemID(correction_menu,3)==kNativeCorrectionRuleDraftCommand &&
                    (GetMenuState(correction_menu,3,MF_BYPOSITION)&MF_GRAYED)==0);
            require(GetMenuItemID(correction_menu,4)==kNativeCorrectionRuleJsonCommand &&
                    (GetMenuState(correction_menu,4,MF_BYPOSITION)&MF_GRAYED)==0);
            require(GetMenuItemID(correction_menu,8)==kNativeCorrectionRuleViewCommand &&
                (GetMenuState(correction_menu,8,MF_BYPOSITION)&MF_GRAYED)==0 &&
                (GetMenuState(correction_menu,9,MF_BYPOSITION)&MF_GRAYED)!=0);
            require(GetMenuItemID(correction_menu,11)==kNativeCorrectionRuleEditCommand &&
                (GetMenuState(correction_menu,11,MF_BYPOSITION)&MF_GRAYED)==0 &&
                (GetMenuState(correction_menu,12,MF_BYPOSITION)&MF_GRAYED)!=0);
            DestroyMenu(correction_menu);
            const auto correction_transfer_expected=djmeta::serialize_correction_rule_draft(capture_correction_rule(
                *state,djmeta::parse_ruleset_json(state->captured_rules.json).rules));
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(kNativeCorrectionRuleJsonCommand,0),0);
            const auto correction_transfer=read_manual_clipboard_text(dialog);
            require(correction_transfer==correction_transfer_expected &&
                    read_control(dialog,IDC_BATCH_HINT).find(L"Disabled REVIEW rule JSON copied")==0);
            const auto correction_parsed=djmeta::parse_ruleset_json(correction_transfer);
            require(correction_parsed.schema_version==1 && correction_parsed.rules.size()==1 &&
                    !correction_parsed.rules[0].enabled && correction_parsed.rules[0].safety==djmeta::SafetyClass::Review &&
                    correction_parsed.rules[0].replacement=="Manual Ω value");
            // Clipboard transfer intake is independent of Manual decisions
            // and selected proposal rows. It replaces JSON only on success.
            const auto clipboard_impact_command=[&] {
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(kNativeClipboardRuleImpactCommand,0),0);
            };
            const auto clipboard_manual_before=state->review_decisions[0][0];
            state->review_decisions[0][0]={djmeta::ReviewAction::Pending,{}};
            ListView_SetItemState(state->metadata_list,-1,0,LVIS_SELECTED|LVIS_FOCUSED);
            native_copy_audit_text_to_clipboard(dialog,from_utf8(correction_transfer_expected));
            clipboard_impact_command();
            const auto clipboard_impact_report=from_utf8(read_manual_clipboard_text(dialog));
            require(clipboard_impact_report.find(L"Clipboard correction draft; origin unverified, not installed")!=std::wstring::npos &&
                    clipboard_impact_report.find(L"Correction source #:")==std::wstring::npos &&
                    clipboard_impact_report.find(L"With draft: Manual Ω value")!=std::wstring::npos &&
                    read_control(dialog,IDC_BATCH_HINT).find(L"Clipboard draft impact copied.")==0 &&
                    state->review_decisions[0][0].action==djmeta::ReviewAction::Pending &&
                    state->review_decisions[0][0].manual_value.empty());
            const auto imported_view_decisions=state->review_decisions;
            native_copy_audit_text_to_clipboard(dialog,from_utf8(correction_transfer_expected));
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(kNativeClipboardRuleViewCommand,0),0);
            require(state->rule_report_visible && state->plan_review_visible &&
                read_control(dialog,IDC_BATCH_PLAN_REVIEW)==clipboard_impact_report &&
                read_manual_clipboard_text(dialog)==correction_transfer_expected &&
                state->review_decisions==imported_view_decisions);
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_BATCH_AUDIT,BN_CLICKED),0);
            require(!state->rule_report_visible && !state->plan_review_visible &&
                state->review_decisions==imported_view_decisions &&
                read_manual_clipboard_text(dialog)==correction_transfer_expected);
            native_copy_audit_text_to_clipboard(dialog,L"Not a correction draft");
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(kNativeClipboardRuleViewCommand,0),0);
            require(!state->rule_report_visible && !state->plan_review_visible &&
                read_manual_clipboard_text(dialog)=="Not a correction draft");
            const HMENU clipboard_impact_menu=create_normalization_review_copy_menu(false,false,true,false,false,true);
            require(clipboard_impact_menu && GetMenuItemCount(clipboard_impact_menu)==14 &&
                    GetMenuItemID(clipboard_impact_menu,5)==kNativeClipboardRuleImpactCommand &&
                    (GetMenuState(clipboard_impact_menu,5,MF_BYPOSITION)&MF_GRAYED)==0 &&
                    (GetMenuState(clipboard_impact_menu,3,MF_BYPOSITION)&MF_GRAYED)!=0);
            require(GetMenuItemID(clipboard_impact_menu,9)==kNativeClipboardRuleViewCommand &&
                (GetMenuState(clipboard_impact_menu,9,MF_BYPOSITION)&MF_GRAYED)==0 &&
                (GetMenuState(clipboard_impact_menu,8,MF_BYPOSITION)&MF_GRAYED)!=0);
            require(GetMenuItemID(clipboard_impact_menu,12)==kNativeClipboardRuleEditCommand &&
                (GetMenuState(clipboard_impact_menu,12,MF_BYPOSITION)&MF_GRAYED)==0 &&
                (GetMenuState(clipboard_impact_menu,11,MF_BYPOSITION)&MF_GRAYED)!=0);
            DestroyMenu(clipboard_impact_menu);
            // Rule inventory is independent of selected proposals and Manual
            // decisions. Original Review WM_COMMAND, clipboard and menu.
            const auto rule_inventory_expected=capture_rule_inventory(*state);
            const auto rule_inventory_decisions=state->review_decisions;
            const auto rule_inventory_history=state->preview_history.events().size();
            const auto rule_inventory_command=[&] {
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(kNativeRuleInventoryCommand,0),0);
            };
            rule_inventory_command();
            require(from_utf8(read_manual_clipboard_text(dialog))==rule_inventory_expected &&
                rule_inventory_expected.find(L"captured normalization rule inventory")!=std::wstring::npos &&
                rule_inventory_expected.find(L"Revision: "+from_utf8(
                    djmeta::parse_ruleset_json(correction_rules_before).revision))!=std::wstring::npos &&
                read_control(dialog,IDC_BATCH_HINT).find(L"Captured normalization rules copied")==0 &&
                state->captured_rules.json==correction_rules_before &&
                state->review_decisions==rule_inventory_decisions &&
                state->preview_history.events().size()==rule_inventory_history);
            const HMENU rule_inventory_menu=create_normalization_review_copy_menu(
                false,false,false,false,false,false,true);
            require(rule_inventory_menu && GetMenuItemCount(rule_inventory_menu)==14 &&
                GetMenuItemID(rule_inventory_menu,6)==kNativeRuleInventoryCommand &&
                (GetMenuState(rule_inventory_menu,6,MF_BYPOSITION)&MF_GRAYED)==0 &&
                GetMenuItemID(rule_inventory_menu,7)==kNativeRuleInventoryViewCommand &&
                (GetMenuState(rule_inventory_menu,7,MF_BYPOSITION)&MF_GRAYED)==0);
            const auto filters_menu=GetSubMenu(rule_inventory_menu,10);
            require(filters_menu && GetMenuItemCount(filters_menu)==5 &&
                GetMenuItemID(filters_menu,0)==kNativeRuleEnabledViewCommand &&
                GetMenuItemID(filters_menu,1)==kNativeRuleDisabledViewCommand &&
                GetMenuItemID(filters_menu,4)==kNativeRuleReviewViewCommand);
            require(GetMenuItemID(rule_inventory_menu,13)==kNativeRuleBrowserCommand &&
                (GetMenuState(rule_inventory_menu,13,MF_BYPOSITION)&MF_GRAYED)==0);
            DestroyMenu(rule_inventory_menu);
            // The original HWND shows the exact same evidence without
            // clipboard mutation or another window. Hidden commands cannot
            // accept a proposal while the inventory is covering Review.
            const auto rule_view_command=[&] {
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(kNativeRuleInventoryViewCommand,0),0);
            };
            const auto rule_view_style=[](HWND window) {
                return (GetWindowLongPtrW(window,GWL_STYLE)&WS_VISIBLE)!=0;
            };
            const auto rule_view_back=GetDlgItem(dialog,IDC_BATCH_AUDIT);
            const auto rule_view_marks=ListView_GetSelectedCount(state->metadata_list);
            rule_view_command();
            require(state->rule_report_visible && state->plan_review_visible &&
                rule_view_style(state->plan_review) && rule_view_style(rule_view_back) &&
                !rule_view_style(state->metadata_list) && rule_view_style(state->tabs) &&
                read_control(dialog,IDC_BATCH_PLAN_REVIEW)==rule_inventory_expected &&
                read_control(dialog,IDC_BATCH_AUDIT)==L"Back to Review" &&
                GetFocus()==state->plan_review);
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_METADATA_ACCEPT,BN_CLICKED),0);
            require(state->rule_report_visible && state->review_decisions==rule_inventory_decisions);
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_BATCH_AUDIT,BN_CLICKED),0);
            require(!state->rule_report_visible && !state->plan_review_visible &&
                !rule_view_style(state->plan_review) && !rule_view_style(rule_view_back) &&
                rule_view_style(state->metadata_list) &&
                GetWindowTextLengthW(state->plan_review)==0 &&
                ListView_GetSelectedCount(state->metadata_list)==rule_view_marks &&
                from_utf8(read_manual_clipboard_text(dialog))==rule_inventory_expected &&
                state->review_decisions==rule_inventory_decisions);
            for(const unsigned command:{kNativeRuleEnabledViewCommand,kNativeRuleDisabledViewCommand,
                    kNativeRuleSafeViewCommand,kNativeRuleConfidentViewCommand,kNativeRuleReviewViewCommand}) {
                const auto inventory_view_filter=native_rule_inventory_view_filter(command);
                require(inventory_view_filter.has_value());
                const auto filtered=capture_rule_inventory(*state,*inventory_view_filter);
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(command,0),0);
                require(state->rule_report_visible && state->plan_review_visible &&
                    read_control(dialog,IDC_BATCH_PLAN_REVIEW)==filtered &&
                    filtered.find(L"Display filter: ")!=std::wstring::npos &&
                    state->review_decisions==rule_inventory_decisions &&
                    state->captured_rules.json==correction_rules_before &&
                    from_utf8(read_manual_clipboard_text(dialog))==rule_inventory_expected);
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_BATCH_AUDIT,BN_CLICKED),0);
                require(!state->rule_report_visible && !state->plan_review_visible &&
                    ListView_GetSelectedCount(state->metadata_list)==rule_view_marks);
            }
            rule_view_command();
            require(state->rule_report_visible);
            hide_plan_review(*state);
            require(!state->rule_report_visible && !state->plan_review_visible &&
                !rule_view_style(state->plan_review) && rule_view_style(state->metadata_list));
            // Original native table browser: explicit filter, stable rule
            // identity, detail, empty results and no hidden Review dispatch.
            const HWND browser_list=GetDlgItem(dialog,IDC_RULE_BROWSER_LIST);
            const HWND browser_query=GetDlgItem(dialog,IDC_RULE_BROWSER_QUERY);
            const HWND browser_detail=GetDlgItem(dialog,IDC_RULE_BROWSER_DETAIL);
            const auto browser_open=[&] {
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(kNativeRuleBrowserCommand,0),0);
            };
            const auto browser_apply=[&] {
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_RULE_BROWSER_SEARCH,BN_CLICKED),
                    reinterpret_cast<LPARAM>(GetDlgItem(dialog,IDC_RULE_BROWSER_SEARCH)));
            };
            const auto browser_expected_count=djmeta::parse_ruleset_json(correction_rules_before).rules.size();
            require(browser_expected_count>0);
            const HWND browse_button=GetDlgItem(dialog,IDC_RULE_BROWSER_OPEN);
            require(browse_button && rule_view_style(browse_button) &&
                    IsWindowEnabled(browse_button));
            // An unbound notification or hidden page cannot open the browser.
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_RULE_BROWSER_OPEN,BN_CLICKED),0);
            require(!state->rule_browser);
            const auto browser_tab=TabCtrl_GetCurSel(state->tabs);
            TabCtrl_SetCurSel(state->tabs,0);
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_RULE_BROWSER_OPEN,BN_CLICKED),
                reinterpret_cast<LPARAM>(browse_button));
            require(!state->rule_browser);
            TabCtrl_SetCurSel(state->tabs,browser_tab);
            // Actual resource-backed Review button, sharing the existing dispatch.
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_RULE_BROWSER_OPEN,BN_CLICKED),
                reinterpret_cast<LPARAM>(browse_button));
            if(!state->rule_browser) throw std::runtime_error(
                "Rule browser failed to open: "+to_utf8(read_control(dialog,IDC_BATCH_HINT)));
            require(state->rule_browser->applied);
            require(!rule_view_style(browse_button));
            require(rule_view_style(browser_list) && rule_view_style(browser_detail));
            require(!rule_view_style(state->plan_review));
            require(GetFocus()==browser_query);
            require(ListView_GetSelectedCount(browser_list)==0);
            require(static_cast<std::size_t>(ListView_GetItemCount(browser_list))==browser_expected_count);
            require(state->rule_browser->ids.size()==browser_expected_count);
            require(read_control(dialog,IDC_RULE_BROWSER_DETAIL)==rule_inventory_expected);
            const auto browser_rule_id=state->rule_browser->ids.front();
            const auto browser_rules=djmeta::parse_ruleset_json(correction_rules_before);
            const auto browser_order=native_rule_inventory_order(browser_rules);
            for(std::size_t browser_row=0;browser_row<browser_order.size();++browser_row) {
                const auto* browser_rule=browser_order[browser_row];
                require(state->rule_browser->ids[browser_row]==browser_rule->id);
                const std::wstring browser_expected_cells[]{
                    native_evidence_receipt_escape(from_utf8(browser_rule->id)),
                    std::to_wstring(browser_rule->priority),
                    browser_rule->enabled?L"Enabled":L"Disabled",
                    from_utf8(djmeta::to_string(browser_rule->safety))};
                for(int browser_column=0;browser_column<4;++browser_column) {
                    std::wstring browser_cell(browser_expected_cells[browser_column].size()+2,L'\0');
                    LVITEMW browser_read{};
                    browser_read.iSubItem=browser_column;
                    browser_read.pszText=browser_cell.data();
                    browser_read.cchTextMax=static_cast<int>(browser_cell.size());
                    const auto browser_length=SendMessageW(browser_list,LVM_GETITEMTEXTW,
                        static_cast<WPARAM>(browser_row),reinterpret_cast<LPARAM>(&browser_read));
                    require(browser_length>=0 &&
                        static_cast<std::size_t>(browser_length)==browser_expected_cells[browser_column].size() &&
                        std::wstring_view(browser_cell.c_str())==browser_expected_cells[browser_column]);
                }
            }
            ListView_SetItemState(browser_list,0,LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);
            require(read_control(dialog,IDC_RULE_BROWSER_DETAIL)==
                capture_rule_inventory(*state,NativeRuleInventoryFilter::All,L"",browser_rule_id));
            SetWindowTextW(browser_query,L"no-rule-with-this-unmatched-id-12345");
            require(!state->rule_browser->applied && ListView_GetItemCount(browser_list)==0 &&
                !IsWindowEnabled(browser_list));
            // Real Help and declined Refresh preserve a dirty filter, not
            // a new result or an implicit rule application.
            const auto browser_modal_context=state->online_context_version.current();
            const auto browser_modal_detail=read_control(dialog,IDC_RULE_BROWSER_DETAIL);
            const auto browser_modal_clipboard=read_manual_clipboard_text(dialog);
            for(const auto open_help:{true,false}) {
                const int action=open_help?IDC_BATCH_HELP:IDC_BATCH_REFRESH;
                modal_review(open_help?L"How to use Music Metadata Studio":L"Refresh preview only",
                    open_help?IDOK:IDNO,[&] {
                        require(state->receipt_modal_active && state->rule_browser && !state->rule_browser->applied);
                        SendMessageW(dialog,WM_ACTIVATE,WA_ACTIVE,0);
                        browser_apply(); // nested parent command is inert
                        require_owned_modal_tab_veto();
                    },[&] { SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(action,BN_CLICKED),
                            reinterpret_cast<LPARAM>(GetDlgItem(dialog,action))); });
                require(!state->receipt_modal_active && state->rule_browser && !state->rule_browser->applied &&
                    read_control(dialog,IDC_RULE_BROWSER_QUERY)==L"no-rule-with-this-unmatched-id-12345" &&
                    read_control(dialog,IDC_RULE_BROWSER_DETAIL)==browser_modal_detail &&
                    !IsWindowEnabled(browser_list) && state->online_context_version.matches(browser_modal_context) &&
                    read_manual_clipboard_text(dialog)==browser_modal_clipboard);
            }
            // Unbound or wrong-control commands cannot apply a dirty filter.
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_RULE_BROWSER_SEARCH,BN_CLICKED),0);
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_RULE_BROWSER_SEARCH,BN_CLICKED),
                reinterpret_cast<LPARAM>(browser_query));
            require(!state->rule_browser->applied && !IsWindowEnabled(browser_list));
            SetFocus(browser_query);
            require((SendMessageW(browser_query,WM_GETDLGCODE,VK_RETURN,0)&DLGC_WANTMESSAGE)!=0);
            require((SendMessageW(browser_query,WM_GETDLGCODE,VK_ESCAPE,0)&DLGC_WANTMESSAGE)!=0);
            SendMessageW(browser_query,WM_IME_STARTCOMPOSITION,0,0);
            SendMessageW(dialog,kNativeQueryKeyMessage,VK_RETURN,reinterpret_cast<LPARAM>(browser_query));
            require(!state->rule_browser->applied);
            SendMessageW(browser_query,WM_IME_ENDCOMPOSITION,0,0);
            SendMessageW(browser_query,WM_KEYDOWN,VK_RETURN,0);
            require(state->rule_browser->applied && state->rule_browser->ids.empty() &&
                read_control(dialog,IDC_RULE_BROWSER_DETAIL).find(L"Shown rules: 0")!=std::wstring::npos);
            SetWindowTextW(browser_query,from_utf8(browser_rule_id).c_str());
            browser_apply();
            require(state->rule_browser->applied && !state->rule_browser->ids.empty() &&
                state->rule_browser->ids.front()==browser_rule_id);
            SendDlgItemMessageW(dialog,IDC_RULE_BROWSER_FILTER,CB_SETCURSEL,2,0);
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_RULE_BROWSER_FILTER,CBN_SELCHANGE),
                reinterpret_cast<LPARAM>(GetDlgItem(dialog,IDC_RULE_BROWSER_FILTER)));
            require(!state->rule_browser->applied && ListView_GetItemCount(browser_list)==0);
            browser_apply();
            require(state->rule_browser->applied &&
                read_control(dialog,IDC_RULE_BROWSER_DETAIL)==capture_rule_inventory(*state,
                    NativeRuleInventoryFilter::Disabled,from_utf8(browser_rule_id)));
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_METADATA_ACCEPT,BN_CLICKED),0);
            require(state->review_decisions==rule_inventory_decisions);
            SetFocus(browser_query);
            SendMessageW(browser_query,WM_KEYDOWN,VK_ESCAPE,0);
            require(GetFocus()==browse_button);
            require(!state->rule_browser && !state->rule_report_visible &&
                rule_view_style(browse_button) && IsWindowEnabled(browse_button) &&
                !rule_view_style(browser_list) && GetWindowTextLengthW(browser_detail)==0 &&
                ListView_GetSelectedCount(state->metadata_list)==rule_view_marks &&
                from_utf8(read_manual_clipboard_text(dialog))==rule_inventory_expected);
            browser_open();
            require(state->rule_browser && ListView_GetItemCount(browser_list)>0);
            LVITEMW browser_bad_identity{};
            browser_bad_identity.mask=LVIF_PARAM; browser_bad_identity.iItem=0;
            browser_bad_identity.lParam=0;
            require(SendMessageW(browser_list,LVM_SETITEMW,0,
                reinterpret_cast<LPARAM>(&browser_bad_identity))!=FALSE);
            ListView_SetItemState(browser_list,0,LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);
            require(!state->rule_browser && !state->rule_report_visible &&
                from_utf8(read_manual_clipboard_text(dialog))==rule_inventory_expected);
            browser_open();
            require(state->rule_browser.has_value());
            state->stale=true; browser_apply();
            require(!state->rule_browser && !state->rule_report_visible);
            state->stale=false;
            const auto rule_inventory_tab=TabCtrl_GetCurSel(state->tabs);
            TabCtrl_SetCurSel(state->tabs,0);
            rule_inventory_command();
            require(from_utf8(read_manual_clipboard_text(dialog))==rule_inventory_expected &&
                read_control(dialog,IDC_BATCH_HINT).find(L"Rule inventory blocked:")==0);
            TabCtrl_SetCurSel(state->tabs,rule_inventory_tab);
            state->stale=true;
            rule_inventory_command();
            rule_view_command();
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(kNativeRuleEnabledViewCommand,0),0);
            require(!state->rule_report_visible && !state->plan_review_visible &&
                from_utf8(read_manual_clipboard_text(dialog))==rule_inventory_expected);
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(kNativeCorrectionRuleViewCommand,0),0);
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(kNativeClipboardRuleViewCommand,0),0);
            require(!state->rule_report_visible && !state->plan_review_visible &&
                from_utf8(read_manual_clipboard_text(dialog))==rule_inventory_expected);
            state->stale=false;
            const auto clipboard_impact_blocked=[&](const std::wstring& input) {
                native_copy_audit_text_to_clipboard(dialog,input);
                clipboard_impact_command();
                require(from_utf8(read_manual_clipboard_text(dialog))==input &&
                        read_control(dialog,IDC_BATCH_HINT).find(L"Clipboard rule impact blocked:")==0);
            };
            const auto clipboard_valid_json=from_utf8(correction_transfer_expected);
            native_copy_audit_text_to_clipboard(dialog,L"New clipboard text");
            bool clipboard_compare_blocked=false;
            try {
                native_copy_audit_text_to_clipboard(dialog,L"Unexpected replacement",std::wstring_view(L"Old clipboard text"));
            } catch(const std::runtime_error&) { clipboard_compare_blocked=true; }
            require(clipboard_compare_blocked && read_manual_clipboard_text(dialog)=="New clipboard text");
            clipboard_impact_blocked(L"Not a correction draft");
            clipboard_impact_blocked(std::wstring(16385,L'x'));
            auto clipboard_enabled_json=clipboard_valid_json;
            const auto clipboard_enabled_at=clipboard_enabled_json.find(L"\"enabled\": false");
            require(clipboard_enabled_at!=std::wstring::npos);
            clipboard_enabled_json.replace(clipboard_enabled_at,std::wstring(L"\"enabled\": false").size(),L"\"enabled\": true");
            clipboard_impact_blocked(clipboard_enabled_json);
            state->stale=true; clipboard_impact_blocked(clipboard_valid_json); state->stale=false;
            state->existing_tags_view=true; clipboard_impact_blocked(clipboard_valid_json); state->existing_tags_view=false;
            state->checking_snapshot=true; clipboard_impact_blocked(clipboard_valid_json); state->checking_snapshot=false;
            TabCtrl_SetCurSel(state->tabs,0); clipboard_impact_blocked(clipboard_valid_json); TabCtrl_SetCurSel(state->tabs,1);
            state->detail_grid.sort_descending=!state->detail_grid.sort_descending;
            update_metadata_table(*state);
            native_copy_audit_text_to_clipboard(dialog,clipboard_valid_json); clipboard_impact_command();
            require(from_utf8(read_manual_clipboard_text(dialog))==clipboard_impact_report &&
                    state->captured_rules.json==correction_rules_before &&
                    state->entries[0].staged==correction_staged_before &&
                    state->analyses[0].proposals==correction_proposals_before);
            state->review_decisions[0][0]=clipboard_manual_before;
            correction_select_manual();
            const auto correction_blocked=[&] {
                native_copy_audit_text_to_clipboard(dialog,L"Correction draft marker");
                correction_command();
                require(read_manual_clipboard_text(dialog)=="Correction draft marker" &&
                        read_control(dialog,IDC_BATCH_HINT).find(L"Correction rule draft blocked:")==0);
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(kNativeCorrectionRuleJsonCommand,0),0);
                require(read_manual_clipboard_text(dialog)=="Correction draft marker" &&
                        read_control(dialog,IDC_BATCH_HINT).find(L"Correction rule draft blocked:")==0);
            };
            state->stale=true; correction_blocked(); state->stale=false;
            state->existing_tags_view=true; correction_blocked(); state->existing_tags_view=false;
            TabCtrl_SetCurSel(state->tabs,0); correction_blocked(); TabCtrl_SetCurSel(state->tabs,1);
            state->review_decisions[0][0].action=djmeta::ReviewAction::Accept;
            correction_blocked(); state->review_decisions[0][0].action=djmeta::ReviewAction::ManualValue;
            select_copy_proposals(); correction_blocked(); correction_select_manual();
            const auto correction_fingerprint=state->entries[0].input_fingerprint;
            state->entries[0].input_fingerprint="stale";
            correction_blocked(); state->entries[0].input_fingerprint=correction_fingerprint;
            const auto correction_row=static_cast<std::size_t>(ListView_GetNextItem(state->metadata_list,-1,LVNI_SELECTED));
            const auto correction_old_map=state->metadata_view_order[correction_row];
            state->metadata_view_order[correction_row]=state->focused_metadata_rows.size();
            correction_blocked(); state->metadata_view_order[correction_row]=correction_old_map;
            state->detail_grid.sort_descending=!state->detail_grid.sort_descending;
            update_metadata_table(*state); correction_select_manual();
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(kNativeCorrectionRuleJsonCommand,0),0);
            require(read_manual_clipboard_text(dialog)==correction_transfer_expected);
            correction_command();
            require(from_utf8(read_manual_clipboard_text(dialog))==correction_report &&
                    state->captured_rules.json==correction_rules_before &&
                    state->entries[0].staged==correction_staged_before &&
                    state->analyses[0].proposals==correction_proposals_before &&
                    state->review_decisions[0][0].action==djmeta::ReviewAction::ManualValue &&
                    state->review_decisions[0][0].manual_value=="Manual Ω value");
            // Original resource-backed detached editor: real input, preview,
            // reset, export, hidden Review isolation and stale refusal.
            const auto editor_decisions_before=state->review_decisions;
            const auto editor_history_before=state->preview_history.events().size();
            const auto editor_send=[&](int editor_id) {
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(editor_id,BN_CLICKED),
                    reinterpret_cast<LPARAM>(GetDlgItem(dialog,editor_id)));
            };
            const auto editor_input=GetDlgItem(dialog,IDC_RULE_DRAFT_REPLACEMENT);
            const auto editor_copy_button=GetDlgItem(dialog,IDC_RULE_DRAFT_COPY);
            native_copy_audit_text_to_clipboard(dialog,L"Keep editor clipboard");
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(kNativeCorrectionRuleEditCommand,0),0);
            require(state->rule_editor && state->rule_report_visible &&
                rule_view_style(editor_input) && GetFocus()==editor_input &&
                read_control(dialog,IDC_RULE_DRAFT_REPLACEMENT)==L"Manual Ω value" &&
                read_manual_clipboard_text(dialog)=="Keep editor clipboard");
            SetWindowTextW(editor_input,L"Edited Ω value");
            require(!IsWindowEnabled(editor_copy_button) &&
                read_control(dialog,IDC_BATCH_PLAN_REVIEW).find(L"Preview impact before copying JSON")!=std::wstring::npos);
            const auto editor_modal_context=state->online_context_version.current();
            const auto editor_modal_report=read_control(dialog,IDC_BATCH_PLAN_REVIEW);
            for(const auto open_help:{true,false}) {
                const int action=open_help?IDC_BATCH_HELP:IDC_BATCH_REFRESH;
                modal_review(open_help?L"How to use Music Metadata Studio":L"Refresh preview only",
                    open_help?IDOK:IDNO,[&] {
                        require(state->receipt_modal_active && state->rule_editor && !IsWindowEnabled(editor_copy_button));
                        SendMessageW(dialog,WM_ACTIVATE,WA_ACTIVE,0);
                        editor_send(IDC_RULE_DRAFT_RESET);
                        require_owned_modal_tab_veto();
                    },[&] {editor_send(action);});
                require(!state->receipt_modal_active && state->rule_editor &&
                    read_control(dialog,IDC_RULE_DRAFT_REPLACEMENT)==L"Edited Ω value" &&
                    read_control(dialog,IDC_BATCH_PLAN_REVIEW)==editor_modal_report &&
                    !IsWindowEnabled(editor_copy_button) && state->online_context_version.matches(editor_modal_context) &&
                    read_manual_clipboard_text(dialog)=="Keep editor clipboard" &&
                    state->review_decisions==editor_decisions_before);
            }
            // A resize must preserve dirty input, the displayed impact warning
            // and the disabled Copy gate. This invokes the real layout path.
            {
                RECT editor_client{};
                require(GetClientRect(dialog,&editor_client)!=FALSE);
                const auto before_report=read_control(dialog,IDC_BATCH_PLAN_REVIEW);
                const auto before_revision=state->workflow_revision;
                const auto before_context=state->online_context_version.current();
                resize_batch_dialog(*state,editor_client.right+MulDiv(160,state->active_dpi,96),
                    editor_client.bottom+MulDiv(40,state->active_dpi,96));
                resize_batch_dialog(*state,editor_client.right,editor_client.bottom);
                require(state->rule_editor && read_control(dialog,IDC_RULE_DRAFT_REPLACEMENT)==L"Edited Ω value" &&
                    read_control(dialog,IDC_BATCH_PLAN_REVIEW)==before_report &&
                    !IsWindowEnabled(editor_copy_button) &&
                    state->workflow_revision==before_revision &&
                    state->online_context_version.matches(before_context));
            }
            editor_send(IDC_RULE_DRAFT_COPY);
            require(read_manual_clipboard_text(dialog)=="Keep editor clipboard" &&
                !IsWindowEnabled(editor_copy_button));
            // Only the real preview control or focused plain Enter can
            // validate a dirty detached draft; Enter never copies JSON.
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_RULE_DRAFT_PREVIEW,BN_CLICKED),0);
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_RULE_DRAFT_PREVIEW,BN_CLICKED),
                reinterpret_cast<LPARAM>(editor_input));
            require(!IsWindowEnabled(editor_copy_button));
            SetFocus(editor_input);
            require((SendMessageW(editor_input,WM_GETDLGCODE,VK_RETURN,0)&DLGC_WANTMESSAGE)!=0);
            SendMessageW(editor_input,WM_KEYDOWN,VK_RETURN,0);
            require(IsWindowEnabled(editor_copy_button) &&
                read_manual_clipboard_text(dialog)=="Keep editor clipboard" &&
                read_control(dialog,IDC_BATCH_PLAN_REVIEW).find(L"With draft: Edited Ω value")!=std::wstring::npos);
            editor_send(IDC_RULE_DRAFT_COPY);
            const auto editor_export=djmeta::parse_correction_rule_draft_transfer(read_manual_clipboard_text(dialog));
            require(!editor_export.enabled && editor_export.safety==djmeta::SafetyClass::Review &&
                editor_export.replacement=="Edited Ω value" &&
                editor_export.id!=state->rule_editor->baseline.id &&
                editor_export.match_value==state->rule_editor->baseline.match_value);
            SetWindowTextW(editor_input,L"");
            editor_send(IDC_RULE_DRAFT_PREVIEW);
            require(!IsWindowEnabled(editor_copy_button) &&
                read_control(dialog,IDC_BATCH_PLAN_REVIEW).find(L"Detached draft blocked:")==0);
            editor_send(IDC_RULE_DRAFT_RESET);
            require(IsWindowEnabled(editor_copy_button) &&
                read_control(dialog,IDC_RULE_DRAFT_REPLACEMENT)==L"Manual Ω value" &&
                read_control(dialog,IDC_BATCH_PLAN_REVIEW)==correction_report);
            editor_send(IDC_METADATA_ACCEPT);
            require(state->review_decisions==editor_decisions_before);
            SetFocus(editor_input);
            SendMessageW(editor_input,WM_KEYDOWN,VK_ESCAPE,0);
            require(!state->rule_editor && !state->rule_report_visible &&
                !rule_view_style(editor_input) && GetWindowTextLengthW(editor_input)==0 &&
                ListView_GetSelectedCount(state->metadata_list)==1 &&
                state->review_decisions==editor_decisions_before);
            // Imported editor is independent of proposal selection and keeps
            // original JSON until an explicit, fresh Copy JSON action.
            native_copy_audit_text_to_clipboard(dialog,clipboard_valid_json);
            ListView_SetItemState(state->metadata_list,-1,0,LVIS_SELECTED|LVIS_FOCUSED);
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(kNativeClipboardRuleEditCommand,0),0);
            require(state->rule_editor && state->rule_editor->imported &&
                read_manual_clipboard_text(dialog)==correction_transfer_expected &&
                read_control(dialog,IDC_BATCH_PLAN_REVIEW)==clipboard_impact_report);
            SetWindowTextW(editor_input,L"Imported edit Ω");
            state->stale=true;
            editor_send(IDC_RULE_DRAFT_PREVIEW);
            require(!state->rule_editor && !state->rule_report_visible &&
                read_manual_clipboard_text(dialog)==correction_transfer_expected);
            state->stale=false;
            editor_send(IDC_RULE_DRAFT_COPY);
            require(read_manual_clipboard_text(dialog)==correction_transfer_expected &&
                state->review_decisions==editor_decisions_before &&
                state->preview_history.events().size()==editor_history_before &&
                state->captured_rules.json==correction_rules_before &&
                state->entries[0].staged==correction_staged_before &&
                state->analyses[0].proposals==correction_proposals_before);
            select_copy_proposals();
            const auto copy_expected=capture_normalization_review_receipt(*state);
            const auto copy_proposals_before=state->analyses[0].proposals;
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(kNativeReviewReceiptCommand,0),0);
            require(from_utf8(read_manual_clipboard_text(dialog))==copy_expected);
            require(copy_expected.find(L"Manual Ω value")!=std::wstring::npos &&
                    copy_expected.find(L"Reject / keep original")!=std::wstring::npos &&
                    copy_expected.find(L"qa.review-receipt.")!=std::wstring::npos);
            state->detail_grid.sort_descending=!state->detail_grid.sort_descending;
            update_metadata_table(*state); select_copy_proposals();
            const auto copy_sorted=capture_normalization_review_receipt(*state);
            BYTE copy_keys[256]{}; copy_keys[VK_CONTROL]=0x80;
            require(SetKeyboardState(copy_keys)!=FALSE);
            NMLVKEYDOWN copy_key{};
            copy_key.hdr={state->metadata_list,IDC_METADATA_LIST,LVN_KEYDOWN}; copy_key.wVKey='C';
            SendMessageW(dialog,WM_NOTIFY,IDC_METADATA_LIST,reinterpret_cast<LPARAM>(&copy_key));
            require(from_utf8(read_manual_clipboard_text(dialog))==copy_sorted);
            const auto copy_blocked=[&] {
                native_copy_audit_text_to_clipboard(dialog,L"Synthetic clipboard marker");
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(kNativeReviewReceiptCommand,0),0);
                require(read_manual_clipboard_text(dialog)=="Synthetic clipboard marker");
                require(read_control(dialog,IDC_BATCH_HINT).find(L"Review copy blocked")!=std::wstring::npos);
            };
            state->stale=true; copy_blocked(); state->stale=false;
            state->existing_tags_view=true; copy_blocked(); state->existing_tags_view=false;
            state->focused_track_index=state->entries.size(); copy_blocked(); state->focused_track_index=0;
            const auto copy_first_selected=ListView_GetNextItem(state->metadata_list,-1,LVNI_SELECTED);
            require(copy_first_selected>=0);
            const auto copy_old_index=state->metadata_view_order[static_cast<std::size_t>(copy_first_selected)];
            state->metadata_view_order[static_cast<std::size_t>(copy_first_selected)]=state->focused_metadata_rows.size();
            copy_blocked(); state->metadata_view_order[static_cast<std::size_t>(copy_first_selected)]=copy_old_index;
            ListView_SetItemState(state->metadata_list,-1,0,LVIS_SELECTED|LVIS_FOCUSED);
            copy_blocked();
            for(std::size_t copy_group_row=0;copy_group_row<state->metadata_view_group.size();++copy_group_row)
                if(state->metadata_view_group[copy_group_row]>=0) {
                    ListView_SetItemState(state->metadata_list,static_cast<int>(copy_group_row),LVIS_SELECTED,LVIS_SELECTED);
                    break;
                }
            copy_blocked(); select_copy_proposals();
            native_copy_audit_text_to_clipboard(dialog,L"Synthetic clipboard marker");
            copy_keys[VK_SHIFT]=0x80; require(SetKeyboardState(copy_keys)!=FALSE);
            SendMessageW(dialog,WM_NOTIFY,IDC_METADATA_LIST,reinterpret_cast<LPARAM>(&copy_key));
            require(read_manual_clipboard_text(dialog)=="Synthetic clipboard marker");
            const HMENU copy_probe_menu=create_normalization_review_copy_menu(true);
            require(copy_probe_menu && GetMenuItemCount(copy_probe_menu)==14 &&
                    GetMenuItemID(copy_probe_menu,0)==kNativeReviewReceiptCommand &&
                    GetMenuItemID(copy_probe_menu,1)==kNativeReviewSelectVisibleCommand);
            DestroyMenu(copy_probe_menu);
            const HMENU copy_disabled_menu=create_normalization_review_copy_menu(false);
            require(copy_disabled_menu && (GetMenuState(copy_disabled_menu,0,MF_BYPOSITION)&MF_GRAYED)!=0);
            require((GetMenuState(copy_disabled_menu,4,MF_BYPOSITION)&MF_GRAYED)!=0 &&
                    (GetMenuState(copy_disabled_menu,5,MF_BYPOSITION)&MF_GRAYED)!=0 &&
                    (GetMenuState(copy_disabled_menu,6,MF_BYPOSITION)&MF_GRAYED)!=0 &&
                    (GetMenuState(copy_disabled_menu,7,MF_BYPOSITION)&MF_GRAYED)!=0);
            DestroyMenu(copy_disabled_menu);
            wchar_t copy_tooltip[2048]{};
            NMLVGETINFOTIPW copy_help{};
            copy_help.hdr={state->metadata_list,IDC_METADATA_LIST,LVN_GETINFOTIPW};
            copy_help.iItem=ListView_GetNextItem(state->metadata_list,-1,LVNI_SELECTED);
            copy_help.pszText=copy_tooltip; copy_help.cchTextMax=2048;
            require(copy_help.iItem>=0);
            SendMessageW(dialog,WM_NOTIFY,IDC_METADATA_LIST,reinterpret_cast<LPARAM>(&copy_help));
            require(std::wstring(copy_tooltip).find(L"Ctrl+C")!=std::wstring::npos &&
                    std::wstring(copy_tooltip).find(L"never accepts")!=std::wstring::npos &&
                    std::wstring(copy_tooltip).find(L"Create rule from my correction")!=std::wstring::npos &&
                    std::wstring(copy_tooltip).find(L"Copy correction rule JSON")!=std::wstring::npos &&
                    std::wstring(copy_tooltip).find(L"per-source original/active/draft values")!=std::wstring::npos &&
                    std::wstring(copy_tooltip).find(L"Copy impact of clipboard rule draft")!=std::wstring::npos &&
                    std::wstring(copy_tooltip).find(L"Copy normalization rule inventory")!=std::wstring::npos);
            // Same original ListView -> Ctrl+A / context command. Validate
            // complete visible identities before changing any selection.
            const auto select_rows_read=[&] {
                std::vector<int> selected_rows;
                int selected_row=-1;
                while((selected_row=ListView_GetNextItem(state->metadata_list,selected_row,LVNI_SELECTED))>=0)
                    selected_rows.push_back(selected_row);
                return selected_rows;
            };
            const auto select_command=[&] {
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(kNativeReviewSelectVisibleCommand,0),0);
            };
            const auto select_key=[&] {
                NMLVKEYDOWN selection_key{};
                selection_key.hdr={state->metadata_list,IDC_METADATA_LIST,LVN_KEYDOWN}; selection_key.wVKey='A';
                SendMessageW(dialog,WM_NOTIFY,IDC_METADATA_LIST,reinterpret_cast<LPARAM>(&selection_key));
            };
            const auto all_visible_rows=capture_visible_normalization_review_rows(*state);
            require(all_visible_rows.size()==2);
            ListView_SetItemState(state->metadata_list,-1,0,LVIS_SELECTED|LVIS_FOCUSED);
            ListView_SetItemState(state->metadata_list,all_visible_rows.back(),LVIS_FOCUSED,LVIS_FOCUSED);
            copy_keys[VK_SHIFT]=0; require(SetKeyboardState(copy_keys)!=FALSE);
            select_key();
            require(select_rows_read()==all_visible_rows && GetFocus()==state->metadata_list &&
                    ListView_GetNextItem(state->metadata_list,-1,LVNI_FOCUSED)==all_visible_rows.back());
            for(const auto select_row:select_rows_read())
                require(state->metadata_view_group[static_cast<std::size_t>(select_row)]==-1);
            state->detail_grid.sort_descending=!state->detail_grid.sort_descending;
            update_metadata_table(*state); select_command();
            require(select_rows_read()==capture_visible_normalization_review_rows(*state));
            state->review_group_expanded[1]=false;
            update_metadata_table(*state); select_key();
            require(select_rows_read().size()==1 && select_rows_read()==capture_visible_normalization_review_rows(*state));
            const auto selected_review_index=state->metadata_view_order[static_cast<std::size_t>(select_rows_read()[0])];
            require(state->focused_metadata_rows[selected_review_index].safety==djmeta::SafetyClass::Review);
            state->review_group_expanded={false,false,false}; update_metadata_table(*state);
            require(ListView_GetItemCount(state->metadata_list)==2); // headers only
            ListView_SetItemState(state->metadata_list,0,LVIS_SELECTED,LVIS_SELECTED);
            select_command(); require(select_rows_read()==std::vector<int>({0}));
            require(read_control(dialog,IDC_BATCH_HINT).find(L"Review selection blocked:")==0);
            state->review_group_expanded={true,true,true}; update_metadata_table(*state);
            const auto fresh_select_rows=capture_visible_normalization_review_rows(*state);
            ListView_SetItemState(state->metadata_list,-1,0,LVIS_SELECTED|LVIS_FOCUSED);
            ListView_SetItemState(state->metadata_list,fresh_select_rows[0],LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);
            const auto selection_before=select_rows_read();
            const auto select_blocked=[&] {
                select_command(); require(select_rows_read()==selection_before);
                require(read_control(dialog,IDC_BATCH_HINT).find(L"Review selection blocked:")==0);
            };
            state->stale=true; select_blocked(); state->stale=false;
            state->existing_tags_view=true; select_blocked(); state->existing_tags_view=false;
            state->checking_snapshot=true; select_blocked(); state->checking_snapshot=false;
            state->focused_track_index=state->entries.size(); select_blocked(); state->focused_track_index=0;
            const auto select_last=static_cast<std::size_t>(fresh_select_rows.back());
            const auto select_mapping=state->metadata_view_order[select_last];
            state->metadata_view_order[select_last]=state->focused_metadata_rows.size();
            select_blocked(); state->metadata_view_order[select_last]=select_mapping;
            state->metadata_view_order[select_last]=state->metadata_view_order[static_cast<std::size_t>(fresh_select_rows.front())];
            select_blocked(); state->metadata_view_order[select_last]=select_mapping;
            for(const auto select_modifier:std::array<int,2>{VK_SHIFT,VK_MENU}) {
                copy_keys[select_modifier]=0x80; require(SetKeyboardState(copy_keys)!=FALSE);
                select_key(); require(select_rows_read()==selection_before);
                copy_keys[select_modifier]=0;
            }
            require(SetKeyboardState(copy_keys)!=FALSE);
            TabCtrl_SetCurSel(state->tabs,0); select_key(); require(select_rows_read()==selection_before);
            TabCtrl_SetCurSel(state->tabs,1);
            NMLVKEYDOWN foreign_select{};
            foreign_select.hdr={GetDlgItem(dialog,IDC_METADATA_MB_QUERY),IDC_METADATA_LIST,LVN_KEYDOWN};
            foreign_select.wVKey='A';
            SendMessageW(dialog,WM_NOTIFY,IDC_METADATA_LIST,reinterpret_cast<LPARAM>(&foreign_select));
            require(select_rows_read()==selection_before);
            const HMENU select_menu=create_normalization_review_copy_menu(false,true);
            require(select_menu && GetMenuItemCount(select_menu)==14 &&
                    GetMenuItemID(select_menu,1)==kNativeReviewSelectVisibleCommand &&
                    (GetMenuState(select_menu,0,MF_BYPOSITION)&MF_GRAYED)!=0 &&
                    (GetMenuState(select_menu,1,MF_BYPOSITION)&MF_GRAYED)==0);
            DestroyMenu(select_menu);
            select_command();
            require(select_rows_read()==capture_visible_normalization_review_rows(*state) &&
                    read_manual_clipboard_text(dialog)=="Synthetic clipboard marker");
            require(std::wstring(copy_tooltip).find(L"Ctrl+A")!=std::wstring::npos &&
                    std::wstring(copy_tooltip).find(L"Show pending proposals only")!=std::wstring::npos);
            // Original pending-only menu command, persisted display preference,
            // empty-view escape and actual native Review Undo. No approvals persist.
            const auto pending_command=[&] {
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(kNativeReviewPendingFilterCommand,0),0);
            };
            const auto pending_original_decisions=state->review_decisions[0];
            const auto pending_original_staged=state->entries[0].staged;
            pending_command();
            require(state->review_pending_only && load_review_pending_only() &&
                    state->focused_metadata_rows.empty() && ListView_GetItemCount(state->metadata_list)==0 &&
                    state->analyses[0].proposals==copy_proposals_before &&
                    state->entries[0].staged==pending_original_staged &&
                    state->review_decisions[0][0].manual_value=="Manual Ω value");
            require(read_control(dialog,IDC_BATCH_HINT).find(L"Pending only (display)")==0);
            const HMENU pending_empty_menu=create_normalization_review_copy_menu(false,false,true,true);
            require(pending_empty_menu && GetMenuItemCount(pending_empty_menu)==14 &&
                    GetMenuItemID(pending_empty_menu,2)==kNativeReviewPendingFilterCommand &&
                    (GetMenuState(pending_empty_menu,2,MF_BYPOSITION)&MF_CHECKED)!=0 &&
                    (GetMenuState(pending_empty_menu,2,MF_BYPOSITION)&MF_GRAYED)==0);
            DestroyMenu(pending_empty_menu);
            // Other settings saves cannot overwrite the independent filter key.
            store_detail_grid_layout(load_detail_grid_layout());
            require(load_review_pending_only());
            state->stale=true; pending_command();
            require(state->review_pending_only && load_review_pending_only()); state->stale=false;
            state->existing_tags_view=true; pending_command();
            require(state->review_pending_only); state->existing_tags_view=false;
            pending_command(); // Empty pending view must always be escapable.
            require(!state->review_pending_only && !load_review_pending_only() &&
                    state->focused_metadata_rows.size()==2);
            state->review_decisions[0][0]={djmeta::ReviewAction::Pending,{}};
            state->entries[0].staged=copy_original_doc;
            update_metadata_table(*state);
            pending_command();
            require(state->focused_metadata_rows.size()==1 &&
                    state->focused_metadata_rows[0].proposal_index==0);
            select_command();
            require(ListView_GetSelectedCount(state->metadata_list)==1);
            const auto pending_saved_action=state->review_decisions[0][1].action;
            state->review_decisions[0][1].action=static_cast<djmeta::ReviewAction>(99);
            bool pending_projection_rejected=false;
            try { update_metadata_table(*state); }
            catch(const std::invalid_argument&) { pending_projection_rejected=true; }
            require(pending_projection_rejected && state->focused_metadata_rows.size()==1 &&
                    state->focused_metadata_rows[0].proposal_index==0 &&
                    ListView_GetSelectedCount(state->metadata_list)==1);
            state->review_decisions[0][1].action=pending_saved_action;
            state->detail_grid.sort_descending=!state->detail_grid.sort_descending;
            update_metadata_table(*state);
            require(ListView_GetSelectedCount(state->metadata_list)==1 &&
                    state->focused_metadata_rows[0].proposal_index==0);
            PreviewUndoFrame pending_undo;
            pending_undo.kind=PreviewUndoFrame::Kind::Review;
            pending_undo.previous_entries.emplace(0,state->entries[0]);
            pending_undo.previous_decisions.emplace(0,state->review_decisions[0]);
            state->review_decisions[0][0].action=djmeta::ReviewAction::Accept;
            state->entries[0].staged=djmeta::project_explicit_review_decisions(
                copy_original_doc,state->analyses[0],state->review_decisions[0]).document;
            state->last_preview_undo=std::move(pending_undo);
            refresh_review_summaries(*state); update_metadata_table(*state);
            require(state->focused_metadata_rows.empty());
            EnableWindow(GetDlgItem(dialog,IDC_BATCH_UNDO),TRUE);
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_BATCH_UNDO,BN_CLICKED),0);
            require(!state->last_preview_undo && state->review_pending_only && load_review_pending_only() &&
                    state->review_decisions[0][0].action==djmeta::ReviewAction::Pending &&
                    state->focused_metadata_rows.size()==1 && state->focused_metadata_rows[0].proposal_index==0);
            pending_command();
            require(state->focused_metadata_rows.size()==2 && !load_review_pending_only());
            state->review_decisions[0]=pending_original_decisions;
            state->entries[0].staged=pending_original_staged;
            update_metadata_table(*state);
            // Original inventory HWND: sort/selection is bound to the SDK field
            // vector and never to proposal indices or flattened display values.
            const auto inventory_field_count=copy_original_doc.fields.size();
            require(inventory_field_count>=2 && inventory_field_count<=128);
            SendDlgItemMessageW(dialog,IDC_METADATA_FILTER,CB_SETCURSEL,3,0);
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_METADATA_FILTER,CBN_SELCHANGE),0);
            require(read_control(dialog,IDC_BATCH_GUIDE)==
                L"2. Original tags: inspect or copy; choose Music, Extended or All to review proposals.");
            require(state->existing_tags_view && state->existing_tag_document==copy_original_doc &&
                    state->existing_tag_view_order.size()==inventory_field_count &&
                    ListView_GetItemCount(state->metadata_list)==static_cast<int>(inventory_field_count));
            state->detail_grid.sort_column=0;
            update_metadata_table(*state);
            const auto inventory_order_before=state->existing_tag_view_order;
            const auto inventory_field=inventory_order_before[0];
            ListView_SetItemState(state->metadata_list,0,LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);
            const auto inventory_expected=capture_original_tag_receipt(*state);
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(kNativeOriginalTagCopyCommand,0),0);
            require(from_utf8(read_manual_clipboard_text(dialog))==inventory_expected &&
                    inventory_expected.find(L"Original field #"+std::to_wstring(inventory_field+1))!=std::wstring::npos &&
                    inventory_expected.find(L"Manual Ω")==std::wstring::npos);
            NMLISTVIEW inventory_sort{};
            inventory_sort.hdr={state->metadata_list,IDC_METADATA_LIST,LVN_COLUMNCLICK}; inventory_sort.iSubItem=0;
            SendMessageW(dialog,WM_NOTIFY,IDC_METADATA_LIST,reinterpret_cast<LPARAM>(&inventory_sort));
            require(state->existing_tag_view_order!=inventory_order_before);
            const auto inventory_selected=ListView_GetNextItem(state->metadata_list,-1,LVNI_SELECTED);
            require(inventory_selected>=0 && state->existing_tag_view_order[static_cast<std::size_t>(inventory_selected)]==inventory_field);
            require(metadata_cell_text(*state,static_cast<std::size_t>(inventory_selected),0)==
                    from_utf8(copy_original_doc.fields[inventory_field].name));
            copy_keys[VK_SHIFT]=0; require(SetKeyboardState(copy_keys)!=FALSE);
            copy_key.wVKey='C';
            SendMessageW(dialog,WM_NOTIFY,IDC_METADATA_LIST,reinterpret_cast<LPARAM>(&copy_key));
            require(from_utf8(read_manual_clipboard_text(dialog))==inventory_expected);
            wchar_t inventory_tip[2048]{};
            NMLVGETINFOTIPW inventory_help{};
            inventory_help.hdr={state->metadata_list,IDC_METADATA_LIST,LVN_GETINFOTIPW};
            inventory_help.iItem=inventory_selected; inventory_help.pszText=inventory_tip; inventory_help.cchTextMax=2048;
            SendMessageW(dialog,WM_NOTIFY,IDC_METADATA_LIST,reinterpret_cast<LPARAM>(&inventory_help));
            require(std::wstring(inventory_tip).find(L"Ctrl+C")!=std::wstring::npos &&
                    std::wstring(inventory_tip).find(from_utf8(copy_original_doc.fields[inventory_field].name))==0);
            copy_key.wVKey='A';
            SendMessageW(dialog,WM_NOTIFY,IDC_METADATA_LIST,reinterpret_cast<LPARAM>(&copy_key));
            require(ListView_GetSelectedCount(state->metadata_list)==static_cast<int>(inventory_field_count));
            const auto inventory_all=capture_original_tag_receipt(*state);
            copy_key.wVKey='C';
            SendMessageW(dialog,WM_NOTIFY,IDC_METADATA_LIST,reinterpret_cast<LPARAM>(&copy_key));
            require(from_utf8(read_manual_clipboard_text(dialog))==inventory_all &&
                    inventory_all.find(L"Original field #1")!=std::wstring::npos &&
                    inventory_all.find(L"Original field #2")!=std::wstring::npos);
            inventory_sort.iSubItem=1;
            SendMessageW(dialog,WM_NOTIFY,IDC_METADATA_LIST,reinterpret_cast<LPARAM>(&inventory_sort));
            require(ListView_GetSelectedCount(state->metadata_list)==static_cast<int>(inventory_field_count));
            // Original field-name EDIT -> exact original field ordinals ->
            // Ctrl+A/Copy. Filtering never flattens or changes the document.
            const auto field_query=GetDlgItem(dialog,IDC_METADATA_TAG_QUERY);
            const auto field_clear=GetDlgItem(dialog,IDC_METADATA_TAG_CLEAR);
            require(IsWindowVisible(field_query) && IsWindowVisible(field_clear) &&
                    !IsWindowVisible(state->metadata_scope));
            const auto first_field=from_utf8(copy_original_doc.fields[0].name);
            const auto second_field=from_utf8(copy_original_doc.fields[1].name);
            require(first_field!=second_field);
            SetWindowTextW(field_query,first_field.c_str());
            require(state->existing_tag_view_order==std::vector<std::size_t>{0} &&
                    ListView_GetSelectedCount(state->metadata_list)==1 &&
                    state->existing_tag_document==copy_original_doc);
            inventory_sort.iSubItem=1;
            SendMessageW(dialog,WM_NOTIFY,IDC_METADATA_LIST,reinterpret_cast<LPARAM>(&inventory_sort));
            require(state->existing_tag_view_order==std::vector<std::size_t>{0} &&
                    ListView_GetSelectedCount(state->metadata_list)==1);
            const auto first_filtered_receipt=capture_original_tag_receipt(*state);
            require(first_filtered_receipt.find(L"Original field #1")!=std::wstring::npos &&
                    first_filtered_receipt.find(L"Original field #2")==std::wstring::npos);
            // Equal cardinality with DIFFERENT IDs must not select the new row.
            SetWindowTextW(field_query,second_field.c_str());
            require(state->existing_tag_view_order==std::vector<std::size_t>{1} &&
                    ListView_GetSelectedCount(state->metadata_list)==0);
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(kNativeOriginalTagSelectCommand,0),0);
            require(ListView_GetSelectedCount(state->metadata_list)==1);
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(kNativeOriginalTagCopyCommand,0),0);
            const auto second_filtered_receipt=from_utf8(read_manual_clipboard_text(dialog));
            require(second_filtered_receipt.find(L"Original field #2")!=std::wstring::npos &&
                    second_filtered_receipt.find(L"Original field #1")==std::wstring::npos);
            const auto filtered_copy_blocked=[&] {
                native_copy_audit_text_to_clipboard(dialog,L"Filtered inventory marker");
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(kNativeOriginalTagCopyCommand,0),0);
                require(read_manual_clipboard_text(dialog)=="Filtered inventory marker");
            };
            const auto field_order=state->existing_tag_view_order;
            state->existing_tag_view_order={0}; filtered_copy_blocked(); // extra nonmatching ID
            state->existing_tag_view_order.clear();
            ListView_SetItemCountEx(state->metadata_list,0,LVSICF_NOSCROLL);
            filtered_copy_blocked(); // missing matching field is not a legitimate empty inventory
            state->existing_tag_view_order=field_order;
            ListView_SetItemCountEx(state->metadata_list,1,LVSICF_NOSCROLL);
            ListView_SetItemState(state->metadata_list,0,LVIS_SELECTED,LVIS_SELECTED);
            state->original_tag_query=to_utf8(first_field); filtered_copy_blocked();
            state->original_tag_query=to_utf8(second_field);
            const auto field_query_before=state->original_tag_query;
            const auto clear_field_command=[&](HWND origin) {
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_METADATA_TAG_CLEAR,BN_CLICKED),
                    reinterpret_cast<LPARAM>(origin));
            };
            clear_field_command(field_query); require(state->original_tag_query==field_query_before);
            state->stale=true; clear_field_command(field_clear);
            require(state->original_tag_query==field_query_before); state->stale=false;
            state->show_candidate=true; clear_field_command(field_clear);
            require(state->original_tag_query==field_query_before); state->show_candidate=false;
            ShowWindow(field_clear,SW_HIDE); clear_field_command(field_clear);
            require(state->original_tag_query==field_query_before); ShowWindow(field_clear,SW_SHOW);
            SetWindowTextW(field_query,L"__no_matching_original_field__");
            require(state->existing_tag_view_order.empty() &&
                    ListView_GetSelectedCount(state->metadata_list)==0 &&
                    state->existing_tag_document==copy_original_doc);
            clear_field_command(field_clear);
            require(state->original_tag_query.empty() && read_control(dialog,IDC_METADATA_TAG_QUERY).empty() &&
                    state->existing_tag_view_order.size()==inventory_field_count &&
                    ListView_GetSelectedCount(state->metadata_list)==0);
            // An ignored hidden EDIT notification cannot leave Clear stuck
            // when the model query is already empty but the text differs.
            ShowWindow(field_query,SW_HIDE);
            SetWindowTextW(field_query,L"Ignored hidden field query");
            require(state->original_tag_query.empty()); ShowWindow(field_query,SW_SHOW);
            clear_field_command(field_clear);
            require(read_control(dialog,IDC_METADATA_TAG_QUERY).empty() &&
                    state->original_tag_query.empty() && state->existing_tag_view_order.size()==inventory_field_count);
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(kNativeOriginalTagSelectCommand,0),0);
            require(ListView_GetSelectedCount(state->metadata_list)==static_cast<int>(inventory_field_count) &&
                    state->existing_tag_document==copy_original_doc &&
                    state->analyses[0].proposals==copy_proposals_before &&
                    state->review_decisions[0][0].manual_value=="Manual Ω value");
            const HMENU inventory_menu=create_original_tag_inventory_menu(true,true);
            require(inventory_menu && GetMenuItemCount(inventory_menu)==2 &&
                    GetMenuItemID(inventory_menu,0)==kNativeOriginalTagCopyCommand &&
                    GetMenuItemID(inventory_menu,1)==kNativeOriginalTagSelectCommand);
            DestroyMenu(inventory_menu);
            const HMENU inventory_disabled=create_original_tag_inventory_menu(false,false);
            require(inventory_disabled && (GetMenuState(inventory_disabled,0,MF_BYPOSITION)&MF_GRAYED)!=0 &&
                    (GetMenuState(inventory_disabled,1,MF_BYPOSITION)&MF_GRAYED)!=0);
            DestroyMenu(inventory_disabled);
            const auto inventory_blocked=[&] {
                native_copy_audit_text_to_clipboard(dialog,L"Synthetic original tag marker");
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(kNativeOriginalTagCopyCommand,0),0);
                require(read_manual_clipboard_text(dialog)=="Synthetic original tag marker");
                require(read_control(dialog,IDC_BATCH_HINT).find(L"Original tag action blocked:")==0);
            };
            state->stale=true; inventory_blocked(); state->stale=false;
            const auto inventory_saved_id=state->existing_tag_view_order[0];
            state->existing_tag_view_order[0]=copy_original_doc.fields.size();
            inventory_blocked(); state->existing_tag_view_order[0]=inventory_saved_id;
            state->existing_tag_view_order[0]=state->existing_tag_view_order[1];
            inventory_blocked(); state->existing_tag_view_order[0]=inventory_saved_id;
            const auto inventory_saved_label=state->existing_tag_rows[0].second;
            state->existing_tag_rows[0].second+=L"stale display";
            inventory_blocked(); state->existing_tag_rows[0].second=inventory_saved_label;
            state->existing_tag_source=state->entries.size(); inventory_blocked(); state->existing_tag_source=0;
            TabCtrl_SetCurSel(state->tabs,0); inventory_blocked(); TabCtrl_SetCurSel(state->tabs,1);
            ListView_SetItemState(state->metadata_list,-1,0,LVIS_SELECTED);
            inventory_blocked();
            copy_keys[VK_SHIFT]=0x80; require(SetKeyboardState(copy_keys)!=FALSE);
            SendMessageW(dialog,WM_NOTIFY,IDC_METADATA_LIST,reinterpret_cast<LPARAM>(&copy_key));
            require(read_manual_clipboard_text(dialog)=="Synthetic original tag marker");
            copy_keys[VK_SHIFT]=0; require(SetKeyboardState(copy_keys)!=FALSE);
            // Switching back cannot turn an inventory row selection into a
            // normalizer proposal choice at the same virtual row number.
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(kNativeOriginalTagSelectCommand,0),0);
            require(ListView_GetSelectedCount(state->metadata_list)==static_cast<int>(inventory_field_count));
            SendDlgItemMessageW(dialog,IDC_METADATA_FILTER,CB_SETCURSEL,2,0);
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_METADATA_FILTER,CBN_SELCHANGE),0);
            require(!state->existing_tags_view && ListView_GetSelectedCount(state->metadata_list)==0 &&
                    state->existing_tag_source==static_cast<std::size_t>(-1));
            require(state->analyses[0].proposals==copy_proposals_before &&
                    state->review_decisions[0][0].action==djmeta::ReviewAction::ManualValue &&
                    state->review_decisions[0][0].manual_value=="Manual Ω value" &&
                    metadata_from_file_info(state->entries[0].handle->get_info_ref()->info())==copy_original_doc);
            // The real Review EDIT dispatches literal filename discovery into
            // the original owner-data table; hidden sources never gain marks.
            const auto name_query=GetDlgItem(dialog,IDC_METADATA_NAME_QUERY);
            const auto name_clear=GetDlgItem(dialog,IDC_METADATA_NAME_CLEAR);
            require(IsWindowVisible(name_query) && IsWindowVisible(name_clear));
            const auto name_saved_discovery=state->track_discovery;
            const auto name_saved_query=state->track_name_query;
            state->track_discovery=djmeta::TrackDiscovery::All;
            clear_track_name_query(*state);
            update_master_table(*state);
            const auto name_all=state->track_view_order;
            require(!name_all.empty());
            const auto name_source=name_all.front();
            const auto name_text=state->cached_track_sort_labels.at(name_source);
            require(!name_text.empty());
            restore_native_view_selection(state->metadata_track_list,name_all,
                {name_source},name_source);
            const auto name_proposals=state->analyses[0].proposals;
            const auto name_version=state->online_context_version.current();
            SetWindowTextW(name_query,from_utf8(name_text).c_str());
            require(state->track_name_query==name_text &&
                    selected_native_view_ids(state->metadata_track_list,
                        state->track_view_order)==std::vector<std::size_t>{name_source});
            SetWindowTextW(name_query,L"__no_matching_synthetic_filename__");
            require(state->track_view_order.empty() &&
                    ListView_GetSelectedCount(state->metadata_track_list)==0 &&
                    !IsWindowEnabled(GetDlgItem(dialog,IDC_METADATA_GENERATE_CUE)));
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_METADATA_NAME_CLEAR,BN_CLICKED),
                reinterpret_cast<LPARAM>(name_clear));
            require(state->track_name_query.empty() && read_control(dialog,IDC_METADATA_NAME_QUERY).empty() &&
                    state->track_view_order==name_all &&
                    ListView_GetSelectedCount(state->metadata_track_list)==0);
            // Same row numbers cannot bypass native origin/page/stale guards.
            SetWindowTextW(name_query,L"__no_matching_synthetic_filename__");
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_METADATA_NAME_CLEAR,BN_CLICKED),
                reinterpret_cast<LPARAM>(name_query));
            require(!state->track_name_query.empty());
            state->stale=true;
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_METADATA_NAME_CLEAR,BN_CLICKED),
                reinterpret_cast<LPARAM>(name_clear));
            require(!state->track_name_query.empty()); state->stale=false;
            ShowWindow(name_clear,SW_HIDE);
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_METADATA_NAME_CLEAR,BN_CLICKED),
                reinterpret_cast<LPARAM>(name_clear));
            require(!state->track_name_query.empty()); ShowWindow(name_clear,SW_SHOW);
            state->show_candidate=true;
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_METADATA_NAME_CLEAR,BN_CLICKED),
                reinterpret_cast<LPARAM>(name_clear));
            require(!state->track_name_query.empty()); state->show_candidate=false;
            clear_track_name_query(*state);
            state->track_discovery=djmeta::TrackDiscovery::Unchanged;
            update_master_table(*state);
            const auto name_status_scope=state->track_view_order;
            SetWindowTextW(name_query,L"__no_matching_synthetic_filename__");
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_METADATA_NAME_CLEAR,BN_CLICKED),
                reinterpret_cast<LPARAM>(name_clear));
            require(state->track_discovery==djmeta::TrackDiscovery::Unchanged &&
                    state->track_view_order==name_status_scope);
            // Regression: hidden EDIT changes only presentation. The old
            // filename Clear returned early because its model was empty.
            // A real Clear must reconcile both, preserving the status queue.
            const auto clear_name_command=[&] {
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_METADATA_NAME_CLEAR,BN_CLICKED),
                    reinterpret_cast<LPARAM>(name_clear));
            };
            for(const auto& ignored_text:std::array<std::wstring,2>{
                    L"Ignored hidden filename query",std::wstring(1,static_cast<wchar_t>(0xd800))}) {
                ShowWindow(name_query,SW_HIDE);
                SetWindowTextW(name_query,ignored_text.c_str());
                require(state->track_name_query.empty() &&
                        read_control(dialog,IDC_METADATA_NAME_QUERY)==ignored_text);
                ShowWindow(name_query,SW_SHOW);
                clear_name_command(); // Clear does not parse transient UTF-16 text.
                require(state->track_name_query.empty() && read_control(dialog,IDC_METADATA_NAME_QUERY).empty() &&
                        state->track_discovery==djmeta::TrackDiscovery::Unchanged &&
                        state->track_view_order==name_status_scope);
            }
            // Empty Clear is a genuine no-op; it cannot reselect hidden IDs,
            // rebuild proposal selection or invalidate a provider generation.
            const auto clear_name_selection=selected_native_view_ids(
                state->metadata_track_list,state->track_view_order);
            const auto clear_proposal_selection=selected_native_view_ids(
                state->metadata_list,state->metadata_view_order);
            clear_name_command();
            require(selected_native_view_ids(state->metadata_track_list,state->track_view_order)==clear_name_selection &&
                    selected_native_view_ids(state->metadata_list,state->metadata_view_order)==clear_proposal_selection &&
                    state->online_context_version.matches(name_version));
            state->track_discovery=name_saved_discovery;
            state->track_name_query=name_saved_query;
            SetWindowTextW(name_query,from_utf8(name_saved_query).c_str());
            update_master_table(*state); update_metadata_table(*state);
            require(state->analyses[0].proposals==name_proposals &&
                    state->review_decisions[0][0].action==djmeta::ReviewAction::ManualValue &&
                    state->review_decisions[0][0].manual_value=="Manual Ω value" &&
                    state->online_context_version.matches(name_version) &&
                    metadata_from_file_info(state->entries[0].handle->get_info_ref()->info())==copy_original_doc);
            input_info_reader::ptr copy_readback;
            input_entry::g_open_for_info_read(copy_readback,nullptr,copy_url.c_str(),fb2k::noAbort);
            file_info_impl copy_readback_info;
            copy_readback->get_info(0,copy_readback_info,fb2k::noAbort);
            require(metadata_from_file_info(copy_readback_info)==copy_original_doc);
            copy_readback.release();
            std::ifstream copy_input(copy_path,std::ios::binary);
            const std::string copy_after{std::istreambuf_iterator<char>(copy_input),std::istreambuf_iterator<char>()};
            require(copy_after==copy_wave);
            // Actual modal confirmation: equal change COUNTS must not hide
            // exchanged decision identities or changed exact Manual bytes.
            require(state->analyses[0].proposals.size()==2);
            state->existing_tags_view=false;
            state->metadata_focus=djmeta::MetadataFocus::All;
            state->track_discovery=djmeta::TrackDiscovery::All;
            state->selected_track_index=0;
            // Actual selected-field Accept must fail in the shared review
            // projector before a NUL-suffixed value can enter any preview.
            {
                const auto saved_analysis=state->analyses[0];
                const auto saved_decisions=state->review_decisions;
                state->analyses[0].proposals[0].safety=djmeta::SafetyClass::Review;
                state->analyses[0].proposals[0].proposed_value=std::string("Visible\0hidden",14);
                state->review_decisions[0][0]={djmeta::ReviewAction::Pending,{}};
                update_master_table(*state); update_metadata_table(*state);
                SendDlgItemMessageW(dialog,IDC_METADATA_REVIEW_SCOPE,CB_SETCURSEL,0,0);
                ListView_SetItemState(state->metadata_list,-1,0,LVIS_SELECTED|LVIS_FOCUSED);
                bool selected=false;
                for(std::size_t visible=0;visible<state->metadata_view_order.size();++visible) {
                    if(state->metadata_view_group[visible]!=-1) continue;
                    const auto row=state->metadata_view_order[visible];
                    if(state->focused_metadata_rows[row].proposal_index!=0) continue;
                    ListView_SetItemState(state->metadata_list,static_cast<int>(visible),
                        LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);
                    selected=true; break;
                }
                require(selected);
                const auto before=state->review_decisions;
                const auto history=state->preview_history.events().size();
                const auto nul_review_context_version=state->online_context_version.current();
                bool blocked=false;
                try {apply_review_action(dialog,*state,djmeta::ReviewAction::Accept);}
                catch(const std::invalid_argument& error) {
                    blocked=std::string_view(error.what())==
                        "proposed metadata value contains malformed UTF-8 or embedded NUL";
                }
                require(blocked && state->review_decisions==before &&
                    state->preview_history.events().size()==history &&
                    state->online_context_version.matches(nul_review_context_version) &&
                    metadata_from_file_info(state->entries[0].handle->get_info_ref()->info())==copy_original_doc);
                state->analyses[0]=saved_analysis;
                state->review_decisions=saved_decisions;
                update_master_table(*state); update_metadata_table(*state);
            }
            SendDlgItemMessageW(dialog,IDC_METADATA_REVIEW_SCOPE,CB_SETCURSEL,3,0);
            const auto bulk_baseline=[&] {
                state->review_decisions[0]={{djmeta::ReviewAction::Pending,{}},
                                          {djmeta::ReviewAction::Accept,{}}};
                refresh_review_summaries(*state);
                update_master_table(*state); update_metadata_table(*state);
            };
            const auto modal_bulk_review=[&](int answer,const std::function<void()>& mutation) {
                modal_review(L"Confirm bulk metadata review",answer,mutation,[&] {
                    apply_review_action(dialog,*state,djmeta::ReviewAction::Accept);
                });
            };
            bulk_baseline();
            // Whole captured scope now uses the same exact preimage consent.
            const auto select_review_scope=[&](int scope) {
                SendDlgItemMessageW(dialog,IDC_METADATA_REVIEW_SCOPE,CB_SETCURSEL,scope,0);
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_METADATA_REVIEW_SCOPE,CBN_SELCHANGE),
                    reinterpret_cast<LPARAM>(GetDlgItem(dialog,IDC_METADATA_REVIEW_SCOPE)));
            };
            select_review_scope(2);
            const auto all_scope_before=state->review_decisions;
            const auto all_scope_history=state->preview_history.events().size();
            require(read_control(dialog,IDC_BATCH_HINT).find(
                L"Action: ALL captured tracks, including hidden.")!=std::wstring::npos);
            modal_bulk_review(IDNO,[] {});
            require(state->review_decisions==all_scope_before &&
                state->preview_history.events().size()==all_scope_history);
            bool all_scope_changed=false;
            try {modal_bulk_review(IDYES,[&] {select_review_scope(3);});}
            catch(const std::invalid_argument&) {all_scope_changed=true;}
            require(all_scope_changed && state->review_decisions==all_scope_before &&
                state->preview_history.events().size()==all_scope_history);
            select_review_scope(2);
            modal_bulk_review(IDYES,[] {});
            require(state->review_decisions[0][0].action==djmeta::ReviewAction::Accept &&
                state->review_decisions[0][1].action==djmeta::ReviewAction::Accept &&
                metadata_from_file_info(state->entries[0].handle->get_info_ref()->info())==copy_original_doc);
            bulk_baseline();
            // The original modal path must record successful field scopes,
            // not merely pass the portable History container test.
            state->review_pending_only=false;
            state->review_group_expanded={true,true,true};
            for(int field_scope:{4,5}) {
                for(const auto action:{djmeta::ReviewAction::Accept,djmeta::ReviewAction::Reject,
                        djmeta::ReviewAction::Pending,djmeta::ReviewAction::ManualValue}) {
                    update_metadata_table(*state);
                    ListView_SetItemState(state->metadata_list,-1,0,LVIS_SELECTED|LVIS_FOCUSED);
                    bool found=false;
                    for(std::size_t visible=0;visible<state->metadata_view_order.size();++visible) {
                        if(state->metadata_view_group[visible]!=-1) continue;
                        const auto row=state->metadata_view_order[visible];
                        if(state->focused_metadata_rows[row].proposal_index!=0) continue;
                        ListView_SetItemState(state->metadata_list,static_cast<int>(visible),
                            LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);
                        found=true; break;
                    }
                    require(found);
                    select_review_scope(field_scope);
                    if(action==djmeta::ReviewAction::ManualValue)
                        SetDlgItemTextW(dialog,IDC_METADATA_MANUAL_INPUT,L"Field scope QA");
                    const auto previous=state->preview_history.total_actions();
                    const auto invoke=[&] {apply_review_action(dialog,*state,action);};
                    modal_review(L"Confirm bulk metadata review",IDNO,[] {},invoke);
                    require(state->preview_history.total_actions()==previous);
                    modal_review(L"Confirm bulk metadata review",IDYES,[] {},invoke);
                    const auto& event=state->preview_history.events().back();
                    const auto expected_kind=action==djmeta::ReviewAction::Accept?PreviewHistoryKind::Accept:
                        action==djmeta::ReviewAction::Reject?PreviewHistoryKind::Reject:
                        action==djmeta::ReviewAction::Pending?PreviewHistoryKind::Reset:PreviewHistoryKind::Manual;
                    require(state->preview_history.total_actions()==previous+1 &&
                        event.kind==expected_kind && event.scope==static_cast<unsigned>(field_scope) &&
                        event.sources==1 && event.items==1 &&
                        state->review_decisions[0][0].action==action &&
                        metadata_from_file_info(state->entries[0].handle->get_info_ref()->info())==copy_original_doc);
                    if(action!=djmeta::ReviewAction::ManualValue) {
                        // True no-op returns before any confirmation.
                        invoke();
                        require(state->preview_history.total_actions()==previous+1);
                    }
                }
                bulk_baseline();
            }
            select_review_scope(3);
            // The real Next issue button must expose exactly one pending
            // proposal and never create a marked master batch scope.
            update_table(*state);
            const auto guided_cursor=state->next_issue_cursor;
            const auto guided_history_count=state->preview_history.events().size();
            const auto guided_decisions=state->review_decisions;
            state->next_issue_cursor=0;
            const auto guided=current_workflow_issue(*state);
            require(guided.source_index==0 && guided.proposal_index==0 &&
                (guided.kind==djmeta::WorkflowNextIssueKind::PendingReview ||
                 guided.kind==djmeta::WorkflowNextIssueKind::PendingConfident ||
                 guided.kind==djmeta::WorkflowNextIssueKind::PendingSafe));
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_BATCH_NEXT_ISSUE,BN_CLICKED),
                reinterpret_cast<LPARAM>(GetDlgItem(dialog,IDC_BATCH_NEXT_ISSUE)));
            const int guided_row=ListView_GetNextItem(state->metadata_list,-1,LVNI_SELECTED);
            require(!state->stale && TabCtrl_GetCurSel(state->tabs)==1 &&
                state->selected_track_index==0 && guided_row>=0 &&
                SendDlgItemMessageW(dialog,IDC_METADATA_REVIEW_SCOPE,CB_GETCURSEL,0,0)==0 &&
                read_control(dialog,IDC_BATCH_HINT).find(L"Scope: selected changes.")!=std::wstring::npos &&
                ListView_GetSelectedCount(state->metadata_track_list)==0 &&
                ListView_GetSelectedCount(state->metadata_list)==1 &&
                state->focused_metadata_rows.at(state->metadata_view_order.at(
                    static_cast<std::size_t>(guided_row))).proposal_index==0 &&
                state->next_issue_cursor==(guided.source_index+1)%state->entries.size() &&
                state->review_decisions==guided_decisions &&
                state->preview_history.events().size()==guided_history_count);
            const auto guided_marks=selected_native_view_ids(state->metadata_list,state->metadata_view_order);
            state->refreshing=true;
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_BATCH_NEXT_ISSUE,BN_CLICKED),
                reinterpret_cast<LPARAM>(GetDlgItem(dialog,IDC_BATCH_NEXT_ISSUE)));
            state->refreshing=false;
            require(state->next_issue_cursor==(guided.source_index+1)%state->entries.size() &&
                selected_native_view_ids(state->metadata_list,state->metadata_view_order)==guided_marks &&
                state->review_decisions==guided_decisions && !state->stale);
            state->next_issue_cursor=guided_cursor;
            SendDlgItemMessageW(dialog,IDC_METADATA_REVIEW_SCOPE,CB_SETCURSEL,3,0);
            modal_bulk_review(IDNO,[] {});
            require(state->review_decisions[0][0].action==djmeta::ReviewAction::Pending &&
                    state->review_decisions[0][1].action==djmeta::ReviewAction::Accept);
            bool bulk_race_blocked=false;
            try {modal_bulk_review(IDYES,[&] {
                state->review_decisions[0][0].action=djmeta::ReviewAction::Accept;
                state->review_decisions[0][1].action=djmeta::ReviewAction::Reject;
            });} catch(const std::invalid_argument&) {bulk_race_blocked=true;}
            require(bulk_race_blocked && state->review_decisions[0][0].action==djmeta::ReviewAction::Accept &&
                    state->review_decisions[0][1].action==djmeta::ReviewAction::Reject);
            bulk_baseline();
            state->review_decisions[0][0]={djmeta::ReviewAction::ManualValue,"Old exact Manual"};
            bulk_race_blocked=false;
            try {modal_bulk_review(IDYES,[&] {
                state->review_decisions[0][0].manual_value="New exact Manual";
            });} catch(const std::invalid_argument&) {bulk_race_blocked=true;}
            require(bulk_race_blocked && state->review_decisions[0][0].action==djmeta::ReviewAction::ManualValue &&
                    state->review_decisions[0][0].manual_value=="New exact Manual");
            bulk_baseline();
            const auto before_rebuild_decisions=state->review_decisions;
            const auto before_rebuild_history=state->preview_history.events().size();
            bulk_race_blocked=false;
            try {modal_bulk_review(IDYES,[&] {update_table(*state);});}
            catch(const std::invalid_argument&) {bulk_race_blocked=true;}
            require(bulk_race_blocked && state->review_decisions==before_rebuild_decisions &&
                    state->preview_history.events().size()==before_rebuild_history);
            modal_bulk_review(IDYES,[] {});
            require(state->review_decisions[0][0].action==djmeta::ReviewAction::Accept &&
                    state->review_decisions[0][1].action==djmeta::ReviewAction::Accept &&
                    metadata_from_file_info(state->entries[0].handle->get_info_ref()->info())==copy_original_doc);
            // Both actual reviewed fields now have identical ACCEPT values.
            // Their original proposal ordinals must still be nontransferable.
            const auto native_exact_scope=djmeta::capture_review_decision_preimage(
                {{0,0}},state->review_decisions);
            require(djmeta::review_decision_preimage_matches(native_exact_scope,{{0,0}},state->review_decisions) &&
                    !djmeta::review_decision_preimage_matches(native_exact_scope,{{0,1}},state->review_decisions));
            // Two different physical fixtures qualify the actual multi-source
            // route modal. Reentrant Manual uses the production review path,
            // not a detached mutation of a displayed label or proposal count.
            require(!restore_review_copy.entries.empty());
            state->entries.push_back(restore_review_copy.entries[0]);
            state->analyses.push_back(restore_review_copy.analyses[0]);
            state->review_decisions.push_back(restore_review_copy.decisions[0]);
            require(state->entries[0].handle!=state->entries[1].handle);
            state->metadata_rows=djmeta::describe_metadata_diffs(state->analyses);
            state->metadata_row_index=djmeta::index_track_diffs(state->metadata_rows,state->entries.size());
            state->source_labels.clear(); state->cached_track_sort_labels.clear(); state->cached_track_names.clear();
            state->cached_name_order_ascending.clear(); state->cached_name_order_descending.clear();
            for(const auto& entry:state->entries) {
                state->source_labels.push_back(entry.input.source_path);
                const auto name=readable_track_name(entry.input.source_path);
                state->cached_track_sort_labels.push_back(name); state->cached_track_names.push_back(from_utf8(name));
            }
            state->location_queue=djmeta::BatchLocationQueue::All;
            SendDlgItemMessageW(dialog,IDC_BATCH_LOCATION_FILTER,CB_SETCURSEL,0,0);
            refresh_review_summaries(*state); update_table(*state); update_master_table(*state);
            require(state->view_order.size()==2);
            const auto set_route_manual=[&](const wchar_t* value) {
                state->review_pending_only=false;
                state->review_group_expanded={true,true,true};
                state->selected_track_index=0;
                state->focused_track_index=static_cast<std::size_t>(-1);
                update_metadata_table(*state);
                ListView_SetItemState(state->metadata_list,-1,0,LVIS_SELECTED|LVIS_FOCUSED);
                bool found=false;
                for(std::size_t visible=0;visible<state->metadata_view_order.size();++visible) {
                    const auto row=state->metadata_view_order[visible];
                    if(state->metadata_view_group[visible]!=-1 ||
                       state->focused_metadata_rows[row].proposal_index!=0) continue;
                    ListView_SetItemState(state->metadata_list,static_cast<int>(visible),
                        LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED); found=true; break;
                }
                require(found);
                SendDlgItemMessageW(dialog,IDC_METADATA_REVIEW_SCOPE,CB_SETCURSEL,0,0);
                SetDlgItemTextW(dialog,IDC_METADATA_MANUAL_INPUT,value);
                apply_review_action(dialog,*state,djmeta::ReviewAction::ManualValue);
            };
            set_route_manual(L"Route old Manual");
            for(auto& entry:state->entries) entry.file_action_explicitly_staged=false;
            TabCtrl_SetCurSel(state->tabs,2); show_preview_page(dialog,*state,false,false);
            const auto route_modal=[&](int answer,const std::function<void()>& mutation) {
                modal_review(L"Confirm route preview scope",answer,mutation,[&] {
                    apply_to_rows(dialog,*state,NativeRoutePreviewScope::Visible);
                });
            };
            route_modal(IDNO,[] {});
            require(!state->entries[0].file_action_explicitly_staged && !state->entries[1].file_action_explicitly_staged);
            bool route_race_blocked=false;
            try {route_modal(IDYES,[&] {set_route_manual(L"Route new Manual");});}
            catch(const std::runtime_error& error) {
                if(std::string_view(error.what()).find("Metadata review changed during route confirmation.")!=0) throw;
                route_race_blocked=true;
            }
            require(route_race_blocked && state->review_decisions[0][0].manual_value=="Route new Manual" &&
                    !state->entries[0].file_action_explicitly_staged && !state->entries[1].file_action_explicitly_staged &&
                    state->last_preview_undo && state->last_preview_undo->kind==PreviewUndoFrame::Kind::Review);
            const auto route_new_staged=state->entries[0].staged;
            {
                // Simulate retirement of this exact workspace epoch while
                // the real refresh modal pumps. No actual HWND is destroyed.
                const auto epoch=g_workspace_generation;
                struct RestoreRefreshEpoch {
                    decltype(g_workspace_generation) before;
                    ~RestoreRefreshEpoch() {g_workspace_generation=before;}
                } restore_epoch{epoch};
                const auto context=state->online_context_version.current();
                const auto events=state->preview_history.events().size();
                const auto decisions=state->review_decisions;
                modal_review(L"Refresh preview only",IDYES,[&] {++g_workspace_generation;},
                    [&] {refresh_workspace_snapshot(*state);});
                g_workspace_generation=epoch;
                require(state->online_context_version.matches(context) && !state->refreshing &&
                        state->entries[0].staged==route_new_staged && state->review_decisions.size()==decisions.size() &&
                        state->review_decisions[0][0].manual_value==decisions[0][0].manual_value &&
                        state->preview_history.events().size()==events && state->last_preview_undo &&
                        state->last_preview_undo->kind==PreviewUndoFrame::Kind::Review);
            }
            // The real nested single-source route must survive an older
            // multi-source confirmation. Restoring the picker does not undo
            // a source's newer Copy intent or newer literal filename.
            const auto nested_route=[&](bool change_name) {
                ListView_SetItemState(state->list,-1,0,LVIS_SELECTED|LVIS_FOCUSED);
                const auto visible=std::find(state->view_order.begin(),state->view_order.end(),std::size_t{0});
                require(visible!=state->view_order.end());
                ListView_SetItemState(state->list,static_cast<int>(visible-state->view_order.begin()),
                    LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);
                const auto picker=SendDlgItemMessageW(dialog,IDC_BATCH_FILE_ACTION,CB_GETCURSEL,0,0);
                const auto pattern=read_control(dialog,IDC_BATCH_PATTERN);
                if(change_name) SetDlgItemTextW(dialog,IDC_BATCH_PATTERN,L"Newer nested filename");
                else SendDlgItemMessageW(dialog,IDC_BATCH_FILE_ACTION,CB_SETCURSEL,1,0);
                apply_to_rows(dialog,*state,NativeRoutePreviewScope::Selected);
                SendDlgItemMessageW(dialog,IDC_BATCH_FILE_ACTION,CB_SETCURSEL,picker,0);
                SetDlgItemTextW(dialog,IDC_BATCH_PATTERN,pattern.c_str());
            };
            for(const bool change_name:{false,true}) {
                const auto events_before=state->preview_history.events().size();
                route_race_blocked=false;
                try {route_modal(IDYES,[&] {nested_route(change_name);});}
                catch(const std::runtime_error& error) {
                    if(std::string_view(error.what()).find("File routing changed during route confirmation.")!=0) throw;
                    route_race_blocked=true;
                }
                require(route_race_blocked && state->entries[0].file_action_explicitly_staged &&
                        !state->entries[1].file_action_explicitly_staged &&
                        state->entries[0].staged==route_new_staged &&
                        state->entries[0].file_action==(change_name?djmeta::FileAction::Move:djmeta::FileAction::Copy) &&
                        (!change_name || state->entries[0].input.raw_relative_path=="Newer nested filename") &&
                        state->last_preview_undo && state->last_preview_undo->kind==PreviewUndoFrame::Kind::Route &&
                        state->last_preview_undo->previous_entries.size()==1 &&
                        state->last_preview_undo->previous_entries.contains(0) &&
                        state->preview_history.events().size()==events_before+1);
                undo_last_preview_action(dialog,*state);
                require(!state->entries[0].file_action_explicitly_staged &&
                        !state->entries[1].file_action_explicitly_staged && state->entries[0].staged==route_new_staged);
            }
            // A same-filter native rebuild supersedes the older modal even
            // when the picker, scope and exact route preimages compare equal.
            const auto before_route_rebuild=state->preview_history.events().size();
            route_race_blocked=false;
            try {route_modal(IDYES,[&] {
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_BATCH_LOCATION_FILTER,CBN_SELCHANGE),
                    reinterpret_cast<LPARAM>(GetDlgItem(dialog,IDC_BATCH_LOCATION_FILTER)));
            });} catch(const std::runtime_error& error) {
                route_race_blocked=std::string_view(error.what())=="File routing changed during route confirmation. Retry.";
            }
            require(route_race_blocked && !state->entries[0].file_action_explicitly_staged &&
                    !state->entries[1].file_action_explicitly_staged &&
                    state->entries[0].staged==route_new_staged &&
                    state->preview_history.events().size()==before_route_rebuild);
            // An unrelated online generation cannot block a local-only route.
            route_modal(IDYES,[&] {state->online_context_version.invalidate();});
            require(state->entries[0].staged==route_new_staged &&
                    state->review_decisions[0][0].manual_value=="Route new Manual" &&
                    state->entries[0].file_action_explicitly_staged && state->entries[1].file_action_explicitly_staged);
            const auto route_events=state->preview_history.events().size();
            apply_to_rows(dialog,*state,NativeRoutePreviewScope::Visible); // exact no-op: no modal/hook
            require(state->preview_history.events().size()==route_events && state->entries[0].staged==route_new_staged);
            // Exercise the real read-only batch audit against the actual WAV
            // and its reviewed local title-formatting output. Clipboard is
            // deliberately synthetic; a refused audit must not replace it.
            // Exercise the same pinned SDK helpers used in the real Plan
            // Review. Illegal punctuation may differ by SDK policy, but
            // unsafe parents, drive-relative inputs and malformed leaf
            // names must never become qualified paths or trigger I/O.
            const auto sdk_plain=sdk_filename_variant_review("Album/Reviewed.wav");
            require(sdk_plain.find(L"SDK classic: Reviewed.wav")!=std::wstring::npos &&
                    sdk_plain.find(L"SDK modern: Reviewed.wav")!=std::wstring::npos &&
                    sdk_plain.find(L"Replacement results agree.")!=std::wstring::npos);
            const auto sdk_punct=sdk_filename_variant_review("Album/Artist: Mix?.wav");
            require(sdk_punct.find(L"SDK classic: Artist- Mix.wav")!=std::wstring::npos &&
                    sdk_punct.find(L"Replacement results differ.")!=std::wstring::npos);
            const auto sdk_no_extension=sdk_filename_variant_review("Reviewed");
            require(sdk_no_extension.find(L"SDK classic: Reviewed\n")!=std::wstring::npos);
            for(const auto* unsafe:{"../Reviewed.wav","C:relative.wav","C:/Reviewed.wav",
                    "/Reviewed.wav","Album//Reviewed.wav","Album/CON.mp3","Album/",
                    "Album/Trailing. ","Album/Bad\nname.wav"})
                require(sdk_filename_variant_review(unsafe).starts_with(L"Unavailable:"));
            require(sdk_filename_variant_review(std::string(513,'a')).starts_with(L"Unavailable:"));
            require(sdk_filename_variant_review(std::string("Bad\xFF",4)).starts_with(L"Unavailable:"));
            // The route-race fixture above deliberately retains the original
            // profile (which may yield an unsafe or empty raw directory).
            // Do not assume that fixture renders a valid SDK filename.
            // Drive the real route preview twice with exact synthetic
            // expressions, then exercise the original Audit command.
            const auto stage_sdk_route=[&](const wchar_t* pattern,
                                          const std::string& expected) {
                SendDlgItemMessageW(dialog,IDC_BATCH_FILE_ACTION,CB_SETCURSEL,0,0);
                SetDlgItemTextW(dialog,IDC_BATCH_PATTERN,pattern);
                route_modal(IDYES,[] {});
                require(state->entries.size()==2);
                for(const auto& row:state->entries)
                    require(row.file_action_explicitly_staged &&
                        row.file_action==djmeta::FileAction::Move &&
                        row.input.raw_relative_path==expected &&
                        !row.input.filesystem_target_checked &&
                        !row.input.cue_dependencies_checked);
            };
            const auto sdk_audit_command=[&] {
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_BATCH_AUDIT,BN_CLICKED),
                    reinterpret_cast<LPARAM>(GetDlgItem(dialog,IDC_BATCH_AUDIT)));
            };
            SetDlgItemTextW(dialog,IDC_BATCH_DESTINATION,copy_directory.c_str());
            stage_sdk_route(L"Album//Reviewed.wav","Album//Reviewed.wav");
            const auto unsafe_history=state->preview_history.events().size();
            const auto unsafe_marks=selected_native_view_ids(state->list,state->view_order);
            sdk_audit_command();
            require(state->plan_review_visible);
            const auto unsafe_sdk_report=read_control(dialog,IDC_BATCH_PLAN_REVIEW);
            require(unsafe_sdk_report.find(L"SDK filename comparison - ADVISORY ONLY")!=std::wstring::npos);
            require(unsafe_sdk_report.find(L"Unavailable: unsafe or oversized raw name.")!=std::wstring::npos);
            require(unsafe_sdk_report.find(L"SDK classic:")==std::wstring::npos &&
                    unsafe_sdk_report.find(L"SDK modern:")==std::wstring::npos);
            require(unsafe_sdk_report.find(L"distinct literal candidates: 0")!=std::wstring::npos &&
                    unsafe_sdk_report.find(L"NOT OBSERVED: unqualified source, route or length.")!=std::wstring::npos);
            sdk_audit_command();
            require(!state->plan_review_visible &&
                selected_native_view_ids(state->list,state->view_order)==unsafe_marks &&
                state->preview_history.events().size()==unsafe_history);
            // Both rows intentionally share a literal route in this
            // disposable fixture. Collision findings stay advisory-blocked;
            // filename comparison must not make them executable.
            stage_sdk_route(L"Album/Reviewed.wav","Album/Reviewed.wav");
            require(state->table.raw_collision_items==2);
            // Full-batch lexical collision detection uses the real pinned SDK
            // policies, including staged rows beyond the eight host samples.
            auto lexical_batch=capture_sdk_target_sample(*state);
            require(lexical_batch.rows.size()==2);
            const auto lexical_seed=lexical_batch.rows.front();
            lexical_batch.rows.clear();
            for(std::size_t i=0;i<11;++i) {
                auto row=lexical_seed;
                row.index=i;
                row.raw="Album/Distinct "+std::to_string(i)+".wav";
                if(i==0) row.raw="Album/Artist: Mix.wav";
                if(i==8) row.raw="album\\artist- mix.WAV";
                if(i==9) {
                    row.raw="Album/Artist- Mix.wav";
                    row.root=to_utf8((copy_directory/L"Other SDK root").native());
                }
                if(i==10) row.raw="../Unsafe.wav";
                lexical_batch.rows.push_back(std::move(row));
            }
            lexical_batch.active=lexical_batch.rows.size();
            const auto lexical=inspect_sdk_batch_lexical_collisions(lexical_batch);
            require(lexical[0].candidates==10 && lexical[1].candidates==10);
            require(lexical[0].collision_rows==2 && lexical[0].collision_groups==1 &&
                    lexical[0].examples.size()==1 &&
                    lexical[0].examples.front().first==0 &&
                    lexical[0].examples.front().second==8);
            require(lexical[1].collision_rows==0 && lexical[1].collision_groups==0);
            const auto lexical_text=sdk_batch_lexical_collision_review(lexical_batch);
            require(lexical_text.find(L"10/11 lexical candidates; 1 unqualified; 2 collision rows in 1 groups.")
                        !=std::wstring::npos &&
                    lexical_text.find(L"Source rows #1 and #9")!=std::wstring::npos);
            // A non-collision under one policy must not mask a collision under
            // the other; distinct roots and unsafe paths remain separate.
            const auto sdk_album=copy_directory/L"Album";
            const auto sdk_destination=sdk_album/L"Reviewed.wav";
            const auto sdk_report_check=[&](const char* scenario,std::wstring_view marker,bool collision) {
                const auto history=state->preview_history.events().size();
                const auto marks=selected_native_view_ids(state->list,state->view_order);
                sdk_audit_command();
                require(state->plan_review_visible);
                const auto observed=read_control(dialog,IDC_BATCH_PLAN_REVIEW);
                // Keep every original assertion; a failure title now names the
                // exact scenario and fixed evidence markers, never a path or report.
                const auto has=[&](std::wstring_view value) {
                    return observed.find(value)!=std::wstring::npos;
                };
                const auto check=[&](bool ok,const char* criterion) {
                    if(!ok) {
                        std::string detail="SDK report ";
                        detail+=scenario; detail+=": "; detail+=criterion;
                        const auto flag=[&](const char* name,std::wstring_view value) {
                            if(has(value)) { detail+=" "; detail+=name; }
                        };
                        flag("missing",L"MISSING LITERAL TARGET");
                        flag("existing",L"EXISTING LITERAL FILE;");
                        flag("alias",L"BLOCKED: SOURCE ALIAS");
                        flag("root-refused",L"BLOCKED: root/parent chain unqualified.");
                        flag("root-recheck",L"BLOCKED: root/parent chain changed or unqualified.");
                        flag("file-refused",L"BLOCKED: target file unqualified.");
                        flag("unqualified",L"SDK_EVIDENCE_UNQUALIFIED");
                        flag("parent-changed",L"SDK_EVIDENCE_PARENT_CHANGED");
                        flag("file-changed",L"SDK_EVIDENCE_FILE_CHANGED");
                        flag("both-changed",L"SDK_EVIDENCE_PARENT_AND_FILE_CHANGED");
                        flag("collision",L"BLOCKED: sampled target collision");
                        throw std::runtime_error(detail);
                    }
                    require(ok);
                };
                check(has(L"SDK literal destination observations - NOT FINAL FILEOPS"),"literal heading");
                check(has(L"SDK full staged-batch lexical collision review - ADVISORY ONLY"),"lexical heading");
                check(has(L"2/2 lexical candidates; 0 unqualified; 2 collision rows in 1 groups."),"lexical counts");
                check(has(marker),"expected target outcome");
                check(has(L"BLOCKED: sampled target collision")==collision,"physical collision");
                sdk_audit_command();
                require(!state->plan_review_visible &&
                    selected_native_view_ids(state->list,state->view_order)==marks &&
                    state->preview_history.events().size()==history);
                for(const auto& row:state->entries)
                    require(!row.input.filesystem_target_checked && !row.input.cue_dependencies_checked);
            };
            // Identical classic/modern paths and two rows share ONE pair
            // of native observations. Missing nested directory is not created.
            sdk_report_check("missing",L"MISSING LITERAL TARGET",true);
            require(!std::filesystem::exists(sdk_album));
            require(std::filesystem::create_directory(sdk_album));
            const std::string sdk_existing_marker="Synthetic SDK target; preserve bytes";
            {std::ofstream out(sdk_destination,std::ios::binary);
             out.write(sdk_existing_marker.data(),static_cast<std::streamsize>(sdk_existing_marker.size()));
             require(out.good());}
            const auto sdk_target_time=std::filesystem::last_write_time(sdk_destination);
            // Both native consumers now share this actual parent-first probe
            // and conservative alias predicate. Distinct existing targets
            // are not aliases, while an existing file outside the selected
            // root must not produce any file-observation evidence at all.
            const auto sdk_root=to_utf8(copy_directory.native());
            const auto sdk_path=to_utf8(sdk_destination.native());
            const auto sdk_source=observe_literal_destination_readonly(copy_raw_path,sdk_root);
            const auto sdk_existing=observe_literal_destination_readonly(sdk_path,sdk_root);
            // Exercise the fixed diagnostic classifications on detached copies
            // of a real qualified observation. No filesystem mutation needed.
            {
                LiteralDestinationEvidence stable{sdk_existing,sdk_existing};
                require(stable.stable() && sdk_literal_instability_reason(stable)==L"SDK_EVIDENCE_STABLE");
                auto parent_changed=stable;
                parent_changed.after.parents.destination_root_guard+="changed";
                require(!parent_changed.stable() &&
                    sdk_literal_instability_reason(parent_changed)==L"SDK_EVIDENCE_PARENT_CHANGED");
                auto file_changed=stable;
                file_changed.after.file.source_guard+="changed";
                require(!file_changed.stable() &&
                    sdk_literal_instability_reason(file_changed)==L"SDK_EVIDENCE_FILE_CHANGED");
                parent_changed.after.file.source_guard+="changed";
                require(!parent_changed.stable() &&
                    sdk_literal_instability_reason(parent_changed)==L"SDK_EVIDENCE_PARENT_AND_FILE_CHANGED");
                auto unqualified=stable;
                unqualified.after.file.state=HostFileState::Unqualified;
                require(!unqualified.stable() &&
                    sdk_literal_instability_reason(unqualified)==L"SDK_EVIDENCE_UNQUALIFIED");
            }
            require(sdk_source.qualified() && sdk_existing.qualified() &&
                    !literal_destinations_may_alias(sdk_source,sdk_existing));
            const auto sdk_wrong_root=to_utf8((copy_directory/L"Absent SDK root").native());
            const auto sdk_refused=observe_literal_destination_readonly(sdk_path,sdk_wrong_root);
            require(!sdk_refused.qualified() && !sdk_refused.parents.qualified &&
                    sdk_refused.file.state==HostFileState::Unqualified &&
                    sdk_refused.file.canonical_path.empty() &&
                    sdk_refused.file.host_physical_key.empty() &&
                    sdk_refused.file.source_guard.empty() &&
                    !literal_destinations_may_alias(sdk_existing,sdk_refused));
            // Lexically unrelated roots must be rejected before *any*
            // native directory observation. Existing good chains preserve
            // the prior leaf-parent-first witness order.
            require(sdk_refused.parents.rejection=="RAW_SELECTED_ROOT_NOT_ANCESTOR_OF_TARGET" &&
                    sdk_refused.parents.ancestors.empty());
            require(!sdk_existing.parents.ancestors.empty() &&
                    CompareStringOrdinal(sdk_existing.parents.ancestors.front().native_path.c_str(),-1,
                        sdk_album.c_str(),-1,TRUE)==CSTR_EQUAL);
            // Real regular file occupying an intermediate parent: stop at
            // that ancestor, never inspect the nested descendant.
            const auto below_file=to_utf8((sdk_destination/L"nested"/L"test.wav").native());
            const auto blocked_parent=observe_literal_destination_readonly(below_file,sdk_root);
            require(!blocked_parent.qualified() &&
                    blocked_parent.parents.rejection=="RAW_PARENT_NOT_DIRECTORY_OR_REPARSE" &&
                    blocked_parent.file.canonical_path.empty() &&
                    std::none_of(blocked_parent.parents.ancestors.begin(),
                        blocked_parent.parents.ancestors.end(),[](const auto& a){return !a.existing;}));
            // Missing selected root stops descent even if its proposed
            // nested folders would individually have been missing.
            const auto below_missing=to_utf8((copy_directory/L"Absent SDK root"/L"nested"/L"test.wav").native());
            const auto sdk_missing_root_observation=observe_literal_destination_readonly(below_missing,sdk_wrong_root);
            require(!sdk_missing_root_observation.qualified() &&
                    sdk_missing_root_observation.parents.rejection=="RAW_SELECTED_DESTINATION_ROOT_MISSING" &&
                    sdk_missing_root_observation.file.canonical_path.empty() &&
                    std::none_of(sdk_missing_root_observation.parents.ancestors.begin(),
                        sdk_missing_root_observation.parents.ancestors.end(),[](const auto& a){return !a.existing;}));
            // The common production pass must retain the refusal rather than
            // reopening the rejected root during its second phase.
            LiteralDestinationPass sdk_pass;
            require(sdk_pass.observe(sdk_path,sdk_root).qualified());
            require(!sdk_pass.observe(sdk_path,sdk_wrong_root).qualified());
            require(sdk_pass.finish() && sdk_pass.distinct_count()==2 &&
                    sdk_pass.rechecked_count()==1);
            const auto& refused_evidence=sdk_pass.evidence({sdk_path,sdk_wrong_root});
            require(!refused_evidence.stable() &&
                    refused_evidence.after.file.canonical_path.empty() &&
                    refused_evidence.after.file.host_physical_key.empty());
            require(sdk_pass.evidence({sdk_path,sdk_root}).stable());
            sdk_report_check("existing",L"EXISTING LITERAL FILE; separate review required",true);
            {std::ifstream in(sdk_destination,std::ios::binary);
             require(std::string(std::istreambuf_iterator<char>(in),std::istreambuf_iterator<char>())==sdk_existing_marker);}
            require(std::filesystem::last_write_time(sdk_destination)==sdk_target_time);
            require(std::filesystem::remove(sdk_destination));
            std::filesystem::create_hard_link(copy_path,sdk_destination);
            const auto sdk_alias=observe_literal_destination_readonly(sdk_path,sdk_root);
            require(sdk_alias.qualified() && literal_destinations_may_alias(sdk_source,sdk_alias));
            sdk_report_check("alias",L"BLOCKED: SOURCE ALIAS",true);
            require(std::filesystem::remove(sdk_destination));
            // An actual directory occupying the file leaf has a valid
            // parent chain but is not a qualified target file. Report the
            // correct refusal, do not reopen it or describe it as missing.
            require(std::filesystem::create_directory(sdk_destination));
            const auto directory_leaf=observe_literal_destination_readonly(sdk_path,sdk_root);
            require(directory_leaf.parents.qualified && !directory_leaf.qualified() &&
                    directory_leaf.file.state==HostFileState::Unqualified);
            sdk_audit_command();
            require(state->plan_review_visible);
            const auto directory_report=read_control(dialog,IDC_BATCH_PLAN_REVIEW);
            require(directory_report.find(L"BLOCKED: target file unqualified.")!=std::wstring::npos &&
                    directory_report.find(L"BLOCKED: root/parent chain unqualified.")==std::wstring::npos &&
                    directory_report.find(L"MISSING LITERAL TARGET")==std::wstring::npos);
            sdk_audit_command();
            require(!state->plan_review_visible &&
                    std::filesystem::is_directory(sdk_destination));
            sdk_report_check("directory",L"BLOCKED: target file unqualified.",false);
            require(std::filesystem::remove(sdk_destination));
            require(std::filesystem::remove(sdk_album));
            const auto sdk_absent_root=copy_directory/L"Absent SDK root";
            SetDlgItemTextW(dialog,IDC_BATCH_DESTINATION,sdk_absent_root.c_str());
            stage_sdk_route(L"Album/Reviewed.wav","Album/Reviewed.wav");
            sdk_report_check("absent-root",L"BLOCKED: root/parent chain unqualified.",false);
            require(!std::filesystem::exists(sdk_absent_root));
            SetDlgItemTextW(dialog,IDC_BATCH_DESTINATION,copy_directory.c_str());
            stage_sdk_route(L"Album/Reviewed.wav","Album/Reviewed.wav");
            const auto checked_local_report=workflow_audit_summary(*state);
            require(checked_local_report.find(L"Raw name postimages independently rederived: local 2, joint online 0")!=std::wstring::npos);
            require(checked_local_report.find(L"Detached SDK tag checks include ")!=std::wstring::npos);
            require(checked_local_report.find(L"SDK filename comparison")==std::wstring::npos &&
                    checked_local_report.find(L"SDK literal destination observations")==std::wstring::npos);
            // Exercise the real Audit button, not a second dialog/test-only
            // renderer. The original workspace remains modeless and the
            // captured physical marks and local/online decisions stay intact.
            const auto plan_marked=selected_native_view_ids(state->list,state->view_order);
            const auto plan_history=state->preview_history.events().size();
            const auto plan_button=GetDlgItem(dialog,IDC_BATCH_AUDIT);
            const auto plan_control=GetDlgItem(dialog,IDC_BATCH_PLAN_REVIEW);
            const auto visible_style=[](HWND window) {
                return (GetWindowLongPtrW(window,GWL_STYLE)&WS_VISIBLE)!=0;
            };
            const auto audit_command=[&] {
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_BATCH_AUDIT,BN_CLICKED),
                    reinterpret_cast<LPARAM>(plan_button));
            };
            const auto review_closed=[&] {
                require(!state->plan_review_visible && !visible_style(plan_control) &&
                    GetWindowTextLengthW(plan_control)==0 &&
                    read_control(dialog,IDC_BATCH_AUDIT)==L"Audit batch");
            };
            review_closed();
            require(plan_control && GetParent(plan_control)==dialog &&
                    (GetWindowLongPtrW(plan_control,GWL_STYLE)&(ES_READONLY|ES_MULTILINE|WS_VSCROLL|WS_TABSTOP))==
                    (ES_READONLY|ES_MULTILINE|WS_VSCROLL|WS_TABSTOP));
            audit_command();
            require(state->plan_review_visible && visible_style(plan_control) &&
                    !visible_style(state->list) && !visible_style(GetDlgItem(dialog,IDC_BATCH_APPLY_ALL)) &&
                    !visible_style(GetDlgItem(dialog,IDC_BATCH_PATTERN)) &&
                    visible_style(plan_button) && visible_style(state->tabs) &&
                    IsWindowEnabled(dialog) && GetFocus()==plan_control);
            require(read_control(dialog,IDC_BATCH_AUDIT)==L"Back to files");
            const auto plan_report=read_control(dialog,IDC_BATCH_PLAN_REVIEW);
            // Reuse the AGENT's per-marker diagnostic, tightened to
            // the explicitly staged safe names. Never print route data
            // or report contents into the host failure title.
            require(plan_report.find(L"PLAN REVIEW - READ-ONLY SNAPSHOT")==0);
            for(const auto* marker:{
                    L"Raw name postimages independently rederived: local 2, joint online 0",
                    L"Precision CUE:",L"SDK filename comparison - ADVISORY ONLY",
                    L"Raw filename: Reviewed.wav",L"SDK classic: Reviewed.wav",
                    L"SDK modern: Reviewed.wav",L"Replacement results agree.",
                    L"No extension appended",L"No execution or overwrite is authorized.",
                    L"SDK literal destination observations - NOT FINAL FILEOPS",
                    L"Sample rows: 2/2; distinct literal candidates: 1",
                    L"MISSING LITERAL TARGET",L"BLOCKED: sampled target collision"}) {
                if(plan_report.find(marker)==std::wstring::npos)
                    throw std::runtime_error("Plan Review missing "+to_utf8(marker));
            }
            require(plan_report.find(L"Unavailable: unsafe or oversized raw name.")==std::wstring::npos);
            RECT plan_bounds{},button_bounds{},file_bounds{};
            require(GetWindowRect(plan_control,&plan_bounds)!=FALSE &&
                    GetWindowRect(plan_button,&button_bounds)!=FALSE &&
                    GetWindowRect(state->list,&file_bounds)!=FALSE &&
                    plan_bounds.left==file_bounds.left && plan_bounds.right==file_bounds.right &&
                    plan_bounds.bottom<=button_bounds.top);
            const auto plan_modal_context=state->online_context_version.current();
            const auto plan_modal_revision=state->workflow_revision;
            for(const auto open_help:{true,false}) {
                const int action=open_help?IDC_BATCH_HELP:IDC_BATCH_REFRESH;
                modal_review(open_help?L"How to use Music Metadata Studio":L"Refresh preview only",
                    open_help?IDOK:IDNO,[&] {
                        require(state->receipt_modal_active && state->plan_review_visible);
                        SendMessageW(dialog,WM_ACTIVATE,WA_ACTIVE,0);
                        audit_command();
                        require_owned_modal_tab_veto();
                    },[&] {SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(action,BN_CLICKED),
                            reinterpret_cast<LPARAM>(GetDlgItem(dialog,action)));});
                require(!state->receipt_modal_active && state->plan_review_visible && visible_style(plan_control) &&
                    read_control(dialog,IDC_BATCH_PLAN_REVIEW)==plan_report &&
                    state->online_context_version.matches(plan_modal_context) && state->workflow_revision==plan_modal_revision &&
                    state->preview_history.events().size()==plan_history);
            }
            // Back is non-mutating and restores the original native list.
            audit_command();
            review_closed();
            require(visible_style(state->list) && visible_style(GetDlgItem(dialog,IDC_BATCH_PATTERN)) &&
                    selected_native_view_ids(state->list,state->view_order)==plan_marked &&
                    state->entries[0].staged==route_new_staged &&
                    state->preview_history.events().size()==plan_history);
            // A real rebuild invalidates the displayed receipt; reopening
            // recomputes from the current shared audit. Native tab dispatch
            // and external activation also retire the captured snapshot.
            audit_command();
            update_table(*state);
            review_closed();
            audit_command();
            const auto tab_context=state->online_context_version.current();
            // Same numeric control ID without the actual tab HWND is inert.
            NMHDR wrong_tab{state->list,IDC_BATCH_TABS,TCN_SELCHANGE};
            SendMessageW(dialog,WM_NOTIFY,IDC_BATCH_TABS,reinterpret_cast<LPARAM>(&wrong_tab));
            require(state->plan_review_visible &&
                    state->online_context_version.matches(tab_context));
            TabCtrl_SetCurSel(state->tabs,-1);
            NMHDR invalid_tab{state->tabs,IDC_BATCH_TABS,TCN_SELCHANGE};
            SendMessageW(dialog,WM_NOTIFY,IDC_BATCH_TABS,reinterpret_cast<LPARAM>(&invalid_tab));
            require(TabCtrl_GetCurSel(state->tabs)==2 && state->plan_review_visible &&
                    state->online_context_version.matches(tab_context));
            TabCtrl_SetCurSel(state->tabs,3);
            NMHDR plan_tab{state->tabs,IDC_BATCH_TABS,TCN_SELCHANGE};
            SendMessageW(dialog,WM_NOTIFY,IDC_BATCH_TABS,reinterpret_cast<LPARAM>(&plan_tab));
            review_closed();
            require(visible_style(state->history_list));
            TabCtrl_SetCurSel(state->tabs,2);
            SendMessageW(dialog,WM_NOTIFY,IDC_BATCH_TABS,reinterpret_cast<LPARAM>(&plan_tab));
            require(visible_style(state->list));
            audit_command();
            SendMessageW(dialog,WM_ACTIVATE,WA_ACTIVE,0);
            review_closed();
            require(selected_native_view_ids(state->list,state->view_order)==plan_marked &&
                    state->preview_history.events().size()==plan_history);
            copy_workflow_audit(dialog,*state);
            const auto copied_plan_report=from_utf8(read_manual_clipboard_text(dialog));
            require(copied_plan_report.find(
                L"Raw name postimages independently rederived: local 2, joint online 0")!=std::wstring::npos &&
                copied_plan_report.find(L"SDK filename comparison")==std::wstring::npos &&
                copied_plan_report.find(L"SDK literal destination observations")==std::wstring::npos);
            const auto audit_must_refuse=[&](std::string_view expected) {
                native_copy_audit_text_to_clipboard(dialog,L"Synthetic stale audit marker");
                for(const bool attention_only:{false,true}) {
                    bool blocked=false;
                    try {copy_workflow_audit(dialog,*state,attention_only);}
                    catch(const std::invalid_argument& error) {
                        if(std::string_view(error.what()).find(expected)==std::string_view::npos) throw;
                        blocked=true;
                    }
                    require(blocked && read_manual_clipboard_text(dialog)=="Synthetic stale audit marker");
                }
            };
            // Same source, same approvals and collision count are not proof
            // that an independently cached local document/name is current.
            state->entries[0].staged.fields.push_back({"X_SYNTHETIC_STALE",{"wrong"}});
            bool display_refused=false;
            try {show_workflow_audit(dialog,*state);}
            catch(const std::invalid_argument& error) {
                if(std::string_view(error.what()).find("Local metadata staging differs")==std::string_view::npos) throw;
                display_refused=true;
            }
            require(display_refused && visible_style(state->list));
            review_closed();
            audit_must_refuse("Local metadata staging differs");
            state->entries[0].staged=route_new_staged;
            const auto original_raw_name=state->entries[0].input.raw_relative_path;
            state->entries[0].input.raw_relative_path="Synthetic stale raw name";
            update_table(*state);
            audit_must_refuse("Local raw filename differs");
            TitleformatBatchEvaluator test_formatter;
            bool raw_probe_blocked=false;
            try {(void)recheck_local_raw_target_candidate(*state,0,test_formatter);}
            catch(const std::invalid_argument& error) {
                if(std::string_view(error.what()).find("Local raw filename differs")==std::string_view::npos) throw;
                raw_probe_blocked=true;
            }
            require(raw_probe_blocked);
            state->entries[0].input.raw_relative_path=original_raw_name;
            update_table(*state);
            require(workflow_audit_summary(*state)==checked_local_report);
            // Synthetic immutable provider captures, not network/OAuth proof.
            // The original route consumer combines these with the real local
            // review and actual physical files; all mutations stay read-only.
            {
                struct RestoreRouteOnline {
                    PreviewState* state;
                    decltype(PreviewState::online_field_snapshot) capture;
                    decltype(PreviewState::online_field_preview) preview;
                    decltype(PreviewState::online_included_fields) selection;
                    decltype(PreviewState::online_date_targets) targets;
                    decltype(PreviewState::online_raw_target_observation) observation;
                    std::size_t source;
                    bool raw_valid;
                    std::string raw_before,raw_after;
                    std::wstring pattern,query;
                    ~RestoreRouteOnline() {
                        SetDlgItemTextW(state->dialog,IDC_BATCH_PATTERN,pattern.c_str());
                        SetDlgItemTextW(state->dialog,IDC_METADATA_MB_QUERY,query.c_str());
                        state->online_field_snapshot=std::move(capture); state->online_field_preview=std::move(preview);
                        state->online_included_fields=std::move(selection); state->online_date_targets=std::move(targets);
                        state->online_raw_target_observation=std::move(observation); state->online_edition_source=source;
                        state->online_raw_route_valid=raw_valid; state->online_raw_route_before=std::move(raw_before);
                        state->online_raw_route_after=std::move(raw_after);
                    }
                } restore_online{state,state->online_field_snapshot,state->online_field_preview,
                    state->online_included_fields,state->online_date_targets,state->online_raw_target_observation,
                    state->online_edition_source,state->online_raw_route_valid,state->online_raw_route_before,
                    state->online_raw_route_after,read_control(dialog,IDC_BATCH_PATTERN),read_control(dialog,IDC_METADATA_MB_QUERY)};
                require(!state->online_field_snapshot && state->online_included_fields.empty());
                std::vector<djmeta::online::FieldEvidence> route_evidence{
                    {"X_ROUTE_ONLINE",{"Online old"},"discogs","qa-route-edition",djmeta::online::EvidenceScope::Edition},
                    {"X_ROUTE_ALT",{"Online new"},"discogs","qa-route-edition",djmeta::online::EvidenceScope::Edition},
                    {"DATE",{"2001-02-03"},"discogs","qa-route-edition",djmeta::online::EvidenceScope::Edition,
                        djmeta::online::DateMeaning::EditionRelease}};
                state->online_field_snapshot=djmeta::online::capture_online_field_review(copy_original_doc,route_evidence,true,true);
                state->online_edition_source=0; state->online_included_fields={0}; state->online_date_targets.clear();
                const auto stage_route_online=[&] {
                    state->online_field_preview=djmeta::online::stage_selected_online_fields(
                        *state->online_field_snapshot,copy_original_doc,state->online_included_fields,state->online_date_targets);
                    state->online_raw_route_valid=false;
                    state->online_raw_route_before.clear(); state->online_raw_route_after.clear();
                    state->online_raw_target_observation.reset();
                    update_table(*state); // same atomic queue refresh as the original field producer
                };
                stage_route_online();
                SetDlgItemTextW(dialog,IDC_BATCH_PATTERN,
                    L"$if2(%DATE_RAW%,$if2(%DATE%,$if2(%X_ROUTE_ONLINE%,$if2(%X_ROUTE_ALT%,offline))))");
                for(auto& entry:state->entries) entry.file_action_explicitly_staged=false;
                update_table(*state);
                const auto online_route_blocked=[&](const std::function<void()>& mutation) {
                    bool blocked=false;
                    try {route_modal(IDYES,mutation);}
                    catch(const std::runtime_error& error) {
                        if(std::string_view(error.what()).find("Online metadata selection changed during route confirmation.")!=0) throw;
                        blocked=true;
                    }
                    require(blocked && !state->entries[0].file_action_explicitly_staged &&
                            !state->entries[1].file_action_explicitly_staged && state->entries[0].staged==route_new_staged &&
                            state->review_decisions[0][0].manual_value=="Route new Manual");
                };
                online_route_blocked([&] {
                    SetDlgItemTextW(dialog,IDC_METADATA_MB_QUERY,L"QA online context changed");
                });
                online_route_blocked([&] {state->online_included_fields={1}; stage_route_online();});
                require(state->online_included_fields==std::vector<std::size_t>{1});
                online_route_blocked([&] {
                    route_evidence[1].source_id="qa-new-provenance";
                    state->online_field_snapshot=djmeta::online::capture_online_field_review(copy_original_doc,route_evidence,true,true);
                    stage_route_online();
                });
                state->online_included_fields={2}; state->online_date_targets={{2,"DATE"}}; stage_route_online();
                online_route_blocked([&] {state->online_date_targets={{2,"DATE_RAW"}}; stage_route_online();});
                route_modal(IDYES,[] {});
                require(state->entries[0].input.raw_relative_path=="offline" &&
                        current_batch_route_inputs(*state)[0].raw_relative_path=="2001-02-03" &&
                        state->entries[0].staged==route_new_staged && state->online_date_targets.at(2)=="DATE_RAW" &&
                        state->entries[0].file_action_explicitly_staged && state->entries[1].file_action_explicitly_staged);
                state->selected_track_index=0;
                const auto checked_joint_report=workflow_audit_summary(*state);
                require(checked_joint_report.find(L"Raw name postimages independently rederived: local 2, joint online 1")!=std::wstring::npos);
                copy_workflow_audit(dialog,*state,true);
                require(from_utf8(read_manual_clipboard_text(dialog)).find(
                    L"Raw name postimages independently rederived: local 2, joint online 1")!=std::wstring::npos);
                // Even if the collision table was recomputed from the forged
                // overlay, an exact edition/date postimage cannot verify it.
                state->online_raw_route_after="Synthetic stale joint name";
                update_table(*state);
                audit_must_refuse("Joint raw filename differs");
                state->online_raw_route_after="2001-02-03";
                update_table(*state);
                require(workflow_audit_summary(*state)==checked_joint_report);
                const auto joint_events=state->preview_history.events().size();
                apply_to_rows(dialog,*state,NativeRoutePreviewScope::Visible); // identical local AND online: no modal
                require(state->preview_history.events().size()==joint_events);
                SetDlgItemTextW(dialog,IDC_METADATA_MB_QUERY,L"QA retire joint spelling");
                require(!state->online_raw_route_valid && state->online_included_fields==std::vector<std::size_t>{2} &&
                        current_batch_route_inputs(*state)[0].raw_relative_path.empty() &&
                        state->entries[0].input.raw_relative_path=="offline");
                const auto retired_audit=workflow_audit_summary(*state);
                require(retired_audit.find(L"Raw name postimages independently rederived: local 2, joint online 0")!=std::wstring::npos &&
                        retired_audit.find(L"Raw filename must be recalculated or is unqualified.")!=std::wstring::npos);
                // Rebuild only the retired overlay. Local row is identical,
                // but an explicit fresh preview must not be lost as a no-op.
                route_modal(IDYES,[] {});
                require(state->preview_history.events().size()==joint_events+1 &&
                        current_batch_route_inputs(*state)[0].raw_relative_path=="2001-02-03" &&
                        state->entries[0].input.raw_relative_path=="offline" &&
                        state->last_preview_undo && state->last_preview_undo->previous_entries.size()==1);
                bool reset_unqualified=false;
                try {change_online_field_preview(*state,IDC_ONLINE_RESET_FIELDS);}
                catch(const std::invalid_argument&) {reset_unqualified=true;}
                require(reset_unqualified && state->online_included_fields==std::vector<std::size_t>{2});
                {
                    // Synthetic cached exact-edition mode exercises the real
                    // Reset button/physical SDK projection, not OAuth proof.
                    struct RestoreResetMode {
                        PreviewState* state;
                        decltype(PreviewState::online_physical_edition) edition;
                        bool discogs,discogs_live,mb_live,loaded;
                        std::size_t candidate;
                        ~RestoreResetMode() {
                            state->online_physical_edition=std::move(edition);
                            state->discogs_provider_selected=discogs; state->discogs_live_view=discogs_live;
                            state->musicbrainz_live_view=mb_live; state->musicbrainz_release_loaded=loaded;
                            state->candidate_source_index=candidate;
                        }
                    } restore_reset{state,state->online_physical_edition,state->discogs_provider_selected,
                        state->discogs_live_view,state->musicbrainz_live_view,state->musicbrainz_release_loaded,
                        state->candidate_source_index};
                    djmeta::online::ReleaseEdition reset_edition;
                    reset_edition.provider="discogs"; reset_edition.edition_id="qa-route-edition";
                    state->online_physical_edition=std::move(reset_edition);
                    state->discogs_provider_selected=true; state->discogs_live_view=true;
                    state->musicbrainz_live_view=true; state->musicbrainz_release_loaded=true;
                    state->candidate_source_index=0;
                    TabCtrl_SetCurSel(state->tabs,0); show_preview_page(dialog,*state,true,true);
                    require(qualified_online_field_preview(*state));
                    // Use the real native date control and Include handler.
                    // A paired preset can discover an edition date even if
                    // its full evidence inventory blocks that original row.
                    {
                        const auto prior_capture=state->online_field_snapshot;
                        const auto prior_edition=state->online_physical_edition;
                        const auto prior_fields=state->online_included_fields;
                        const auto prior_targets=state->online_date_targets;
                        const auto prior_preview=state->online_field_preview;
                        const auto prior_raw=state->online_raw_route_after;
                        const auto saved_target=SendDlgItemMessageW(dialog,IDC_ONLINE_DATE_TARGET,CB_GETCURSEL,0,0);
                        const auto assert_retained=[&] {
                            require(state->online_included_fields==prior_fields &&
                                state->online_date_targets==prior_targets &&
                                state->online_field_preview && prior_preview &&
                                state->online_field_preview->planned==prior_preview->planned &&
                                state->online_field_preview->explicitly_changed==prior_preview->explicitly_changed &&
                                state->online_raw_route_after==prior_raw &&
                                state->preview_history.events().size()==joint_events+1 &&
                                !state->stale);
                        };
                        SendDlgItemMessageW(dialog,IDC_ONLINE_DATE_TARGET,CB_SETCURSEL,static_cast<WPARAM>(-1),0);
                        require(SendDlgItemMessageW(dialog,IDC_ONLINE_DATE_TARGET,CB_GETCURSEL,0,0)==CB_ERR);
                        bool invalid_target=false;
                        try {change_online_field_preview(*state,IDC_ONLINE_INCLUDE_FIELDS);}
                        catch(const std::invalid_argument& error) {
                            invalid_target=std::string_view(error.what())=="Choose a valid online date target.";
                        }
                        require(invalid_target);
                        assert_retained();
                        const djmeta::online::FieldEvidence master{"DATE",{"1998"},"discogs",
                            "master:4343",djmeta::online::EvidenceScope::Release,
                            djmeta::online::DateMeaning::OriginalRelease};
                        const djmeta::online::FieldEvidence edition_date{"RELEASEDATE",{"2001-02-03"},
                            "discogs","qa-route-edition",djmeta::online::EvidenceScope::Edition,
                            djmeta::online::DateMeaning::EditionRelease};
                        // A valid pair cannot bypass either an origin or
                        // its explicit destination's captured field policy.
                        const auto saved_policy=state->provider_preferences;
                        auto independent_date=edition_date;
                        independent_date.field="DATE_RAW";
                        independent_date.date_meaning=djmeta::online::DateMeaning::DigitalPublication;
                        state->online_physical_edition->master_id="4343";
                        state->online_physical_edition->fields={edition_date,independent_date};
                        state->online_field_snapshot=djmeta::online::capture_online_field_review(
                            copy_original_doc,{master,edition_date,independent_date},true,true);
                        require(djmeta::online::discogs_dual_date_indices(
                            *state->online_physical_edition,state->online_field_snapshot->evidence).has_value());
                        for(const auto* excluded:{"RELEASEDATE","ORIGINALDATE"}) {
                            state->provider_preferences={};
                            state->provider_preferences.field_allowed[excluded]=0u;
                            SendDlgItemMessageW(dialog,IDC_ONLINE_DATE_TARGET,CB_SETCURSEL,6,0);
                            require(SendDlgItemMessageW(dialog,IDC_ONLINE_DATE_TARGET,CB_GETCURSEL,0,0)==6);
                            bool refused=false;
                            try {change_online_field_preview(*state,IDC_ONLINE_INCLUDE_FIELDS);}
                            catch(const std::invalid_argument& error) {
                                refused=std::string_view(error.what())==
                                    (std::string_view(excluded)=="RELEASEDATE"?
                                        "Online field excluded by configured source policy.":
                                        "Mapped date target excluded by configured source policy.");
                            }
                            require(refused);
                            assert_retained();
                        }
                        state->provider_preferences=saved_policy;
                        auto competing=edition_date;
                        competing.values={"2002-03-04"};
                        competing.date_meaning=djmeta::online::DateMeaning::OriginalRelease;
                        state->online_physical_edition->master_id="4343";
                        state->online_physical_edition->fields={edition_date,competing};
                        state->online_field_snapshot=djmeta::online::capture_online_field_review(
                            copy_original_doc,{master,edition_date,competing},true,true);
                        require(state->online_field_snapshot->comparisons[1].state==
                                djmeta::online::FieldReviewState::Blocked &&
                            djmeta::online::discogs_dual_date_indices(*state->online_physical_edition,
                                state->online_field_snapshot->evidence).has_value());
                        for(int preset:{6,7}) {
                            SendDlgItemMessageW(dialog,IDC_ONLINE_DATE_TARGET,CB_SETCURSEL,static_cast<WPARAM>(preset),0);
                            require(SendDlgItemMessageW(dialog,IDC_ONLINE_DATE_TARGET,CB_GETCURSEL,0,0)==preset);
                            bool rejected=false;
                            try {change_online_field_preview(*state,IDC_ONLINE_INCLUDE_FIELDS);}
                            catch(const std::invalid_argument& error) {
                                rejected=std::string_view(error.what())=="Unqualified original online field";
                            }
                            require(rejected);
                            assert_retained();
                        }
                        state->online_field_snapshot=prior_capture;
                        state->online_physical_edition=prior_edition;
                        SendDlgItemMessageW(dialog,IDC_ONLINE_DATE_TARGET,CB_SETCURSEL,static_cast<WPARAM>(saved_target),0);
                    }
                    const auto prior_date_targets=state->online_date_targets;
                    const auto prior_online_fields=state->online_included_fields;
                    const auto prior_joint_route=state->online_raw_route_after;
                    g_qa_rebuild_during_online_field_check=true;
                    bool expired=false;
                    try {change_online_field_preview(*state,IDC_ONLINE_RESET_FIELDS);}
                    catch(const std::invalid_argument& error) {
                        expired=std::string_view(error.what())=="Online field review changed during validation; retry.";
                    }
                    require(expired && !g_qa_rebuild_during_online_field_check &&
                        state->online_included_fields==prior_online_fields &&
                        state->online_date_targets==prior_date_targets &&
                        state->online_raw_route_after==prior_joint_route &&
                        state->preview_history.events().size()==joint_events+1);
                    SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_ONLINE_RESET_FIELDS,BN_CLICKED),
                        reinterpret_cast<LPARAM>(GetDlgItem(dialog,IDC_ONLINE_RESET_FIELDS)));
                    require(state->online_included_fields.empty() && state->online_date_targets.empty() &&
                            state->online_field_preview && state->entries[0].input.raw_relative_path=="offline" &&
                            current_batch_route_inputs(*state)[0].raw_relative_path=="offline" &&
                            state->entries[0].staged==route_new_staged &&
                            state->preview_history.events().size()==joint_events+1);
                }
                TabCtrl_SetCurSel(state->tabs,2); show_preview_page(dialog,*state,false,false);
                undo_last_preview_action(dialog,*state);
                require(state->entries[0].input.raw_relative_path=="offline" &&
                        current_batch_route_inputs(*state)[0].raw_relative_path=="offline" &&
                        !state->last_preview_undo && !state->online_raw_route_valid &&
                        state->entries[0].staged==route_new_staged);
                // Recreate a reviewed online route for the independent
                // source/provider discard regressions that follow.
                state->online_included_fields={2}; state->online_date_targets={{2,"DATE_RAW"}}; stage_route_online();
                route_modal(IDYES,[] {});
                require(current_batch_route_inputs(*state)[0].raw_relative_path=="2001-02-03" &&
                        state->entries[0].input.raw_relative_path=="offline");
                // The original native master activation on the same
                // source must keep the staged date and exact joint raw route,
                // both when navigating from Review and reopening in Find.
                TabCtrl_SetCurSel(state->tabs,1);
                show_preview_page(dialog,*state,true,false);
                const auto activation_source=state->selected_track_index;
                const auto activation_row=native_verified_physical_source_row(
                    state->metadata_track_list,state->track_view_order,
                    activation_source,state->entries.size());
                require(activation_row.has_value());
                const auto activation_epoch=state->online_context_version.current();
                const auto activation_query=read_control(dialog,IDC_METADATA_MB_QUERY);
                const auto activation_marks=selected_native_view_ids(
                    state->metadata_track_list,state->track_view_order);
                NMITEMACTIVATE activation{};
                activation.hdr={state->metadata_track_list,IDC_METADATA_TRACK_LIST,NM_DBLCLK};
                activation.iItem=*activation_row;
                for(int attempt=0;attempt<2;++attempt) {
                    SendMessageW(dialog,WM_NOTIFY,IDC_METADATA_TRACK_LIST,
                        reinterpret_cast<LPARAM>(&activation));
                    require(TabCtrl_GetCurSel(state->tabs)==0 &&
                        state->selected_track_index==activation_source &&
                        state->online_included_fields==std::vector<std::size_t>{2} &&
                        state->online_date_targets.at(2)=="DATE_RAW" &&
                        state->online_raw_route_valid &&
                        current_batch_route_inputs(*state)[0].raw_relative_path=="2001-02-03" &&
                        state->online_context_version.matches(activation_epoch) &&
                        read_control(dialog,IDC_METADATA_MB_QUERY)==activation_query &&
                        selected_native_view_ids(state->metadata_track_list,state->track_view_order)==activation_marks);
                }
                // Foreign HWND spoof with the same control ID cannot activate.
                activation.hdr.hwndFrom=state->metadata_list;
                activation.iItem=*activation_row;
                SendMessageW(dialog,WM_NOTIFY,IDC_METADATA_TRACK_LIST,
                    reinterpret_cast<LPARAM>(&activation));
                require(state->online_context_version.matches(activation_epoch) &&
                    state->online_raw_route_valid);
                TabCtrl_SetCurSel(state->tabs,2);
                show_preview_page(dialog,*state,false,false);
                const auto discard_navigation=[&](int answer,const std::function<void()>& mutation) {
                    bool allowed=false;
                    modal_review(L"Switch online preview source?",answer,mutation,[&] {
                        allowed=confirm_online_preview_navigation(dialog,*state,1);
                    });
                    return allowed;
                };
                require(!discard_navigation(IDNO,[] {}) && state->online_included_fields==std::vector<std::size_t>{2});
                // Even a stable source handle and Yes cannot discard an
                // online preview when the caller's exact queue target expires.
                const auto guarded_cursor=state->next_issue_cursor;
                bool guarded_discard=false;
                modal_review(L"Switch online preview source?",IDYES,
                    [&] {++state->next_issue_cursor;},[&] {
                        guarded_discard=confirm_online_preview_navigation(dialog,*state,1,false,
                            [&] {return state->next_issue_cursor==guarded_cursor;});
                    });
                state->next_issue_cursor=guarded_cursor;
                require(!guarded_discard && state->online_included_fields==std::vector<std::size_t>{2} &&
                    state->online_raw_route_valid &&
                    current_batch_route_inputs(*state)[0].raw_relative_path=="2001-02-03");
                require(!discard_navigation(IDYES,[&] {
                    state->online_included_fields={1}; state->online_date_targets.clear(); stage_route_online();
                }) && state->online_included_fields==std::vector<std::size_t>{1});
                require(!discard_navigation(IDYES,[&] {
                    route_evidence[1].source_id="qa-navigation-new-evidence";
                    state->online_field_snapshot=djmeta::online::capture_online_field_review(copy_original_doc,route_evidence,true,true);
                    stage_route_online();
                }) && state->online_field_snapshot->evidence[1].source_id=="qa-navigation-new-evidence");
                require(!discard_navigation(IDYES,[&] {
                    SetDlgItemTextW(dialog,IDC_METADATA_MB_QUERY,L"QA discard context changed");
                }) && !state->online_included_fields.empty());
                const auto navigation_target=state->entries[1].handle;
                const auto target_changed=discard_navigation(IDYES,[&] {state->entries[1].handle=state->entries[0].handle;});
                state->entries[1].handle=navigation_target;
                require(!target_changed && !state->online_included_fields.empty());
                // A replaced workspace generation must not let the provider
                // caller restore UI through an obsolete state pointer.
                const auto provider_before=SendDlgItemMessageW(dialog,IDC_METADATA_ONLINE_PROVIDER,CB_GETCURSEL,0,0);
                const auto provider_after=(provider_before+1)%3;
                const auto navigation_generation=g_workspace_generation;
                SendDlgItemMessageW(dialog,IDC_METADATA_ONLINE_PROVIDER,CB_SETCURSEL,provider_after,0);
                modal_review(L"Switch online preview source?",IDYES,[&] {++g_workspace_generation;},[&] {
                    SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_METADATA_ONLINE_PROVIDER,CBN_SELCHANGE),
                        reinterpret_cast<LPARAM>(GetDlgItem(dialog,IDC_METADATA_ONLINE_PROVIDER)));
                });
                const auto provider_retained=SendDlgItemMessageW(dialog,IDC_METADATA_ONLINE_PROVIDER,CB_GETCURSEL,0,0);
                g_workspace_generation=navigation_generation;
                SendDlgItemMessageW(dialog,IDC_METADATA_ONLINE_PROVIDER,CB_SETCURSEL,provider_before,0);
                require(provider_retained==provider_after && !state->online_included_fields.empty());
                // Stable Yes discards only online choices and rebuilds local
                // route text; a dependent Undo cannot resurrect provider text.
                require(state->last_preview_undo && discard_navigation(IDYES,[] {}));
                require(state->online_included_fields.empty() && state->online_date_targets.empty() &&
                        !state->online_field_snapshot && !state->online_field_preview &&
                        !state->online_raw_route_valid && state->entries[0].input.raw_relative_path=="offline" &&
                        state->entries[0].staged==route_new_staged && !state->last_preview_undo &&
                        !state->entries[0].input.filesystem_target_checked && !state->entries[0].input.cue_dependencies_checked &&
                        !IsWindowEnabled(GetDlgItem(dialog,IDC_BATCH_UNDO)));
            }
            // Exercise the actual native Inspect CUE row producer in this
            // original-host QA, with the disposable WAV and a real sibling
            // CUE. This is not a guessed mapping or fake filesystem probe.
            {
                const auto cue_fixture_path=copy_directory/L"Synthetic-sidecar.cue";
                const std::string cue_fixture_bytes=
                    "REM COMMENT \"Preserved synthetic text\"\r\n"
                    "FILE \"Synthetic-review.wav\" WAVE\r\n"
                    "  TRACK 01 AUDIO\r\n    INDEX 01 00:00:00\r\n";
                { std::ofstream out(cue_fixture_path,std::ios::binary);
                  out.write(cue_fixture_bytes.data(),static_cast<std::streamsize>(cue_fixture_bytes.size()));
                  require(out.good()); }
                const auto cue_fixture_time=std::filesystem::last_write_time(cue_fixture_path);
                const auto cue_fixture_u8=cue_fixture_path.u8string();
                const std::string cue_fixture_native(
                    reinterpret_cast<const char*>(cue_fixture_u8.data()),cue_fixture_u8.size());
                pfc::string8 cue_fixture_canonical;
                filesystem::g_get_canonical_path(cue_fixture_native.c_str(),cue_fixture_canonical);
                const std::string cue_fixture_url=cue_fixture_canonical.c_str();
                metadb_handle_ptr cue_fixture_handle;
                metadb::get()->handle_create(cue_fixture_handle,make_playable_location(cue_fixture_url.c_str(),0));
                const auto cue_observed=probe_host_file_readonly(cue_fixture_url);
                require(cue_observed.state==HostFileState::ExistingFile);
                PreviewState cue_model;
                cue_model.captured_rules=state->captured_rules;
                cue_model.entries.push_back(state->entries[0]);
                auto& audio=cue_model.entries[0];
                audio.file_action=djmeta::FileAction::Move;
                audio.file_action_explicitly_staged=true;
                const auto destination_fixture=copy_directory/L"Synthetic-destination";
                require(std::filesystem::create_directory(destination_fixture));
                const auto destination_u8=destination_fixture.u8string();
                const std::string destination_root(
                    reinterpret_cast<const char*>(destination_u8.data()),destination_u8.size());
                audio.input.destination_root=destination_root;
                audio.input.raw_relative_path="Album/Audio/Reviewed mix.wav";
                audio.input.semantic_proposals_pending=false;
                reset_raw_target_observation(audio);
                PreviewEntry carrier;
                carrier.handle=cue_fixture_handle;
                carrier.input.source_path=cue_fixture_url;
                carrier.input.physical_id=cue_fixture_url;
                carrier.input.source_physical_key=cue_observed.host_physical_key;
                carrier.input.physical_source_qualified=true;
                carrier.observed_physical_key=cue_observed.host_physical_key;
                carrier.observed_source_guard=cue_observed.source_guard;
                carrier.file_action=djmeta::FileAction::Move;
                carrier.file_action_explicitly_staged=true;
                carrier.input.destination_root=destination_root;
                carrier.input.raw_relative_path="Album/Reviewed.cue";
                cue_model.entries.push_back(carrier);
                cue_model.selected_track_index=1;
                cue_read_handle_regression_qa(cue_fixture_url);
                const auto raw=read_cue_raw_on_demand(cue_fixture_handle,cue_fixture_url);
                const auto inv=djmeta::inspect_cue_metadata(raw.raw_text,raw.carrier);
                require(raw.raw_text==cue_fixture_bytes && inv.status==djmeta::CueSyntaxStatus::Parsed);
                // An unstaged carrier is source inspection only. The real
                // production phases must retain the original FILE evidence
                // without requiring a background destination observation.
                cue_model.entries[1].file_action_explicitly_staged=false;
                cue_model.table=djmeta::describe_batch_preview(current_batch_route_inputs(cue_model));
                auto inventory_only_work=prepare_external_cue_target_work(cue_model,
                    cue_model.entries[1],inv,djmeta::online::cue_original_inventory_rows(inv),raw.raw_text);
                require(!external_cue_target_work_needs_destination_io(inventory_only_work));
                const auto inventory_only_result=inspect_external_cue_target_work(inventory_only_work);
                require(inventory_only_result.target_code=="CUE_RAW_TARGET_NOT_PREVIEWED" &&
                    !inventory_only_result.sdk_policies[0].eligible && !inventory_only_result.sdk_policies[1].eligible);
                const auto inventory_only_rows=finish_external_cue_target_work(
                    cue_model,inventory_only_work,inventory_only_result);
                require(std::any_of(inventory_only_rows.begin(),inventory_only_rows.end(),[](const auto& row) {
                    return row.candidate.source_id=="cue-file:1" &&
                        row.state==djmeta::online::FieldReviewState::Blocked;
                }));
                require(cue_model.cue_inspections.export_tsv({1}).find("CUE_RAW_TARGET_NOT_PREVIEWED")!=std::string::npos);
                require(read_cue_raw_on_demand(cue_fixture_handle,cue_fixture_url).raw_text==cue_fixture_bytes &&
                    std::filesystem::last_write_time(cue_fixture_path)==cue_fixture_time);
                cue_model.entries[1].file_action_explicitly_staged=true;
                cue_model.table=djmeta::describe_batch_preview(current_batch_route_inputs(cue_model));
                const auto staged_target_work=prepare_external_cue_target_work(cue_model,
                    cue_model.entries[1],inv,{},raw.raw_text);
                require(external_cue_target_work_needs_destination_io(staged_target_work));
                // Existing native worker tests below still cover the staged
                // target graph and all cancellation/publication fences.
                const auto inspect_literal=[&](std::string_view expected_code,
                                               std::string_view expected_reference,
                                               std::string_view expected_target="CUE_RAW_TARGET_ALL_MISSING_STABLE") {
                    cue_model.table=djmeta::describe_batch_preview(current_batch_route_inputs(cue_model));
                    std::vector<djmeta::online::FieldReviewRow> fields;
                    append_external_cue_file_reference_evidence(cue_model,
                        cue_model.entries[1],inv,fields,raw.raw_text);
                    const auto summary=std::find_if(fields.begin(),fields.end(),[](const auto& row) {
                        return row.candidate.source_id=="cue-literal-reference-summary";
                    });
                    require(summary!=fields.end() && summary->state==djmeta::online::FieldReviewState::Blocked &&
                        summary->candidate.values.size()==1 &&
                        summary->candidate.values[0].starts_with(expected_code));
                    const auto reference=std::find_if(fields.begin(),fields.end(),[](const auto& row) {
                        return row.candidate.source_id=="cue-literal-reference:1";
                    });
                    if(expected_reference.empty()) require(reference==fields.end());
                    else require(reference!=fields.end() &&
                        reference->state==djmeta::online::FieldReviewState::Blocked &&
                        reference->original_values==std::vector<std::string>{"Synthetic-review.wav"} &&
                        reference->candidate.values==std::vector<std::string>{std::string(expected_reference)});
                    const auto target=std::find_if(fields.begin(),fields.end(),[](const auto& row) {
                        return row.candidate.source_id=="cue-literal-target-summary";
                    });
                    require(target!=fields.end() && target->state==djmeta::online::FieldReviewState::Blocked &&
                        target->candidate.values.size()==1 &&
                        target->candidate.values.front().starts_with(expected_target));
                    if(!expected_reference.empty()) {
                        for(const auto* policy:{"classic","modern"}) {
                            const auto prefix=std::string("cue-sdk-")+policy;
                            const auto sdk_summary=std::find_if(fields.begin(),fields.end(),[&](const auto& row) {
                                return row.candidate.source_id==prefix+"-summary";
                            });
                            const auto sdk_reference=std::find_if(fields.begin(),fields.end(),[&](const auto& row) {
                                return row.candidate.source_id==prefix+"-reference:1";
                            });
                            require(sdk_summary!=fields.end() && sdk_reference!=fields.end() &&
                                sdk_summary->state==djmeta::online::FieldReviewState::Blocked &&
                                sdk_reference->state==djmeta::online::FieldReviewState::Blocked &&
                                sdk_summary->candidate.values.front().find(expected_target)!=std::string::npos &&
                                sdk_summary->candidate.values.front().find("reused identical current graph")!=std::string::npos &&
                                sdk_reference->candidate.values==std::vector<std::string>{std::string(expected_reference)});
                        }
                    }
                    const auto ledger=cue_model.cue_inspections.export_tsv({1});
                    require(ledger.find(expected_target)!=std::string::npos &&
                        ledger.find("cue-sdk-")==std::string::npos);
                    // The actual native cell producer and complete queue
                    // filter must agree with the inspected destination graph.
                    cue_model.location_queue=djmeta::BatchLocationQueue::CueAll;
                    const bool raw_ready=expected_target=="CUE_RAW_TARGET_ALL_MISSING_STABLE";
                    const auto counts=cue_model.cue_inspections.counts({1});
                    require(cue_model.cue_inspections.stage(1)==(raw_ready
                        ? djmeta::CueQueueStage::RawOnly : djmeta::CueQueueStage::Blocked));
                    require(counts.blocked==(raw_ready?0u:1u) &&
                        counts.raw_only==(raw_ready?1u:0u));
                    const auto status=cell_text(cue_model,1,3);
                    require(status.find(raw_ready?L"RAW_ONLY_FINAL_CUE_UNQUALIFIED":L"BLOCKED")!=std::wstring::npos);
                    const auto finding=expected_reference.empty()?expected_code:expected_target;
                    if(!raw_ready)require(status.find(from_utf8(finding))!=std::wstring::npos);
                    require(djmeta::filter_cue_queue_view(cue_model.cue_inspections,{1},{1,0},
                            djmeta::BatchLocationQueue::CueAttention)==(raw_ready
                        ? std::vector<std::size_t>{}:std::vector<std::size_t>{1}));
                    require(cue_model.cue_inspections.next_attention({1},1)==(raw_ready?2u:1u));
                    const auto attention=cue_model.cue_inspections.export_tsv({1},true);
                    if(!raw_ready)require(attention.find("#2\tBLOCKED\tNOT_QUALIFIED")!=std::string::npos &&
                        attention.find(finding)!=std::string::npos);
                    require(ledger.find(expected_code)!=std::string::npos &&
                        ledger.find("Synthetic-review.wav")==std::string::npos &&
                        ledger.find("Reviewed mix.wav")==std::string::npos &&
                        ledger.find("FINAL_HOST_TARGET_NOT_QUALIFIED")!=std::string::npos);
                };
                inspect_literal("CUE_RAW_REFERENCE_BYTES_CHANGED","Audio\\Reviewed mix.wav");
                require(cue_model.cue_inspections.stage(1)==djmeta::CueQueueStage::RawOnly &&
                    cue_model.cue_inspections.counts({1}).literal_changed==1);
                cue_model.entries[0].file_action_explicitly_staged=false;
                inspect_literal("CUE_RAW_REFERENCE_AUDIO_ACTION_NOT_EXPLICIT","","CUE_RAW_TARGET_NOT_PREVIEWED");
                require(cue_model.cue_inspections.counts({1}).literal_changed==0);
                cue_model.entries[0].file_action_explicitly_staged=true;
                cue_model.entries[0].input.raw_relative_path="Album/Audio/Extension missing";
                inspect_literal("CUE_RAW_REFERENCE_EXPLICIT_EXTENSION_REQUIRED","","CUE_RAW_TARGET_NOT_PREVIEWED");
                cue_model.entries[0].input.raw_relative_path="Album/Audio/Reviewed mix.wav";
                inspect_literal("CUE_RAW_REFERENCE_BYTES_CHANGED","Audio\\Reviewed mix.wav");
                require(cue_model.cue_inspections.counts({1}).literal_targets_missing==1);
                require(!std::filesystem::exists(destination_fixture/L"Album"));
                // Exercise the real Inspect button -> production modeless
                // SDK worker -> main-thread callback -> both native grids.
                // Reuse the already verified disposable physical graph,
                // never the user's files. Restore the original live model.
                {
                    require(!g_cue_target_job && !state->cue_target_job &&
                        !state->stale && !state->refreshing &&
                        !state->discogs_request && !state->musicbrainz_request &&
                        !state->beatport_public_request && state->online_included_fields.empty());
                    PreviewState fixture;
                    fixture.entries=cue_model.entries;
                    // Discarding an Include must reconstruct the SAME
                    // local raw route in this stable FILE relationship.
                    auto& navigation_audio=fixture.entries[0];
                    navigation_audio.route_expression=navigation_audio.input.raw_relative_path;
                    require(evaluate_titleformat_against_canonical(
                        navigation_audio.handle->get_location(),
                        navigation_audio.handle->get_info_ref()->info(),
                        navigation_audio.staged,navigation_audio.route_expression)==
                        navigation_audio.input.raw_relative_path);
                    fixture.entries[1].input_fingerprint=djmeta::fingerprint(
                        metadata_from_file_info(cue_fixture_handle->get_info_ref()->info()));
                    fixture.table=djmeta::describe_batch_preview(current_batch_route_inputs(fixture));
                    fixture.cue_inspections.observe(current_cue_plan_rows(
                        fixture,current_batch_route_inputs(fixture)));
                    fixture.location_queue=djmeta::BatchLocationQueue::CueAttention;
                    fixture.view_order={1};
                    fixture.track_view_order={0,1};
                    fixture.selected_track_index=1;
                    fixture.track_summaries.resize(2);
                    for(std::size_t i=0;i<fixture.entries.size();++i) {
                        fixture.track_summaries[i].source_index=i;
                        fixture.source_labels.push_back(fixture.entries[i].input.source_path);
                        fixture.cached_track_sort_labels.push_back(readable_track_name(fixture.source_labels.back()));
                        fixture.cached_track_names.push_back(from_utf8(fixture.cached_track_sort_labels.back()));
                    }
                    const auto prior_tab=TabCtrl_GetCurSel(state->tabs);
                    const bool prior_metadata=state->show_metadata,prior_candidate=state->show_candidate;
                    const bool prior_updating=state->updating_track_selection;
                    const auto prior_track_selected=selected_native_view_ids(
                        state->metadata_track_list,state->track_view_order);
                    const auto prior_file_selected=selected_native_view_ids(state->list,state->view_order);
                    const auto prior_query=read_control(dialog,IDC_METADATA_MB_QUERY);
                    const auto prior_name_query=read_control(dialog,IDC_METADATA_NAME_QUERY);
                    const auto prior_track_filter=SendDlgItemMessageW(dialog,IDC_METADATA_TRACK_FILTER,CB_GETCURSEL,0,0);
                    const auto prior_focus_filter=SendDlgItemMessageW(dialog,IDC_METADATA_FILTER,CB_GETCURSEL,0,0);
                    const auto swap_fixture=[&] {
                        using std::swap;
                        swap(state->entries,fixture.entries);
                        swap(state->table,fixture.table);
                        swap(state->cue_inspections,fixture.cue_inspections);
                        swap(state->next_cue_cursor,fixture.next_cue_cursor);
                        swap(state->cue_return,fixture.cue_return);
                        swap(state->online_field_snapshot,fixture.online_field_snapshot);
                        swap(state->online_field_preview,fixture.online_field_preview);
                        swap(state->online_included_fields,fixture.online_included_fields);
                        swap(state->online_date_targets,fixture.online_date_targets);
                        swap(state->online_edition_source,fixture.online_edition_source);
                        swap(state->online_raw_route_valid,fixture.online_raw_route_valid);
                        swap(state->online_raw_route_before,fixture.online_raw_route_before);
                        swap(state->online_raw_route_after,fixture.online_raw_route_after);
                        swap(state->online_raw_target_observation,fixture.online_raw_target_observation);
                        swap(state->location_queue,fixture.location_queue);
                        swap(state->view_order,fixture.view_order);
                        swap(state->track_view_order,fixture.track_view_order);
                        swap(state->selected_track_index,fixture.selected_track_index);
                        swap(state->track_summaries,fixture.track_summaries);
                        swap(state->source_labels,fixture.source_labels);
                        swap(state->cached_track_sort_labels,fixture.cached_track_sort_labels);
                        swap(state->cached_track_names,fixture.cached_track_names);
                        swap(state->cached_name_order_ascending,fixture.cached_name_order_ascending);
                        swap(state->cached_name_order_descending,fixture.cached_name_order_descending);
                        swap(state->track_name_query,fixture.track_name_query);
                        swap(state->track_discovery,fixture.track_discovery);
                        swap(state->metadata_focus,fixture.metadata_focus);
                        swap(state->last_preview_undo,fixture.last_preview_undo);
                        swap(state->online_physical_edition,fixture.online_physical_edition);
                        swap(state->candidate_rows,fixture.candidate_rows);
                        swap(state->candidate_view_order,fixture.candidate_view_order);
                        swap(state->candidate_source_index,fixture.candidate_source_index);
                        swap(state->cue_inspection_mode,fixture.cue_inspection_mode);
                        swap(state->cue_candidate_comparison_mode,fixture.cue_candidate_comparison_mode);
                        swap(state->musicbrainz_live_view,fixture.musicbrainz_live_view);
                        swap(state->musicbrainz_release_loaded,fixture.musicbrainz_release_loaded);
                        swap(state->musicbrainz_results,fixture.musicbrainz_results);
                        swap(state->musicbrainz_detail_groups,fixture.musicbrainz_detail_groups);
                        swap(state->discogs_live_view,fixture.discogs_live_view);
                        swap(state->discogs_results,fixture.discogs_results);
                        swap(state->discogs_master_id,fixture.discogs_master_id);
                        swap(state->discogs_master_page,fixture.discogs_master_page);
                        swap(state->discogs_master_pages,fixture.discogs_master_pages);
                        swap(state->discogs_direct_edition,fixture.discogs_direct_edition);
                        swap(state->discogs_search_was_cue,fixture.discogs_search_was_cue);
                        swap(state->auto_search_text,fixture.auto_search_text);
                        swap(state->auto_search_track,fixture.auto_search_track);
                    };
                    const auto drain_cue=[&] {
                        const auto deadline=GetTickCount64()+10000;
                        while(g_cue_target_job && GetTickCount64()<deadline) {
                            MSG msg{};
                            if(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) {
                                if(msg.message==WM_QUIT) {
                                    PostQuitMessage(static_cast<int>(msg.wParam)); break;
                                }
                                TranslateMessage(&msg); DispatchMessageW(&msg);
                            } else Sleep(1);
                        }
                        return !g_cue_target_job && !state->cue_target_job;
                    };
                    const auto restore_fixture=[&] {
                        if(state->cue_target_job) state->cue_target_job->request_stop();
                        state->online_context_version.invalidate();
                        swap_fixture();
                        state->updating_track_selection=true;
                        ListView_SetItemCountEx(state->metadata_track_list,
                            static_cast<int>(state->track_view_order.size()),LVSICF_NOSCROLL);
                        restore_native_view_selection(state->metadata_track_list,state->track_view_order,
                            prior_track_selected,state->selected_track_index);
                        native_set_location_ownerdata_count(state->list,state->view_order.size());
                        restore_native_view_selection(state->list,state->view_order,
                            prior_file_selected,state->selected_track_index);
                        state->updating_track_selection=prior_updating;
                        TabCtrl_SetCurSel(state->tabs,prior_tab);
                        SendDlgItemMessageW(dialog,IDC_METADATA_TRACK_FILTER,CB_SETCURSEL,prior_track_filter,0);
                        SendDlgItemMessageW(dialog,IDC_METADATA_FILTER,CB_SETCURSEL,prior_focus_filter,0);
                        SetDlgItemTextW(dialog,IDC_METADATA_NAME_QUERY,prior_name_query.c_str());
                        show_preview_page(dialog,*state,prior_metadata,prior_candidate);
                        SetDlgItemTextW(dialog,IDC_METADATA_MB_QUERY,prior_query.c_str());
                    };
                    swap_fixture();
                    try {
                        state->updating_track_selection=true;
                        ListView_SetItemCountEx(state->metadata_track_list,2,LVSICF_NOSCROLL);
                        restore_native_view_selection(state->metadata_track_list,state->track_view_order,{1},1);
                        state->updating_track_selection=false;
                        TabCtrl_SetCurSel(state->tabs,0);
                        show_preview_page(dialog,*state,true,true);
                        refresh_published_cue_location_projection(*state);
                        require(state->view_order==std::vector<std::size_t>{1} &&
                            ListView_GetItemCount(state->list)==1 &&
                            state->cue_inspections.stage(1)==djmeta::CueQueueStage::Missing);
                        const auto pending_receipt=state->cue_inspections.export_tsv({1});
                        // Actual File locations commands and real default-No
                        // modal consent: expiry of the narrower CUE target
                        // must not retire an otherwise valid online Include.
                        state->selected_track_index=0;
                        TabCtrl_SetCurSel(state->tabs,2);
                        show_preview_page(dialog,*state,false,false);
                        const std::vector<djmeta::online::FieldEvidence> navigation_evidence{
                            {"X_ROUTE_ONLINE",{"Synthetic retained choice"},"discogs",
                             "qa-cue-navigation",djmeta::online::EvidenceScope::Edition}};
                        const auto stage_navigation_choice=[&] {
                            state->online_field_snapshot=djmeta::online::capture_online_field_review(
                                copy_original_doc,navigation_evidence,true,true);
                            state->online_edition_source=0;
                            state->online_included_fields={0};
                            state->online_field_preview=djmeta::online::stage_selected_online_fields(
                                *state->online_field_snapshot,copy_original_doc,state->online_included_fields,{});
                        };
                        stage_navigation_choice();
                        const auto retained_capture=*state->online_field_snapshot;
                        const auto retained_cursor=state->next_cue_cursor;
                        const auto retained_epoch=state->cue_inspections.epoch;
                        const auto nav_command=[&](int command) {
                            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(command,BN_CLICKED),
                                reinterpret_cast<LPARAM>(GetDlgItem(dialog,command)));
                        };
                        const auto retained=[&] {
                            require(!state->stale && !g_cue_target_job &&
                                TabCtrl_GetCurSel(state->tabs)==2 && state->selected_track_index==0 &&
                                state->online_included_fields==std::vector<std::size_t>{0} &&
                                state->online_field_snapshot &&
                                djmeta::online::same_online_field_review_snapshot(
                                    retained_capture,*state->online_field_snapshot) &&
                                state->cue_inspections.epoch==retained_epoch &&
                                state->cue_inspections.export_tsv({1})==pending_receipt);
                        };
                        modal_review(L"Switch online preview source?",IDNO,[] {},[&] {
                            nav_command(IDC_BATCH_NEXT_CUE);
                        });
                        retained();
                        modal_review(L"Switch online preview source?",IDYES,[&] {
                            ++state->next_cue_cursor;
                        },[&] {nav_command(IDC_BATCH_NEXT_CUE);});
                        retained();
                        require(state->next_cue_cursor==retained_cursor+1);
                        state->next_cue_cursor=retained_cursor;
                        state->cue_return=PreviewState::CueReturnIdentity{1,
                            state->entries[1].observed_physical_key,state->entries[1].observed_source_guard};
                        modal_review(L"Switch online preview source?",IDYES,[&] {
                            state->cue_return.reset();
                        },[&] {nav_command(IDC_BATCH_BACK_TO_CUE);});
                        retained();
                        require(!state->cue_return);
                        // Stable Yes must run the ORIGINAL Next CUE command
                        // through the actual Find navigation and worker start.
                        modal_review(L"Switch online preview source?",IDYES,[] {},[&] {
                            nav_command(IDC_BATCH_NEXT_CUE);
                        });
                        const auto require_navigation_started=[&] {
                            require(!state->stale && TabCtrl_GetCurSel(state->tabs)==0 &&
                                state->show_metadata && state->show_candidate &&
                                state->selected_track_index==1 &&
                                selected_native_view_ids(state->metadata_track_list,state->track_view_order)==
                                    std::vector<std::size_t>{1} &&
                                state->online_included_fields.empty() &&
                                !state->online_field_snapshot && !state->online_field_preview &&
                                g_cue_target_job && state->cue_target_job==g_cue_target_job);
                        };
                        require_navigation_started();
                        require(state->next_cue_cursor==1 &&
                            state->cue_inspections.epoch==retained_epoch);
                        const auto inspect=[&] {
                            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_METADATA_INSPECT_CUE,BN_CLICKED),
                                reinterpret_cast<LPARAM>(GetDlgItem(dialog,IDC_METADATA_INSPECT_CUE)));
                        };
                        // Real Next-launched worker, explicit Cancel before
                        // publication; no receipt or candidate may change.
                        require(g_cue_target_job && state->cue_target_job==g_cue_target_job &&
                            read_control(dialog,IDC_METADATA_INSPECT_CUE)==L"Cancel CUE");
                        inspect();
                        require(drain_cue() && state->candidate_rows.empty() &&
                            state->cue_inspections.export_tsv({1})==pending_receipt &&
                            state->view_order==std::vector<std::size_t>{1});
                        // A newer query context invalidates the real worker
                        // even when a result has already reached its callback.
                        inspect();
                        require(g_cue_target_job && state->cue_target_job==g_cue_target_job);
                        SetDlgItemTextW(dialog,IDC_METADATA_MB_QUERY,L"Newer synthetic query");
                        require(drain_cue() && state->candidate_rows.empty() &&
                            state->cue_inspections.export_tsv({1})==pending_receipt &&
                            state->view_order==std::vector<std::size_t>{1});
                        // Successful original production callback publishes
                        // rows and removes the inspected carrier from the
                        // still-active attention queue, without a new plan.
                        const auto original_epoch=state->cue_inspections.epoch;
                        inspect();
                        require(g_cue_target_job && state->cue_target_job==g_cue_target_job);
                        // Let the real SDK worker finish while the native
                        // validator is marked busy. The occupied slot and
                        // exact immutable callback must survive until wake.
                        state->checking_snapshot=true;
                        const auto busy_deadline=GetTickCount64()+10000;
                        while(!state->deferred_cue_completion && GetTickCount64()<busy_deadline) {
                            MSG msg{};
                            if(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) {
                                if(msg.message==WM_QUIT) {
                                    PostQuitMessage(static_cast<int>(msg.wParam)); break;
                                }
                                TranslateMessage(&msg); DispatchMessageW(&msg);
                            } else Sleep(1);
                        }
                        state->checking_snapshot=false;
                        require(state->deferred_cue_completion && !state->cue_completion_posted &&
                            g_cue_target_job && state->cue_target_job==g_cue_target_job &&
                            state->candidate_rows.empty() &&
                            state->cue_inspections.export_tsv({1})==pending_receipt);
                        const auto retained_completion=*state->deferred_cue_completion;
                        consume_external_cue_target_job(dialog,retained_completion.generation,
                            retained_completion.context_version,retained_completion.job,
                            !retained_completion.host_aborted);
                        require(state->deferred_cue_completion &&
                            state->deferred_cue_completion->host_aborted==retained_completion.host_aborted &&
                            state->cue_target_job==g_cue_target_job &&
                            state->candidate_rows.empty());
                        revalidate_workspace(*state,true);
                        require(!state->stale && state->cue_completion_posted &&
                            state->deferred_cue_completion);
                        require(drain_cue() && !state->deferred_cue_completion &&
                            !state->cue_completion_posted && state->cue_inspection_mode &&
                            state->candidate_source_index==1 &&
                            state->cue_inspections.epoch==original_epoch &&
                            state->cue_inspections.stage(1)==djmeta::CueQueueStage::RawOnly &&
                            state->view_order.empty() && ListView_GetItemCount(state->list)==0 &&
                            ListView_GetItemCount(state->metadata_list)==static_cast<int>(state->candidate_view_order.size()));
                        require(std::any_of(state->candidate_rows.begin(),state->candidate_rows.end(),[](const auto& row) {
                            return row.candidate.source_id=="cue-file:1" &&
                                row.state==djmeta::online::FieldReviewState::Blocked;
                        }));
                        require(std::any_of(state->candidate_rows.begin(),state->candidate_rows.end(),[](const auto& row) {
                            return djmeta::online::is_local_cue_inventory(row) &&
                                row.candidate.provider=="External CUE / structure" &&
                                row.original_values==std::vector<std::string>{"    INDEX 01 00:00:00"} &&
                                row.candidate.values.empty() &&
                                row.state==djmeta::online::FieldReviewState::Unchanged;
                        }));
                        const auto retained_result=state->cue_inspections.export_tsv({1});
                        const auto retained_rows=state->candidate_rows.size();
                        SendMessageW(dialog,kDeferredCueTargetDoneMessage,0,0);
                        consume_external_cue_target_job(dialog,retained_completion.generation,
                            retained_completion.context_version,retained_completion.job,
                            retained_completion.host_aborted);
                        require(!g_cue_target_job && state->candidate_rows.size()==retained_rows &&
                            state->cue_inspections.export_tsv({1})==retained_result);
                        // Native FILE activation during an already-running
                        // check must not consume the real inspected graph.
                        const auto cue_row_it=std::find_if(state->candidate_view_order.begin(),
                            state->candidate_view_order.end(),[&](std::size_t id) {
                                // Inventory FILE IDs are not navigation identities.
                                // Select the actual producer's stable link for FILE 1
                                // and physical source 0, not a display ordinal.
                                return state->candidate_rows.at(id).candidate.source_id==
                                    djmeta::cue_file_navigation_id(0,0) &&
                                    state->candidate_rows.at(id).reason=="cue_raw_routing_impact_not_final_approval";
                            });
                        require(cue_row_it!=state->candidate_view_order.end());
                        const int cue_row=static_cast<int>(cue_row_it-state->candidate_view_order.begin());
                        ListView_SetItemState(state->metadata_list,-1,0,LVIS_SELECTED|LVIS_FOCUSED);
                        ListView_SetItemState(state->metadata_list,cue_row,
                            LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);
                        const auto forward_receipt=state->cue_inspections.export_tsv({1});
                        const auto forward_context=state->online_context_version.current();
                        state->checking_snapshot=true;
                        NMITEMACTIVATE cue_activation{};
                        cue_activation.hdr={state->metadata_list,IDC_METADATA_LIST,NM_DBLCLK};
                        cue_activation.iItem=cue_row;
                        NMLVKEYDOWN cue_enter{};
                        cue_enter.hdr={state->metadata_list,IDC_METADATA_LIST,LVN_KEYDOWN};
                        cue_enter.wVKey=VK_RETURN;
                        SendMessageW(dialog,WM_NOTIFY,IDC_METADATA_LIST,reinterpret_cast<LPARAM>(&cue_activation));
                        require(read_control(dialog,IDC_BATCH_HINT)==kSourceValidationPending);
                        SendMessageW(dialog,WM_NOTIFY,IDC_METADATA_LIST,reinterpret_cast<LPARAM>(&cue_enter));
                        require(read_control(dialog,IDC_BATCH_HINT)==kSourceValidationPending &&
                            TabCtrl_GetCurSel(state->tabs)==0 && state->selected_track_index==1 &&
                            state->cue_inspection_mode && !g_cue_target_job &&
                            state->cue_inspections.export_tsv({1})==forward_receipt &&
                            state->online_context_version.matches(forward_context));
                        state->checking_snapshot=false;
                        // The same real FILE activation now succeeds.
                        SendMessageW(dialog,WM_NOTIFY,IDC_METADATA_LIST,reinterpret_cast<LPARAM>(&cue_activation));
                        require(!state->stale && TabCtrl_GetCurSel(state->tabs)==2 &&
                            selected_file_navigation_source(*state)==std::size_t{0} &&
                            state->cue_return && state->cue_return->source_index==1);
                        // Original Related CUE uses a fresh actual FILE
                        // receipt and the selected audio identity, not a row
                        // ordinal. Exercise decline, expired relationship and
                        // stable Yes on the same inspected physical graph.
                        const auto enter_file_navigation=[&] {
                            state->selected_track_index=0;
                            state->updating_track_selection=true;
                            restore_native_view_selection(state->metadata_track_list,state->track_view_order,{0},0);
                            state->updating_track_selection=false;
                            state->location_queue=djmeta::BatchLocationQueue::All;
                            TabCtrl_SetCurSel(state->tabs,2);
                            show_preview_page(dialog,*state,false,false);
                            refresh_file_location_projection(*state,current_batch_route_inputs(*state));
                            require(native_focus_verified_physical_source(state->list,state->view_order,
                                0,state->entries.size()).has_value());
                            stage_navigation_choice();
                        };
                        enter_file_navigation();
                        const auto related=related_cues_for_selected_file(*state);
                        require(related.size()==1 && related.front().carrier_source_row==1 &&
                            related.front().referenced_files==1);
                        const auto related_receipt=state->cue_inspections.receipts.at(1);
                        const auto related_before=state->cue_inspections.export_tsv({1});
                        const auto require_related_retained=[&] {
                            require(!state->stale && !g_cue_target_job &&
                                TabCtrl_GetCurSel(state->tabs)==2 && state->selected_track_index==0 &&
                                selected_file_navigation_source(*state)==std::size_t{0} &&
                                state->online_included_fields==std::vector<std::size_t>{0} &&
                                state->online_field_snapshot &&
                                djmeta::online::same_online_field_review_snapshot(
                                    retained_capture,*state->online_field_snapshot));
                        };
                        modal_review(L"Switch online preview source?",IDNO,[] {},[&] {
                            nav_command(41301);
                        });
                        require_related_retained();
                        require(state->cue_inspections.export_tsv({1})==related_before);
                        modal_review(L"Switch online preview source?",IDYES,[&] {
                            state->cue_inspections.receipts.erase(1);
                        },[&] {nav_command(41301);});
                        require_related_retained();
                        require(!state->cue_inspections.receipts.count(1));
                        state->cue_inspections.receipts.emplace(1,related_receipt);
                        modal_review(L"Switch online preview source?",IDYES,[] {},[&] {
                            nav_command(41301);
                        });
                        require_navigation_started();
                        require(drain_cue() && state->cue_inspection_mode &&
                            state->candidate_source_index==1 &&
                            state->cue_inspections.stage(1)==djmeta::CueQueueStage::RawOnly);
                        // Stable Back to CUE must also bind the saved carrier
                        // identity and launch real inspection after consent.
                        enter_file_navigation();
                        state->cue_return=PreviewState::CueReturnIdentity{1,
                            state->entries[1].observed_physical_key,state->entries[1].observed_source_guard};
                        modal_review(L"Switch online preview source?",IDYES,[] {},[&] {
                            nav_command(IDC_BATCH_BACK_TO_CUE);
                        });
                        require_navigation_started();
                        require(drain_cue() && state->cue_inspection_mode &&
                            state->candidate_source_index==1 &&
                            state->cue_inspections.stage(1)==djmeta::CueQueueStage::RawOnly);
                        state->location_queue=djmeta::BatchLocationQueue::CueRawOnly;
                        refresh_published_cue_location_projection(*state);
                        require(state->view_order==std::vector<std::size_t>{1} &&
                            ListView_GetItemCount(state->list)==1 &&
                            state->cue_inspections.epoch==original_epoch);
                        require(read_cue_raw_on_demand(cue_fixture_handle,cue_fixture_url).raw_text==cue_fixture_bytes &&
                            std::filesystem::last_write_time(cue_fixture_path)==cue_fixture_time &&
                            !std::filesystem::exists(destination_fixture/L"Album"));
                        // Actual clipboard Import -> Add source command in
                        // the original dialog, on the disposable physical
                        // source. Do not copy or reinterpret CUE evidence.
                        state->selected_track_index=0;
                        state->updating_track_selection=true;
                        restore_native_view_selection(state->metadata_track_list,state->track_view_order,{0},0);
                        state->updating_track_selection=false;
                        state->cue_inspection_mode=false;
                        state->cue_candidate_comparison_mode=false;
                        TabCtrl_SetCurSel(state->tabs,0);
                        show_preview_page(dialog,*state,true,true);
                        const auto original_before=metadata_from_file_info(state->entries[0].handle->get_info_ref()->info());
                        const auto history_before=state->preview_history.events().size();
                        const auto cue_before=state->cue_inspections.export_tsv({1});
                        const auto saved_field_policy=state->provider_preferences;
                        state->provider_preferences={};
                        native_copy_audit_text_to_clipboard(dialog,
                            L"@provider=discogs\n@id=track:1\nTITLE=First mix\nARTIST=Shared artist\nDATE@original=1998\n");
                        nav_command(IDC_METADATA_IMPORT_CANDIDATE);
                        require(state->candidate_rows.size()==2 &&
                            state->musicbrainz_detail_groups[0].size()==3 &&
                            state->candidate_rows[0].reason=="manual_pasted_candidate_group");
                        const auto select_pasted_group=[&] {
                            const auto found=std::find(state->candidate_view_order.begin(),
                                state->candidate_view_order.end(),std::size_t{0});
                            require(found!=state->candidate_view_order.end());
                            ListView_SetItemState(state->metadata_list,-1,0,LVIS_SELECTED|LVIS_FOCUSED);
                            ListView_SetItemState(state->metadata_list,
                                static_cast<int>(found-state->candidate_view_order.begin()),
                                LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);
                            refresh_musicbrainz_detail_rows(*state);
                        };
                        select_pasted_group();
                        require(manual_source_comparison_can_add(*state));
                        update_online_release_load_button(*state);
                        const HWND add_source_button=GetDlgItem(dialog,IDC_METADATA_MB_LOAD_RELEASE);
                        require(IsWindowVisible(add_source_button) &&
                            IsWindowEnabled(add_source_button) &&
                            read_control(dialog,IDC_METADATA_MB_LOAD_RELEASE)==L"Add pasted source");
                        // The local original group is never an append target.
                        const auto local_group=std::find(state->candidate_view_order.begin(),
                            state->candidate_view_order.end(),std::size_t{1});
                        require(local_group!=state->candidate_view_order.end());
                        ListView_SetItemState(state->metadata_list,-1,0,LVIS_SELECTED|LVIS_FOCUSED);
                        ListView_SetItemState(state->metadata_list,
                            static_cast<int>(local_group-state->candidate_view_order.begin()),
                            LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);
                        update_online_release_load_button(*state);
                        require(!IsWindowEnabled(add_source_button));
                        native_copy_audit_text_to_clipboard(dialog,
                            L"@provider=musicbrainz\n@id=recording:2\nTITLE=Second mix\nARTIST=Shared artist\nDATE@edition=1998\n");
                        nav_command(IDC_METADATA_MB_LOAD_RELEASE);
                        require(state->musicbrainz_detail_groups[0].size()==3 &&
                            read_control(dialog,IDC_BATCH_HINT).starts_with(L"Add pasted source blocked:"));
                        select_pasted_group();
                        update_online_release_load_button(*state);
                        require(IsWindowEnabled(add_source_button));
                        nav_command(IDC_METADATA_MB_LOAD_RELEASE);
                        select_pasted_group();
                        require(manual_source_comparison_group(*state,0) &&
                            state->musicbrainz_detail_groups[0].size()==6 &&
                            ListView_GetItemCount(state->musicbrainz_details)==6 &&
                            state->online_included_fields.empty() &&
                            !qualified_online_field_preview(*state));
                        const auto status_for_source=[&](std::size_t source) {
                            for(int i=0;i<ListView_GetItemCount(state->musicbrainz_details);++i) {
                                if(native_evidence_source_row(state->musicbrainz_details,i,6)==
                                        std::optional<std::size_t>{source}) {
                                    wchar_t status[512]{};
                                    ListView_GetItemText(state->musicbrainz_details,i,3,status,512);
                                    return std::wstring(status);
                                }
                            }
                            return std::wstring{};
                        };
                        require(status_for_source(0).find(L"Pasted values differ; identity unverified")!=std::wstring::npos &&
                            status_for_source(1).find(L"Pasted values agree; identity unverified")!=std::wstring::npos &&
                            status_for_source(2).find(L"Different scope/date meaning")!=std::wstring::npos);
                        const auto retained_sources=state->musicbrainz_detail_groups[0];
                        const auto retained_version=state->online_context_version.current();
                        // Same provider and malformed input must leave the
                        // already compared rows and physical/CUE plan intact.
                        for(const auto* malformed:{L"@provider=musicbrainz\n@id=recording:3\nTITLE=Duplicate\n",
                                                   L"@provider=deezer\nTITLE=Missing ID\n"}) {
                            native_copy_audit_text_to_clipboard(dialog,malformed);
                            nav_command(kManualCompareAddCommand);
                            require(state->musicbrainz_detail_groups[0].size()==retained_sources.size() &&
                                std::equal(retained_sources.begin(),retained_sources.end(),
                                    state->musicbrainz_detail_groups[0].begin(),
                                    djmeta::online::same_online_field_review_row) &&
                                state->online_context_version.matches(retained_version) &&
                                read_control(dialog,IDC_BATCH_HINT).starts_with(L"Add pasted source blocked:"));
                        }
                        state->provider_preferences=saved_field_policy;
                        require(metadata_from_file_info(state->entries[0].handle->get_info_ref()->info())==original_before &&
                            state->preview_history.events().size()==history_before &&
                            state->cue_inspections.export_tsv({1})==cue_before &&
                            !state->discogs_request && !state->musicbrainz_request && !state->beatport_public_request);
                        // Actual Inspect button and native inventory: malformed TRACK
                        // metadata stays raw, never Album / PERFORMER. Only disposable
                        // new sidecars are written to construct this read-only test.
                        unsigned scope_case=0;
                        for(const auto* bad_track:{"TRACK 00 AUDIO","TRACK 02",
                                "TRACK 02 AUDIO extra","TRACK 1000 AUDIO"}) {
                            const auto scope_path=copy_directory/(L"Synthetic-scope-"+
                                std::to_wstring(++scope_case)+L".cue");
                            const std::string scope_bytes=std::string(
                                "PERFORMER Album artist\nFILE \"Synthetic-review.wav\" WAVE\n"
                                "TRACK 01 AUDIO\nTITLE One\n")+bad_track+
                                "\nPERFORMER Wrong artist\nREM UNKNOWN Keep raw\n"
                                "TRACK 03 AUDIO\nTITLE Three\nPERFORMER Correct artist\n";
                            {std::ofstream out(scope_path,std::ios::binary);
                             out.write(scope_bytes.data(),static_cast<std::streamsize>(scope_bytes.size()));
                             require(out.good());}
                            const auto scope_time=std::filesystem::last_write_time(scope_path);
                            const auto scope_u8=scope_path.u8string();
                            const std::string scope_native(reinterpret_cast<const char*>(scope_u8.data()),scope_u8.size());
                            pfc::string8 scope_canonical;
                            filesystem::g_get_canonical_path(scope_native.c_str(),scope_canonical);
                            auto& scope_entry=state->entries[1];
                            metadb::get()->handle_create(scope_entry.handle,
                                make_playable_location(scope_canonical.c_str(),0));
                            scope_entry.input.source_path=scope_canonical.c_str();
                            scope_entry.input.physical_id=scope_entry.input.source_path;
                            const auto scope_observed=probe_host_file_readonly(scope_entry.input.source_path);
                            require(scope_observed.state==HostFileState::ExistingFile);
                            scope_entry.observed_physical_key=scope_observed.host_physical_key;
                            scope_entry.observed_source_guard=scope_observed.source_guard;
                            scope_entry.input.source_physical_key=scope_observed.host_physical_key;
                            scope_entry.input_fingerprint=djmeta::fingerprint(
                                metadata_from_file_info(scope_entry.handle->get_info_ref()->info()));
                            scope_entry.file_action_explicitly_staged=false;
                            state->selected_track_index=1;
                            state->metadata_focus=djmeta::MetadataFocus::All;
                            TabCtrl_SetCurSel(state->tabs,0);
                            show_preview_page(dialog,*state,true,true);
                            nav_command(IDC_METADATA_INSPECT_CUE);
                            require(!state->stale && !g_cue_target_job && state->cue_inspection_mode &&
                                state->candidate_source_index==1 && state->online_included_fields.empty());
                            bool raw_seen=false,album_seen=false,recovery_seen=false;
                            for(const auto& row:state->candidate_rows) {
                                if(row.original_values==std::vector<std::string>{"PERFORMER Wrong artist"}) {
                                    require(row.candidate.provider=="External CUE / structure" &&
                                        row.reason=="cue_inventory_unqualified" &&
                                        row.field.find(" / Raw line ")!=std::string::npos);
                                    raw_seen=true;
                                }
                                require(row.original_values!=std::vector<std::string>{"Wrong artist"});
                                if(row.field=="Album / PERFORMER") {
                                    require(row.original_values==std::vector<std::string>{"Album artist"});
                                    album_seen=true;
                                }
                                if(row.original_values==std::vector<std::string>{"Correct artist"})
                                    recovery_seen=true;
                            }
                            require(raw_seen && album_seen && recovery_seen &&
                                ListView_GetItemCount(state->metadata_list)>0 &&
                                read_cue_raw_on_demand(scope_entry.handle,scope_entry.input.source_path).raw_text==scope_bytes &&
                                std::filesystem::last_write_time(scope_path)==scope_time &&
                                !state->discogs_request && !state->musicbrainz_request && !state->beatport_public_request);
                            require(std::filesystem::remove(scope_path));
                        }
                    } catch(...) {
                        if(state->cue_target_job) state->cue_target_job->request_stop();
                        (void)drain_cue();
                        restore_fixture();
                        throw;
                    }
                    restore_fixture();
                }
                // Existing unrelated target must be reported, never
                // overwritten. Creating/removing this fixture is QA only.
                const auto target_folder=destination_fixture/L"Album"/L"Audio";
                require(std::filesystem::create_directories(target_folder));
                const auto target_file=target_folder/L"Reviewed mix.wav";
                const std::string target_marker="Synthetic existing destination";
                {std::ofstream out(target_file,std::ios::binary);
                 out.write(target_marker.data(),static_cast<std::streamsize>(target_marker.size()));
                 require(out.good());}
                const auto target_time=std::filesystem::last_write_time(target_file);
                inspect_literal("CUE_RAW_REFERENCE_BYTES_CHANGED","Audio\\Reviewed mix.wav","CUE_RAW_TARGET_EXISTS");
                require(cue_model.cue_inspections.counts({1}).literal_targets_blocked==1);
                {std::ifstream in(target_file,std::ios::binary);
                 require(std::string(std::istreambuf_iterator<char>(in),std::istreambuf_iterator<char>())==target_marker);}
                require(std::filesystem::last_write_time(target_file)==target_time);
                require(std::filesystem::remove(target_file));
                // A hardlink to the captured audio is a source alias, not a
                // normal overwrite. Runner temp and fixture share a volume.
                std::filesystem::create_hard_link(copy_path,target_file);
                inspect_literal("CUE_RAW_REFERENCE_BYTES_CHANGED","Audio\\Reviewed mix.wav","CUE_RAW_TARGET_SOURCE_ALIAS");
                require(std::filesystem::remove(target_file));
                inspect_literal("CUE_RAW_REFERENCE_BYTES_CHANGED","Audio\\Reviewed mix.wav");
                require(cue_model.cue_inspections.counts({1}).literal_targets_missing==1);
                // Both policies now really derive the complete relative
                // FILE graph from the same raw route and original CUE.
                // Classic's literal destination exists, modern's does not.
                cue_model.entries[0].input.raw_relative_path="Album/Audio/Artist: Mix?.wav";
                const auto sdk_classic_target=target_folder/L"Artist- Mix.wav";
                {std::ofstream out(sdk_classic_target,std::ios::binary);
                 out.write(target_marker.data(),static_cast<std::streamsize>(target_marker.size()));
                 require(out.good());}
                const auto sdk_classic_time=std::filesystem::last_write_time(sdk_classic_target);
                cue_model.table=djmeta::describe_batch_preview(current_batch_route_inputs(cue_model));
                std::vector<djmeta::online::FieldReviewRow> sdk_fields;
                append_external_cue_file_reference_evidence(cue_model,
                    cue_model.entries[1],inv,sdk_fields,raw.raw_text);
                const auto sdk_field=[&](std::string_view id) -> const djmeta::online::FieldReviewRow& {
                    const auto it=std::find_if(sdk_fields.begin(),sdk_fields.end(),[&](const auto& row) {
                        return row.candidate.source_id==id;
                    });
                    require(it!=sdk_fields.end() && it->state==djmeta::online::FieldReviewState::Blocked &&
                            it->candidate.values.size()==1);
                    return *it;
                };
                const auto sdk_punctuation=sdk_filename_variants("Artist: Mix?.wav");
                require(sdk_punctuation.valid_input && sdk_punctuation.classic=="Artist- Mix.wav" &&
                        sdk_punctuation.classic!=sdk_punctuation.modern);
                require(sdk_field("cue-sdk-classic-reference:1").candidate.values.front()=="Audio\\Artist- Mix.wav");
                require(sdk_field("cue-sdk-modern-reference:1").candidate.values.front()=="Audio\\"+sdk_punctuation.modern);
                require(sdk_field("cue-sdk-classic-summary").candidate.values.front().find("CUE_RAW_TARGET_EXISTS")!=std::string::npos &&
                        sdk_field("cue-sdk-modern-summary").candidate.values.front().find("CUE_RAW_TARGET_ALL_MISSING_STABLE")!=std::string::npos);
                require(cue_model.cue_inspections.stage(1)==djmeta::CueQueueStage::Blocked &&
                        cue_model.cue_inspections.export_tsv({1}).find("Artist- Mix")==std::string::npos);
                {std::ifstream in(sdk_classic_target,std::ios::binary);
                 require(std::string(std::istreambuf_iterator<char>(in),std::istreambuf_iterator<char>())==target_marker);}
                require(std::filesystem::last_write_time(sdk_classic_target)==sdk_classic_time);
                // Qualify the exact SDK modeless worker on the real host,
                // using owned data from the same disposable CUE fixture.
                auto qa_target_job=std::make_shared<ExternalCueTargetJob>();
                qa_target_job->work=prepare_external_cue_target_work(cue_model,
                    cue_model.entries[1],inv,{},raw.raw_text);
                auto qa_target_done=std::make_shared<std::atomic_bool>(false);
                auto qa_target_background=std::make_shared<std::atomic_bool>(false);
                auto qa_target_callback=threaded_process_callback_lambda::create({},
                    [qa_target_job,qa_target_background](threaded_process_status&,abort_callback& aborter) {
                        qa_target_background->store(!core_api::is_main_thread(),std::memory_order_release);
                        run_external_cue_target_job(*qa_target_job,aborter);
                    },
                    [qa_target_done](threaded_process_callback::ctx_t,bool aborted) {
                        if(!aborted) qa_target_done->store(true,std::memory_order_release);
                    });
                (void)threaded_process::g_run_modeless(qa_target_callback,
                    threaded_process::flag_silent,core_api::get_main_window(),"Studio original CUE worker QA");
                const auto qa_target_deadline=GetTickCount64()+10000;
                while(!qa_target_done->load(std::memory_order_acquire) &&
                      GetTickCount64()<qa_target_deadline) {
                    MSG qa_target_message{};
                    if(PeekMessageW(&qa_target_message,nullptr,0,0,PM_REMOVE)) {
                        if(qa_target_message.message==WM_QUIT) {
                            PostQuitMessage(static_cast<int>(qa_target_message.wParam));
                            break;
                        }
                        TranslateMessage(&qa_target_message);
                        DispatchMessageW(&qa_target_message);
                    } else Sleep(1);
                }
                if(!qa_target_done->load(std::memory_order_acquire))
                    qa_target_job->cancel->request_stop();
                require(qa_target_done->load(std::memory_order_acquire) &&
                    qa_target_background->load(std::memory_order_acquire) &&
                    qa_target_job->ready.load(std::memory_order_acquire) &&
                    qa_target_job->result.has_value() && qa_target_job->error.empty());
                require(qa_target_job->result->sdk_policies[0].target_code=="CUE_RAW_TARGET_EXISTS" &&
                    qa_target_job->result->sdk_policies[1].target_code=="CUE_RAW_TARGET_ALL_MISSING_STABLE");
                // The actual original HWND must ignore a completion from
                // a retired workspace generation, even with a valid result.
                require(!g_cue_target_job && !state->cue_target_job);
                const auto qa_live_candidate_count=state->candidate_rows.size();
                const auto qa_live_queue=state->cue_inspections.export_tsv(captured_cue_carriers(*state));
                g_cue_target_job=qa_target_job->cancel;
                consume_external_cue_target_job(dialog,state->workspace_generation+1,
                    state->online_context_version.current(),qa_target_job,false);
                require(!g_cue_target_job && !state->cue_target_job &&
                    state->candidate_rows.size()==qa_live_candidate_count &&
                    state->cue_inspections.export_tsv(captured_cue_carriers(*state))==qa_live_queue);
                require(external_cue_target_work_current(cue_model,qa_target_job->work));
                const auto qa_target_rows=finish_external_cue_target_work(
                    cue_model,qa_target_job->work,*qa_target_job->result);
                require(std::any_of(qa_target_rows.begin(),qa_target_rows.end(),[](const auto& row) {
                    return row.candidate.source_id=="cue-sdk-modern-summary" &&
                        row.candidate.values.front().find("CUE_RAW_TARGET_ALL_MISSING_STABLE")!=std::string::npos;
                }));
                // A captured worker must not be accepted after a route
                // change followed by Undo/restoration of the same text.
                auto qa_expired_work=prepare_external_cue_target_work(cue_model,
                    cue_model.entries[1],inv,{},raw.raw_text);
                const auto qa_prior_route=cue_model.entries[0].input.raw_relative_path;
                cue_model.entries[0].input.raw_relative_path="Album/Other.wav";
                cue_model.cue_inspections.observe(current_cue_plan_rows(
                    cue_model,current_batch_route_inputs(cue_model)));
                cue_model.entries[0].input.raw_relative_path=qa_prior_route;
                cue_model.cue_inspections.observe(current_cue_plan_rows(
                    cue_model,current_batch_route_inputs(cue_model)));
                require(!external_cue_target_work_current(cue_model,qa_expired_work));
                const auto qa_receipt_before=cue_model.cue_inspections.export_tsv({1});
                bool qa_expired_refused=false;
                try { (void)finish_external_cue_target_work(cue_model,qa_expired_work,*qa_target_job->result); }
                catch(const std::runtime_error&) { qa_expired_refused=true; }
                require(qa_expired_refused && cue_model.cue_inspections.export_tsv({1})==qa_receipt_before);
                // A cancelled SDK probe is exceptional, not a stable
                // Missing/Unqualified result that could enter a receipt.
                abort_callback_impl qa_aborted_probe;
                qa_aborted_probe.abort();
                bool qa_file_abort=false,qa_parent_abort=false;
                const auto qa_target_path=to_utf8(sdk_classic_target.native());
                try { (void)probe_host_file_readonly(qa_target_path,&qa_aborted_probe); }
                catch(const foobar2000_io::exception_aborted&) { qa_file_abort=true; }
                try { (void)probe_raw_destination_parent_chain_readonly(
                    qa_target_path,destination_root,&qa_aborted_probe); }
                catch(const foobar2000_io::exception_aborted&) { qa_parent_abort=true; }
                require(qa_file_abort && qa_parent_abort &&
                    std::filesystem::last_write_time(sdk_classic_target)==sdk_classic_time);
                ExternalCueTargetJob qa_cancelled_target_job;
                qa_cancelled_target_job.work=prepare_external_cue_target_work(cue_model,
                    cue_model.entries[1],inv,{},raw.raw_text);
                require(qa_cancelled_target_job.cancel->request_stop());
                run_external_cue_target_job(qa_cancelled_target_job,fb2k::noAbort);
                require(qa_cancelled_target_job.ready.load(std::memory_order_acquire) &&
                    !qa_cancelled_target_job.result.has_value() &&
                    cue_model.cue_inspections.export_tsv({1})==qa_receipt_before);
                // Exercise the same shared two-pass object used by the
                // real field producer. RAW/SDK and direct/FILE aliases of
                // an exact spelling share an observation; different names
                // and case variants are deliberately independent.
                const auto classic_native=to_utf8(sdk_classic_target.native());
                const auto modern_native=to_utf8((target_folder/from_utf8(sdk_punctuation.modern)).native());
                auto classic_slashes=classic_native;
                std::replace(classic_slashes.begin(),classic_slashes.end(),'\\','/');
                LiteralDestinationPass stable_pass;
                const auto& first=stable_pass.observe(classic_native,destination_root);
                const auto& duplicate=stable_pass.observe(classic_slashes,destination_root);
                const auto& modern_missing=stable_pass.observe(modern_native,destination_root);
                require(&first==&duplicate && first.qualified() &&
                    first.file.state==HostFileState::ExistingFile &&
                    modern_missing.qualified() && modern_missing.file.state==HostFileState::Missing &&
                    stable_pass.distinct_count()==2 && stable_pass.rechecked_count()==0);
                require(stable_pass.finish() && stable_pass.rechecked_count()==2);
                // The exact production target context is a value snapshot,
                // independent of subsequent edits to the live carrier.
                const auto detached_graph=capture_cue_destination_graph_context(
                    cue_model,cue_model.entries[1]);
                require(detached_graph.batch_size==cue_model.entries.size() &&
                    detached_graph.root==destination_root &&
                    detached_graph.source_keys.count(cue_model.entries[0].observed_physical_key)==1);
                const auto prior_graph_name=cue_model.entries[1].input.raw_relative_path;
                cue_model.entries[1].input.raw_relative_path="Other.cue";
                require(detached_graph.raw_name==prior_graph_name &&
                    detached_graph!=capture_cue_destination_graph_context(cue_model,cue_model.entries[1]));
                cue_model.entries[1].input.raw_relative_path=prior_graph_name;
                require(detached_graph==capture_cue_destination_graph_context(cue_model,cue_model.entries[1]));
                // Cancellation must refuse first I/O and prevent publication
                // of a previously observed but unfinished graph.
                std::stop_source pre_cancelled_graph;
                LiteralDestinationPass pre_cancelled_pass(pre_cancelled_graph.get_token());
                require(pre_cancelled_graph.request_stop());
                bool pre_cancel_refused=false;
                try { (void)pre_cancelled_pass.observe(classic_native,destination_root); }
                catch(const std::runtime_error&) { pre_cancel_refused=true; }
                require(pre_cancel_refused && pre_cancelled_pass.distinct_count()==0);
                std::stop_source between_pass_cancel;
                LiteralDestinationPass cancelled_pass(between_pass_cancel.get_token());
                require(cancelled_pass.observe(classic_native,destination_root).qualified());
                require(between_pass_cancel.request_stop());
                bool finish_cancel_refused=false,evidence_cancel_refused=false;
                try { (void)cancelled_pass.finish(); }
                catch(const std::runtime_error&) { finish_cancel_refused=true; }
                try { (void)cancelled_pass.evidence({classic_native,destination_root}); }
                catch(const std::runtime_error&) { evidence_cancel_refused=true; }
                require(finish_cancel_refused && evidence_cancel_refused &&
                    cancelled_pass.rechecked_count()==0);
                // Even a finished pass cannot be consumed after cancellation.
                std::stop_source publication_cancel;
                LiteralDestinationPass publication_pass(publication_cancel.get_token());
                require(publication_pass.observe(classic_native,destination_root).qualified() &&
                    publication_pass.finish());
                require(publication_cancel.request_stop());
                bool publication_refused=false;
                try { (void)publication_pass.evidence({classic_native,destination_root}); }
                catch(const std::runtime_error&) { publication_refused=true; }
                require(publication_refused && publication_pass.rechecked_count()==1);
                require(std::filesystem::last_write_time(sdk_classic_target)==sdk_classic_time);
                // Mutate only the disposable target after both policies'
                // first pass; a shared second pass must refuse the graph.
                LiteralDestinationPass changed_pass;
                require(changed_pass.observe(classic_native,destination_root).qualified());
                require(changed_pass.observe(modern_native,destination_root).qualified());
                require(std::filesystem::remove(sdk_classic_target));
                require(!changed_pass.finish() && changed_pass.distinct_count()==2 &&
                    changed_pass.rechecked_count()==2);
                bool late_refused=false;
                try { (void)changed_pass.observe(classic_native,destination_root); }
                catch(const std::logic_error&) { late_refused=true; }
                require(late_refused);
                cue_model.entries[0].input.raw_relative_path="Album/Audio/Reviewed mix.wav";
                // An absent selected root cannot be treated as a merely
                // absent child target, nor may the inspector create it.
                const auto missing_root=destination_fixture/L"Absent root";
                const auto missing_u8=missing_root.u8string();
                const std::string absent(reinterpret_cast<const char*>(missing_u8.data()),missing_u8.size());
                cue_model.entries[0].input.destination_root=absent;
                cue_model.entries[1].input.destination_root=absent;
                inspect_literal("CUE_RAW_REFERENCE_BYTES_CHANGED","Audio\\Reviewed mix.wav","CUE_RAW_TARGET_HOST_UNQUALIFIED");
                require(!std::filesystem::exists(missing_root));
                require(read_cue_raw_on_demand(cue_fixture_handle,cue_fixture_url).raw_text==cue_fixture_bytes &&
                    std::filesystem::last_write_time(cue_fixture_path)==cue_fixture_time);
            }
            std::ifstream bulk_readback(copy_path,std::ios::binary);
            require(std::string(std::istreambuf_iterator<char>(bulk_readback),std::istreambuf_iterator<char>())==copy_wave);

        }
        TabCtrl_SetCurSel(state->tabs,1);
        show_preview_page(dialog,*state,true,false);
        update_metadata_table(*state);
        assert_display(current_unified_preview_decision(*state,state->entries.size()));
    } catch (...) {
        state->table.raw_collision_items=saved_collisions;
        TabCtrl_SetCurSel(state->tabs,before_tab);
        show_preview_page(dialog,*state,before_metadata,false);
        throw;
    }
    state->table.raw_collision_items=saved_collisions;
    TabCtrl_SetCurSel(state->tabs,before_tab);
    show_preview_page(dialog,*state,before_metadata,false);
}
