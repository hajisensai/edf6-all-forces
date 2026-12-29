R"hlsl(
// Soot and hairline cracks where a blast met a wall: how much darker the scene's surface is `d` metres from the blast's middle.
// Shared by gpufx_gpu.cpp (ShapeSoot) and tools/voxel_surface_shot.cpp.
// d: to the surface, the world's axes. n: the surface's own normal, up: the wall's (0: no cracks). pixel: m a pixel covers there.
// A blast's middle is some way off the ground or the wall it blackens: what counts is how far along the surface, of as far as the ball
// round it reaches there. By the way through the air the ground a metre under it had half its soot, and that only right below.
float SootHash(uint seed, uint n) {
    uint id = (seed * 0x9E3779B1u) ^ (n * 0x85EBCA77u);
    id ^= id >> 16; id *= 0x7FEB352Du; id ^= id >> 15; id *= 0x846CA68Bu; id ^= id >> 16;
    return (float)(id >> 8) * (1.0 / 16777216.0);
}
float SootDark(float3 d, float3 n, float3 up, float radius, float dark, uint seed, float pixel) {
    float off2 = dot(d, d);
    if (off2 >= radius * radius) return 0.0;
    float above = abs(dot(d, n));
    float along = sqrt(max(off2 - above * above, 0.0) / max(radius * radius - above * above, 1e-6));
    float3 g = d / radius * 3.0 + 64.0, c = floor(g), f = g - c;
    f = f * f * (3.0 - 2.0 * f);
    float noise = 0.0;
    [unroll] for (uint k = 0; k < 8; ++k) {
        float3 o = float3(k & 1u, (k >> 1) & 1u, k >> 2), w = lerp(1.0 - f, f, o);
        uint3 at = (uint3)(c + o);
        noise += w.x * w.y * w.z * SootHash(seed, at.x + at.y * 131u + at.z * 17161u);
    }
    float soot = dark * (1.0 - smoothstep(0.35, 1.0, along * (1.0 + 0.35 * noise))) * (1.0 - smoothstep(0.6, 1.0, above / radius));    // nothing of it has an edge
    float high = dot(d, up);
    [branch] if (dot(up, up) > 0.5 && abs(high) < 0.6 && abs(dot(n, up)) > 0.85) {
        float3 u = normalize(cross(abs(up.y) < 0.9 ? float3(0, 1, 0) : float3(1, 0, 0), up)), v = cross(up, u);
        float2 p = float2(dot(d, u), dot(d, v));
        float way = length(p), turn = (atan2(p.y, p.x) / 6.2831853 + 0.5) * 11.0;
        uint ray = min((uint)turn, 10u);
        // Straight lengths of half a metre, each turned a little.
        float knot = way * 2.0; uint k0 = (uint)knot;
        float aside = lerp(SootHash(seed, 97u + ray * 64u + k0), SootHash(seed, 98u + ray * 64u + k0), frac(knot)) - 0.5;
        float middle = 0.5 + (SootHash(seed, 31u + ray) - 0.5) * 0.5;
        float off = abs((frac(turn) - middle) * way * 0.5711987 - aside * 0.30);     // m: 2 pi / 11
        float left = saturate(1.0 - way / (radius * (0.5 + 0.45 * SootHash(seed, 53u + ray))));
        float half_ = 0.013 * left, wide = max(half_, pixel * 0.7);
        float crack = (1.0 - smoothstep(wide * 0.5, wide * 1.5, off)) * (half_ / wide) * saturate(left * 3.0) * saturate(1.0 - abs(high) / 0.6 + 0.5);
        soot = 1.0 - (1.0 - soot) * (1.0 - 0.6 * crack);
    }
    return soot;
}
)hlsl"
