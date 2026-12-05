// SPDX-License-Identifier: Apache-2.0
// The host side of the SDK, compiled at /W4 /WX (see the gsdf_w4_* targets
// in CMakeLists.txt). The plugin and standalone gates never included host.h,
// and a shadowed name in its VST3 process (C4456) reached a program built at
// /W4 before anything here noticed. Every header a host program uses, with
// the VST3 and LV2 halves compiled in.
#include <gsdf/graph.h>
#include <gsdf/host.h>
#include <gsdf/plugin_cache.h>

int main() {
  gsdf::host::PluginCache cache;
  return gsdf::host::scanDirectory("does-not-exist").empty() ? 0 : 1;
}
