// Fast 14-ray cockpit exposure test for pylib/cockpits.py (exact port of cockpits.exposed + _escapes).
// Uses a 128x128 2D CSR spatial grid per ray direction with early-exit Moller-Trumbore intersection.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace {

constexpr int kGridCells = 128;
constexpr int kNumCells = kGridCells * kGridCells;
constexpr double kDiag = 0.57735;

constexpr double kRays[14][3] = {
    { 1.0,  0.0,  0.0}, {-1.0,  0.0,  0.0},
    { 0.0,  1.0,  0.0}, { 0.0, -1.0,  0.0},
    { 0.0,  0.0,  1.0}, { 0.0,  0.0, -1.0},
    { kDiag,  kDiag,  kDiag}, { kDiag,  kDiag, -kDiag},
    { kDiag, -kDiag,  kDiag}, { kDiag, -kDiag, -kDiag},
    {-kDiag,  kDiag,  kDiag}, {-kDiag,  kDiag, -kDiag},
    {-kDiag, -kDiag,  kDiag}, {-kDiag, -kDiag, -kDiag},
};

struct TriPre {
    double v0x, v0y, v0z;
    double e1x, e1y, e1z;
    double e2x, e2y, e2z;
    double px, py, pz;
    double inv;
    uint8_t ok;
};

inline int clamp_cell(double x, double lo, double inv_h) {
    int c = int(std::floor((x - lo) * inv_h));
    if (c < 0) return 0;
    if (c >= kGridCells) return kGridCells - 1;
    return c;
}

}  // namespace

// Tests `n_pts` unique points (n_pts * 3 doubles) against `n_tris` hull triangles (n_tris * 9 doubles).
// Writes 1 to out_exposed[i] if any of the 14 rays from pts[i] misses all triangles (t > 1e-4), else 0.
extern "C" __declspec(dllexport) int edf6_cockpit_exposed(
    const double* tris,
    size_t n_tris,
    const double* pts,
    size_t n_pts,
    uint8_t* out_exposed) {
    if (n_pts == 0) return 0;
    if (n_tris == 0) {
        std::fill(out_exposed, out_exposed + n_pts, uint8_t(1));
        return 0;
    }
    std::fill(out_exposed, out_exposed + n_pts, uint8_t(0));

    std::vector<size_t> rest;
    rest.reserve(n_pts);
    for (size_t i = 0; i < n_pts; ++i) rest.push_back(i);

    std::vector<TriPre> tpre(n_tris);
    std::vector<int> tu0(n_tris), tu1(n_tris), tv0(n_tris), tv1(n_tris);
    std::vector<double> pu(n_pts), pv(n_pts);
    std::vector<uint32_t> cell_count(kNumCells);
    std::vector<uint32_t> cell_off(kNumCells + 1);
    std::vector<uint32_t> cell_cur(kNumCells);
    std::vector<uint32_t> cell_tris;
    std::vector<size_t> next_rest;
    next_rest.reserve(n_pts);

    for (int ri = 0; ri < 14 && !rest.empty(); ++ri) {
        const double dx = kRays[ri][0], dy = kRays[ri][1], dz = kRays[ri][2];
        // Orthonormal basis (a, b) perpendicular to d, matching cockpits._escapes.
        double ax, ay, az;
        if (std::fabs(dx) < 0.9) {
            // cross(d, (1, 0, 0)) = (0, dz, -dy)
            ax = 0.0; ay = dz; az = -dy;
        } else {
            // cross(d, (0, 1, 0)) = (-dz, 0, dx)
            ax = -dz; ay = 0.0; az = dx;
        }
        const double an = std::sqrt(ax * ax + ay * ay + az * az);
        ax /= an; ay /= an; az /= an;
        const double bx = dy * az - dz * ay;
        const double by = dz * ax - dx * az;
        const double bz = dx * ay - dy * ax;

        double lo_u = 1e300, hi_u = -1e300, lo_v = 1e300, hi_v = -1e300;
        for (size_t pi : rest) {
            const double x = pts[pi * 3], y = pts[pi * 3 + 1], z = pts[pi * 3 + 2];
            const double u = x * ax + y * ay + z * az;
            const double v = x * bx + y * by + z * bz;
            pu[pi] = u;
            pv[pi] = v;
            if (u < lo_u) lo_u = u;
            if (u > hi_u) hi_u = u;
            if (v < lo_v) lo_v = v;
            if (v > hi_v) hi_v = v;
        }

        // First pass on triangles: compute UV bounds and Moller-Trumbore precomputation.
        std::vector<double> tmin_u(n_tris), tmax_u(n_tris), tmin_v(n_tris), tmax_v(n_tris);
        for (size_t t = 0; t < n_tris; ++t) {
            const double* q = tris + t * 9;
            const double x0 = q[0], y0 = q[1], z0 = q[2];
            const double x1 = q[3], y1 = q[4], z1 = q[5];
            const double x2 = q[6], y2 = q[7], z2 = q[8];
            const double u0 = x0 * ax + y0 * ay + z0 * az;
            const double u1 = x1 * ax + y1 * ay + z1 * az;
            const double u2 = x2 * ax + y2 * ay + z2 * az;
            const double v0 = x0 * bx + y0 * by + z0 * bz;
            const double v1 = x1 * bx + y1 * by + z1 * bz;
            const double v2 = x2 * bx + y2 * by + z2 * bz;
            const double mnu = std::min({u0, u1, u2}), mxu = std::max({u0, u1, u2});
            const double mnv = std::min({v0, v1, v2}), mxv = std::max({v0, v1, v2});
            tmin_u[t] = mnu; tmax_u[t] = mxu; tmin_v[t] = mnv; tmax_v[t] = mxv;
            if (mnu < lo_u) lo_u = mnu;
            if (mxu > hi_u) hi_u = mxu;
            if (mnv < lo_v) lo_v = mnv;
            if (mxv > hi_v) hi_v = mxv;

            const double e1x = x1 - x0, e1y = y1 - y0, e1z = z1 - z0;
            const double e2x = x2 - x0, e2y = y2 - y0, e2z = z2 - z0;
            const double px = dy * e2z - dz * e2y;
            const double py = dz * e2x - dx * e2z;
            const double pz = dx * e2y - dy * e2x;
            const double det = e1x * px + e1y * py + e1z * pz;
            const bool ok = std::fabs(det) > 1e-12;
            tpre[t] = {x0, y0, z0, e1x, e1y, e1z, e2x, e2y, e2z, px, py, pz, ok ? (1.0 / det) : 0.0, uint8_t(ok ? 1 : 0)};
        }

        double span = std::max(hi_u - lo_u, hi_v - lo_v);
        if (span < 1e-6) span = 1e-6;
        const double h = span / double(kGridCells) * (1.0 + 1e-9);
        const double inv_h = 1.0 / h;
        const double eps = 1e-7 * span + 1e-9;

        std::fill(cell_count.begin(), cell_count.end(), 0u);
        size_t total_refs = 0;
        for (size_t t = 0; t < n_tris; ++t) {
            if (!tpre[t].ok) {
                tu0[t] = 1; tu1[t] = 0;
                continue;
            }
            const int c0 = clamp_cell(tmin_u[t] - eps, lo_u, inv_h);
            const int c1 = clamp_cell(tmax_u[t] + eps, lo_u, inv_h);
            const int r0 = clamp_cell(tmin_v[t] - eps, lo_v, inv_h);
            const int r1 = clamp_cell(tmax_v[t] + eps, lo_v, inv_h);
            tu0[t] = c0; tu1[t] = c1; tv0[t] = r0; tv1[t] = r1;
            for (int c = c0; c <= c1; ++c) {
                const int base = c * kGridCells;
                for (int r = r0; r <= r1; ++r) {
                    ++cell_count[size_t(base + r)];
                }
            }
            total_refs += size_t(c1 - c0 + 1) * size_t(r1 - r0 + 1);
        }

        cell_off[0] = 0;
        for (int i = 0; i < kNumCells; ++i) {
            cell_off[size_t(i + 1)] = cell_off[size_t(i)] + cell_count[size_t(i)];
            cell_cur[size_t(i)] = cell_off[size_t(i)];
        }
        cell_tris.resize(total_refs);
        for (size_t t = 0; t < n_tris; ++t) {
            if (tu0[t] > tu1[t]) continue;
            for (int c = tu0[t]; c <= tu1[t]; ++c) {
                const int base = c * kGridCells;
                for (int r = tv0[t]; r <= tv1[t]; ++r) {
                    cell_tris[cell_cur[size_t(base + r)]++] = uint32_t(t);
                }
            }
        }

        next_rest.clear();
        for (size_t pi : rest) {
            const int cu = clamp_cell(pu[pi], lo_u, inv_h);
            const int cv = clamp_cell(pv[pi], lo_v, inv_h);
            const int cid = cu * kGridCells + cv;
            const uint32_t start = cell_off[size_t(cid)];
            const uint32_t end = cell_off[size_t(cid + 1)];
            const double ox = pts[pi * 3], oy = pts[pi * 3 + 1], oz = pts[pi * 3 + 2];
            bool hit = false;
            for (uint32_t k = start; k < end; ++k) {
                const TriPre& tp = tpre[cell_tris[k]];
                const double sx = ox - tp.v0x;
                const double sy = oy - tp.v0y;
                const double sz = oz - tp.v0z;
                const double u = (sx * tp.px + sy * tp.py + sz * tp.pz) * tp.inv;
                if (u < 0.0 || u > 1.0) continue;
                const double qx = sy * tp.e1z - sz * tp.e1y;
                const double qy = sz * tp.e1x - sx * tp.e1z;
                const double qz = sx * tp.e1y - sy * tp.e1x;
                const double v = (qx * dx + qy * dy + qz * dz) * tp.inv;
                if (v < 0.0 || u + v > 1.0) continue;
                const double dist = (tp.e2x * qx + tp.e2y * qy + tp.e2z * qz) * tp.inv;
                if (dist > 1e-4) {
                    hit = true;
                    break;
                }
            }
            if (!hit) {
                out_exposed[pi] = 1;
            } else {
                next_rest.push_back(pi);
            }
        }
        rest.swap(next_rest);
    }
    return 0;
}
