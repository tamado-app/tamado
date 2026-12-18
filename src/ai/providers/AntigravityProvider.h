#pragma once

#include "ai/IAiQuotaProvider.h"

namespace tamado {

class AntigravityProvider final : public IAiQuotaProvider {
public:
    std::string ProviderId() const override { return "antigravity"; }
    ProviderFetchResult Fetch(const AiProviderConfig& cfg, const std::atomic<bool>& stop) override;
};

} // namespace tamado
