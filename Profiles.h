#pragma once
#include <string>
struct MetricsSnapshot;

namespace Profiles {
    // Bind one Auto session to the foreground process and its runtime conditions.
    bool BeginAdaptive(const std::wstring& selected, const MetricsSnapshot& sample);
    bool StillApplicable(const MetricsSnapshot& sample);
}
