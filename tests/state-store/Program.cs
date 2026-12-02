using System.Buffers.Binary;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
using Flamoris.Cantabile.Host;
using Flamoris.Mcp.Core;

const string classId = "AABBCCDDEEFF00112233445566778899";
byte[] State(int size)
{
    var data = new byte[size]; Encoding.ASCII.GetBytes("VST3").CopyTo(data, 0); data[4] = 1;
    Encoding.ASCII.GetBytes(classId).CopyTo(data, 8);
    int offset = size - 28; BinaryPrimitives.WriteInt64LittleEndian(data.AsSpan(40), offset);
    Encoding.ASCII.GetBytes("List").CopyTo(data, offset); data[offset + 4] = 1;
    Encoding.ASCII.GetBytes("Comp").CopyTo(data, offset + 8);
    BinaryPrimitives.WriteInt64LittleEndian(data.AsSpan(offset + 12), 48);
    BinaryPrimitives.WriteInt64LittleEndian(data.AsSpan(offset + 20), offset - 48);
    return data;
}
void Check(bool condition) { if (!condition) throw new Exception("State-store regression"); }
void Fails(string code, Action action)
{
    try { action(); throw new Exception("Unexpected success: " + code); }
    catch (McpFault error) when (error.Code == code) { }
}
string root = Path.Combine(Path.GetTempPath(), "cantabile-state-test-" + Guid.NewGuid().ToString("N"));
try
{
    JsonElement reference; byte[] large = State(Workspace.MaximumInstrumentStateBytes);
    using (var workspace = new Workspace(root))
    {
        var old = new JsonObject(); byte[] tiny = State(96); workspace.SetInstrumentState(old, tiny, classId);
        Check(old.ContainsKey("state_base64") && !old.ContainsKey("state_ref"));
        Check(workspace.ReadInstrumentState(JsonSerializer.SerializeToElement(old))!.SequenceEqual(tiny));
        var instrument = new JsonObject { ["backend"] = "vst3", ["catalog_id"] = "vst3-test" };
        workspace.SetInstrumentState(instrument, large, classId);
        Check(!instrument.ContainsKey("state_base64") && instrument.ContainsKey("state_ref"));
        Check(instrument.ToJsonString().Length < 512); // No 100 MiB base64 in MCP/project/history.
        reference = JsonSerializer.SerializeToElement(instrument["state_ref"]);
        workspace.SetInstrumentState(new JsonObject(), large, classId);
        Check(Directory.GetFiles(Path.Combine(root, "instrument-states")).Length == 1);
        var project = JsonSerializer.SerializeToElement(new { schema_version = 1, ppq = 480, tracks = new[] { new { id = "large", instrument, events = Array.Empty<object>() } } });
        workspace.Save(project, "large.cantabile.json");
        Check(new FileInfo(Path.Combine(root, "projects", "large.cantabile.json")).Length < 1024);
        Fails("invalid_instrument_state", () => workspace.SetInstrumentState(new(), State(Workspace.MaximumInstrumentStateBytes + 1), classId));
        Fails("invalid_instrument_state", () => workspace.SetInstrumentState(new(), large, new string('0', 32)));
        var wrong = JsonNode.Parse(reference.GetRawText())!.AsObject(); wrong["sha256"] = "../" + new string('a', 61);
        Fails("invalid_instrument_state_reference", () => workspace.ReadStateReference(JsonSerializer.SerializeToElement(wrong)));
        wrong = JsonNode.Parse(reference.GetRawText())!.AsObject(); wrong["path"] = "private.vstpreset";
        Fails("invalid_instrument_state_reference", () => workspace.ReadStateReference(JsonSerializer.SerializeToElement(wrong)));
        wrong = JsonNode.Parse(reference.GetRawText())!.AsObject(); wrong["sha256"] = new string('0', 64);
        Fails("instrument_state_missing", () => workspace.ReadStateReference(JsonSerializer.SerializeToElement(wrong)));
    }
    using (var reopened = new Workspace(root))
    {
        var saved = reopened.ReadProject("large.cantabile.json")!.Value.Project;
        byte[] restored = reopened.ReadInstrumentState(saved.GetProperty("tracks")[0].GetProperty("instrument"))!;
        Check(restored.SequenceEqual(large));
        string path = Path.Combine(root, "instrument-states", reference.GetProperty("sha256").GetString() + ".vstpreset");
        using (var file = File.OpenWrite(path)) { file.Position = 48; file.WriteByte(1); }
        Fails("instrument_state_corrupt", () => reopened.ReadStateReference(reference));
        File.Delete(path);
        if (!OperatingSystem.IsWindows())
        {
            string outside = Path.Combine(root, "outside"); File.WriteAllBytes(outside, State(96));
            File.CreateSymbolicLink(path, outside);
            Fails("symlink_forbidden", () => reopened.ReadStateReference(reference));
            File.Delete(path);
        }
        // Bounded cache retains old referenced content for Undo/Redo, never silently prunes it.
        string folder = Path.Combine(root, "instrument-states");
        for (int i = 0; i < 256; ++i) File.WriteAllBytes(Path.Combine(folder, i.ToString("x64") + ".vstpreset"), [0]);
        Fails("instrument_state_store_quota", () => reopened.RetainInstrumentState(State(Workspace.MaximumInlineStateBytes + 1), classId));
    }
    Console.WriteLine("100 MiB exact boundary, restart, dedup, small project, corruption and scoped retention passed");
}
finally { if (Directory.Exists(root)) Directory.Delete(root, true); }

namespace Flamoris.Mcp.Core
{
    // Only the error type is substituted; tests compile the real workspace/storage implementation.
    public sealed class McpFault(string code) : Exception(code) { public string Code { get; } = code; }
}
