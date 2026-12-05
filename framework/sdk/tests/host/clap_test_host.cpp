// SPDX-License-Identifier: Apache-2.0
#include <gsdf/testing/clap_test_host.h>

#include <cstdio>
#include <cstring>

extern "C" const clap_plugin_entry_t clap_entry;

namespace gsdf::testing {

struct ClapTestHost::Impl {
  clap_host_t host{};
  const clap_plugin_t* plugin = nullptr;
  const clap_plugin_params_t* params = nullptr;
  const clap_plugin_state_t* state = nullptr;
  const clap_plugin_latency_t* latency = nullptr;
  const clap_plugin_render_t* render = nullptr;
  const clap_plugin_audio_ports_t* ports = nullptr;
  const clap_plugin_audio_ports_config_t* portsConfig = nullptr;
  uint32_t nInputs = 1;
  bool entryOpen = false;
  bool active = false;

  // Fixed storage: process() never allocates.
  clap_event_param_value_t events[ClapTestHost::kMaxEvents];
  clap_event_midi_t midiEvents[ClapTestHost::kMaxEvents];
  const clap_event_header_t* current[2 * ClapTestHost::kMaxEvents];
  uint32_t nCurrent = 0;
  clap_event_transport_t transport{};
  clap_audio_buffer_t inBufs[2]{}, outBuf{};
  float* inPtrs[ClapTestHost::kMaxChannels]{};
  float* keyPtrs[ClapTestHost::kMaxChannels]{};
  float* outPtrs[ClapTestHost::kMaxChannels]{};
  clap_input_events_t inEvents{};
  clap_output_events_t outEvents{};
  int64_t steady = 0;
};

namespace {
const void* hostGetExtension(const clap_host_t*, const char*) { return nullptr; }
void hostNoop(const clap_host_t*) {}
uint32_t inSize(const clap_input_events_t* l) {
  return static_cast<ClapTestHost::Impl*>(l->ctx)->nCurrent;
}
const clap_event_header_t* inGet(const clap_input_events_t* l, uint32_t i) {
  auto* s = static_cast<ClapTestHost::Impl*>(l->ctx);
  return i < s->nCurrent ? s->current[i] : nullptr;
}
bool outPush(const clap_output_events_t*, const clap_event_header_t*) { return true; }

struct MemOut { std::vector<uint8_t>* v; };
int64_t memWrite(const clap_ostream_t* s, const void* buf, uint64_t n) {
  auto* m = static_cast<MemOut*>(s->ctx);
  const auto* p = static_cast<const uint8_t*>(buf);
  m->v->insert(m->v->end(), p, p + n);
  return (int64_t)n;
}
struct MemIn { const std::vector<uint8_t>* v; size_t pos; };
int64_t memRead(const clap_istream_t* s, void* buf, uint64_t n) {
  auto* m = static_cast<MemIn*>(s->ctx);
  const size_t left = m->v->size() - m->pos;
  const size_t k = n < left ? (size_t)n : left;
  if (k) std::memcpy(buf, m->v->data() + m->pos, k);
  m->pos += k;
  return (int64_t)k;
}
}  // namespace

ClapTestHost::ClapTestHost() : impl_(new Impl) {}
ClapTestHost::~ClapTestHost() {
  close();
  delete impl_;
}

bool ClapTestHost::open() {
  Impl& s = *impl_;
  s.host = {CLAP_VERSION_INIT, nullptr, "gsdf-test-host", "GSDF", "", "1.0",
            hostGetExtension, hostNoop, hostNoop, hostNoop};
  if (!clap_entry.init("")) return false;
  s.entryOpen = true;
  const auto* factory =
      static_cast<const clap_plugin_factory_t*>(clap_entry.get_factory(CLAP_PLUGIN_FACTORY_ID));
  if (!factory || factory->get_plugin_count(factory) == 0) return false;
  const clap_plugin_descriptor_t* d = factory->get_plugin_descriptor(factory, 0);
  if (!d) return false;
  s.plugin = factory->create_plugin(factory, &s.host, d->id);
  if (!s.plugin || !s.plugin->init(s.plugin)) return false;
  s.params = static_cast<const clap_plugin_params_t*>(s.plugin->get_extension(s.plugin, CLAP_EXT_PARAMS));
  s.state = static_cast<const clap_plugin_state_t*>(s.plugin->get_extension(s.plugin, CLAP_EXT_STATE));

  s.latency = static_cast<const clap_plugin_latency_t*>(s.plugin->get_extension(s.plugin, CLAP_EXT_LATENCY));
  s.render = static_cast<const clap_plugin_render_t*>(s.plugin->get_extension(s.plugin, CLAP_EXT_RENDER));

  s.ports = static_cast<const clap_plugin_audio_ports_t*>(s.plugin->get_extension(s.plugin, CLAP_EXT_AUDIO_PORTS));
  s.portsConfig = static_cast<const clap_plugin_audio_ports_config_t*>(
      s.plugin->get_extension(s.plugin, CLAP_EXT_AUDIO_PORTS_CONFIG));
  s.nInputs = s.ports ? s.ports->count(s.plugin, true) : 1;

  s.transport.header.size = sizeof(s.transport);
  s.transport.header.type = CLAP_EVENT_TRANSPORT;
  s.transport.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
  s.transport.flags = CLAP_TRANSPORT_HAS_TEMPO | CLAP_TRANSPORT_IS_PLAYING;
  s.transport.tempo = 120.0;  // any tempo: the test plugin ignores transport
  s.inEvents = {&s, inSize, inGet};
  s.outEvents = {&s, outPush};
  return true;
}

bool ClapTestHost::selectChannels(uint32_t n) {
  Impl& s = *impl_;
  return s.plugin && s.portsConfig && s.portsConfig->select(s.plugin, n);
}

uint32_t ClapTestHost::inputPorts() { return impl_->ports ? impl_->ports->count(impl_->plugin, true) : 0; }

bool ClapTestHost::inputPortInfo(uint32_t i, clap_audio_port_info_t* info) {
  Impl& s = *impl_;
  return s.ports && s.ports->get(s.plugin, i, true, info);
}

bool ClapTestHost::activate(double rate, uint32_t minFrames, uint32_t maxFrames) {
  Impl& s = *impl_;
  if (!s.plugin) return false;
  if (s.active) { s.plugin->deactivate(s.plugin); s.active = false; }
  s.active = s.plugin->activate(s.plugin, rate, minFrames, maxFrames);
  return s.active;
}

bool ClapTestHost::startProcessing() { return impl_->plugin && impl_->plugin->start_processing(impl_->plugin); }
void ClapTestHost::stopProcessing() { if (impl_->plugin) impl_->plugin->stop_processing(impl_->plugin); }
void ClapTestHost::reset() { if (impl_->plugin) impl_->plugin->reset(impl_->plugin); }

namespace {
bool processAll(ClapTestHost::Impl& s, float* const* in, float* const* out, uint32_t channels,
                       uint32_t frames, const ParamEvent* events, uint32_t nEvents, const float* const* key,
                       uint32_t keyChannels, const MidiEvent* midi, uint32_t nMidi) {
  constexpr uint32_t kMaxEvents = ClapTestHost::kMaxEvents, kMaxChannels = ClapTestHost::kMaxChannels;
  if (key && keyChannels > kMaxChannels) return false;
  if (!s.plugin || channels > kMaxChannels || nEvents > kMaxEvents || nMidi > kMaxEvents) return false;
  for (uint32_t c = 0; c < channels; ++c) { s.inPtrs[c] = in ? in[c] : nullptr; s.outPtrs[c] = out[c]; }
  s.inBufs[0] = {s.inPtrs, nullptr, channels, 0, 0};
  if (key) {
    // The wrapper reads the key and never writes it; CLAP's buffer type is not const.
    for (uint32_t c = 0; c < keyChannels; ++c) s.keyPtrs[c] = const_cast<float*>(key[c]);
    s.inBufs[1] = {s.keyPtrs, nullptr, keyChannels, 0, 0};
  } else {
    s.inBufs[1] = {nullptr, nullptr, 0, 0, 0};
  }
  s.outBuf = {s.outPtrs, nullptr, channels, 0, 0};
  for (uint32_t i = 0; i < nEvents; ++i) {
    clap_event_param_value_t& e = s.events[i];
    e = {};
    e.header.size = sizeof(e);
    e.header.type = CLAP_EVENT_PARAM_VALUE;
    e.header.time = events[i].offset;
    e.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
    e.param_id = events[i].index;  // the SDK's CLAP param id is the parameter index
    e.port_index = -1; e.key = -1; e.channel = -1; e.note_id = -1;
    e.value = events[i].value;
  }
  for (uint32_t i = 0; i < nMidi; ++i) {
    clap_event_midi_t& e = s.midiEvents[i];
    e = {};
    e.header.size = sizeof(e);
    e.header.type = CLAP_EVENT_MIDI;
    e.header.time = midi[i].offset;
    e.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
    e.port_index = 0;
    for (int k = 0; k < 3; ++k) e.data[k] = midi[i].bytes[k];
  }
  // Time order, a parameter change ahead of a note on the same sample; both lists are already in order.
  uint32_t pi = 0, mi = 0, n = 0;
  while (pi < nEvents || mi < nMidi) {
    if (mi >= nMidi || (pi < nEvents && events[pi].offset <= midi[mi].offset)) s.current[n++] = &s.events[pi++].header;
    else s.current[n++] = &s.midiEvents[mi++].header;
  }
  s.nCurrent = n;
  clap_process_t p{};
  p.steady_time = s.steady;
  p.frames_count = frames;
  p.transport = &s.transport;
  p.audio_inputs = s.inBufs;
  p.audio_outputs = &s.outBuf;
  // An instrument reports no input port: the host then sends none.
  p.audio_inputs_count = s.nInputs >= 2 ? 2 : s.nInputs;
  if (s.nInputs == 0) p.audio_inputs = nullptr;
  p.audio_outputs_count = 1;
  p.in_events = &s.inEvents;
  p.out_events = &s.outEvents;
  s.steady += frames;
  return s.plugin->process(s.plugin, &p) != CLAP_PROCESS_ERROR;
}
}  // namespace


bool ClapTestHost::process(float* const* in, float* const* out, uint32_t channels, uint32_t frames,
                           const ParamEvent* events, uint32_t nEvents) {
  return processAll(*impl_, in, out, channels, frames, events, nEvents, nullptr, 0, nullptr, 0);
}

bool ClapTestHost::process(float* const* in, float* const* out, uint32_t channels, uint32_t frames,
                           const ParamEvent* events, uint32_t nEvents, const float* const* key,
                           uint32_t keyChannels) {
  return processAll(*impl_, in, out, channels, frames, events, nEvents, key, keyChannels, nullptr, 0);
}

bool ClapTestHost::process(float* const* in, float* const* out, uint32_t channels, uint32_t frames,
                           const ParamEvent* events, uint32_t nEvents, const MidiEvent* midi, uint32_t nMidi) {
  return processAll(*impl_, in, out, channels, frames, events, nEvents, nullptr, 0, midi, nMidi);
}

const clap_plugin_t* ClapTestHost::plugin() const { return impl_->plugin; }

double ClapTestHost::paramValue(uint32_t index) {
  Impl& s = *impl_;
  double v = 0.0;
  if (s.params) s.params->get_value(s.plugin, index, &v);
  return v;
}

uint32_t ClapTestHost::latency() {
  Impl& s = *impl_;
  return s.latency ? s.latency->get(s.plugin) : 0;
}

bool ClapTestHost::setOffline(bool offline) {
  Impl& s = *impl_;
  return s.render && s.render->set(s.plugin, offline ? CLAP_RENDER_OFFLINE : CLAP_RENDER_REALTIME);
}

bool ClapTestHost::saveState(std::vector<uint8_t>& out) {
  Impl& s = *impl_;
  if (!s.state) return false;
  out.clear();
  MemOut m{&out};
  clap_ostream_t st{&m, memWrite};
  return s.state->save(s.plugin, &st);
}

bool ClapTestHost::loadState(const std::vector<uint8_t>& in) {
  Impl& s = *impl_;
  if (!s.state) return false;
  MemIn m{&in, 0};
  clap_istream_t st{&m, memRead};
  return s.state->load(s.plugin, &st);
}

void ClapTestHost::close() {
  Impl& s = *impl_;
  if (s.plugin) {
    if (s.active) s.plugin->deactivate(s.plugin);
    s.plugin->destroy(s.plugin);
    s.plugin = nullptr;
    s.active = false;
  }
  if (s.entryOpen) { clap_entry.deinit(); s.entryOpen = false; }
}

}  // namespace gsdf::testing
