using System.IO;
using System.IO.MemoryMappedFiles;
using System.Security;

namespace BrimDeck;

internal static class OverlayTelemetry
{
    public static string Read()
    {
        try
        {
            using var map = MemoryMappedFile.OpenExisting(@"Local\FPSOverlay.Telemetry.v1", MemoryMappedFileRights.Read);
            using var view = map.CreateViewAccessor(0, 48, MemoryMappedFileAccess.Read);
            int before = view.ReadInt32(0);
            if ((before & 1) != 0) return Unavailable;
            Thread.MemoryBarrier();
            int version = view.ReadInt32(4), flags = view.ReadInt32(8);
            long tick = view.ReadInt64(16);
            float fps = view.ReadSingle(24), cpuTemp = view.ReadSingle(28), gpuTemp = view.ReadSingle(32);
            float cpuPower = view.ReadSingle(36), gpuPower = view.ReadSingle(40), systemPower = view.ReadSingle(44);
            Thread.MemoryBarrier();
            int after = view.ReadInt32(0);
            long now = Environment.TickCount64;
            if (before != after || (after & 1) != 0 || version != 1 || tick <= 0 || now < tick || now - tick > 5000)
                return Unavailable;
            static string Value(float value, int flags, int bit, string unit) =>
                (flags & bit) != 0 && float.IsFinite(value) && value > 0 ? $"{value:0.#}{unit}" : "N/A";
            string estimated = (flags & 64) != 0 ? "≈" : "";
            return $"FPS {Value(fps, flags, 1, "")}   CPU {Value(cpuTemp, flags, 2, "°C")} {Value(cpuPower, flags, 8, "W")}   GPU {Value(gpuTemp, flags, 4, "°C")} {Value(gpuPower, flags, 16, "W")}   整机 {estimated}{Value(systemPower, flags, 32, "W")}";
        }
        catch (Exception ex) when (ex is FileNotFoundException or UnauthorizedAccessException or IOException or SecurityException)
        {
            return Unavailable;
        }
    }
    private const string Unavailable = "FPSOverlay: N/A";
}
