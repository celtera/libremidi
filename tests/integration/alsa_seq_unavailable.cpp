// Every ALSA sequencer client has to survive a sequencer which cannot be
// opened: snd_seq_close and the others abort when they get a null client.
#include <libremidi/backends/alsa_seq.hpp>
#include <libremidi/backends/alsa_seq/shared_handler.hpp>
#include <libremidi/libremidi.hpp>
#if LIBREMIDI_ALSA_HAS_UMP
  #include <libremidi/backends/alsa_seq_ump.hpp>
#endif

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>

namespace
{
// An empty ALSA configuration does not define the "default" sequencer. ALSA
// reads it the first time something is opened.
const int no_sequencer = setenv("ALSA_CONFIG_PATH", "/dev/null", 1);

// This makes the objects of the back-end directly: midi_in, midi_out and
// observer can choose another back-end when there is no sequencer device.
template <typename Backend>
void check_backend(auto input_configuration)
{
  {
    auto out = libremidi::make<typename Backend::midi_out>(
        libremidi::output_configuration{}, typename Backend::midi_out_configuration{});
    REQUIRE(out);
    CHECK(out->get_current_api() == Backend::API);
    CHECK(out->is_client_open() != stdx::error{});
  }

  {
    auto in = libremidi::make<typename Backend::midi_in>(
        std::move(input_configuration), typename Backend::midi_in_configuration{});
    REQUIRE(in);
    CHECK(in->get_current_api() == Backend::API);
    CHECK(in->is_client_open() != stdx::error{});
  }

  {
    libremidi::observer_configuration conf{.track_any = true};
    conf.input_added = [](const libremidi::input_port&) {};
    auto obs = libremidi::make<typename Backend::midi_observer>(
        std::move(conf), typename Backend::midi_observer_configuration{});
    REQUIRE(obs);
    CHECK(obs->get_current_api() == Backend::API);
    CHECK(obs->get_input_ports().empty());
    CHECK(obs->get_output_ports().empty());
  }
}

bool has_libasound()
{
  const auto& snd = libremidi::libasound::instance();
  return snd.available && snd.seq.available;
}
}

TEST_CASE("ALSA sequencer objects without a sequencer", "[alsa_seq]")
{
  REQUIRE(no_sequencer == 0);
  if (!has_libasound())
    SKIP("libasound is not available");

  check_backend<libremidi::alsa_seq::backend>(
      libremidi::input_configuration{.on_message = [](libremidi::message&&) {}});
}

#if LIBREMIDI_ALSA_HAS_UMP
TEST_CASE("ALSA sequencer UMP objects without a sequencer", "[alsa_seq]")
{
  REQUIRE(no_sequencer == 0);
  if (!has_libasound() || !libremidi::libasound::instance().seq.ump.available)
    SKIP("libasound does not support UMP");

  check_backend<libremidi::alsa_seq_ump::backend>(
      libremidi::ump_input_configuration{.on_message = [](libremidi::ump&&) {}});
}
#endif

#if __has_include(<boost/lockfree/spsc_queue.hpp>)
TEST_CASE("ALSA sequencer shared context without a sequencer", "[alsa_seq]")
{
  REQUIRE(no_sequencer == 0);
  if (!has_libasound())
    SKIP("libasound is not available");

  auto shared = libremidi::alsa_seq::shared_handler::make("libremidi-test");
  shared.context->start_processing();
  shared.context->stop_processing();
}
#endif
