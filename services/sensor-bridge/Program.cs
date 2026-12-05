using LegionSensorBridge;
using Microsoft.Extensions.DependencyInjection;
using Microsoft.Extensions.Hosting;

var builder = Host.CreateApplicationBuilder(args);
builder.Services.AddWindowsService(options =>
{
    options.ServiceName = "LegionSensorBridge";
});
builder.Services.AddHostedService<SensorBridgeWorker>();

var host = builder.Build();
await host.RunAsync();
