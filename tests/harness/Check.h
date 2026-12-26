#pragma once
// Tiny test runner without dependencies.
//   TEST (name) { CHECK (cond); CHECK_NEAR (a, b, tolerance); }
// Command line: optional substrings select tests by name. Exit code 0 only if every check passed.
#include <cmath>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace check
{
struct Test { std::string name; std::function<void()> body; };
inline std::vector<Test>& all() { static std::vector<Test> t; return t; }
inline int failures = 0, checks = 0;
struct Add { Add (const char* n, std::function<void()> f) { all().push_back ({ n, std::move (f) }); } };

inline void report (bool ok, const std::string& what, const char* file, int line)
{
    ++checks;
    if (! ok)
    {
        ++failures;
        std::cout << "    FAIL " << file << ":" << line << "  " << what << "\n";
    }
}
}

#define NYZ_CAT2(a, b) a##b
#define NYZ_CAT(a, b) NYZ_CAT2 (a, b)
#define TEST(name)                                                                             \
    static void NYZ_CAT (test_, name)();                                                       \
    static check::Add NYZ_CAT (add_, name) (#name, NYZ_CAT (test_, name));                     \
    static void NYZ_CAT (test_, name)()
#define CHECK(cond) check::report ((cond), #cond, __FILE__, __LINE__)
#define CHECK_MSG(cond, msg)                                                                   \
    do { std::ostringstream os_; os_ << #cond << "  [" << msg << "]"; check::report ((cond), os_.str(), __FILE__, __LINE__); } while (false)
#define CHECK_NEAR(a, b, tol)                                                                  \
    do { const double a_ = (double) (a), b_ = (double) (b); std::ostringstream os_;             \
         os_ << #a << " = " << a_ << ", expected " << b_ << " +/- " << (tol);                    \
         check::report (std::abs (a_ - b_) <= (tol), os_.str(), __FILE__, __LINE__); } while (false)
#define INFO(msg) std::cout << "      " << msg << "\n"
