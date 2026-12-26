#include "Check.h"
#include "../../src/dsp/core/Common.h"
#include <chrono>

int main (int argc, char** argv)
{
    nyz::ScopedFlushDenormals flush;
    int run = 0;
    for (auto& t : check::all())
    {
        bool wanted = argc < 2;
        for (int i = 1; i < argc; ++i)
        {
            const std::string name = argv[i];
            bool whole = false; // the name of a test means this test, anything else is a part of names
            for (auto& other : check::all())
                whole = whole || other.name == name;
            wanted = wanted || (whole ? t.name == name : t.name.find (name) != std::string::npos);
        }
        if (! wanted)
            continue;

        const int before = check::failures;
        const auto start = std::chrono::steady_clock::now();
        std::cout << "[ run  ] " << t.name << std::endl;
        t.body();
        const auto ms = std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - start).count();
        std::cout << (check::failures == before ? "[  ok  ] " : "[ FAIL ] ") << t.name << "  (" << (int) ms << " ms)" << std::endl;
        ++run;
    }
    std::cout << run << " tests, " << check::checks << " checks, " << check::failures << " failures" << std::endl;
    return run == 0 || check::failures > 0 ? 1 : 0;
}
