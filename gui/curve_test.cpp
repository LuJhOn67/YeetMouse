// `make test`: the curve reproduces a traced Razer Synapse curve and survives export + import
#include <cassert>
#include <cmath>
#include <cstdio>
#include <sstream>

#include "ConfigHelper.h"
#include "Monotone.h"

int main() {
    Parameters p;
    p.accelMode = AccelMode_CustomCurve;
    p.rotation = 6;
    p.sens = 1;
    p.useAnisotropy = true;
    p.customCurve.points = {{0, 1.115f}, {16.6f, 1.13f}, {20.35f, 2.215f}, {60.25f, 2.22f}, {98.5f, 2.215f}};
    MonotoneControls(p.customCurve);
    p.lutSize = BuildLut(p.customCurve, p.lutDataX, p.lutDataY);

    assert(p.lutSize >= 2 && p.lutSize <= MAX_LUT_ARRAY_SIZE);
    for (int i = 0; i < p.lutSize; i++) {
        assert(i == 0 || p.lutDataX[i] >= p.lutDataX[i - 1]);
        assert(p.lutDataY[i] > 1.11 && p.lutDataY[i] < 2.23); // no overshoot
    }

    assert(std::abs(LutEval(p.lutDataX, p.lutDataY, p.lutSize, 500) - 2.215) < 1e-4); // flat past the end

    // Pixels read off the Synapse graph
    const double traced[][2] = {{8, 1.12}, {16.95, 1.158}, {17.57, 1.339}, {18.4, 1.673}, {19.02, 1.933},
                                {19.65, 2.133}, {30.46, 2.22}, {82.44, 2.22}};
    double worst = 0;
    for (const auto &t: traced)
        worst = std::max(worst, std::abs(LutEval(p.lutDataX, p.lutDataY, p.lutSize, t[0]) - t[1]));
    printf("%d LUT samples, worst error %.3f\n", p.lutSize, worst);
    assert(worst < 0.06);

    const std::string text = ConfigHelper::ExportPlainText(p, false);
    std::stringstream in(text);
    bool header = false;
    static char buf[MAX_LUT_BUF_LEN];
    const auto back = ConfigHelper::ImportAny(in, buf, header, nullptr);
    assert(back && back->accelMode == AccelMode_CustomCurve && back->rotation == 6);
    assert(back->customCurve.points.size() == 5 && back->lutSize == p.lutSize);

    // The most points the GUI allows must still fit the driver's curve buffer
    CustomCurve full;
    full.points.clear();
    for (int i = 0; i < 16; i++)
        full.points.emplace_back(i * 10.f, 1 + i % 2);
    MonotoneControls(full);
    const int n = BuildLut(full, p.lutDataX, p.lutDataY);
    assert(n >= 2 && n <= MAX_LUT_ARRAY_SIZE && p.lutDataX[n - 1] > p.lutDataX[n - 2]); // or the driver drops it
    for (int i = 1; i < n; i++)
        assert(p.lutDataX[i] >= p.lutDataX[i - 1] && p.lutDataY[i] > 0.999 && p.lutDataY[i] < 2.001);

    // A file's LUT_size must not decide how many samples get written
    std::stringstream big("sens=1\nLUT_size=100000\nLUT_data=0,1;5,2;\n");
    assert(ConfigHelper::ImportAny(big, buf, header, nullptr)->lutSize == 2);
    CustomCurve reread;
    assert(reread.ImportCustomCurve(full.ExportCustomCurve()) && reread.points.size() == 16);

    std::stringstream huge("sens=1e999\nLUT_size=2\nLUT_data=0,1;5,2;\n");
    assert(std::isnan(ConfigHelper::ImportAny(huge, buf, header, nullptr)->sens)); // used to throw

    // Swipes along a line 6 degrees below horizontal, both directions; a circle has no direction
    SwipeAxis line, circle;
    for (int i = -20; i <= 20; i++) {
        line.Add(i * std::cos(6 * DEG2RAD), i * std::sin(6 * DEG2RAD));
        circle.Add(std::cos(i * 9 * DEG2RAD), std::sin(i * 9 * DEG2RAD));
    }
    assert(std::abs(line.Degrees() - 6) < 0.01 && line.Straightness() > 0.99);
    assert(circle.Straightness() < 0.1);

    // A LUT is only editable as points if no two are nearly on top of each other (a step divides by zero)
    const double apart[] = {0, 0.5, 20}, step[] = {0, 5, 5};
    assert(Spaced(apart, 3) && !Spaced(step, 3));

    puts("OK");
    return 0;
}
