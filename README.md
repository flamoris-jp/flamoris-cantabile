# FLAMORIS Cantabile 🎹

**Headless MIDI editing and offline audio rendering with a shared C++ engine.**

画面なしでMIDIを編集し、音楽を書き出すFLAMORIS音楽制作ツールです。将来のWindows GUIも同じ編集エンジンを利用します。

**Status: development — [v0.1.0 preview published](https://github.com/flamoris-jp/flamoris-cantabile/releases/tag/v0.1.0).** The repository is public. Linux Docker/Updater installation, 18-tool Hub access, guarded MIDI editing, save/reopen and complete MIDI/WAV retrieval have been accepted in one deployment. Human playback was confirmed; Cubase import, compatible update, controlled restart, native MCP audio/model listening and the Windows GUI remain separate gates. See [acceptance evidence](docs/ACCEPTANCE.md).

**現在：公開プレビュー v0.1.0。** AIがCLI/MCPで音符やトラックを組み立て、MIDIと試聴用WAVを書き出せます。開発版のCantabileClientではVST 3による演奏、公開機能の読み取り、制限付きJSONスクリプトによる制御を実装しています。Windows GUIは未実装です。公開版・CI・商用音源の実機確認は別々に記録しています。

**CantabileClient in development.** The optional VST3 worker now supports
asynchronous installed-plugin discovery, native track assignments with independent
standard sound state, and sequential rendering of aligned float stems plus a
complete PCM mix. Inspector and bounded JSON scripts can target a track; long
scripts use background jobs with typed failure/rollback summaries. See
[catalog-backed projects and limits](docs/VST3_PROJECTS.md), the
[Windows preview guide](audio/vst3/README.md) and
[Inspector / Script Controller specification](docs/VST3_CONTROL.md).
Public test-plugin verification and commercial-instrument workstation acceptance
remain separate. Internal songwriting features, including Bandmate, are outside
this change. Production band acceptance is pending.

The development host also implements a [private sound shelf](docs/SOUND_SHELF.md):
durable individual states, category/role/tag search, isolated previews, and atomic
sound-to-track assignment with native Undo/Redo. State capture, restored audibility
and human review remain separate evidence; commercial-instrument acceptance is pending.

The development host also supports [VST3 output capture and sound-specific performance declarations](docs/VST3_PERFORMANCE.md): asynchronous MIDI capture, explicit append to a new native track, operator-selected standard preset ingress, and sourced MIDI/parameter declarations. SDK fixture acceptance is separate from commercial library and deployed Hub acceptance.

Development source now supports [100 MiB standard states](docs/LARGE_STATES.md)
through private workspace references for larger presets. Existing inline states
remain compatible; publication and commercial workstation restoration are pending.

An opt-in [persistent Windows VST3 editor](docs/VST3_EDITOR.md) adds scoped mouse,
key and Unicode input, FLAMORIS Capture screenshots of the editor and owned
popups, explicit native state commit and same-instance MIDI capture. This hosts
the vendor's own GUI; the Cantabile score GUI remains separate. Commercial
instrument and actual workstation screenshot acceptance remain pending.

Windows users can use the [GitHub CLI update launcher](audio/vst3/CantabileClient-Update.cmd)
to fetch the latest successful main Windows build without manually downloading
ZIPs. See [authentication, update selection and fallback behavior](audio/vst3/README.md#updating-on-windows-without-manually-downloading-zips).

An [experimental Windows Kontakt preparation adapter](docs/KONTAKT_PREPARATION.md)
adds registered `.nki`/`.nksn` metadata discovery and preparation in a fresh
visible VST3 editor through fixed official Lua loading calls. Applying the
resulting state uses existing native/shelf operations. Actual Kontakt/PLAYBOX
execution and listening remain workstation acceptance gates; a synthetic editor
test is not commercial-instrument support.

The development host can also select paced VST rendering and startup wait through
`CANTABILE_VST3_REALTIME` / `CANTABILE_VST3_WARMUP_MS`. An EZkeys 2 workstation
CLI test was accepted with the original Cubase MIDI, a saved Follow Host OFF
preset, real-time processing and a 5000 ms startup wait. Commercial-instrument
MCP/Hub acceptance remains a separate workstation check.

## What it is / 何者か

Cantabile owns its music project, native typed edits and Undo/Redo, MIDI import/export, project persistence, and offline render jobs. CLI and MCP operate the same C++20 core through a small C ABI. The .NET 10 host reuses FLAMORIS MCP Core and Logging.

曲データと編集履歴の正本はCantabileが持ちます。MCP Hubは接続集約、Updaterは配布・更新を担当します。CubaseのプロジェクトやSynthesizer Vの歌声エンジンは、それぞれのアプリが所有します。

## Implemented features / 実装済みの機能

| Area | Current implementation |
| --- | --- |
| Native core | C++20, stable IDs, integer ticks, atomic edits, revision conflicts, Undo/Redo |
| Editing | Tracks/events, notes, CC/program/pitch/pressure, meta/lyrics/markers/SysEx; transpose and quantize |
| MIDI | SMF Type 0/1, PPQ, running status import, event ordering and opaque payload preservation |
| Files | JSON project save/load; MCP workspace operations and bounded artifact transfer with digests |
| MCP | Shared FLAMORIS permissions/guards and WSS provider; official SDK stdio; one editing authority |
| Audio | Real offline FluidSynth + separately installed SoundFont; stereo PCM16 WAV, cancellation, result retrieval |
| VST 3 control (development) | Async installed-plugin catalog; native track instances/state; targeted Inspector/scripts; independent float stems and float64-summed PCM mix; bounded jobs/cancellation |
| Distribution | Nonroot Dockerfile, Updater candidate generator, image/source/digest checks, retained data layout |

### Supported boundary / 対応範囲

Imported note-on/off messages remain raw events to preserve overlaps, unmatched notes and release values. Composed notes support pitch/duration/velocity edits. RPN/NRPN/14-bit controllers are preserved as their underlying events. See the [exact MIDI and ABI contract](docs/PROTOCOL.md).

Type 2, SMPTE timing, extended/unknown chunks and malformed input fail explicitly. History is bounded and session-local; project saves do not persist Undo history.

The first audio backend uses a configured SoundFont and MIDI bank/program events. **The optional CantabileClient development build implements catalog-backed multi-instrument projects and aligned full-song stems/mix, with public standard control APIs. Commercial-instrument band acceptance, internal phrase generation, range rendering and the Windows GUI remain pending.** Unsupported instrument settings fail instead of being silently substituted.

Audio creation and complete-byte retrieval have been verified independently, and the operator has listened to the retrieved audio. Native MCP audio presentation and actual model listening still require separate client acceptance; a WAV file alone does not establish that the AI heard it.

### Composition workflow / 作曲から作品へ

1. A human or AI composes notes, tracks, tempo changes and MIDI events through the shared editing engine, then saves the editable Cantabile project.
2. Export standard MIDI for a DAW, or render a WAV with the separately configured FluidSynth SoundFont and retrieve the complete file through MCP.
3. Listen, revise and use the result in the next production stage. In the reported **Happinesses** experiment, a Cantabile composition was arranged and sung by **Suno**, then used for an anime-opening-style MV.

Cantabile provides editable composition data and instrument rendering. It does not contain a generative composition model, Suno integration or a vocal-synthesis engine. Suno arrangement/vocals and DAW work happen outside Cantabile; the workflow above is a production example, not a bundled integration.

## Build and try / 画面なしで試す

Prerequisites: CMake 3.20+, C++20 compiler, nlohmann/json 3.11+ headers, Python 3.12 for examples/tests. The MCP host also needs the .NET SDK selected by global.json.

~~~bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel 2
ctest --test-dir build --output-on-failure -C Release
~~~

If JSON headers have no CMake package, add -DJSON_INCLUDE_DIR=/path/to/include. Windows uses the same CMake project; Windows runtime acceptance remains pending.

Create an original eight-bar project in a new file, then export MIDI:

~~~bash
python3 examples/create_demo.py /tmp/first-song.cantabile.json
build/cantabile-cli validate /tmp/first-song.cantabile.json
build/cantabile-cli export-midi /tmp/first-song.cantabile.json /tmp/first-song.mid
~~~

Import the MIDI into Cubase and assign instruments. MIDI does not contain a complete arbitrary VST preset; native project/audio settings and external DAW state remain separate.

With a separately installed FluidSynth runtime and licensed SoundFont:

~~~bash
build/audio/cantabile-render --midi /tmp/first-song.mid --soundfont /path/to/bank.sf2 --output /tmp/first-song.wav
~~~

The WAV path must be new. No display server, sound card, GPU or model API is used.

## MCP / Docker / Updater

- [Native ABI, commands, MIDI scope and limits](docs/PROTOCOL.md)
- [MCP host setup and tools](host/README.md)
- [Renderer and audio tests](audio/README.md)
- [VST 3 Inspector, restricted scripts and commercial-instrument test procedure](docs/VST3_CONTROL.md)
- [Installed VST3 discovery, track states, asynchronous stems/mix and workstation gates](docs/VST3_PROJECTS.md)
- [Published preview and Docker/Updater distribution](packaging/README.md)
- [Acceptance evidence](docs/ACCEPTANCE.md)
- [Remaining roadmap](docs/ROADMAP.md)
- [Target design](docs/DESIGN.md)
- [Dependency licensing](THIRD_PARTY.md)

The published preview supplies a Linux/amd64 Docker archive, digested Updater catalog, image/source receipt, 18-tool Hub descriptor and license notices. The release workflow publishes verified assets; the local catalog generator only prepares candidates. Updater owns installation/lifecycle and MCP Hub owns routing. SoundFonts, credentials, endpoints and mount locations are configured separately by each deployment.

## FLAMORISの中での位置

[Organization map](https://github.com/flamoris-jp/.github) · [AI ecosystem](https://github.com/flamoris-jp/flamoris-ai/blob/main/docs/ai-ecosystem.md) · [Repository policy](https://github.com/flamoris-jp/flamoris-commons/blob/main/docs/repository-policy.md)

[Kachinco](https://github.com/flamoris-jp/flamoris-kachinco) is the reference for a shared native engine and product-owned headless session. Cantabile owns music separately. Common connection/diagnostic infrastructure remains with [MCP Core](https://github.com/flamoris-jp/flamoris-mcp-core) and [Logging](https://github.com/flamoris-jp/flamoris-logging).

## Repository principles

- Keep the repository focused on one clear responsibility.
- Treat current code, tests, documentation, and repository configuration as the source of truth.
- Keep public documentation portable: describe product/runtime contracts without publishing private hostnames, credentials, deployment topology, or machine-specific paths.
- Prefer explicit boundaries over speculative abstractions.
- Keep secrets, credentials, tokens, and private data out of source control and logs.
- Add tests where practical and document externally visible behavior.
- Inspect existing FLAMORIS shared packages before introducing duplicate infrastructure.
- AI-assisted development is welcome; submitted changes still require human review and responsibility.

## FLAMORIS

FLAMORIS is open-source software for creative work and AI-native production.

Use it however you like.

Commercial use is welcome and does not require permission. If you'd like, we'd be happy to hear what you used FLAMORIS for. This is completely optional.

FLAMORIS software is provided as-is. We do not provide individual support or guaranteed assistance.

If you run into trouble, let your AI assistant read the repository, documentation, Issues, tests, logs, and source code and help you solve it.

If FLAMORIS helps you or you find it interesting, your support helps fund development and keeps the project growing. 🌱

<sub>Mostly GPU bills.</sub>

---

## FLAMORISについて

FLAMORISは、クリエイティブ制作とAIネイティブな制作環境のためのオープンソースソフトウェアです。

勝手に使ってください。改造しても、組み込んでも、面白いものや変なものを作ってもOKです。

商用作品や製品で使う場合も許可は不要です。もしよければ「こんなのに使ったよ」と教えてもらえるとうれしいです。もちろん強制ではありません。

FLAMORISのソフトウェアは現状のまま提供されます。個別サポートや動作保証はありません。

困ったときは、README、ドキュメント、Issue、テスト、ログ、ソースコードをあなたのAIに読ませて、自己サポートしてもらってください。

もしお役に立てたり、面白いと思っていただけたなら、開発費用をご支援いただけるとうれしいです。FLAMORISは元気になって育ちます。🌱

<sub>主にGPU代とか。</sub>

## License

Code in this repository is licensed under the [Apache License 2.0](LICENSE), unless otherwise noted.

AI models, model weights, datasets, media, and other non-code assets may use separate licenses. State their applicable licenses alongside those assets.
