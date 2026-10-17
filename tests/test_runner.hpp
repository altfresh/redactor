#pragma once

// Runs the tests registered with REGISTER_TEST. On POSIX each test runs in a
// forked child with its own TMPDIR/HOME, so a failed assert(), a crash or a
// hang fails that one test instead of ending the whole run. See --help.
int RunTests(int argc, char **argv);
