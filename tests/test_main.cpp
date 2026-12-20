#include <cstdio>

#include "test_framework.hpp"

int main() {
    int ran = 0;
    for (const tf::Test& t : tf::Registry()) {
        const int before = tf::Failures();
        t.fn();
        std::printf("[%s] %s\n", tf::Failures() == before ? " ok " : "FAIL", t.name);
        ++ran;
    }
    std::printf("\n%d tests, %d failed checks\n", ran, tf::Failures());
    return tf::Failures() == 0 ? 0 : 1;
}
