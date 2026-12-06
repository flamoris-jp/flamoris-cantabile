using System.Globalization;
using System.Runtime.InteropServices;
using System.Text.Json;
using Flamoris.Capture.Core;
using Flamoris.Capture.Windows;

// Private one-shot helper, launched only with a handle supplied by the owned editor worker.
internal static class Program
{
    [DllImport("user32.dll")] private static extern bool SetProcessDpiAwarenessContext(nint context);
    [DllImport("user32.dll")] private static extern nint GetThreadDpiAwarenessContext();
    [DllImport("user32.dll")] private static extern bool AreDpiAwarenessContextsEqual(nint first, nint second);
    private static async Task<int> Main(string[] args)
    {
        try
        {
            if (args.Length != 1 || !ulong.TryParse(args[0], NumberStyles.None, CultureInfo.InvariantCulture, out var h) || h == 0)
                throw new CaptureFault("invalid_request");
            SetProcessDpiAwarenessContext(-4);
            if (!AreDpiAwarenessContextsEqual(GetThreadDpiAwarenessContext(), -4))
                throw new CaptureFault("editor_dpi_unavailable");
            using var session = new CaptureSession(new WindowCaptureBackend());
            session.SelectAndAllow(WindowTarget.Select(new WindowChoice((nint)h,"Cantabile VST editor")));
            session.SetSharing(true);
            // Preserve the selected geometry across content changes. JPEG quality
            // may fall within Capture's existing byte budget; dimensions may not.
            var result = await session.CaptureAsync(new ScreenshotRequest { MaxEdge=1600,Format="jpeg",RequireExactSize=true },true);
            var options = new JsonSerializerOptions(JsonSerializerDefaults.Web);
            Console.WriteLine(JsonSerializer.Serialize(new { ok=true,metadata=result.Metadata,image_base64=Convert.ToBase64String(result.Image.Bytes) },options));
            return 0;
        }
        catch (Exception e)
        {
            Console.WriteLine(JsonSerializer.Serialize(new { ok=false,error=new { code=e is CaptureFault f?f.Code:"editor_capture_failed" } }));
            return 1;
        }
    }
}
