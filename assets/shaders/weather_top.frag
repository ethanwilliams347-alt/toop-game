#version 330 core
// Weather's stop (src/gpu/pipeline.cpp): one texel per column of the cell pack,
// holding the first row from the top that rain cannot fall through -- a solid
// or powder, a liquid's surface (u_stops_rain, from material_look::stops_rain) or
// a loose body's hidden cell (the pack's HIDDEN bit, render/cell_pack.h). u_none
// if the column is open all the way down. Rebuilt every lit frame from the pack
// the light passes read, so it is never a frame behind the world. Columns roofed over
// above the window are set to 0 after this runs (LitFrame::roofed).
uniform usampler2D u_cells;
uniform float u_none;
uniform float u_stops_rain[16];  // by ElementType, 0 or 1

out vec4 o_color;

void main() {
    ivec2 n = textureSize(u_cells, 0);
    int x = int(gl_FragCoord.x);
    float top = u_none;
    for (int y = 0; y < n.y; ++y) {
        uvec4 c = texelFetch(u_cells, ivec2(x, y), 0);
        if ((c.a & 1u) != 0u || u_stops_rain[int(min(c.r, 15u))] > 0.5) {
            top = float(y);
            break;
        }
    }
    o_color = vec4(top, 0.0, 0.0, 1.0);
}
