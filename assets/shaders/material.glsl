// How a solid material looks under the multiply model: tint, tile, rim and the
// glow of its own heat, by ElementType. Included by cells.frag (a cell) and body.frag (the same cell in a
// piece that has broken loose), so a beam cannot be one thing standing and
// another falling. The caller finds the tile value and the open neighbours, which
// is where the two differ; every number after that is worked out here.
// build_program (src/gpu/program.cpp) does the including: one level, no #version.
uniform vec3 u_tint[16];
uniform float u_strength[16];
uniform float u_rim[16];
uniform float u_tile_mean[16];  // < 0: no tile for this type
uniform sampler2D u_tiles;      // 64x64 per type, side by side, grey
uniform vec3 u_glow[16];        // linear colour at full heat (material_look::Heat)
uniform vec3 u_glow_curve[16];  // x dark up to here, y 1 / degrees to full, z skin
uniform vec2 u_sun_dir;         // the way the sun's light travels, +y down

const int TILE = 64;

// The type's tile at a cell; wraps every 64 cells.
float tile(uint t, ivec2 w) {
    ivec2 q = ivec2(w.x & (TILE - 1), w.y & (TILE - 1));
    return texelFetch(u_tiles, ivec2(int(t) * TILE + q.x, q.y), 0).r;
}

// A tile moves luminance only, about its own mean.
float tile_gain(int ti, float value) {
    return 1.0 + u_strength[ti] * (value - u_tile_mean[ti]);
}

// The terrain albedos still bake a rim into every cell open straight above
// (tools/pixel_art.py apply_rim_light), so a full rim there draws it twice:
// a hot doubled line along every lip. Until those albedos are regenerated
// without it (the plan's follow-up commit), such a cell takes 0.4 of the
// rim; side and underside edges, which nothing bakes, take all of it. A
// player-built wall has no baked rim and is a little under-lit on top as a
// result -- the smaller wrong.
const float BAKED_RIM = 0.4;

// The exposed-edge factor of a solid cell: 0 inside, up to 1 on an edge facing
// the sun. `n` is the sum of the directions, in the world, of its `open` open
// neighbours: a fake outward normal. An edge facing away from the sun keeps a
// flat third so a silhouette still reads.
float rim_factor(vec2 n, int open, float baked) {
    if (open == 0) return 0.0;
    float facing = length(n) > 0.0 ? dot(normalize(n), -u_sun_dir) : 0.0;
    float r = 0.3 + 0.7 * max(facing, 0.0);
    return r * baked;
}

float rim_gain(int ti, float factor) { return 1.0 + u_rim[ti] * 0.5 * factor; }

// 1 in a crack of the type's tile, 0 on its face. A crack is drawn at the tile's
// darkest grey, well clear of every other (assets/materials/README.md, Charred).
// A mood that gives the type no tile has no cracks to draw, so the whole of it is
// taken as half of one: dimmer than a crack, but still alight.
float crack_of(int ti, float value) {
    return u_tile_mean[ti] < 0.0 ? 0.5 : (value < 0.35 ? 1.0 : 0.0);
}

// The light a solid gives off at `degrees`, linear, for the emissive attachment.
// Never in its colour: that is multiplied by the light on it, and an ember is as
// bright at midnight as at noon.
vec3 heat_glow(int ti, uint degrees, float crack) {
    vec3 curve = u_glow_curve[ti];
    float h = clamp((float(degrees) - curve.x) * curve.y, 0.0, 1.0);
    h = h * h * (3.0 - 2.0 * h);
    return u_glow[ti] * h * mix(curve.z, 1.0, crack);
}

vec3 to_linear(vec3 c) {
    return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c));
}
