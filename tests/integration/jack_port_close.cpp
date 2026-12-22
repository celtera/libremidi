// Closing and destroying JACK ports while the process callback runs, or when it does not anymore.
// Needs a JACK server: skipped when none is reachable.
#include "../include_catch.hpp"

#include <libremidi/backends/jack/libjack.hpp>
#include <libremidi/configurations.hpp>
#include <libremidi/libremidi.hpp>
#if __has_include(<boost/lockfree/spsc_queue.hpp>)
  #include <libremidi/backends/jack/shared_handler.hpp>
#endif

#include <array>
#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

using namespace std::chrono_literals;

namespace
{
using steady = std::chrono::steady_clock;

const libremidi::libjack& jack()
{
  return libremidi::libjack::instance();
}

// A client owned by the application, which never removes the callbacks it is given:
// clear_process_func is optional.
struct app_client
{
  jack_client_t* client{};
  std::string name;
  std::vector<libremidi::jack_callback> callbacks;
  std::atomic<int> cycles{0};

  explicit app_client(const char* wanted)
  {
    if (!jack().available)
      SKIP("JACK is not installed");
    jack_status_t status{};
    client = jack().client_open(wanted, JackNoStartServer, &status);
    if (!client)
      SKIP("No JACK server is running");
    name = jack().get_client_name(client);
    callbacks.reserve(64);
    jack().set_process_callback(client, +[](jack_nframes_t n, void* ctx) -> int {
      auto& self = *static_cast<app_client*>(ctx);
      for (auto& cb : self.callbacks)
        cb.callback(n);
      self.cycles++;
      return 0;
    }, this);
  }

  ~app_client() { jack().client_close(client); }

  bool run(int count)
  {
    const int target = cycles.load() + count;
    for (const auto t0 = steady::now(); cycles.load() < target; std::this_thread::sleep_for(1ms))
      if (steady::now() - t0 > 5s)
        return false;
    return true;
  }

  template <typename Conf>
  Conf conf()
  {
    return {
        .client_name = name,
        .context = client,
        .set_process_func
        = [this](libremidi::jack_callback cb) { callbacks.push_back(std::move(cb)); }};
  }
  auto in() { return conf<libremidi::jack_input_configuration>(); }
  auto out() { return conf<libremidi::jack_output_configuration>(); }
};

// Counts how many times each note arrives.
struct note_counter
{
  std::array<std::atomic<int>, 128> notes{};
  libremidi::midi_in in;

  explicit note_counter(const char* client_name)
      : in{libremidi::input_configuration{
               .on_message =
                   [this](const libremidi::message& m) {
                     if (m.size() == 3)
                       notes[m[1] & 0x7F]++;
                   }},
           libremidi::jack_input_configuration{.client_name = client_name}}
  {
    REQUIRE(in.open_virtual_port("in") == stdx::error{});
  }
};
}

TEST_CASE("the callback of a destroyed port does nothing", "[jack]")
{
  app_client app{"lrmp-destroy"};
  std::optional<libremidi::midi_in> in;
  std::optional<libremidi::midi_out> out;
  in.emplace(
      libremidi::input_configuration{.on_message = [](const libremidi::message&) { }}, app.in());
  out.emplace(libremidi::output_configuration{}, app.out());
  REQUIRE(in->open_virtual_port("in") == stdx::error{});
  REQUIRE(out->open_virtual_port("out") == stdx::error{});
  REQUIRE(app.callbacks.size() == 2);
  REQUIRE(jack().activate(app.client) == 0);
  REQUIRE(app.run(5));

  in.reset();
  out.reset();

  // Reuse the memory of the ports
  std::vector<std::string> junk;
  for (int i = 0; i < 2000; i++)
    junk.emplace_back(16 + i % 900, 'A');

  CHECK(app.run(10));
}

TEST_CASE("the last message of an output is received once", "[jack]")
{
  static constexpr int count = 12;

  app_client app{"lrmp-last"};
  note_counter received{"lrmp-last-in"};

  const bool shared = GENERATE(true, false);
  CAPTURE(shared);

  std::vector<libremidi::midi_out> outs;
  for (int i = 0; i < count; i++)
  {
    if (shared)
      outs.emplace_back(libremidi::output_configuration{}, app.out());
    else
      outs.emplace_back(
          libremidi::output_configuration{},
          libremidi::jack_output_configuration{
              .client_name = "lrmp-last-out" + std::to_string(i)});
    REQUIRE(outs.back().open_virtual_port("out" + std::to_string(i)) == stdx::error{});
  }
  REQUIRE(jack().activate(app.client) == 0);
  REQUIRE(app.run(5));

  for (int i = 0; i < count; i++)
  {
    const auto n = std::to_string(i);
    const auto from = (shared ? app.name : "lrmp-last-out" + n) + ":out" + n;
    REQUIRE(jack().connect(app.client, from.c_str(), "lrmp-last-in:in") == 0);
  }
  std::this_thread::sleep_for(300ms);

  for (int i = 0; i < count; i++)
  {
    // Close at different points of the cycle
    std::this_thread::sleep_for(std::chrono::milliseconds(3 * i));
    CHECK(outs[i].send_message(0x90, 1 + i, 100) == stdx::error{});
    CHECK(outs[i].close_port() == stdx::error{});
  }
  app.run(5);

  for (int i = 0; i < count; i++)
  {
    CAPTURE(i);
    CHECK(received.notes[1 + i].load() == 1);
  }
}

TEST_CASE("closing ports on a stopped client does not wait for each of them", "[jack]")
{
  app_client app{"lrmp-stopped"};
  std::vector<libremidi::midi_in> ins;
  std::vector<libremidi::midi_out> outs;
  for (int i = 0; i < 4; i++)
  {
    ins.emplace_back(
        libremidi::input_configuration{.on_message = [](const libremidi::message&) { }}, app.in());
    outs.emplace_back(libremidi::output_configuration{}, app.out());
    REQUIRE(ins.back().open_virtual_port("in" + std::to_string(i)) == stdx::error{});
    REQUIRE(outs.back().open_virtual_port("out" + std::to_string(i)) == stdx::error{});
  }
  REQUIRE(jack().activate(app.client) == 0);
  REQUIRE(app.run(5));
  REQUIRE(jack().deactivate(app.client) == 0);

  const auto t0 = steady::now();
  ins.clear();
  outs.clear();
  CHECK(steady::now() - t0 < 2s);
}

TEST_CASE("ports can be closed from the message callback", "[jack]")
{
  app_client app{"lrmp-inside"};
  std::optional<libremidi::midi_in> in;
  std::optional<libremidi::midi_out> other;
  std::atomic<int> calls{0};
  std::atomic<int64_t> spent_ms{-1};

  in.emplace(
      libremidi::input_configuration{
          .on_message =
              [&](const libremidi::message&) {
    if (calls++ > 0)
      return;
    const auto t0 = steady::now();
    other.reset();
    in->close_port();
    spent_ms = std::chrono::duration_cast<std::chrono::milliseconds>(steady::now() - t0).count();
  }},
      app.in());
  other.emplace(libremidi::output_configuration{}, app.out());
  REQUIRE(in->open_virtual_port("in") == stdx::error{});
  REQUIRE(other->open_virtual_port("other") == stdx::error{});

  libremidi::midi_out sender{
      {}, libremidi::jack_output_configuration{.client_name = "lrmp-inside-out"}};
  REQUIRE(sender.open_virtual_port("out") == stdx::error{});
  REQUIRE(jack().activate(app.client) == 0);
  REQUIRE(app.run(5));
  REQUIRE(jack().connect(app.client, "lrmp-inside-out:out", (app.name + ":in").c_str()) == 0);
  std::this_thread::sleep_for(200ms);

  sender.send_message(0x90, 60, 100);
  sender.send_message(0x90, 61, 100);
  for (int i = 0; i < 500 && spent_ms.load() < 0; i++)
    std::this_thread::sleep_for(10ms);

  CHECK(spent_ms.load() >= 0);
  CHECK(spent_ms.load() < 500);
  CHECK(app.run(5));
}

#if __has_include(<boost/lockfree/spsc_queue.hpp>)
TEST_CASE("ports come and go on libremidi's shared client", "[jack]")
{
  {
    app_client probe{"lrmp-probe"}; // skips without a server
  }

  auto shared = libremidi::jack::shared_handler::make("lrmp-shared");
  auto& handler = static_cast<libremidi::jack::shared_handler&>(*shared.context);
  shared.context->start_processing();
  for (int i = 0; i < 10; i++)
  {
    libremidi::midi_in in{
        libremidi::input_configuration{.on_message = [](const libremidi::message&) { }},
        shared.in};
    libremidi::midi_out out{libremidi::output_configuration{}, shared.out};
    REQUIRE(in.open_virtual_port("in") == stdx::error{});
    REQUIRE(out.open_virtual_port("out") == stdx::error{});
    std::this_thread::sleep_for(30ms);
  }

  // Many at once, between two cycles
  std::vector<libremidi::midi_in> ins;
  for (int i = 0; i < 40; i++)
    ins.emplace_back(
        libremidi::input_configuration{.on_message = [](const libremidi::message&) { }},
        shared.in);
  std::this_thread::sleep_for(300ms);
  CHECK(handler.midiin_callbacks.size() == 40);
  ins.clear();

  std::this_thread::sleep_for(300ms);
  shared.context->stop_processing();
  CHECK(handler.midiin_callbacks.empty());
  CHECK(handler.midiout_callbacks.empty());
}
#endif
