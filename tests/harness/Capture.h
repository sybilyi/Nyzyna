#pragma once
#include "../../src/dsp/AmpCapture.h"
#include "Check.h"
#include <fstream>
#include <iterator>

/** The example models of NeuralAmpModelerCore (third_party, never delivered). */
namespace examples
{
inline std::string fileText (const std::string& path)
{
    std::ifstream f (path, std::ios::binary);
    return { std::istreambuf_iterator<char> (f), {} };
}

inline std::string path (const std::string& name) { return NYZ_NAM_DIR "/example_models/" + name + ".nam"; }

inline nyz::AmpCapture::ModelPointer model (const std::string& name)
{
    const auto file = fileText (path (name));
    std::string error;
    auto m = nyz::AmpCapture::read (file.data(), file.size(), error);
    CHECK_MSG (m != nullptr, name << ": " << error);
    return m;
}
}
