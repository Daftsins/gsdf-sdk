// SPDX-License-Identifier: Apache-2.0
// The application infrastructure's macOS halves, compiled on Windows: the
// message thread's CFRunLoopSource and NSApp loop, the distributed-
// notification broadcast, NSDocumentController's recent list and the NSAlert
// questions. Nothing here runs; the compiler reading it is the test, against
// tests/au_shim -- which proves every name exists and every call fits its
// declaration, not that the declarations match Apple's ABI (au_shim/README.md).
//
// Built like gsdf_mac_syntax_plugin: __APPLE__ defined, _WIN32 undefined,
// GSDF_APPLE_SYNTAX_CHECK, the au_shim and au_shim/msvc include paths and
// posix_compat.h force-included.
#if !defined(__APPLE__) || defined(_WIN32)
#error "build with __APPLE__ defined and _WIN32 undefined: see gsdf_mac_syntax_* in CMakeLists.txt"
#endif

#include "gsdf/application_properties.h"
#include "gsdf/file_document.h"
#include "gsdf/message_manager.h"
#include "gsdf/recent_files.h"
#include "gsdf/gfx/popup.h"
#include "gsdf/gfx/preferences_panel.h"

#include <string>

namespace {

struct Doc : gsdf::FileBasedDocument {
  Doc() : FileBasedDocument(".x", "*.x", "Open", "Save") {}
  std::string getDocumentTitle() override { return "t"; }
  Result loadDocument(const std::string&) override { return Result::ok(); }
  Result saveDocument(const std::string&) override { return Result::ok(); }
};

} // namespace

// Referenced so every template and inline body above is instantiated.
void gsdfMacSyntaxAppInfra() {
  gsdf::MessageManager* mm = gsdf::MessageManager::getInstance();
  mm->runDispatchLoopUntil(1);
  mm->stopDispatchLoop();
  mm->runDispatchLoop();
  mm->setCurrentThreadAsMessageThread();
  gsdf::MessageManager::broadcastMessage("x");
  gsdf::ThreadExitSignal signal;
  { gsdf::MessageManagerLock lock(signal); }
  gsdf::LockingAsyncUpdater updater([]() {});
  updater.triggerAsyncUpdate();
  gsdf::MessageManager::deleteInstance();

  gsdf::RecentlyOpenedFilesList recent;
  gsdf::gfx::PopupMenu menu;
  recent.createPopupMenuItems(menu, 1, false, false);
  gsdf::RecentlyOpenedFilesList::registerRecentFileNatively("/tmp/x");
  gsdf::RecentlyOpenedFilesList::forgetRecentFileNatively("/tmp/x");
  gsdf::RecentlyOpenedFilesList::clearRecentFilesNatively();

  gsdf::PropertiesFile::Options options;
  options.applicationName = "x";
  gsdf::ApplicationProperties props;
  props.setStorageParameters(options);
  props.getCommonSettings(true);

  Doc doc;
  doc.saveIfNeededAndUserAgrees();
  gsdf::gfx::PreferencesPanel panel;
  panel.addSettingsPage("General");
}
