#include "../include_catch.hpp"

#include <libremidi/backends/keyboard/config.hpp>
#include <libremidi/libremidi.hpp>

#include <algorithm>
#include <chrono>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

#if defined(LIBREMIDI_JACK)
  #include <libremidi/backends/jack/config.hpp>
  #include <libremidi/backends/jack/libjack.hpp>

  #include <jack/jack.h>
#endif

#if defined(LIBREMIDI_NO_BOOST) || defined(LIBREMIDI_NO_BOOST_VARIANT2)
static_assert(requires(libremidi::input_api_configuration& config) {
  std::visit([](auto&) {}, config);
});
#endif

namespace
{
// The default API is the first choice, but it cannot always be used: ALSA
// without /dev/snd/seq for instance. The next available one is then expected.
libremidi::API expected_api(libremidi::API wanted, const std::vector<libremidi::API>& available)
{
  if (available.empty())
    SKIP("No MIDI API is available on this machine");
  if (std::find(available.begin(), available.end(), wanted) != available.end())
    return wanted;
  return available.front();
}

libremidi::API expected_midi1_api()
{
  return expected_api(libremidi::midi1::default_api(), libremidi::available_apis());
}
}

TEST_CASE("creation", "[midi_in]")
{
#if defined(LIBREMIDI_CI)
  SKIP("GH runners do not have MIDI support");
#endif

  GIVEN("A default midi input")
  {
    libremidi::midi_in in(libremidi::input_configuration{.on_message = [](auto) { }});
    THEN("created with the default MIDI 1 api for the platform")
    {
      REQUIRE(in.get_current_api() == expected_midi1_api());
    }
  }

  GIVEN("A default ump input")
  {
    libremidi::ump_input_configuration conf{.on_message = [](auto) { }};
    libremidi::midi_in in(conf);
    THEN("created with the default MIDI 2 api for the platform, where it is available")
    {
      const auto apis = libremidi::available_ump_apis();
      const auto preferred = libremidi::midi2::default_api();
      if (std::find(apis.begin(), apis.end(), preferred) != apis.end())
        REQUIRE(in.get_current_api() == preferred);
      else
        REQUIRE(in.get_current_api() != preferred);
    }
  }

  GIVEN("A midi input with an explicitly unspecified API")
  {
    libremidi::midi_in in(
        libremidi::input_configuration{.on_message = [](auto) { }}, libremidi::API::UNSPECIFIED);
    THEN("created with the default api")
    {
      REQUIRE(in.get_current_api() == expected_midi1_api());
    }
  }

  GIVEN("A midi input with an empty API")
  {
    libremidi::midi_in in(
        libremidi::input_configuration{.on_message = [](auto) { }},
        libremidi::input_api_configuration{});
    THEN("created with defaultapi")
    {
      REQUIRE(in.get_current_api() == expected_midi1_api());
    }
  }
  GIVEN("A midi input with an explicit API")
  {
    libremidi::midi_in in(
        libremidi::input_configuration{.on_message = [](auto) { }}, libremidi::API::KEYBOARD);
    THEN("created with that api")
    {
      REQUIRE(in.get_current_api() == libremidi::API::KEYBOARD);
    }
  }

  GIVEN("A midi input with a proper API")
  {
    libremidi::midi_in in(
        libremidi::input_configuration{.on_message = [](auto) { }},
        libremidi::kbd_input_configuration{});
    THEN("created with the correct api")
    {
      REQUIRE(in.get_current_api() == libremidi::API::KEYBOARD);
    }
  }

  GIVEN("A midi 2 input with a proper midi1 API")
  {
    libremidi::midi_in in(
        libremidi::ump_input_configuration{.on_message = [](auto) { }},
        libremidi::kbd_input_configuration{});
    THEN("created with the correct api")
    {
      REQUIRE(in.get_current_api() == libremidi::API::KEYBOARD);
    }
  }
}

TEST_CASE("poly aftertouch", "[midi_in]")
{
#if defined(LIBREMIDI_JACK)
  #if defined(LIBREMIDI_CI)
  SKIP("GH runners do not have MIDI support");
  #endif

  // Only with a server that already runs: the ports below do not start one,
  // and a server started by this client would not have them.
  const auto& jack = libremidi::libjack::instance();
  if (!jack.available)
    SKIP("JACK is not installed");

  jack_status_t status{};
  auto jack_client = jack.client_open("libremidi-tester", JackNoStartServer, &status);
  if (!jack_client)
    SKIP("No JACK server is running");

  struct close_client
  {
    const libremidi::libjack& jack;
    jack_client_t* client;
    ~close_client() { jack.client_close(client); }
  } close_tester{jack, jack_client};

  std::vector<libremidi::message> queue;
  std::mutex qmtx;

  libremidi::midi_out midi_out{
      {}, libremidi::jack_output_configuration{.client_name = "libremidi-test-out"}};
  midi_out.open_virtual_port("port");

  libremidi::midi_in midi{
      libremidi::input_configuration{
          .on_message =
              [&](libremidi::message&& msg) {
    std::lock_guard _{qmtx};
    queue.push_back(std::move(msg));
  }},
      libremidi::jack_input_configuration{.client_name = "libremidi-test"}};
  midi.open_virtual_port("port");

  int ret = jack.activate(jack_client);
  REQUIRE(ret == 0);

  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  ret = jack.connect(jack_client, "libremidi-test-out:port", "libremidi-test:port");
  REQUIRE(ret == 0);

  // Flush potentially initial messages
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  {
    std::lock_guard _{qmtx};
    queue.clear();
  }

  // Send a message
  midi_out.send_message(libremidi::channel_events::poly_pressure(0, 60, 100));
  std::this_thread::sleep_for(std::chrono::milliseconds(100));

  // Check that we receive it correctly
  {
    std::lock_guard _{qmtx};
    REQUIRE(queue.size() == 1);
    libremidi::message mess = queue.back();
    REQUIRE(mess.bytes == libremidi::channel_events::poly_pressure(0, 60, 100).bytes);
  }
#endif
}

#if defined(LIBREMIDI_ALSA)
  #include <libremidi/backends/alsa_seq/config.hpp>
  #include <libremidi/backends/linux/alsa.hpp>

TEST_CASE("alsa sequencer input polled by the application", "[midi_in]")
{
  #if defined(LIBREMIDI_CI)
  SKIP("GH runners do not have MIDI support");
  #endif

  const auto& snd = libremidi::libasound::instance();
  if (!snd.available || !snd.seq.available)
    SKIP("libasound is not available");

  snd_seq_t* seq{};
  if (snd.seq.open(&seq, "default", SND_SEQ_OPEN_DUPLEX, SND_SEQ_NONBLOCK) < 0)
    SKIP("The ALSA sequencer is not available");

  std::vector<libremidi::message> received;
  std::function<int(const snd_seq_event_t&)> process;
  int stopped = 0;

  {
    libremidi::midi_in in{
        libremidi::input_configuration{
            .on_message = [&](libremidi::message&& m) { received.push_back(std::move(m)); }},
        libremidi::alsa_seq::input_configuration{
            .context = seq,
            .manual_poll =
                [&](const libremidi::alsa_seq::poll_parameters& params) {
      process = params.callback;
      return true;
    },
            .stop_poll =
                [&](snd_seq_addr_t) {
      ++stopped;
      return true;
    }}};

    REQUIRE(in.open_virtual_port("manual") == stdx::error{});
    REQUIRE(in.is_port_open());
    REQUIRE(process);

    // Send a note to the port that was just created, from its own client
    snd_seq_event_t note;
    snd_seq_ev_clear(&note);
    snd_seq_ev_set_noteon(&note, 0, 60, 100);
    snd_seq_ev_set_direct(&note);
    note.dest.client = snd.seq.client_id(seq);
    note.dest.port = 0;
    REQUIRE(snd.seq.event_output(seq, &note) >= 0);
    REQUIRE(snd.seq.drain_output(seq) >= 0);

    for (int i = 0; i < 100 && received.empty(); i++)
    {
      snd_seq_event_t* ev{};
      while (snd.seq.event_input(seq, &ev) >= 0 && ev)
        process(*ev);
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

    REQUIRE(received.size() == 1);
    CHECK(received[0].bytes == libremidi::channel_events::note_on(1, 60, 100).bytes);
  }

  CHECK(stopped > 0);
  snd.seq.close(seq);
}
#endif
