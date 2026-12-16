#pragma once
#include <SDL.h>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include "gpu/pipeline.h"
#include "render/canvas.h"
#include "render/lit_frame.h"

// The OpenGL 3.3 core backend of gfx::Canvas.
//
// Its plain draws are a parity backend: it draws what gfx::SdlCanvas draws, with
// the same blend equations and the same rect snapping, so a frame with no lit
// passes looks the same under renderer=gl. The shader passes (cells, light,
// fog, bloom, post -- begin_lit_frame / resolve_lit below, gpu/pass_graph.h)
// each move pixels on purpose, and they need a GL frame already known to equal
// the SDL one to be measured against. gl_frame_test holds the two within a few
// levels of each other.
//
// How it draws: every fill and blit is a quad appended to one vertex batch,
// flushed when the texture or blend mode changes, before an upload, and at
// present. A fill is a quad over a 1x1 white texture, so one shader
// (assets/shaders/sprite.*) does both. The frame goes into an offscreen
// framebuffer the window's size, and present() blits that to the window and
// swaps. Drawing offscreen is what lets read_pixels work on a hidden window --
// the default framebuffer of one that is not shown has no pixels to read on some
// drivers -- and it is the target later passes will read from.
//
// Rect snapping copies SDL's software renderer, which golden_frame_test runs:
// every destination rect is truncated toward zero field by field (x, y, w and h
// separately, as SDL_render_sw.c does), and a fill is at least one pixel each
// way. A GPU left to itself rasterises a float rect by pixel centres instead,
// which disagrees by a pixel along about half of all edges.
//
// One context, one window: it is created on a window that has SDL_WINDOW_OPENGL,
// owns its context, and must outlive every texture it made.
namespace gpu {

class GlCanvas final : public gfx::Canvas {
public:
    // Call before SDL_CreateWindow for any window this will be made on. On Windows
    // the pixel format is chosen when the window is made, so asking for a 3.3 core
    // context afterwards is too late for some of it.
    static void set_window_attributes();

    // Makes a context on `window` (which needs SDL_WINDOW_OPENGL), loads the GL
    // entry points, compiles the shaders from `shader_dir`, and builds the
    // offscreen target. Null, with the reason in `why`, if any of it fails -- the
    // caller falls back to the SDL renderer. `vsync` asks for a swap interval of 1.
    static std::unique_ptr<GlCanvas> create(SDL_Window* window, const char* shader_dir, bool vsync,
                                            std::string& why);

    ~GlCanvas() override;

    void set_draw_color(uint8_t r, uint8_t g, uint8_t b, uint8_t a) override;
    void set_blend(gfx::Blend mode) override;
    void clear() override;
    void fill_rect(const gfx::Rect& r) override;
    void fill_rect(const gfx::FRect& r) override;
    void blit(const gfx::Texture& tex, const gfx::Rect* src, const gfx::FRect& dst) override;
    void blit_ex(const gfx::Texture& tex, const gfx::Rect* src, const gfx::FRect& dst,
                 double angle_deg, const gfx::FPoint* pivot, gfx::Flip flip) override;
    void present() override;

    // --- the cells (R1) ---
    //
    // What cells.frag draws (its u_mode). Legacy is the default and the only one a
    // player sees: the colour texture, exactly as a plain blit would draw it --
    // gl_frame_test holds it to that. The others are debug views; see cells.frag.
    enum class CellView : int { Legacy = 0, Material = 1, Raw = 2 };
    void set_cell_view(CellView v) { cell_view_ = v; }
    CellView cell_view() const { return cell_view_; }

    // Draws the cell texture through cells.frag, with the last upload_cell_pack
    // bound beside it. Same rect snapping and blend as blit (the Raw view draws
    // unblended, so its bytes arrive as they are).
    void blit_cells(const gfx::Texture& colour, const gfx::FRect& dst) override;

    // Uploads the material pack (cell_pack::CellPack::texels(), w x h, row-major,
    // the window the colour texture's top-left w x h covers) into the RGBA8UI
    // texture cells.frag reads. Takes the bare buffer so slop_gpu does not depend
    // on slop_render. Reallocates only when the size changes; w or h <= 0 leaves a
    // 1x1 pad texel, which the shader reads as an Empty cell everywhere.
    void upload_cell_pack(const uint32_t* texels, int w, int h);

    // One loose body through body.frag: the cells' look, in a lit frame with the
    // look on and the Legacy cell view, for the atlas upload_body_pack last
    // described. Any other frame draws the plain turned blit.
    void blit_body(const gfx::Texture& tex, const gfx::Rect& src, const gfx::FRect& dst,
                   double angle_deg, const gfx::FPoint& pivot, const gfx::BodyBlit& body) override;

    // Writes `rect` of the body pack (present::paint_bodies), an RGBA8UI atlas of
    // atlas_w x atlas_h that lies texel for texel over the bodies' colour atlas.
    // Allocated on the first call and when the size changes.
    void upload_body_pack(int atlas_w, int atlas_h, const gfx::Rect& rect, const uint32_t* texels,
                          int pitch_bytes);

    // The cells' look under the multiply model (R4a/R4b; lit::CellLook): set
    // before frame::compose, every frame, since it carries the frame's origin
    // and step. It applies only to cells drawn inside a lit frame in the Legacy
    // cell view; with `on` false, outside a lit frame, or in a debug view the
    // cells are drawn exactly as before. Material tiles named by the look are
    // loaded from assets/materials/ (beside the shader folder) the first time
    // they are named; one that cannot be read is dropped with error() set, and
    // that material is drawn untextured.
    void set_cell_look(const lit::CellLook& look);

    // --- the multiply light model (R3; gpu/pass_graph.h, gpu/pipeline.h) ---
    //
    // A lit frame: begin_lit_frame() before frame::compose, resolve_lit() after it
    // and before the UI. In between, every draw goes to two attachments -- the
    // albedo (the target read_pixels and present() see) and a linear emissive
    // buffer cleared to black -- and resolve_lit then runs the light, resolve,
    // weather and post passes over them, leaving the lit frame in the target for
    // the UI to draw over. A frame that never calls begin_lit_frame is the legacy
    // frame, drawn exactly as before: none of this runs and the second attachment
    // is never written.
    //
    // The light constants are LightField::gpu_constants(), handed in because
    // slop_gpu does not link the render layer that owns them. Set once, before
    // the first lit frame or material view: they also say what class each material
    // is drawn as, and until then every cell is air to the shaders.
    void set_light_constants(const lit::LightConstants& c);
    void begin_lit_frame();
    // False (with error() set) if a pass could not get its target; the frame then
    // shows the unlit albedo, and the UI still draws over it.
    bool resolve_lit(const lit::LitFrame& f);
    bool lit_frame_open() const { return lit_; }
    // The last resolve_lit's light field and sun visibility, for gl_frame_test.
    void read_light_blocks(std::vector<float>& rgb, int& cols, int& rows) {
        pipeline_.read_blocks(rgb, cols, rows);
    }
    void read_sun(std::vector<float>& vis, int& w, int& h) { pipeline_.read_sun(vis, w, h); }

    // --- atmosphere (R5) ---
    // Aerial fog for the backdrop about to be drawn: call after begin_lit_frame
    // and before the frame code draws, with the frame's mood half filled
    // (mood::fill_lit). Each layer then fades toward the fog by its depth
    // (set_depth) -- its paint scaled down and the fog's colour put in the
    // emissive attachment, so the haze is light in the air, not paint the
    // night's ambient would darken to black. Off again at resolve_lit.
    void set_fog(const lit::LitFrame& f);
    void set_depth(float depth) override;
    // The grade strip a frame names (LitFrame::grade) is loaded on first use and
    // kept while frames keep naming it; a strip that will not load is reported
    // once to stderr and the frame is drawn ungraded.
    // Per-pass GPU milliseconds (Pipeline::Timer order); see Pipeline::gpu_ms.
    void gpu_ms(float out[Pipeline::TIMER_COUNT], bool wait) { pipeline_.gpu_ms(out, wait); }
    // For tests: the grade strip from memory instead of a file, used while a
    // frame names any grade. Null drops it.
    void set_lut_pixels(const unsigned char* rgba, int w, int h) {
        pipeline_.set_lut(rgba, w, h);
        lut_path_ = rgba ? "<memory>" : "";
    }

    gfx::Texture create_texture(int w, int h, gfx::Access access, gfx::Blend blend,
                                gfx::Filter filter = gfx::Filter::Nearest) override;
    void destroy_texture(gfx::Texture& tex) override;
    void update_texture(const gfx::Texture& tex, const gfx::Rect* rect, const void* pixels,
                        int pitch_bytes) override;

    const char* error() const override { return error_.c_str(); }

    // Recompiles the shaders from disk (F5 in a debug session). On a compile or
    // link failure the running program is kept and the log is in error(); returns
    // whether the new program took.
    bool reload_shaders();

    // The frame drawn so far, top row first, as ARGB8888 -- the layout of an SDL
    // surface, so a test can compare it with one byte for byte. Flushes first.
    // Sized target_w() x target_h().
    void read_pixels(std::vector<uint32_t>& out);
    int target_w() const { return target_w_; }
    int target_h() const { return target_h_; }

    // What the driver says it is, for the startup line.
    std::string describe() const;

private:
    struct Vertex {
        float x, y, u, v;
        uint8_t r, g, b, a;
    };

    GlCanvas(SDL_Window* window, SDL_GLContext context, std::string shader_dir)
        : window_(window), context_(context), shader_dir_(std::move(shader_dir)) {}

    bool init(std::string& why);
    bool build_program(const char* vert, const char* frag, unsigned& out, std::string& log) const;
    bool build_programs(unsigned& sprite, unsigned& cells, unsigned& body, std::string& log) const;
    void bind_cell_uniforms();
    void send_glow(unsigned program) const;
    void send_material_look(unsigned program) const;
    void apply_draw_buffers();
    bool resize_target(int w, int h);
    void begin_frame();
    void flush();
    // Queues one quad, flushing first if it needs a different texture or blend.
    // `corners` are the four screen positions top-left, top-right, bottom-right,
    // bottom-left; u0..v1 the texture coordinates of the top-left and
    // bottom-right corners.
    void quad(unsigned texture, gfx::Blend blend, const float corners[8], float u0, float v0,
              float u1, float v1, const uint8_t rgba[4]);
    void textured(const gfx::Texture& tex, const gfx::Rect* src, const gfx::FRect& dst,
                  double angle_deg, const gfx::FPoint* pivot, gfx::Flip flip);

    SDL_Window* window_;
    SDL_GLContext context_;
    std::string shader_dir_;
    std::string error_;

    unsigned program_ = 0;
    int u_scale_ = -1;
    unsigned cells_program_ = 0;
    int cu_scale_ = -1, cu_mode_ = -1, cu_emissive_ = -1;
    unsigned cell_tex_ = 0;  // RGBA8UI, the material pack
    int cell_tex_w_ = 0, cell_tex_h_ = 0;
    CellView cell_view_ = CellView::Legacy;
    // body.frag: its per-body uniforms, the pack beside the colour atlas, and
    // where blit_cells last put the world (top-left and pixels per cell). What
    // every body shares is sent with the first one after it changes.
    unsigned body_program_ = 0;
    int bu_scale_ = -1, bu_src_ = -1, bu_src_last_ = -1, bu_home_ = -1, bu_turn_ = -1,
        bu_settle_ = -1;
    unsigned body_tex_ = 0;
    int body_tex_w_ = 0, body_tex_h_ = 0;
    float grid_px_[4] = {0.0f, 0.0f, 1.0f, 1.0f};
    float grid_snap_x_ = 0.0f, grid_snap_y_ = 0.0f;  // what snapping moved it by
    bool body_look_sent_ = false;
    unsigned vao_ = 0, vbo_ = 0;
    unsigned white_ = 0;     // 1x1 opaque white, the "texture" of every fill
    unsigned fbo_ = 0, fbo_tex_ = 0;
    unsigned emissive_tex_ = 0;  // attachment 1 of fbo_, RGBA16F; drawn only in a lit frame
    // Attachment 2 of fbo_, R8: how much point light each pixel takes (resolve.frag).
    unsigned receive_tex_ = 0;
    bool lit_ = false;
    // Fog (set_fog): the mood's, and the strength the sprite program has now.
    bool fog_on_ = false;
    float fog_lin_[3] = {0.0f, 0.0f, 0.0f};
    float fog_near_ = 0.0f, fog_far_ = 1.0f, fog_amount_ = 0.0f;
    float fog_now_ = 0.0f;
    void apply_fog(float amount);
    // Lamp light on the backdrop (set_fog, mood `lamp_backdrop`) and the sprite
    // program's u_unlit now.
    float lamp_backdrop_ = 0.25f;
    float unlit_now_ = 0.0f;
    void apply_unlit(float unlit);
    std::string lut_path_;  // the strip the pipeline holds, or "" / "<memory>"
    void ensure_lut(const char* path);
    lit::LightConstants constants_;
    Pipeline pipeline_;
    int target_w_ = 0, target_h_ = 0;
    bool frame_open_ = false;

    // --- the cells' look (set_cell_look) ---
    bool load_material_tiles();
    void copy_behind();
    lit::CellLook look_;
    int cu_look_ = -1;
    // The tiles, one 64x64 slot per ElementType side by side in one RGBA8
    // texture (luminance in red), and which stems fill them now.
    unsigned tiles_tex_ = 0;
    std::string tile_stems_[lit::MAX_TYPES];
    float tile_mean_[lit::MAX_TYPES] = {};
    bool tile_on_[lit::MAX_TYPES] = {};
    // The frame behind the world: the albedo as the backdrop left it, copied
    // just before the cells draw (pass_graph's "behind"), for water to show
    // through and reflect. Its own framebuffer so the copy is one blit.
    unsigned behind_fbo_ = 0, behind_tex_ = 0;
    int behind_w_ = 0, behind_h_ = 0;

    uint8_t color_[4] = {0, 0, 0, 255};
    gfx::Blend draw_blend_ = gfx::Blend::None;

    // The batch. Reused across frames; it only grows.
    std::vector<Vertex> verts_;
    unsigned batch_tex_ = 0;
    gfx::Blend batch_blend_ = gfx::Blend::None;
    bool blend_known_ = false;  // whether GL's blend state is batch_blend_ yet
    gfx::Blend gl_blend_ = gfx::Blend::None;
};

} // namespace gpu
