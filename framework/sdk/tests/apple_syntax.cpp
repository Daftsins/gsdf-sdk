// SPDX-License-Identifier: Apache-2.0
// Compile the macOS device backends. Nothing here runs.
//
// audio_coreaudio.h, audio_coreaudio_input.h and the CoreMIDI branch of
// midi_input.h are ~600 lines that no compiler had ever read -- including the
// HAL device enumeration written blind, and the CoreMIDI SysEx path.
//
// See au_shim/README.md for what a green run proves: internal consistency,
// not ABI correctness.
// audio_ring.h first, exactly as audio_input.h supplies it to whichever
// backend it selects. Neither the WASAPI nor the CoreAudio input header
// includes it themselves -- that is the project's convention, and this TU
// follows it rather than changing production code to suit a test.
#include <gsdf/audio_ring.h>

#include <gsdf/audio_coreaudio.h>
#include <gsdf/audio_coreaudio_input.h>
#include <gsdf/midi_input.h>
// And the CoreMIDI output, whose platform selection now yields to the check
// the same way midi_input.h's does.
#include <gsdf/midi_output.h>

int main() {
  auto outs = gsdf::standalone::CoreAudioOutput::listDevices();
  auto ins = gsdf::midiin::Device::listDevices();
  auto midiOuts = gsdf::midiout::Device::enumerate();
  return (int) (outs.size() + ins.size() + midiOuts.size());
}
