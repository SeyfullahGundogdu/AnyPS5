#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_DRIVER_DISPATCH_WRITERANGESET_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_DRIVER_DISPATCH_WRITERANGESET_HPP

#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

namespace AgcDriver::DriverDetail {

class WriteRangeSet {
public:
    using Range = std::pair<std::uint64_t, std::uint64_t>;

    void Add(std::uint64_t begin, std::uint64_t end) {
        if (begin >= end) {
            points.emplace_back(begin, end);
            return;
        }
        auto first = std::upper_bound(ranges.begin(), ranges.end(), begin, [](std::uint64_t value, const Range& range) { return value < range.second; });
        auto last = first;
        while (last != ranges.end() && last->first < end) {
            begin = std::min(begin, last->first);
            end = std::max(end, last->second);
            ++last;
        }
        first = ranges.erase(first, last);
        ranges.insert(first, {begin, end});
    }

    bool Overlaps(std::uint64_t begin, std::uint64_t end) const {
        const auto found = std::upper_bound(ranges.begin(), ranges.end(), begin, [](std::uint64_t value, const Range& range) { return value < range.second; });
        if (found != ranges.end() && found->first < end) return true;
        return std::any_of(points.begin(), points.end(), [&](const Range& point) { return point.first < end && begin < point.second; });
    }

private:
    std::vector<Range> ranges;
    std::vector<Range> points;
};

}

#endif
