// Writes tests/instrument/fixtures/test_phrase.mid, the phrase every instrument test plays.
//
//   make_test_midi <output.mid>
//
// Run ONCE by hand (cmake --build build --target make_test_midi, then run it); the output is committed and
// is fixed from now on, so a later edit to this tool cannot move the test. It is never run by the build.
// The file has no names in it: no track name, no text.
//
// 480 ticks per quarter note, 120 BPM (the SMF default: no tempo event, so 1 tick = 1/960 s), one track,
// channel 1. Every item below is a thing the instrument must get right; the last note-off is at 6.0 s.
//
//   1. a held C-E-G chord (0 - 1.5 s): the steady section the click check measures against, and the case
//      where three voices must sum without anything cutting;
//   2. a fast run of 12 notes 29 ticks (30.2 ms) apart, each held 0.5 s: more notes than the 8 voices, so 4
//      are stolen, and each steal must fade, not cut;
//   3. a note-off and a note-on of the SAME key on the same tick (note-off first, as a keyboard does
//      when a key is re-struck): the new note must sound and the old one must not cut it;
//   4. sustain pedal: CC64 down, a note on and off, CC64 up: the note keeps sounding while the pedal is
//      down and releases when it comes up;
//   5. notes that land exactly on a block edge at 48 kHz for blocks of 37 and 8192 frames (the ticks are
//      computed below from the rate, the tempo and the block size, never typed): a note-on at a block's
//      first sample is the sample-exact case;
//   6. a held A4 with a pitch-bend sweep 8192 -> 16383 -> 0 -> 8192 (centre, full up, full down, centre);
//   7. a CC1 (mod wheel) sweep 0 -> 127 -> 0, over the same stretch as the bend;
//   8. the last note-off at 6.0 s (tick 5760), after which everything must fall silent.
#include <gsdf/midi_file.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <numeric>

namespace {
using gsdf::MidiMessage;

constexpr uint16_t kTicksPerQuarter = 480;  // the SMF default
constexpr double kBpm = 120.0;              // the SMF default tempo when a file names none
constexpr int kChannel = 0;                 // channel 1
constexpr int kVelocity = 100;              // a firm key; every note the same so the steps are comparable

gsdf::MidiTrack track;

void add(uint32_t tick, const MidiMessage& m) { track.events.push_back({tick, m}); }
void on(uint32_t tick, int note) { add(tick, MidiMessage::noteOn(kChannel, note, kVelocity)); }
void off(uint32_t tick, int note) { add(tick, MidiMessage::noteOff(kChannel, note)); }

// Samples in one tick at `rate`: rate * 60 / (bpm * ticks per quarter).
constexpr double samplesPerTick(double rate) { return rate * 60.0 / (kBpm * kTicksPerQuarter); }

// The first tick at or after `from` whose sample position at `rate` is a whole multiple of `block`: the tick
// must be a multiple of block / gcd(block, samplesPerTick). Needs a whole number of samples per tick.
uint32_t blockEdgeTick(uint32_t from, uint32_t block, double rate) {
  const uint32_t spt = (uint32_t) samplesPerTick(rate);
  const uint32_t step = block / std::gcd(block, spt);
  return ((from + step - 1) / step) * step;
}
}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) { std::fprintf(stderr, "usage: make_test_midi <output.mid>\n"); return 2; }
  constexpr double kEdgeRate = 48000.0;  // the rate the block-edge notes are exact at (44.1 kHz has 45.9375 samples a tick)

  // 1. the chord, 0 to 1.5 s (1440 ticks)
  for (int n : {60, 64, 67}) on(0, n);
  for (int n : {60, 64, 67}) off(1440, n);

  // 2. the run: 12 notes from tick 1536 (1.6 s), 29 ticks apart, each held 480 ticks (0.5 s)
  for (int i = 0; i < 12; ++i) {
    on(1536 + 29 * i, 48 + 2 * i);
    off(1536 + 29 * i + 480, 48 + 2 * i);
  }

  // 3. the same key off and on at one tick: 2.5 s on, 2640 off and on again, 2880 off
  on(2400, 60);
  off(2640, 60);
  on(2640, 60);
  off(2880, 60);

  // 4. sustain pedal: down at 3000, note 62 on at 3000 and off at 3200 (held by the pedal), up at 3500
  add(2990, MidiMessage::controlChange(kChannel, 64, 127));
  on(3000, 62);
  off(3200, 62);
  add(3500, MidiMessage::controlChange(kChannel, 64, 0));

  // 5. block edges at 48 kHz: a note-on at a multiple of 37 frames and one at a multiple of 8192
  const uint32_t edge37 = blockEdgeTick(3700, 37, kEdgeRate), edge8192 = blockEdgeTick(4096, 8192, kEdgeRate);
  on(edge37, 72);
  off(edge37 + 37 * 7, 72);
  on(edge8192, 76);
  off(edge8192 + 240, 76);

  // 6, 7. A4 held from tick 4400 to the last note-off at 5760 (6.0 s); from 4480 the bend and the mod wheel
  // sweep every 4 ticks (4.2 ms): the bend 8192 -> 16383 -> 0 -> 8192 in 3 x 64 steps, the wheel 0 -> 127 -> 0 in 2 x 64.
  on(4400, 69);
  const uint32_t sweep = 4480, every = 4;
  for (int i = 0; i < 192; ++i) {
    const int seg = i / 64, k = i % 64 + 1;
    const int from[3] = {8192, 16383, 0}, to[3] = {16383, 0, 8192};
    const int v = from[seg] + (int) ((long long) (to[seg] - from[seg]) * k / 64);
    add(sweep + every * (uint32_t) i, MidiMessage::pitchBend(kChannel, v));
  }
  for (int i = 0; i < 128; ++i) {
    const int k = i % 64 + 1;
    const int v = i < 64 ? k * 127 / 64 : 127 - k * 127 / 64;
    add(sweep + every * (uint32_t) i, MidiMessage::controlChange(kChannel, 1, v));
  }
  add(sweep + every * 128, MidiMessage::controlChange(kChannel, 1, 0));

  // 8. the last note-off, 6.0 s
  off(5760, 69);

  // Tick order; events on one tick keep the order they were added in (the note-off before the note-on of 3).
  std::stable_sort(track.events.begin(), track.events.end(),
                   [](const gsdf::MidiFileEvent& a, const gsdf::MidiFileEvent& b) { return a.tick < b.tick; });
  gsdf::MidiFileData file;
  file.ticksPerQuarter = kTicksPerQuarter;
  file.tracks.push_back(track);
  if (!gsdf::writeMidiFile(argv[1], file)) { std::fprintf(stderr, "cannot write %s\n", argv[1]); return 1; }
  std::printf("%s: %zu events, block-edge ticks %u (37) and %u (8192)\n", argv[1], track.events.size(), edge37, edge8192);
  return 0;
}
