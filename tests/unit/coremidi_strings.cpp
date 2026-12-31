#include "../include_catch.hpp"

#include <libremidi/backends/coremidi/helpers.hpp>

TEST_CASE("CoreMIDI names round-trip through UTF-8", "[coremidi]")
{
  using namespace std::literals;
  const auto round_trip = [](std::string_view name) {
    const auto str = libremidi::toCFString(name);
    REQUIRE(str);
    CHECK(libremidi::fromCFString(str.get()) == name);
  };

  round_trip("");
  round_trip("Claviér 日本語");
  round_trip(std::string(512, 'x'));
  round_trip("left\0right"sv);
  round_trip("Bass Piano Strings"sv.substr(5, 5));
}

TEST_CASE("CoreMIDI rejects invalid UTF-8 names", "[coremidi]")
{
  CHECK_FALSE(libremidi::toCFString("\xFF"));
}
