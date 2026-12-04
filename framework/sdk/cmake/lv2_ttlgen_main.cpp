// SPDX-License-Identifier: Apache-2.0
// The LV2 TTL generator for a plugin built with gsdf_add_plugin(): the
// plugin object already holds the generator (gsdf_lv2_ttlgen_main in
// lv2_wrapper.h); this is the main() that calls it. See gsdf_add_lv2's
// OBJECTS branch in GsdfSDKHelpers.cmake for why it is a separate file.
extern "C" int gsdf_lv2_ttlgen_main(int argc, char** argv);
int main(int argc, char** argv) { return gsdf_lv2_ttlgen_main(argc, argv); }
