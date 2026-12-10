// The engine's test suites in one program: the engine source, the harness, then each suite. Built natively by `make test`
// and to WebAssembly by build.sh (tests/run.html, driven in Chromium by tests/driver). Arguments pick tests by name.
#include "../src/meaning.cpp"
#include "check.hpp"
#include "analyzer_test.cpp"
#include "reason_test.cpp"
#include "golden_test.cpp"
#include "corpus_test.cpp"
#include "capsule_qpu_test.cpp"
#include "qreason_test.cpp"
#include "qpipe_test.cpp"
#include "engine_test.cpp"
#include "mmprog_test.cpp"
#include "synaptic_test.cpp"
#include "large_test.cpp"
#include "stream_test.cpp"

int main(int argc, char** argv) { return check::main(argc, argv, "engine"); }
