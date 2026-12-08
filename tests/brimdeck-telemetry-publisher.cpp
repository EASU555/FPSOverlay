#include "../features/BrimDeckTelemetry.h"

int main() {
    FeatureContext context;
    context.gameProcessId = 42;
    context.fps = 120.0f;
    context.hasCpuTemp = true;
    context.cpuTempC = 88.0f;
    context.hasGpuPower = true;
    context.gpuPowerW = 90.0f;
    context.hasEstimatedSystemPower = true;
    context.systemPowerEstimated = true;
    context.estimatedSystemPowerW = 190.0f;
    BrimDeckTelemetry::Publisher publisher;
    publisher.Update(context);
    Sleep(5000);
    return 0;
}
