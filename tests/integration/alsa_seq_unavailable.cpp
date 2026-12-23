// Every ALSA sequencer client has to survive a sequencer which cannot be
// opened: snd_seq_close and the others abort when they get a null client.
#include <libremidi/backends/alsa_seq/shared_handler.hpp>
#include <libremidi/libremidi.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cstdlib>

namespace
{
// An empty ALSA configuration does not define the "default" sequencer. ALSA
// reads it the first time something is opened.
const int no_sequencer = setenv("ALSA_CONFIG_PATH", "/dev/null", 1);
}

TEST_CASE("ALSA sequencer objects without a sequencer", "[alsa_seq]")
{
  REQUIRE(no_sequencer == 0);
  const auto api = GENERATE(libremidi::API::ALSA_SEQ, libremidi::API::ALSA_SEQ_UMP);

  SECTION("output")
  {
    libremidi::midi_out out{libremidi::output_configuration{}, api};
    CHECK(out.open_virtual_port("port") != stdx::error{});
    CHECK_FALSE(out.is_port_open());
    out.close_port();
  }

  SECTION("input")
  {
    libremidi::midi_in in{
        libremidi::input_configuration{.on_message = [](libremidi::message&&) {}}, api};
    CHECK(in.open_virtual_port("port") != stdx::error{});
    CHECK_FALSE(in.is_port_open());
    in.close_port();
  }

  SECTION("UMP input")
  {
    libremidi::midi_in in{
        libremidi::ump_input_configuration{.on_message = [](libremidi::ump&&) {}}, api};
    CHECK(in.open_virtual_port("port") != stdx::error{});
    CHECK_FALSE(in.is_port_open());
    in.close_port();
  }

  SECTION("observer")
  {
    libremidi::observer obs{
        libremidi::observer_configuration{
            .input_added = [](const libremidi::input_port&) {}, .track_any = true},
        api};
    CHECK(obs.get_input_ports().empty());
    CHECK(obs.get_output_ports().empty());
  }
}

#if __has_include(<boost/lockfree/spsc_queue.hpp>)
TEST_CASE("ALSA sequencer shared context without a sequencer", "[alsa_seq]")
{
  REQUIRE(no_sequencer == 0);
  auto shared = libremidi::alsa_seq::shared_handler::make("libremidi-test");
  shared.context->start_processing();
  shared.context->stop_processing();
}
#endif
