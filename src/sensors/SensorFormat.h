#pragma once

#include <string>

namespace tamado {

enum class MetricLevel {
    Normal,
    Warning,
    Critical
};

MetricLevel EvaluateUsageLevel(int percent);
std::wstring FormatNetworkSpeed(double bytesPerSec);
std::wstring FormatRamSummary(double usedGb, double totalGb);
std::wstring FormatTempC(int tempC);
std::wstring ShortenDeviceName(const std::wstring& rawName);

} // namespace tamado
