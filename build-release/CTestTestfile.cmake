# CMake generated Testfile for 
# Source directory: /Users/vivekverma/Projects/NanoBook
# Build directory: /Users/vivekverma/Projects/NanoBook/build-release
# 
# This file includes the relevant testing commands required for 
# testing this directory and lists subdirectories to be tested as well.
add_test(nanobook_tests "/Users/vivekverma/Projects/NanoBook/build-release/nanobook_tests")
set_tests_properties(nanobook_tests PROPERTIES  _CMAKE_TEST_BUILD_DEPENDS "/Users/vivekverma/Projects/NanoBook/build-release/nanobook_tests" _BACKTRACE_TRIPLES "/Users/vivekverma/Projects/NanoBook/CMakeLists.txt;49;add_test;/Users/vivekverma/Projects/NanoBook/CMakeLists.txt;0;")
subdirs("_deps/catch2-build")
