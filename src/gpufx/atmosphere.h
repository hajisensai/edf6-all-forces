#pragma once
#include <cmath>
#include <cstdint>
#include <functional>
#include <queue>
#include <vector>
namespace atmosphere {
inline uint32_t HashU32(uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352du;
    x ^= x >> 15; x *= 0x846ca68bu;
    return x ^ (x >> 16);
}
inline float Hash01(uint32_t s) { return float(HashU32(s) & 0xFFFFFFu) / 16777216.0f; }
inline float Smooth(float e0, float e1, float x) {
    float t = (x - e0) / (e1 - e0);
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    return t * t * (3.0f - 2.0f * t);
}
template<class Emit>
inline void Shower(float sec, Emit&& emit, int count = 190) {
    constexpr float kPi = 3.14159265f, kTwoPi = 6.2831853f;
    constexpr float rx = 0.42f, ry = 0.76f, rz = 0.495984f;
    for (int i = 0; i < count; ++i) {
        uint32_t b = uint32_t(i) * 73856093u + 19349663u;
        float per = 2.6f + Hash01(b + 1) * 4.4f;
        float t = sec + Hash01(b + 2) * per;
        float cf = std::floor(t / per);
        float lt = t - cf * per;
        uint32_t s = HashU32(b ^ (uint32_t(cf > 0.0f ? cf : 0.0f) * 83492791u));
        float life = 0.55f + Hash01(s + 1) * 0.85f;
        if (lt < 0.0f || lt > life) continue;
        float u = lt / life;
        float a = Smooth(0.0f, 0.14f, u) * (1.0f - Smooth(0.50f, 1.0f, u)) * (0.65f + Hash01(s + 2) * 0.35f);
        if (a <= 0.002f) continue;
        float d = 280.0f + Hash01(s + 3) * 480.0f;
        float az = Hash01(s + 4) * kTwoPi, el = 0.30f + Hash01(s + 5) * 1.05f;
        float mx = d * std::cos(el) * std::cos(az), my = d * std::sin(el), mz = d * std::cos(el) * std::sin(az);
        float vx = -rx + (Hash01(s + 6) - 0.5f) * 0.08f;
        float vy = -ry + (Hash01(s + 7) - 0.5f) * 0.06f;
        float vz = -rz + (Hash01(s + 8) - 0.5f) * 0.08f;
        float vl = std::sqrt(vx * vx + vy * vy + vz * vz);
        if (vl < 1e-5f) continue;
        vx /= vl; vy /= vl; vz /= vl;
        float tr = (130.0f + Hash01(s + 9) * 150.0f) * life;
        float hs = (u - 0.5f) * tr;
        float lag = 0.16f + 0.12f * std::sin(u * kPi);
        float ts = ((u > lag ? u - lag : 0.0f) - 0.5f) * tr;
        float hx = mx + vx * hs, hy = my + vy * hs, hz = mz + vz * hs;
        float d2 = hx * hx + hy * hy + hz * hz;
        if (hy < 20.0f || d2 < 40000.0f || d2 > 722500.0f) continue;
        float w = (0.42f + 0.00165f * std::sqrt(d2)) * (0.45f + 0.55f * a);
        emit(hx, hy, hz, mx + vx * ts, my + vy * ts, mz + vz * ts, w, a);
    }
}
template<int N>
inline void PuddleWaterLevel(const float* g, float* w, float cell = 1.0f, float max_slope = 0.25f, float min_depth = 0.01f) {
    if (!g || !w) return;
    constexpr int M = N * N;
    for (int i = 0; i < M; ++i) w[i] = g[i];
    static_assert(N >= 3);
    struct Node { float h; int i; bool operator>(const Node& o) const { return h > o.h; } };
    uint8_t vis[M]{};
    std::priority_queue<Node, std::vector<Node>, std::greater<Node>> pq;
    // Use the diagonals too. An open corner drains into the lower cell.
    constexpr int dx[8] = {1,-1,0,0,1,1,-1,-1}, dy[8] = {0,0,1,-1,1,-1,1,-1};
    auto seed = [&](int i) { if (!vis[i]) { vis[i] = 1; pq.push({g[i], i}); } };
    for (int y = 0; y < N; ++y) for (int x = 0; x < N; ++x) {
        int i = y * N + x;
        if (!std::isfinite(g[i])) {
            vis[i] = 1;
            for (int k = 0; k < 8; ++k) {
                int nx = x + dx[k], ny = y + dy[k];
                if (nx >= 0 && nx < N && ny >= 0 && ny < N) {
                    int ni = ny * N + nx;
                    if (std::isfinite(g[ni])) seed(ni);
                }
            }
        } else if (x == 0 || x == N - 1 || y == 0 || y == N - 1) seed(i);
    }
    while (!pq.empty()) {
        Node c = pq.top(); pq.pop();
        int x = c.i % N, y = c.i / N;
        for (int k = 0; k < 8; ++k) {
            int nx = x + dx[k], ny = y + dy[k];
            if (nx < 0 || nx >= N || ny < 0 || ny >= N) continue;
            int ni = ny * N + nx;
            if (vis[ni]) continue;
            vis[ni] = 1;
            float wh = g[ni] < c.h ? c.h : g[ni];
            w[ni] = wh;
            pq.push({wh, ni});
        }
    }
    float mdh = max_slope * (cell > 1e-4f ? cell : 1.0f);
    for (int y = 0; y < N; ++y) for (int x = 0; x < N; ++x) {
        int i = y * N + x;
        if (!std::isfinite(g[i]) || w[i] - g[i] < min_depth) { w[i] = g[i]; continue; }
        if (max_slope > 0.0f) for (int k = 0; k < 4; ++k) {
            int nx = x + dx[k], ny = y + dy[k];
            if (nx >= 0 && nx < N && ny >= 0 && ny < N) {
                float nh = g[ny * N + nx];
                if (std::isfinite(nh) && std::fabs(nh - g[i]) > mdh) { w[i] = g[i]; break; }
            }
        }
    }
}
} // namespace atmosphere
