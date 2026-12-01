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
                w = window()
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
                assert text.value == "Akino 愛乃🦑", repr(text.value)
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
                assert command("close")["ok"]
                assert process.wait(timeout=10) == 0
            finally:
                if process.poll() is None:
                    process.kill()
                    process.wait(timeout=10)
    print("Windows editor input, popups, state and same-instance MIDI capture passed")


if __name__ == "__main__":
    main(*sys.argv[1:])
