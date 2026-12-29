// Fast hknpCompressedMeshShape triangle unpacker for pylib/hkcms.py (loaded via pylib/edf6native.py).
// Exact float64 port of hkcms.Cms.triangles(): bit-unpacks packed (11/11/10) and shared (21/21/22) vertices
// across all sections in one pass without per-shape Python/NumPy dispatch overhead.
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace {

constexpr double kQ21 = double((1u << 21) - 1u);
constexpr double kQ22 = double((1u << 22) - 1u);

inline void decode_vertex(
    uint8_t idx,
    uint8_t npk,
    uint32_t fp,
    uint32_t fs,
    const double parms[6],
    const double lo[3],
    const double span[3],
    const uint16_t* svi, size_t n_svi,
    const uint32_t* pv, size_t n_pv,
    const uint64_t* sv, size_t n_sv,
    double out[3],
    bool& ok) {
    if (idx < npk) {
        const size_t k = size_t(fp) + size_t(idx);
        if (k >= n_pv) {
            ok = false;
            return;
        }
        const uint32_t w = pv[k];
        out[0] = parms[0] + double(w & 0x7FFu) * parms[3];
        out[1] = parms[1] + double((w >> 11) & 0x7FFu) * parms[4];
        out[2] = parms[2] + double(w >> 22) * parms[5];
    } else {
        const size_t si = size_t(fs) + size_t(idx - npk);
        if (si >= n_svi) {
            ok = false;
            return;
        }
        const size_t svk = size_t(svi[si]);
        if (svk >= n_sv) {
            ok = false;
            return;
        }
        const uint64_t w = sv[svk];
        out[0] = lo[0] + double(w & 0x1FFFFFu) * span[0] / kQ21;
        out[1] = lo[1] + double((w >> 21) & 0x1FFFFFu) * span[1] / kQ21;
        out[2] = lo[2] + double(w >> 42) * span[2] / kQ22;
    }
}

}  // namespace

// Unpacks every live primitive across `sec_count` sections into `out` (9 doubles per triangle).
// Returns the number of triangles written, -1 on index out of bounds, -2 if `max_tris` is insufficient.
extern "C" __declspec(dllexport) int64_t edf6_hkcms_triangles(
    const double* domain_lo,
    const double* domain_hi,
    const uint8_t* sec_buf,
    size_t sec_count,
    size_t sec_stride,
    int off_parms,
    int off_fp,
    int off_fs,
    int off_fpr,
    int off_npk,
    int off_npr,
    const uint8_t* prims,
    size_t n_prims,
    const uint16_t* svi,
    size_t n_svi,
    const uint32_t* pv,
    size_t n_pv,
    const uint64_t* sv,
    size_t n_sv,
    double* out,
    size_t max_tris) {
    if (sec_count == 0) return 0;
    const double lo[3] = {domain_lo[0], domain_lo[1], domain_lo[2]};
    const double span[3] = {
        domain_hi[0] - domain_lo[0],
        domain_hi[1] - domain_lo[1],
        domain_hi[2] - domain_lo[2],
    };
    size_t ntris = 0;
    bool ok = true;
    for (size_t s = 0; s < sec_count; ++s) {
        const uint8_t* sec = sec_buf + s * sec_stride;
        float pf[6];
        std::memcpy(pf, sec + off_parms, sizeof(pf));
        const double parms[6] = {
            double(pf[0]), double(pf[1]), double(pf[2]),
            double(pf[3]), double(pf[4]), double(pf[5]),
        };
        uint32_t fp = 0, fs = 0, fpr = 0;
        std::memcpy(&fp, sec + off_fp, sizeof(uint32_t));
        std::memcpy(&fs, sec + off_fs, sizeof(uint32_t));
        std::memcpy(&fpr, sec + off_fpr, sizeof(uint32_t));
        fs &= 0xFFFFFFu;
        const uint8_t npk = sec[off_npk];
        const uint8_t npr = sec[off_npr];
        for (uint32_t p = 0; p < uint32_t(npr); ++p) {
            const size_t pi = size_t(fpr) + size_t(p);
            if (pi >= n_prims) return -1;
            const uint8_t* pr = prims + pi * 4;
            if (pr[0] == 0xDE && pr[1] == 0xAD && pr[2] == 0xDE && pr[3] == 0xAD) continue;
            const bool is_quad = pr[2] != pr[3];
            const size_t add = is_quad ? 2u : 1u;
            if (ntris + add > max_tris) return -2;
            double v[4][3];
            decode_vertex(pr[0], npk, fp, fs, parms, lo, span, svi, n_svi, pv, n_pv, sv, n_sv, v[0], ok);
            decode_vertex(pr[1], npk, fp, fs, parms, lo, span, svi, n_svi, pv, n_pv, sv, n_sv, v[1], ok);
            decode_vertex(pr[2], npk, fp, fs, parms, lo, span, svi, n_svi, pv, n_pv, sv, n_sv, v[2], ok);
            if (!ok) return -1;
            double* dst = out + ntris * 9;
            dst[0] = v[0][0]; dst[1] = v[0][1]; dst[2] = v[0][2];
            dst[3] = v[1][0]; dst[4] = v[1][1]; dst[5] = v[1][2];
            dst[6] = v[2][0]; dst[7] = v[2][1]; dst[8] = v[2][2];
            ++ntris;
            if (is_quad) {
                decode_vertex(pr[3], npk, fp, fs, parms, lo, span, svi, n_svi, pv, n_pv, sv, n_sv, v[3], ok);
                if (!ok) return -1;
                double* dst2 = out + ntris * 9;
                dst2[0] = v[0][0]; dst2[1] = v[0][1]; dst2[2] = v[0][2];
                dst2[3] = v[2][0]; dst2[4] = v[2][1]; dst2[5] = v[2][2];
                dst2[6] = v[3][0]; dst2[7] = v[3][1]; dst2[8] = v[3][2];
                ++ntris;
            }
        }
    }
    return int64_t(ntris);
}
