// Simple Raw Accel style front end: one drawn curve, drag its points. main.cpp (the full upstream GUI) is not built.
#include <ImGui/imgui.h>
#include <ImGui/implot.h>
#include <GLFW/glfw3.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>

#include "ConfigHelper.h"
#include "DriverHelper.h"
#include "FunctionHelper.h"
#include "Monotone.h"
#include "gui.h"

// The curve is stored in the driver's 128-number custom curve buffer: 2 + 8 per extra point
constexpr int MAX_POINTS = 16;
constexpr float MAX_RATIO = 10;
// Below 1e-4 a LUT sample is written as "1e-05", which the driver cannot parse
constexpr float MIN_RATIO = 0.01f;

static Parameters cur;          // what the screen shows
static Parameters applied;      // what the driver runs
static Parameters shape;        // applied without the global scaling, to compare with the drawn curve
static CachedFunction applied_plot;
static char lut_text[MAX_LUT_BUF_LEN];
static bool has_driver = false, has_privilege = false;
static const char *status = "";
static bool measuring = false; // the cursor is captured while the user swipes

static void Rebuild() {
    cur.accelMode = AccelMode_CustomCurve;
    MonotoneControls(cur.customCurve);
    cur.lutSize = BuildLut(cur.customCurve, cur.lutDataX, cur.lutDataY);
}

// Takes a config from the driver or a file. Keeps its curve untouched until a point is edited.
static bool Load(const Parameters &in) {
    const bool curve = in.accelMode == AccelMode_CustomCurve && in.customCurve.points.size() >= 2 &&
                       in.lutSize >= 2 && in.lutSize <= MAX_LUT_ARRAY_SIZE;
    const bool small_lut = in.accelMode == AccelMode_Lut && in.lutSize >= 2 && in.lutSize <= MAX_POINTS &&
                           Spaced(in.lutDataX, in.lutSize);
    if (!curve && !small_lut)
        return false;
    for (const float v: {in.sens, in.ratioYX, in.rotation, in.preScale, in.offset, in.inCap, in.outCap,
                         in.asThreshold, in.asAngle})
        if (!std::isfinite(v))
            return false;

    cur = in;
    cur.useAnisotropy = true; // always write ratioYX as shown
    if (small_lut) {
        cur.customCurve.points.clear();
        for (int i = 0; i < in.lutSize; i++)
            cur.customCurve.points.emplace_back((float) in.lutDataX[i], (float) in.lutDataY[i]);
        Rebuild();
    }
    return true;
}

static void SetApplied(const Parameters &p) {
    applied = shape = p;
    shape.sens = shape.preScale = 1;
    shape.outCap = shape.inCap = shape.offset = 0;
    applied_plot = CachedFunction(PLOT_X_RANGE / PLOT_POINTS, &shape);
    applied_plot.PreCacheFunc();
}

static void Apply(bool persist) {
    Parameters out = cur;
    CachedFunction check(PLOT_X_RANGE / PLOT_POINTS, &out);
    check.PreCacheFunc();
    if (!check.isValid) {
        status = "Not applied: the curve is not valid";
        return;
    }
    if (!out.SaveAll(!persist)) {
        status = "Could not write the driver settings";
        return;
    }
    if (persist) {
        const bool saved = DriverHelper::SavePersistentParameters();
        DriverHelper::SaveParameters();
        status = saved ? "Applied and saved" : "Applied, but saving to /etc/yeetmouse.conf failed";
    } else
        status = "Applied";
    SetApplied(out);
}

static void Import(const Parameters &in) {
    status = Load(in) ? "Imported (press Apply)" : "Import needs a curve file, or a LUT with 16 points at most, 0.5 apart";
}

static void DropFile(GLFWwindow *, int count, const char *paths[]) {
    if (count < 1)
        return;
    std::ifstream file(paths[0]);
    const std::string path = paths[0];
    bool header = path.size() > 2 && path.compare(path.size() - 2, 2, ".h") == 0;
    if (auto res = ConfigHelper::ImportAny(file, lut_text, header, nullptr))
        Import(res.value());
    else
        status = "Not a config file";
}

static void SetMeasuring(bool on) {
    measuring = on;
    glfwSetInputMode(GUI::window, GLFW_CURSOR, on ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL);
    if (on) // no widget may react to the swipes or the finishing click
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NoMouse;
    else
        ImGui::GetIO().ConfigFlags &= ~ImGuiConfigFlags_NoMouse;
}

// Sets the rotation that makes the user's horizontal swipes come out horizontal
static void Measure() {
    static SwipeAxis axis;
    static double last_x = 0, last_y = 0;
    static int frames = 0;

    if (!measuring) {
        if (ImGui::Button("Measure by swiping", {-1, 0})) {
            if (has_driver && applied.asThreshold > 0) {
                status = "Set angle snap to 0 and Apply first";
                return;
            }
            axis = {};
            frames = 0;
            status = "Swipe left and right a few times, then click. Esc cancels";
            SetMeasuring(true);
        }
        return;
    }

    double x, y;
    GUI::GetMousePos(&x, &y);
    // The driver stretched Y by the applied ratio, undo that
    const double ratio = has_driver && applied.ratioYX > 0 ? applied.ratioYX : 1;
    if (++frames > 2) // capturing the cursor can make it jump
        axis.Add(x - last_x, (y - last_y) / ratio);
    last_x = x;
    last_y = y;

    if (glfwGetKey(GUI::window, GLFW_KEY_ESCAPE) == GLFW_PRESS) {
        status = "";
        SetMeasuring(false);
    } else if (glfwGetMouseButton(GUI::window, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS) {
        const double angle = axis.Degrees();
        if (axis.xx + axis.yy < 10000 || axis.Straightness() < 0.8 || std::abs(angle) > 45)
            status = "Could not tell the direction: swipe further, left and right only";
        else {
            // what already runs, minus what is still off. Rounded: the driver can't read "1e-05"
            const double base = has_driver ? applied.rotation : 0;
            cur.rotation = (float) (std::round((base - angle) * 10) / 10) + 0.0f; // no "-0.0"
            status = "Rotation measured (press Apply)";
        }
        SetMeasuring(false);
    }
}

// Rough input speed (counts/ms) from the cursor, only while it moves over this window
static double MouseSpeed() {
    using namespace std::chrono;
    static auto last_time = steady_clock::now();
    static double last_x = 0, last_y = 0, smooth = 0;

    double x, y;
    GUI::GetMousePos(&x, &y);
    const auto now = steady_clock::now();
    const double ms = std::max(1.0, duration<double, std::milli>(now - last_time).count());
    double speed = std::hypot(x - last_x, y - last_y) / ms;
    last_time = now;
    last_x = x;
    last_y = y;

    if (has_driver) // undo the applied acceleration
        speed /= std::max(0.05, (double) applied_plot.EvalFuncAt((float) speed) * applied.sens);
    smooth = smooth * 0.75 + speed * 0.25;
    return smooth;
}

static void Plot() {
    auto &points = cur.customCurve.points;
    const double speed = MouseSpeed();
    bool changed = false, on_point = false;
    int remove = -1;

    if (!ImPlot::BeginPlot("##curve", {-1, -1}, ImPlotFlags_NoMenus | ImPlotFlags_NoBoxSelect))
        return;
    ImPlot::SetupAxis(ImAxis_X1, "Input speed (counts/ms)");
    ImPlot::SetupAxis(ImAxis_Y1, "Output / input ratio");
    ImPlot::SetupAxesLimits(0, 105, 0, 3, ImPlotCond_Once);

    if (has_driver) {
        ImPlotSpec spec;
        spec.LineColor = ImVec4(0.4f, 0.4f, 0.4f, 1);
        ImPlot::PlotLine("Applied", applied_plot.values, PLOT_POINTS, applied_plot.x_stride, 0, spec);
    }

    ImPlotSpec spec;
    spec.LineColor = ImVec4(1.0f, 0.55f, 0.1f, 1);
    spec.LineWeight = 2;
    ImPlot::PlotLine("Curve", cur.lutDataX, cur.lutDataY, cur.lutSize, spec);
    if (cur.lutSize >= 2) { // past the last sample
        const int last = cur.lutSize - 1;
        const double tail_x[] = {cur.lutDataX[last], 200};
        const double tail_y[] = {cur.lutDataY[last], LutEval(cur.lutDataX, cur.lutDataY, cur.lutSize, 200)};
        ImPlot::PlotLine("Curve", tail_x, tail_y, 2, spec);
    }

    for (int i = 0; i < (int) points.size(); i++) {
        double x = points[i].x, y = points[i].y;
        bool hovered = false, held = false;
        if (ImPlot::DragPoint(i, &x, &y, ImVec4(1.0f, 0.55f, 0.1f, 1), 6, 0, nullptr, &hovered, &held)) {
            const float low = i > 0 ? points[i - 1].x + 0.5f : 0;
            const float high = i + 1 < (int) points.size() ? points[i + 1].x - 0.5f : 1000;
            points[i].x = i == 0 ? 0 : std::clamp((float) x, low, high);
            points[i].y = std::clamp((float) y, MIN_RATIO, MAX_RATIO);
            changed = true;
        }
        on_point |= hovered || held;
        if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right))
            remove = i;
    }

    double dot_x = speed, dot_y = LutEval(cur.lutDataX, cur.lutDataY, cur.lutSize, speed);
    ImPlotSpec dot;
    dot.Marker = ImPlotMarker_Circle;
    dot.MarkerSize = 5;
    dot.FillColor = ImVec4(0.3f, 0.8f, 1.0f, 1);
    ImPlot::PlotScatter("Mouse", &dot_x, &dot_y, 1, dot);

    if (remove >= 0 && points.size() > 2) {
        points.erase(points.begin() + remove);
        points[0].x = 0;
        changed = true;
    } else if (!on_point && ImPlot::IsPlotHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        const ImPlotPoint m = ImPlot::GetPlotMousePos();
        const auto at = std::find_if(points.begin(), points.end(), [&](const auto &p) { return p.x > m.x; });
        const bool apart = std::all_of(points.begin(), points.end(), [&](const auto &p) { return std::abs(p.x - m.x) >= 0.5; });
        if ((int) points.size() < MAX_POINTS && m.x > 0 && apart) {
            points.insert(at, Ex_Vec2((float) m.x, std::clamp((float) m.y, MIN_RATIO, MAX_RATIO)));
            changed = true;
        }
    }

    if (changed)
        Rebuild();
    ImPlot::EndPlot();
}

static void Panel() {
    ImGui::PushItemWidth(120);
    ImGui::DragFloat("Sensitivity", &cur.sens, 0.005f, 0.005f, 5, "%.3f", ImGuiSliderFlags_AlwaysClamp);
    ImGui::DragFloat("Y/X ratio", &cur.ratioYX, 0.005f, 0.005f, 5, "%.3f", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SliderFloat("Rotation (deg)", &cur.rotation, -45, 45, "%.1f"); // Ctrl+click to type any angle
    cur.rotation = std::clamp(cur.rotation, -180.f, 180.f);
    Measure();

    if (ImGui::CollapsingHeader("Advanced")) {
        ImGui::DragFloat("Pre-scale", &cur.preScale, 0.005f, 0.01f, 10, "%.3f", ImGuiSliderFlags_AlwaysClamp);
        ImGui::DragFloat("Offset", &cur.offset, 0.05f, -50, 50, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        ImGui::DragFloat("Input cap", &cur.inCap, 0.1f, 0, 200, "%.1f", ImGuiSliderFlags_AlwaysClamp);
        ImGui::DragFloat("Output cap", &cur.outCap, 0.01f, 0, 10, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        ImGui::DragFloat("Angle snap (deg)", &cur.asThreshold, 0.1f, 0, 179, "%.1f", ImGuiSliderFlags_AlwaysClamp);
        ImGui::DragFloat("Snap angle (deg)", &cur.asAngle, 0.1f, 0, 179, "%.1f", ImGuiSliderFlags_AlwaysClamp);
    }
    ImGui::PopItemWidth();

    ImGui::SeparatorText("Points (speed, ratio)");
    auto &points = cur.customCurve.points;
    ImGui::PushItemWidth(-1);
    for (int i = 0; i < (int) points.size(); i++) {
        float v[2] = {points[i].x, points[i].y};
        ImGui::PushID(i);
        ImGui::InputFloat2("##point", v, "%.3f");
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            const float low = i > 0 ? points[i - 1].x + 0.5f : 0;
            const float high = i + 1 < (int) points.size() ? points[i + 1].x - 0.5f : 1000;
            points[i].x = i == 0 ? 0 : std::clamp(v[0], low, high);
            points[i].y = std::clamp(v[1], MIN_RATIO, MAX_RATIO);
            Rebuild();
        }
        ImGui::PopID();
    }
    ImGui::PopItemWidth();
    ImGui::TextDisabled("Drag a point to move it\nDouble-click: add a point\nRight-click a point: remove");

    ImGui::Separator();
    using namespace std::chrono;
    static steady_clock::time_point last_apply;
    // The driver ignores updates that come less than a second apart
    ImGui::BeginDisabled(!has_privilege || steady_clock::now() - last_apply < milliseconds(1100));
    if (ImGui::Button("Apply", {-1, 36})) {
        Apply(false);
        last_apply = steady_clock::now();
    }
    if (ImGui::Button("Apply + Save", {-1, 0})) {
        Apply(true);
        last_apply = steady_clock::now();
    }
    ImGui::SetItemTooltip("Keeps the settings after a reboot");
    ImGui::EndDisabled();

    ImGui::BeginDisabled(!has_driver);
    if (ImGui::Button("Undo changes", {-1, 0}) && !Load(applied))
        status = "The applied setting is not a curve";
    ImGui::EndDisabled();

    if (ImGui::Button("Import", {-1, 0})) {
        Parameters in;
        if (ConfigHelper::ImportFile(lut_text, in))
            Import(in);
    }
    ImGui::SetItemTooltip("Needs zenity. You can also drop a file on the window");
    if (ImGui::Button("Export", {-1, 0}))
        ConfigHelper::ExportPlainText(cur, true);

    ImGui::TextWrapped("%s", status);
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 0.3f, 0.3f, 1));
    if (!has_driver)
        ImGui::TextWrapped("Driver not found: edit and export only");
    else if (!has_privilege)
        ImGui::TextWrapped("Not in the yeetmouse group: cannot apply");
    ImGui::PopStyleColor();
}

static int OnGui() {
    ImGui::BeginChild("panel", {260, 0}, ImGuiChildFlags_Border);
    Panel();
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginGroup();
    Plot();
    ImGui::EndGroup();
    return 0;
}

int main() {
    if (GUI::Setup(OnGui) != 0)
        return 1;
    ImPlot::CreateContext();
    ImPlot::GetInputMap().Fit = ImGuiMouseButton_Middle; // double-click adds a point instead
    ImGui::GetIO().IniFilename = nullptr;
    PLOT_X_RANGE = 200;

    has_privilege = std::ifstream(YEETMOUSE_PARAMS_DIR "update").is_open();
    has_driver = DriverHelper::ValidateDirectory();

    Parameters start;
    if (has_driver) {
        int fixed = 0;
        DriverHelper::CleanParameters(fixed);
        DriverHelper::ParseAllParameters(start, lut_text);
        SetApplied(start);
    }
    if (!has_driver || !Load(start)) {
        // Keep the driver's other settings, start from a gentle curve
        cur = start;
        cur.useAnisotropy = true;
        cur.customCurve.points = {{0, 1}, {20, 1}, {50, 2}, {100, 2}};
        Rebuild();
        if (has_driver)
            status = "The applied setting is not a curve: Apply replaces it";
    }
    glfwSetDropCallback(GUI::window, DropFile);

    while (!GUI::RenderFrame()) {}

    GUI::ShutDown();
    return 0;
}
