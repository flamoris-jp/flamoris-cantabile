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
