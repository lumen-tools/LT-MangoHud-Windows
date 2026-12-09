// LT MangoHud Windows: minimal stand-in for PresentMon's exception helpers.
#pragma once
#include <exception>
#include <stdexcept>
#include <string>

namespace pmon::util {
class Exception : public std::runtime_error {
public:
    explicit Exception(const std::string& msg) : std::runtime_error(msg) {}
};
template<class E = Exception>
E Except(const std::string& msg) { return E(msg); }
inline std::string ReportException() { return {}; }
}
#define PM_DEFINE_EX(name) class name : public ::pmon::util::Exception { public: using Exception::Exception; }
