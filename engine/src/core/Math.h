#pragma once

#include <algorithm>
#include <cmath>

namespace sc {

constexpr double kPi = 3.14159265358979323846;

template <typename T>
struct TVec3 {
    T x{}, y{}, z{};

    constexpr TVec3() = default;
    constexpr TVec3(T x_, T y_, T z_) : x(x_), y(y_), z(z_) {}
    template <typename U>
    explicit constexpr TVec3(const TVec3<U>& o) : x(T(o.x)), y(T(o.y)), z(T(o.z)) {}

    constexpr TVec3 operator+(const TVec3& o) const { return {x + o.x, y + o.y, z + o.z}; }
    constexpr TVec3 operator-(const TVec3& o) const { return {x - o.x, y - o.y, z - o.z}; }
    constexpr TVec3 operator-() const { return {-x, -y, -z}; }
    constexpr TVec3 operator*(T s) const { return {x * s, y * s, z * s}; }
    constexpr TVec3 operator/(T s) const { return {x / s, y / s, z / s}; }
    TVec3& operator+=(const TVec3& o) { x += o.x; y += o.y; z += o.z; return *this; }
    TVec3& operator-=(const TVec3& o) { x -= o.x; y -= o.y; z -= o.z; return *this; }
};

using Vec3 = TVec3<float>;
using DVec3 = TVec3<double>;

template <typename T> constexpr T dot(const TVec3<T>& a, const TVec3<T>& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
template <typename T> constexpr TVec3<T> cross(const TVec3<T>& a, const TVec3<T>& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
template <typename T> T length(const TVec3<T>& v) { return std::sqrt(dot(v, v)); }
template <typename T> TVec3<T> normalize(const TVec3<T>& v) {
    T len = length(v);
    return len > T(0) ? v / len : v;
}
template <typename T> constexpr T lerp(T a, T b, T t) { return a + (b - a) * t; }
template <typename T> TVec3<T> lerp(const TVec3<T>& a, const TVec3<T>& b, T t) { return a + (b - a) * t; }

struct Vec4 {
    float x = 0, y = 0, z = 0, w = 0;
};

// 4x4 float matrix, column-major (m[col * 4 + row]), matching Metal's float4x4 memory layout.
struct Mat4 {
    float m[16] = {};

    float& at(int row, int col) { return m[col * 4 + row]; }
    float at(int row, int col) const { return m[col * 4 + row]; }

    static Mat4 identity() {
        Mat4 r;
        r.at(0, 0) = r.at(1, 1) = r.at(2, 2) = r.at(3, 3) = 1.0f;
        return r;
    }

    // Right-handed view space (camera looks down -Z), clip-space depth in [0, 1].
    static Mat4 perspective(float fovY, float aspect, float zNear, float zFar) {
        Mat4 r;
        float f = 1.0f / std::tan(fovY * 0.5f);
        r.at(0, 0) = f / aspect;
        r.at(1, 1) = f;
        r.at(2, 2) = zFar / (zNear - zFar);
        r.at(2, 3) = zNear * zFar / (zNear - zFar);
        r.at(3, 2) = -1.0f;
        return r;
    }

    // Off-axis frustum (for projector walls later): extents at the near plane.
    static Mat4 frustum(float l, float r_, float b, float t, float n, float f) {
        Mat4 r;
        r.at(0, 0) = 2 * n / (r_ - l);
        r.at(0, 2) = (r_ + l) / (r_ - l);
        r.at(1, 1) = 2 * n / (t - b);
        r.at(1, 2) = (t + b) / (t - b);
        r.at(2, 2) = f / (n - f);
        r.at(2, 3) = n * f / (n - f);
        r.at(3, 2) = -1.0f;
        return r;
    }

    static Mat4 lookAt(const Vec3& eye, const Vec3& target, const Vec3& up) {
        Vec3 f = normalize(target - eye);
        Vec3 s = normalize(cross(f, up));
        Vec3 u = cross(s, f);
        Mat4 r = identity();
        r.at(0, 0) = s.x;  r.at(0, 1) = s.y;  r.at(0, 2) = s.z;  r.at(0, 3) = -dot(s, eye);
        r.at(1, 0) = u.x;  r.at(1, 1) = u.y;  r.at(1, 2) = u.z;  r.at(1, 3) = -dot(u, eye);
        r.at(2, 0) = -f.x; r.at(2, 1) = -f.y; r.at(2, 2) = -f.z; r.at(2, 3) = dot(f, eye);
        return r;
    }

    Vec4 operator*(const Vec4& v) const {
        return {at(0, 0) * v.x + at(0, 1) * v.y + at(0, 2) * v.z + at(0, 3) * v.w,
                at(1, 0) * v.x + at(1, 1) * v.y + at(1, 2) * v.z + at(1, 3) * v.w,
                at(2, 0) * v.x + at(2, 1) * v.y + at(2, 2) * v.z + at(2, 3) * v.w,
                at(3, 0) * v.x + at(3, 1) * v.y + at(3, 2) * v.z + at(3, 3) * v.w};
    }

    Mat4 operator*(const Mat4& b) const {
        Mat4 r;
        for (int c = 0; c < 4; ++c)
            for (int row = 0; row < 4; ++row) {
                float s = 0;
                for (int k = 0; k < 4; ++k) s += at(row, k) * b.at(k, c);
                r.at(row, c) = s;
            }
        return r;
    }
};

}  // namespace sc
