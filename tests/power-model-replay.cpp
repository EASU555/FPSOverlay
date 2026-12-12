// Build with C++20. Arguments: comparison.csv meter.csv alignment_ms.
// Uses the recorded internal rail sum, not a second fit or future interpolation.
// Designed for a single G815LR AC trace. Blank estimates mean no fresh reading.
#include "../features/PowerModel.h"
#include <array>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>
#include <stdexcept>

namespace model = fpsoverlay::power;
using Tick = std::uint64_t;

static std::vector<std::string> fields(const std::string& row)
{
    std::vector<std::string> result(1);
    bool quoted = false;
    for (char c : row) {
        if (c == '"') quoted = !quoted;
        else if (c == ',' && !quoted) result.emplace_back();
        else result.back() += c;
    }
    if (quoted) throw std::runtime_error("Malformed CSV");
    return result;
}

struct Filter {
    Tick interval, previous = 0, sequence = 0;
    bool updated;
    float watts = 0;

    Filter(Tick period, bool modern) : interval(period), updated(modern) {}
    void advance(Tick now, Tick sample, float internal, float gpu)
    {
        const float raw = model::OutletWatts(internal, updated ? gpu : 0.0f);
        const float diff = raw - watts;
        const Tick dt = now - previous;
        if (watts > 0 && dt <= 15000) {
            const bool due = dt >= interval;
            if (updated ? !model::ConsumeSnapshot(sample, sequence, due, true, diff) : !due)
                return;
            const float elapsed = static_cast<float>(dt) / 1000.0f;
            const float delta = std::fabs(diff);
            const float alpha = updated ? model::OutletAlpha(diff, elapsed, 5)
                : model::TimedAlpha(delta >= 22 ? 0.70f : delta >= 12 ? 0.10f : 0.05f, elapsed);
            if (!(alpha >= 0 && alpha <= 1)) throw std::runtime_error("Invalid gain");
            watts += diff * alpha;
        } else watts = raw;
        sequence = sample;
        previous = now;
    }
};

struct Point {
    Tick time = 0;
    float gpu = 0;
    std::array<float, 4> predictions{};
};

int main(int argc, char** argv) try
{
    if (argc != 4) throw std::runtime_error("Expected comparison.csv meter.csv alignment_ms");
    std::ifstream trace(argv[1]), meter(argv[2]);
    const double offset = std::stod(argv[3]);
    std::string row;
    if (!std::getline(trace,row) || row.find("fusion_internal_w") == std::string::npos)
        throw std::runtime_error("Expected power comparison trace");
    std::array<Filter,4> filters{Filter(250,false), Filter(250,true), Filter(2000,false), Filter(2000,true)};
    std::vector<Point> points;
    while (std::getline(trace,row)) {
        const auto f = fields(row);
        if (f.size() < 18 || f[4] != "1") throw std::runtime_error("Expected AC trace");
        Point point;
        point.time = std::stoull(f[2]);
        if (!points.empty() && point.time < points.back().time)
            throw std::runtime_error("Out of order samples");
        const bool fresh = !f[7].empty() && !f[10].empty() &&
            std::stoull(f[10]) <= model::comparisonExpiryMs;
        point.gpu = f[16].empty() || f[17].empty() ? 0 : std::stof(f[17]);
        for (size_t i = 0; i < filters.size(); ++i) {
            auto& filter = filters[i];
            if (fresh)
                filter.advance(point.time, std::stoull(f[9]), std::stof(f[7]), point.gpu);
            else filter.watts = 0;
            point.predictions[i] = filter.watts;
        }
        points.push_back(point);
    }
    if (points.empty() || !std::getline(meter,row) || row.find("actual_outlet_w") == std::string::npos)
        throw std::runtime_error("Expected elapsed_seconds,actual_outlet_w");
    std::cout << "aligned_ms,meter_w,dgpu_w,old250,new250,old2000,new2000\n";
    size_t index = 0, count = 0;
    while (std::getline(meter,row)) {
        const auto f = fields(row);
        const double t = std::stod(f.at(0)) * 1000 + offset;
        if (t < points.front().time || t > points.back().time) continue;
        if (t < points[index].time) throw std::runtime_error("Unsorted meter samples");
        while (index + 1 < points.size() && points[index+1].time <= t) ++index;
        const auto& point = points[index];
        std::cout << t << ',' << std::stod(f.at(1)) << ',' << point.gpu;
        for (float v : point.predictions) {
            std::cout << ',';
            if (v > 0) std::cout << v;
        }
        std::cout << '\n';
        if (point.predictions[0] > 0) ++count;
    }
    return count ? 0 : 2;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
