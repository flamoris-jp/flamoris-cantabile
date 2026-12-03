"""Windows SDK stdio -> native project -> persistent editor IPC -> state/capture.

Generation is stimulated only in the original synthetic fixture's own window.
Actual WGC pixel acquisition/commercial GUI acceptance remains a separate gate.
"""
import base64
import ctypes
import os
from pathlib import Path
import struct
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0,str(ROOT / "host/tests"))
import test_host
from band_mcp_smoke import wait


def main(worker, plugin, core):
    os.environ.update(CANTABILE_RENDERER=worker,CANTABILE_CORE_LIBRARY=core,
                      CANTABILE_VST3_PATHS=plugin,CANTABILE_VST3_EDITOR="true")
    for key in ("CANTABILE_VST3_MODULE","CANTABILE_VST3_PRESET","CANTABILE_VST3_CLASS_ID"):
        os.environ.pop(key,None)
    test_host.RENDERER,test_host.CORE=Path(worker),Path(core)
    user=ctypes.windll.user32
    user.FindWindowW.argtypes=[ctypes.c_wchar_p,ctypes.c_wchar_p];user.FindWindowW.restype=ctypes.c_void_p
    user.FindWindowExW.argtypes=[ctypes.c_void_p,ctypes.c_void_p,ctypes.c_wchar_p,ctypes.c_wchar_p];user.FindWindowExW.restype=ctypes.c_void_p
    user.SendMessageW.argtypes=[ctypes.c_void_p,ctypes.c_uint,ctypes.c_size_t,ctypes.c_ssize_t]
    with tempfile.TemporaryDirectory() as directory:
        client=test_host.Client(directory)
        try:
            scanned=wait(client,client.tool("vst_scan",{}))["result"]
            identity=next(x["catalog_id"] for x in scanned["instruments"] if x["name"]=="Editor contract fixture")
            client.tool("project_load",{"discard_unsaved":True,"data":{"schema_version":1,"ppq":480,"tracks":[{
                "id":"source","end_tick":1920,"events":[{"kind":"meta","tick":0,"meta_type":81,"data":[7,161,32]}]}]}})
            client.tool("instrument_assign",{"track_id":"source","catalog_id":identity})
            before=client.tool("project_get",{},guard=False)["project"]
            opened=client.tool("vst_editor_open",{"track_id":"source"})
            args={"track_id":"source","session_id":opened["session_id"]}
            listing=client.tool("vst_editor_windows",args)
            assert len(listing["windows"])==1 and listing["windows"][0]["kind"]=="editor",listing
            assert "handle" not in str(listing).lower(),listing
            diagnostic = listing["diagnostics"]
            assert diagnostic["scope"] == "worker_process_metadata_only" and diagnostic["candidates"], listing
            assert all("window_id" not in c and "title" not in c for c in diagnostic["candidates"]), listing
            # Controlled fixture stimulus: no desktop enumeration or input to another application.
            top=user.FindWindowW("CantabileVstEditor",None)
            child=user.FindWindowExW(top,None,"CantabileEditorFixture",None)
            assert top and child
            user.SendMessageW(child,0x0100,0x74,1)  # Fixture F5 -> controller performEdit -> processor.
            user.SendMessageW(child,0x0101,0x74,0xC0000001)
            time.sleep(0.08)
            job=client.tool("vst_editor_capture_begin",{**args,"max_seconds":8})
            captured=wait(client,job)["result"]
            assert captured["capture_status"]=="captured" and captured["event_count"]==2,captured
            assert client.tool("project_get",{},guard=False)["project"]==before,"Live capture implicitly changed the project"
            preview=client.tool("vst_capture_preview",{"midi_file_id":captured["midi"]["file_id"],"report_file_id":captured["report"]["file_id"]})
            assert preview["event_count"]==2 and preview["provenance"]["source_track_id"]=="source",preview
            committed=client.tool("vst_editor_state_commit",args)
            state=base64.b64decode(committed["project"]["tracks"][0]["instrument"]["state_base64"])
            assert state[:4]==b"VST3" and struct.pack("<d",0.75) in state
            assert client.tool("history_undo",{})["project"]==before
            client.tool("vst_editor_close",args)
            # A real worker snapshot exceeds both the former per-state bound
            # and the whole project JSON budget. Only metadata enters the project.
            opened=client.tool("vst_editor_open",{"track_id":"source"})
            args={"track_id":"source","session_id":opened["session_id"]}
            top=user.FindWindowW("CantabileVstEditor",None)
            child=user.FindWindowExW(top,None,"CantabileEditorFixture",None)
            user.SendMessageW(child,0x0100,0x73,1)  # Fixture F4 -> >2 MiB standard state.
            user.SendMessageW(child,0x0101,0x73,0xC0000001)
            time.sleep(0.08)
            large=client.tool("vst_editor_state_commit",args)["project"]
            instrument=large["tracks"][0]["instrument"]
            assert "state_base64" not in instrument and instrument["state_ref"]["size_bytes"]>2*1024*1024, instrument
            assert len(str(large))<8192
            client.tool("vst_editor_close",args)
            sound=client.tool("sound_register",{"track_id":"source","display_name":"Large synthetic state","category":"test","classification_source":"Original editor fixture >2 MiB"})
            client.tool("sound_assign",{"track_id":"source","sound_id":sound["sound_id"]})
            client.tool("project_save",{"name":"large-editor.cantabile.json"})
            client.close();client=test_host.Client(directory)
            restored=client.tool("project_open",{"name":"large-editor.cantabile.json","discard_unsaved":True})["project"]
            assert restored["tracks"][0]["instrument"]["state_ref"]==instrument["state_ref"]
            # Both persistent GUI restoration and non-GUI worker capture resolve
            # the managed state with class/hash validation after a host restart.
            opened=client.tool("vst_editor_open",{"track_id":"source"})
            args={"track_id":"source","session_id":opened["session_id"]}
            captured=wait(client,client.tool("vst_editor_capture_begin",{**args,"max_seconds":8}))["result"]
            assert captured["event_count"]==2,captured
            client.tool("vst_editor_close",args)
            captured=wait(client,client.tool("vst_capture_begin",{"track_id":"source","max_seconds":8}))["result"]
            assert captured["event_count"]==2,captured

            # Cancel immediately, including before the job callback starts; reservation and worker must be released.
            opened=client.tool("vst_editor_open",{"track_id":"source"})
            args={"track_id":"source","session_id":opened["session_id"]}
            job=client.tool("vst_editor_capture_begin",{**args,"max_seconds":8})
            client.tool("vst_job_cancel",{"job_id":job["job_id"]})
            wait(client,job,"cancelled")
            # Job status can become terminal just before its settlement callback runs.
            time.sleep(0.05)
            opened=client.tool("vst_editor_open",{"track_id":"source"})
            client.tool("vst_editor_close",{"track_id":"source","session_id":opened["session_id"]})
        finally:
            client.close()
    print("Persistent editor MCP/IPC, same-instance MIDI, native state Undo and immediate cancellation passed")


if __name__=="__main__":
    main(*(str(Path(p).resolve()) for p in sys.argv[1:4]))
