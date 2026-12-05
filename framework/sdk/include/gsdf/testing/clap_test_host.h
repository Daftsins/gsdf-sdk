// SPDX-License-Identifier: Apache-2.0
// A small in-process CLAP host, shared by every test that compiles a plugin's source into itself.
// Compile the plugin's source and tests/host/clap_test_host.cpp into one executable
// (gsdf_use_test_host(<target>) in GsdfSDKHelpers.cmake does the second). Shared file: no platform
// headers.
#pragma once

#include <clap/clap.h>

#include <cstdint>
#include <vector>

namespace gsdf::testing {

// A parameter change at a sample offset inside the block, in plain units (dB, Hz, ...).
struct ParamEvent {
  uint32_t offset;
  uint32_t index;
  double value;
};

// A raw MIDI message (status, data1, data2) at a sample offset inside the block, sent as CLAP_EVENT_MIDI on
// note port 0. The offsets of one call are in time order.
struct MidiEvent {
  uint32_t offset;
  uint8_t bytes[3];
};

class ClapTestHost {
 public:
  ClapTestHost();
  ~ClapTestHost();

  bool open();  // entry init, factory, create, init
  // Main thread, before activate(): the CLAP audio-ports-config extension's select(n), the main bus
  // width in channels (the SDK names each config by its channel count). False when the plugin refuses,
  // or has no such extension.
  bool selectChannels(uint32_t n);
  // Main thread, never inside process(): the audio-ports extension. Input ports of the plugin, and the
  // info of port `i` (false past the last).
  uint32_t inputPorts();
  bool inputPortInfo(uint32_t i, clap_audio_port_info_t* info);
  bool activate(double rate, uint32_t minFrames, uint32_t maxFrames);
  bool startProcessing();
  void stopProcessing();
  void reset();
  // The main in and out ports, `channels` wide. A plugin with a sidechain port gets it unrouted (see
  // below with key == nullptr), as a host with nothing patched there sends it. Never allocates (the
  // guard would blame the host for it).
  bool process(float* const* in, float* const* out, uint32_t channels, uint32_t frames,
               const ParamEvent* events, uint32_t nEvents);
  // As above, with a sidechain: `key` is `keyChannels` channels of `frames` samples on the second input
  // port. key == nullptr: that port arrives with channel_count 0 and null data, the way an unrouted
  // sidechain does.
  bool process(float* const* in, float* const* out, uint32_t channels, uint32_t frames,
               const ParamEvent* events, uint32_t nEvents, const float* const* key, uint32_t keyChannels);
  // As the first form, plus raw MIDI for a plugin with a note port, merged in time order with the param
  // events (a param event ahead of a note on the same sample). A plugin with no input audio port (an
  // instrument) is sent audio_inputs_count = 0; `in` is then unused and may be null.
  bool process(float* const* in, float* const* out, uint32_t channels, uint32_t frames,
               const ParamEvent* events, uint32_t nEvents, const MidiEvent* midi, uint32_t nMidi);
  double paramValue(uint32_t index);
  // Main thread, never inside process(). The latency the plugin reports now, in samples (CLAP latency
  // extension): a host compensates a track by exactly this much. 0 when the plugin has no extension.
  uint32_t latency();
  // Main thread, never inside process(). CLAP render extension: true = offline bounce quality
  // (CLAP_RENDER_OFFLINE), false = realtime. Returns false when the plugin refuses or has no extension.
  bool setOffline(bool offline);
  bool saveState(std::vector<uint8_t>& out);
  bool loadState(const std::vector<uint8_t>& in);
  void close();
  // The plugin instance, null before open() and after close(): lets a test that compiled the plugin source
  // reach gsdf::clapwrap::self(plugin), presetsOf(...) and the CLAP extensions.
  const clap_plugin_t* plugin() const;

  // Most events of ONE kind (parameter changes, or MIDI) one process() call carries; reserved before
  // startProcessing(). 1024 is `gsdf::MidiBuffer::kMaxEvents`, the most one block can carry into the DSP.
  static constexpr uint32_t kMaxEvents = 1024;
  // Most channels a process() call carries on one port. A fixed constant, not a template or constructor
  // value, so process() never allocates: 8 is gsdf::clapwrap::kMaxAudioChannels (clap_wrapper.h, "Fixed
  // capacities"), the width every wrapper's buffers are sized for, so no plugin can ask the host for more.
  // The header does not include the wrapper; clap_test_host_test.cpp static_asserts the two are equal.
  static constexpr uint32_t kMaxChannels = 8;

 struct Impl;

 private:
  Impl* impl_;
};

}  // namespace gsdf::testing
