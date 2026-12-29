// Unity file for the accessibility module. The platform backend is chosen here;
// each backend file is also self-guarded, so only one compiles on a given OS.
// macOS's NSAccessibility backend is Objective-C++ (.mm) and is compiled
// separately (added to REDACTOR_CORE_SOURCES on Apple), not included here.

#include "A11y/AccTree.cpp"
#include "A11y/AccText.cpp"
#include "A11y/A11yManager.cpp"

#if defined(_WIN32)
#include "A11y/Uia.cpp"
#elif !defined(__APPLE__)
#include "A11y/AtSpi.cpp"
#endif
