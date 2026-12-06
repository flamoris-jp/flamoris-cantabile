using System.Text.Json;
using System.Text.Json.Nodes;
using Flamoris.Cantabile.Host;
using Flamoris.Mcp.Core;

JsonElement Meta(int ow, int oh, int dpi = 168) => JsonSerializer.SerializeToElement(new {
    outputWidth = ow, outputHeight = oh, scaleX = (double)ow / 1194, scaleY = (double)oh / 859,
    roi = new { x = 0, y = 0, width = 1194, height = 859 },
    geometry = new { sourceWidth = 1194, sourceHeight = 859, desktopOriginX = -1920, desktopOriginY = -1000, dpi }
});
void Check(bool condition) { if (!condition) throw new Exception("Editor coordinate regression"); }
void Fails(string code, Action action)
{
    try { action(); throw new Exception("Unexpected success: " + code); }
    catch (McpFault fault) when (fault.Code == code) { }
}
var full = EditorCoordinates.Create(Meta(1194, 859), -1918, -948, 1190, 805, 168);
Check(full.Map(2, 52) == (0, 0));
Check(full.Map(1191, 856) == (1189, 804));
Check(full.Map(646, 74) == (644, 22));
Fails("editor_outside_window", () => full.Map(1, 52));
Fails("editor_outside_window", () => full.Map(2, 51));
Fails("editor_outside_window", () => full.Map(1192, 856));
Fails("editor_outside_window", () => full.Map(1191, 857));
Fails("editor_outside_window", () => full.Map(-1, 52));
Fails("editor_outside_window", () => full.Map(1194, 52));
var small = EditorCoordinates.Create(Meta(895, 644), -1918, -948, 1190, 805, 168);
Check(small.Map(486, 55) == (646, 21));
// Test EVERY accepted point against an independent rational oracle, including
// X/Y rounding differences and output sizes used by PNG-budget fallback.
int tested = 0;
foreach (var (ow, oh) in new[] { (1194, 859), (895, 644), (671, 483), (503, 362) })
{
    var c = EditorCoordinates.Create(Meta(ow, oh), -1918, -948, 1190, 805, 168);
    for (int y = 0; y < oh; ++y) for (int x = 0; x < ow; ++x)
    {
        int expectedX = (int)decimal.Floor((decimal)x * 1194 / ow) - 2;
        int expectedY = (int)decimal.Floor((decimal)y * 859 / oh) - 52;
        bool inside = expectedX >= 0 && expectedY >= 0 && expectedX < 1190 && expectedY < 805;
        if (inside) Check(c.Map(x, y) == (expectedX, expectedY));
        else Fails("editor_outside_window", () => c.Map(x, y));
        ++tested;
    }
}
// Identical physical geometry must map identically at 100% and 175%.
var standard = EditorCoordinates.Create(Meta(895, 644, 96), -1918, -948, 1190, 805, 96);
Check(standard.Map(486, 55) == small.Map(486, 55));
var roiMeta = JsonSerializer.SerializeToElement(new {
    outputWidth = 750, outputHeight = 375, scaleX = .75, scaleY = .75,
    roi = new { x = 100, y = 60, width = 1000, height = 500 },
    geometry = new { sourceWidth = 2000, sourceHeight = 1000, desktopOriginX = -1920, desktopOriginY = -1000, dpi = 168 }
});
Check(EditorCoordinates.Create(roiMeta, -1800, -900, 1190, 805, 168).Map(30, 45) == (20, 20));
Fails("editor_geometry_invalid", () => EditorCoordinates.Create(Meta(895, 644), 0, 0, 1190, 805, 96));
foreach (var field in new[] { "scaleX", "scaleY" })
{
    var bad = JsonNode.Parse(Meta(895, 644).GetRawText())!; bad[field] = 0;
    Fails("editor_geometry_invalid", () => EditorCoordinates.Create(JsonSerializer.SerializeToElement(bad), 0, 0, 1190, 805, 168));
}
var invalidRoi = JsonNode.Parse(roiMeta.GetRawText())!; invalidRoi["roi"]!["x"] = 2000;
Fails("editor_geometry_invalid", () => EditorCoordinates.Create(JsonSerializer.SerializeToElement(invalidRoi), 0, 0, 1190, 805, 168));
Console.WriteLine($"{tested} full/shrunken image points, 175% DPI, negative origins, ROI and invalid-frame boundaries passed");

namespace Flamoris.Mcp.Core
{
    public sealed class McpFault(string code) : Exception(code) { public string Code { get; } = code; }
}
