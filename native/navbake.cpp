// 3D tiled navigation mesh baker backed by Recast (third_party/recastnavigation/Recast).
// Exposed through edf6cmpl.dll for pylib/import_navmesh.py.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>

#include "Recast.h"

namespace {

struct NavBakeParams {
    float cell_size;
    float cell_height;
    float agent_height;
    float agent_radius;
    float agent_max_climb;
    float agent_max_slope;
    float tile_size_m;
    int32_t max_verts_per_poly;
    int32_t region_min_area;
    int32_t region_merge_area;
    float edge_max_len;
    float edge_max_error;
    int32_t max_threads;
};

struct BakedTile {
    int32_t tx = 0;
    int32_t tz = 0;
    float bmin[3] = {0.0f, 0.0f, 0.0f};
    float bmax[3] = {0.0f, 0.0f, 0.0f};
    std::vector<float> verts;          // nverts * 3
    std::vector<uint16_t> poly_nverts; // npolys
    std::vector<uint32_t> poly_verts;  // sum(poly_nverts), CCW from +Y
};

bool bake_single_tile(
    int32_t tx,
    int32_t tz,
    const float tile_bmin[3],
    const float tile_bmax[3],
    const float* verts,
    int32_t nverts,
    const int32_t* tris,
    const std::vector<int32_t>& tile_tri_ids,
    const NavBakeParams& p,
    BakedTile& out)
{
    if (tile_tri_ids.empty()) {
        return false;
    }

    const float cs = p.cell_size;
    const float ch = p.cell_height;
    const int walkable_height = static_cast<int>(std::ceil(p.agent_height / ch));
    const int walkable_climb = static_cast<int>(std::floor(p.agent_max_climb / ch));
    const int walkable_radius = static_cast<int>(std::ceil(p.agent_radius / cs));
    const int border_size = walkable_radius + 3;
    const int tile_cells = std::max(16, static_cast<int>(std::lround(p.tile_size_m / cs)));

    rcConfig cfg{};
    cfg.cs = cs;
    cfg.ch = ch;
    cfg.walkableSlopeAngle = p.agent_max_slope;
    cfg.walkableHeight = std::max(1, walkable_height);
    cfg.walkableClimb = std::max(0, walkable_climb);
    cfg.walkableRadius = std::max(0, walkable_radius);
    cfg.maxEdgeLen = static_cast<int>(p.edge_max_len / cs);
    cfg.maxSimplificationError = p.edge_max_error;
    cfg.minRegionArea = std::max(1, p.region_min_area);
    cfg.mergeRegionArea = std::max(cfg.minRegionArea, p.region_merge_area);
    cfg.maxVertsPerPoly = std::clamp(static_cast<int>(p.max_verts_per_poly), 3, 6);
    cfg.tileSize = tile_cells;
    cfg.borderSize = border_size;
    cfg.width = cfg.tileSize + cfg.borderSize * 2;
    cfg.height = cfg.tileSize + cfg.borderSize * 2;
    cfg.detailSampleDist = 0.0f;
    cfg.detailSampleMaxError = 0.0f;

    // Expand XZ bounds by borderSize * cs; keep Y aligned to the global ch grid.
    cfg.bmin[0] = tile_bmin[0] - cfg.borderSize * cs;
    cfg.bmin[1] = tile_bmin[1];
    cfg.bmin[2] = tile_bmin[2] - cfg.borderSize * cs;
    cfg.bmax[0] = tile_bmax[0] + cfg.borderSize * cs;
    cfg.bmax[1] = tile_bmax[1];
    cfg.bmax[2] = tile_bmax[2] + cfg.borderSize * cs;

    rcContext ctx(false);

    struct HfDel { void operator()(rcHeightfield* q) const { rcFreeHeightField(q); } };
    struct ChfDel { void operator()(rcCompactHeightfield* q) const { rcFreeCompactHeightfield(q); } };
    struct CsDel { void operator()(rcContourSet* q) const { rcFreeContourSet(q); } };
    struct PmDel { void operator()(rcPolyMesh* q) const { rcFreePolyMesh(q); } };

    std::unique_ptr<rcHeightfield, HfDel> solid(rcAllocHeightfield());
    if (!solid || !rcCreateHeightfield(&ctx, *solid, cfg.width, cfg.height, cfg.bmin, cfg.bmax, cfg.cs, cfg.ch)) {
        return false;
    }

    // Gather triangles for this tile into a contiguous local index array.
    const int32_t local_ntris = static_cast<int32_t>(tile_tri_ids.size());
    std::vector<int> local_tris(static_cast<size_t>(local_ntris) * 3);
    for (int32_t i = 0; i < local_ntris; ++i) {
        const int32_t tid = tile_tri_ids[static_cast<size_t>(i)];
        local_tris[static_cast<size_t>(i) * 3 + 0] = tris[static_cast<size_t>(tid) * 3 + 0];
        local_tris[static_cast<size_t>(i) * 3 + 1] = tris[static_cast<size_t>(tid) * 3 + 1];
        local_tris[static_cast<size_t>(i) * 3 + 2] = tris[static_cast<size_t>(tid) * 3 + 2];
    }

    std::vector<unsigned char> areas(static_cast<size_t>(local_ntris), 0);
    rcMarkWalkableTriangles(&ctx, cfg.walkableSlopeAngle, verts, nverts, local_tris.data(), local_ntris, areas.data());
    if (!rcRasterizeTriangles(&ctx, verts, nverts, local_tris.data(), areas.data(), local_ntris, *solid, cfg.walkableClimb)) {
        return false;
    }

    rcFilterLowHangingWalkableObstacles(&ctx, cfg.walkableClimb, *solid);
    rcFilterLedgeSpans(&ctx, cfg.walkableHeight, cfg.walkableClimb, *solid);
    rcFilterWalkableLowHeightSpans(&ctx, cfg.walkableHeight, *solid);

    std::unique_ptr<rcCompactHeightfield, ChfDel> chf(rcAllocCompactHeightfield());
    if (!chf || !rcBuildCompactHeightfield(&ctx, cfg.walkableHeight, cfg.walkableClimb, *solid, *chf)) {
        return false;
    }
    solid.reset();

    if (!rcErodeWalkableArea(&ctx, cfg.walkableRadius, *chf)) {
        return false;
    }
    if (!rcBuildDistanceField(&ctx, *chf)) {
        return false;
    }
    if (!rcBuildRegions(&ctx, *chf, cfg.borderSize, cfg.minRegionArea, cfg.mergeRegionArea)) {
        return false;
    }

    std::unique_ptr<rcContourSet, CsDel> cset(rcAllocContourSet());
    if (!cset || !rcBuildContours(&ctx, *chf, cfg.maxSimplificationError, cfg.maxEdgeLen, *cset)) {
        return false;
    }

    std::unique_ptr<rcPolyMesh, PmDel> pmesh(rcAllocPolyMesh());
    if (!pmesh || !rcBuildPolyMesh(&ctx, *cset, cfg.maxVertsPerPoly, *pmesh)) {
        return false;
    }

    if (pmesh->npolys <= 0 || pmesh->nverts <= 0) {
        return false;
    }

    out.tx = tx;
    out.tz = tz;
    for (int k = 0; k < 3; ++k) {
        out.bmin[k] = tile_bmin[k];
        out.bmax[k] = tile_bmax[k];
    }

    out.verts.resize(static_cast<size_t>(pmesh->nverts) * 3);
    for (int i = 0; i < pmesh->nverts; ++i) {
        const unsigned short* v = &pmesh->verts[i * 3];
        out.verts[static_cast<size_t>(i) * 3 + 0] = pmesh->bmin[0] + v[0] * pmesh->cs;
        out.verts[static_cast<size_t>(i) * 3 + 1] = pmesh->bmin[1] + v[1] * pmesh->ch;
        out.verts[static_cast<size_t>(i) * 3 + 2] = pmesh->bmin[2] + v[2] * pmesh->cs;
    }

    const int nvp = pmesh->nvp;
    out.poly_nverts.reserve(static_cast<size_t>(pmesh->npolys));
    out.poly_verts.reserve(static_cast<size_t>(pmesh->npolys) * static_cast<size_t>(nvp));

    std::vector<uint32_t> loop;
    loop.reserve(static_cast<size_t>(nvp));

    for (int i = 0; i < pmesh->npolys; ++i) {
        const unsigned short* poly = &pmesh->polys[i * nvp * 2];
        loop.clear();
        for (int j = 0; j < nvp; ++j) {
            if (poly[j] == RC_MESH_NULL_IDX) {
                break;
            }
            loop.push_back(static_cast<uint32_t>(poly[j]));
        }
        if (loop.size() < 3) {
            continue;
        }

        // Havok hkaiNavMesh requires faces to be wound CCW when viewed from +Y:
        // sum of (v1 - v0) x (v2 - v0) . +Y > 0.
        double ny = 0.0;
        const size_t nv = loop.size();
        const float* p0 = &out.verts[static_cast<size_t>(loop[0]) * 3];
        for (size_t j = 1; j + 1 < nv; ++j) {
            const float* p1 = &out.verts[static_cast<size_t>(loop[j]) * 3];
            const float* p2 = &out.verts[static_cast<size_t>(loop[j + 1]) * 3];
            const double ax = static_cast<double>(p1[0]) - static_cast<double>(p0[0]);
            const double az = static_cast<double>(p1[2]) - static_cast<double>(p0[2]);
            const double bx = static_cast<double>(p2[0]) - static_cast<double>(p0[0]);
            const double bz = static_cast<double>(p2[2]) - static_cast<double>(p0[2]);
            ny += az * bx - ax * bz;
        }
        if (std::abs(ny) < 1e-8) {
            continue;
        }
        if (ny < 0.0) {
            std::reverse(loop.begin(), loop.end());
        }

        out.poly_nverts.push_back(static_cast<uint16_t>(loop.size()));
        for (uint32_t vi : loop) {
            out.poly_verts.push_back(vi);
        }
    }

    return !out.poly_nverts.empty();
}

template <typename T>
void append_pod(std::vector<uint8_t>& buf, const T& val)
{
    const auto* bytes = reinterpret_cast<const uint8_t*>(&val);
    buf.insert(buf.end(), bytes, bytes + sizeof(T));
}

template <typename T>
void append_vec(std::vector<uint8_t>& buf, const std::vector<T>& vec)
{
    if (vec.empty()) {
        return;
    }
    const auto* bytes = reinterpret_cast<const uint8_t*>(vec.data());
    buf.insert(buf.end(), bytes, bytes + vec.size() * sizeof(T));
}

} // namespace

extern "C" {

__declspec(dllexport) uint8_t* edf6_navbake_tiles(
    const float* verts,
    int32_t nverts,
    const int32_t* tris,
    int32_t ntris,
    const NavBakeParams* params,
    size_t* out_size)
{
    if (!verts || !tris || !params || !out_size || nverts < 3 || ntris < 1) {
        if (out_size) {
            *out_size = 0;
        }
        return nullptr;
    }
    if (params->cell_size <= 0.0f || params->cell_height <= 0.0f || params->tile_size_m <= 0.0f) {
        *out_size = 0;
        return nullptr;
    }

    float gbmin[3] = {verts[0], verts[1], verts[2]};
    float gbmax[3] = {verts[0], verts[1], verts[2]};
    for (int32_t i = 1; i < nverts; ++i) {
        for (int k = 0; k < 3; ++k) {
            const float v = verts[static_cast<size_t>(i) * 3 + k];
            if (v < gbmin[k]) gbmin[k] = v;
            if (v > gbmax[k]) gbmax[k] = v;
        }
    }

    const float cs = params->cell_size;
    const float ch = params->cell_height;
    const int tile_cells = std::max(16, static_cast<int>(std::lround(params->tile_size_m / cs)));
    const float tile_w = tile_cells * cs;
    const int walkable_radius = static_cast<int>(std::ceil(params->agent_radius / cs));
    const float border_m = static_cast<float>(walkable_radius + 3) * cs;

    // Snap global Y bounds cleanly with a little headroom above highest surface.
    const float y_min_global = std::floor(gbmin[1] / ch) * ch - ch;
    const float y_max_global = std::ceil((gbmax[1] + params->agent_height + ch * 2.0f) / ch) * ch;

    const int32_t nx = std::max(1, static_cast<int32_t>(std::ceil((gbmax[0] - gbmin[0]) / tile_w)));
    const int32_t nz = std::max(1, static_cast<int32_t>(std::ceil((gbmax[2] - gbmin[2]) / tile_w)));
    const size_t total_tiles = static_cast<size_t>(nx) * static_cast<size_t>(nz);

    // Bin triangles into overlapping tiles (expanded by border_m) and track per-tile Y range.
    std::vector<std::vector<int32_t>> tile_tris(total_tiles);
    std::vector<float> tile_ymin(total_tiles, y_max_global);
    std::vector<float> tile_ymax(total_tiles, y_min_global);

    for (int32_t t = 0; t < ntris; ++t) {
        const int32_t i0 = tris[static_cast<size_t>(t) * 3 + 0];
        const int32_t i1 = tris[static_cast<size_t>(t) * 3 + 1];
        const int32_t i2 = tris[static_cast<size_t>(t) * 3 + 2];
        if (i0 < 0 || i1 < 0 || i2 < 0 || i0 >= nverts || i1 >= nverts || i2 >= nverts) {
            continue;
        }
        const float* v0 = &verts[static_cast<size_t>(i0) * 3];
        const float* v1 = &verts[static_cast<size_t>(i1) * 3];
        const float* v2 = &verts[static_cast<size_t>(i2) * 3];

        const float minx = std::min({v0[0], v1[0], v2[0]}) - border_m;
        const float maxx = std::max({v0[0], v1[0], v2[0]}) + border_m;
        const float miny = std::min({v0[1], v1[1], v2[1]});
        const float maxy = std::max({v0[1], v1[1], v2[1]});
        const float minz = std::min({v0[2], v1[2], v2[2]}) - border_m;
        const float maxz = std::max({v0[2], v1[2], v2[2]}) + border_m;

        const int32_t tx0 = std::clamp(static_cast<int32_t>(std::floor((minx - gbmin[0]) / tile_w)), 0, nx - 1);
        const int32_t tx1 = std::clamp(static_cast<int32_t>(std::floor((maxx - gbmin[0]) / tile_w)), 0, nx - 1);
        const int32_t tz0 = std::clamp(static_cast<int32_t>(std::floor((minz - gbmin[2]) / tile_w)), 0, nz - 1);
        const int32_t tz1 = std::clamp(static_cast<int32_t>(std::floor((maxz - gbmin[2]) / tile_w)), 0, nz - 1);

        for (int32_t tz = tz0; tz <= tz1; ++tz) {
            for (int32_t tx = tx0; tx <= tx1; ++tx) {
                const size_t idx = static_cast<size_t>(tz) * static_cast<size_t>(nx) + static_cast<size_t>(tx);
                tile_tris[idx].push_back(t);
                if (miny < tile_ymin[idx]) tile_ymin[idx] = miny;
                if (maxy > tile_ymax[idx]) tile_ymax[idx] = maxy;
            }
        }
    }

    std::vector<BakedTile> baked(total_tiles);
    std::vector<uint8_t> ok(total_tiles, 0);

    auto worker = [&](size_t start_idx, size_t step) {
        for (size_t idx = start_idx; idx < total_tiles; idx += step) {
            if (tile_tris[idx].empty()) {
                continue;
            }
            const int32_t tz = static_cast<int32_t>(idx / static_cast<size_t>(nx));
            const int32_t tx = static_cast<int32_t>(idx % static_cast<size_t>(nx));
            // Align tile Y min to exact integer multiples of ch relative to y_min_global so
            // adjacent tiles always land on the exact same vertical voxel grid.
            const float ty0 = y_min_global + std::floor((tile_ymin[idx] - y_min_global) / ch) * ch - ch;
            const float ty1 = std::ceil((tile_ymax[idx] + params->agent_height + ch * 2.0f) / ch) * ch;
            const float tbmin[3] = {gbmin[0] + tx * tile_w, ty0, gbmin[2] + tz * tile_w};
            const float tbmax[3] = {gbmin[0] + (tx + 1) * tile_w, ty1, gbmin[2] + (tz + 1) * tile_w};
            if (bake_single_tile(tx, tz, tbmin, tbmax, verts, nverts, tris, tile_tris[idx], *params, baked[idx])) {
                ok[idx] = 1;
            }
        }
    };

    unsigned int nthreads = params->max_threads > 0
        ? static_cast<unsigned int>(params->max_threads)
        : std::max(1u, std::thread::hardware_concurrency());
    if (nthreads > total_tiles) {
        nthreads = static_cast<unsigned int>(total_tiles);
    }

    if (nthreads <= 1) {
        worker(0, 1);
    } else {
        std::vector<std::thread> threads;
        threads.reserve(nthreads);
        for (unsigned int t = 0; t < nthreads; ++t) {
            threads.emplace_back(worker, t, nthreads);
        }
        for (auto& th : threads) {
            th.join();
        }
    }

    uint32_t valid_count = 0;
    for (uint8_t flag : ok) {
        if (flag) ++valid_count;
    }

    std::vector<uint8_t> out;
    out.reserve(64 + static_cast<size_t>(valid_count) * 4096);
    const uint32_t magic = 0x4B42564Eu; // 'NVBK'
    append_pod(out, magic);
    append_pod(out, valid_count);
    append_pod(out, gbmin[0]);
    append_pod(out, gbmin[1]);
    append_pod(out, gbmin[2]);
    append_pod(out, gbmax[0]);
    append_pod(out, gbmax[1]);
    append_pod(out, gbmax[2]);

    for (size_t idx = 0; idx < total_tiles; ++idx) {
        if (!ok[idx]) continue;
        const BakedTile& tile = baked[idx];
        append_pod(out, tile.tx);
        append_pod(out, tile.tz);
        append_pod(out, tile.bmin[0]);
        append_pod(out, tile.bmin[1]);
        append_pod(out, tile.bmin[2]);
        append_pod(out, tile.bmax[0]);
        append_pod(out, tile.bmax[1]);
        append_pod(out, tile.bmax[2]);
        const uint32_t nv = static_cast<uint32_t>(tile.verts.size() / 3);
        const uint32_t np = static_cast<uint32_t>(tile.poly_nverts.size());
        const uint32_t total_pv = static_cast<uint32_t>(tile.poly_verts.size());
        append_pod(out, nv);
        append_pod(out, np);
        append_pod(out, total_pv);
        append_vec(out, tile.verts);
        append_vec(out, tile.poly_nverts);
        append_vec(out, tile.poly_verts);
    }

    auto* raw = static_cast<uint8_t*>(std::malloc(out.size()));
    if (!raw) {
        *out_size = 0;
        return nullptr;
    }
    std::memcpy(raw, out.data(), out.size());
    *out_size = out.size();
    return raw;
}

__declspec(dllexport) void edf6_navbake_free(void* ptr)
{
    std::free(ptr);
}

} // extern "C"
