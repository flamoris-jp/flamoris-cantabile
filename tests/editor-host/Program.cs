using System.Reflection;
using System.Text.Json;
using Flamoris.Cantabile.Host;
using Flamoris.Mcp.Core;
using ModelContextProtocol.Protocol;

// Regression: stdio previously dropped McpResult.Image while Hub kept it.
byte[] png=Convert.FromBase64String("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+/l9sAAAAASUVORK5CYII=");
var method=typeof(EditorHost).Assembly.GetType("Flamoris.Cantabile.Host.SdkStdio")!.GetMethod("ToWire",BindingFlags.NonPublic|BindingFlags.Static)!;
var metadata=JsonSerializer.SerializeToElement(new {frame_id="synthetic"});
var result=new McpResult(metadata){Image=new McpImage("image/png",png)};
var wire=(CallToolResult)method.Invoke(null,[result])!;
var image=wire.Content.OfType<ImageContentBlock>().Single();
if(!image.Data.Span.SequenceEqual(png)||image.MimeType!="image/png"||wire.Content.Count!=2)throw new Exception("Image was lost in stdio");
var failed=(CallToolResult)method.Invoke(null,[McpResult.Failure("synthetic_error")])!;
if(failed.Content.OfType<ImageContentBlock>().Any()||failed.IsError!=true)throw new Exception("Failed result disclosed an image");
Console.WriteLine("Actual MCP SDK image blocks preserved; errors disclose no pixels");

// The public diagnostic projection must not expose native handles, titles or input payloads.
var editorType=typeof(EditorHost).Assembly.GetType("Flamoris.Cantabile.Host.VstEditor")!;
var project=editorType.GetMethod("ProjectDiagnostics",BindingFlags.NonPublic|BindingFlags.Static)!;
var candidate=new {diagnostic_id="d1",class_name="Fixture",thread_id=2,same_editor_thread=false,is_editor=false,
    top_level=true,visible=true,enabled=true,owner="d2",parent="none",root="d1",root_owner="d2",menu_owner="none",
    owner_chain_reaches_editor=true,ownership_allowed=false,legacy_enumerated=false,target_listed=false,exclusion_reasons=new[]{"different_thread"},
    handle=123456,title="private title",window_id="wBAD"};
var native=JsonSerializer.SerializeToElement(new {version=1,scope="untrusted",worker_process_id=1,editor_thread_id=3,truncated=false,
    candidates=new[]{candidate},gui=new{available=true,flags=0,active="d2",focus="d1",capture="none",menu_owner="none",handle=99},
    input_trace=new[]{new{message=256,target_class="Fixture",focus_matches_target=false,focus_fallback=true,target_is_child=true,
        route="window_message",key="F5",text="private text",handle=123}}});
var projected=(JsonElement)project.Invoke(null,[native])!;
string json=projected.GetRawText();
foreach(var forbidden in new[]{"handle","title","window_id","private text","F5","untrusted"})
    if(json.Contains(forbidden))throw new Exception("Private diagnostic field escaped: "+forbidden);
if(projected.GetProperty("candidates")[0].GetProperty("exclusion_reasons")[0].GetString()!="different_thread")
    throw new Exception("Exclusion reason was lost");
var over=System.Text.Json.Nodes.JsonNode.Parse(native.GetRawText())!;
over["candidates"]=new System.Text.Json.Nodes.JsonArray(Enumerable.Range(0,129).Select(_=>System.Text.Json.Nodes.JsonNode.Parse(JsonSerializer.Serialize(candidate))).ToArray());
try {project.Invoke(null,[JsonSerializer.SerializeToElement(over)]);throw new Exception("Unbounded diagnostics accepted");}
catch(TargetInvocationException e) when(e.InnerException is McpFault) { }
Console.WriteLine("Diagnostic metadata preserved; handles, titles and input payloads excluded; bounds enforced");
var noConsent=editorType.GetMethod("DemandNoLocalConsent",BindingFlags.NonPublic|BindingFlags.Static)!;
try {noConsent.Invoke(null,[JsonSerializer.SerializeToElement(new{window_share_status="pending"})]);throw new Exception("Consent UI could be captured");}
catch(TargetInvocationException e) when(e.InnerException is McpFault fault&&fault.Code=="editor_local_confirmation_pending") { }
noConsent.Invoke(null,[JsonSerializer.SerializeToElement(new{window_share_status="accepted"})]);
Console.WriteLine("Pending local consent blocks screenshot delivery before and after acquisition");
