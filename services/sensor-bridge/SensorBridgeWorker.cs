using System.Buffers.Binary;
using System.IO.Pipes;
using System.Security.AccessControl;
using System.Security.Principal;
using System.Text;
using System.Text.Json;
using LibreHardwareMonitor.Hardware;
using Microsoft.Extensions.Hosting;
using Microsoft.Extensions.Logging;

namespace LegionSensorBridge;

/// <summary>
/// Read-only Tier-1 Windows Service hosting LibreHardwareMonitorLib (MPL-2.0) over
/// a DACL-protected Named Pipe (\\.\pipe\LegionSensorBridge_v1).
/// Strictly read-only: accepts ONLY {"op":"snapshot","version":1} and never executes
/// system commands or modifies Windows configuration.
/// </summary>
public sealed class SensorBridgeWorker : BackgroundService
{
    private const string PipeName = "LegionSensorBridge_v1";
    private const int MaxFrameBytes = 262_144; // 256 KiB

    private readonly ILogger<SensorBridgeWorker> _logger;
    private Computer? _computer;

    public SensorBridgeWorker(ILogger<SensorBridgeWorker> logger)
    {
        _logger = logger;
    }

    protected override async Task ExecuteAsync(CancellationToken stoppingToken)
    {
        _computer = new Computer
        {
            IsCpuEnabled = true,
            IsGpuEnabled = true,
            IsMotherboardEnabled = true,
            IsControllerEnabled = true,
            IsStorageEnabled = false // NVMe/SATA SMART handled separately after RS-03
        };

        try
        {
            _computer.Open();
        }
        catch (Exception ex)
        {
            _logger.LogWarning(ex, "LibreHardwareMonitor failed to open hardware sensors (possible HVCI/driver block).");
        }

        try
        {
            while (!stoppingToken.IsCancellationRequested)
            {
                await using var server = CreateSecuredPipeServer();
                await server.WaitForConnectionAsync(stoppingToken);
                await HandleClientAsync(server, stoppingToken);
            }
        }
        catch (OperationCanceledException)
        {
            // Clean shutdown
        }
        finally
        {
            _computer?.Close();
            _computer = null;
        }
    }

    private static NamedPipeServerStream CreateSecuredPipeServer()
    {
        var security = new PipeSecurity();
        security.AddAccessRule(new PipeAccessRule(
            new SecurityIdentifier(WellKnownSidType.LocalSystemSid, null),
            PipeAccessRights.FullControl,
            AccessControlType.Allow));
        security.AddAccessRule(new PipeAccessRule(
            new SecurityIdentifier(WellKnownSidType.BuiltinAdministratorsSid, null),
            PipeAccessRights.FullControl,
            AccessControlType.Allow));
        security.AddAccessRule(new PipeAccessRule(
            new SecurityIdentifier(WellKnownSidType.AuthenticatedUserSid, null),
            PipeAccessRights.ReadWrite,
            AccessControlType.Allow));

        return NamedPipeServerStreamAcl.Create(
            PipeName,
            PipeDirection.InOut,
            1,
            PipeTransmissionMode.Byte,
            PipeOptions.Asynchronous,
            4096,
            MaxFrameBytes,
            security);
    }

    private async Task HandleClientAsync(NamedPipeServerStream pipe, CancellationToken ct)
    {
        try
        {
            var lenBuf = new byte[4];
            await pipe.ReadExactlyAsync(lenBuf, ct);
            int reqLen = BinaryPrimitives.ReadInt32LittleEndian(lenBuf);
            if (reqLen <= 0 || reqLen > 4096)
            {
                return;
            }

            var reqBuf = new byte[reqLen];
            await pipe.ReadExactlyAsync(reqBuf, ct);
            using var reqDoc = JsonDocument.Parse(reqBuf);
            if (!reqDoc.RootElement.TryGetProperty("op", out var opProp)
                || opProp.GetString() != "snapshot"
                || !reqDoc.RootElement.TryGetProperty("version", out var verProp)
                || verProp.GetInt32() != 1)
            {
                return;
            }

            var payloadBytes = BuildSnapshotJsonBytes();
            if (payloadBytes.Length > MaxFrameBytes)
            {
                return;
            }

            var outLenBuf = new byte[4];
            BinaryPrimitives.WriteInt32LittleEndian(outLenBuf, payloadBytes.Length);
            await pipe.WriteAsync(outLenBuf, ct);
            await pipe.WriteAsync(payloadBytes, ct);
            await pipe.FlushAsync(ct);
        }
        catch (Exception ex) when (ex is not OperationCanceledException)
        {
            _logger.LogDebug(ex, "Client IPC session closed.");
        }
    }

    private byte[] BuildSnapshotJsonBytes()
    {
        var sensors = new List<object>();
        if (_computer is not null)
        {
            foreach (var hw in _computer.Hardware)
            {
                try
                {
                    hw.Update();
                    CollectHardware(hw, sensors);
                }
                catch
                {
                    // Isolate failing hardware nodes without terminating the bridge
                }
            }
        }

        var response = new { version = 1, sensors };
        return Encoding.UTF8.GetBytes(JsonSerializer.Serialize(response));
    }

    private static void CollectHardware(IHardware hw, List<object> sensors)
    {
        foreach (var s in hw.Sensors)
        {
            if (s.SensorType is not (SensorType.Temperature or SensorType.Fan or SensorType.Voltage or SensorType.Power))
            {
                continue;
            }

            var sanitizedId = SanitizeId($"{hw.HardwareType}.{s.SensorType}.{s.Name}");
            bool hasFinite = s.Value.HasValue && float.IsFinite(s.Value.Value);

            sensors.Add(new
            {
                id = sanitizedId,
                name = $"{hw.Name} {s.Name}",
                category = MapCategory(hw.HardwareType, s.SensorType),
                unit = MapUnit(s.SensorType),
                status = hasFinite ? "available" : "unavailable",
                value = hasFinite ? (double?)s.Value!.Value : null
            });
        }

        foreach (var sub in hw.SubHardware)
        {
            sub.Update();
            CollectHardware(sub, sensors);
        }
    }

    private static string SanitizeId(string raw)
    {
        var sb = new StringBuilder(raw.Length);
        foreach (char c in raw.ToLowerInvariant())
        {
            if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c is '.' or '_' or '-')
            {
                sb.Append(c);
            }
            else
            {
                sb.Append('_');
            }
        }
        return sb.Length > 100 ? sb.ToString(0, 100) : sb.ToString();
    }

    private static string MapCategory(HardwareType hw, SensorType st) => st switch
    {
        SensorType.Fan => "fan",
        SensorType.Power => "power",
        _ => hw switch
        {
            HardwareType.Cpu => "cpu",
            HardwareType.GpuNvidia or HardwareType.GpuAmd or HardwareType.GpuIntel => "gpu",
            HardwareType.Motherboard or HardwareType.SuperIO => "motherboard",
            _ => "system"
        }
    };

    private static string MapUnit(SensorType st) => st switch
    {
        SensorType.Temperature => "°C",
        SensorType.Fan => "RPM",
        SensorType.Voltage => "V",
        SensorType.Power => "W",
        _ => ""
    };
}
