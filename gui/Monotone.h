#pragma once
#include <cmath>

#include "DriverHelper.h"

// Smooth curve through the points that never overshoots them (monotone cubic, Fritsch-Butland),
// stored as Bezier handles so the driver params and config files stay in upstream's format.
inline void MonotoneControls(CustomCurve &c) {
    const int n = static_cast<int>(c.points.size());
    if (n < 2)
        return;

    const auto &p = c.points;
    auto h = [&](int i) { return p[i + 1].x - p[i].x; };
    auto d = [&](int i) { return (p[i + 1].y - p[i].y) / h(i); };
    auto tangent = [&](int i) -> float {
        if (i == 0)
            return d(0);
        if (i == n - 1)
            return d(n - 2);
        if (d(i - 1) * d(i) <= 0)
            return 0;
        const float w1 = 2 * h(i) + h(i - 1), w2 = h(i) + 2 * h(i - 1);
        return (w1 + w2) / (w1 / d(i - 1) + w2 / d(i));
    };

    c.control_points.resize(n - 1);
    for (int i = 0; i < n - 1; i++) {
        const float third = h(i) / 3;
        c.control_points[i][0] = {p[i].x + third, p[i].y + tangent(i) * third};
        c.control_points[i][1] = {p[i + 1].x - third, p[i + 1].y - tangent(i + 1) * third};
    }
}

// The LUT the driver runs, ending in a flat sample: otherwise the driver keeps the last slope forever.
inline int BuildLut(const CustomCurve &c, double *x, double *y) {
    const int n = std::min(c.ExportCurveToLUT(x, y), MAX_LUT_ARRAY_SIZE - 1);
    if (n < 2)
        return n;
    x[n - 1] = c.points.back().x;
    y[n - 1] = y[n] = c.points.back().y;
    x[n] = x[n - 1] + 1;
    return n + 1;
}

// A LUT can be edited as points only if no two are closer than the drag limit (a step would divide by zero)
inline bool Spaced(const double *x, int n) {
    for (int i = 1; i < n; i++)
        if (x[i] - x[i - 1] < 0.5)
            return false;
    return true;
}

// What the driver does with a LUT: linear between samples, first value below, last slope above.
inline double LutEval(const double *x, const double *y, int n, double speed) {
    if (n < 2)
        return 1;
    if (speed <= x[0])
        return y[0];
    int i = 1;
    while (i < n - 1 && speed > x[i])
        i++;
    const double dx = x[i] - x[i - 1];
    return dx > 0 ? y[i - 1] + (y[i] - y[i - 1]) * (speed - x[i - 1]) / dx : y[i];
}

// Direction of back-and-forth swipes, from mouse deltas in screen coordinates (y down, like the driver)
struct SwipeAxis {
    double xx = 0, yy = 0, xy = 0;

    void Add(double dx, double dy) {
        xx += dx * dx;
        yy += dy * dy;
        xy += dx * dy;
    }
    double Degrees() const { return 0.5 * std::atan2(2 * xy, xx - yy) / DEG2RAD; }
    // 1 for a straight line, 0 for a circle or no movement
    double Straightness() const { return xx + yy > 0 ? std::hypot(xx - yy, 2 * xy) / (xx + yy) : 0; }
};
