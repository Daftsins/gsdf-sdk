// The same wrapper check as output_limit_test.cpp, for a DSP that does NOT declare outputLimit():
// a block of 1e6 leaves untouched, as in SDK 2.0.0.
#define GSDF_TEST_NO_OUTPUT_LIMIT 1
#include "output_limit_test.cpp"
