#pragma once

#include <string>

#include "sensors/CpuTempSources.h"

namespace tamado {

enum class MetricLevel {
    Normal,
    Warning,
    Critical
};

MetricLevel EvaluateUsageLevel(int percent);
// GPU is highlighted only by overheating, never by load (a game legitimately keeps it at 90-99%).
// Warning from 83 °C, Critical from 92 °C; an unknown temperature (<= 0) is always Normal.
MetricLevel EvaluateGpuThermalLevel(int tempC);
// CPU temperature warning from 85 °C, critical from 95 °C; unknown (<= 0) is Normal.
MetricLevel EvaluateCpuThermalLevel(int tempC);
std::wstring FormatCpuTempSource(CpuTempSource source);
std::wstring FormatCpuTempSourceKey(CpuTempSource source);
std::wstring FormatNetworkSpeed(double bytesPerSec);
std::wstring FormatRamSummary(double usedGb, double totalGb);
std::wstring FormatTempC(int tempC);
std::wstring ShortenDeviceName(const std::wstring& rawName);

} // namespace tamado
