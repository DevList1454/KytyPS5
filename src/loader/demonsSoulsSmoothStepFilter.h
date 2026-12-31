#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace Loader::DemonsSoulsSmoothStep {

inline constexpr unsigned MaxWindow = 32;

inline unsigned ParseWindow(const char* value) {
	if (!value) return 0;
	unsigned n = 0;
	for (; *value; ++value) {
		if (*value < '0' || *value > '9') return 0;
		n = n * 10 + (*value - '0');
		if (n > MaxWindow) return 0;
	}
	return n >= 2 ? n : 0;
}

class Filter {
public:
	explicit Filter(unsigned window = 8): m_window(std::clamp(window, 2u, MaxWindow)) {}

	struct Result {
		bool   replace = false;
		double measured = 0;
		float  step = 0;
	};

	Result Skip(double now) {
		m_previous = now;
		m_seed = true;
		return {};
	}

	Result Update(double now, bool reset, float expected, float minimum, float maximum, float leftover) {
		if (!std::isfinite(now) || !std::isfinite(expected) || expected <= 0 || !std::isfinite(minimum) ||
		    !std::isfinite(maximum) || maximum < expected || minimum > maximum) {
			return Skip(now);
		}
		const double elapsed = now - m_previous;
		m_previous = now;
		const bool bypass = reset || !std::isfinite(elapsed) || elapsed < 0 || !std::isfinite(leftover) || leftover > maximum;
		if (m_seed || bypass) {
			m_ring.fill(expected);
			m_sum   = double(expected) * m_window;
			m_index = 0;
			m_carry = 0;
			m_seed  = false;
		}
		if (bypass) return {};

		const double dt = std::min(elapsed, double(maximum));
		m_sum += dt - m_ring[m_index];
		m_ring[m_index] = dt;
		if (++m_index == m_window) m_index = 0;

		const double floor = minimum < 0 ? expected : minimum;
		const double owed  = std::max(0.0f, leftover);
		const double candidate = m_sum / m_window + m_carry;
		// At the frame limit absorb jitter of either sign, even a late first frame.
		constexpr double jitter = 0.002;
		const double reserve = floor == expected ? jitter : 0;
		const double step = std::clamp(candidate - reserve, floor, double(maximum));
		const float  result = static_cast<float>(std::min(step + owed, double(maximum)));
		// Charge only newly issued time. Drop overflow at the combined cap beyond the jitter reserve.
		m_carry = std::clamp(candidate - (result - owed), -jitter, reserve);
		return {true, dt, result};
	}

private:
	std::array<double, MaxWindow> m_ring {};
	unsigned m_window, m_index = 0;
	double   m_sum = 0, m_carry = 0, m_previous = std::numeric_limits<double>::quiet_NaN();
	bool     m_seed = true;
};

} // namespace Loader::DemonsSoulsSmoothStep
