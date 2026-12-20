// The tuning panel's test plugin (tuning_panel_test.cpp) as a normal build: no panel in the bridge script, no
// readouts sent, TuningReadouts an empty class whose calls do nothing, and no readout hook on the editor's host.
#define GSDF_TEST_PANEL_OFF 1
#include "tuning_panel_test.cpp"
