// SPDX-License-Identifier: Apache-2.0
// Native window provenance for one isolated VST editor. Never a desktop allowlist.
#pragma once
#include <tuple>
#ifdef _WIN32
class EditorWindowScope {
public:
    struct Signature {
        ULONG_PTR atom{},module{},procedure{};
        bool operator==(const Signature&)const=default;
        bool operator<(const Signature& v)const{return std::tie(atom,module,procedure)<std::tie(v.atom,v.module,v.procedure);}
    };
    static Signature signature(HWND h){return {static_cast<ULONG_PTR>(GetClassLongPtrW(h,GCW_ATOM)),
        static_cast<ULONG_PTR>(GetClassLongPtrW(h,GCLP_HMODULE)),static_cast<ULONG_PTR>(GetClassLongPtrW(h,GCLP_WNDPROC))};}
    static constexpr const wchar_t* dialog_property=L"FLAMORIS.Cantabile.Editor.FileDialog";
private:
    HWND editor{};DWORD thread=GetCurrentThreadId();fs::path binary;
    std::set<Signature> view_classes;std::map<Signature,bool> origins;
    struct Grant { DWORD thread{};ULONG_PTR nonce{};Signature signature; };
    std::map<HWND,Grant> dialogs;
    std::set<HWND> dialogs_before_input;
    ULONG_PTR dialog_sequence=0;
    std::chrono::steady_clock::time_point input_deadline{};
    bool input_consumed=true;
    std::size_t inspected=0;
    std::chrono::steady_clock::time_point refreshed{};
    bool plugin_class(Signature s){
        if(auto found=origins.find(s);found!=origins.end())return found->second;
        HMODULE code=nullptr;bool trusted=false;
        if(s.module&&s.procedure&&GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(s.procedure),&code)&&reinterpret_cast<ULONG_PTR>(code)==s.module){
            std::array<wchar_t,32768> path{};auto n=GetModuleFileNameW(code,path.data(),static_cast<DWORD>(path.size()));
            std::error_code ec;if(n&&n<path.size())trusted=fs::equivalent(binary,fs::path(path.data()),ec)&&!ec;
        }
        if(origins.size()<128)origins[s]=trusted;return trusted;
    }
    static BOOL CALLBACK child(HWND h,LPARAM value){
        auto& self=*reinterpret_cast<EditorWindowScope*>(value);if(++self.inspected>512)return FALSE;
        DWORD pid=0;auto tid=GetWindowThreadProcessId(h,&pid);
        if(pid==GetCurrentProcessId()&&tid==self.thread&&GetAncestor(h,GA_ROOT)==self.editor){
            auto sig=signature(h);if(self.plugin_class(sig))self.view_classes.insert(sig);
        }
        return TRUE;
    }
    struct DialogSnapshot { std::vector<HWND> windows;bool overflow=false; };
    static BOOL CALLBACK collect_dialog(HWND h,LPARAM value){
        DWORD pid=0;GetWindowThreadProcessId(h,&pid);if(pid!=GetCurrentProcessId())return TRUE;
        wchar_t name[32]{};GetClassNameW(h,name,32);
        if(std::wstring(name)!=L"#32770"||GetAncestor(h,GA_ROOT)!=h)return TRUE;
        auto& found=*reinterpret_cast<DialogSnapshot*>(value);
        if(found.windows.size()>=64){found.overflow=true;return FALSE;}
        found.windows.push_back(h);return TRUE;
    }
    struct FileProbe { HWND root{};int inspected=0;bool shell=false,edit=false,button=false; };
    static BOOL CALLBACK file_child(HWND h,LPARAM value){
        auto& p=*reinterpret_cast<FileProbe*>(value);if(++p.inspected>256)return FALSE;
        DWORD pid=0;GetWindowThreadProcessId(h,&pid);
        if(pid!=GetCurrentProcessId()||GetAncestor(h,GA_ROOT)!=p.root)return TRUE;
        wchar_t name[128]{};GetClassNameW(h,name,128);std::wstring cls(name);
        p.shell|=cls==L"SHELLDLL_DefView";p.edit|=cls==L"Edit"||cls==L"EDIT";p.button|=cls==L"Button"||cls==L"BUTTON";
        return TRUE;
    }
    static bool file_dialog(HWND h){
        FileProbe probe{h};EnumChildWindows(h,file_child,reinterpret_cast<LPARAM>(&probe));
        return probe.inspected<=256&&probe.shell&&probe.edit&&probe.button;
    }
public:
    EditorWindowScope(HWND frame,const fs::path& plugin):editor(frame),binary(fs::absolute(plugin)){
        // Mirrors the x64 VST3 SDK bundle layout; no fallback to another module.
        if(fs::is_directory(binary))binary=binary/"Contents"/"x86_64-win"/binary.filename();
    }
    void refresh(){
        auto now=std::chrono::steady_clock::now();if(now-refreshed<std::chrono::milliseconds(250))return;refreshed=now;
        view_classes.clear();inspected=0;EnumChildWindows(editor,child,reinterpret_cast<LPARAM>(this));
        std::erase_if(dialogs,[&](const auto& p){return !automatic_root(p.first);});
        if(input_consumed||now>input_deadline||dialogs.size()>=16)return;
        DialogSnapshot snapshot;EnumWindows(collect_dialog,reinterpret_cast<LPARAM>(&snapshot));
        if(snapshot.overflow)return;
        std::vector<HWND> candidates;
        for(auto h:snapshot.windows)if(!dialogs_before_input.contains(h)&&IsWindowVisible(h)&&IsWindowEnabled(h)&&!allowed(h)&&file_dialog(h))candidates.push_back(h);
        if(candidates.size()!=1)return; // Ambiguous or incomplete native dialogs fail closed.
        HWND h=candidates.front();DWORD pid=0;auto tid=GetWindowThreadProcessId(h,&pid);auto sig=signature(h);
        if(pid!=GetCurrentProcessId()||!IsWindowVisible(h)||!tid)return;
        auto nonce=++dialog_sequence;
        if(SetPropW(h,dialog_property,reinterpret_cast<HANDLE>(nonce))){dialogs[h]={tid,nonce,sig};input_consumed=true;}
    }
    void begin_input(HWND source){
        input_consumed=true;dialogs_before_input.clear();if(!allowed(source))return;
        DialogSnapshot snapshot;EnumWindows(collect_dialog,reinterpret_cast<LPARAM>(&snapshot));if(snapshot.overflow)return;
        dialogs_before_input.insert(snapshot.windows.begin(),snapshot.windows.end());
        input_deadline=std::chrono::steady_clock::now()+std::chrono::seconds(15);input_consumed=false;
    }
    void cancel_pending_input(){input_consumed=true;dialogs_before_input.clear();}
    bool automatic_root(HWND root)const{
        auto it=dialogs.find(root);if(it==dialogs.end())return false;DWORD pid=0;auto tid=GetWindowThreadProcessId(root,&pid);
        return IsWindow(root)&&pid==GetCurrentProcessId()&&tid==it->second.thread&&signature(root)==it->second.signature&&
            reinterpret_cast<ULONG_PTR>(GetPropW(root,dialog_property))==it->second.nonce;
    }
    bool automatic_family(HWND root)const{
        for(int depth=0;root&&depth<32;++depth){
            DWORD pid=0;GetWindowThreadProcessId(root,&pid);if(pid!=GetCurrentProcessId())return false;
            if(automatic_root(root))return true;root=GetWindow(root,GW_OWNER);
        }
        return false;
    }
    bool plugin_popup(HWND root)const{
        DWORD pid=0;auto tid=GetWindowThreadProcessId(root,&pid);
        return root&&root!=editor&&IsWindow(root)&&pid==GetCurrentProcessId()&&tid==thread&&view_classes.contains(signature(root));
    }
    bool allowed(HWND h)const{
        DWORD pid=0;auto tid=GetWindowThreadProcessId(h,&pid);if(!IsWindow(h)||pid!=GetCurrentProcessId())return false;
        HWND root=GetAncestor(h,GA_ROOT);
        if(automatic_family(root))return true;
        if(tid!=thread)return false;
        if(h==editor||GetAncestor(h,GA_ROOTOWNER)==editor)return true;
        if(plugin_popup(root))return true;
        wchar_t cls[32]{};GetClassNameW(h,cls,32);GUITHREADINFO gui{sizeof(gui)};
        return std::wstring(cls)==L"#32768"&&GetGUIThreadInfo(tid,&gui)&&gui.hwndMenuOwner&&
            (gui.hwndMenuOwner==editor||GetAncestor(gui.hwndMenuOwner,GA_ROOTOWNER)==editor);
    }
};

// Join only the already-authorized target's input queue, never the foreground/desktop queue.
class EditorInputThread {
    DWORD caller=GetCurrentThreadId(),target=0;bool joined=false;
public:
    explicit EditorInputThread(HWND window){
        DWORD pid=0;target=GetWindowThreadProcessId(window,&pid);
        if(!target||pid!=GetCurrentProcessId())fail("EDITOR_TARGET_LOST","Editor input thread unavailable");
        if(target!=caller){joined=AttachThreadInput(caller,target,TRUE)!=FALSE;
            if(!joined)fail("EDITOR_TARGET_LOST","Cannot join the authorized window input queue");}
    }
    ~EditorInputThread(){if(joined)AttachThreadInput(caller,target,FALSE);}
};
#endif
