// The library's header named after it (arduino/src/ThingFace.h, arduino-lint LS008; decision of 16/10): a sketch
// that includes it alone reaches the shell as one that includes DevUI.h. Compiled, never run (tests/CMakeLists.txt).
#include <ThingFace.h>

DevUIClass &thingface_h_devui = DevUI;
