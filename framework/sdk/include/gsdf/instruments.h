// SPDX-License-Identifier: Apache-2.0
// GSDF SDK: playable instruments, ready to drop into a plugin: a polyphonic saw-and-ladder synth and a
// polyphonic sampler.
//
// Both play notes through VoiceManager and renderVoices() (dsp.h) and apply a smoothed output level; a
// reductions of examples/synth and examples/sampler. Not included by dsp.h: include this header for them. "(example: ...)" in a comment names the
// function of examples/synth/plugin.cpp or examples/sampler/plugin.cpp the code was taken from.
#pragma once

#include <gsdf/audiofile.h>
#include <gsdf/dsp.h>
#include <gsdf/handover.h>
#include <gsdf/sampler.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace gsdf {
namespace detail {

namespace notevoices {

/// Hands a note player's notes to gsdf::renderVoices. Holds the empty note buffer for the no-notes form.
class NoteBus {
 public:
  /// Render `voices` over `out` (overwritten) with `notes` applied at their exact samples.
  template <class VoiceManagerType>
  void render(VoiceManagerType& voices, gsdf::AudioBlock<float>& out, const gsdf::MidiBuffer& notes) {
    gsdf::renderVoices(voices, out, notes);  // no per-note expression yet
  }
  /// Render what is still sounding: no notes.
  template <class VoiceManagerType>
  void render(VoiceManagerType& voices, gsdf::AudioBlock<float>& out) {
    render(voices, out, noNotes_);
  }

 private:
  gsdf::MidiBuffer noNotes_;  // never written
};

/// The output level, smoothed, applied to the whole block. `target` is the gain for this block.
/// Time constant 15 ms: the level smoother of the SDK synth and sampler examples
/// (examples/synth/plugin.cpp, examples/sampler/plugin.cpp: levelSm.setup(sr, 15.0f)).
inline constexpr float kLevelSmoothMs = 15.0f;
inline void applyLevel(gsdf::AudioBlock<float>& io, gsdf::Smooth& smooth, float target) {
  const size_t n = io.getNumSamples();
  const size_t channels = io.getNumChannels();
  for (size_t i = 0; i < n; ++i) {
    const float g = smooth.next(target);
    for (size_t c = 0; c < channels; ++c) io.getChannelPointer(c)[i] *= g;
  }
}

/// Play out the steal fades the voice manager still holds (at most gsdf::VoiceManager::kMaxStealFade
/// samples each) into scratch. After every voice has been killed, this leaves the manager with no
/// sound at all, so a reset is silent from its first sample. No allocation: the scratch is on the stack.
template <class VoiceManagerType>
inline void flushStealFades(VoiceManagerType& voices) {
  constexpr int kStretch = 128;  // as renderVoices' own stretch
  float l[kStretch], r[kStretch];
  for (int done = 0; done < VoiceManagerType::kMaxStealFade; done += kStretch) {
    for (int k = 0; k < kStretch; ++k) l[k] = r[k] = 0.0f;
    voices.renderBlock(l, r, kStretch);
  }
}


}  // namespace notevoices

// One voice. A stereo voice (render(float&, float&)), so the voice manager's 2 ms steal fade applies.
struct SawLadderVoice {
  gsdf::Oscillator osc;
  gsdf::ADSR env;
  gsdf::LadderFilter filter;

  void setSampleRate(float sr) {
    sampleRate_ = sr;
    osc.setSampleRate(sr);
    env.setSampleRate(sr);
    filter.setSampleRate(sr);
    filter.reset();
  }
  void setTone(float cutoffHz, float resonance) { filter.set(cutoffHz, resonance); }
  void setEnvelope(float attack, float decay, float sustain, float release) {
    gsdf::ADSR::Parameters p;
    p.attack = attack;
    p.decay = decay;
    p.sustain = sustain;
    p.release = release;
    env.setParameters(p);
  }

  void noteOn(int note, float vel) {
    velocity_ = vel;
    bend_ = 0.0f;  // the manager sets the channel's wheel right after this (VoiceManager::start)
    // A voice that had fallen silent restarts its envelope from zero (examples/sampler/plugin.cpp,
    // Voice::noteOn); a voice still sounding retriggers from where it is.
    if (!isActive()) env.reset();
    note_ = (float) note;
    retune();
    osc.reset();
    filter.reset();
    env.noteOn();
  }
  void noteOff() { env.noteOff(); }
  // Silent now, with no release: what a reset and All Sound Off mean (example: Voice::kill).
  void kill() {
    env.reset();
    filter.reset();
  }
  bool isActive() const { return env.isActive(); }

  // The pitch wheel, in semitones, from the voice manager (VoiceManager::pitchBend).
  void setPitchBend(float semitones) { bend_ = semitones; }
  // The mod wheel: vibrato up to half a semitone either way at 5.5 Hz (example: Voice::setModWheel).
  void setModWheel(float value) { vibratoDepth_ = kVibratoSemitones * value; }

  void render(float& left, float& right) {
    float note = note_ + bend_;
    if (vibratoDepth_ > 0.0f) {
      vibratoPhase_ += kVibratoHz / sampleRate_;
      if (vibratoPhase_ >= 1.0f) vibratoPhase_ -= 1.0f;
      note += vibratoDepth_ * std::sin(kTwoPi * vibratoPhase_);
    }
    // The frequency only when the pitch moved: a steady note costs nothing (example).
    if (note != lastNote_) retuneTo(note);
    // One envelope step per frame, not per channel (examples/sampler: beginFrame).
    const float s = filter.process(osc.saw()) * env.getNextSample() * velocity_;
    left = s * kCentre;
    right = s * kCentre;
  }

 private:
  // Vibrato depth at a full wheel and its rate: examples/synth/plugin.cpp, Voice::setModWheel and render.
  static constexpr float kVibratoSemitones = 0.5f, kVibratoHz = 5.5f;
  // cos(pi/4): the equal-power centre of the pan law (example: placeInField, pan 0).
  static constexpr float kCentre = 0.70710678f;
  static constexpr float kTwoPi = 6.2831853f;  // example: Voice::render

  void retune() { retuneTo(note_ + bend_); }
  void retuneTo(float note) {
    lastNote_ = note;
    osc.setFreq(440.0f * std::exp2((note - 69.0f) / 12.0f));  // A4 = 440 Hz, MIDI note 69 (example: retune)
  }

  float note_ = 60.0f, bend_ = 0.0f, lastNote_ = -1000.0f, velocity_ = 1.0f, sampleRate_ = 48000.0f;
  float vibratoPhase_ = 0.0f, vibratoDepth_ = 0.0f;
};
// One voice: a sample reader with an envelope over it. A stereo voice (render(float&, float&)), so the
// voice manager's steal fade applies.
struct PolySamplerVoice {
  gsdf::SampleVoice player;
  gsdf::ADSR env;

  void setSampleRate(float sr) {
    player.setSampleRate((double) sr);
    env.setSampleRate(sr);
  }
  void setSample(const gsdf::SampleData* data) {
    data_ = data;
    player.setSample(data);
  }
  void setEnvelope(float attack, float release) {
    gsdf::ADSR::Parameters p;
    p.attack = attack;
    p.decay = kDecay;
    p.sustain = kSustain;
    p.release = release;
    env.setParameters(p);
  }
  // The pitch offset is two things added, held apart: the tune row (the same for every voice) and
  // this note's own bend. Either may move without taking the other with it (example: setTune/setBend).
  void setTune(float semitones) {
    tune_ = semitones;
    player.setPitchOffset(tune_ + bend_);
  }
  void setPitchBend(float semitones) {
    bend_ = semitones;
    player.setPitchOffset(tune_ + bend_);
  }

  void noteOn(int note, float velocity) {
    // A reused voice forgets the previous note's bend (example: Voice::noteOn).
    bend_ = 0.0f;
    player.setPitchOffset(tune_);
    // A voice that had fallen silent restarts its envelope from zero: a one-shot that ends while its key
    // is held frees the voice with the envelope still at its sustain (example: Voice::noteOn).
    if (!isActive()) env.reset();
    velocity_ = velocity;
    player.noteOn(note);
    env.noteOn();
  }
  void noteOff() {
    player.noteOff();  // stop looping, let the recording's own tail run
    env.noteOff();
  }
  // Silence now, with no release: for when the memory under the voice is about to change.
  void kill() {
    player.stop();
    env.reset();
  }
  // Active while both still have something to say (example: Voice::isActive).
  bool isActive() const { return env.isActive() && player.isActive(); }

  // One envelope step per frame, before its channels are read: a mono sample is read twice a frame,
  // and a step per read ran the envelope at twice its time (example: beginFrame).
  void render(float& left, float& right) {
    const float gain = env.getNextSample() * velocity_;
    const bool stereo = data_ && data_->numChannels > 1;
    left = player.renderChannel(0) * gain;
    right = player.renderChannel(stereo ? 1 : 0) * gain;
    player.advance();
  }

 private:
  // Decay 0.05 s to a sustain of 1: a sampler sustains at full, the recording has its own shape
  // (example: Voice::setEnvelope).
  static constexpr float kDecay = 0.05f, kSustain = 1.0f;
  const gsdf::SampleData* data_ = nullptr;
  float velocity_ = 1.0f, tune_ = 0.0f, bend_ = 0.0f;  // semitones: the tune row, and this note's bend
};

// A sample and the memory behind it, owned as ONE object, so handing the audio thread a different one
// is a single pointer swap (example: GsdfDsp::Bank).
struct PolySamplerBank {
  std::vector<float> storage;
  // The built-in tone's samples, in place of `storage`: the same in every instance, made once and shared
  // read-only (buildDemoBank).
  std::shared_ptr<const std::vector<float>> shared;
  gsdf::SampleData data;
  std::string path;      // empty means the built-in tone

  // Point `data` at the samples. After ANY change to the storage: a stale pointer is a crash.
  void bind() {
    const std::vector<float>& samples = shared ? *shared : storage;
    data.interleaved = samples.data();
    data.numFrames = data.numChannels > 0 ? samples.size() / data.numChannels : 0;
    data.looping = data.loopEnd > data.loopStart && data.loopEnd <= data.numFrames;
  }
};

}  // namespace detail

/** A polyphonic saw synth: a ladder filter and an envelope per voice, played by notes. A reduction of
 *  examples/synth: the same voice (saw -> ladder filter -> ADSR x velocity, centred equal power) and the
 *  same VoiceManager, without its modes, glide, spread and modulation matrix.
 *
 *  Call set() with the values for the next block, then process(). A value reaches the voices only when
 *  it moved. prepare() allocates nothing but is not for the audio thread; the rest is [audio-thread]. */
class SawLadderSynth {
public:
  /** The most voices a player may ask for: an MPE zone has 15 member channels, one note each (the MIDI
   *  Polyphonic Expression specification), plus one, so an expressive player never steals early. */
  static constexpr int kMaxVoices = 16;

  /** The controls. Each default is the row it was (examples/synth/plugin.cpp kParamTable unless
   *  noted): voices 1..16 per kMaxVoices, default 8; attack 0.001..2 s, 0.01; decay 0.001..4 s, 0.15 (the
   *  example's fixed 0.15 s, here a control); sustain 0..1, 0.75 (the example's fixed 0.75, here a
   *  control); release 0.01..4 s, 0.3; cutoff 80..16000 Hz, 4000 (skewed so 1 kHz is the middle of the
   *  knob: skewForCentre(80, 16000, 1000)); resonance 0..0.95, 0.2; bend range 1..24 st, 2; level
   *  -40..6 dB, -12. */
  struct Settings {
    float voices = 8.0f;
    float attack = 0.01f;
    float decay = 0.15f;
    float sustain = 0.75f;
    float release = 0.3f;
    float cutoffHz = 4000.0f;
    float resonance = 0.2f;
    float bendRange = 2.0f;
    float levelDb = -12.0f;
  };

  SawLadderSynth() { std::fill(last_, last_ + kNumParams, std::numeric_limits<float>::quiet_NaN()); }

  /** Prepares at the defaults of Settings. An overload, not a default argument: a nested struct's member
   *  initialisers cannot be used in a default argument inside its own enclosing class. */
  void prepare(const ProcessSpec& spec) { prepare(spec, Settings{}); }

  /** Silences every voice, sizes them for the rate and starts at `start` (a level that glides from
   *  nowhere would be audible, so the level begins there). */
  void prepare(const ProcessSpec& spec, const Settings& start) {
    const float sr = (float) spec.sampleRate;
    // Every voice silenced, not left to finish: a reset promises the host that no note it started is
    // still sounding (examples/synth: prepare), and a changed rate would leave a held note at the wrong pitch.
    for (int i = 0; i < kMaxVoices; ++i) {
      voices_.voice(i).kill();
      voices_.voice(i).setSampleRate(sr);
    }
    voices_.allNotesOff();
    voices_.setSampleRate(spec.sampleRate);  // the steal fade's 2 ms
    voices_.pitchBend(0.0f);                 // a prepared player starts with its wheels at rest
    voices_.modWheel(0.0f);
    detail::notevoices::flushStealFades(voices_);
    std::fill(last_, last_ + kNumParams, std::numeric_limits<float>::quiet_NaN());
    store(start);
    apply(p_);
    level_.setup(sr, detail::notevoices::kLevelSmoothMs);
    level_.snap(dbToGain(p_[kLevel]));  // there is no earlier level to glide from
  }

  /** The values the next process() reads. */
  void set(const Settings& s) { store(s); }

  /** Renders `out` (overwritten) with `notes` at their exact samples. */
  void process(AudioBlock<float>& out, const MidiBuffer& notes) {
    apply(p_);
    bus_.render(voices_, out, notes);
    detail::notevoices::applyLevel(out, level_, dbToGain(p_[kLevel]));
  }

  /** Renders what is still sounding: no notes. */
  void process(AudioBlock<float>& out) {
    apply(p_);
    bus_.render(voices_, out);
    detail::notevoices::applyLevel(out, level_, dbToGain(p_[kLevel]));
  }

  void reset() {
    for (int i = 0; i < kMaxVoices; ++i) voices_.voice(i).kill();
    voices_.allNotesOff();
    detail::notevoices::flushStealFades(voices_);
  }

  int latencySamples() const { return 0; }

  int activeVoices() const { return voices_.activeVoices(); }

private:
  enum Row { kVoices, kAttack, kDecay, kSustain, kRelease, kCutoff, kResonance, kBendRange, kLevel, kNumParams };

  void store(const Settings& s) {
    p_[kVoices] = s.voices;
    p_[kAttack] = s.attack;
    p_[kDecay] = s.decay;
    p_[kSustain] = s.sustain;
    p_[kRelease] = s.release;
    p_[kCutoff] = s.cutoffHz;
    p_[kResonance] = s.resonance;
    p_[kBendRange] = s.bendRange;
    p_[kLevel] = s.levelDb;
  }

  // A row reaches the voices only when its value moved, never every block (SDK rule).
  void apply(const float* p) {
    if (moved(p, kCutoff) || moved(p, kResonance))
      for (int i = 0; i < kMaxVoices; ++i) voices_.voice(i).setTone(p[kCutoff], p[kResonance]);
    if (moved(p, kAttack) || moved(p, kDecay) || moved(p, kSustain) || moved(p, kRelease))
      for (int i = 0; i < kMaxVoices; ++i)
        voices_.voice(i).setEnvelope(p[kAttack], p[kDecay], p[kSustain], p[kRelease]);
    if (moved(p, kVoices)) voices_.setPolyphony((int) std::lround(p[kVoices]));
    if (moved(p, kBendRange)) voices_.setPitchBendRange(p[kBendRange]);
    for (int i = 0; i < kNumParams; ++i) last_[i] = p[i];
  }
  bool moved(const float* p, int row) const { return p[row] != last_[row]; }

  VoiceManager<detail::SawLadderVoice, kMaxVoices> voices_;
  Smooth level_;
  detail::notevoices::NoteBus bus_;
  float p_[kNumParams] = {};
  float last_[kNumParams];
};

/** A polyphonic sampler: plays a sample on notes, with an envelope. Plays a built-in tone until it is given
 *  a file. A reduction of examples/sampler, keeping its handover exactly: a file is read on the main thread
 *  into a bank and published through one atomic pointer (Handover); the audio thread takes it at the top of
 *  a block and retires the bank it was playing; every delete happens on the main thread.
 *
 *  Call set() with the values for the next block, then process(). Methods marked [main thread] are for the
 *  thread that is not the audio thread. */
class PolySampler {
 public:
  // Same ceiling as SawLadderSynth: an MPE zone has 15 member channels, plus one (MPE specification).
  static constexpr int kMaxVoices = 16;
  // A loaded file sounds middle C: "an unknown recording is assumed to sound middle C"
  // (examples/sampler/plugin.cpp, kFileRootNote).
  static constexpr int kFileRootNote = 60;

  /** The controls. Defaults are the rows of examples/sampler/plugin.cpp kParamTable: attack 0.001..2 s,
   *  0.005; release 0.01..4 s, 0.4; tune -24..24 st, 0; voices 1..16, 8 and bend range 1..24 st, 2 as in
   *  SawLadderSynth; the example's level runs -40..12 dB, here -60..12, default 0. */
  struct Settings {
    float voices = 8.0f;
    float attack = 0.005f;
    float release = 0.4f;
    float tune = 0.0f;
    float bendRange = 2.0f;
    float levelDb = 0.0f;
  };

  // The built-in tone is built at CONSTRUCTION, not at prepare(): state that changes with WHEN it was
  // asked for is state a host cannot trust (example: GsdfDsp::GsdfDsp).
  PolySampler() {
    std::fill(last_, last_ + kNumParams, std::numeric_limits<float>::quiet_NaN());
    latest_ = buildDemoBank();
    playing_ = latest_;
    for (int i = 0; i < kMaxVoices; ++i) voices_.voice(i).setSample(&playing_->data);
  }
  ~PolySampler() {
    collectRetired();
    delete handover_.withdraw();
    delete playing_;
  }
  // Three raw owners is one too many to let the compiler copy.
  PolySampler(const PolySampler&) = delete;
  PolySampler& operator=(const PolySampler&) = delete;

  /** Prepares at the defaults of Settings. An overload, not a default argument: a nested struct's member
   *  initialisers cannot be used in a default argument inside its own enclosing class. */
  void prepare(const ProcessSpec& spec) { prepare(spec, Settings{}); }

  /** Silences every voice, sizes them for the rate and starts at `start`. Not for the audio thread. */
  void prepare(const ProcessSpec& spec, const Settings& start) {
    const float sr = (float) spec.sampleRate;
    // Every voice silenced, as in the synth (examples/sampler: prepare): a looped note kept was a note no
    // note-off would ever end.
    for (int i = 0; i < kMaxVoices; ++i) {
      voices_.voice(i).kill();
      voices_.voice(i).setSampleRate(sr);
    }
    voices_.allNotesOff();
    voices_.setSampleRate(spec.sampleRate);
    voices_.pitchBend(0.0f);
    detail::notevoices::flushStealFades(voices_);
    std::fill(last_, last_ + kNumParams, std::numeric_limits<float>::quiet_NaN());
    store(start);
    apply(p_);
    level_.setup(sr, detail::notevoices::kLevelSmoothMs);
    level_.snap(dbToGain(p_[kLevel]));
  }

  /** The values the next process() reads. */
  void set(const Settings& s) { store(s); }

  /** Renders `out` (overwritten) with `notes` at their exact samples. */
  void process(AudioBlock<float>& out, const MidiBuffer& notes) {
    takePending();
    apply(p_);
    bus_.render(voices_, out, notes);
    detail::notevoices::applyLevel(out, level_, dbToGain(p_[kLevel]));
  }

  /** Renders what is still sounding: no notes. */
  void process(AudioBlock<float>& io) {
    takePending();  // a file loaded since the last block lands here, safely
    apply(p_);
    bus_.render(voices_, io);
    detail::notevoices::applyLevel(io, level_, dbToGain(p_[kLevel]));
  }

  void reset() {
    for (int i = 0; i < kMaxVoices; ++i) voices_.voice(i).kill();
    voices_.allNotesOff();
    detail::notevoices::flushStealFades(voices_);
  }

  int latencySamples() const { return 0; }

  int activeVoices() const { return voices_.activeVoices(); }

  // [main thread] Read a file and hand it to the audio thread. False, and nothing changed, when the file
  // cannot be read or holds no audio. Samples are kept as recorded; SampleVoice corrects for the file's
  // rate itself (example: loadSample).
  bool loadFile(const char* path) {
    gsdf::WavData file;
    if (!path || !path[0] || !gsdf::readAudioFile(path, &file) || file.samples.empty()) return false;
    auto* b = new detail::PolySamplerBank;
    b->storage = std::move(file.samples);
    b->data.sampleRate = (double) file.sampleRate;
    b->data.numChannels = file.numChannels;
    b->data.rootNote = kFileRootNote;
    b->data.tuningCents = 0.0f;
    b->data.loopStart = 0;  // a loaded file is a one-shot until told otherwise
    b->data.loopEnd = 0;
    b->path = path;
    b->bind();
    publish(b);
    return true;
  }

  // [main thread] The path of the bank last handed over, "" for the built-in tone. Reads the main
  // thread's own view, never `playing_`, which belongs to the audio thread.
  std::string filePath() const { return latest_->path; }

  // [main thread] Back to the built-in tone, handed over the same way as a file.
  void clearFile() { publish(buildDemoBank()); }

 private:
  using Bank = detail::PolySamplerBank;

  enum Row { kVoices, kAttack, kRelease, kTune, kBendRange, kLevel, kNumParams };

  void store(const Settings& s) {
    p_[kVoices] = s.voices;
    p_[kAttack] = s.attack;
    p_[kRelease] = s.release;
    p_[kTune] = s.tune;
    p_[kBendRange] = s.bendRange;
    p_[kLevel] = s.levelDb;
  }

  // The built-in tone: a harmonic tone with an attack, a sustain loop and a release tail. All numbers are
  // examples/sampler/plugin.cpp, buildDemoBank: 441 Hz (exactly 100 samples a cycle at 44.1 kHz, so the
  // loop joins seamlessly), 6 harmonics at 1/h^2, a 10-cycle attack, a loop from cycle 10 to cycle 30,
  // root note 69 with a tuning of -3.93 cents (441 Hz is that far sharp of A440), 1.2 s at 44.1 kHz.
  static Bank* buildDemoBank() {
    const double rate = 44100.0;
    const double f0 = 441.0;
    const size_t cycle = 100;
    const size_t loopBegin = cycle * 10;
    const size_t loopFinish = cycle * 30;
    const size_t frames = (size_t) (rate * 1.2);
    auto* b = new Bank;
    {
      // Rendered once and shared by every bank that plays it; held weakly, deleted on the main thread
      // like every bank. The lock is for two hosts' threads making instances at once; the audio thread
      // never comes here (example).
      static std::mutex lock;
      static std::weak_ptr<const std::vector<float>> made;
      std::lock_guard<std::mutex> hold(lock);
      b->shared = made.lock();
      if (!b->shared) {
        std::vector<float> samples(frames, 0.0f);
        for (size_t i = 0; i < frames; ++i) {
          const double t = (double) i / rate;
          double v = 0.0;
          for (int h = 1; h <= 6; ++h) v += std::sin(2.0 * 3.14159265358979 * f0 * (double) h * t) / (double) (h * h);
          double amplitude = 1.0;
          if (i < loopBegin) amplitude = (double) i / (double) loopBegin;  // attack
          else if (i > loopFinish) amplitude = std::exp(-3.0 * (t - (double) loopFinish / rate));
          samples[i] = (float) (v * amplitude * 0.5);
        }
        b->shared = std::make_shared<const std::vector<float>>(std::move(samples));
        made = b->shared;
      }
    }
    b->data.sampleRate = rate;
    b->data.numChannels = 1;
    b->data.rootNote = 69;
    b->data.tuningCents = -3.93f;
    b->data.loopStart = loopBegin;
    b->data.loopEnd = loopFinish;
    b->bind();
    return b;
  }

  // [main thread] Hand a bank to the audio thread.
  void publish(Bank* b) {
    collectRetired();
    // A bank the audio thread never got round to is superseded, and safe to free because nobody but
    // this thread has seen it.
    delete handover_.publish(b);
    latest_ = b;
  }

  // [main thread] Free what the audio thread has finished with.
  void collectRetired() {
    while (Bank* b = handover_.collect()) delete b;
  }

  // [audio thread] Switch to a newly published bank, if there is one. Only exchanges pointers.
  void takePending() {
    Bank* b = handover_.take();
    if (!b) return;
    voices_.allNotesOff();
    for (int i = 0; i < kMaxVoices; ++i) {
      // Every voice is at a position that means nothing in the new memory: stopped, not released.
      voices_.voice(i).kill();
      voices_.voice(i).setSample(&b->data);  // an in-memory sample allocates nothing
    }
    Bank* old = playing_;
    playing_ = b;
    handover_.retire(old);  // back to the main thread, which frees it (gsdf::Handover)
  }

  // A row reaches the voices only when its value moved, never every block (SDK rule).
  void apply(const float* p) {
    if (moved(p, kAttack) || moved(p, kRelease))
      for (int i = 0; i < kMaxVoices; ++i) voices_.voice(i).setEnvelope(p[kAttack], p[kRelease]);
    if (moved(p, kTune))
      for (int i = 0; i < kMaxVoices; ++i) voices_.voice(i).setTune(p[kTune]);
    if (moved(p, kVoices)) voices_.setPolyphony((int) std::lround(p[kVoices]));
    if (moved(p, kBendRange)) voices_.setPitchBendRange(p[kBendRange]);
    for (int i = 0; i < kNumParams; ++i) last_[i] = p[i];
  }
  bool moved(const float* p, int row) const { return p[row] != last_[row]; }

  VoiceManager<detail::PolySamplerVoice, kMaxVoices> voices_;
  gsdf::Smooth level_;
  detail::notevoices::NoteBus bus_;
  float p_[kNumParams] = {};
  float last_[kNumParams];

  // The handover is gsdf::Handover (gsdf/handover.h). Main thread: builds a Bank, publishes it, frees
  // whatever the audio thread retired. Audio thread: takes the published bank at the top of a block and
  // retires the bank it was playing. `latest_` is the main thread's own view of what it last published.
  Bank* playing_ = nullptr;  // [audio thread]
  gsdf::Handover<Bank> handover_;
  Bank* latest_ = nullptr;               // [main thread]
};

}  // namespace gsdf
