// Native navigation polygon clipping & ring subdivision for pylib/nav_obstacles.py and pylib/import_navmesh.py.
// Exact float64 ports of nav_obstacles.Cutter (cut_edge / clip / conform) and import_navmesh.divided().
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

inline uint64_t edge_key(int32_t u, int32_t v) {
    return (uint64_t(uint32_t(u)) << 32) | uint64_t(uint32_t(v));
}

struct SplitInfo {
    int axis = 0;
    std::vector<int32_t> parts;
};

struct Cutter {
    std::vector<std::array<double, 3>> points;
    std::unordered_map<uint64_t, uint64_t> roots;
    std::unordered_map<uint64_t, SplitInfo> splits;

    explicit Cutter(const float* verts, int32_t n_verts) {
        points.resize(size_t(n_verts));
        for (int32_t i = 0; i < n_verts; ++i) {
            points[size_t(i)] = {double(verts[i * 3]), double(verts[i * 3 + 1]), double(verts[i * 3 + 2])};
        }
    }

    int32_t cut_edge(int32_t u, int32_t v, double t) {
        const auto a = points[size_t(u)];
        const auto b = points[size_t(v)];
        const std::array<double, 3> p = {
            a[0] + t * (b[0] - a[0]),
            a[1] + t * (b[1] - a[1]),
            a[2] + t * (b[2] - a[2]),
        };
        const uint64_t uv = edge_key(u, v);
        auto it = roots.find(uv);
        const uint64_t root = (it != roots.end())
            ? it->second
            : edge_key(u < v ? u : v, u < v ? v : u);
        const int32_t first = int32_t(root >> 32);
        const int32_t last = int32_t(root & 0xFFFFFFFFu);
        auto& info = splits[root];
        if (info.parts.empty()) {
            const auto& st = points[size_t(first)];
            const auto& en = points[size_t(last)];
            info.axis = (std::fabs(st[0] - en[0]) > std::fabs(st[2] - en[2])) ? 0 : 2;
            info.parts.push_back(first);
            info.parts.push_back(last);
        }
        int32_t k = -1;
        const int axis = info.axis;
        for (int32_t idx : info.parts) {
            if (std::fabs(points[size_t(idx)][size_t(axis)] - p[size_t(axis)]) < 0.002) {
                k = idx;
                break;
            }
        }
        if (k < 0) {
            k = int32_t(points.size());
            points.push_back(p);
            info.parts.push_back(k);
        }
        if (u != k) {
            roots[edge_key(u, k)] = root;
            roots[edge_key(k, u)] = root;
        }
        if (v != k) {
            roots[edge_key(v, k)] = root;
            roots[edge_key(k, v)] = root;
        }
        return k;
    }

    void clip(
        const std::vector<int32_t>& loop,
        const double* planes,
        int32_t n_planes,
        std::vector<std::vector<int32_t>>& outside_out,
        std::vector<int32_t>& inside_out) {
        outside_out.clear();
        inside_out.clear();
        std::vector<int32_t> remaining = loop;
        std::vector<double> dist;
        std::vector<int32_t> inner, outer;
        for (int32_t pi = 0; pi < n_planes; ++pi) {
            const double nx = planes[pi * 3];
            const double nz = planes[pi * 3 + 1];
            const double c = planes[pi * 3 + 2];
            const size_t n = remaining.size();
            dist.resize(n);
            double dmin = 1e300, dmax = -1e300;
            for (size_t j = 0; j < n; ++j) {
                const auto& pt = points[size_t(remaining[j])];
                const double d = nx * pt[0] + nz * pt[2] + c;
                dist[j] = d;
                if (d < dmin) dmin = d;
                if (d > dmax) dmax = d;
            }
            if (dmin >= -0.002) continue;
            if (dmax <= 0.002) {
                outside_out.clear();
                outside_out.push_back(loop);
                inside_out.clear();
                return;
            }
            inner.clear();
            outer.clear();
            for (size_t j = 0; j < n; ++j) {
                const size_t prev = (j == 0) ? (n - 1) : (j - 1);
                const double a = dist[prev];
                const double b = dist[j];
                const int32_t v = remaining[j];
                if ((a < -0.002 && b > 0.002) || (b < -0.002 && a > 0.002)) {
                    const int32_t mid = cut_edge(remaining[prev], v, a / (a - b));
                    inner.push_back(mid);
                    outer.push_back(mid);
                }
                if (b >= -0.002) inner.push_back(v);
                if (b <= 0.002) outer.push_back(v);
            }
            if (inner.size() < 3 || outer.size() < 3) {
                outside_out.clear();
                outside_out.push_back(loop);
                inside_out.clear();
                return;
            }
            outside_out.push_back(outer);
            remaining.swap(inner);
        }
        inside_out.swap(remaining);
    }

    void conform(const std::vector<int32_t>& loop, std::vector<int32_t>& out) const {
        if (splits.empty()) {
            out = loop;
            return;
        }
        out.clear();
        out.reserve(loop.size() + 4);
        const size_t n = loop.size();
        std::vector<int32_t> inner;
        for (size_t j = 0; j < n; ++j) {
            const int32_t u = loop[j];
            const int32_t v = loop[(j + 1) % n];
            out.push_back(u);
            auto rit = roots.find(edge_key(u, v));
            const uint64_t root = (rit != roots.end())
                ? rit->second
                : edge_key(u < v ? u : v, u < v ? v : u);
            auto sit = splits.find(root);
            if (sit != splits.end()) {
                const int axis = sit->second.axis;
                const double a = points[size_t(u)][size_t(axis)];
                const double b = points[size_t(v)][size_t(axis)];
                const double lo = a < b ? a : b;
                const double hi = a < b ? b : a;
                inner.clear();
                for (int32_t idx : sit->second.parts) {
                    const double val = points[size_t(idx)][size_t(axis)];
                    if (val > lo && val < hi) inner.push_back(idx);
                }
                if (inner.size() > 1) {
                    if (a > b) {
                        std::stable_sort(inner.begin(), inner.end(), [&](int32_t i1, int32_t i2) {
                            return points[size_t(i1)][size_t(axis)] > points[size_t(i2)][size_t(axis)];
                        });
                    } else {
                        std::stable_sort(inner.begin(), inner.end(), [&](int32_t i1, int32_t i2) {
                            return points[size_t(i1)][size_t(axis)] < points[size_t(i2)][size_t(axis)];
                        });
                    }
                }
                for (int32_t idx : inner) out.push_back(idx);
            }
        }
    }
};

}  // namespace

// Exact port of import_navmesh.divided(ring, most, thin).
// Returns number of output polygons, or -1 if out_verts/out_counts capacity exceeded.
extern "C" __declspec(dllexport) int32_t edf6_nav_divide_ring(
    const double* xz,
    int32_t n,
    int32_t most,
    double thin,
    int32_t* out_verts,
    int32_t* out_counts,
    int32_t max_verts,
    int32_t max_polys) {
    std::vector<std::vector<int32_t>> todo;
    std::vector<int32_t> initial(static_cast<size_t>(n));
    for (int32_t i = 0; i < n; ++i) initial[size_t(i)] = i;
    todo.push_back(std::move(initial));

    int32_t npolys = 0;
    int32_t vpos = 0;
    std::vector<double> x, z, turned;
    while (!todo.empty()) {
        std::vector<int32_t> p = std::move(todo.back());
        todo.pop_back();
        const int32_t k = int32_t(p.size());
        if (k <= most) {
            if (npolys >= max_polys || vpos + k > max_verts) return -1;
            out_counts[npolys++] = k;
            std::memcpy(out_verts + vpos, p.data(), size_t(k) * sizeof(int32_t));
            vpos += k;
            continue;
        }
        x.resize(size_t(k));
        z.resize(size_t(k));
        for (int32_t t = 0; t < k; ++t) {
            x[size_t(t)] = xz[size_t(p[size_t(t)]) * 2];
            z[size_t(t)] = xz[size_t(p[size_t(t)]) * 2 + 1];
        }
        turned.resize(size_t(k + 1));
        turned[0] = 0.0;
        for (int32_t t = 0; t < k; ++t) {
            const int32_t nxt = (t + 1 == k) ? 0 : (t + 1);
            turned[size_t(t + 1)] = turned[size_t(t)] + (x[size_t(t)] * z[size_t(nxt)] - z[size_t(t)] * x[size_t(nxt)]);
        }
        const double total = turned[size_t(k)];
        const double sign = (total > 0.0) ? 1.0 : ((total < 0.0) ? -1.0 : 0.0);
        const double thresh_k = 0.75 * double(k);

        bool found = false;
        int32_t best_a = 0, best_b = 0;
        int32_t best_large_key = 0;
        double best_len = 1e300;
        for (int32_t i = 0; i < k; ++i) {
            for (int32_t j = i + 2; j < k; ++j) {
                const double area = turned[size_t(j)] - turned[size_t(i)]
                    + x[size_t(j)] * z[size_t(i)] - z[size_t(j)] * x[size_t(i)];
                const double length = std::hypot(x[size_t(i)] - x[size_t(j)], z[size_t(i)] - z[size_t(j)]);
                const double a1 = area * sign;
                const double a2 = (total - area) * sign;
                const double amin = a1 < a2 ? a1 : a2;
                const double lmax = length > 1e-6 ? length : 1e-6;
                if (!(amin > thin * lmax)) continue;
                const int32_t s1 = j - i + 1;
                const int32_t s2 = k - (j - i) + 1;
                const int32_t larger = s1 > s2 ? s1 : s2;
                const int32_t large_key = (double(larger) > thresh_k) ? larger : 0;
                if (!found || large_key < best_large_key || (large_key == best_large_key && length < best_len)) {
                    found = true;
                    best_a = i;
                    best_b = j;
                    best_large_key = large_key;
                    best_len = length;
                }
            }
        }
        if (!found) {
            if (npolys >= max_polys || vpos + k > max_verts) return -1;
            out_counts[npolys++] = k;
            std::memcpy(out_verts + vpos, p.data(), size_t(k) * sizeof(int32_t));
            vpos += k;
            continue;
        }
        std::vector<int32_t> left(p.begin() + best_a, p.begin() + best_b + 1);
        std::vector<int32_t> right;
        right.reserve(size_t(k - best_b + best_a + 1));
        right.insert(right.end(), p.begin() + best_b, p.end());
        right.insert(right.end(), p.begin(), p.begin() + best_a + 1);
        todo.push_back(std::move(left));
        todo.push_back(std::move(right));
    }
    return npolys;
}

extern "C" __declspec(dllexport) void edf6_nav_clip_free(void* ptr) {
    std::free(ptr);
}

// Clips one tile's polygons against `n_obs` candidate obstacles and conforms all shared edges.
// Returns a malloc'd binary buffer (free via edf6_nav_clip_free), or nullptr if no face was hit.
// Layout: int32[3] = {out_nverts, out_npolys, out_total_pv}, float[out_nverts*3],
//         int32[out_npolys] owners, int32[out_npolys] counts, int32[out_total_pv] poly_verts.
extern "C" __declspec(dllexport) void* edf6_nav_partition_tile(
    const float* verts,
    int32_t n_verts,
    const int32_t* poly_verts,
    const int32_t* poly_starts,
    const int32_t* poly_counts,
    int32_t n_polys,
    const int32_t* obs_records,
    const double* obs_y,
    const double* obs_boxes,
    const int32_t* obs_plane_starts,
    const int32_t* obs_plane_counts,
    const double* planes,
    int32_t n_obs,
    double reach,
    size_t* out_size) {
    *out_size = 0;
    if (n_polys <= 0 || n_obs <= 0) return nullptr;

    const size_t np_sz = static_cast<size_t>(n_polys);
    std::vector<float> lo_x(np_sz), lo_y(np_sz), lo_z(np_sz);
    std::vector<float> hi_x(np_sz), hi_y(np_sz), hi_z(np_sz);
    for (int32_t f = 0; f < n_polys; ++f) {
        const int32_t st = poly_starts[f];
        const int32_t cnt = poly_counts[f];
        const int32_t v0 = poly_verts[st];
        float mnx = verts[v0 * 3], mny = verts[v0 * 3 + 1], mnz = verts[v0 * 3 + 2];
        float mxx = mnx, mxy = mny, mxz = mnz;
        for (int32_t j = 1; j < cnt; ++j) {
            const int32_t vi = poly_verts[st + j];
            const float vx = verts[vi * 3], vy = verts[vi * 3 + 1], vz = verts[vi * 3 + 2];
            if (vx < mnx) mnx = vx;
            if (vx > mxx) mxx = vx;
            if (vy < mny) mny = vy;
            if (vy > mxy) mxy = vy;
            if (vz < mnz) mnz = vz;
            if (vz > mxz) mxz = vz;
        }
        lo_x[size_t(f)] = mnx; lo_y[size_t(f)] = mny; lo_z[size_t(f)] = mnz;
        hi_x[size_t(f)] = mxx; hi_y[size_t(f)] = mxy; hi_z[size_t(f)] = mxz;
    }

    Cutter cutter(verts, n_verts);
    using FaceParts = std::vector<std::pair<std::vector<int32_t>, int32_t>>;
    std::unordered_map<int32_t, FaceParts> parts;
    std::vector<std::vector<int32_t>> outside;
    std::vector<int32_t> inside;

    for (int32_t oi = 0; oi < n_obs; ++oi) {
        const double x0 = obs_boxes[oi * 4];
        const double z0 = obs_boxes[oi * 4 + 1];
        const double x1 = obs_boxes[oi * 4 + 2];
        const double z1 = obs_boxes[oi * 4 + 3];
        const double y = obs_y[oi];
        const double y_hi = y + reach;
        const double y_lo = y - reach;
        const int32_t rec = obs_records[oi];
        const double* pl = planes + size_t(obs_plane_starts[oi]) * 3;
        const int32_t np = obs_plane_counts[oi];

        for (int32_t face = 0; face < n_polys; ++face) {
            if (!(double(hi_x[size_t(face)]) > x0 && double(lo_x[size_t(face)]) < x1 &&
                  double(hi_z[size_t(face)]) > z0 && double(lo_z[size_t(face)]) < z1 &&
                  double(lo_y[size_t(face)]) <= y_hi && double(hi_y[size_t(face)]) >= y_lo)) {
                continue;
            }
            auto it = parts.find(face);
            FaceParts current;
            if (it == parts.end()) {
                const int32_t st = poly_starts[face];
                const int32_t cnt = poly_counts[face];
                current.emplace_back(std::vector<int32_t>(poly_verts + st, poly_verts + st + cnt), -1);
            } else {
                current = std::move(it->second);
            }
            FaceParts next_parts;
            next_parts.reserve(current.size() + 2);
            for (auto& item : current) {
                if (item.second >= 0) {
                    next_parts.push_back(std::move(item));
                    continue;
                }
                cutter.clip(item.first, pl, np, outside, inside);
                for (auto& p : outside) next_parts.emplace_back(std::move(p), -1);
                if (!inside.empty()) next_parts.emplace_back(std::move(inside), rec);
            }
            parts[face] = std::move(next_parts);
        }
    }

    if (parts.empty()) return nullptr;

    std::vector<int32_t> out_owners;
    std::vector<int32_t> out_counts;
    std::vector<int32_t> out_pv;
    out_owners.reserve(size_t(n_polys) * 2);
    out_counts.reserve(size_t(n_polys) * 2);
    out_pv.reserve(size_t(n_polys) * 8);
    std::vector<int32_t> orig, conformed;

    for (int32_t face = 0; face < n_polys; ++face) {
        auto it = parts.find(face);
        if (it == parts.end()) {
            const int32_t st = poly_starts[face];
            const int32_t cnt = poly_counts[face];
            orig.assign(poly_verts + st, poly_verts + st + cnt);
            cutter.conform(orig, conformed);
            out_owners.push_back(-1);
            out_counts.push_back(int32_t(conformed.size()));
            out_pv.insert(out_pv.end(), conformed.begin(), conformed.end());
        } else {
            for (const auto& item : it->second) {
                cutter.conform(item.first, conformed);
                out_owners.push_back(item.second);
                out_counts.push_back(int32_t(conformed.size()));
                out_pv.insert(out_pv.end(), conformed.begin(), conformed.end());
            }
        }
    }

    const int32_t nv = int32_t(cutter.points.size());
    const int32_t np = int32_t(out_owners.size());
    const int32_t tpv = int32_t(out_pv.size());
    const size_t total_bytes =
        3 * sizeof(int32_t)
        + size_t(nv) * 3 * sizeof(float)
        + size_t(np) * sizeof(int32_t)
        + size_t(np) * sizeof(int32_t)
        + size_t(tpv) * sizeof(int32_t);
    uint8_t* buf = static_cast<uint8_t*>(std::malloc(total_bytes));
    if (!buf) return nullptr;
    uint8_t* p = buf;
    const int32_t hdr[3] = {nv, np, tpv};
    std::memcpy(p, hdr, sizeof(hdr)); p += sizeof(hdr);
    float* fverts = reinterpret_cast<float*>(p);
    for (int32_t i = 0; i < nv; ++i) {
        fverts[i * 3] = float(cutter.points[size_t(i)][0]);
        fverts[i * 3 + 1] = float(cutter.points[size_t(i)][1]);
        fverts[i * 3 + 2] = float(cutter.points[size_t(i)][2]);
    }
    p += size_t(nv) * 3 * sizeof(float);
    if (np > 0) {
        std::memcpy(p, out_owners.data(), size_t(np) * sizeof(int32_t)); p += size_t(np) * sizeof(int32_t);
        std::memcpy(p, out_counts.data(), size_t(np) * sizeof(int32_t)); p += size_t(np) * sizeof(int32_t);
    }
    if (tpv > 0) {
        std::memcpy(p, out_pv.data(), size_t(tpv) * sizeof(int32_t));
    }
    *out_size = total_bytes;
    return buf;
}
