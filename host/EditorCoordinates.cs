using System.Text.Json;
using Flamoris.Mcp.Core;

namespace Flamoris.Cantabile.Host;

// WGC source pixels and PMv2 client pixels share physical units. DPI is
// diagnostic/consistency data, never another multiplier on image coordinates.
internal sealed record EditorCoordinates(int OutputWidth, int OutputHeight, int RoiWidth, int RoiHeight,
    int OffsetX, int OffsetY, int ClientWidth, int ClientHeight, int SourceWidth, int SourceHeight, int Dpi)
{
    internal static EditorCoordinates Create(JsonElement metadata, int clientX, int clientY,
        int clientWidth, int clientHeight, int clientDpi)
    {
        var g = metadata.GetProperty("geometry"); var r = metadata.GetProperty("roi");
        int sw = g.GetProperty("sourceWidth").GetInt32(), sh = g.GetProperty("sourceHeight").GetInt32();
        int rw = r.GetProperty("width").GetInt32(), rh = r.GetProperty("height").GetInt32();
        int rx = r.GetProperty("x").GetInt32(), ry = r.GetProperty("y").GetInt32();
        int ow = metadata.GetProperty("outputWidth").GetInt32(), oh = metadata.GetProperty("outputHeight").GetInt32();
        int dpi = g.GetProperty("dpi").GetInt32();
        double sx = metadata.GetProperty("scaleX").GetDouble(), sy = metadata.GetProperty("scaleY").GetDouble();
        if (sw is < 1 or > 8192 || sh is < 1 or > 8192 || rw < 1 || rh < 1 || rx < 0 || ry < 0 ||
            (long)rx + rw > sw || (long)ry + rh > sh || ow < 1 || oh < 1 || ow > rw || oh > rh ||
            ow > 1920 || oh > 1920 || clientWidth is < 1 or > 8192 || clientHeight is < 1 or > 8192 ||
            dpi <= 0 || dpi != clientDpi || !double.IsFinite(sx) || !double.IsFinite(sy) ||
            Math.Abs(sx - (double)ow / rw) > 1e-12 || Math.Abs(sy - (double)oh / rh) > 1e-12)
            throw new McpFault("editor_geometry_invalid");
        return new(ow, oh, rw, rh,
            checked(g.GetProperty("desktopOriginX").GetInt32() + rx - clientX),
            checked(g.GetProperty("desktopOriginY").GetInt32() + ry - clientY),
            clientWidth, clientHeight, sw, sh, dpi);
    }
    internal (int X, int Y) Map(int x, int y)
    {
        if (x < 0 || y < 0 || x >= OutputWidth || y >= OutputHeight) throw new McpFault("editor_outside_window");
        // Exact integer ratios also cover independently rounded X/Y output sizes.
        long cx = (long)x * RoiWidth / OutputWidth + OffsetX;
        long cy = (long)y * RoiHeight / OutputHeight + OffsetY;
        if (cx < 0 || cy < 0 || cx >= ClientWidth || cy >= ClientHeight) throw new McpFault("editor_outside_window");
        return ((int)cx, (int)cy);
    }
    internal object Diagnostics => new { source_width = SourceWidth, source_height = SourceHeight,
        output_width = OutputWidth, output_height = OutputHeight, scale_x = (double)OutputWidth / RoiWidth,
        scale_y = (double)OutputHeight / RoiHeight, client_width = ClientWidth, client_height = ClientHeight,
        client_offset_x = OffsetX, client_offset_y = OffsetY, dpi = Dpi, coordinate_space = "physical_pixels" };
}
