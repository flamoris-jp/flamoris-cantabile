#include <array>
#include "pluginterfaces/base/ibstream.h"
// SPDX-License-Identifier: Apache-2.0
// Original synthetic editor/parameter/MIDI-output fixture. Never packaged as an instrument.
#include "public.sdk/source/vst/vstaudioeffect.h"
#include "public.sdk/source/vst/vsteditcontroller.h"
#include "public.sdk/source/main/pluginfactory.h"
#include "public.sdk/source/common/pluginview.h"
#include "base/source/fstreamer.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/gui/iplugviewcontentscalesupport.h"
#include <string>
#include <thread>
#include <atomic>
#include <vector>
#define NOMINMAX
#include <windows.h>
#include <shobjidl.h>
using namespace Steinberg;using namespace Steinberg::Vst;
namespace{
const FUID processor_id(0xD34D2222,0xFBE04019,0xB0503951,0xFEDC4321);
const FUID controller_id(0xD34D2223,0xFBE04019,0xB0503951,0xFEDC4321);
class Processor final:public AudioEffect{
    double value=0;int sent=0;
public:
    Processor(){setControllerClass(controller_id);}
    static FUnknown* create(void*){return static_cast<IAudioProcessor*>(new Processor);}
    tresult PLUGIN_API initialize(FUnknown* context)override{
        auto r=AudioEffect::initialize(context);if(r==kResultOk){addAudioOutput(STR16("Main"),SpeakerArr::kStereo);addEventInput(STR16("In"));addEventOutput(STR16("Out"));}return r;
    }
    tresult PLUGIN_API getState(IBStream* s)override{
        IBStreamer stream(s,kLittleEndian);if(!stream.writeDouble(value))return kResultFalse;
        if(value>=1.0){std::array<char,4096> padding{};for(int i=0;i<512;++i){int32 written=0;if(s->write(padding.data(),static_cast<int32>(padding.size()),&written)!=kResultOk||written!=static_cast<int32>(padding.size()))return kResultFalse;}}
        return kResultOk;
    }
    tresult PLUGIN_API setState(IBStream* s)override{IBStreamer stream(s,kLittleEndian);return stream.readDouble(value)?kResultOk:kResultFalse;}
    tresult PLUGIN_API process(ProcessData& data)override{
        if(data.inputParameterChanges)for(int32 n=0;n<data.inputParameterChanges->getParameterCount();++n){
            auto q=data.inputParameterChanges->getParameterData(n);int32 offset=0;double v=0;
            if(q&&q->getParameterId()==100&&q->getPointCount()>0&&q->getPoint(q->getPointCount()-1,offset,v)==kResultOk)value=v;
        }
        if(!data.processContext||!(data.processContext->state&ProcessContext::kPlaying)){sent=0;return kResultOk;}
        if(value>0&&data.outputEvents&&sent<2&&data.numSamples>0){
            Event e{};e.busIndex=0;e.sampleOffset=0;e.type=sent==0?Event::kNoteOnEvent:Event::kNoteOffEvent;
            if(sent==0){e.noteOn.channel=0;e.noteOn.pitch=60;e.noteOn.velocity=0.8f;e.noteOn.noteId=7;}
            else{e.noteOff.channel=0;e.noteOff.pitch=60;e.noteOff.velocity=0.0f;e.noteOff.noteId=7;}
            data.outputEvents->addEvent(e);++sent;
        }
        return kResultOk;
    }
};
class Controller;
class View final:public CPluginView,public IPlugViewContentScaleSupport{
    Controller& controller;HWND child{},edit{},foreign{},unrelated_private{},popup{},menu{};std::thread secondary;std::atomic<DWORD> secondary_id=0;
    static LRESULT CALLBACK proc(HWND,UINT,WPARAM,LPARAM);
    static INT_PTR CALLBACK dialog_proc(HWND h,UINT message,WPARAM wp,LPARAM){
        if(message==WM_CLOSE||(message==WM_COMMAND&&LOWORD(wp)==IDCANCEL)){DestroyWindow(h);return TRUE;}return FALSE;
    }
    static HWND generic_dialog(){
        struct DialogTemplate { DLGTEMPLATE dialog;WORD menu=0,window_class=0,title=0; } t{};
        t.dialog.style=WS_POPUP|WS_CAPTION|WS_SYSMENU;t.dialog.dwExtendedStyle=WS_EX_NOACTIVATE;t.dialog.cx=220;t.dialog.cy=100;
        HWND h=CreateDialogIndirectParamW(GetModuleHandleW(nullptr),&t.dialog,nullptr,dialog_proc,0);
        CreateWindowExW(0,L"EDIT",L"",WS_CHILD|WS_VISIBLE|WS_TABSTOP|WS_BORDER,10,10,180,30,h,reinterpret_cast<HMENU>(11),GetModuleHandleW(nullptr),nullptr);
        CreateWindowExW(0,L"BUTTON",L"Cancel",WS_CHILD|WS_VISIBLE|WS_TABSTOP,10,55,100,30,h,reinterpret_cast<HMENU>(IDCANCEL),GetModuleHandleW(nullptr),nullptr);
        ShowWindow(h,SW_SHOWNOACTIVATE);return h;
    }
    static void file_dialog(){
        IFileOpenDialog* dialog=nullptr;
        if(SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&dialog)))){
            dialog->SetTitle(L"Scoped fixture file dialog");dialog->SetOptions(FOS_FORCEFILESYSTEM|FOS_NOCHANGEDIR);
            dialog->Show(nullptr);dialog->Release();
        }
    }
public:
    explicit View(Controller& c):controller(c){rect={0,0,400,220};}
    uint32 PLUGIN_API addRef()override{return CPluginView::addRef();}
    uint32 PLUGIN_API release()override{return CPluginView::release();}
    tresult PLUGIN_API queryInterface(const TUID iid,void** obj)override{
        QUERY_INTERFACE(iid,obj,IPlugViewContentScaleSupport::iid,IPlugViewContentScaleSupport)
        return CPluginView::queryInterface(iid,obj);
    }
    tresult PLUGIN_API setContentScaleFactor(ScaleFactor factor)override{
        if(!child||factor<.5f||factor>8.f)return kResultFalse;
        SetPropW(child,L"Fixture.Scale.Permille",reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(factor*1000+.5f)));
        rect={0,0,static_cast<int32>(400*factor),static_cast<int32>(220*factor)};
        return plugFrame?plugFrame->resizeView(this,&rect):kResultFalse;
    }
    tresult PLUGIN_API onSize(ViewRect* size)override{
        if(child)SetWindowPos(child,nullptr,0,0,size->getWidth(),size->getHeight(),SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
        return CPluginView::onSize(size);
    }
    tresult PLUGIN_API isPlatformTypeSupported(FIDString t)override{return std::string(t)==kPlatformTypeHWND?kResultTrue:kResultFalse;}
    tresult PLUGIN_API attached(void* parent,FIDString type)override;
    tresult PLUGIN_API removed()override{
        if(secondary.joinable()){while(!secondary_id.load())std::this_thread::yield();PostThreadMessageW(secondary_id.load(),WM_QUIT,0,0);secondary.join();}
        if(menu)DestroyWindow(menu);if(popup)DestroyWindow(popup);if(child)DestroyWindow(child);if(foreign)DestroyWindow(foreign);if(unrelated_private)DestroyWindow(unrelated_private);return CPluginView::removed();
    }
};
class Controller final:public EditController{
public:
    static FUnknown* create(void*){return static_cast<IEditController*>(new Controller);}
    tresult PLUGIN_API initialize(FUnknown* c)override{auto r=EditController::initialize(c);if(r==kResultOk)parameters.addParameter(STR16("Generated"),nullptr,0,0,ParameterInfo::kCanAutomate,100);return r;}
    tresult PLUGIN_API setComponentState(IBStream* s)override{IBStreamer stream(s,kLittleEndian);double v=0;if(!stream.readDouble(v))return kResultFalse;setParamNormalized(100,v);return kResultOk;}
    IPlugView* PLUGIN_API createView(FIDString name)override{return std::string(name)==ViewType::kEditor?new View(*this):nullptr;}
    void generateLarge(){beginEdit(100);setParamNormalized(100,1.0);performEdit(100,1.0);endEdit(100);}
    void generate(){beginEdit(100);setParamNormalized(100,0.75);performEdit(100,0.75);endEdit(100);}
};
tresult View::attached(void* parent,FIDString type){
    auto r=CPluginView::attached(parent,type);if(r!=kResultOk)return r;
    HMODULE module=nullptr;GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,reinterpret_cast<LPCWSTR>(proc),&module);
    WNDCLASSW wc{};wc.hInstance=module;wc.lpfnWndProc=proc;wc.lpszClassName=L"CantabileEditorFixture";
    RegisterClassW(&wc);
    child=CreateWindowExW(0,wc.lpszClassName,L"",WS_CHILD|WS_VISIBLE,0,0,400,220,static_cast<HWND>(parent),nullptr,wc.hInstance,this);
    edit=CreateWindowExW(0,L"EDIT",L"",WS_CHILD|WS_VISIBLE|WS_TABSTOP|WS_BORDER,10,10,250,30,child,reinterpret_cast<HMENU>(11),wc.hInstance,nullptr);
    CreateWindowExW(0,L"BUTTON",L"Generate",WS_CHILD|WS_VISIBLE|WS_TABSTOP,10,60,140,35,child,reinterpret_cast<HMENU>(12),wc.hInstance,nullptr);
    // Same-process unrelated top-level window must never become a target.
    foreign=CreateWindowExW(0,L"STATIC",L"Unrelated fixture window",WS_OVERLAPPEDWINDOW|WS_VISIBLE,0,0,100,100,nullptr,nullptr,wc.hInstance,nullptr);
    wc.lpszClassName=L"CantabileUnrelatedPrivateFixture";RegisterClassW(&wc);
    unrelated_private=CreateWindowExW(WS_EX_NOACTIVATE,wc.lpszClassName,L"Unrelated private class",WS_POPUP|WS_VISIBLE,0,0,100,100,nullptr,nullptr,wc.hInstance,nullptr);
    // Cross-thread owned and unowned windows are diagnostic candidates, never input targets.
    secondary=std::thread([this,parent]{
        auto com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
        MSG msg{};PeekMessageW(&msg,nullptr,0,0,PM_NOREMOVE);
        secondary_id=GetCurrentThreadId();
        HWND owned=CreateWindowExW(WS_EX_NOACTIVATE,L"STATIC",L"Owned secondary fixture",WS_POPUP|WS_CAPTION|WS_VISIBLE,0,0,100,100,static_cast<HWND>(parent),nullptr,GetModuleHandleW(nullptr),nullptr);
        HWND overlapped=CreateWindowExW(WS_EX_NOACTIVATE,L"STATIC",L"Owned overlapped fixture",WS_OVERLAPPEDWINDOW|WS_VISIBLE,0,0,100,100,static_cast<HWND>(parent),nullptr,GetModuleHandleW(nullptr),nullptr);
        HWND unowned=CreateWindowExW(WS_EX_NOACTIVATE,L"STATIC",L"Unowned secondary fixture",WS_OVERLAPPEDWINDOW|WS_VISIBLE,0,0,100,100,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        std::vector<HWND> generics{generic_dialog()};std::vector<std::thread> file_threads;
        while(GetMessageW(&msg,nullptr,0,0)>0){
            if(msg.message==WM_APP+11){
                // Match vendors that retire the picker thread immediately on close.
                file_threads.emplace_back([]{
                    auto initialized=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
                    file_dialog();if(SUCCEEDED(initialized))CoUninitialize();
                });continue;
            }
            if(msg.message==WM_APP+12){generics.push_back(generic_dialog());continue;}
            TranslateMessage(&msg);DispatchMessageW(&msg);
        }
        for(auto& thread:file_threads){
            EnumThreadWindows(GetThreadId(thread.native_handle()),[](HWND h,LPARAM)->BOOL{
                wchar_t cls[32]{};GetClassNameW(h,cls,32);
                if(std::wstring(cls)==L"#32770")PostMessageW(h,WM_CLOSE,0,0);return TRUE;
            },0);
            thread.join();
        }
        for(auto h:generics)if(IsWindow(h))DestroyWindow(h);
        if(owned)DestroyWindow(owned);if(overlapped)DestroyWindow(overlapped);if(unowned)DestroyWindow(unowned);
        if(SUCCEEDED(com))CoUninitialize();
    });
    return child?kResultOk:kResultFalse;
}
LRESULT CALLBACK View::proc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp){
    if(msg==WM_NCCREATE)SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
    auto self=reinterpret_cast<View*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if(self){
        if(hwnd==self->child&&msg==WM_LBUTTONDOWN){
            if((wp&MK_LBUTTON)&&(GetKeyState(VK_LBUTTON)&0x8000))SetPropW(hwnd,L"Fixture.ButtonState.Down",reinterpret_cast<HANDLE>(1));
        }
        if(hwnd==self->child&&msg==WM_LBUTTONUP){
            if(!(wp&MK_LBUTTON)&&!(GetKeyState(VK_LBUTTON)&0x8000)&&GetPropW(hwnd,L"Fixture.ButtonState.Down"))
                SetPropW(hwnd,L"Fixture.ButtonState.Clicked",reinterpret_cast<HANDLE>(1));
            RemovePropW(hwnd,L"Fixture.ButtonState.Down");
        }
        if(msg==WM_KEYDOWN&&wp==VK_F11){PostThreadMessageW(self->secondary_id.load(),WM_APP+11,0,0);return 0;}
        if(msg==WM_KEYDOWN&&wp==VK_F12){PostThreadMessageW(self->secondary_id.load(),WM_APP+12,0,0);return 0;}
        if(hwnd==self->menu){
            if(msg==WM_MOUSEACTIVATE)return MA_NOACTIVATE;
            if(msg==WM_SETFOCUS){DestroyWindow(hwnd);self->menu=nullptr;return 0;}
            if(msg==WM_LBUTTONDOWN){SetPropW(hwnd,L"Fixture.Menu.Down",reinterpret_cast<HANDLE>(1));return 0;}
            if(msg==WM_LBUTTONUP){
                if(GetPropW(hwnd,L"Fixture.Menu.Down"))SetPropW(self->child,L"Fixture.Menu.Clicked",reinterpret_cast<HANDLE>(1));
                DestroyWindow(hwnd);self->menu=nullptr;return 0;
            }
        }
        if(msg==WM_KEYDOWN&&wp==VK_F7){
            HINSTANCE module=reinterpret_cast<HINSTANCE>(GetClassLongPtrW(hwnd,GCLP_HMODULE));
            self->menu=CreateWindowExW(WS_EX_NOACTIVATE,L"CantabileEditorFixture",L"No-focus menu fixture",WS_POPUP|WS_VISIBLE,0,0,250,100,nullptr,nullptr,module,self);return 0;
        }
        // Some vendors hide their popup before its queued key-up instead of destroying it.
        if(msg==WM_KEYDOWN&&wp==VK_ESCAPE&&hwnd==self->popup){ShowWindow(hwnd,SW_HIDE);return 0;}
        if(msg==WM_KEYDOWN&&wp==VK_F10){
            HINSTANCE module=reinterpret_cast<HINSTANCE>(GetClassLongPtrW(hwnd,GCLP_HMODULE));
            self->popup=CreateWindowExW(WS_EX_NOACTIVATE,L"CantabileEditorFixture",L"Plugin private popup",WS_POPUP|WS_VISIBLE,0,0,250,100,nullptr,nullptr,module,self);
            CreateWindowExW(0,L"EDIT",L"",WS_CHILD|WS_VISIBLE|WS_TABSTOP|WS_BORDER,10,10,180,30,self->popup,reinterpret_cast<HMENU>(11),module,nullptr);return 0;
        }
        if(msg==WM_KEYDOWN&&wp==VK_F4){self->controller.generateLarge();return 0;}
        if(msg==WM_KEYDOWN&&wp==VK_F5){self->controller.generate();return 0;}
        if(msg==WM_KEYDOWN&&wp==VK_F6){MessageBoxW(GetAncestor(hwnd,GA_ROOT),L"Owned synthetic popup",L"Fixture",MB_OKCANCEL);return 0;}
        if(msg==WM_KEYDOWN&&wp==VK_F8){HWND top=GetAncestor(hwnd,GA_ROOT);RECT r{};GetWindowRect(top,&r);SetWindowPos(top,nullptr,r.left+20,r.top+20,0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);return 0;}
        if(msg==WM_KEYDOWN&&wp==VK_F9){for(int n=0;n<140;++n)CreateWindowExW(0,L"STATIC",L"",WS_CHILD,0,0,1,1,hwnd,nullptr,GetModuleHandleW(nullptr),nullptr);return 0;}
        if(msg==WM_COMMAND&&LOWORD(wp)==12&&HIWORD(wp)==BN_CLICKED){self->controller.generate();return 0;}
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}
}
BEGIN_FACTORY_DEF("FLAMORIS synthetic fixtures","https://github.com/flamoris-jp/flamoris-cantabile","")
DEF_CLASS2(INLINE_UID_FROM_FUID(processor_id),PClassInfo::kManyInstances,kVstAudioEffectClass,"Editor contract fixture",Vst::kDistributable,"Instrument","1.0.0",kVstVersionString,Processor::create)
DEF_CLASS2(INLINE_UID_FROM_FUID(controller_id),PClassInfo::kManyInstances,kVstComponentControllerClass,"Editor fixture controller",0,"","1.0.0",kVstVersionString,Controller::create)
END_FACTORY
