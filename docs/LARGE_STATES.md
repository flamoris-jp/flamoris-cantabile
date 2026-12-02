# Large VST3 states (development source; workstation update pending)

An installed instrument whose standard preset exceeds 1 MiB can now be captured
up to **100 MiB (104,857,600 bytes), including the preset container**. The editor,
script/state-artifact handoff, sound shelf, restore and renderer use that bound.
This is a source change, not evidence that an installed workstation was updated
or that a commercial instrument restored audibly. Publication/deployment is held.

## Storage and compatibility

States through 1 MiB keep the existing `state_base64` representation. Existing
projects and sound records remain readable without migration. Larger new states
use a native instrument field instead:

```json
"state_ref": {
  "sha256": "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
  "size_bytes": 2097152,
  "class_id": "AABBCCDDEEFF00112233445566778899"
}
```

`state_base64` and `state_ref` are mutually exclusive. The native project owns
the reference, revision and Undo/Redo. The existing private workspace owns
immutable `.vstpreset` payloads under `instrument-states/`, addressed by SHA-256.
The metadata never contains a filesystem path. Retaining an identical state
reuses its payload. Restoring checks size, full hash, standard container and
plugin class before the worker runs. A missing or changed payload fails
explicitly; it never falls back to a default sound.

**Back up/copy the workspace, including `instrument-states/`, `projects/`,
`sounds/` and its catalog.** A JSON project containing `state_ref` is not by itself
a portable preset bundle. Older builds reject the new instrument field; do not
overwrite the only workspace backup during downgrade. The ordinary explicit
state-save script/artifact route remains available for standard preset export.

## Bounds

| Resource | Bound |
| --- | --- |
| One standard state | 100 MiB |
| Inline state / direct base64 import | Existing 1 MiB |
| Compact host project JSON | Existing 2 MiB |
| Host request JSON / native request JSON | Existing 4 MiB / 32 MiB |
| Managed state payload retention | 1 GiB, at most 256 payloads |
| Sound shelf logical state total | 1 GiB, existing 128 sound records |
| State data in one band snapshot | 512 MiB, existing 32 active parts |
| Export artifact/workspace quota | Existing 128 MiB / 512 MiB |

Large states do not travel in MCP project responses or history entries. GUI
snapshot and host-owned preset artifacts support the larger size; direct
`instrument_state_import` base64 ingress keeps its existing smaller schema.
Large states do not increase the project/event, image, MIDI or transport bounds.

Payloads are deliberately retained across project edits, Undo/Redo and restarts.
There is no automatic pruning that could invalidate an older saved project or
history entry. Failed edits can leave a bounded unreferenced cached payload.
Retention exhaustion fails before the next native edit. No arbitrary path,
plugin-private API, sample discovery or licensing bypass is introduced.

## Verification

The native ABI test round-trips maximum-size reference metadata through save-like
JSON reload, Undo and audio planning, rejecting malformed and ambiguous fields
without mutating the project. The .NET storage harness uses a synthetic standard
preset of exactly 100 MiB, tests +1 byte rejection, restart, deduplication,
corruption, class mismatch, links and quota exhaustion. The Windows SDK fixture
also generates a real >2 MiB state through its editor, exercises shelf assignment
and host restart, then restores it for live and non-GUI MIDI capture. Synthetic
fixture acceptance and actual commercial-instrument listening remain separate.
