/* What the Rust binding sees (F1 T3.1): the public API of devui.h and devui_version() (the version the C library was
 * built as, which the binding compares with its mark at devui::start). bindings/rust/gen turns this into src/sys.rs. */
#include "devui.h"
#include "devui/devui_version.h"
