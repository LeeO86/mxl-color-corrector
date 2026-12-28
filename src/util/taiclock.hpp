#pragma once
// The host clock's TAI offset: every grain time comes from CLOCK_TAI, which is only
// right when the kernel knows TAI − UTC. Hosts without a time service often have 0.
#include <cmath>
#include <ctime>

namespace cc
{
constexpr int kTaiMinusUtc = 37;   // since 2017-01-01; a new leap second changes it

inline int hostTaiOffset()
{
    timespec tai{}, utc{};
    ::clock_gettime(CLOCK_TAI, &tai);
    ::clock_gettime(CLOCK_REALTIME, &utc);
    return static_cast<int>(std::lround(static_cast<double>(tai.tv_sec - utc.tv_sec) + static_cast<double>(tai.tv_nsec - utc.tv_nsec) / 1e9));
}

inline bool timingTrusted()
{
    return hostTaiOffset() == kTaiMinusUtc;
}
} // namespace cc
