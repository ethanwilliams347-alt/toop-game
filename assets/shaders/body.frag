#version 330 core
// A piece of the world that has broken loose (GlCanvas::blit_body), drawn with
// sprite.vert over the quad a plain turned blit would use. Only inside a lit
// frame with a multiply mood; everywhere else a body is that plain blit.
//
// It is the same material it was as cells, so the look is the cells' own, from
// material.glsl. Only where the tile and the open neighbours come from differs:
//   - the tile is stuck to the piece. A texel reads the tile where it was in the
//     world when the piece broke off, so the first frame loose is the last one
//     standing, and the grain turns with the beam;
//   - the rim's normal is found in the piece's own frame and turned by the angle
//     it is drawn at, so the lit edge is the one facing the sun now.
// Settled, the piece is cells again, with the world's tile under it and the
// world's idea of its edges. u_settle (0 loose .. 1 at rest, the ease
// present::paint_bodies draws it onto its cells with) fades into both, the tile
// taken at the world cell under each pixel: exactly what cells.frag draws there
// on the next frame.
#include "material.glsl"
in vec2 v_uv;
in vec4 v_color;
in vec2 v_pos;

uniform sampler2D u_tex;    // the piece's colours (present::paint_bodies)
// The same texels, RGBA8UI (present.h, "the body pack"): R type, G which of the
// eight neighbours are open, in the piece's frame, B the same in the world's
// frame at the pose it will rest in (only while settling), A temperature.
uniform usampler2D u_pack;
uniform float u_emissive[16];  // by ElementType
uniform ivec2 u_src;        // the piece's rectangle in the atlas, first texel
uniform ivec2 u_src_last;   // and last
uniform ivec2 u_home;       // world cell of u_src when the piece broke off
uniform vec2 u_turn;        // cos, sin of the angle it is drawn at, clockwise
uniform float u_settle;
// Where blit_cells put the world: xy its top-left in screen pixels, zw pixels
// per cell; and the world cell there.
uniform vec4 u_grid;
uniform ivec2 u_origin;

layout(location = 0) out vec4 o_color;
layout(location = 1) out vec4 o_emissive;
layout(location = 2) out vec4 o_receive;

// Bit of neighbour (dx, dy): row by row from the top left, the middle skipped.
bool open_at(uint mask, ivec2 d) {
    int i = (d.y + 1) * 3 + d.x + 1;
    return ((mask >> uint(i > 4 ? i - 1 : i)) & 1u) != 0u;
}

float rim_of(uint mask, vec2 turn, float baked) {
    vec2 n = vec2(0.0);
    int open = 0;
    for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx) {
            if (dx == 0 && dy == 0) continue;
            if (open_at(mask, ivec2(dx, dy))) {
                n += vec2(float(dx), float(dy));
                ++open;
            }
        }
    n = vec2(n.x * turn.x - n.y * turn.y, n.x * turn.y + n.y * turn.x);
    return rim_factor(n, open, baked);
}

void main() {
    // Held to the rectangle: the atlas has no gutter, and at a turned edge the
    // interpolated coordinate can land a hair into the next piece.
    ivec2 p = clamp(ivec2(floor(v_uv * vec2(textureSize(u_tex, 0)))), u_src, u_src_last);
    vec4 colour = texelFetch(u_tex, p, 0) * v_color;
    uvec4 c = texelFetch(u_pack, p, 0);
    int ti = int(min(c.r, 15u));
    vec3 rgb = colour.rgb * u_tint[ti];
    float crack = crack_of(ti, 0.0);
    if (u_tile_mean[ti] >= 0.0) {
        float t = tile(c.r, u_home + p - u_src);
        crack = crack_of(ti, t);
        if (u_settle > 0.0) {
            ivec2 world = u_origin + ivec2(floor((v_pos - u_grid.xy) / u_grid.zw));
            float rest = tile(c.r, world);
            // Each tile's cracks, then the fade: the cracks of the faded tile
            // would go out and come back all at once as it crossed the threshold.
            crack = mix(crack, crack_of(ti, rest), u_settle);
            t = mix(t, rest, u_settle);
        }
        rgb *= tile_gain(ti, t);
    }
    if (u_rim[ti] > 0.0) {
        // The baked lip is in the piece's colours, so it is on the edge that was
        // the top when it broke off, whichever way that edge faces now.
        float r = rim_of(c.g, u_turn, open_at(c.g, ivec2(0, -1)) ? BAKED_RIM : 1.0);
        if (u_settle > 0.0)
            r = mix(r, rim_of(c.b, vec2(1.0, 0.0), open_at(c.b, ivec2(0, -1)) ? BAKED_RIM : 1.0),
                    u_settle);
        rgb *= rim_gain(ti, r);
    }
    o_color = vec4(clamp(rgb, 0.0, 1.0), colour.a);
    o_emissive =
        vec4(to_linear(colour.rgb) * u_emissive[ti] + heat_glow(ti, c.a, crack), colour.a);
    o_receive = vec4(1.0, 0.0, 0.0, colour.a);
}
