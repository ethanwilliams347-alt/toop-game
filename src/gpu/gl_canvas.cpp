#include "gpu/gl_canvas.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include "gpu/gl.h"
#include "gpu/program.h"

namespace gpu {
namespace {

// What a gfx::Texture's handle points at in this backend. The blend mode lives
// with the texture because the Canvas contract says a blit uses the texture's
// own mode, fixed at creation (the SDL rule).
struct GlTexture {
    GLuint id = 0;
    gfx::Blend blend = gfx::Blend::Alpha;
};

// glVertexAttribPointer takes a byte offset into the bound buffer disguised as a
// pointer -- GL's API from before buffers existed. The int-to-pointer cast is the
// API's, not a pointer anyone dereferences.
const void* buffer_offset(size_t bytes) {
    // NOLINTNEXTLINE(*-reinterpret-cast,performance-no-int-to-ptr)
    return reinterpret_cast<const void*>(bytes);
}

GlTexture* tex_of(const gfx::Texture& t) { return static_cast<GlTexture*>(t.handle); }

// SDL's three blend modes as GL blend functions, alpha channel included, because
// the golden frame's surface keeps alpha and so does the offscreen target here.
//   Alpha: rgb = src*sa + dst*(1-sa),  a = sa + da*(1-sa)   (SDL_BLENDMODE_BLEND)
//   Add:   rgb = src*sa + dst,         a = da               (SDL_BLENDMODE_ADD)
//   None:  overwrite                                        (SDL_BLENDMODE_NONE)
void apply_blend(gfx::Blend mode) {
    switch (mode) {
        case gfx::Blend::Alpha:
            gl::Enable(GL_BLEND);
            gl::BlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE,
                                  GL_ONE_MINUS_SRC_ALPHA);
            return;
        case gfx::Blend::Add:
            gl::Enable(GL_BLEND);
            gl::BlendFuncSeparate(GL_SRC_ALPHA, GL_ONE, GL_ZERO, GL_ONE);
            return;
        case gfx::Blend::None: break;
    }
    gl::Disable(GL_BLEND);
}

// SDL's software renderer truncates each field of a float destination rect on
// its own (SDL_render_sw.c, SW_QueueCopy). Not floor: a rect at x = -2.5 starts
// at -2, which is what the golden frame was drawn with.
gfx::Rect snap(const gfx::FRect& r) {
    return gfx::Rect{static_cast<int>(r.x), static_cast<int>(r.y), static_cast<int>(r.w),
                     static_cast<int>(r.h)};
}

} // namespace

void GlCanvas::set_window_attributes() {
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    // Nothing is depth-tested or stencilled; the frame is painter's order.
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 0);
}

std::unique_ptr<GlCanvas> GlCanvas::create(SDL_Window* window, const char* shader_dir, bool vsync,
                                           std::string& why) {
    SDL_GLContext ctx = SDL_GL_CreateContext(window);
    if (!ctx) {
        why = std::string("no GL 3.3 core context: ") + SDL_GetError();
        return nullptr;
    }
    std::unique_ptr<GlCanvas> c(new GlCanvas(window, ctx, shader_dir));
    if (!c->init(why)) return nullptr;  // the destructor releases what init made
    // A refused swap interval is not a failure: the frame still draws, only
    // unpaced, which is what the SDL renderer does on a driver without vsync too.
    if (vsync) SDL_GL_SetSwapInterval(1);
    return c;
}

bool GlCanvas::init(std::string& why) {
    if (SDL_GL_MakeCurrent(window_, context_) != 0) {
        why = std::string("could not make the GL context current: ") + SDL_GetError();
        return false;
    }
    std::string missing;
    if (!gl::load(missing)) {
        why = "the driver lacks " + missing;
        return false;
    }

    std::string log;
    if (!build_programs(program_, cells_program_, body_program_, log) ||
        !pipeline_.build(shader_dir_, log)) {
        why = log;
        return false;
    }
    bind_cell_uniforms();

    gl::GenVertexArrays(1, &vao_);
    gl::BindVertexArray(vao_);
    gl::GenBuffers(1, &vbo_);
    gl::BindBuffer(GL_ARRAY_BUFFER, vbo_);
    // Locations fixed by layout() in sprite.vert.
    gl::EnableVertexAttribArray(0);
    gl::VertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex),
                            buffer_offset(offsetof(Vertex, x)));
    gl::EnableVertexAttribArray(1);
    gl::VertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex),
                            buffer_offset(offsetof(Vertex, u)));
    gl::EnableVertexAttribArray(2);
    gl::VertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Vertex),
                            buffer_offset(offsetof(Vertex, r)));

    gl::GenTextures(1, &white_);
    gl::BindTexture(GL_TEXTURE_2D, white_);
    const uint32_t white = 0xFFFFFFFFu;
    gl::TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV,
                   &white);
    gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);

    // The material pack's texture, a single pad texel until the first upload.
    // Integer textures cannot be filtered: anything but NEAREST leaves one
    // incomplete, and an incomplete texture samples as zero.
    gl::GenTextures(1, &cell_tex_);
    upload_cell_pack(nullptr, 0, 0);

    gl::ActiveTexture(GL_TEXTURE0);
    verts_.reserve(6 * 4096);

    int w = 0, h = 0;
    SDL_GL_GetDrawableSize(window_, &w, &h);
    if (!resize_target(w, h)) {
        why = error_;
        return false;
    }
    if (gl::GetError() != GL_NO_ERROR) {
        why = "GL reported an error while setting up";
        return false;
    }
    return true;
}

GlCanvas::~GlCanvas() {
    if (context_) {
        SDL_GL_MakeCurrent(window_, context_);
        // gl::DeleteProgram is null if the loader never ran; everything below was
        // only made after it did.
        if (gl::DeleteProgram) {
            if (program_) gl::DeleteProgram(program_);
            if (cells_program_) gl::DeleteProgram(cells_program_);
            if (body_program_) gl::DeleteProgram(body_program_);
            if (cell_tex_) gl::DeleteTextures(1, &cell_tex_);
            if (body_tex_) gl::DeleteTextures(1, &body_tex_);
            if (vbo_) gl::DeleteBuffers(1, &vbo_);
            if (vao_) gl::DeleteVertexArrays(1, &vao_);
            if (white_) gl::DeleteTextures(1, &white_);
            if (fbo_) gl::DeleteFramebuffers(1, &fbo_);
            if (fbo_tex_) gl::DeleteTextures(1, &fbo_tex_);
            if (emissive_tex_) gl::DeleteTextures(1, &emissive_tex_);
            if (receive_tex_) gl::DeleteTextures(1, &receive_tex_);
            if (tiles_tex_) gl::DeleteTextures(1, &tiles_tex_);
            if (behind_fbo_) gl::DeleteFramebuffers(1, &behind_fbo_);
            if (behind_tex_) gl::DeleteTextures(1, &behind_tex_);
            pipeline_.release();
        }
        SDL_GL_DeleteContext(context_);
    }
}

bool GlCanvas::build_program(const char* vert, const char* frag, unsigned& out,
                             std::string& log) const {
    return gpu::build_program(shader_dir_, vert, frag, out, log);
}

// All or none: the three programs share sprite.vert and the cells and bodies
// share material.glsl, so a half-taken reload could leave them drawing from
// different versions of either.
bool GlCanvas::build_programs(unsigned& sprite, unsigned& cells, unsigned& body,
                              std::string& log) const {
    if (!build_program("sprite.vert", "sprite.frag", sprite, log)) return false;
    if (build_program("sprite.vert", "cells.frag", cells, log)) {
        if (build_program("sprite.vert", "body.frag", body, log)) return true;
        gl::DeleteProgram(cells);
        cells = 0;
    }
    gl::DeleteProgram(sprite);
    sprite = 0;
    return false;
}

// The cells and body programs' sampler units are fixed (colour on 0, pack on 1,
// tiles on 2), so they are set once per program rather than per draw.
void GlCanvas::bind_cell_uniforms() {
    gl::UseProgram(cells_program_);
    gl::Uniform1i(gl::GetUniformLocation(cells_program_, "u_tex"), 0);
    gl::Uniform1i(gl::GetUniformLocation(cells_program_, "u_cells"), 1);
    cu_scale_ = gl::GetUniformLocation(cells_program_, "u_scale");
    cu_mode_ = gl::GetUniformLocation(cells_program_, "u_mode");
    cu_emissive_ = gl::GetUniformLocation(cells_program_, "u_emissive");
    gl::Uniform1fv(cu_emissive_, lit::MAX_TYPES, constants_.emissive);
    gl::Uniform1fv(gl::GetUniformLocation(cells_program_, "u_shade"), lit::MAX_TYPES,
                   constants_.shade);
    gl::Uniform3fv(gl::GetUniformLocation(cells_program_, "u_view_colour"), lit::MAX_TYPES,
                   &constants_.view[0][0]);
    gl::Uniform1i(gl::GetUniformLocation(cells_program_, "u_tiles"), 2);
    gl::Uniform1i(gl::GetUniformLocation(cells_program_, "u_behind"), 3);
    cu_look_ = gl::GetUniformLocation(cells_program_, "u_look");
    send_glow(cells_program_);

    gl::UseProgram(body_program_);
    const auto loc = [&](const char* n) { return gl::GetUniformLocation(body_program_, n); };
    gl::Uniform1i(loc("u_tex"), 0);
    gl::Uniform1i(loc("u_pack"), 1);
    gl::Uniform1i(loc("u_tiles"), 2);
    gl::Uniform1fv(loc("u_emissive"), lit::MAX_TYPES, constants_.emissive);
    send_glow(body_program_);
    bu_scale_ = loc("u_scale");
    bu_src_ = loc("u_src");
    bu_src_last_ = loc("u_src_last");
    bu_home_ = loc("u_home");
    bu_turn_ = loc("u_turn");
    bu_settle_ = loc("u_settle");
    body_look_sent_ = false;
    gl::UseProgram(program_);
}

// material.glsl's heat uniforms, for whichever of its two programs is in use.
void GlCanvas::send_glow(unsigned program) const {
    gl::Uniform3fv(gl::GetUniformLocation(program, "u_glow"), lit::MAX_TYPES,
                   &constants_.glow[0][0]);
    gl::Uniform3fv(gl::GetUniformLocation(program, "u_glow_curve"), lit::MAX_TYPES,
                   &constants_.glow_curve[0][0]);
}

void GlCanvas::set_light_constants(const lit::LightConstants& c) {
    flush();
    constants_ = c;
    bind_cell_uniforms();
    if (frame_open_) gl::UseProgram(program_);
}

// One attachment outside a lit frame, three inside one. Set whenever the frame's
// target is bound, since a pass may have left another framebuffer's set.
void GlCanvas::apply_draw_buffers() {
    static constexpr GLenum ALL[3] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1,
                                      GL_COLOR_ATTACHMENT2};
    gl::DrawBuffers(lit_ ? 3 : 1, ALL);
}

void GlCanvas::begin_lit_frame() {
    flush();
    lit_ = true;
    pipeline_.begin_canvas_timer();
    if (frame_open_) {
        gl::BindFramebuffer(GL_FRAMEBUFFER, fbo_);
        apply_draw_buffers();
    }
}

bool GlCanvas::resolve_lit(const lit::LitFrame& f) {
    begin_frame();
    flush();
    apply_fog(0.0f);
    apply_unlit(0.0f);
    fog_on_ = false;
    if (f.grade && std::string(f.grade) != lut_path_ && lut_path_ != "<memory>")
        ensure_lut(f.grade);
    Pipeline::Inputs in;
    in.albedo_tex = fbo_tex_;
    in.emissive_tex = emissive_tex_;
    in.receive_tex = receive_tex_;
    in.frame_fbo = fbo_;
    in.target_w = target_w_;
    in.target_h = target_h_;
    in.pack_tex = cell_tex_;
    in.pack_w = cell_tex_w_;
    in.pack_h = cell_tex_h_;
    in.constants = &constants_;
    in.frame = &f;
    const bool ok = lit_ && pipeline_.run(in, error_);
    // Back to the canvas's own state, whatever the passes left bound: the UI
    // draws next, into attachment 0 only.
    lit_ = false;
    gl::BindFramebuffer(GL_FRAMEBUFFER, fbo_);
    apply_draw_buffers();
    gl::Viewport(0, 0, target_w_, target_h_);
    gl::BindVertexArray(vao_);
    gl::UseProgram(program_);
    gl::ActiveTexture(GL_TEXTURE0);
    blend_known_ = false;
    return ok;
}

void GlCanvas::set_fog(const lit::LitFrame& f) {
    fog_on_ = lit_ && f.fog_on && f.fog_amount > 0.0f && f.fog_far > f.fog_near;
    for (int k = 0; k < 3; ++k) fog_lin_[k] = f.fog[k];
    fog_near_ = f.fog_near;
    fog_far_ = f.fog_far;
    fog_amount_ = f.fog_amount;
    lamp_backdrop_ = f.lamp_backdrop;
    apply_fog(0.0f);
    apply_unlit(0.0f);
}

void GlCanvas::set_depth(float depth) {
    // Lamp light on the backdrop: a layer stands well behind the lamp, which is
    // in the world plane, so it takes only `lamp_backdrop` of the light even
    // just behind the world, falling with the square of how far back it is --
    // the far mountains take next to none. Depth 0 is the world (and a layer
    // that scrolls with it) and takes all of it, as before.
    if (lit_) {
        const float front = 1.0f - std::clamp(depth, 0.0f, 1.0f);
        apply_unlit(depth > 0.0f ? 1.0f - lamp_backdrop_ * front * front : 0.0f);
    }
    if (!fog_on_) return;
    // Smoothstep from near to far: no visible seam where the fog starts, and
    // the far layers settle into it rather than flattening at a hard limit.
    float t = std::clamp((depth - fog_near_) / (fog_far_ - fog_near_), 0.0f, 1.0f);
    t = t * t * (3.0f - 2.0f * t);
    apply_fog(fog_amount_ * t);
}

// A uniform on the sprite program, so a change ends the batch drawn under the
// old one. Layers change it a handful of times a frame; the ground plane, once
// per row, which it already draws one row at a time.
void GlCanvas::apply_fog(float amount) {
    if (amount == fog_now_) return;
    flush();
    fog_now_ = amount;
    gl::UseProgram(program_);
    gl::Uniform4f(gl::GetUniformLocation(program_, "u_fog"), fog_lin_[0], fog_lin_[1], fog_lin_[2],
                  amount);
}

// Like apply_fog: a uniform on the sprite program, set only when it changes.
void GlCanvas::apply_unlit(float unlit) {
    if (unlit == unlit_now_) return;
    flush();
    unlit_now_ = unlit;
    gl::UseProgram(program_);
    gl::Uniform1f(gl::GetUniformLocation(program_, "u_unlit"), unlit);
}

void GlCanvas::ensure_lut(const char* path) {
    lut_path_ = path;
    SDL_Surface* raw = SDL_LoadBMP(path);
    SDL_Surface* rgba = raw ? SDL_ConvertSurfaceFormat(raw, SDL_PIXELFORMAT_ABGR8888, 0) : nullptr;
    if (raw) SDL_FreeSurface(raw);
    // make_lut.py's strip is 1024 x 32; anything else is not one, and grading
    // through it would sample garbage.
    if (!rgba || rgba->w != 1024 || rgba->h != 32) {
        std::fprintf(stderr,
                     "WARNING: grade %s is not a 1024x32 LUT strip (%s); drawing ungraded.\n", path,
                     rgba ? "wrong size" : SDL_GetError());
        pipeline_.set_lut(nullptr, 0, 0);
        if (rgba) SDL_FreeSurface(rgba);
        return;
    }
    // ABGR8888 is R, G, B, A in memory on a little-endian machine: GL's RGBA bytes.
    std::vector<unsigned char> bytes(static_cast<size_t>(rgba->w) * rgba->h * 4);
    for (int y = 0; y < rgba->h; ++y)
        std::memcpy(bytes.data() + static_cast<size_t>(y) * rgba->w * 4,
                    static_cast<const unsigned char*>(rgba->pixels) +
                        static_cast<size_t>(y) * rgba->pitch,
                    static_cast<size_t>(rgba->w) * 4);
    pipeline_.set_lut(bytes.data(), rgba->w, rgba->h);
    SDL_FreeSurface(rgba);
}

bool GlCanvas::reload_shaders() {
    flush();
    unsigned sprite = 0, cells = 0, body = 0;
    if (!build_programs(sprite, cells, body, error_)) return false;
    // The light passes last: they keep their old programs on a failure and take
    // the new ones on success, so nothing after them may fail.
    if (!pipeline_.build(shader_dir_, error_)) {
        gl::DeleteProgram(sprite);
        gl::DeleteProgram(cells);
        gl::DeleteProgram(body);
        return false;
    }
    gl::DeleteProgram(program_);
    gl::DeleteProgram(cells_program_);
    gl::DeleteProgram(body_program_);
    program_ = sprite;
    cells_program_ = cells;
    body_program_ = body;
    u_scale_ = -1;  // looked up again against the new program
    fog_now_ = 0.0f;  // a new program starts with u_fog at zero
    unlit_now_ = 0.0f;  // and u_unlit
    bind_cell_uniforms();
    // A reload between frames is the usual case; one mid-frame (a test) needs the
    // new program's scale now, which begin_frame only sets when it opens a frame.
    if (frame_open_) {
        u_scale_ = gl::GetUniformLocation(program_, "u_scale");
        gl::Uniform1i(gl::GetUniformLocation(program_, "u_tex"), 0);
        gl::Uniform2f(u_scale_, 2.0f / static_cast<float>(target_w_),
                      2.0f / static_cast<float>(target_h_));
    }
    return true;
}

bool GlCanvas::resize_target(int w, int h) {
    if (w <= 0 || h <= 0) {
        error_ = "the window has no area";
        return false;
    }
    GLuint tex = 0, fbo = 0;
    gl::GenTextures(1, &tex);
    gl::BindTexture(GL_TEXTURE_2D, tex);
    gl::TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV,
                   nullptr);
    gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    // The emissive attachment of a lit frame (see begin_lit_frame): linear light,
    // so half-float, and the same size as the albedo it is resolved against.
    GLuint emissive = 0;
    gl::GenTextures(1, &emissive);
    gl::BindTexture(GL_TEXTURE_2D, emissive);
    gl::TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, w, h, 0, GL_RGBA, GL_FLOAT, nullptr);
    gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    gl::GenFramebuffers(1, &fbo);
    gl::BindFramebuffer(GL_FRAMEBUFFER, fbo);
    gl::FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    gl::FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, emissive, 0);
    // Each pixel's share of point light (resolve.frag's u_receive): one byte is
    // plenty for a factor 0..1 that only scales a light.
    GLuint receive = 0;
    gl::GenTextures(1, &receive);
    gl::BindTexture(GL_TEXTURE_2D, receive);
    gl::TexImage2D(GL_TEXTURE_2D, 0, GL_R8, w, h, 0, GL_RED, GL_UNSIGNED_BYTE, nullptr);
    gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    gl::FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT2, GL_TEXTURE_2D, receive, 0);
    if (gl::CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        gl::BindFramebuffer(GL_FRAMEBUFFER, fbo_);
        gl::DeleteFramebuffers(1, &fbo);
        gl::DeleteTextures(1, &tex);
        gl::DeleteTextures(1, &emissive);
        gl::DeleteTextures(1, &receive);
        error_ = "the offscreen framebuffer is incomplete";
        return false;
    }
    if (fbo_) gl::DeleteFramebuffers(1, &fbo_);
    if (fbo_tex_) gl::DeleteTextures(1, &fbo_tex_);
    if (emissive_tex_) gl::DeleteTextures(1, &emissive_tex_);
    if (receive_tex_) gl::DeleteTextures(1, &receive_tex_);
    fbo_ = fbo;
    fbo_tex_ = tex;
    emissive_tex_ = emissive;
    receive_tex_ = receive;
    apply_draw_buffers();
    target_w_ = w;
    target_h_ = h;
    gl::Viewport(0, 0, w, h);
    return true;
}

// The first draw of a frame. The drawable's size is read here rather than pushed
// in, so shell::apply_window moving the window to a new mode or size is all a
// mode change needs: the next frame finds the new size and rebuilds the target.
// The drawable's and not the window's, because under DPI scaling the window is
// measured in points and the drawable in the pixels this draws.
void GlCanvas::begin_frame() {
    if (frame_open_) return;
    frame_open_ = true;
    int w = 0, h = 0;
    SDL_GL_GetDrawableSize(window_, &w, &h);
    // A failed resize keeps the old target; the frame draws clipped or with a
    // margin, which is a bad frame rather than a crash.
    if (w != target_w_ || h != target_h_) resize_target(w, h);
    gl::BindFramebuffer(GL_FRAMEBUFFER, fbo_);
    apply_draw_buffers();
    gl::Viewport(0, 0, target_w_, target_h_);
    gl::BindVertexArray(vao_);
    gl::UseProgram(program_);
    if (u_scale_ < 0) {
        u_scale_ = gl::GetUniformLocation(program_, "u_scale");
        gl::Uniform1i(gl::GetUniformLocation(program_, "u_tex"), 0);
    }
    gl::Uniform2f(u_scale_, 2.0f / static_cast<float>(target_w_),
                  2.0f / static_cast<float>(target_h_));
    blend_known_ = false;
}

void GlCanvas::flush() {
    if (verts_.empty()) return;
    gl::BindBuffer(GL_ARRAY_BUFFER, vbo_);
    // Orphan and refill: a fresh store each flush, so the driver never waits on
    // the previous draw still reading the old one.
    gl::BufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(verts_.size() * sizeof(Vertex)),
                   verts_.data(), GL_STREAM_DRAW);
    if (!blend_known_ || gl_blend_ != batch_blend_) {
        apply_blend(batch_blend_);
        gl_blend_ = batch_blend_;
        blend_known_ = true;
    }
    gl::BindTexture(GL_TEXTURE_2D, batch_tex_);
    gl::DrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(verts_.size()));
    verts_.clear();
}

void GlCanvas::quad(unsigned texture, gfx::Blend blend, const float c[8], float u0, float v0,
                    float u1, float v1, const uint8_t rgba[4]) {
    begin_frame();
    if (!verts_.empty() && (texture != batch_tex_ || blend != batch_blend_)) flush();
    batch_tex_ = texture;
    batch_blend_ = blend;
    const Vertex tl{c[0], c[1], u0, v0, rgba[0], rgba[1], rgba[2], rgba[3]};
    const Vertex tr{c[2], c[3], u1, v0, rgba[0], rgba[1], rgba[2], rgba[3]};
    const Vertex br{c[4], c[5], u1, v1, rgba[0], rgba[1], rgba[2], rgba[3]};
    const Vertex bl{c[6], c[7], u0, v1, rgba[0], rgba[1], rgba[2], rgba[3]};
    verts_.push_back(tl);
    verts_.push_back(tr);
    verts_.push_back(br);
    verts_.push_back(tl);
    verts_.push_back(br);
    verts_.push_back(bl);
}

void GlCanvas::set_draw_color(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    color_[0] = r;
    color_[1] = g;
    color_[2] = b;
    color_[3] = a;
}

void GlCanvas::set_blend(gfx::Blend mode) { draw_blend_ = mode; }

void GlCanvas::clear() {
    begin_frame();
    flush();
    const GLfloat c[4] = {color_[0] / 255.0f, color_[1] / 255.0f, color_[2] / 255.0f,
                          color_[3] / 255.0f};
    if (lit_) {
        // The albedo takes the clear colour; the emissive buffer starts dark,
        // and the clear colour is the sky, which no lamp reaches.
        static constexpr GLfloat DARK[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        gl::ClearBufferfv(GL_COLOR, 0, c);
        gl::ClearBufferfv(GL_COLOR, 1, DARK);
        gl::ClearBufferfv(GL_COLOR, 2, DARK);
        return;
    }
    gl::ClearColor(c[0], c[1], c[2], c[3]);
    gl::Clear(GL_COLOR_BUFFER_BIT);
}

void GlCanvas::fill_rect(const gfx::Rect& r) {
    // SDL_RenderFillRect goes through the float path, so an int rect gets the
    // float path's one-pixel minimum too.
    fill_rect(gfx::FRect{static_cast<float>(r.x), static_cast<float>(r.y), static_cast<float>(r.w),
                         static_cast<float>(r.h)});
}

void GlCanvas::fill_rect(const gfx::FRect& f) {
    gfx::Rect r = snap(f);
    // SW_QueueFillRects: a fill is never thinner than one pixel.
    r.w = std::max(r.w, 1);
    r.h = std::max(r.h, 1);
    const float x0 = static_cast<float>(r.x), y0 = static_cast<float>(r.y);
    const float x1 = static_cast<float>(r.x + r.w), y1 = static_cast<float>(r.y + r.h);
    const float c[8] = {x0, y0, x1, y0, x1, y1, x0, y1};
    quad(white_, draw_blend_, c, 0.0f, 0.0f, 1.0f, 1.0f, color_);
}

void GlCanvas::blit(const gfx::Texture& tex, const gfx::Rect* src, const gfx::FRect& dst) {
    textured(tex, src, dst, 0.0, nullptr, gfx::Flip::None);
}

void GlCanvas::blit_ex(const gfx::Texture& tex, const gfx::Rect* src, const gfx::FRect& dst,
                       double angle_deg, const gfx::FPoint* pivot, gfx::Flip flip) {
    textured(tex, src, dst, angle_deg, pivot, flip);
}

void GlCanvas::textured(const gfx::Texture& tex, const gfx::Rect* src, const gfx::FRect& dst,
                        double angle_deg, const gfx::FPoint* pivot, gfx::Flip flip) {
    const GlTexture* t = tex_of(tex);
    if (!t) return;
    // SDL_RenderCopy clips the source to the texture and skips an empty one; the
    // destination is left as asked (so a clipped source stretches).
    int sx0 = 0, sy0 = 0, sx1 = tex.w, sy1 = tex.h;
    if (src) {
        sx0 = std::max(src->x, 0);
        sy0 = std::max(src->y, 0);
        sx1 = std::min(src->x + src->w, tex.w);
        sy1 = std::min(src->y + src->h, tex.h);
        if (sx1 <= sx0 || sy1 <= sy0) return;
    }
    const gfx::Rect d = snap(dst);
    if (d.w <= 0 || d.h <= 0) return;

    float u0 = static_cast<float>(sx0) / static_cast<float>(tex.w);
    float u1 = static_cast<float>(sx1) / static_cast<float>(tex.w);
    const float v0 = static_cast<float>(sy0) / static_cast<float>(tex.h);
    const float v1 = static_cast<float>(sy1) / static_cast<float>(tex.h);
    if (flip == gfx::Flip::Horizontal) std::swap(u0, u1);

    const float x0 = static_cast<float>(d.x), y0 = static_cast<float>(d.y);
    const float w = static_cast<float>(d.w), h = static_cast<float>(d.h);
    float c[8] = {x0, y0, x0 + w, y0, x0 + w, y0 + h, x0, y0 + h};
    if (angle_deg != 0.0) {
        // Clockwise on screen, about the pivot relative to the snapped rect's
        // top-left -- with y down, the ordinary rotation matrix turns clockwise.
        const float px = x0 + (pivot ? pivot->x : w * 0.5f);
        const float py = y0 + (pivot ? pivot->y : h * 0.5f);
        const double rad = angle_deg * 3.14159265358979323846 / 180.0;
        const float cs = static_cast<float>(std::cos(rad)), sn = static_cast<float>(std::sin(rad));
        for (int i = 0; i < 4; ++i) {
            const float dx = c[2 * i] - px, dy = c[2 * i + 1] - py;
            c[2 * i] = px + dx * cs - dy * sn;
            c[2 * i + 1] = py + dx * sn + dy * cs;
        }
    }
    // Textures are not tinted by the draw colour (no colour mod in gfx::Canvas).
    static constexpr uint8_t OPAQUE_WHITE[4] = {255, 255, 255, 255};
    quad(t->id, t->blend, c, u0, v0, u1, v1, OPAQUE_WHITE);
}

// The uniforms of material.glsl, for whichever program included it.
void GlCanvas::send_material_look(unsigned program) const {
    const auto loc = [&](const char* n) { return gl::GetUniformLocation(program, n); };
    gl::Uniform3fv(loc("u_tint"), lit::MAX_TYPES, &look_.tint[0][0]);
    gl::Uniform1fv(loc("u_strength"), lit::MAX_TYPES, look_.strength);
    gl::Uniform1fv(loc("u_rim"), lit::MAX_TYPES, look_.rim);
    // Untextured materials have a mean of -1, which the shader reads as "no
    // tile" (Uniform1iv is not loaded, and a float array says it as well).
    float mean[lit::MAX_TYPES];
    for (int i = 0; i < lit::MAX_TYPES; ++i) mean[i] = tile_on_[i] ? tile_mean_[i] : -1.0f;
    gl::Uniform1fv(loc("u_tile_mean"), lit::MAX_TYPES, mean);
    gl::Uniform2f(loc("u_sun_dir"), look_.sun_dir[0], look_.sun_dir[1]);
}

void GlCanvas::blit_body(const gfx::Texture& tex, const gfx::Rect& src, const gfx::FRect& dst,
                         double angle_deg, const gfx::FPoint& pivot, const gfx::BodyBlit& body) {
    const bool look = lit_ && look_.on && cell_view_ == CellView::Legacy && body_tex_ &&
                      body_tex_w_ == tex.w && body_tex_h_ == tex.h;
    if (!look) {
        textured(tex, &src, dst, angle_deg, &pivot, gfx::Flip::None);
        return;
    }
    // One draw a body: each has an angle and a home of its own.
    begin_frame();
    flush();
    gl::UseProgram(body_program_);
    if (!body_look_sent_) {
        const auto loc = [&](const char* n) { return gl::GetUniformLocation(body_program_, n); };
        send_material_look(body_program_);
        gl::Uniform2f(bu_scale_, 2.0f / static_cast<float>(target_w_),
                      2.0f / static_cast<float>(target_h_));
        gl::Uniform4f(loc("u_grid"), grid_px_[0], grid_px_[1], grid_px_[2], grid_px_[3]);
        gl::Uniform2i(loc("u_origin"), look_.origin_x, look_.origin_y);
        body_look_sent_ = true;
    }
    gl::Uniform2i(bu_src_, src.x, src.y);
    gl::Uniform2i(bu_src_last_, src.x + src.w - 1, src.y + src.h - 1);
    gl::Uniform2i(bu_home_, body.home_x, body.home_y);
    const double rad = angle_deg * 3.14159265358979323846 / 180.0;
    gl::Uniform2f(bu_turn_, static_cast<float>(std::cos(rad)), static_cast<float>(std::sin(rad)));
    gl::Uniform1f(bu_settle_, body.settle);
    gl::ActiveTexture(GL_TEXTURE1);
    gl::BindTexture(GL_TEXTURE_2D, body_tex_);
    gl::ActiveTexture(GL_TEXTURE2);
    gl::BindTexture(GL_TEXTURE_2D, tiles_tex_ ? tiles_tex_ : white_);
    gl::ActiveTexture(GL_TEXTURE0);
    // To the pixel nearest where the cells as drawn have it. textured() truncates,
    // and so does blit_cells, each its own rectangle, so a piece lying exactly on
    // its cells was drawn up to a pixel off them and jumped by that as it settled.
    const gfx::FRect on_grid{std::floor(dst.x + grid_snap_x_ + 0.5f),
                             std::floor(dst.y + grid_snap_y_ + 0.5f), dst.w, dst.h};
    textured(tex, &src, on_grid, angle_deg, &pivot, gfx::Flip::None);
    flush();
    gl::UseProgram(program_);
}

void GlCanvas::upload_body_pack(int atlas_w, int atlas_h, const gfx::Rect& rect,
                                const uint32_t* texels, int pitch_bytes) {
    flush();
    if (!body_tex_) gl::GenTextures(1, &body_tex_);
    gl::BindTexture(GL_TEXTURE_2D, body_tex_);
    gl::PixelStorei(GL_UNPACK_ALIGNMENT, 4);
    if (body_tex_w_ != atlas_w || body_tex_h_ != atlas_h) {
        gl::PixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        gl::TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8UI, atlas_w, atlas_h, 0, GL_RGBA_INTEGER,
                       GL_UNSIGNED_BYTE, nullptr);
        gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        body_tex_w_ = atlas_w;
        body_tex_h_ = atlas_h;
    }
    gl::PixelStorei(GL_UNPACK_ROW_LENGTH, pitch_bytes / static_cast<int>(sizeof(uint32_t)));
    gl::TexSubImage2D(GL_TEXTURE_2D, 0, rect.x, rect.y, rect.w, rect.h, GL_RGBA_INTEGER,
                      GL_UNSIGNED_BYTE, texels);
    gl::PixelStorei(GL_UNPACK_ROW_LENGTH, 0);
}

void GlCanvas::blit_cells(const gfx::Texture& colour, const gfx::FRect& dst) {
    const GlTexture* t = tex_of(colour);
    if (!t) return;
    const gfx::Rect d = snap(dst);
    if (d.w <= 0 || d.h <= 0) return;
    begin_frame();
    flush();  // whatever is batched was drawn with the sprite program
    // For the bodies, which fade into the world's tile as they settle.
    grid_px_[0] = static_cast<float>(d.x);
    grid_px_[1] = static_cast<float>(d.y);
    grid_snap_x_ = grid_px_[0] - dst.x;
    grid_snap_y_ = grid_px_[1] - dst.y;
    grid_px_[2] = static_cast<float>(d.w) / static_cast<float>(colour.w);
    grid_px_[3] = static_cast<float>(d.h) / static_cast<float>(colour.h);
    body_look_sent_ = false;
    const bool look = lit_ && look_.on && cell_view_ == CellView::Legacy;
    // Before anything is bound for the cells: the copy binds its own texture.
    if (look) copy_behind();

    gl::UseProgram(cells_program_);
    gl::Uniform2f(cu_scale_, 2.0f / static_cast<float>(target_w_),
                  2.0f / static_cast<float>(target_h_));
    gl::Uniform1i(cu_mode_, static_cast<int>(cell_view_));
    gl::ActiveTexture(GL_TEXTURE1);
    gl::BindTexture(GL_TEXTURE_2D, cell_tex_);
    // The look only inside a lit frame and only in the player's view: a legacy
    // frame, the SDL-equal path gl_frame_test holds to a plain blit, never sees
    // it, and the debug views stay what they say they are.
    gl::Uniform1i(cu_look_, look ? 1 : 0);
    if (look) {
        const auto loc = [&](const char* n) { return gl::GetUniformLocation(cells_program_, n); };
        send_material_look(cells_program_);
        gl::Uniform1fv(loc("u_reflect"), lit::MAX_TYPES, look_.reflect);
        gl::Uniform1fv(loc("u_spec"), lit::MAX_TYPES, look_.spec);
        gl::Uniform1fv(loc("u_depth"), lit::MAX_TYPES, look_.depth);
        gl::Uniform2i(loc("u_origin"), look_.origin_x, look_.origin_y);
        gl::Uniform1i(loc("u_step"), static_cast<int>(look_.step & 0x3FFFFFFFu));
        gl::ActiveTexture(GL_TEXTURE2);
        gl::BindTexture(GL_TEXTURE_2D, tiles_tex_ ? tiles_tex_ : white_);
        gl::ActiveTexture(GL_TEXTURE3);
        gl::BindTexture(GL_TEXTURE_2D, behind_tex_ ? behind_tex_ : white_);
    }
    gl::ActiveTexture(GL_TEXTURE0);

    // One quad, drawn now through the ordinary batch so the blend and the colour
    // texture are bound the way every blit binds them.
    const float x0 = static_cast<float>(d.x), y0 = static_cast<float>(d.y);
    const float x1 = static_cast<float>(d.x + d.w), y1 = static_cast<float>(d.y + d.h);
    const float c[8] = {x0, y0, x1, y0, x1, y1, x0, y1};
    static constexpr uint8_t OPAQUE_WHITE[4] = {255, 255, 255, 255};
    const gfx::Blend blend = cell_view_ == CellView::Raw ? gfx::Blend::None : t->blend;
    quad(t->id, blend, c, 0.0f, 0.0f, 1.0f, 1.0f, OPAQUE_WHITE);
    flush();
    gl::UseProgram(program_);
}

void GlCanvas::upload_cell_pack(const uint32_t* texels, int w, int h) {
    static constexpr uint32_t PAD = 20u << 16;  // cell_pack::PAD_TEXEL: Empty, 20 degrees
    if (!texels || w <= 0 || h <= 0) {
        texels = &PAD;
        w = h = 1;
    }
    flush();  // the batch may be about to draw with the old pack
    gl::BindTexture(GL_TEXTURE_2D, cell_tex_);
    gl::PixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    gl::PixelStorei(GL_UNPACK_ALIGNMENT, 4);
    if (w != cell_tex_w_ || h != cell_tex_h_) {
        // Reallocated only on a size change -- a mode change or a scene whose grid
        // is narrower than the view -- so a steady frame is one sub-image upload.
        gl::TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8UI, w, h, 0, GL_RGBA_INTEGER, GL_UNSIGNED_BYTE,
                       texels);
        gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        cell_tex_w_ = w;
        cell_tex_h_ = h;
    } else {
        gl::TexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA_INTEGER, GL_UNSIGNED_BYTE, texels);
    }
}

void GlCanvas::set_cell_look(const lit::CellLook& look) {
    look_ = look;
    body_look_sent_ = false;
    bool same = tiles_tex_ != 0;
    for (int i = 0; i < lit::MAX_TYPES; ++i) same = same && look_.texture[i] == tile_stems_[i];
    if (!same) load_material_tiles();
}

// One 64x64 tile per material, side by side, loaded only when the stems change
// (a scene or mood switch), never per frame. Stored as grey: the tile is a
// luminance detail and the albedo keeps every hue, so the shader reads red only.
// Each tile's mean is kept beside it so the shader can centre the detail on
// the tile's own average rather than on 0.5 -- a tile painted a little dark
// would otherwise darken the whole material, and albedo is the authority.
bool GlCanvas::load_material_tiles() {
    constexpr int TILE = 64;
    constexpr size_t ROW = static_cast<size_t>(TILE) * lit::MAX_TYPES;
    std::vector<uint32_t> atlas(ROW * TILE, 0xFF808080u);
    bool ok = true;
    for (int t = 0; t < lit::MAX_TYPES; ++t) {
        tile_stems_[t] = look_.texture[t];
        tile_on_[t] = false;
        tile_mean_[t] = 0.5f;
        if (look_.texture[t].empty()) continue;
        // The shader folder's sibling: assets/shaders/ -> assets/materials/.
        const std::string path = shader_dir_ + "/../materials/" + look_.texture[t] + ".bmp";
        SDL_Surface* raw = SDL_LoadBMP(path.c_str());
        SDL_Surface* s = raw ? SDL_ConvertSurfaceFormat(raw, SDL_PIXELFORMAT_ARGB8888, 0) : nullptr;
        if (raw) SDL_FreeSurface(raw);
        if (!s || s->w != TILE || s->h != TILE) {
            error_ = "material tile " + path + " is missing or not 64x64";
            if (s) SDL_FreeSurface(s);
            ok = false;
            continue;
        }
        double sum = 0.0;
        for (int y = 0; y < TILE; ++y) {
            const auto* row = reinterpret_cast<const uint32_t*>(
                static_cast<const uint8_t*>(s->pixels) + static_cast<ptrdiff_t>(y) * s->pitch);
            for (int x = 0; x < TILE; ++x) {
                const uint32_t p = row[x];
                const uint32_t grey = (((p >> 16) & 0xFFu) + ((p >> 8) & 0xFFu) + (p & 0xFFu)) / 3u;
                sum += grey;
                atlas[static_cast<size_t>(y) * ROW + static_cast<size_t>(t) * TILE +
                      static_cast<size_t>(x)] = 0xFF000000u | (grey << 16) | (grey << 8) | grey;
            }
        }
        SDL_FreeSurface(s);
        tile_mean_[t] = static_cast<float>(sum / (TILE * TILE * 255.0));
        tile_on_[t] = true;
    }
    flush();
    if (!tiles_tex_) gl::GenTextures(1, &tiles_tex_);
    gl::ActiveTexture(GL_TEXTURE2);
    gl::BindTexture(GL_TEXTURE_2D, tiles_tex_);
    gl::PixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    gl::PixelStorei(GL_UNPACK_ALIGNMENT, 4);
    gl::TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, TILE * lit::MAX_TYPES, TILE, 0, GL_BGRA,
                   GL_UNSIGNED_INT_8_8_8_8_REV, atlas.data());
    gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    gl::ActiveTexture(GL_TEXTURE0);
    return ok;
}

// pass_graph's "behind": the albedo as it stands when the cells are about to
// draw -- the backdrop layers and nothing of the world -- copied aside, because
// a shader cannot read the target it is drawing into. One framebuffer blit; the
// copy is (re)allocated only when the target's size changes.
void GlCanvas::copy_behind() {
    flush();
    if (behind_w_ != target_w_ || behind_h_ != target_h_ || !behind_fbo_) {
        if (!behind_tex_) gl::GenTextures(1, &behind_tex_);
        if (!behind_fbo_) gl::GenFramebuffers(1, &behind_fbo_);
        gl::BindTexture(GL_TEXTURE_2D, behind_tex_);
        gl::TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, target_w_, target_h_, 0, GL_BGRA,
                       GL_UNSIGNED_INT_8_8_8_8_REV, nullptr);
        gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        gl::BindFramebuffer(GL_FRAMEBUFFER, behind_fbo_);
        gl::FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, behind_tex_,
                                 0);
        behind_w_ = target_w_;
        behind_h_ = target_h_;
    }
    gl::BindFramebuffer(GL_READ_FRAMEBUFFER, fbo_);
    gl::BindFramebuffer(GL_DRAW_FRAMEBUFFER, behind_fbo_);
    gl::BlitFramebuffer(0, 0, target_w_, target_h_, 0, 0, target_w_, target_h_, GL_COLOR_BUFFER_BIT,
                        GL_NEAREST);
    gl::BindFramebuffer(GL_FRAMEBUFFER, fbo_);
    apply_draw_buffers();
}

void GlCanvas::present() {
    begin_frame();
    flush();
    int dw = 0, dh = 0;
    // The target is the drawable's size (begin_frame), so this is 1:1 except on
    // the frame the drawable changes size under it, which is stretched, nearest,
    // as SDL's renderer does.
    SDL_GL_GetDrawableSize(window_, &dw, &dh);
    gl::BindFramebuffer(GL_READ_FRAMEBUFFER, fbo_);
    gl::BindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    gl::Viewport(0, 0, dw, dh);
    gl::BlitFramebuffer(0, 0, target_w_, target_h_, 0, 0, dw, dh, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    SDL_GL_SwapWindow(window_);
    frame_open_ = false;
}

void GlCanvas::read_pixels(std::vector<uint32_t>& out) {
    begin_frame();
    flush();
    out.resize(static_cast<size_t>(target_w_) * target_h_);
    gl::BindFramebuffer(GL_READ_FRAMEBUFFER, fbo_);
    gl::PixelStorei(GL_PACK_ALIGNMENT, 4);
    gl::ReadPixels(0, 0, target_w_, target_h_, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, out.data());
    // GL's rows run bottom-up; a surface's run top-down.
    for (int y = 0; y < target_h_ / 2; ++y) {
        uint32_t* a = out.data() + static_cast<size_t>(y) * target_w_;
        uint32_t* b = out.data() + static_cast<size_t>(target_h_ - 1 - y) * target_w_;
        std::swap_ranges(a, a + target_w_, b);
    }
}

gfx::Texture GlCanvas::create_texture(int w, int h, gfx::Access access, gfx::Blend blend,
                                      gfx::Filter filter) {
    (void)access;  // GL has no static/streaming split for a plain texture
    if (w <= 0 || h <= 0) {
        error_ = "texture has no area";
        return gfx::Texture{};
    }
    flush();
    auto* t = new GlTexture;
    t->blend = blend;
    gl::GenTextures(1, &t->id);
    gl::BindTexture(GL_TEXTURE_2D, t->id);
    gl::TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV,
                   nullptr);
    const GLint f = filter == gfx::Filter::Linear ? GL_LINEAR : GL_NEAREST;
    gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, f);
    gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, f);
    gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    if (gl::GetError() != GL_NO_ERROR) {
        gl::DeleteTextures(1, &t->id);
        delete t;
        error_ = "glTexImage2D failed";
        return gfx::Texture{};
    }
    return gfx::Texture{t, w, h};
}

void GlCanvas::destroy_texture(gfx::Texture& tex) {
    if (GlTexture* t = tex_of(tex)) {
        flush();  // the batch may still name it
        gl::DeleteTextures(1, &t->id);
        delete t;
    }
    tex = gfx::Texture{};
}

void GlCanvas::update_texture(const gfx::Texture& tex, const gfx::Rect* rect, const void* pixels,
                              int pitch_bytes) {
    const GlTexture* t = tex_of(tex);
    if (!t) return;
    // The batch may have drawn this texture already this frame, with the old
    // pixels -- SDL's renderer flushes for the same reason.
    flush();
    const gfx::Rect r = rect ? *rect : gfx::Rect{0, 0, tex.w, tex.h};
    gl::BindTexture(GL_TEXTURE_2D, t->id);
    // Row length in pixels: uploads a window out of a wider buffer (the grid's
    // own pixels) with no copy, the same as SDL_UpdateTexture's pitch.
    gl::PixelStorei(GL_UNPACK_ROW_LENGTH, pitch_bytes / static_cast<int>(sizeof(uint32_t)));
    gl::PixelStorei(GL_UNPACK_ALIGNMENT, 4);
    gl::TexSubImage2D(GL_TEXTURE_2D, 0, r.x, r.y, r.w, r.h, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV,
                      pixels);
    gl::PixelStorei(GL_UNPACK_ROW_LENGTH, 0);
}

std::string GlCanvas::describe() const {
    const auto* ver =
        reinterpret_cast<const char*>(gl::GetString(GL_VERSION));  // NOLINT(*-reinterpret-cast)
    const auto* who =
        reinterpret_cast<const char*>(gl::GetString(GL_RENDERER));  // NOLINT(*-reinterpret-cast)
    return std::string(who ? who : "?") + ", GL " + (ver ? ver : "?");
}

} // namespace gpu
