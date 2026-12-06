// SPDX-License-Identifier: Apache-2.0
// GSDF SDK: the one hook a private Bench plugs into.
//
// The public Bench shows a chain and its blocks. A private Bench extends it only through this hook: it derives from
// BenchExtras, registers one instance from a static initialiser in its own source file (registerBenchExtras, the
// self-registration pattern of <gsdf/license_slot.h>), and the public Bench gives it an area of its window and tells
// it what is open and selected. The SDK never names a private Bench; with none registered, benchExtras() is null and
// the public Bench shows nothing extra. Header-only, no platform headers.
#pragma once

#include <gsdf/gfx/widgets.h>

#include <atomic>
#include <string>

namespace gsdf {

/** What the Bench has open: the .gsdf, its companion .extras.json of the same name, and the block selected (empty:
 *  none). */
struct BenchView {
  std::string chainPath, extrasPath, selectedBlockId;
};

/** What a private Bench adds to the public one. Every call is [main thread]. */
class BenchExtras {
public:
  virtual ~BenchExtras() = default;
  /** The height, in the editor's units, the extras area would like. */
  virtual float preferredHeight() const = 0;
  /** The area is the extras' to fill until detach(); `view` is what is open now. */
  virtual void attach(gfx::Widget& area, const BenchView& view) = 0;
  /** What is open or selected changed. */
  virtual void update(const BenchView& view) = 0;
  /** The area is going away: let go of it and everything put in it. */
  virtual void detach() = 0;
};

namespace detail {
inline std::atomic<BenchExtras*>& registeredBenchExtras() {
  static std::atomic<BenchExtras*> extras{nullptr};
  return extras;
}
}  // namespace detail

/** Registers the extras benchExtras() returns. The first registration wins (one atomic compare-exchange); false once
 *  extras are registered. Call it from a static initialiser; the extras must stay alive for the rest of the process. */
inline bool registerBenchExtras(BenchExtras& extras) {
  BenchExtras* expected = nullptr;
  return detail::registeredBenchExtras().compare_exchange_strong(expected, &extras, std::memory_order_acq_rel);
}

/** The registered extras, or null when none are. */
inline BenchExtras* benchExtras() { return detail::registeredBenchExtras().load(std::memory_order_acquire); }

}  // namespace gsdf
