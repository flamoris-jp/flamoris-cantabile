# Persistent visible VST3 editor (development)

Windows-only, opt-in editor hosting for one catalog-assigned native track. GUI
input, standard state commit and MIDI capture use the same live VST3 instance.
Commercial plugin compatibility and actual workstation WGC capture remain
separate from synthetic SDK tests. Existing Cubase/standalone instances are not
targets. The Cantabile score GUI remains separate.

## Setup and ownership

Use the complete Windows client package including `host/editor-capture/`. Source
builders run `audio/vst3/Build-EditorCapture.ps1` after building the host. It checks
out public Capture source at `e80316d3d34a17d27574392383c65974f2e38190` into ignored
`.deps/capture` and uses ProjectReference to its Core/Windows projects. No capture
implementation is copied. The private one-shot helper uses CaptureSession, WGC,
image limits and geometry validation without a second MCP connection.

Set `CANTABILE_VST3_EDITOR=true` before host startup, with an edit grant. Default
is disabled. Opening an editor enables observation/input for that visible worker
window and its owned popups; its title identifies AI control. Closing it, closing
the session, ending the host or losing the interactive desktop stops it. Plugins
still execute as the Windows user; this is target/process isolation, not an OS
sandbox restricting the plugin itself.

## Workflow and tools

All tools use existing Core `input` / revision-guard envelopes.

| Tool | Input and behavior |
| --- | --- |
| `vst_editor_open` | `track_id`; load assigned class/state, return `session_id` |
| `vst_editor_windows` | Track/session; list opaque IDs for editor and owned popups |
| `vst_editor_screenshot` | Track/session + `window_id`; one bounded image and single-use `frame_id` |
| `vst_editor_input` | Track/session + `frame_id`, `actions`; positions in returned image pixels |
| `vst_editor_state_commit` | Track/session; standard live state -> native Undo/Redo edit |
| `vst_editor_capture_begin` | Track/session, optional `max_seconds` 3..120; same-instance MIDI capture job |
| `vst_editor_close` | Track/session; kill worker, discard uncommitted changes |

Assign an instrument, open, list windows, capture, inspect, then send actions.
Replies mean **queued**, not vendor success. Poll windows until `pending_inputs`
is zero, inspect `last_input_error`, and capture again to verify results. A new
capture replaces the previous frame ID. Commit GUI state explicitly, then use
`project_save` to persist it. Replacing state clears stale shelf/performance
identity. Arbitrary GUI actions are not native Undo entries; state commit is.

### Window and input diagnostics

`vst_editor_windows` also returns `diagnostics` (version 3). Tool count and input
schemas are unchanged. On each explicit listing, the worker observes at most 128
of its own top-level/child windows across threads. Other processes are filtered
before retaining metadata. This scan is not performed by the regular status
timer and never adds a window to the screenshot/input allowlist.

Candidates report class, thread, visibility/enabled state, parent, owner, root,
root owner and menu owner. Relations use response-local `d...` diagnostic IDs;
`none` means no relation and `outside_snapshot` means a relation not present in
this bounded snapshot. Diagnostic IDs cannot be used as `window_id`. Numeric
process/thread IDs identify only the isolated worker; native handles, titles,
file paths and window contents are not returned. `truncated` flags an incomplete
snapshot. The host explicitly projects allowed metadata fields.

### Plugin popups and automatic native file dialogs

An unowned popup on the editor thread is admitted only when its exact native
class atom, registration module and class procedure match a class used by a
child of the attached VST view. Both the registration module and procedure must
resolve to the configured VST3 binary (including its standard x64 bundle path).
Same process, class-name prefix or shared DLL alone are insufficient. Standard
system classes and other private classes from the same VST remain excluded.
Private classes implemented in a separate GUI DLL fail closed. Unsupported custom dialogs are not adopted automatically. No JUCE code is copied into Cantabile.

Mouse-down delivery asks the approved target for its `WM_MOUSEACTIVATE` policy.
`MA_NOACTIVATE` preserves the existing focus instead of forcing focus onto a
menu. Activation-and-eat results suppress that down event. Window provenance and
identity are rechecked after the activation/focus callbacks. Diagnostics record
`activation_result` and `focus_requested` without mouse coordinates or content.
This addresses a separately measured case where the File popup became visible
but disappeared before Import received its click. Commercial acceptance of this
activation path remains separate from the synthetic no-focus menu regression.

Native file dialogs are recognized without confirmation UI. After a validated
click, drag or key action on an already-authorized VST window, the worker records
its pre-existing native dialog handles and opens a 15-second recognition interval.
The first unique new visible/enabled `#32770` must contain the native shell view,
an edit control and a button, all in the worker process. Generic dialogs and
pre-existing dialogs (including hidden ones) are excluded. Multiple eligible
candidates fail closed. Mouse movement, text alone and rejected input do not
start a new interval. A release/failure cancels an unused interval.

The interval admits at most one dialog, then closes. Admission binds the worker
process, owning thread, native class and a window-lifetime property. Closing or
replacing the window revokes it. At most 16 live file dialogs are retained.
Same-process owned descendants of an admitted dialog inherit its relationship;
other windows remain excluded. No title, filename or filesystem contents are
read to classify a dialog. Recognition inspects at most 64 native dialogs and
256 child controls, and the view-class refresh remains throttled.

For a recognized secondary-thread window, input temporarily joins only that
window's same-process input queue to resolve its focus and keyboard state, then
detaches. Every message still passes window identity, geometry, visibility,
enabled-state and provenance checks. There is no foreground-window or desktop
fallback. Native keyboard state is restored from the bounded virtual batch after
joining because Windows resets it on `AttachThreadInput`.

`automatic_file_dialog` identifies an admitted dialog or its owner-linked family;
`window_access` is `scoped_automatic`. There is no confirmation window, sharing
request action, consent timeout, diagnostic-ID adoption or saved permission.
Diagnostic IDs remain observation-only. The old `request_window_share` action is
rejected. Standard native file dialogs outside these provenance/structure bounds
remain unsupported instead of expanding to arbitrary worker or desktop windows.
The timing/structure relationship is a compatibility boundary inside a one-VST
worker, not an OS sandbox against malicious plugin code.

| Field/reason | Meaning |
| --- | --- |
| `ownership_allowed` | Current `owns()` result, before visibility/list registration |
| `legacy_enumerated` | Eligible for current thread-only top-level enumeration |
| `target_listed` | Present in the operational window list |
| `different_thread` | Window is on another thread; still excluded from input |
| `owner_chain_reaches_editor` | Read-only root + `GW_OWNER` chain reaches the editor (same worker process, at most 32 links) |
| `no_editor_owner_chain` | No observed root-owner/menu-owner or bounded owner-chain relationship to this editor |
| `root_owner_mismatch` | Explicit ownership chain reaches the editor, but the current `GA_ROOTOWNER` policy does not |
| `hidden` | Window is invisible |
| `child_not_enumerated` | Child control, not a separately listed top-level target |
| `registration_failed_or_limit` | Otherwise eligible, but identity registration/64-window limit excluded it |

`gui` reports the editor thread's active/focused/capture/menu-owner relations
and native GUI flags. `input_trace` contains the last batch's final 16 dispatched
messages: message type, target class, focus match/fallback, child status and route
(`window_message` or `native_dialog`). It excludes key values, typed text and
coordinates. It records routing, not vendor success. Existing `pending_inputs`
and `last_input_error` remain authoritative for queue/error state.

For a missing import dialog, compare listings before opening it, while it is
open and after closing it. If remote menu activation fails, open the dialog
manually once to measure its relationship independently. For menu/shortcut
failures, capture the editor, send one action, drain the queue and inspect the
trace and a new screenshot. Do not infer that finding a dialog fixes menu input.

Synthesizer V Studio 2 Plugin measurements found two distinct cases: clicking
File created an unowned same-thread JUCE window using the embedded view's class;
its manually opened native import dialog was an unowned `#32770` on another
thread of the same worker. At `a96e66622b99c352dcaa698fdce0ce3987024972`, the
Windows workstation verified File → Import, automatic dialog detection without
confirmation, screenshot capture, filename text entry, Tab and Escape cancellation.
Cancellation exposed a trailing key-release error when the vendor hid its window;
hidden targets now drain only queued release events, just like destroyed targets.
The regression fixture retains a hidden popup and checks that no error remains.
The follow-up workstation run at `6845aaede31479b020410079715ee0cb7fc6c382`
still reported a trailing release error. The queue-join failure path now also
drains trailing release events, and target loss uses one check to avoid a race
between separate release and general-input checks. Other input retains its
failure behavior. The fixture now starts each file picker on
its own thread and verifies that the thread exits after Escape. Diagnostics use
`release_thread_unavailable` for a release discarded at the queue-join boundary.
Actual file import and AVER singing remain unverified. Ctrl+Shift+I still did not
open the import dialog and remains a separate input-compatibility issue.
Cross-process windows remain excluded.

Audio processing runs with transport stopped while the editor is open, passing
GUI parameter changes to the processor and discarding audio. This is not live
sound-card monitoring. To collect generated notes, select the vendor's MIDI Out
mode and start editor capture. It processes the current track/time map on that
same instance while input is blocked. Poll `vst_job_status`, then use existing
`vst_capture_preview` / `vst_capture_import` on its paired MIDI/report artifacts.
Zero events is a distinct result. No state commit or note import is automatic.
Provenance records actual pre-capture state. Cancelling capture kills the editor;
vendor-UI rollback is not claimed.

## Input contract

### High-DPI editor behavior (development, Issue #30)

The worker verifies effective Per-Monitor V2 awareness before loading the VST
module. It queries the optional `IPlugViewContentScaleSupport` interface after
attachment and notifies it of the window's actual DPI divided by 96 (1.75 at
175%). It does not multiply the plug-in's existing view size itself. Unsupported
or rejected scale notifications are reported, not presented as successful scaling.
`WM_DPICHANGED` applies the suggested window rectangle, releases pending input,
invalidates old frames and updates the content scale. Window-frame sizing uses
the target window's DPI.

`vst_editor_windows` adds per-window `dpi` and `dpi_awareness` (Windows enum:
0 unaware, 1 system-aware, 2 per-monitor-aware), plus `scaling` with the requested
factor, interface support/acceptance and effective PMv2 thread status.
`vst_editor_screenshot` adds bounded `geometry` diagnostics: source/output and
client dimensions, independent X/Y image scales, client-relative frame offsets
and DPI. Native handles, window titles and absolute desktop origins remain
private. Capture DPI must agree with the worker's window DPI.

Image-relative positions map through exact integer source/output ratios into
physical client pixels. Windows scale is not applied a second time. Title bars
and other non-client pixels are rejected before input is queued. Every drag point
uses the same transform. JPEG screenshots keep the selected size (max edge 1600)
while Capture may lower quality to fit its existing 1 MiB limit; they no longer
silently reduce dimensions based on picture content. If that byte budget cannot
be met at the selected size, capture fails explicitly.

Mouse messages now keep the authorized input queue's `GetKeyState` button state
consistent with down/up message flags. This does not emulate global cursor or
`GetAsyncKeyState` input. Plugins that require physical input remain outside the
message-only contract.

Portable tests cover more than two million points across full/shrunken captures,
175% DPI, independently rounded X/Y scales, negative monitor origins, cropped
regions and non-client/invalid metadata rejection. The Windows SDK fixture checks
actual content-scale notification and a control that requires both mouse message
flags and queue-local button state. These tests do not establish commercial
EZdrummer acceptance. Workstation retesting at 175% must check text size,
screenshots and toolbar/menu/panel input separately. The previously verified
workaround is **View → Song Creator** to open and the panel's **X** to close;
do not claim the toolbar is fixed until that direct button is retested.

Each action is a closed object with `op`:

| Operation | Other fields |
| --- | --- |
| `click`, `double_click`, `mouse_down`, `mouse_up` | `x`, `y`, `button`: left/right/middle |
| `mouse_move` | `x`, `y` |
| `drag` | `button`, `path`: 2..128 `{x,y}` points |
| `wheel` | `x`, `y`, `delta`: -1200..1200, optional `horizontal` boolean |
| `key_press` | `key`, optional unique `modifiers`: Control/Shift/Alt |
| `key_down`, `key_up` | `key`; modifiers balanced within one batch |
| `text` | `text`: <=4096 UTF-8 bytes, Unicode WM_CHAR, no clipboard |
| `release_all` | None |

Keys: A..Z, 0..9, F1..F24, Enter, Tab, Escape, Space, Backspace, Delete, Insert,
Left/Right/Up/Down, Home/End, PageUp/PageDown, Control/Shift/Alt, Num0..Num9,
Multiply/Add/Subtract/Decimal/Divide, Semicolon/Equal/Comma/Minus/Period/Slash,
Backquote/BracketLeft/Backslash/BracketRight/Quote. Use `text` for literal text.
Keyboard navigation follows the native plugin/control's own message handling.

Limits: 128 actions, 16 KiB action JSON, 4096 queued native events. Input uses
owned-window messages, never global SendInput, cursor moves, clipboard access or
forced foreground activation. Win keys and shell/task-switch combinations are
unsupported. Held input is released on failure/termination or after five seconds
without a new batch. Plugins requiring raw/physical input may reject messages.

Screenshot scale/DPI/origin are mapped back to client pixels; every drag point
is checked. Title bars and positions outside the client area are rejected. Live
window identity, ownership, visibility and geometry are rechecked on dispatch.
Moves, resize, DPI/enabled changes and replaced windows require a new capture.
Same-process unrelated top-level windows are excluded. Owned modal windows,
proven plugin-class popups and automatically recognized native file dialogs are
supported; cross-process browsers are unsupported. Minimized/hidden or
protected content has no broader desktop fallback. GUI effects may be partial
when a window changes mid-batch: inspect and recapture before continuing.

One editor, 64 visible owned windows, 30-minute lifetime and existing bounded
process/output/workspace quotas apply. UI input is suspended during MIDI capture.

## Validation

Portable tests exercise actual closed input decoding and prohibited keys/points.
The stdio regression verifies SDK image blocks and error exclusion. Windows CI
uses an original synthetic VST3 to exercise native text, mouse generation, owned
modal operation, cross-thread owned/unowned diagnostic candidates, denied diagnostic-ID input,
automatic native file-dialog operation and pre-existing/generic-dialog exclusion, unrelated-window exclusion, stale geometry, processor state and
same-instance MIDI output. Fixtures are not packaged as instruments. Commercial
Melody Sauce, Virtual Pianist and Kontakt, vendor popup styles, mixed DPI and
physical WGC screenshots still need workstation acceptance.
