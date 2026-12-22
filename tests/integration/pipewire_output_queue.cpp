// SPDX-License-Identifier: BSL-1.0
//
// What a PipeWire output does with more events than a cycle can carry: they wait
// for the next cycles, in order, and never reach a port opened after a close.
//
// Requires a running PipeWire daemon; skips (exit 0) if none is reachable. Only
// connects the ports it creates.

#include <libremidi/backends/linux/pipewire/context.hpp>
#include <libremidi/libremidi.hpp>

#if !defined(LIBREMIDI_PIPEWIRE_UMP)
int main() { }
#else
  #include <libremidi/backends/pipewire.hpp>
  #include <libremidi/backends/pipewire_ump.hpp>

  #include <atomic>
  #include <chrono>
  #include <cstdio>
  #include <cstdlib>
  #include <optional>
  #include <string>
  #include <thread>
  #include <vector>

namespace lpw = libremidi::pipewire;
using namespace std::chrono_literals;

static int failures = 0;
static void check(bool ok, const char* what)
{
  std::printf("%s: %s\n", ok ? "ok" : "FAIL", what);
  std::fflush(stdout);
  failures += !ok;
}

static bool eventually(auto&& f)
{
  const auto end = std::chrono::steady_clock::now() + 10s;
  while (std::chrono::steady_clock::now() < end)
  {
    if (f())
      return true;
    std::this_thread::sleep_for(10ms);
  }
  return f();
}

static void arm_watchdog(int seconds)
{
  std::thread([seconds] {
    std::this_thread::sleep_for(std::chrono::seconds(seconds));
    std::fprintf(stderr, "FAIL: watchdog timeout (%ds) - likely deadlock\n", seconds);
    std::fflush(stderr);
    std::_Exit(EXIT_FAILURE);
  }).detach();
}

// The two ways to ask whether a message fits agree, and are what the builder does.
static void buffer_arithmetic()
{
  bool agree = true, exact = true;
  alignas(8) char data[256];
  for (uint32_t size = 0; size <= sizeof(data); size += 4)
    for (uint32_t bytes = 0; bytes < 256; ++bytes)
    {
      spa_pod_builder build;
      spa_zero(build);
      spa_pod_builder_init(&build, data, size);
      spa_pod_frame f;
      spa_pod_builder_push_sequence(&build, &f, 0);
      const bool fits = libremidi::pod_control_fits(build, bytes);
      agree &= fits == libremidi::pod_sequence_fits(size, bytes);
      if (size < build.state.offset)
        continue;
      const char payload[256]{};
      spa_pod_builder_control(&build, 0, SPA_CONTROL_Midi);
      spa_pod_builder_bytes(&build, payload, bytes);
      exact &= fits == (build.state.offset <= size);
    }
  check(agree, "both size checks agree");
  check(exact, "the size checks match what the builder writes");
}

template <typename Backend>
static std::optional<libremidi::output_port> find_output(const std::string& name)
{
  libremidi::observer_configuration conf;
  conf.track_any = true;
  libremidi::observer obs{conf, typename Backend::midi_observer_configuration{}};
  std::optional<libremidi::output_port> found;
  eventually([&] {
    for (const auto& p : obs.get_output_ports())
      if (p.port_name.find(name) != std::string::npos)
        found = p;
    return found.has_value();
  });
  return found;
}

int main()
{
  buffer_arithmetic();

  auto& pw = lpw::load();
  auto ctx = pw.thread_available && pw.filter_available ? lpw::shared_context() : nullptr;
  if (!ctx || !ctx->ok())
  {
    std::printf("cannot connect to pipewire daemon; skipping the rest\n");
    return failures;
  }
  arm_watchdog(100);
  const std::string id = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());

  {
    using backend = libremidi::pipewire_ump::backend;
    std::atomic<int> first{}, second{}, disordered{};
    const auto input = [&](std::atomic<int>& count) {
      return libremidi::midi_in{
          libremidi::ump_input_configuration{
              .on_message = [&](const libremidi::ump& m) {
        disordered += static_cast<int>(m.data[1]) != count++;
      }, .ignore_sysex = false},
          backend::midi_in_configuration{}};
    };
    auto a = input(first), b = input(second);
    check(!a.open_virtual_port("queue_a_" + id).is_set(), "first input");
    check(!b.open_virtual_port("queue_b_" + id).is_set(), "second input");
    const auto to_a = find_output<backend>("queue_a_" + id);
    const auto to_b = find_output<backend>("queue_b_" + id);
    check(to_a && to_b, "both inputs are listed");
    if (!to_a || !to_b)
      return 1;

    constexpr int count = 20000;
    std::vector<uint32_t> stream;
    for (int i = 0; i < count; ++i)
      stream.insert(stream.end(), {0x40903C00u, static_cast<uint32_t>(i)});

    libremidi::midi_out out{{}, backend::midi_out_configuration{}};
    check(!out.open_port(*to_a).is_set(), "output to the first input");
    std::this_thread::sleep_for(300ms);
    check(!out.send_ump(stream.data(), stream.size()).is_set(), "a stream longer than a cycle");
    check(eventually([&] { return first == count; }) && disordered == 0,
          "all of it arrives, in order");

    first = 0;
    check(!out.send_ump(stream.data(), stream.size()).is_set(), "the same again");
    out.close_port();
    const bool interrupted = first < count;
    check(!out.open_port(*to_b).is_set(), "output to the second input");
    std::this_thread::sleep_for(700ms);
    check(interrupted, "the output was closed with events left");
    check(second == 0, "they do not go to the port opened next");
  }

  {
    using backend = libremidi::pipewire::backend;
    // Both ends ask for the same size, for the length of a cycle to be known.
    backend::midi_in_configuration in_conf;
    in_conf.input_buffer_size = 8192;
    backend::midi_out_configuration out_conf;
    out_conf.output_buffer_size = 8192;
    std::atomic<std::size_t> received{};
    libremidi::midi_in in{
        libremidi::input_configuration{
            .on_message = [&](const libremidi::message& m) { received = m.size(); },
            .ignore_sysex = false},
        in_conf};
    check(!in.open_virtual_port("queue_c_" + id).is_set(), "MIDI 1 input");
    const auto to_c = find_output<backend>("queue_c_" + id);
    libremidi::midi_out out{{}, out_conf};
    check(to_c && !out.open_port(*to_c).is_set(), "MIDI 1 output");
    std::this_thread::sleep_for(300ms);

    std::vector<unsigned char> sysex(8000, 0x11);
    sysex.front() = 0xf0;
    sysex.back() = 0xf7;
    check(!out.send_message(sysex).is_set(), "a message about as long as a cycle");
    check(eventually([&] { return received == sysex.size(); }), "it arrives");
    sysex.insert(sysex.begin() + 1, 1000, 0x11);
    check(out.send_message(sysex) == std::errc::message_size, "a message longer than a cycle is refused");
  }
  return failures;
}
#endif
