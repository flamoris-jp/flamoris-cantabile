using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
using Flamoris.Mcp.Core;

namespace Flamoris.Cantabile.Host;

public sealed partial class EditorHost
{
    private void DemandEditor(JsonElement input)
    {
        string track = Text(input,"track_id");
        var t = Track(track);
        if (!t.TryGetProperty("instrument",out var instrument)) { Editor.Close(); throw new McpFault("editor_track_changed"); }
        Editor.Demand(Text(input,"session_id",32),track,instrument);
    }
    private static JsonElement EditorInput(JsonElement x, params string[] fields)
    {
        Decode(x, fields);
        foreach (var field in fields.Where(f => f.EndsWith("_id",StringComparison.Ordinal))) _ = Text(x,field,field=="track_id"?128:32);
        return x;
    }
    private IEnumerable<HostTool> EditorTools()
    {
        var track = new { type="string",minLength=1,maxLength=128 };
        var id = new { type="string",minLength=1,maxLength=32 };
        yield return new HostTool<JsonElement>("vst_editor_open", "Open one assigned VST3 in a persistent visible Windows editor. Requires local CANTABILE_VST3_EDITOR opt-in; close the editor to stop. No project state is changed until explicit commit.",
            Schema(new { track_id=track },["track_id"]),OperationKind.Transaction,
            x=>EditorInput(x,"track_id"),(ctx,x,token)=>ctx.CommitAsync(()=>{
                var target=Target(x);return Editor.Open(Text(x,"track_id"),Track(Text(x,"track_id")).GetProperty("instrument"),target.Entry!,target.State,token);
            }));
        yield return new HostTool<JsonElement>("vst_editor_windows", "List only this editor's own window and visible owned popups. Returns opaque window IDs, never arbitrary desktop windows or handles.",
            Schema(new { track_id=track,session_id=id },["track_id","session_id"]),OperationKind.Query,
            x=>EditorInput(x,"track_id","session_id"),(ctx,x,token)=>ctx.ReadAsync(()=>{DemandEditor(x);return Editor.Windows(token);}),foreground:false);
        yield return new HostImageTool<JsonElement>("vst_editor_screenshot", "Capture one editor window or owned popup through FLAMORIS Capture. Returns one bounded image and a single-use frame ID for image-relative input.",
            Schema(new { track_id=track,session_id=id,window_id=id },["track_id","session_id","window_id"]),
            x=>EditorInput(x,"track_id","session_id","window_id"),async (ctx,x,token)=>{
                McpResult? result=null;
                await ctx.ReadAsync(()=>{DemandEditor(x);result=Editor.Screenshot(Text(x,"window_id",32),token);return JsonSerializer.SerializeToElement(true);});
                return result!;
            });
        yield return new HostTool<JsonElement>("vst_editor_input", "Send bounded keys, Unicode text, mouse move/down/up/click/double-click/drag/wheel to the window from a fresh frame. Uses owned-window messages, never global desktop input. Each frame ID is consumed once.",
            Schema(new { track_id=track,session_id=id,frame_id=id,actions=new {type="array",minItems=1,maxItems=128,items=new {type="object"}} },["track_id","session_id","frame_id","actions"]),
            OperationKind.Transaction,x=>{
                EditorInput(x,"track_id","session_id","frame_id","actions");var actions=Field(x,"actions");
                if(actions.ValueKind!=JsonValueKind.Array||actions.GetArrayLength() is <1 or >128||Encoding.UTF8.GetByteCount(actions.GetRawText())>16384)throw new ArgumentException();return x;
            },(ctx,x,token)=>ctx.CommitAsync(()=>{DemandEditor(x);return Editor.Input(Text(x,"frame_id",32),Field(x,"actions"),token);}));
        yield return new HostTool<JsonElement>("vst_editor_state_commit", "Capture this live VST instance's standard state and commit it to its original track through native Undo/Redo. Resets stale shelf/performance identity; does not certify sample readiness.",
            Schema(new { track_id=track,session_id=id },["track_id","session_id"]),OperationKind.Transaction,
            x=>EditorInput(x,"track_id","session_id"),(ctx,x,token)=>ctx.CommitAsync(()=>{
                DemandEditor(x);var target=Target(x);byte[] state=Editor.State(token);SoundShelf.ValidateState(state,target.Entry!.ClassId);
                var instrument=JsonNode.Parse(Track(Text(x,"track_id")).GetProperty("instrument").GetRawText())!.AsObject();
                instrument.Remove("sound_id");instrument.Remove("performance");workspace.SetInstrumentState(instrument,state,target.Entry!.ClassId);instrument["plugin_version"]=target.Entry.Version;
                var result=UpdateInstrument(Text(x,"track_id"),instrument);Editor.Committed(Track(Text(x,"track_id")).GetProperty("instrument"));return result;
            }));
        yield return new HostTool<JsonElement>("vst_editor_capture_begin", "Capture generated MIDI from the SAME live editor instance, using the current track's score/tempo. Input is blocked during capture; result artifacts use existing preview/import. Cancelling terminates this editor.",
            Schema(new { track_id=track,session_id=id,max_seconds=new {type="integer",minimum=3,maximum=120} },["track_id","session_id"]),OperationKind.Transaction,
            x=>{Decode(x,"track_id","session_id","max_seconds");_=Text(x,"track_id");_=Text(x,"session_id",32);
                if(x.TryGetProperty("max_seconds",out var n)&&(!n.TryGetInt32(out int v)||v is <3 or >120))throw new ArgumentException();return x;},
            (ctx,x,_)=>ctx.CommitAsync(()=>{
                DemandEditor(x);var part=Band.Prepare(engine.Call(new {op="audio.plan",track_id=Text(x,"track_id")})).Single();
                long revision=engine.Revision;int seconds=x.TryGetProperty("max_seconds",out var n)?n.GetInt32():60;
                Editor.ReserveCapture();
                try { return Jobs.Begin("vst_editor_capture",revision,(progress,token)=>Editor.Capture(part,Capture,revision,seconds,progress,token),Editor.FinishCapture); }
                catch { Editor.CancelReservation(); throw; }
            }));
        yield return new HostTool<JsonElement>("vst_editor_close", "Close the current editor and its owned popups, discarding uncommitted UI changes. Already committed project state and artifacts remain.",
            Schema(new {track_id=track,session_id=id},["track_id","session_id"]),OperationKind.Mutation,
            x=>EditorInput(x,"track_id","session_id"),(ctx,x,_)=>ctx.CommitAsync(()=>{Editor.CloseRequested(Text(x,"session_id",32),Text(x,"track_id"));return JsonSerializer.SerializeToElement(new {closed=true});}));
    }
}
