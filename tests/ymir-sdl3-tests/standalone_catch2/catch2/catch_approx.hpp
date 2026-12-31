#pragma once
// Minimal standalone Catch2::Approx shim used only by scripts/uwp/run-tests.ps1 when compiling
// Ymir's port-owned Catch2 tests directly with clang++ (CMake/vcpkg uses real Catch2).

#include <algorithm>
#include <cmath>
#include <limits>

namespace Catch {

class Approx {
public:
    explicit Approx(double value)
        : m_value(value) {}

    Approx &epsilon(double eps) {
        m_epsilon = eps;
        return *this;
    }

    Approx &margin(double m) {
        m_margin = m;
        return *this;
    }

    Approx &scale(double s) {
        m_scale = s;
        return *this;
    }

    friend bool operator==(double lhs, const Approx &rhs) {
        const double diff = std::fabs(lhs - rhs.m_value);
        const double tol = std::max(rhs.m_margin, rhs.m_epsilon * (rhs.m_scale + std::max(std::fabs(lhs), std::fabs(rhs.m_value))));
        return diff <= tol;
    }
    friend bool operator==(const Approx &lhs, double rhs) { return rhs == lhs; }
    friend bool operator!=(double lhs, const Approx &rhs) { return !(lhs == rhs); }
    friend bool operator!=(const Approx &lhs, double rhs) { return !(lhs == rhs); }
    friend bool operator<=(double lhs, const Approx &rhs) { return lhs < rhs.m_value || lhs == rhs; }
    friend bool operator<=(const Approx &lhs, double rhs) { return lhs.m_value < rhs || lhs == rhs; }
    friend bool operator>=(double lhs, const Approx &rhs) { return lhs > rhs.m_value || lhs == rhs; }
    friend bool operator>=(const Approx &lhs, double rhs) { return lhs.m_value > rhs || lhs == rhs; }

private:
    double m_value;
    double m_epsilon = static_cast<double>(std::numeric_limits<float>::epsilon()) * 100.0;
    double m_margin = 0.0;
    double m_scale = 0.0;
};

} // namespace Catch
