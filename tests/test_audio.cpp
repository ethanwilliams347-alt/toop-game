// The mixer (audio/mixer.h), on buffers and with no device: that every sound is heard
// and ends, that no pile of them is too loud, and that silence is exactly silent.

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>
#include "audio/mixer.h"
#include "test_util.h"

namespace {

using audio::Bed;
using audio::Mixer;
using audio::Sound;

constexpr int ms(int n) { return Mixer::RATE / 1000 * n; }

std::vector<float> mixed(Mixer& m, int frames, int block = 512) {
    // Filled with a wrong answer, so that a sample left unwritten is seen.
    std::vector<float> out(static_cast<size_t>(frames) * 2, 9.0f);
    for (int at = 0; at < frames; at += block)
        m.mix(out.data() + static_cast<size_t>(at) * 2, std::min(block, frames - at));
    return out;
}

float loudest(const std::vector<float>& s) {
    float most = 0.0f;
    for (const float v : s) most = std::max(most, std::abs(v));
    return most;
}

// Root mean square of the stretch [from, to) of frames.
float level(const std::vector<float>& s, int from, int to) {
    double sum = 0.0;
    for (int i = from * 2; i < to * 2; ++i) {
        const double v = s[static_cast<size_t>(i)];
        sum += v * v;
    }
    return static_cast<float>(std::sqrt(sum / (2.0 * (to - from))));
}

bool all_finite(const std::vector<float>& s) {
    return std::all_of(s.begin(), s.end(), [](float v) { return std::isfinite(v); });
}

void every_sound() {
    bool heard = true, ends = true, finite = true, smooth = true;
    std::string who;
    for (int i = 1; i < static_cast<int>(Sound::Count); ++i) {
        const auto sound = static_cast<Sound>(i);
        const audio::Recipe& r = audio::recipe_of(sound);
        Mixer m;
        m.play({sound, 1.0f, 0.0f, 1.0f, 77});
        const int length = static_cast<int>(r.seconds * static_cast<float>(Mixer::RATE));
        const std::vector<float> s = mixed(m, length + ms(10));
        // Against the gain its row states: much under and the row is lying, much
        // over and the limiter is what sets its level.
        const bool ok = loudest(s) > 0.25f * r.gain && loudest(s) < 1.5f * r.gain;
        if (!ok) who += " " + std::to_string(i) + ":" + std::to_string(loudest(s) / r.gain);
        heard &= ok;
        ends &= m.voices() == 0 && level(s, length + ms(1), length + ms(10)) == 0.0f;
        finite &= all_finite(s);
        // No click at either end: it starts and finishes next to nothing.
        smooth &=
            std::abs(s[0]) < 0.02f && std::abs(s[static_cast<size_t>(length - 2) * 2]) < 0.002f;
    }
    check("every sound is about as loud as its row says", heard, who);
    check("...and is over when its row says", ends);
    check("...and is finite throughout", finite);
    check("...and starts and ends without a click", smooth);
}

void the_same_twice() {
    const auto render = [](int block) {
        Mixer m;
        m.set_bed(Bed::Rain, 0.6f);
        m.play({Sound::Splash, 0.8f, -0.4f, 1.1f, 5});
        m.play({Sound::Land, 1.0f, 0.2f, 0.9f, 6});
        return mixed(m, ms(600), block);
    };
    const std::vector<float> whole = render(512);
    check("the same plays are the same samples", whole == render(512));
    check("...whatever size the device asks in", whole == render(64) && whole == render(37));
}

void a_crowd() {
    Mixer m;
    for (uint32_t i = 0; i < 24; ++i) m.play({Sound::Land, 1.0f, 0.0f, 1.0f, i + 1});
    const std::vector<float> s = mixed(m, ms(600));
    check("two dozen landings at once stay under the ceiling",
          loudest(s) <= Mixer::CEILING * 1.0001f && loudest(s) > 0.5f * Mixer::CEILING,
          std::to_string(loudest(s)));

    Mixer full;
    for (uint32_t i = 0; i < 30; ++i) full.play({Sound::Land, 0.5f, 0.0f, 1.0f, i + 1});
    check("there are only so many voices", full.voices() == Mixer::VOICES);
    // Told apart by the side they are on: everything so far is in the middle.
    const auto right_share = [](Mixer m2) {
        const std::vector<float> b = mixed(m2, ms(50));
        double left = 0.0, right = 0.0;
        for (size_t i = 0; i < b.size(); i += 2) {
            left += static_cast<double>(std::abs(b[i]));
            right += static_cast<double>(std::abs(b[i + 1]));
        }
        return right / (left + right);
    };
    const double before = right_share(full);
    full.play({Sound::Land, 0.1f, 1.0f, 1.0f, 99});
    check("a quieter sound does not take a place", right_share(full) == before);
    full.play({Sound::Land, 1.0f, 1.0f, 1.0f, 99});
    check("...and a louder one does", right_share(full) > before);
    check("...without adding to them", full.voices() == Mixer::VOICES);
}

void sides() {
    const auto ears = [](float pan) {
        Mixer m;
        m.play({Sound::Goal, 1.0f, pan, 1.0f, 1});
        const std::vector<float> s = mixed(m, ms(200));
        float l = 0.0f, r = 0.0f;
        for (size_t i = 0; i < s.size(); i += 2) {
            l = std::max(l, std::abs(s[i]));
            r = std::max(r, std::abs(s[i + 1]));
        }
        return std::pair{l, r};
    };
    const auto [ll, lr] = ears(-1.0f);
    const auto [rl, rr] = ears(1.0f);
    const auto [ml, mr] = ears(0.0f);
    check("all the way left is only on the left", ll > 0.05f && lr < 1e-6f);
    check("...and right, on the right", rr > 0.05f && rl < 1e-6f);
    check("the middle is the same in both", std::abs(ml - mr) < 1e-4f);
    check("...and as loud in all as at the side", std::abs(std::hypot(ml, mr) - ll) < 0.01f * ll);
}

void silence() {
    Mixer fresh;
    check("nothing played is exact silence", loudest(mixed(fresh, ms(100))) == 0.0f);
    fresh.play({Sound::None, 1.0f});
    fresh.play({Sound::Land, 0.0f});
    check("no sound, and no gain, take no voice", fresh.voices() == 0);

    Mixer m;
    m.set_bed(Bed::Rain, 1.0f);
    m.set_master(0.0f);
    m.play({Sound::Died, 1.0f});
    const std::vector<float> s = mixed(m, ms(400));
    check("turned off, it glides down", level(s, ms(10), ms(60)) > 0.0f);
    check("...to exact silence", level(s, ms(101), ms(400)) == 0.0f);
    m.set_master(1.0f);
    check("...and comes back", loudest(mixed(m, ms(300))) > 0.0f);

    Mixer c;
    for (uint32_t i = 0; i < 8; ++i) c.play({Sound::Died, 1.0f, 0.0f, 1.0f, i + 1});
    mixed(c, ms(50));
    c.clear();
    const std::vector<float> after = mixed(c, ms(40));
    check("cleared, every sound is gone within a moment",
          c.voices() == 0 && level(after, ms(11), ms(40)) == 0.0f);
    check("...and not cut off", level(after, 0, ms(2)) > 0.0f);
}

void rain() {
    Mixer m;
    m.set_bed(Bed::Rain, 1.0f);
    const std::vector<float> up = mixed(m, ms(2000));
    const float early = level(up, ms(200), ms(400)), middle = level(up, ms(600), ms(800)),
                late = level(up, ms(1200), ms(1600)), later = level(up, ms(1600), ms(2000));
    check("rain comes up over a second", early < 0.5f * middle && middle < 0.9f * late);
    check("...and then holds", std::abs(late - later) < 0.1f * late);
    check("...a background and no more", late > 0.005f && late < 0.1f, std::to_string(late));
    m.clear();
    check("a cleared world's rain goes on", level(mixed(m, ms(100)), 0, ms(100)) > 0.5f * late);
    m.set_bed(Bed::Rain, 0.0f);
    const std::vector<float> down = mixed(m, ms(1200));
    check("...until it stops, exactly", level(down, ms(1001), ms(1200)) == 0.0f);
    check("rain alone is no voice", m.voices() == 0);

    float apart = 0.0f;
    for (size_t i = 0; i < up.size(); i += 2) apart = std::max(apart, std::abs(up[i] - up[i + 1]));
    check("the two ears hear different drops", apart > 0.01f);
}

}  // namespace

int main() {
    every_sound();
    the_same_twice();
    a_crowd();
    sides();
    silence();
    rain();
    return report();
}
