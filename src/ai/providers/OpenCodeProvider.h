#pragma once

#include "ai/IAiQuotaProvider.h"

namespace tamado {

class OpenCodeProvider final : public IAiQuotaProvider {
public:
    std::string ProviderId() const override { return "opencode"; }
    ProviderFetchResult Fetch(const AiProviderConfig& cfg, const std::atomic<bool>& stop) override;
};

} // namespace tamado
