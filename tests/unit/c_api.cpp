#include "../include_catch.hpp"

#include <libremidi/libremidi-c.h>

#include <cstddef>

TEST_CASE("the C observer configuration tracks network ports by default", "[c_api]")
{
  libremidi_observer_configuration conf;
  REQUIRE(libremidi_midi_observer_configuration_init(&conf) == 0);
  CHECK(conf.track_network);
  CHECK_FALSE(conf.track_any);

  // Added at the end: the fields that existed before keep their place
  CHECK(
      offsetof(libremidi_observer_configuration, track_network)
      > offsetof(libremidi_observer_configuration, notify_in_constructor));
}
