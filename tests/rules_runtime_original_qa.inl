// Included only in the disposable original-host QA build.
void run_native_shared_rules_reader_original_qa() {
    wchar_t directory[MAX_PATH]{},path[MAX_PATH]{};
    const DWORD length=GetTempPathW(MAX_PATH,directory);
    if(!length || length>=MAX_PATH || !GetTempFileNameW(directory,L"mms",0,path))
        throw std::runtime_error("Cannot create disposable rules reader fixture.");
    struct RemoveFixture {
        const wchar_t* path;
        ~RemoveFixture() { DeleteFileW(path); }
    } remove_fixture{path};
    const std::string payload=R"({"schema_version":1,"ruleset_id":"qa","revision":"r","rules":[]})";
    {
        HANDLE writer=CreateFileW(path,GENERIC_WRITE,0,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_TEMPORARY,nullptr);
        if(writer==INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot open rules reader fixture.");
        struct CloseFixtureWriter { HANDLE value; ~CloseFixtureWriter(){CloseHandle(value);} } close_writer{writer};
        DWORD written=0;
        if(!WriteFile(writer,payload.data(),static_cast<DWORD>(payload.size()),&written,nullptr) || written!=payload.size())
            throw std::runtime_error("Cannot populate rules reader fixture.");
    }
    struct RestoreReadFailure {
        bool saved=qa_fail_rules_read_allocation;
        ~RestoreReadFailure() { qa_fail_rules_read_allocation=saved; }
    } restore;
    const auto require_closed=[] {
        DWORD flags=0;
        SetLastError(ERROR_SUCCESS);
        if(GetHandleInformation(qa_rules_read_handle,&flags) || GetLastError()!=ERROR_INVALID_HANDLE)
            throw std::runtime_error("Original rules reader leaked its file handle.");
    };
    std::string text;
    if(!read_shared_rules_file(path,text) || text!=payload)
        throw std::runtime_error("Original rules reader changed fixture bytes.");
    require_closed();
    for(int pass=0;pass<8;++pass) {
        text="retained output";
        qa_fail_rules_read_allocation=true;
        bool refused=false;
        try {(void)read_shared_rules_file(path,text);}
        catch(const std::bad_alloc&) {refused=true;}
        qa_fail_rules_read_allocation=false;
        if(!refused || text!="retained output") throw std::runtime_error("Rules read failure changed output.");
        require_closed();
        if(!read_shared_rules_file(path,text) || text!=payload) throw std::runtime_error("Rules reader did not recover.");
        require_closed();
    }
    {
        struct ResetLength { ~ResetLength() { qa_rules_expect_extra_byte=false; } } reset;
        qa_rules_expect_extra_byte=true;
        text="previous rules";
        bool refused=false;
        try { (void)read_shared_rules_file(path,text); }
        catch(const std::runtime_error&) { refused=true; }
        if(!refused || text!="previous rules") throw std::runtime_error("Short rules read published partial data.");
        require_closed();
    }
    if(!read_shared_rules_file(path,text) || text!=payload) throw std::runtime_error("Short read recovery failed.");
    require_closed();
    if(roaming_rules_path().empty()) throw std::runtime_error("Rules path resolution returned empty.");
    if(!DeleteFileW(path)) throw std::runtime_error("Rules fixture retained an open handle.");
    text="absent output";
    if(read_shared_rules_file(path,text) || text!="absent output")
        throw std::runtime_error("Absent rules file changed reader contract.");
}
