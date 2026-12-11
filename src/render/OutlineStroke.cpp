#include "render/OutlineStroke.h"

#include <algorithm>
#include <cmath>

namespace tsukuyomi::outlinestroke {
namespace {

double dot(const double a[3], const double b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

void cross(const double a[3], const double b[3], double out[3])
{
    out[0] = a[1] * b[2] - a[2] * b[1];
    out[1] = a[2] * b[0] - a[0] * b[2];
    out[2] = a[0] * b[1] - a[1] * b[0];
}

constexpr double kNearW = 0.05;
constexpr double kTowardEye = 3.0;
constexpr double kCapLength = 0.866025403784, kCapTop = 0.5;

}

bool makeCamera(const float vp[16], float screenWidth, float screenHeight, Camera& out)
{
    for (int i = 0; i < 16; ++i) {
        if (!std::isfinite(vp[i])) return false;
    }
    for (int k = 0; k < 3; ++k) {
        out.x[k] = vp[k * 4];
        out.y[k] = vp[k * 4 + 1];
        out.w[k] = vp[k * 4 + 3];
    }
    out.xOff = vp[12];
    out.yOff = vp[13];
    out.wOff = vp[15];
    out.screenWidth = screenWidth;
    out.screenHeight = screenHeight;
    const double yScale = std::sqrt(dot(out.y, out.y));
    double yw[3]{};
    cross(out.y, out.w, yw);
    return screenWidth >= 64.0F && screenHeight >= 64.0F && yScale > 0.05 && yScale < 100.0 && std::abs(dot(out.x, yw)) > 1e-6;
}

namespace {

bool toScreen(const Camera& camera, const double p[3], double out[2])
{
    const double w = dot(p, camera.w) + camera.wOff;
    if (!(w > 1e-9)) return false;
    out[0] = (dot(p, camera.x) + camera.xOff) / w * camera.screenWidth * 0.5;
    out[1] = (dot(p, camera.y) + camera.yOff) / w * camera.screenHeight * 0.5;
    return true;
}

}

bool sameSide(const Camera& camera, const double from[3], const double to[3], const double at[3], const double dir[3])
{
    if (!(dot(dir, dir) > 1e-24)) return true;
    const double center[3] = {(from[0] + to[0]) * 0.5, (from[1] + to[1]) * 0.5, (from[2] + to[2]) * 0.5};
    const double* point = dot(at, camera.w) + camera.wOff >= kNearW ? at : center;
    double a[2]{}, b[2]{}, c[2]{};
    if (!toScreen(camera, from, a) || !toScreen(camera, to, b) || !toScreen(camera, point, c)) {
        return true;
    }
    const double dw = dot(dir, camera.w);
    const double dx = dot(dir, camera.x) * camera.screenWidth * 0.5 - c[0] * dw;
    const double dy = dot(dir, camera.y) * camera.screenHeight * 0.5 - c[1] * dw;
    return (b[0] - a[0]) * dx + (b[1] - a[1]) * dy >= 0.0;
}

int build(const Camera& camera, const double p0[3], const double p1[3], double px, double quads[kMaxQuads][4][3])
{
    double p[2][3] = {{p0[0], p0[1], p0[2]}, {p1[0], p1[1], p1[2]}};
    double w[2]{};
    for (int i = 0; i < 2; ++i) w[i] = dot(p[i], camera.w) + camera.wOff;
    if (!(w[0] >= kNearW) && !(w[1] >= kNearW)) return 0;
    if (w[0] < kNearW || w[1] < kNearW) {
        const int back = w[0] < kNearW ? 0 : 1;
        const double t = (kNearW - w[back]) / (w[1 - back] - w[back]);
        for (int k = 0; k < 3; ++k) p[back][k] += (p[1 - back][k] - p[back][k]) * t;
        w[back] = kNearW;
    }

    double s[2][2]{};
    for (int i = 0; i < 2; ++i) {
        s[i][0] = (dot(p[i], camera.x) + camera.xOff) / w[i] * camera.screenWidth * 0.5;
        s[i][1] = (dot(p[i], camera.y) + camera.yOff) / w[i] * camera.screenHeight * 0.5;
    }
    double along[2] = {s[1][0] - s[0][0], s[1][1] - s[0][1]};
    const double length = std::sqrt(along[0] * along[0] + along[1] * along[1]);
    if (length > 1e-6) {
        along[0] /= length;
        along[1] /= length;
    } else {
        along[0] = 1.0;
        along[1] = 0.0;
    }
    const double left[2] = {-along[1], along[0]};

    double yw[3]{}, wx[3]{};
    cross(camera.y, camera.w, yw);
    cross(camera.w, camera.x, wx);
    const double det = dot(camera.x, yw);
    const double yScale = std::sqrt(dot(camera.y, camera.y));
    const double half = px * 0.5;
    const double toward = std::min(kTowardEye * px / (yScale * camera.screenHeight), 0.25);
    const auto corner = [&](int end, double forward, double side, double out[3]) {
        const double a = along[0] * forward + left[0] * side, b = along[1] * forward + left[1] * side;
        const double cx = a * 2.0 / camera.screenWidth * w[end], cy = b * 2.0 / camera.screenHeight * w[end];
        for (int k = 0; k < 3; ++k) {
            out[k] = (p[end][k] + (cx * yw[k] + cy * wx[k]) / det) * (1.0 - toward);
        }
    };
    corner(0, 0.0, -half, quads[0][0]);
    corner(0, 0.0, half, quads[0][1]);
    corner(1, 0.0, half, quads[0][2]);
    corner(1, 0.0, -half, quads[0][3]);
    corner(0, -half * kCapLength, -half * kCapTop, quads[1][0]);
    corner(0, -half * kCapLength, half * kCapTop, quads[1][1]);
    corner(0, 0.0, half, quads[1][2]);
    corner(0, 0.0, -half, quads[1][3]);
    corner(1, 0.0, -half, quads[2][0]);
    corner(1, 0.0, half, quads[2][1]);
    corner(1, half * kCapLength, half * kCapTop, quads[2][2]);
    corner(1, half * kCapLength, -half * kCapTop, quads[2][3]);
    return kMaxQuads;
}

}
