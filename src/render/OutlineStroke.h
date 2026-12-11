#pragma once

namespace tsukuyomi::outlinestroke {

struct Camera {
    double x[3]{}, y[3]{}, w[3]{};
    double xOff = 0.0, yOff = 0.0, wOff = 0.0;
    double screenWidth = 0.0, screenHeight = 0.0;
};

bool makeCamera(const float vp[16], float screenWidth, float screenHeight, Camera& out);

inline constexpr int kMaxQuads = 3;

int build(const Camera& camera, const double p0[3], const double p1[3], double px, double quads[kMaxQuads][4][3]);

bool sameSide(const Camera& camera, const double from[3], const double to[3], const double at[3], const double dir[3]);

}
