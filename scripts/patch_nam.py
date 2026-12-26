"""Makes NeuralAmpModelerCore 0.6.2 stop at the end of a model's weights instead of reading on. Safe to run repeatedly.

Usage: python scripts/patch_nam.py third_party/nam
"""
import pathlib
import sys

READER = """#pragma once
// Hands out the weights of a model one after the other and refuses to read past the last one.
// Made by scripts/patch_nam.py of Nyzyna, not a part of the original library.
#include <stdexcept>
#include <vector>

namespace nam
{
class WeightReader
{
public:
  explicit WeightReader(const std::vector<float>& weights) : _it(weights.data()), _end(weights.data() + weights.size()) {}
  const float* operator++(int)
  {
    if (_it == _end)
      throw std::runtime_error("the file has fewer weights than its model needs");
    return _it++;
  }
  float operator*() const { return *_it; }
  bool operator!=(const std::vector<float>::iterator&) const { return _it != _end; } // compared with end() only
  bool operator==(const std::vector<float>::iterator&) const { return _it == _end; }

private:
  const float *_it, *_end;
};
} // namespace nam
"""
OLD, NEW = "std::vector<float>::iterator& ", "nam::WeightReader& "


def main(root):
    changed = []

    def edit(name, change):
        path = root / "NAM" / name
        old = path.read_text(encoding="utf-8")
        new = change(old)
        if new != old:
            path.write_text(new, encoding="utf-8", newline="\n")
            changed.append(name)

    def once(text, a, b):
        if b in text:
            return text
        if text.count(a) != 1:
            sys.exit(f"patch_nam: not the expected version of the library: {a!r}")
        return text.replace(a, b)

    (root / "NAM/weight_reader.h").write_text(READER, encoding="utf-8", newline="\n")
    edit("ring_buffer.h", lambda t: once(t, "#include <Eigen/Dense>\n", '#include <Eigen/Dense>\n#include "weight_reader.h"\n')) # conv1d.h
    edit("model_config.h", lambda t: once(t, '#include "json.hpp"\n', '#include "json.hpp"\n#include "weight_reader.h"\n')) # dsp.h
    for name in ("conv1d.cpp", "conv1d.h", "convnet.cpp", "convnet.h", "dsp.cpp", "dsp.h", "film.h", "lstm.cpp", "lstm.h",
                 "wavenet/detail.h", "wavenet/model.cpp", "wavenet/model.h"):
        edit(name, lambda t: t.replace(OLD, NEW))
    for name in ("convnet.cpp", "lstm.cpp", "wavenet/model.cpp"):
        edit(name, lambda t: once(t, "std::vector<float>::iterator it = weights.begin();", "nam::WeightReader it(weights);"))
    if changed:
        print("patched:", ", ".join(changed))


main(pathlib.Path(sys.argv[1]))
