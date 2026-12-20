/* A CLAP effect whose only parameter is its bypass, a two-state value. Built twice by test_core: as is, and with
 * -DIGNORE_EVENTS, a bypass that takes no value from flush or process, which `gsdf kit clap-probe` must catch. */
#include <clap/clap.h>
#include <string.h>

static double g_bypass = 0.0;

static void apply(const clap_input_events_t* in) {
#ifndef IGNORE_EVENTS
  for (uint32_t i = 0; i < in->size(in); ++i) {
    const clap_event_header_t* h = in->get(in, i);
    if (h->space_id == CLAP_CORE_EVENT_SPACE_ID && h->type == CLAP_EVENT_PARAM_VALUE &&
        ((const clap_event_param_value_t*) h)->param_id == 7)
      g_bypass = ((const clap_event_param_value_t*) h)->value >= 0.5 ? 1.0 : 0.0;
  }
#else
  (void) in;
#endif
}

static uint32_t p_count(const clap_plugin_t* p) { (void) p; return 1; }
static bool p_info(const clap_plugin_t* p, uint32_t i, clap_param_info_t* info) {
  (void) p;
  if (i != 0) return false;
  memset(info, 0, sizeof(*info));
  info->id = 7;
  info->flags = CLAP_PARAM_IS_BYPASS | CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_AUTOMATABLE;
  strcpy(info->name, "Bypass");
  info->max_value = 1.0;
  return true;
}
static bool p_value(const clap_plugin_t* p, clap_id id, double* v) { (void) p; if (id != 7) return false; *v = g_bypass; return true; }
static bool p_v2t(const clap_plugin_t* p, clap_id id, double v, char* o, uint32_t n) { (void) p; (void) id; (void) v; (void) n; o[0] = 0; return false; }
static bool p_t2v(const clap_plugin_t* p, clap_id id, const char* t, double* v) { (void) p; (void) id; (void) t; (void) v; return false; }
static void p_flush(const clap_plugin_t* p, const clap_input_events_t* in, const clap_output_events_t* out) { (void) p; (void) out; apply(in); }
static const clap_plugin_params_t s_params = {p_count, p_info, p_value, p_v2t, p_t2v, p_flush};

static uint32_t a_count(const clap_plugin_t* p, bool is_input) { (void) p; (void) is_input; return 1; }
static bool a_get(const clap_plugin_t* p, uint32_t i, bool is_input, clap_audio_port_info_t* info) {
  (void) p; (void) is_input;
  if (i != 0) return false;
  memset(info, 0, sizeof(*info));
  info->channel_count = 2;
  info->flags = CLAP_AUDIO_PORT_IS_MAIN;
  info->port_type = CLAP_PORT_STEREO;
  info->in_place_pair = CLAP_INVALID_ID;
  return true;
}
static const clap_plugin_audio_ports_t s_ports = {a_count, a_get};

static bool pl_init(const clap_plugin_t* p) { (void) p; g_bypass = 0.0; return true; }
static void pl_destroy(const clap_plugin_t* p) { (void) p; }
static bool pl_activate(const clap_plugin_t* p, double r, uint32_t a, uint32_t b) { (void) p; (void) r; (void) a; (void) b; return true; }
static void pl_deactivate(const clap_plugin_t* p) { (void) p; }
static bool pl_start(const clap_plugin_t* p) { (void) p; return true; }
static void pl_stop(const clap_plugin_t* p) { (void) p; }
static void pl_reset(const clap_plugin_t* p) { (void) p; }
static clap_process_status pl_process(const clap_plugin_t* p, const clap_process_t* pr) {
  (void) p;
  apply(pr->in_events);
  return CLAP_PROCESS_CONTINUE;
}
static const void* pl_ext(const clap_plugin_t* p, const char* id) {
  (void) p;
  if (!strcmp(id, CLAP_EXT_PARAMS)) return &s_params;
  if (!strcmp(id, CLAP_EXT_AUDIO_PORTS)) return &s_ports;
  return NULL;
}
static void pl_main(const clap_plugin_t* p) { (void) p; }

static const char* s_features[] = {CLAP_PLUGIN_FEATURE_AUDIO_EFFECT, NULL};
static const clap_plugin_descriptor_t s_desc = {CLAP_VERSION_INIT, "test.lone-bypass", "Lone Bypass", "test", "", "", "", "1", "", s_features};
static clap_plugin_t s_plugin = {&s_desc, NULL, pl_init, pl_destroy, pl_activate, pl_deactivate, pl_start, pl_stop,
                                 pl_reset, pl_process, pl_ext, pl_main};

static uint32_t f_count(const clap_plugin_factory_t* f) { (void) f; return 1; }
static const clap_plugin_descriptor_t* f_desc(const clap_plugin_factory_t* f, uint32_t i) { (void) f; return i == 0 ? &s_desc : NULL; }
static const clap_plugin_t* f_create(const clap_plugin_factory_t* f, const clap_host_t* h, const char* id) {
  (void) f; (void) h;
  return strcmp(id, s_desc.id) ? NULL : &s_plugin;
}
static const clap_plugin_factory_t s_factory = {f_count, f_desc, f_create};

static bool e_init(const char* path) { (void) path; return true; }
static void e_deinit(void) {}
static const void* e_factory(const char* id) { return strcmp(id, CLAP_PLUGIN_FACTORY_ID) ? NULL : &s_factory; }
CLAP_EXPORT const clap_plugin_entry_t clap_entry = {CLAP_VERSION_INIT, e_init, e_deinit, e_factory};
