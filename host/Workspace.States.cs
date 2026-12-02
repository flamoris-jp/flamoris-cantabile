using System.Buffers.Binary;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
using Flamoris.Mcp.Core;

namespace Flamoris.Cantabile.Host;

public sealed partial class Workspace
{
    public const int MaximumInstrumentStateBytes = 100 * 1024 * 1024;
    public const int MaximumInlineStateBytes = 1024 * 1024;
    internal const long MaximumStoredStateBytes = 1024L * 1024 * 1024;
    private const int MaximumStoredStates = 256;
    private readonly object stateGate = new();

    private string StateDirectory()
    {
        string path = Path.Combine(root, "instrument-states"); VerifyParents(path);
        Directory.CreateDirectory(path); VerifyParents(path);
        if (!OperatingSystem.IsWindows()) File.SetUnixFileMode(path, UnixFileMode.UserRead | UnixFileMode.UserWrite | UnixFileMode.UserExecute);
        return path;
    }
    private static bool Hex(string text, int size) => text.Length == size && text.All(char.IsAsciiHexDigit);
    private static (string Hash, int Size, string ClassId) StateReference(JsonElement reference)
    {
        try
        {
            if (reference.ValueKind != JsonValueKind.Object || reference.EnumerateObject().Count() != 3 ||
                !reference.TryGetProperty("sha256", out var hash) || !reference.TryGetProperty("size_bytes", out var size) ||
                !reference.TryGetProperty("class_id", out var id)) throw new McpFault("invalid_instrument_state_reference");
            string digest = hash.GetString()!, classId = id.GetString()!;
            if (digest is null || classId is null || !Hex(digest, 64) || digest != digest.ToLowerInvariant() || !Hex(classId, 32) ||
                !size.TryGetInt32(out int bytes) || bytes is < 48 or > MaximumInstrumentStateBytes)
                throw new McpFault("invalid_instrument_state_reference");
            return (digest, bytes, classId);
        }
        catch (Exception e) when (e is InvalidOperationException or FormatException)
        { throw new McpFault("invalid_instrument_state_reference"); }
    }
    // This is the existing standard-container check, shared by shelf, editor,
    // imports and managed blobs. It does not certify vendor/sample readiness.
    internal static void ValidateInstrumentState(byte[] bytes, string classId)
    {
        if (bytes.Length is < 48 or > MaximumInstrumentStateBytes || !Hex(classId, 32) || Encoding.ASCII.GetString(bytes, 0, 4) != "VST3" ||
            BinaryPrimitives.ReadInt32LittleEndian(bytes.AsSpan(4, 4)) != 1 ||
            !Encoding.ASCII.GetString(bytes, 8, 32).Equals(classId, StringComparison.OrdinalIgnoreCase)) throw new McpFault("invalid_instrument_state");
        long offset = BinaryPrimitives.ReadInt64LittleEndian(bytes.AsSpan(40, 8));
        if (offset < 48 || offset > bytes.Length - 8) throw new McpFault("invalid_instrument_state");
        int start = (int)offset;
        if (Encoding.ASCII.GetString(bytes, start, 4) != "List") throw new McpFault("invalid_instrument_state");
        int count = BinaryPrimitives.ReadInt32LittleEndian(bytes.AsSpan(start + 4, 4));
        if (count is < 1 or > 128 || count * 20L > bytes.Length - offset - 8) throw new McpFault("invalid_instrument_state");
        bool component = false; var ranges = new List<(long Start, long End)>(); var ids = new HashSet<string>();
        for (int i = 0; i < count; ++i)
        {
            int item = start + 8 + i * 20; string id = Encoding.ASCII.GetString(bytes, item, 4);
            long position = BinaryPrimitives.ReadInt64LittleEndian(bytes.AsSpan(item + 4, 8));
            long size = BinaryPrimitives.ReadInt64LittleEndian(bytes.AsSpan(item + 12, 8));
            if (!ids.Add(id) || position < 48 || size < 0 || position > offset || size > offset - position ||
                ranges.Any(r => position < r.End && position + size > r.Start)) throw new McpFault("invalid_instrument_state");
            ranges.Add((position, position + size)); component |= id == "Comp" && size > 0;
        }
        if (!component) throw new McpFault("invalid_instrument_state");
    }
    internal JsonElement RetainInstrumentState(byte[] bytes, string classId)
    {
        ValidateInstrumentState(bytes, classId);
        string hash = Digest(bytes);
        var reference = JsonSerializer.SerializeToElement(new { sha256 = hash, size_bytes = bytes.Length, class_id = classId });
        lock (stateGate)
        {
            string folder = StateDirectory(), path = Path.Combine(folder, hash + ".vstpreset"); DemandRegular(path);
            if (File.Exists(path)) { _ = ReadStateReference(reference); return reference; }
            var files = Directory.EnumerateFiles(folder).Take(MaximumStoredStates + 1).ToArray();
            long total = 0;
            foreach (string file in files) { DemandRegular(file); total = checked(total + new FileInfo(file).Length); }
            if (files.Length >= MaximumStoredStates || total + bytes.Length > MaximumStoredStateBytes) throw new McpFault("instrument_state_store_quota");
            AtomicWrite(path, bytes, false); return reference;
        }
    }
    internal byte[] ReadStateReference(JsonElement reference)
    {
        var value = StateReference(reference);
        lock (stateGate)
        {
            string path = Path.Combine(StateDirectory(), value.Hash + ".vstpreset"); DemandRegular(path);
            if (!File.Exists(path)) throw new McpFault("instrument_state_missing");
            byte[] bytes = ReadBounded(path, MaximumInstrumentStateBytes);
            if (bytes.Length != value.Size || Digest(bytes) != value.Hash) throw new McpFault("instrument_state_corrupt");
            ValidateInstrumentState(bytes, value.ClassId); return bytes;
        }
    }
    internal byte[]? ReadInstrumentState(JsonElement instrument)
    {
        if (instrument.TryGetProperty("state_ref", out var reference))
        {
            if (instrument.TryGetProperty("state_base64", out _)) throw new McpFault("invalid_instrument_state_reference");
            return ReadStateReference(reference);
        }
        if (!instrument.TryGetProperty("state_base64", out var inline)) return null;
        string text = inline.GetString()!;
        if (text.Length > (MaximumInlineStateBytes + 2) / 3 * 4) throw new McpFault("invalid_instrument_state");
        byte[] bytes = Convert.FromBase64String(text);
        if (bytes.Length > MaximumInlineStateBytes) throw new McpFault("invalid_instrument_state");
        return bytes;
    }
    internal void SetInstrumentState(JsonObject instrument, byte[] bytes, string classId)
    {
        ValidateInstrumentState(bytes, classId);
        instrument.Remove("state_ref"); instrument.Remove("state_base64");
        if (bytes.Length <= MaximumInlineStateBytes) instrument["state_base64"] = Convert.ToBase64String(bytes);
        else instrument["state_ref"] = JsonNode.Parse(RetainInstrumentState(bytes, classId).GetRawText());
    }
}
