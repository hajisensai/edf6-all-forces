// map_underlay._surface_py / _quad_min_py / _lower_py (the height field under a map piece: the lowest triangle over every
// sample, the lowest point of the triangles in every quad, how far every quad's corners must drop) for the installer,
// loaded by pylib/map_underlay.py via ctypes. The same float64 operations in the same order as the numpy (numpy's floats
// are IEEE doubles; MSVC contracts nothing into FMA by default), the same points, the same quads; numpy's minimum.at /
// maximum.at only reduce, so the order the points come in changes nothing. tests/test_native_underlay.py compares both.
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace {

struct Grid {
    double x0, z0, d;
    int64_t nx, nz;
};

// np.minimum.at's step (numpy's _NPY_MIN(current, value)): the current one when it is NaN or less, else the value
inline void lower_to(double& cur, double v) {
    cur = (std::isnan(cur) || cur < v) ? cur : v;
}

bool any_nan(const double* p, size_t n) {
    for (size_t i = 0; i < n; ++i)
        if (std::isnan(p[i])) return true;
    return false;
}

// _quads: every quad (qi, qj, u, v) the point (x, z) lies in (on a line: both sides)
template <class F>
void each_quad(const Grid& g, double x, double z, F&& f) {
    const double fx = (x - g.x0) / g.d, fz = (z - g.z0) / g.d;
    int64_t i = int64_t(std::floor(fx)), j = int64_t(std::floor(fz));
    const double ri = fx - double(i), rj = fz - double(j);
    const bool on_i = (ri < 1e-7) || (ri > 1 - 1e-7);
    const bool on_j = (rj < 1e-7) || (rj > 1 - 1e-7);
    if (ri > 1 - 1e-7) ++i;
    if (rj > 1 - 1e-7) ++j;
    const struct {
        int di, dj;
        bool on;
    } passes[4] = {{0, 0, true}, {-1, 0, on_i}, {0, -1, on_j}, {-1, -1, on_i && on_j}};
    for (const auto& p : passes) {
        if (!p.on) continue;
        const int64_t qi = i + p.di, qj = j + p.dj;
        if (qi < 0 || qi >= g.nx || qj < 0 || qj >= g.nz) continue;
        double u = fx - double(qi), v = fz - double(qj);   // np.clip(., 0, 1)
        u = u < 0 ? 0.0 : (u > 1 ? 1.0 : u);
        v = v < 0 ? 0.0 : (v > 1 ? 1.0 : v);
        f(qi, qj, u, v);
    }
}

// _points: every triangle's vertices and its edges' crossings with the grid's lines and both diagonals of every quad,
// as (x, z, y)
template <class F>
void each_point(const double* tri, size_t n, const Grid& g, F&& f) {
    for (size_t t = 0; t < n; ++t) {
        const double* p = tri + t * 9;
        for (int k = 0; k < 3; ++k) f(p[k * 3 + 0], p[k * 3 + 2], p[k * 3 + 1]);
        for (int e = 0; e < 3; ++e) {
            const double* a = p + e * 3;
            const double* b = p + ((e + 1) % 3) * 3;
            const double ua = (a[0] - g.x0) / g.d, ub = (b[0] - g.x0) / g.d;
            const double va = (a[2] - g.z0) / g.d, vb = (b[2] - g.z0) / g.d;
            const double fam[4][2] = {{ua, ub}, {va, vb}, {ua - va, ub - vb}, {ua + va, ub + vb}};
            for (const auto& ff : fam) {
                const double fa = ff[0], fb = ff[1];
                const double lo = fa < fb ? fa : fb, hi = fa > fb ? fa : fb;
                if (!(hi - lo > 1e-12)) continue;
                const int64_t k0 = int64_t(std::ceil(lo)), k1 = int64_t(std::floor(hi));
                for (int64_t k = k0; k <= k1; ++k) {
                    const double s = (double(k) - fa) / (fb - fa);
                    f(a[0] + s * (b[0] - a[0]), a[2] + s * (b[2] - a[2]), a[1] + s * (b[1] - a[1]));
                }
            }
        }
    }
}

}  // namespace

// `tri`: n triangles (n, 3, 3) of doubles; `out` ((nx + 1) x (nz + 1)) lowered in place. 0: a NaN, handed back.
extern "C" __declspec(dllexport) int edf6_underlay_surface(const double* tri, size_t n, double x0, double z0, double d,
                                                          int64_t nx, int64_t nz, double* out) {
    if (any_nan(tri, n * 9)) return 0;
    const int64_t w = nz + 1;
    for (size_t t = 0; t < n; ++t) {
        const double* p = tri + t * 9;
        const double xmin = std::fmin(std::fmin(p[0], p[3]), p[6]), xmax = std::fmax(std::fmax(p[0], p[3]), p[6]);
        const double zmin = std::fmin(std::fmin(p[2], p[5]), p[8]), zmax = std::fmax(std::fmax(p[2], p[5]), p[8]);
        int64_t i0 = int64_t(std::ceil((xmin - x0) / d - 1e-9));
        int64_t i1 = int64_t(std::floor((xmax - x0) / d + 1e-9));
        int64_t j0 = int64_t(std::ceil((zmin - z0) / d - 1e-9));
        int64_t j1 = int64_t(std::floor((zmax - z0) / d + 1e-9));
        if (i0 < 0) i0 = 0;
        if (j0 < 0) j0 = 0;
        if (i1 > nx) i1 = nx;
        if (j1 > nz) j1 = nz;
        if (i1 < i0 || j1 < j0) continue;
        const double ax = p[0], az = p[2];
        const double e1x = p[3] - ax, e1z = p[5] - az;
        const double e2x = p[6] - ax, e2z = p[8] - az;
        const double det = e1x * e2z - e2x * e1z;
        if (!(std::fabs(det) > 1e-12)) continue;
        const double dy1 = p[4] - p[1], dy2 = p[7] - p[1];
        const double eps = 1e-9;
        for (int64_t si = i0; si <= i1; ++si) {
            const double px = x0 + double(si) * d;
            for (int64_t sj = j0; sj <= j1; ++sj) {
                const double pz = z0 + double(sj) * d;
                const double u = ((px - ax) * e2z - e2x * (pz - az)) / det;
                const double v = (e1x * (pz - az) - (px - ax) * e1z) / det;
                if (!(u >= -eps && v >= -eps && u + v <= 1 + eps)) continue;
                lower_to(out[si * w + sj], p[1] + u * dy1 + v * dy2);
            }
        }
    }
    return 1;
}

// the lowest point of the triangles in every quad: `qmin` (nx x nz) lowered in place. 0: a NaN, handed back.
extern "C" __declspec(dllexport) int edf6_underlay_quad_min(const double* tri, size_t n, double x0, double z0, double d,
                                                           int64_t nx, int64_t nz, double* qmin) {
    if (any_nan(tri, n * 9)) return 0;
    const Grid g{x0, z0, d, nx, nz};
    each_point(tri, n, g, [&](double x, double z, double y) {
        each_quad(g, x, z, [&](int64_t qi, int64_t qj, double, double) { lower_to(qmin[qi * nz + qj], y); });
    });
    return 1;
}

// how far each quad's corners must drop: `lower` (nx x nz) raised in place to the most the field `h` ((nx + 1) x
// (nz + 1), the higher of a quad's two folds) exceeds a point of a triangle minus its quad's clearance `qclear`.
// 0: a NaN in `tri`, handed back (`h` holds +inf where no quad has collision: NaN differences, never raising).
extern "C" __declspec(dllexport) int edf6_underlay_lower(const double* tri, size_t n, double x0, double z0, double d,
                                                        int64_t nx, int64_t nz, const double* h, const double* qclear,
                                                        double* lower) {
    if (any_nan(tri, n * 9)) return 0;
    const Grid g{x0, z0, d, nx, nz};
    const int64_t w = nz + 1;
    each_point(tri, n, g, [&](double x, double z, double y) {
        each_quad(g, x, z, [&](int64_t qi, int64_t qj, double u, double v) {
            const double h00 = h[qi * w + qj], h10 = h[(qi + 1) * w + qj];
            const double h01 = h[qi * w + qj + 1], h11 = h[(qi + 1) * w + qj + 1];
            const double fa = u >= v ? h00 + u * (h10 - h00) + v * (h11 - h10) : h00 + v * (h01 - h00) + u * (h11 - h01);
            const double fb = u + v <= 1 ? h00 + u * (h10 - h00) + v * (h01 - h00)
                                         : h11 + (1 - u) * (h01 - h11) + (1 - v) * (h10 - h11);
            if (std::isnan(fa) || std::isnan(fb)) return;   // np.maximum propagates a NaN: `over > 0` fails
            const double over = (fa >= fb ? fa : fb) - (y - qclear[qi * nz + qj]);
            if (over > 0) {
                double& cur = lower[qi * nz + qj];
                cur = (std::isnan(cur) || cur >= over) ? cur : over;   // numpy's _NPY_MAX(current, value)
            }
        });
    });
    return 1;
}
