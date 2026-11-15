#include "scene.h"

#include <array>
#include <unordered_map>

int load_scene(Grid& grid, const Scene& scene, int offset_x, int offset_y) {
    if (scene.width <= 0 || scene.height <= 0) return 0;

    // Widened before multiplying, not after. `width * height` as int overflows at
    // ~46k square, so a cast on the far side of the multiply lets the very check
    // meant to reject a bad size wrap to a small positive number.
    const size_t expected = static_cast<size_t>(scene.width) * static_cast<size_t>(scene.height);
    if (scene.materials.size() != expected) return 0;
    if (scene.albedo.size() != expected) return 0;

    int placed = 0;
    std::array<std::unordered_map<uint32_t, int>, static_cast<size_t>(ElementType::Count)>
        liquid_colors;

    for (int y = 0; y < scene.height; ++y) {
        for (int x = 0; x < scene.width; ++x) {
            int scene_idx = y * scene.width + x;
            int grid_x = x + offset_x;
            int grid_y = y + offset_y;

            ElementType type = scene.materials[scene_idx];

            // Empty carries no authored colour -- the material map's legend has no
            // entry for it, so its albedo pixel is whatever the art file happens to
            // hold there. Skipping it also means stamping a scene onto a grid that
            // already has something in it does not clear untouched background back
            // to black.
            if (type == ElementType::Empty) continue;

            uint32_t color = scene.albedo[scene_idx];
            grid.paint(grid_x, grid_y, type, color);
            ++placed;

            if (is_liquid(type)) ++liquid_colors[static_cast<size_t>(type)][color];
        }
    }

    // Each liquid the art paints takes its most common colour as the grid's palette
    // colour for it, so water the brush or a reaction adds later matches the pond
    // it lands in instead of the material table's teal (Grid::set_palette_color).
    // The most common rather than an average because authored water is one flat
    // colour, and an average would blend in the odd stray pixel at a shoreline into
    // a shade nothing in the art uses. Liquids only: they flow and pool together,
    // so new and authored cells end up side by side in one body, whereas a solid
    // the brush adds stands on its own and the art paints solids with per-pixel
    // texture that no single colour stands for. A tie goes to the lower colour, so
    // the pick does not depend on the map's iteration order.
    for (size_t t = 0; t < liquid_colors.size(); ++t) {
        uint32_t best = 0;
        int best_count = 0;
        for (const auto& [color, count] : liquid_colors[t]) {
            if (count > best_count || (count == best_count && color < best)) {
                best = color;
                best_count = count;
            }
        }
        if (best_count > 0) grid.set_palette_color(static_cast<ElementType>(t), best);
    }

    // Counted rather than assumed. This is the number that tells a caller the
    // difference between "the scene loaded" and "the scene parsed" -- a palette
    // change that makes every pixel resolve to Empty is otherwise silent.
    //
    // It counts cells the loader asked for, including any that fell outside the
    // grid and were dropped by paint()'s bounds check.
    return placed;
}
