#pragma once

#include <array>
#include <cmath>
#include <optional>

namespace dsr::join_landing {
using Point = std::array<float, 4>;
struct Hit { Point position, normal; };

inline float HorizontalDistanceSquared(const Point& a, const Point& b) {
    const float x = a[0] - b[0], z = a[2] - b[2];
    return x*x + z*z;
}

inline bool NearHost(const Point& host, const Point& candidate) {
    const float horizontal = HorizontalDistanceSquared(host, candidate);
    return horizontal >= 1.0f && horizontal <= 3.25f*3.25f &&
           std::abs(host[1] - candidate[1]) <= .75f;
}

inline Point Raised(Point p, float height) {
    p[1] += height;
    return p;
}

// Cast takes a segment in game coordinates and returns its first collision.
template<class Cast>
std::optional<Point> Check(const Point& host, Point candidate, Cast&& cast) {
    if (!NearHost(host, candidate)) return {};
    const auto floor = [&](const Point& p) -> std::optional<Point> {
        const auto hit = cast(Raised(p, .65f), Raised(p, -.70f));
        if (!hit || !(hit->normal[1] >= .70f && hit->normal[1] <= 1.01f)) return {};
        return hit->position;
    };
    auto ground = floor(candidate);
    if (!ground || std::abs((*ground)[1] - host[1]) > .60f) return {};
    candidate[1] = (*ground)[1];

    constexpr float radius = .33f;
    for (const auto& offset : std::array<std::array<float, 2>, 5>{{
            {0,0}, {radius,0}, {-radius,0}, {0,radius}, {0,-radius}}}) {
        Point edge = candidate;
        edge[0] += offset[0];
        edge[2] += offset[1];
        auto support = floor(edge);
        if (!support || std::abs((*support)[1] - candidate[1]) > .24f ||
            cast(Raised(edge, .12f), Raised(edge, 1.85f))) return {};
    }
    const auto along = [&](float fraction) {
        return Point{host[0]+(candidate[0]-host[0])*fraction,
                     host[1]+(candidate[1]-host[1])*fraction,
                     host[2]+(candidate[2]-host[2])*fraction, 1.f};
    };
    for (float fraction : {.33f, .66f}) {
        const auto p = along(fraction);
        const auto support = floor(p);
        if (!support || std::abs((*support)[1]-p[1]) > .43f) return {};
    }
    for (float height : {.40f, 1.28f})
        if (cast(Raised(along(.38f), height), Raised(candidate, height))) return {};
    candidate[1] += .04f;
    return candidate;
}

template<class Cast>
std::optional<Point> Find(const Point& host, float yaw, Cast&& cast) {
    // Close and behind first, with side and front choices for narrow ledges.
    constexpr std::array<std::array<float, 2>, 8> offsets{{
        {0,-1.6f}, {1.6f,0}, {-1.6f,0}, {1.35f,-1.35f}, {-1.35f,-1.35f},
        {0,1.6f}, {1.35f,1.35f}, {-1.35f,1.35f}}};
    const float sine = std::sin(yaw), cosine = std::cos(yaw);
    for (const auto& offset : offsets) {
        const Point candidate{host[0]+offset[0]*cosine+offset[1]*sine, host[1],
                              host[2]-offset[0]*sine+offset[1]*cosine, 1.f};
        if (auto landing = Check(host, candidate, cast)) return landing;
    }
    return {};
}
}
