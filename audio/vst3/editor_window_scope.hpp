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
    static constexpr const wchar_t* shared_property=L"FLAMORIS.Cantabile.Editor.LocalShare";
private:
    HWND editor{},consent{};DWORD thread=GetCurrentThreadId();fs::path binary;
    std::set<Signature> view_classes;std::map<Signature,bool> origins;
    struct Grant { DWORD thread{};ULONG_PTR nonce{};Signature signature; };
    std::map<HWND,Grant> shared;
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
public:
    EditorWindowScope(HWND frame,const fs::path& plugin):editor(frame),binary(fs::absolute(plugin)){
        // Mirrors the x64 VST3 SDK bundle layout; no fallback to another module.
        if(fs::is_directory(binary))binary=binary/"Contents"/"x86_64-win"/binary.filename();
    }
    void refresh(){
        auto now=std::chrono::steady_clock::now();if(now-refreshed<std::chrono::milliseconds(250))return;refreshed=now;
        view_classes.clear();inspected=0;EnumChildWindows(editor,child,reinterpret_cast<LPARAM>(this));
        std::erase_if(shared,[&](const auto& p){return !shared_root(p.first);});}
    void set_consent(HWND h){consent=h;}
    bool shared_root(HWND root)const{
        auto it=shared.find(root);if(it==shared.end())return false;DWORD pid=0;auto tid=GetWindowThreadProcessId(root,&pid);
        return IsWindow(root)&&pid==GetCurrentProcessId()&&tid==it->second.thread&&signature(root)==it->second.signature&&
            reinterpret_cast<ULONG_PTR>(GetPropW(root,shared_property))==it->second.nonce;
    }
    bool plugin_popup(HWND root)const{
        DWORD pid=0;auto tid=GetWindowThreadProcessId(root,&pid);
        return root&&root!=editor&&IsWindow(root)&&pid==GetCurrentProcessId()&&tid==thread&&view_classes.contains(signature(root));
    }
    bool allowed(HWND h)const{
        DWORD pid=0;auto tid=GetWindowThreadProcessId(h,&pid);if(!IsWindow(h)||pid!=GetCurrentProcessId())return false;
        HWND root=GetAncestor(h,GA_ROOT);
        if(consent&&(root==consent||GetAncestor(h,GA_ROOTOWNER)==consent))return false;
        if(shared_root(root))return true;
        if(tid!=thread)return false;
        if(h==editor||GetAncestor(h,GA_ROOTOWNER)==editor)return true;
        if(plugin_popup(root))return true;
        wchar_t cls[32]{};GetClassNameW(h,cls,32);GUITHREADINFO gui{sizeof(gui)};
        return std::wstring(cls)==L"#32768"&&GetGUIThreadInfo(tid,&gui)&&gui.hwndMenuOwner&&
            (gui.hwndMenuOwner==editor||GetAncestor(gui.hwndMenuOwner,GA_ROOTOWNER)==editor);
    }
    bool grant(HWND h,DWORD tid,ULONG_PTR nonce,Signature sig){
        DWORD pid=0;auto current=GetWindowThreadProcessId(h,&pid);
        if(shared.size()>=16||!IsWindow(h)||!IsWindowVisible(h)||pid!=GetCurrentProcessId()||current!=tid||signature(h)!=sig||
            reinterpret_cast<ULONG_PTR>(GetPropW(h,shared_property))!=nonce)return false;
        shared[h]={tid,nonce,sig};return true;
    }
    std::vector<HWND> roots()const{std::vector<HWND> result;for(const auto& [h,g]:shared)if(shared_root(h))result.push_back(h);return result;}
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
