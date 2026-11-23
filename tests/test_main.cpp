// Only this file defines doctest's implementation and the test runner's main().
#define DOCTEST_CONFIG_IMPLEMENT
#include "doctest.h"

#include <QCoreApplication>

int main(int argc, char **argv) {
    // A stack lifetime lets Qt clean up SQL application state before global finalizers.
    QCoreApplication app(argc, argv);
    doctest::Context context(argc, argv);
    return context.run();
}
