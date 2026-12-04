// SPDX-License-Identifier: Apache-2.0
// GSDF SDK: every plugin format a build asks for, from one include.
//
// The last line of a plugin source, after the DSP, the parameter table and
// the descriptor:
//
//   #include <gsdf/formats.h>
//
// The CLAP wrapper always: it owns the machinery -- the DSP instance,
// parameters, state, the editor -- and every other format adapts it, so the
// formats cannot drift. Then each format the CMake helpers ask for, by the
// macro they define on the target: gsdf_add_vst3 GSDF_BUILD_VST3,
// gsdf_add_au GSDF_BUILD_AU, gsdf_add_auv3 GSDF_BUILD_AUV3,
// gsdf_add_lv2 GSDF_BUILD_LV2 (and, for
// its TTL generator, GSDF_LV2_TTLGEN), gsdf_add_aax GSDF_BUILD_AAX,
// gsdf_add_standalone GSDF_BUILD_STANDALONE, and gsdf_add_plugin each
// one it builds.
//
// A source that includes clap_wrapper.h alone builds under every helper, as a
// CLAP and nothing else: a VST3 target linked and exported only clap_entry, a
// standalone had no main(), an LV2 generator no entry point, an AU bundle no
// factory -- and no error named the missing include. The README's template
// was such a source.
#pragma once

#include "clap_wrapper.h"

#if defined(GSDF_BUILD_VST3)
#include "vst3_wrapper.h"
#endif

#if defined(GSDF_BUILD_AU)
#include "au_wrapper.h"
#include "au_view.h"
#endif

// AUv3: an AUAudioUnit subclass for the .appex gsdf_add_auv3 builds, and
// for an app that hosts its own unit in-process (the iOS standalone).
#if defined(GSDF_BUILD_AUV3)
#include "auv3_wrapper.h"
#endif

#if defined(GSDF_BUILD_LV2)
#include "lv2_wrapper.h"
#endif

// Only from gsdf_add_aax, which compiles against the developer's own copy of
// Avid's SDK: never part of the shared object gsdf_add_plugin builds, since
// every other bundle would then need the AAX library to link.
#if defined(GSDF_BUILD_AAX)
#include "aax_wrapper.h"
#endif

// standalone.h defines main().
#if defined(GSDF_BUILD_STANDALONE)
#include "standalone.h"
#endif
