using System.Globalization;
using System.Text.Json;
using System.Text.Json.Nodes;
using Flamoris.Mcp.Core;

namespace Flamoris.Cantabile.Host;

// One visible worker, one assigned native track. No arbitrary HWND, process, path or desktop input over MCP.
internal sealed class VstEditor(Workspace workspace) : IAsyncDisposable
{
    private readonly SemaphoreSlim rpc = new(1);
    private readonly Dictionary<string, Frame> frames = new();
    private sealed record Frame(string Window, string Geometry, int Width, int Height, double ScaleX, double ScaleY,
        int OriginX, int OriginY, int ClientX, int ClientY);
    private Task<JsonElement>? lifetime;
    private CancellationTokenSource? stop;
    private string? directory, session, track, instrumentDigest;
    private long sequence;
    private volatile bool capturing;
    private string helper => Path.Combine(AppContext.BaseDirectory, "editor-capture", "cantabile-editor-capture.exe");
    internal bool IsOpen => session is not null && lifetime is { IsCompleted: false };
    internal static void DemandEnabled()
    {
        if (!OperatingSystem.IsWindows()) throw new McpFault("editor_platform_unsupported");
        if (Environment.GetEnvironmentVariable("CANTABILE_VST3_EDITOR")?.ToLowerInvariant() is not ("true" or "1"))
            throw new McpFault("editor_disabled");
    }
    internal JsonElement Open(string trackId, JsonElement instrument, VstCatalog.Entry entry, byte[]? state, CancellationToken token)
    {
        DemandEnabled();
        if (capturing) throw new McpFault("editor_busy");
        if (IsOpen) throw new McpFault("editor_already_open");
        Cleanup();
        string worker = Environment.GetEnvironmentVariable("CANTABILE_RENDERER") ?? "";
        if (!File.Exists(worker) || !File.Exists(helper)) throw new McpFault("editor_backend_unavailable");
        directory = workspace.CreateVstSandbox(); session = Guid.NewGuid().ToString("N"); track = trackId;
        instrumentDigest = Workspace.Digest(System.Text.Encoding.UTF8.GetBytes(instrument.GetRawText())); sequence = 0;
        var args = new List<string> { "editor", "--plugin", entry.Path, "--class-id", entry.ClassId, "--workspace", directory };
        if (state is not null) { string preset = Path.Combine(directory, "initial.vstpreset"); Workspace.AtomicWrite(preset, state, false); args.AddRange(["--preset", preset]); }
        stop = new CancellationTokenSource();
        // Reuse the bounded worker supervisor, including process-tree cleanup and safe environment.
        lifetime = WorkerProcess.Run(worker, args, directory, TimeSpan.FromMinutes(31), stop.Token,
            stdoutMaximum: 4 * 1024 * 1024, stderrMaximum: 4 * 1024 * 1024);
        try
        {
            _ = WaitFor("status.json", 65536, token, 30).GetAwaiter().GetResult();
            return JsonSerializer.SerializeToElement(new { session_id = session, track_id = track, visible = true,
                input_method = "owned_window_messages", state_committed = false });
        }
        catch { Close(); throw; }
    }
    internal void Demand(string expected, string trackId, JsonElement instrument)
    {
        if (!IsOpen || expected != session) throw new McpFault("editor_session_lost");
        if (track != trackId || instrumentDigest != Workspace.Digest(System.Text.Encoding.UTF8.GetBytes(instrument.GetRawText())))
        { Close(); throw new McpFault("editor_track_changed"); }
    }
    private async Task<JsonElement> WaitFor(string name, int limit, CancellationToken token, int seconds)
    {
        using var deadline = CancellationTokenSource.CreateLinkedTokenSource(token, stop!.Token);
        deadline.CancelAfter(TimeSpan.FromSeconds(seconds));
        try
        {
            while (true)
            {
                deadline.Token.ThrowIfCancellationRequested();
                if (lifetime is { IsCompleted: true })
                {
                    try { await lifetime; } catch (WorkerFailure e) { throw new McpFault(e.Code); }
                    throw new McpFault("editor_session_lost");
                }
                string path = Path.Combine(directory!, name);
                if (File.Exists(path))
                {
                    try
                    {
                        Workspace.DemandRegular(path);
                        // IPC responses are atomically replaced; allow rename while this snapshot is read.
                        using var stream = new FileStream(path,FileMode.Open,FileAccess.Read,FileShare.ReadWrite|FileShare.Delete);
                        if(stream.Length>limit)throw new McpFault("editor_response_limit");
                        using var bytes=new MemoryStream();var buffer=new byte[8192];int count;
                        while((count=stream.Read(buffer))!=0){if(bytes.Length+count>limit)throw new McpFault("editor_response_limit");bytes.Write(buffer,0,count);}
                        using var json=JsonDocument.Parse(bytes.ToArray(),new(){MaxDepth=32});return json.RootElement.Clone();
                    }
                    catch (IOException) { }
                }
                await Task.Delay(25, deadline.Token);
            }
        }
        catch (OperationCanceledException) when (!token.IsCancellationRequested) { throw new McpFault("editor_timeout"); }
    }
    private async Task<JsonElement> Command(JsonObject request, CancellationToken token, int seconds = 10)
    {
        await rpc.WaitAsync(token);
        try
        {
            if (!IsOpen) throw new McpFault("editor_session_lost");
            long current = ++sequence; request["sequence"] = current;
            string response = Path.Combine(directory!, "response.json"); File.Delete(response);
            Workspace.AtomicWrite(Path.Combine(directory!, "request.json"), JsonSerializer.SerializeToUtf8Bytes(request), false);
            var value = await WaitFor("response.json", 4 * 1024 * 1024, token, seconds);
            if (value.GetProperty("sequence").GetInt64() != current) throw new McpFault("editor_sequence");
            if (!value.GetProperty("ok").GetBoolean()) throw new McpFault(WorkerFailure.SafeCode(value.GetProperty("error").GetProperty("code").GetString()));
            return value;
        }
        catch (OperationCanceledException) { Close(); throw; }
        catch (McpFault e) when (e.Code == "editor_timeout") { Close(); throw; }
        finally { rpc.Release(); }
    }
    // Explicit projection keeps native handles and any future worker-only fields private.
    internal static JsonElement ProjectDiagnostics(JsonElement value)
    {
        string Text(JsonElement item, string key, int maximum = 512)
        {
            var text = item.GetProperty(key).GetString() ?? throw new McpFault("editor_response_invalid");
            if (text.Length > maximum) throw new McpFault("editor_response_limit");
            return text;
        }
        var candidates = value.GetProperty("candidates");
        var trace = value.GetProperty("input_trace");
        if (candidates.GetArrayLength() > 128 || trace.GetArrayLength() > 16) throw new McpFault("editor_response_limit");
        var gui = value.GetProperty("gui");
        return JsonSerializer.SerializeToElement(new {
            version = value.GetProperty("version").GetInt32(), scope = "worker_process_metadata_only",
            snapshot_id = value.TryGetProperty("snapshot_id",out var snapshot) ? snapshot.GetString() : null,
            worker_process_id = value.GetProperty("worker_process_id").GetUInt32(),
            editor_thread_id = value.GetProperty("editor_thread_id").GetUInt32(),
            truncated = value.GetProperty("truncated").GetBoolean(),
            candidates = candidates.EnumerateArray().Select(w => new {
                diagnostic_id = Text(w,"diagnostic_id",32), class_name = Text(w,"class_name"),
                thread_id = w.GetProperty("thread_id").GetUInt32(), same_editor_thread = w.GetProperty("same_editor_thread").GetBoolean(),
                is_editor = w.GetProperty("is_editor").GetBoolean(), top_level = w.GetProperty("top_level").GetBoolean(),
                visible = w.GetProperty("visible").GetBoolean(), enabled = w.GetProperty("enabled").GetBoolean(),
                owner = Text(w,"owner",32), parent = Text(w,"parent",32), root = Text(w,"root",32),
                root_owner = Text(w,"root_owner",32), menu_owner = Text(w,"menu_owner",32),
                owner_chain_reaches_editor = w.GetProperty("owner_chain_reaches_editor").GetBoolean(),
                plugin_class_match = w.TryGetProperty("plugin_class_match",out var matching) && matching.GetBoolean(),
                locally_shared = w.TryGetProperty("locally_shared",out var shared) && shared.GetBoolean(),
                ownership_allowed = w.GetProperty("ownership_allowed").GetBoolean(),
                legacy_enumerated = w.GetProperty("legacy_enumerated").GetBoolean(), target_listed = w.GetProperty("target_listed").GetBoolean(),
                exclusion_reasons = w.GetProperty("exclusion_reasons").EnumerateArray().Select(r => r.GetString()).Where(r =>
                    r is "different_thread" or "no_editor_owner_chain" or "root_owner_mismatch" or "hidden" or "child_not_enumerated" or "registration_failed_or_limit").Take(5).ToArray()
            }).ToArray(),
            gui = new { available = gui.GetProperty("available").GetBoolean(), flags = gui.GetProperty("flags").GetUInt32(),
                active = Text(gui,"active",32), focus = Text(gui,"focus",32), capture = Text(gui,"capture",32), menu_owner = Text(gui,"menu_owner",32) },
            input_trace = trace.EnumerateArray().Select(t => new { message = t.GetProperty("message").GetUInt32(),
                target_class = Text(t,"target_class"), focus_matches_target = t.GetProperty("focus_matches_target").GetBoolean(),
                focus_fallback = t.GetProperty("focus_fallback").GetBoolean(), route = Text(t,"route",32),
                activation_result = t.TryGetProperty("activation_result",out var activation) ? activation.GetInt32() : 0,
                focus_requested = t.TryGetProperty("focus_requested",out var requested) && requested.GetBoolean(),
                target_is_child = t.GetProperty("target_is_child").GetBoolean() }).ToArray()
        });
    }
    internal JsonElement Windows(CancellationToken token)
    {
        if (capturing) throw new McpFault("editor_busy");
        var value = Command(new() { ["op"] = "describe", ["diagnostics"] = true }, token).GetAwaiter().GetResult();
        var windows = value.GetProperty("windows").EnumerateArray().Select(w => new {
            window_id = w.GetProperty("window_id").GetString(), kind = w.GetProperty("kind").GetString(),
            width = w.GetProperty("width").GetInt32(), height = w.GetProperty("height").GetInt32(), enabled = w.GetProperty("enabled").GetBoolean() }).ToArray();
        return JsonSerializer.SerializeToElement(new { session_id = session, track_id = track, windows,
            pending_inputs = value.GetProperty("pending_inputs").GetInt32(), last_input_error = value.GetProperty("last_input_error").GetString(),
            window_share_status = value.TryGetProperty("window_share_status",out var shareStatus) ? shareStatus.GetString() : "none",
            diagnostics = value.TryGetProperty("diagnostics", out var diagnostic) ? ProjectDiagnostics(diagnostic) : (JsonElement?)null });
    }
    internal McpResult Screenshot(string windowId, CancellationToken token)
    {
        if (capturing) throw new McpFault("editor_busy");
        var status = Command(new() { ["op"] = "describe" }, token).GetAwaiter().GetResult();
        DemandNoLocalConsent(status);
        if (status.GetProperty("pending_inputs").GetInt32() != 0) throw new McpFault("editor_busy");
        var target = status.GetProperty("windows").EnumerateArray().FirstOrDefault(w => w.GetProperty("window_id").GetString() == windowId);
        if (target.ValueKind == JsonValueKind.Undefined) throw new McpFault("editor_target_lost");
        var result = WorkerProcess.Run(helper, [target.GetProperty("handle").GetUInt64().ToString(CultureInfo.InvariantCulture)], directory!,
            TimeSpan.FromSeconds(10), token, stdoutMaximum: 2 * 1024 * 1024).GetAwaiter().GetResult();
        var current = Command(new() { ["op"] = "describe" }, token).GetAwaiter().GetResult();
        DemandNoLocalConsent(current);
        if (!current.GetProperty("windows").EnumerateArray().Any(w => w.GetProperty("window_id").GetString() == windowId &&
            w.GetProperty("geometry").GetString() == target.GetProperty("geometry").GetString())) throw new McpFault("editor_stale_frame");
        var meta = result.GetProperty("metadata"); var geometry = meta.GetProperty("geometry"); var roi = meta.GetProperty("roi");
        byte[] bytes = Convert.FromBase64String(result.GetProperty("image_base64").GetString()!);
        if (bytes.Length > 1024 * 1024 || bytes.Length != meta.GetProperty("byteLength").GetInt32()) throw new McpFault("editor_image_limit");
        string frameId = Guid.NewGuid().ToString("N"); frames.Clear();
        frames[frameId] = new(windowId, target.GetProperty("geometry").GetString()!, meta.GetProperty("outputWidth").GetInt32(), meta.GetProperty("outputHeight").GetInt32(),
            meta.GetProperty("scaleX").GetDouble(), meta.GetProperty("scaleY").GetDouble(),
            geometry.GetProperty("desktopOriginX").GetInt32() + roi.GetProperty("x").GetInt32(),
            geometry.GetProperty("desktopOriginY").GetInt32() + roi.GetProperty("y").GetInt32(),
            target.GetProperty("left").GetInt32(), target.GetProperty("top").GetInt32());
        return new(JsonSerializer.SerializeToElement(new { session_id = session, window_id = windowId, frame_id = frameId,
            width = meta.GetProperty("outputWidth").GetInt32(), height = meta.GetProperty("outputHeight").GetInt32(), coordinates = "image_pixels" }))
            { Image = new McpImage(meta.GetProperty("mimeType").GetString()!, bytes) };
    }
    internal static void DemandNoLocalConsent(JsonElement status)
    {
        if(status.TryGetProperty("window_share_status",out var value)&&value.GetString()=="pending")
            throw new McpFault("editor_local_confirmation_pending");
    }
    internal JsonElement Input(string frameId, JsonElement actions, CancellationToken token)
    {
        if (capturing) throw new McpFault("editor_busy");
        if (!frames.Remove(frameId, out var frame)) throw new McpFault("editor_stale_frame");
        var converted = JsonNode.Parse(actions.GetRawText())!.AsArray();
        void Point(JsonNode p)
        {
            double x = p["x"]!.GetValue<double>(), y = p["y"]!.GetValue<double>();
            if (!double.IsFinite(x) || !double.IsFinite(y) || x < 0 || y < 0 || x >= frame.Width || y >= frame.Height) throw new McpFault("editor_outside_window");
            p["x"] = checked((int)Math.Floor(x / frame.ScaleX + frame.OriginX - frame.ClientX));
            p["y"] = checked((int)Math.Floor(y / frame.ScaleY + frame.OriginY - frame.ClientY));
        }
        foreach (var a in converted)
        {
            if (a!["x"] is not null || a["y"] is not null) Point(a);
            if (a["path"] is JsonArray path) foreach (var p in path) Point(p!);
        }
        return Command(new() { ["op"] = "input", ["window_id"] = frame.Window, ["geometry"] = frame.Geometry, ["actions"] = converted }, token).GetAwaiter().GetResult();
    }
    internal byte[] State(CancellationToken token)
    {
        if (capturing) throw new McpFault("editor_busy");
        _ = Command(new() { ["op"] = "snapshot" }, token).GetAwaiter().GetResult();
        return Workspace.ReadBounded(Path.Combine(directory!, "editor.vstpreset"), SoundShelf.MaximumStateBytes);
    }
    internal void Committed(JsonElement instrument) => instrumentDigest = Workspace.Digest(System.Text.Encoding.UTF8.GetBytes(instrument.GetRawText()));
    internal async Task<JsonElement> Capture(BandRenderer.Part part, VstCapture capture, long revision, int seconds, Action<int,int> progress, CancellationToken token)
    {
        string captureDirectory=directory!;
        progress(0, 1);
        Workspace.AtomicWrite(Path.Combine(captureDirectory, "input.mid"), part.Midi, true);
        var report = await Command(new() { ["op"] = "capture", ["max_seconds"] = seconds }, token, seconds + 15);
        byte[] state = Workspace.ReadBounded(Path.Combine(captureDirectory, "editor.vstpreset"), SoundShelf.MaximumStateBytes);
        var result = capture.Publish(part with { State = state }, revision, 0, 8192, report, Path.Combine(captureDirectory, "generated.mid"), token);
        progress(1, 1); return result;
    }
    internal void Close()
    {
        frames.Clear(); session = null; stop?.Cancel();
    }
    internal void ReserveCapture() { if(capturing)throw new McpFault("editor_busy");capturing=true;frames.Clear(); }
    internal void CancelReservation() => capturing=false;
    internal void FinishCapture(bool success) { if(!success)Close();capturing=false; }
    internal void CloseRequested(string expected,string trackId)
    {
        if(expected!=session||trackId!=track)throw new McpFault("editor_session_lost");Close();
    }
    private void Cleanup()
    {
        stop?.Cancel();if(lifetime is not null){try{lifetime.GetAwaiter().GetResult();}catch{}}
        stop?.Dispose();stop=null;lifetime=null;
        if(directory is not null&&Directory.Exists(directory))Directory.Delete(directory,true);
        directory=null;session=null;frames.Clear();
    }
    public async ValueTask DisposeAsync()
    {
        Close(); if (lifetime is not null) { try { await lifetime; } catch { } }
        Cleanup(); rpc.Dispose();
    }
}
