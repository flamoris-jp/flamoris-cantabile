// SPDX-License-Identifier: Apache-2.0
// Persistent, worker-owned VST3 editor. File RPC stays inside the private host workspace.
#include "editor_input.hpp"
#include <deque>
#include "editor_window_scope.hpp"

#ifdef _WIN32
class EditorHandler final : public IComponentHandler {
    std::mutex gate;
    std::map<ParamID,ParamValue> pending;
public:
    DECLARE_FUNKNOWN_METHODS
    EditorHandler(){FUNKNOWN_CTOR}
    ~EditorHandler(){FUNKNOWN_DTOR}
    tresult PLUGIN_API beginEdit(ParamID)override{return kResultOk;}
    tresult PLUGIN_API endEdit(ParamID)override{return kResultOk;}
    tresult PLUGIN_API performEdit(ParamID id,ParamValue v)override{
        if(!std::isfinite(v)||v<0||v>1)return kInvalidArgument;
        std::lock_guard lock(gate);if(pending.size()>=16384&&!pending.contains(id))return kOutOfMemory;
        pending[id]=v;return kResultOk;
    }
    tresult PLUGIN_API restartComponent(int32 flags)override{std::lock_guard lock(gate);restart|=flags;return kResultOk;}
    int32 restart=0;
    std::pair<std::map<ParamID,ParamValue>,int32> take(){std::lock_guard lock(gate);auto values=std::move(pending);pending.clear();int32 flags=restart;restart=0;return {std::move(values),flags};}
};
IMPLEMENT_FUNKNOWN_METHODS(EditorHandler,IComponentHandler,IComponentHandler::iid)

class EditorIdle {
    PlugProvider& provider;
    EditorHandler& handler;
    FUnknownPtr<IAudioProcessor> processor;
    bool active=false, processing=false;
    std::array<float,block_size> left{},right{};
    std::array<float*,2> samples{left.data(),right.data()};
    std::vector<AudioBusBuffers> inputs,outputs;
    EventList inputs_events{1},events{8192};
    ProcessContext context{};
public:
    EditorIdle(PlugProvider& p,EditorHandler& h):provider(p),handler(h),processor(p.getComponentPtr()) {}
    ~EditorIdle(){ stop(); }
    void start() {
        auto c=provider.getComponentPtr();
        if(!processor || c->getBusCount(kAudio,kOutput)<1) fail("VST_UNSUPPORTED","Editor requires an audio processor");
        BusInfo info{}; check(c->getBusInfo(kAudio,kOutput,0,info),"Main output unavailable");
        if(info.channelCount<1 || info.channelCount>2) fail("VST_UNSUPPORTED","Unsupported main output");
        int ni=c->getBusCount(kAudio,kInput),no=c->getBusCount(kAudio,kOutput);
        if(ni<0 || ni>64 || no>64) fail("VST_UNSUPPORTED","Too many audio buses");
        inputs.resize(ni); outputs.resize(no);
        for(int i=0;i<ni;++i)c->activateBus(kAudio,kInput,i,false);
        for(int i=1;i<no;++i)c->activateBus(kAudio,kOutput,i,false);
        check(c->activateBus(kAudio,kOutput,0,true),"Main output unavailable");
        if(c->getBusCount(kEvent,kInput)>0)c->activateBus(kEvent,kInput,0,true);
        outputs[0].numChannels=info.channelCount; outputs[0].channelBuffers32=samples.data();
        ProcessSetup setup{kRealtime,kSample32,block_size,sample_rate};
        check(processor->setupProcessing(setup),"Editor processing unavailable");
        check(c->setActive(true),"Editor activation failed"); active=true;
        auto result=processor->setProcessing(true); if(result!=kNotImplemented)check(result,"Editor processing failed");
        processing=result==kResultOk;
        context.sampleRate=sample_rate; context.tempo=120;context.timeSigNumerator=4;context.timeSigDenominator=4;
        context.state=ProcessContext::kTempoValid|ProcessContext::kTimeSigValid|ProcessContext::kContTimeValid;
    }
    void stop(){ if(processing){processor->setProcessing(false);processing=false;}if(active){provider.getComponentPtr()->setActive(false);active=false;} }
    void tick(){
        if(!active)return;
        auto [values,flags]=handler.take();
        if(flags&kIoChanged){stop();start();}
        ParameterChanges parameters;
        for(auto [id,v]:values){int32 i=0;auto q=parameters.addParameterData(id,i);if(q)q->addPoint(0,v,i);}
        events.clear(); left.fill(0);right.fill(0);
        ProcessData data{};data.processMode=kRealtime;data.symbolicSampleSize=kSample32;data.numSamples=block_size;
        data.numInputs=static_cast<int32>(inputs.size());data.numOutputs=static_cast<int32>(outputs.size());
        data.inputs=inputs.data();data.outputs=outputs.data();data.inputEvents=&inputs_events;data.outputEvents=&events;data.processContext=&context;
        data.inputParameterChanges=&parameters;
        check(processor->process(data),"Editor idle processing failed");context.continousTimeSamples+=block_size;
    }
};

class VisibleVstEditor {
    const Options& options; PlugProvider& provider;
    IPtr<IPlugView> view; IPtr<KontaktFrame> frame;
    IPtr<EditorHandler> handler=owned(new EditorHandler);
    EditorIdle idle;
    bool attached=false,closed=false,busy=false;
    std::uint64_t next_window=0,last_sequence=0;
    struct Window { HWND hwnd{}; std::string id; ULONG_PTR identity{}; };
    std::map<HWND,Window> windows;
    std::unique_ptr<EditorWindowScope> window_scope;
    std::map<std::string,HWND> diagnostic_targets;
    std::uint64_t diagnostic_sequence=0,share_sequence=0;
    Clock::time_point diagnostic_time{},consent_time{};
    HWND consent_window{},share_candidate{};DWORD share_thread=0;ULONG_PTR share_nonce=0;
    EditorWindowScope::Signature share_signature;
    std::string share_status="none";
    struct Input { HWND hwnd{};UINT message{};WPARAM wparam{};LPARAM lparam{};int key=0;bool down=false;bool focused=false; };
    std::deque<Input> queue;
    std::map<int,HWND> held;
    std::map<UINT,HWND> mouse_held;
    HWND input_window{};std::string input_geometry;ULONG_PTR input_identity=0;
    BYTE keyboard[256]{};
    std::string input_error;
    // Metadata only: never retain key values, text, coordinates or window titles.
    json input_trace=json::array();
    Clock::time_point started=Clock::now(),last_input=Clock::now();
    fs::path root;
    static constexpr const wchar_t* identity_property=L"FLAMORIS.Cantabile.Editor.Window";
    static LRESULT CALLBACK window_proc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp){
        if(msg==WM_NCCREATE){auto c=reinterpret_cast<CREATESTRUCTW*>(lp);SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(c->lpCreateParams));}
        auto self=reinterpret_cast<VisibleVstEditor*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
        if(self){
            if(msg==WM_CLOSE){self->closed=true;self->release();return 0;}
            if(msg==WM_TIMER){self->pump();return 0;}
        }
        return DefWindowProcW(hwnd,msg,wp,lp);
    }
    bool owns(HWND h)const{return window_scope&&window_scope->allowed(h);}
    static LRESULT CALLBACK consent_proc(HWND h,UINT message,WPARAM wp,LPARAM lp){
        if(message==WM_NCCREATE)SetWindowLongPtrW(h,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
        auto self=reinterpret_cast<VisibleVstEditor*>(GetWindowLongPtrW(h,GWLP_USERDATA));
        if(self){
            if(message==WM_COMMAND&&(LOWORD(wp)==101||LOWORD(wp)==102)){self->finish_consent(LOWORD(wp)==101);return 0;}
            if(message==WM_CLOSE){self->finish_consent(false);return 0;}
        }
        return DefWindowProcW(h,message,wp,lp);
    }
    void finish_consent(bool accepted){
        if(!consent_window)return;
        bool granted=accepted&&window_scope->grant(share_candidate,share_thread,share_nonce,share_signature);
        share_status=granted?"accepted":accepted?"target_lost":"cancelled";
        if(!granted&&reinterpret_cast<ULONG_PTR>(GetPropW(share_candidate,EditorWindowScope::shared_property))==share_nonce)
            RemovePropW(share_candidate,EditorWindowScope::shared_property);
        HWND h=consent_window;consent_window=nullptr;window_scope->set_consent(nullptr);
        DestroyWindow(h);EnableWindow(frame->window,TRUE);
    }
    void request_share(const json& action){
        if(consent_window)fail("EDITOR_BUSY","Finish the local window sharing request");
        auto snapshot=action.at("snapshot_id").get<std::string>();auto id=action.at("candidate_id").get<std::string>();
        auto found=diagnostic_targets.find(id);
        if(snapshot!=std::to_string(diagnostic_sequence)||Clock::now()-diagnostic_time>std::chrono::seconds(30)||found==diagnostic_targets.end())
            fail("EDITOR_STALE_FRAME","List window diagnostics again before requesting local sharing");
        HWND candidate=found->second;DWORD pid=0;auto tid=GetWindowThreadProcessId(candidate,&pid);
        if(!IsWindow(candidate)||!IsWindowVisible(candidate)||pid!=GetCurrentProcessId()||GetAncestor(candidate,GA_ROOT)!=candidate||owns(candidate))
            fail("EDITOR_TARGET_LOST","Local sharing candidate unavailable");
        auto nonce=static_cast<ULONG_PTR>(++share_sequence);
        if(!SetPropW(candidate,EditorWindowScope::shared_property,reinterpret_cast<HANDLE>(nonce)))fail("EDITOR_TARGET_LOST","Cannot identify sharing candidate");
        share_candidate=candidate;share_thread=tid;share_nonce=nonce;share_signature=EditorWindowScope::signature(candidate);
        WNDCLASSW cls{};cls.hInstance=GetModuleHandleW(nullptr);cls.lpfnWndProc=consent_proc;cls.lpszClassName=L"CantabileVstWindowShareConsent";
        if(!RegisterClassW(&cls)&&GetLastError()!=ERROR_CLASS_ALREADY_EXISTS)fail("EDITOR_UNAVAILABLE","Local sharing UI unavailable");
        RECT position{};GetWindowRect(frame->window,&position);
        consent_window=CreateWindowExW(WS_EX_DLGMODALFRAME,cls.lpszClassName,L"Share this VST window with AI",WS_CAPTION|WS_SYSMENU,
            position.left+100,position.top+100,540,240,frame->window,nullptr,cls.hInstance,this);
        if(!consent_window)fail("EDITOR_UNAVAILABLE","Local sharing UI unavailable");
        window_scope->set_consent(consent_window);
        // Candidate title is local-only. It never enters diagnostics, MCP, logs or a project.
        wchar_t title[160]{};DWORD_PTR ignored=0;SendMessageTimeoutW(candidate,WM_GETTEXT,160,reinterpret_cast<LPARAM>(title),SMTO_ABORTIFHUNG,200,&ignored);
        std::wstring label=L"Confirm this window belongs to the current VST plugin.\r\nShare only this window until it closes.\r\n\r\n";label+=title;
        CreateWindowExW(0,L"STATIC",label.c_str(),WS_CHILD|WS_VISIBLE,18,18,490,120,consent_window,nullptr,cls.hInstance,nullptr);
        CreateWindowExW(0,L"BUTTON",L"Share this window",WS_CHILD|WS_VISIBLE|WS_TABSTOP,185,155,150,32,consent_window,reinterpret_cast<HMENU>(101),cls.hInstance,nullptr);
        CreateWindowExW(0,L"BUTTON",L"Cancel",WS_CHILD|WS_VISIBLE|WS_TABSTOP,350,155,130,32,consent_window,reinterpret_cast<HMENU>(102),cls.hInstance,nullptr);
        share_status="pending";consent_time=Clock::now();diagnostic_targets.clear();
        release();EnableWindow(frame->window,FALSE);ShowWindow(consent_window,SW_SHOWNORMAL);
    }
    bool desktop_available()const{
        HDESK input=OpenInputDesktop(0,FALSE,DESKTOP_READOBJECTS);
        if(!input)return false;
        wchar_t a[256]{},b[256]{};DWORD needed=0;
        bool ok=GetUserObjectInformationW(input,UOI_NAME,a,sizeof(a),&needed)&&
            GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()),UOI_NAME,b,sizeof(b),&needed)&&std::wstring(a)==b;
        CloseDesktop(input);return ok;
    }
    static BOOL CALLBACK enumerate(HWND hwnd,LPARAM value){
        auto self=reinterpret_cast<VisibleVstEditor*>(value);
        if(!self->owns(hwnd)||!IsWindowVisible(hwnd))return TRUE;
        if(!self->windows.contains(hwnd)||reinterpret_cast<ULONG_PTR>(GetPropW(hwnd,identity_property))!=self->windows[hwnd].identity){
            if(self->windows.size()>=64)return FALSE;
            auto n=++self->next_window;
            if(!SetPropW(hwnd,identity_property,reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(n))))return TRUE;
            self->windows[hwnd]={hwnd,"w"+std::to_string(n),static_cast<ULONG_PTR>(n)};
        }
        return TRUE;
    }
    json geometry(HWND h)const{
        RECT r{};POINT p{};
        if(!GetClientRect(h,&r)||!ClientToScreen(h,&p))fail("EDITOR_TARGET_LOST","Editor window unavailable");
        int width=r.right-r.left,height=r.bottom-r.top;auto dpi=GetDpiForWindow(h);
        return {{"left",p.x},{"top",p.y},{"width",width},{"height",height},{"dpi",dpi},{"enabled",IsWindowEnabled(h)!=FALSE},
            {"geometry",std::to_string(p.x)+":"+std::to_string(p.y)+":"+std::to_string(width)+":"+std::to_string(height)+":"+std::to_string(dpi)+":"+std::to_string(IsWindowEnabled(h))}};
    }
    static std::string window_class(HWND h){
        wchar_t name[128]{};int n=GetClassNameW(h,name,128);
        if(n<=0)return "";
        int bytes=WideCharToMultiByte(CP_UTF8,0,name,n,nullptr,0,nullptr,nullptr);
        std::string result(bytes,'\0');WideCharToMultiByte(CP_UTF8,0,name,n,result.data(),bytes,nullptr,nullptr);return result;
    }
    struct DiagnosticSnapshot { std::vector<HWND> handles; bool truncated=false; };
    static BOOL CALLBACK diagnostic_candidate(HWND h,LPARAM value){
        auto& snapshot=*reinterpret_cast<DiagnosticSnapshot*>(value);DWORD pid=0;GetWindowThreadProcessId(h,&pid);
        if(pid!=GetCurrentProcessId())return TRUE; // No foreign metadata, titles or handles are retained.
        if(std::find(snapshot.handles.begin(),snapshot.handles.end(),h)!=snapshot.handles.end())return TRUE;
        if(snapshot.handles.size()>=128){snapshot.truncated=true;return FALSE;}
        snapshot.handles.push_back(h);return TRUE;
    }
    json diagnostics(){
        DiagnosticSnapshot snapshot;auto data=reinterpret_cast<LPARAM>(&snapshot);
        diagnostic_candidate(frame->window,data); // Always retain the editor relation anchor.
        EnumWindows(diagnostic_candidate,data); // Prioritize dialogs before potentially large control trees.
        const auto top_count=snapshot.handles.size();
        for(std::size_t i=0;i<top_count&&!snapshot.truncated;++i)EnumChildWindows(snapshot.handles[i],diagnostic_candidate,data);
        // IDs live only in this response and cannot be used as screenshot/input targets.
        std::map<HWND,std::string> refs;
        for(auto h:snapshot.handles)refs[h]="d"+std::to_string(refs.size()+1);
        diagnostic_targets.clear();for(const auto& [h,id]:refs)diagnostic_targets[id]=h;
        ++diagnostic_sequence;diagnostic_time=Clock::now();
        auto ref=[&](HWND h)->std::string{if(!h)return "none";auto it=refs.find(h);return it==refs.end()?"outside_snapshot":it->second;};
        json candidates=json::array();
        for(auto h:snapshot.handles){
            DWORD pid=0;auto thread=GetWindowThreadProcessId(h,&pid);
            if(!IsWindow(h)||pid!=GetCurrentProcessId())continue;
            bool same_thread=thread==GetCurrentThreadId(),visible=IsWindowVisible(h)!=FALSE;
            bool top=!(GetWindowLongPtrW(h,GWL_STYLE)&WS_CHILD),allowed=owns(h);
            bool owner_chain=false;HWND ancestor=GetAncestor(h,GA_ROOT);
            for(int depth=0;ancestor&&depth<32;++depth){
                DWORD ancestor_pid=0;GetWindowThreadProcessId(ancestor,&ancestor_pid);
                if(ancestor_pid!=GetCurrentProcessId())break;
                if(ancestor==frame->window){owner_chain=true;break;}
                ancestor=GetWindow(ancestor,GW_OWNER);
            }
            HWND root_owner=GetAncestor(h,GA_ROOTOWNER);GUITHREADINFO gui{sizeof(gui)};
            bool menu=window_class(h)=="#32768"&&GetGUIThreadInfo(thread,&gui)&&gui.hwndMenuOwner&&
                (gui.hwndMenuOwner==frame->window||GetAncestor(gui.hwndMenuOwner,GA_ROOTOWNER)==frame->window);
            json reasons=json::array();
            if(!same_thread&&!allowed)reasons.push_back("different_thread");
            if(!allowed&&h!=frame->window&&root_owner!=frame->window&&!menu)reasons.push_back(owner_chain?"root_owner_mismatch":"no_editor_owner_chain");
            if(!visible)reasons.push_back("hidden");
            if(!top)reasons.push_back("child_not_enumerated");
            if(allowed&&visible&&top&&!windows.contains(h))reasons.push_back("registration_failed_or_limit");
            candidates.push_back({{"diagnostic_id",ref(h)},{"class_name",window_class(h)},{"thread_id",thread},
                {"same_editor_thread",same_thread},{"is_editor",h==frame->window},{"top_level",top},{"visible",visible},
                {"enabled",IsWindowEnabled(h)!=FALSE},{"owner",ref(GetWindow(h,GW_OWNER))},{"parent",ref(GetAncestor(h,GA_PARENT))},
                {"root",ref(GetAncestor(h,GA_ROOT))},{"root_owner",ref(root_owner)},{"menu_owner",ref(gui.hwndMenuOwner)},
                {"owner_chain_reaches_editor",owner_chain},
                {"plugin_class_match",window_scope->plugin_popup(GetAncestor(h,GA_ROOT))},{"locally_shared",window_scope->shared_root(GetAncestor(h,GA_ROOT))},
                {"ownership_allowed",allowed},{"legacy_enumerated",same_thread&&top},
                {"target_listed",allowed&&visible&&top&&windows.contains(h)},{"exclusion_reasons",reasons}});
        }
        GUITHREADINFO gui{sizeof(gui)};bool available=GetGUIThreadInfo(GetCurrentThreadId(),&gui)!=FALSE;
        return {{"version",2},{"snapshot_id",std::to_string(diagnostic_sequence)},{"scope","worker_process_metadata_only"},{"worker_process_id",GetCurrentProcessId()},
            {"editor_thread_id",GetCurrentThreadId()},{"truncated",snapshot.truncated},{"candidates",candidates},
            {"gui",{{"available",available},{"flags",gui.flags},{"active",ref(gui.hwndActive)},{"focus",ref(gui.hwndFocus)},
                {"capture",ref(gui.hwndCapture)},{"menu_owner",ref(gui.hwndMenuOwner)}}},{"input_trace",input_trace}};
    }
    json describe(bool diagnostic=false){
        window_scope->refresh();
        std::erase_if(windows,[&](const auto& pair){return !owns(pair.first)||!IsWindowVisible(pair.first)||
            reinterpret_cast<ULONG_PTR>(GetPropW(pair.first,identity_property))!=pair.second.identity;});
        EnumThreadWindows(GetCurrentThreadId(),enumerate,reinterpret_cast<LPARAM>(this));
        for(auto h:window_scope->roots())enumerate(h,reinterpret_cast<LPARAM>(this));
        json list=json::array();
        for(const auto& [h,w]:windows){auto v=geometry(h);v["window_id"]=w.id;v["kind"]=h==frame->window?"editor":"popup";
            v["handle"]=static_cast<std::uint64_t>(reinterpret_cast<ULONG_PTR>(h)); list.push_back(v);}
        json result={{"ok",true},{"windows",list},{"busy",busy},{"pending_inputs",queue.size()},{"last_input_error",input_error},{"window_share_status",share_status}};
        if(diagnostic)result["diagnostics"]=diagnostics();return result;
    }
    void write(const fs::path& path,const json& data){
        const auto temp=path.string()+".tmp";
        {std::ofstream f(temp,std::ios::binary|std::ios::trunc);f<<data.dump();if(!f)fail("WRITE_FAILED","Editor response unavailable");}
        if(!MoveFileExW(fs::path(temp).c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)){
            auto error=GetLastError();
            if(path.filename()=="status.json"&&(error==ERROR_SHARING_VIOLATION||error==ERROR_ACCESS_DENIED))return;
            fail("WRITE_FAILED","Editor response unavailable");
        }
    }
    HWND target(const json& request){
        auto id=request.at("window_id").get<std::string>();
        for(auto& [h,w]:windows)if(w.id==id){
            if(!owns(h)||!IsWindowVisible(h)||IsIconic(h)||!IsWindowEnabled(h)||geometry(h)["geometry"]!=request.at("geometry"))
                fail("EDITOR_STALE_FRAME","Capture the current window again");
            return h;
        }
        fail("EDITOR_TARGET_LOST","Capture the current window again");
    }
    HWND hit(HWND top,int x,int y){
        RECT r{};GetClientRect(top,&r);
        if(x<0||y<0||x>=r.right||y>=r.bottom)fail("EDITOR_OUTSIDE_WINDOW","Input must remain in the client area");
        POINT p{x,y};HWND h=top;
        for(int depth=0;depth<32;++depth){
            HWND c=ChildWindowFromPointEx(h,p,CWP_SKIPINVISIBLE|CWP_SKIPDISABLED|CWP_SKIPTRANSPARENT);
            if(!c||c==h)break;
            if(!owns(c))fail("EDITOR_FOREIGN_TARGET","Input target is outside this editor");
            MapWindowPoints(h,c,&p,1);h=c;
        }
        return h;
    }
    void key(HWND h,int k,bool down){
        LPARAM bits=1|(static_cast<LPARAM>(MapVirtualKeyW(k,MAPVK_VK_TO_VSC))<<16);
        if(k==VK_LEFT||k==VK_RIGHT||k==VK_UP||k==VK_DOWN||k==VK_INSERT||k==VK_DELETE||k==VK_HOME||k==VK_END||k==VK_PRIOR||k==VK_NEXT)bits|=1L<<24;
        if(!down)bits|=static_cast<LPARAM>(3)<<30;
        queue.push_back({h,static_cast<UINT>(down?WM_KEYDOWN:WM_KEYUP),static_cast<WPARAM>(k),bits,k,down,true});
    }
    void mouse(HWND top,int x,int y,UINT msg,WPARAM flags=0,HWND fixed=nullptr){
        HWND h=hit(top,x,y);if(fixed){if(!owns(fixed))fail("EDITOR_TARGET_LOST","Drag target lost");h=fixed;}
        POINT p{x,y};MapWindowPoints(top,h,&p,1);
        queue.push_back({h,msg,flags,MAKELPARAM(p.x,p.y)});
    }
    void enqueue(const json& request){
        if(busy||!queue.empty())fail("EDITOR_BUSY","Wait for queued input");
        ::cantabile::editor::validate(request.at("actions"));
        HWND top=target(request);
        input_window=top;input_geometry=request["geometry"].get<std::string>();
        input_identity=windows.at(top).identity;
        const auto previous=queue.size();
        try{
            for(const auto& a:request["actions"]){
                auto op=a["op"].get<std::string>();
                if(op=="request_window_share"){
                    if(top!=frame->window)fail("INVALID_ARGUMENT","Request local sharing from the main editor frame");
                    request_share(a);continue;
                }
                if(op=="release_all"){release();continue;}
                if(op=="text"||op.starts_with("key_")){
                    HWND h=top; // Resolve focus when dispatched, after preceding clicks/Tab keys.
                    if(op=="text"){
                        auto s=a["text"].get<std::string>();int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),static_cast<int>(s.size()),nullptr,0);
                        if(!n)fail("INVALID_ARGUMENT","Text is not UTF-8");
                        std::wstring text(n,L'\0');MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),static_cast<int>(s.size()),text.data(),n);
                        for(wchar_t c:text)queue.push_back({h,WM_CHAR,static_cast<WPARAM>(c=='\n'?L'\r':c),1,0,false,true});
                    }else{
                        int k=::cantabile::editor::key_code(a["key"].get<std::string>());std::vector<int> mods;
                        if(a.contains("modifiers"))for(const auto& m:a["modifiers"]){int v=::cantabile::editor::key_code(m.get<std::string>());mods.push_back(v);key(h,v,true);}
                        if(op!="key_up")key(h,k,true);if(op!="key_down")key(h,k,false);
                        for(auto it=mods.rbegin();it!=mods.rend();++it)key(h,*it,false);
                    }
                    continue;
                }
                std::string b=a.value("button",std::string("left"));
                UINT down=b=="left"?WM_LBUTTONDOWN:b=="right"?WM_RBUTTONDOWN:WM_MBUTTONDOWN;
                UINT up=b=="left"?WM_LBUTTONUP:b=="right"?WM_RBUTTONUP:WM_MBUTTONUP;
                WPARAM mask=b=="left"?MK_LBUTTON:b=="right"?MK_RBUTTON:MK_MBUTTON;
                if(op=="drag"){
                    const auto& path=a["path"];auto first=path.front();HWND h=hit(top,first["x"],first["y"]);
                    mouse(top,first["x"],first["y"],down,mask,h);
                    for(const auto& p:path)mouse(top,p["x"],p["y"],WM_MOUSEMOVE,mask,h);
                    auto end=path.back();mouse(top,end["x"],end["y"],up,0,h);
                }else{
                    int x=a["x"],y=a["y"];
                    if(op=="wheel"){
                        HWND h=hit(top,x,y);POINT p{x,y};ClientToScreen(top,&p);
                        queue.push_back({h,static_cast<UINT>(a.value("horizontal",false)?WM_MOUSEHWHEEL:WM_MOUSEWHEEL),MAKEWPARAM(0,a["delta"].get<int>()),MAKELPARAM(p.x,p.y)});
                    }else if(op=="mouse_move")mouse(top,x,y,WM_MOUSEMOVE,0,mouse_held.empty()?nullptr:mouse_held.begin()->second);
                    else{
                        if(op!="mouse_up")mouse(top,x,y,down,mask);
                        if(op!="mouse_down")mouse(top,x,y,up,0,mouse_held.contains(down)?mouse_held[down]:nullptr);
                        if(op=="double_click"){mouse(top,x,y,down+(WM_LBUTTONDBLCLK-WM_LBUTTONDOWN),mask);mouse(top,x,y,up);}
                    }
                }
            }
            if(queue.size()>4096)fail("EDITOR_INPUT_LIMIT","Too many input events");
            input_error.clear();input_trace=json::array();last_input=Clock::now();
        }catch(...){while(queue.size()>previous)queue.pop_back();release();throw;}
    }
    void release(){
        queue.clear();
        for(auto [k,h]:held)if(owns(h))PostMessageW(h,WM_KEYUP,k,(static_cast<LPARAM>(3)<<30)|1);
        held.clear();std::fill(std::begin(keyboard),std::end(keyboard),BYTE{});SetKeyboardState(keyboard);
        for(auto [button,h]:mouse_held)if(owns(h))PostMessageW(h,WM_CANCELMODE,0,0);
        mouse_held.clear();
        if(auto h=GetCapture();owns(h))ReleaseCapture();
    }
    void dispatch(){
        if(queue.empty())return;
        if(!owns(input_window)){
            // Escape/OK may have destroyed the dialog before its queued release arrives.
            const auto& e=queue.front();
            if(e.message==WM_KEYUP||e.message==WM_LBUTTONUP||e.message==WM_RBUTTONUP||e.message==WM_MBUTTONUP){
                if(e.key){held.erase(e.key);keyboard[e.key]=0;SetKeyboardState(keyboard);}else mouse_held.erase(e.message-1);
                queue.pop_front();return;
            }
            input_error="EDITOR_TARGET_LOST";release();return;
        }
        std::optional<EditorInputThread> input_thread;
        try{input_thread.emplace(input_window);}catch(const Error& e){input_error=e.code;release();return;}
        SetKeyboardState(keyboard); // AttachThreadInput resets native state; restore this bounded batch's state.
        auto e=queue.front();queue.pop_front();
        bool focus_fallback=false;
        if(e.focused){
            if(!e.down&&e.key&&held.contains(e.key))e.hwnd=held[e.key];
            else{
                HWND focused=GetFocus();
                if(!owns(focused)||GetAncestor(focused,GA_ROOT)!=input_window){focus_fallback=true;focused=hit(input_window,1,1);SetFocus(focused);}
                e.hwnd=focused;
            }
        }
        const bool release_event=e.message==WM_KEYUP||e.message==WM_LBUTTONUP||e.message==WM_RBUTTONUP||e.message==WM_MBUTTONUP;
        if(release_event&&!owns(e.hwnd)){
            if(e.key){held.erase(e.key);keyboard[e.key]=0;SetKeyboardState(keyboard);}
            else mouse_held.erase(e.message-1);
            return; // A successful Escape/click may already have destroyed its dialog.
        }
        if(!owns(e.hwnd)||!IsWindowVisible(e.hwnd)||(!IsWindowEnabled(e.hwnd)&&!release_event)){input_error="EDITOR_TARGET_LOST";release();return;}
        if(!release_event&&(!owns(input_window)||reinterpret_cast<ULONG_PTR>(GetPropW(input_window,identity_property))!=input_identity||geometry(input_window)["geometry"]!=input_geometry)){input_error="EDITOR_STALE_FRAME";release();return;}
        bool alt_was_down=(keyboard[VK_MENU]&0x80)!=0;
        if(e.key){
            keyboard[e.key]=e.down?0x80:0;SetKeyboardState(keyboard);if(e.down)held[e.key]=e.hwnd;else held.erase(e.key);
            if(e.key==VK_MENU||alt_was_down||(keyboard[VK_MENU]&0x80)){
                e.message=e.down?WM_SYSKEYDOWN:WM_SYSKEYUP;if(alt_was_down)e.lparam|=1L<<29;
            }
        }
        int activation=0;bool focus_requested=false;
        if(e.message==WM_LBUTTONDOWN||e.message==WM_RBUTTONDOWN||e.message==WM_MBUTTONDOWN){
            // Match the target's native mouse activation policy. JUCE menus deliberately
            // reject focus; forcing it can destroy the menu before its click is delivered.
            activation=static_cast<int>(SendMessageW(e.hwnd,WM_MOUSEACTIVATE,
                reinterpret_cast<WPARAM>(GetAncestor(e.hwnd,GA_ROOT)),MAKELPARAM(HTCLIENT,e.message)));
            if(activation!=MA_NOACTIVATE&&activation!=MA_NOACTIVATEANDEAT){focus_requested=true;SetFocus(e.hwnd);}
            if(!owns(e.hwnd)||!owns(input_window)||reinterpret_cast<ULONG_PTR>(GetPropW(input_window,identity_property))!=input_identity){
                input_error="EDITOR_TARGET_LOST";release();return;
            }
            if(activation==MA_ACTIVATEANDEAT||activation==MA_NOACTIVATEANDEAT)return;
            mouse_held[e.message]=e.hwnd;
        }
        if(e.message==WM_LBUTTONUP||e.message==WM_RBUTTONUP||e.message==WM_MBUTTONUP)mouse_held.erase(e.message-1);
        if(e.message>=WM_MOUSEFIRST&&e.message<=WM_MOUSELAST){
            if(keyboard[VK_SHIFT]&0x80)e.wparam|=MK_SHIFT;if(keyboard[VK_CONTROL]&0x80)e.wparam|=MK_CONTROL;
            if(mouse_held.contains(WM_LBUTTONDOWN))e.wparam|=MK_LBUTTON;
            if(mouse_held.contains(WM_RBUTTONDOWN))e.wparam|=MK_RBUTTON;
            if(mouse_held.contains(WM_MBUTTONDOWN))e.wparam|=MK_MBUTTON;
        }
        // Window messages only: no global SendInput, cursor move, clipboard or foreground takeover.
        auto trace=[&](const char* route){
            json record={{"message",e.message},{"target_class",window_class(e.hwnd)},
                {"focus_matches_target",GetFocus()==e.hwnd},{"focus_fallback",focus_fallback},
                {"target_is_child",GetAncestor(e.hwnd,GA_ROOT)!=e.hwnd},{"route",route},
                {"activation_result",activation},{"focus_requested",focus_requested}};
            if(input_trace.size()>=16)input_trace.erase(input_trace.begin());input_trace.push_back(record);
        };
        if(e.message==WM_KEYDOWN||e.message==WM_SYSKEYDOWN){
            HWND top=GetAncestor(e.hwnd,GA_ROOT);wchar_t name[32]{};GetClassNameW(top,name,32);
            if(std::wstring(name)==L"#32770"){
                MSG message{};message.hwnd=e.hwnd;message.message=e.message;message.wParam=e.wparam;message.lParam=e.lparam;
                if(IsDialogMessageW(top,&message)){trace("native_dialog");return;} // Native dialog Tab, Enter and Escape routing.
            }
        }
        trace("window_message");
        SendMessageW(e.hwnd,e.message,e.wparam,e.lparam);
        if(e.message==WM_KEYDOWN||e.message==WM_SYSKEYDOWN){MSG message{};message.hwnd=e.hwnd;message.message=e.message;message.wParam=e.wparam;message.lParam=e.lparam;TranslateMessage(&message);}
    }
    void command(const json& request){
        const auto seq=request.at("sequence").get<std::uint64_t>();
        if(seq!=last_sequence+1)fail("EDITOR_SEQUENCE","Stale editor request");last_sequence=seq;
        auto op=request.at("op").get<std::string>();json response;
        if(op=="describe")response=describe(request.value("diagnostics",false));
        else if(op=="input"){enqueue(request);response={{"ok",true},{"queued",queue.size()}};}
        else if(op=="close"){closed=true;release();response={{"ok",true},{"closed",true}};}
        else if(op=="snapshot"||op=="capture"){
            if(busy||!queue.empty()||!IsWindowEnabled(frame->window))fail("EDITOR_BUSY","Finish pending input or the modal dialog first");
            idle.tick();busy=true;idle.stop();
            try{
                auto state=snapshot_state(provider);if(state.size()>1024*1024)fail("EDITOR_STATE_LIMIT","State exceeds project limit");
                const auto preset=root/"editor.vstpreset";std::error_code ec;fs::remove(preset,ec);
                {WaveFile f(preset);f.bytes(state.data(),state.size());f.publish();}
                if(op=="snapshot")response={{"ok",true},{"size",state.size()}};
                else{
                    Options o=options;o.capture=true;o.preset.clear();o.realtime=true;o.start_tick=0;
                    o.end_tick=-1;o.max_events=8192;o.max_seconds=request.at("max_seconds").get<int>();
                    if(o.max_seconds<3||o.max_seconds>120)fail("INVALID_ARGUMENT","Capture duration outside bounds");
                    o.midi=root/"input.mid";o.output=root/"generated.mid";fs::remove(o.output,ec);
                    auto score=schedule(o.midi,o.max_seconds,-1,true);
                    response=render(o,score,provider,true);
                }
                idle.start();busy=false;
            }catch(...){busy=false;idle.start();throw;}
        }else fail("INVALID_ARGUMENT","Unknown editor operation");
        response["sequence"]=seq;write(root/"response.json",response);
    }
    void pump(){
        try{
            if(!desktop_available()){closed=true;release();return;}
            if(consent_window&&Clock::now()-consent_time>std::chrono::seconds(60)){finish_consent(false);share_status="expired";}
            if(Clock::now()-started>std::chrono::minutes(30)){closed=true;release();return;}
            if(Clock::now()-last_input>std::chrono::seconds(5)&&(!held.empty()||!mouse_held.empty()||!queue.empty()))release();
            write(root/"status.json",describe());
            const auto path=root/"request.json";
            if(fs::exists(path)){
                auto bytes=read_file(path,32768,"INVALID_ARGUMENT");fs::remove(path);auto request=json::parse(bytes);
                try{command(request);}catch(const Error& e){write(root/"response.json",{{"ok",false},{"sequence",last_sequence},{"error",{{"code",e.code}}}});}
                catch(...){write(root/"response.json",{{"ok",false},{"sequence",last_sequence},{"error",{{"code","INVALID_ARGUMENT"}}}});}
            }
            if(!busy){for(int n=0;n<16&&!queue.empty();++n)dispatch();if(queue.empty()&&IsWindowEnabled(frame->window))idle.tick();}
        }catch(...){input_error="EDITOR_FAILED";closed=true;release();}
    }
public:
    VisibleVstEditor(const Options& o,PlugProvider& p):options(o),provider(p),idle(p,*handler),root(fs::absolute(o.workspace)){}
    ~VisibleVstEditor(){
        if(consent_window)finish_consent(false);
        release();idle.stop();if(view){if(attached)view->removed();view->setFrame(nullptr);}
        if(provider.getControllerPtr())provider.getControllerPtr()->setComponentHandler(nullptr);
        if(frame&&frame->window){KillTimer(frame->window,1);DestroyWindow(frame->window);}
    }
    json run(){
        check(provider.getControllerPtr()->setComponentHandler(handler),"Editor parameter handler unavailable");
        view=owned(provider.getControllerPtr()->createView(ViewType::kEditor));
        if(!view||view->isPlatformTypeSupported(kPlatformTypeHWND)!=kResultTrue)fail("EDITOR_UNSUPPORTED","Plugin has no HWND editor");
        frame=owned(new KontaktFrame);
        WNDCLASSW klass{};klass.lpfnWndProc=window_proc;klass.hInstance=GetModuleHandleW(nullptr);klass.lpszClassName=L"CantabileVstEditor";
        if(!RegisterClassW(&klass)&&GetLastError()!=ERROR_CLASS_ALREADY_EXISTS)fail("EDITOR_UNAVAILABLE","Editor frame unavailable");
        frame->window=CreateWindowExW(0,klass.lpszClassName,L"Cantabile - VST editor / AI control (close to stop)",WS_OVERLAPPEDWINDOW,
            CW_USEDEFAULT,CW_USEDEFAULT,1000,750,nullptr,nullptr,klass.hInstance,this);
        if(!frame->window)fail("EDITOR_UNAVAILABLE","Editor frame unavailable");
        window_scope=std::make_unique<EditorWindowScope>(frame->window,options.plugin);
        view->setFrame(frame);check(view->attached(frame->window,kPlatformTypeHWND),"Editor attachment failed");attached=true;
        ViewRect size;if(view->getSize(&size)==kResultOk)frame->resizeView(view,&size);
        ShowWindow(frame->window,SW_SHOWNOACTIVATE);idle.start();
        write(root/"status.json",describe());SetTimer(frame->window,1,15,nullptr);
        while(!closed)wait_until(Clock::now()+std::chrono::milliseconds(20));
        return {{"ok",true},{"closed",true}};
    }
};
#endif
json run_visible_editor(const Options& options,PlugProvider& provider){
#ifdef _WIN32
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    HDESK desktop=OpenInputDesktop(0,FALSE,DESKTOP_READOBJECTS);
    if(!desktop)fail("EDITOR_DESKTOP_UNAVAILABLE","An interactive desktop is required");CloseDesktop(desktop);
    initialize_for_control(options,provider);
    return VisibleVstEditor(options,provider).run();
#else
    fail("EDITOR_PLATFORM_UNSUPPORTED","Visible editors require Windows");
#endif
}
