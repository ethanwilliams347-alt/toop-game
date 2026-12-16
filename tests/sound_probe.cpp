// What a session sounds like, with nobody playing it: a scene or a recording stepped
// by the game's own Session, its sounds chosen by the game's own Feedback and mixed by
// the game's own Mixer, into a WAV to listen to.
//
//     build/Release/sound_probe tests/fixtures/replay_tarn.rec tarn.wav
//     build/Release/sound_probe bg_tarn_noir rain.wav 300
//     build/Release/sound_probe all sounds.wav       every sound once, a second apart
//
// The third argument is how many steps, by default all of a recording and 300 of a
// scene. Prints how often each sound started and how loud the mix got; asserts nothing,
// because what it reports is a matter of taste. Run from the repo root.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

#include "audio/mixer.h"
#include "game/input_log.h"
#include "game/replay.h"
#include "game/session.h"
#include "present/feedback.h"

namespace {

constexpr int FRAMES_A_STEP = audio::Mixer::RATE / fx::STEPS_PER_SECOND;

constexpr std::array<const char*, static_cast<size_t>(audio::Sound::Count)> NAMES = {
    "none", "loose", "arrow hit", "arrow stick", "kill", "windup", "slam",   "hurt",
    "died", "dig",   "goal",      "loosen",      "land", "splash", "ignite", "douse"};

void run_on(audio::Mixer& m, std::vector<float>& out, int frames) {
    const size_t at = out.size();
    out.resize(at + static_cast<size_t>(frames) * 2);
    m.mix(out.data() + at, frames);
}

bool write_wav(const char* path, const std::vector<float>& samples) {
    std::FILE* f = std::fopen(path, "wb");
    if (!f) return false;
    const auto u32 = [f](uint32_t v) { std::fwrite(&v, 4, 1, f); };
    const auto u16 = [f](uint16_t v) { std::fwrite(&v, 2, 1, f); };
    const auto bytes = static_cast<uint32_t>(samples.size() * 2);
    std::fputs("RIFF", f);
    u32(36 + bytes);
    std::fputs("WAVEfmt ", f);
    u32(16);
    u16(1);  // PCM
    u16(2);
    u32(audio::Mixer::RATE);
    u32(audio::Mixer::RATE * 4);
    u16(4);
    u16(16);
    std::fputs("data", f);
    u32(bytes);
    for (const float s : samples) u16(static_cast<uint16_t>(std::lround(s * 32767.0f)));
    return std::fclose(f) == 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: sound_probe <scene|log.rec|all> <out.wav> [steps]\n");
        return 2;
    }
    const std::string source = argv[1];
    audio::Mixer mixer;
    std::vector<float> out;
    std::array<int, NAMES.size()> started{};
    std::array<float, NAMES.size()> loudest{};
    int most_voices = 0;

    if (source == "all") {
        for (size_t i = 1; i < NAMES.size(); ++i) {
            mixer.play({static_cast<audio::Sound>(i), 1.0f, 0.0f, 1.0f, 1});
            ++started[i];
            loudest[i] = 1.0f;
            run_on(mixer, out, audio::Mixer::RATE * 3 / 2);
        }
    } else {
        const bool is_log = source.size() > 4 && source.ends_with(".rec");
        std::string why;
        input_log::Log log;
        replay::World world;
        if ((is_log && !input_log::read(source.c_str(), log, &why)) ||
            !replay::load(is_log ? log.header.scene : source, "assets/", world, why)) {
            std::fprintf(stderr, "%s\n", why.c_str());
            return 1;
        }
        const auto session =
            std::make_unique<Session>(is_log ? log.header.seed : uint64_t{Grid::DEFAULT_SEED});
        if (!is_log) {
            session->start(world.size, world.def, world.loaded.scene, world.loaded.level);
        } else if (!replay::start(*session, world, log.header)) {
            std::fprintf(stderr, "scene '%s' no longer starts as it did when %s was recorded\n",
                         log.header.scene.c_str(), source.c_str());
            return 1;
        }

        const long all = is_log ? static_cast<long>(log.steps.size()) : 300;
        const long asked = argc > 3 ? std::strtol(argv[3], nullptr, 10) : all;
        const long steps = is_log ? std::min(asked, all) : asked;
        present::Feedback feedback;
        const Run& run = session->run();
        for (long i = 0; i < steps; ++i) {
            session->replay(is_log ? log.steps[static_cast<size_t>(i)] : Input{});
            feedback.step(run, static_cast<float>(run.player.center_x()),
                          static_cast<float>(run.player.center_y()));
            for (const audio::Play& p : feedback.heard()) {
                mixer.play(p);
                const auto s = static_cast<size_t>(p.sound);
                ++started[s];
                loudest[s] = std::max(loudest[s], p.gain);
            }
            mixer.set_bed(audio::Bed::Rain,
                          static_cast<float>(run.grid.environment().rain_percent) / 100.0f);
            most_voices = std::max(most_voices, mixer.voices());
            run_on(mixer, out, FRAMES_A_STEP);
        }
        run_on(mixer, out, audio::Mixer::RATE);  // let the last of it ring out
    }

    float peak = 0.0f;
    double sum = 0.0;
    for (const float s : out) {
        peak = std::max(peak, std::abs(s));
        sum += static_cast<double>(s) * static_cast<double>(s);
    }
    for (size_t i = 1; i < NAMES.size(); ++i)
        if (started[i] > 0)
            std::printf("  %-12s %4d   loudest %.2f\n", NAMES[i], started[i],
                        static_cast<double>(loudest[i]));
    std::printf("peak %.3f (ceiling %.1f), level %.4f, %d voices at most, %.1f s\n",
                static_cast<double>(peak), static_cast<double>(audio::Mixer::CEILING),
                std::sqrt(sum / static_cast<double>(std::max<size_t>(out.size(), 1))), most_voices,
                static_cast<double>(out.size()) / 2.0 / audio::Mixer::RATE);
    if (!write_wav(argv[2], out)) {
        std::fprintf(stderr, "could not write %s\n", argv[2]);
        return 1;
    }
    return 0;
}
