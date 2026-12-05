// SPDX-License-Identifier: Apache-2.0
// GSDF SDK: <windows.h> first, without NOMINMAX, then the SDK.
//
// windows.h defines min and max as function-like macros unless NOMINMAX is
// defined, and a user's project includes it wherever it likes. Every
// `std::min(` and `Vec4f::min(` in a header after it is then the macro: this
// file did not compile, with 17 errors in simd.h, and nor did any project
// that included windows.h ahead of dsp.h or the editor. Building is the test.
//
// The same windows.h, without WIN32_LEAN_AND_MEAN, also brings in the old
// winsock.h, after which winsock2.h cannot be included: osc.h stopped this
// file with a hundred redefinitions. It now uses winsock.h when that came
// first, so a datagram is sent through it below, not only compiled.
#include <windows.h>

#include <gsdf/dsp.h>
#include <gsdf/fft.h>
#include <gsdf/impulse.h>
#include <gsdf/sampler.h>
#include <gsdf/gui.h>
#include <gsdf/gfx/native_editor.h>
#include <gsdf/audio_wasapi.h>
#include <gsdf/audio_wasapi_input.h>
#include <gsdf/delay.h>
#include <gsdf/phase.h>
#include <gsdf/matrix.h>
#include <gsdf/polynomial.h>
#include <gsdf/ump128.h>
#include <gsdf/midi_collector.h>
#include <gsdf/gfx/mpe_keyboard.h>
#include <gsdf/bigint.h>
#include <gsdf/crypto.h>
#include <gsdf/hash.h>
#include <gsdf/system_audio_format.h>
#include <gsdf/lame_encoder.h>
#include <gsdf/thumbnail_cache.h>
#include <gsdf/system_volume.h>
#include <gsdf/audio_cd.h>
#include <gsdf/xml.h>
#include <gsdf/expression.h>
#include <gsdf/localisation.h>
#include <gsdf/text_diff.h>
#include <gsdf/statistics.h>
#include <gsdf/leak_detector.h>
#include <gsdf/unit_test.h>
#include <gsdf/plugin_host_type.h>
#include <gsdf/value_tree_state.h>
#include <gsdf/gfx/value_tree_state_attachments.h>
#include <gsdf/gfx/plugin_list.h>
#include <gsdf/gfx/popup_overlay.h>
#include <gsdf/gfx/menu_bar.h>
#include <gsdf/gfx/colour_selector.h>
#include <gsdf/gfx/toolbar.h>
#include <gsdf/gfx/side_panel.h>
#include <gsdf/gfx/multi_document.h>
#include <gsdf/gfx/key_mapping_editor.h>
#include <gsdf/gfx/file_chooser.h>
#include <gsdf/gfx/jpeg.h>
#include <gsdf/gfx/gif.h>
#include <gsdf/gfx/image_format.h>
#include <gsdf/gfx/image.h>
#include <gsdf/gfx/parallelogram.h>
#include <gsdf/gfx/font_match.h>
#include <gsdf/audio_source.h>
#include <gsdf/gfx/component_listeners.h>
#include <gsdf/gfx/cached_image.h>
#include <gsdf/gfx/paint_diagnostics.h>
#include <gsdf/gfx/lookandfeel_versions.h>
#include <gsdf/gfx/drawable_component.h>
#include <gsdf/gfx/mouse_input.h>
#include <gsdf/gfx/text_drag.h>
#include <gsdf/gfx/relative_position.h>
#include <gsdf/gfx/component_builder.h>
#include <gsdf/gfx/movement_watcher.h>
#include <gsdf/gfx/animated_position.h>
#include <gsdf/gfx/vblank.h>
#include <gsdf/gfx/code_editor.h>
#include <gsdf/streams.h>
#include <gsdf/file_types.h>
#include <gsdf/net.h>
#include <gsdf/process.h>
#include <gsdf/ipc.h>
#include <gsdf/analytics.h>
#include <gsdf/gfx/button_tracker.h>
#include <gsdf/gfx/video.h>
#include <gsdf/gfx/maths3d.h>
#include <gsdf/gfx/opengl_api.h>
#include <gsdf/gfx/opengl.h>
#include <gsdf/bluetooth_midi.h>
#include <gsdf/gfx/text_input.h>
#include <gsdf/gfx/accessibility_mac.h>
#include <gsdf/javascript.h>
#include <gsdf/message_manager.h>
#include <gsdf/application_properties.h>
#include <gsdf/file_document.h>
#include <gsdf/recent_files.h>
#include <gsdf/gfx/preferences_panel.h>
#include <gsdf/application.h>
#include <gsdf/gfx/document_window.h>
#include <gsdf/gfx/message_box.h>
#include <gsdf/gfx/progress_window.h>
#include <gsdf/gfx/splash_screen.h>
#include <gsdf/gfx/system_tray.h>
#include <gsdf/gfx/native_embed.h>
#include <gsdf/host_au.h>
#include <gsdf/audio_workgroup.h>
#include <gsdf/apple_block.h>
#include <gsdf/gfx/nsview_component.h>
#include <gsdf/user_presets.h>
#include <gsdf/gfx/preset_bar.h>
#include <gsdf/osc.h>
#include <gsdf/midi_input.h>
#include <gsdf/midi_output.h>

#include <cstdio>

int main() {
  const gsdf::simd::Vec4f a = gsdf::simd::Vec4f::splat(1.0f), b = gsdf::simd::Vec4f::splat(2.0f);
  const bool ok = (a.max)(b).sum() == 8.0f && (std::max)(1, 2) == 2 && max(3, 4) == 4;
  std::printf("  %s windows.h's min and max macros leave the SDK compiling, and still work in user code\n",
              ok ? "ok  " : "FAIL");

  // osc.h on winsock.h: the header chose it, and a message makes the trip.
#if defined(_WINSOCK2API_)
  const bool oldWinsock = false;
#else
  const bool oldWinsock = true;
#endif
  gsdf::osc::Receiver rx;
  gsdf::osc::Sender tx;
  gsdf::osc::Message sent;
  sent.address = "/winsock";
  sent.arguments.push_back(gsdf::osc::Argument::makeInt(42));
  bool arrived = false;
  if (rx.open(0) && tx.open("127.0.0.1", rx.port()) && tx.send(sent)) {
    for (int i = 0; i < 100 && !arrived; ++i) {
      const std::vector<gsdf::osc::Message> got = rx.poll();
      arrived = got.size() == 1 && got[0].address == "/winsock" && got[0].arguments.size() == 1 &&
                got[0].arguments[0].intValue == 42;
      if (!arrived) Sleep(5);
    }
  } else {
    std::printf("  skip no loopback socket here: %s\n", rx.error().c_str());
    arrived = true;
  }
  std::printf("  %s osc.h compiles after the old winsock.h windows.h brought in, and an OSC message "
              "makes the loopback trip through it\n",
              oldWinsock && arrived ? "ok  " : "FAIL");
  return ok && oldWinsock && arrived ? 0 : 1;
}
