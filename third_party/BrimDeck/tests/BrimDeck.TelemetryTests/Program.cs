using System.IO.MemoryMappedFiles;
using BrimDeck;

static void Check(bool condition, string name)
{
    if (!condition) throw new Exception(name);
    Console.WriteLine("PASS " + name);
}

if (args.Length > 0 && args[0] == "read-native")
{
    string native = "";
    for (int i = 0; i < 30; i++)
    {
        native = OverlayTelemetry.Read();
        if (native.Contains("FPS 120")) break;
        Thread.Sleep(100);
    }
    Check(native.Contains("FPS 120") && native.Contains("88°C") && native.Contains("90W") &&
          native.Contains("≈190W") && native.Contains("N/A"), "native publisher interoperability");
    return;
}

Check(OverlayTelemetry.Read().Contains("N/A"), "missing mapping");
using (var map = MemoryMappedFile.CreateNew(@"Local\FPSOverlay.Telemetry.v1", 48))
using (var data = map.CreateViewAccessor())
{
    data.Write(0, 2); data.Write(4, 1); data.Write(8, 1 | 2 | 16 | 32 | 64);
    data.Write(16, Environment.TickCount64);
    data.Write(24, 120f); data.Write(28, 88f); data.Write(40, 90f); data.Write(44, 190f);
    string value = OverlayTelemetry.Read();
    Check(value.Contains("FPS 120") && value.Contains("88°C") && value.Contains("90W") &&
          value.Contains("≈190W") && value.Contains("N/A"), "values and missing fields");
    data.Write(0, 3);
    Check(OverlayTelemetry.Read().Contains("N/A"), "in-progress write");
    data.Write(0, 4); data.Write(16, Environment.TickCount64 - 6000);
    Check(OverlayTelemetry.Read().Contains("N/A"), "stale snapshot");
    data.Write(16, Environment.TickCount64); data.Write(4, 2);
    Check(OverlayTelemetry.Read().Contains("N/A"), "unknown version");
}
Check(OverlayTelemetry.Read().Contains("N/A"), "publisher closed");
