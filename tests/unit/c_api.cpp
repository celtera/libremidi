#include "../include_catch.hpp"

#include <libremidi/libremidi-c.h>

#include <cerrno>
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

TEST_CASE("creating an object without an API configuration is an error", "[c_api]")
{
  libremidi_observer_configuration observer_conf;
  REQUIRE(libremidi_midi_observer_configuration_init(&observer_conf) == 0);
  libremidi_midi_observer_handle* observer{};
  CHECK(libremidi_midi_observer_new(&observer_conf, nullptr, &observer) == -EINVAL);
  CHECK(observer == nullptr);

  libremidi_midi_configuration conf;
  REQUIRE(libremidi_midi_configuration_init(&conf) == 0);
  conf.virtual_port = true;
  conf.port_name = "libremidi";

  libremidi_midi_in_handle* in{};
  CHECK(libremidi_midi_in_new(&conf, nullptr, &in) == -EINVAL);
  CHECK(in == nullptr);

  libremidi_midi_out_handle* out{};
  CHECK(libremidi_midi_out_new(&conf, nullptr, &out) == -EINVAL);
  CHECK(out == nullptr);
}
