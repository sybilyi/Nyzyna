#pragma once
/*  Included first in every file that uses the NAM library. A capture is a file from the internet, and the library reads it
    without looking twice: its own checks, those of Eigen and those of the JSON reader vanish in a release build. Here they
    throw, so a broken file ends in a message instead of a crash. The shapes inside a model never change, so a model that has
    run once can not fail later on the audio thread. */
#include <stdexcept>

namespace nyz
{
[[noreturn]] inline void brokenModel() { throw std::runtime_error ("the numbers inside do not fit together"); }
}

#define eigen_assert(x) ((x) ? (void) 0 : nyz::brokenModel())
#define JSON_ASSERT(x) ((x) ? (void) 0 : nyz::brokenModel())
