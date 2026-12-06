"""Real Windows/VST3 editor lifetime, owned popups, input, state and same-instance MIDI capture.

Uses only an original synthetic fixture. Does not certify commercial VSTs or WGC pixels.
"""
import ctypes
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import time


def wait(read, seconds=15):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        try:
            value = read()
            if value:
                return value
        except (FileNotFoundError, json.JSONDecodeError, PermissionError):
            pass
        time.sleep(0.03)
    raise AssertionError("Editor condition timed out")


def main(worker, plugin):
    with tempfile.TemporaryDirectory() as d:
        root = Path(d)
        with open(root / "worker.out", "w") as output, open(root / "worker.err", "w") as errors:
            process = subprocess.Popen([worker, "editor", "--plugin", plugin, "--workspace", d], stdout=output, stderr=errors)
            sequence = 0
            def status():
                if process.poll() is not None:
                    raise AssertionError((process.returncode, (root / "worker.out").read_text(), (root / "worker.err").read_text()))
                return wait(lambda: json.loads((root / "status.json").read_text()), seconds=2)
            def command(op, **fields):
                nonlocal sequence
                sequence += 1
                (root / "response.json").unlink(missing_ok=True)
                request = dict(op=op, sequence=sequence, **fields)
                if op == "describe":
                    request["diagnostics"] = True
                staged = root / "request.tmp"
                staged.write_text(json.dumps(request), encoding="utf-8")
                staged.replace(root / "request.json")
                return wait(lambda: (v if (v := json.loads((root / "response.json").read_text())).get("sequence") == sequence else None))
            def window(kind="editor"):
                return next(w for w in status()["windows"] if w["kind"] == kind)
            def input_to(w, actions):
                value = command("input", window_id=w["window_id"], geometry=w["geometry"], actions=actions)
                assert value["ok"], value
                wait(lambda: command("describe")["pending_inputs"] == 0)
                return value
            try:
                wait(status)
                assert len(status()["windows"]) == 1, status()  # Unrelated same-process top-level window excluded.
                def secondary_diagnostics():
                    d = command("describe")["diagnostics"]
                    editor = next(c["diagnostic_id"] for c in d["candidates"] if c["is_editor"])
                    secondary = [c for c in d["candidates"] if not c["same_editor_thread"] and c["visible"]
                                 and c["top_level"] and c["class_name"].lower() == "static"]
                    return d if any(c["root_owner"] == editor for c in secondary) and any(c["owner"] == editor and c["root_owner"] != editor for c in secondary) and any(c["owner"] == "none" for c in secondary) else None
                try:
                    diagnostic = wait(secondary_diagnostics)
                except AssertionError:
                    raise AssertionError(command("describe")["diagnostics"]) from None
                candidates = diagnostic["candidates"]
                editor_id = next(c["diagnostic_id"] for c in candidates if c["is_editor"])
                owned = next(c for c in candidates if not c["same_editor_thread"] and c["root_owner"] == editor_id)
                unowned = next(c for c in candidates if not c["same_editor_thread"] and c["top_level"] and c["visible"] and c["class_name"].lower() == "static" and c["owner"] == "none")
                overlapped = next(c for c in candidates if not c["same_editor_thread"] and c["owner"] == editor_id and c["root_owner"] != editor_id)
                assert owned["exclusion_reasons"] == ["different_thread"], owned
                assert "no_editor_owner_chain" in unowned["exclusion_reasons"], unowned
                assert overlapped["owner_chain_reaches_editor"] and "root_owner_mismatch" in overlapped["exclusion_reasons"], overlapped
                assert all(not c["target_listed"] and not c["ownership_allowed"] for c in (owned, unowned, overlapped))
                assert all("handle" not in c and "title" not in c and "window_id" not in c for c in candidates)
                denied = command("input", window_id=owned["diagnostic_id"], geometry="", actions=[dict(op="key_press", key="Escape")])
                assert not denied["ok"] and denied["error"]["code"] == "EDITOR_TARGET_LOST", denied
                w = window()
                user=ctypes.windll.user32
                user.FindWindowW.argtypes=[ctypes.c_wchar_p,ctypes.c_wchar_p];user.FindWindowW.restype=ctypes.c_void_p
                user.FindWindowExW.restype=ctypes.c_void_p
                user.FindWindowExW.argtypes=[ctypes.c_void_p,ctypes.c_void_p,ctypes.c_wchar_p,ctypes.c_wchar_p]
                user.SendMessageW.argtypes=[ctypes.c_void_p,ctypes.c_uint,ctypes.c_size_t,ctypes.c_void_p]
                fixture_child=user.FindWindowExW(ctypes.c_void_p(w["handle"]),None,"CantabileEditorFixture",None)
                user.GetPropW.argtypes=[ctypes.c_void_p,ctypes.c_wchar_p];user.GetPropW.restype=ctypes.c_void_p
                scale=command("describe")["scaling"]
                assert scale["thread_per_monitor_v2"] and scale["content_scale_supported"] and scale["content_scale_accepted"], scale
                assert scale["window_dpi"] == w["dpi"] and scale["requested_factor"] == w["dpi"] / 96, scale
                assert user.GetPropW(fixture_child,"Fixture.Scale.Permille")==round(w["dpi"] / 96 * 1000), scale
                input_to(w,[dict(op="click",x=300,y=170,button="left")])
                assert user.GetPropW(fixture_child,"Fixture.ButtonState.Clicked")==1,command("describe")
                user.SendMessageW(fixture_child,0x0100,0x7A,ctypes.c_void_p(1))
                preexisting=wait(lambda: user.FindWindowW("#32770","Scoped fixture file dialog"))
                assert len(status()["windows"])==1,command("describe")
                bad = command("input", window_id=w["window_id"], geometry="stale", actions=[dict(op="key_press", key="F5")])
                assert not bad["ok"] and bad["error"]["code"] == "EDITOR_STALE_FRAME", bad
                bad = command("input", window_id=w["window_id"], geometry=w["geometry"], actions=[dict(op="click", x=-1, y=0, button="left")])
                assert not bad["ok"], bad
                bad = command("input", window_id=w["window_id"], geometry=w["geometry"], actions=[dict(op="key_press", key="Tab", modifiers=["Alt"])])
                assert not bad["ok"], bad
                input_to(w, [dict(op="click", x=30, y=25, button="left"), dict(op="text", text="Akino 愛乃🦑")])
                # Check actual native EDIT text, not merely a queued acknowledgement.
                ctypes.windll.user32.FindWindowExW.restype = ctypes.c_void_p
                ctypes.windll.user32.FindWindowExW.argtypes = [ctypes.c_void_p,ctypes.c_void_p,ctypes.c_wchar_p,ctypes.c_wchar_p]
                ctypes.windll.user32.SendMessageW.argtypes = [ctypes.c_void_p,ctypes.c_uint,ctypes.c_size_t,ctypes.c_void_p]
                # Locate through the known synthetic child; all handles originate in worker metadata.
                child = ctypes.windll.user32.FindWindowExW(ctypes.c_void_p(w["handle"]), None, "CantabileEditorFixture", None)
                edit = ctypes.windll.user32.FindWindowExW(ctypes.c_void_p(child), None, "EDIT", None)
                text = ctypes.create_unicode_buffer(256)
                ctypes.windll.user32.SendMessageW(ctypes.c_void_p(edit),0x000D,256,ctypes.cast(text,ctypes.c_void_p))
                assert text.value == "Akino 愛乃🦑", (repr(text.value),command("describe"))
                assert len(status()["windows"])==1,"Pre-existing file dialog was retroactively admitted"
                # CI-only external cleanup of the deliberately unrelated pre-existing dialog.
                user.SendMessageW(preexisting,0x0010,0,None)
                wait(lambda: not user.FindWindowW("#32770","Scoped fixture file dialog"))
                # Menu rejects focus and destroys itself if focus is forced. A real click
                # must reach both down/up handlers while honoring MA_NOACTIVATE.
                input_to(window(), [dict(op="click",x=300,y=170,button="left"),dict(op="key_press",key="F7")])
                menu=wait(lambda: next((x for x in status()["windows"] if x["kind"]=="popup"),None))
                input_to(menu,[dict(op="click",x=30,y=30,button="left")])
                wait(lambda: len(status()["windows"])==1)
                ctypes.windll.user32.GetPropW.argtypes=[ctypes.c_void_p,ctypes.c_wchar_p]
                ctypes.windll.user32.GetPropW.restype=ctypes.c_void_p
                assert ctypes.windll.user32.GetPropW(child,"Fixture.Menu.Clicked")==1,command("describe")
                # Same plugin binary + exact class used by the embedded view, without an owner.
                # A different class from that same binary must remain excluded.
                input_to(window(), [dict(op="click", x=300, y=170, button="left"), dict(op="key_press", key="F10")])
                private = wait(lambda: next((x for x in status()["windows"] if x["kind"] == "popup"), None))
                diag = command("describe")["diagnostics"]["candidates"]
                assert any(c["plugin_class_match"] and c["target_listed"] and c["owner"] == "none" for c in diag), diag
                assert any(c["class_name"] == "CantabileUnrelatedPrivateFixture" and not c["target_listed"] for c in diag), diag
                input_to(private, [dict(op="click", x=20, y=20, button="left"), dict(op="text", text="private popup")])
                popup_edit=ctypes.windll.user32.FindWindowExW(ctypes.c_void_p(private["handle"]),None,"EDIT",None)
                ctypes.windll.user32.SendMessageW(popup_edit,0x000D,256,ctypes.cast(text,ctypes.c_void_p))
                assert text.value == "private popup", repr(text.value)
                input_to(private, [dict(op="click",x=220,y=80,button="left"),dict(op="key_press",key="Escape")])
                wait(lambda: len(status()["windows"]) == 1)
                assert user.IsWindow(ctypes.c_void_p(private["handle"])), "Fixture must retain its hidden popup"
                assert not command("describe")["last_input_error"], command("describe")

                # No confirmation UI: only a new native FILE dialog after VST input is admitted.
                # A newly created generic #32770 must remain excluded.
                def generic_count():
                    return len([c for c in command("describe")["diagnostics"]["candidates"]
                                if c["class_name"]=="#32770" and c["visible"] and c["top_level"]])
                before_generic=generic_count()
                input_to(window(),[dict(op="click",x=300,y=170,button="left"),dict(op="key_press",key="F12")])
                wait(lambda: generic_count()>before_generic)
                assert len(status()["windows"])==1,command("describe")
                input_to(window(),[dict(op="key_press",key="F11")])
                dialog=wait(lambda: next((w for w in status()["windows"] if w["kind"]=="popup"),None))
                diagnostic=command("describe")["diagnostics"]
                assert diagnostic["version"]==3
                assert any(c["automatic_file_dialog"] and c["target_listed"] for c in diagnostic["candidates"]),diagnostic
                assert not any(c["class_name"]=="CantabileVstWindowShareConsent" for c in diagnostic["candidates"]),diagnostic
                kernel=ctypes.WinDLL("kernel32",use_last_error=True)
                kernel.OpenThread.argtypes=[ctypes.c_uint,ctypes.c_bool,ctypes.c_uint]
                kernel.OpenThread.restype=ctypes.c_void_p
                kernel.WaitForSingleObject.argtypes=[ctypes.c_void_p,ctypes.c_uint]
                kernel.CloseHandle.argtypes=[ctypes.c_void_p]
                user.GetWindowThreadProcessId.argtypes=[ctypes.c_void_p,ctypes.c_void_p]
                dialog_thread=user.GetWindowThreadProcessId(ctypes.c_void_p(dialog["handle"]),None)
                thread_handle=kernel.OpenThread(0x00100000,False,dialog_thread)
                assert thread_handle,"Cannot observe fixture picker thread lifetime"
                # Native filename field: Alt+N navigation, Unicode typing, Tab and Escape.
                input_to(dialog,[dict(op="key_press",key="N",modifiers=["Alt"]),dict(op="text",text="native-thread-test.mid")])
                matches=[]
                callback_type=ctypes.WINFUNCTYPE(ctypes.c_bool,ctypes.c_void_p,ctypes.c_ssize_t)
                def read_edit(h,unused):
                    cls=ctypes.create_unicode_buffer(128)
                    user.GetClassNameW(ctypes.c_void_p(h),cls,128)
                    if cls.value.lower()=="edit":
                        value=ctypes.create_unicode_buffer(256)
                        user.SendMessageW(h,0x000D,256,ctypes.cast(value,ctypes.c_void_p))
                        if value.value=="native-thread-test.mid": matches.append(h)
                    return True
                callback=callback_type(read_edit)
                user.EnumChildWindows.argtypes=[ctypes.c_void_p,callback_type,ctypes.c_ssize_t]
                user.EnumChildWindows(ctypes.c_void_p(dialog["handle"]),callback,0)
                assert matches,"Native file dialog did not receive filename text"
                assert not command("describe")["last_input_error"],command("describe")
                input_to(dialog,[dict(op="key_press",key="Tab"),dict(op="key_press",key="Escape")])
                wait(lambda: len(status()["windows"])==1)
                try:
                    assert kernel.WaitForSingleObject(thread_handle,5000)==0,"Picker thread did not exit"
                finally:
                    kernel.CloseHandle(thread_handle)
                assert not command("describe")["last_input_error"], command("describe")
                lost=command("input",window_id=dialog["window_id"],geometry=dialog["geometry"],actions=[dict(op="key_press",key="Enter")])
                assert not lost["ok"],lost
                trace = command("describe")["diagnostics"]["input_trace"]
                assert trace and all("key" not in t and "text" not in t and "handle" not in t for t in trace), trace
                # Native button -> controller performEdit -> audio processor -> persisted standard state.
                input_to(window(), [dict(op="click", x=50, y=75, button="left")])
                assert command("snapshot")["ok"]
                state = (root / "editor.vstpreset").read_bytes()
                assert b"VST3" == state[:4]
                assert struct.pack("<d", 0.75) in state
                # Owned modal dialog remains visible and operable while the plug-in's call stack is blocked.
                input_to(window(), [dict(op="click", x=300, y=170, button="left"), dict(op="key_press", key="F6")])
                wait(lambda: any(v["kind"] == "popup" for v in status()["windows"]))
                popup = window("popup")
                popup_diagnostic = command("describe")["diagnostics"]["candidates"]
                assert any(c["class_name"] == "#32770" and c["target_listed"] and c["root_owner"] == editor_id for c in popup_diagnostic)
                input_to(popup, [dict(op="key_press", key="Escape")])
                wait(lambda: len(status()["windows"]) == 1)
                # Held modifiers, explicit down/up and bounded drag/wheel/double click paths.
                input_to(window(), [dict(op="key_down", key="Control"), dict(op="key_press", key="A"), dict(op="key_up", key="Control"),
                    dict(op="drag", button="left", path=[dict(x=300,y=170),dict(x=310,y=180)]),
                    dict(op="wheel", x=300, y=170, delta=-120),dict(op="double_click", x=300, y=170, button="left")])
                # Real same-instance process() output; no new plugin is loaded between generation and capture.
                conductor = b"\x00\xff\x51\x03\x07\xa1\x20\x8f\x00\xff\x2f\x00"
                (root / "input.mid").write_bytes(b"MThd" + struct.pack(">IHHH", 6, 1, 1, 480) + b"MTrk" + struct.pack(">I",len(conductor)) + conductor)
                report = command("capture", max_seconds=8)
                assert report["ok"] and report["capture_status"] == "captured" and report["event_count"] == 2, report
                assert (root / "generated.mid").read_bytes()[:4] == b"MThd"
                old = window()
                input_to(old, [dict(op="key_press",key="F8")])
                wait(lambda: window()["geometry"] != old["geometry"])
                bad = command("input", window_id=old["window_id"],geometry=old["geometry"],actions=[dict(op="key_press",key="F5")])
                assert not bad["ok"] and bad["error"]["code"] == "EDITOR_STALE_FRAME", bad
                input_to(window(), [dict(op="key_press",key="F9")])
                bounded = command("describe")["diagnostics"]
                assert bounded["truncated"] and len(bounded["candidates"]) <= 128, bounded
                assert bounded["candidates"][0]["is_editor"], bounded
                assert any(not c["same_editor_thread"] for c in bounded["candidates"]), bounded
                assert command("close")["ok"]
                assert process.wait(timeout=10) == 0
            finally:
                if process.poll() is None:
                    process.kill()
                    process.wait(timeout=10)
    print("Windows editor input, popups, state and same-instance MIDI capture passed")


if __name__ == "__main__":
    main(*sys.argv[1:])
