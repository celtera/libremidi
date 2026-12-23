// SPDX-License-Identifier: BSL-1.0
//
// Regression test: midi_in kept the PipeWire buffers that it could not read
// instead of giving them back. A port only has a few of them: after some
// unreadable ones, the input received nothing anymore.
//
// The unreadable buffers come from an output that writes more in one cycle
// than the buffers of the input can hold.
//
// Requires a running PipeWire daemon; skips (exit 0) if none is reachable.

#include <libremidi/backends/linux/pipewire/context.hpp>
#include <libremidi/backends/pipewire.hpp>
#include <libremidi/libremidi.hpp>

#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <thread>

namespace lpw = libremidi::pipewire;
using api = libremidi::pipewire::backend;
using namespace std::chrono_literals;

static void arm_watchdog(int seconds)
{
  std::thread(
      [seconds]
      {
        std::this_thread::sleep_for(std::chrono::seconds(seconds));
        std::fprintf(stderr, "FAIL: watchdog timeout (%ds) - likely deadlock\n", seconds);
        std::fflush(stderr);
        std::_Exit(EXIT_FAILURE);
      })
      .detach();
}

static std::optional<libremidi::output_port> find_port(const std::string& name)
{
  libremidi::observer obs{{.track_any = true}, api::midi_observer_configuration{}};
  for (int i = 0; i < 40; ++i)
  {
    for (const auto& p : obs.get_output_ports())
      if (p.port_name.find(name) != std::string::npos
          || p.display_name.find(name) != std::string::npos)
        return p;
    std::this_thread::sleep_for(50ms);
  }
  return std::nullopt;
}

static bool wait_for(const std::atomic<int>& received, int expected)
{
  for (int i = 0; i < 60 && received < expected; ++i)
    std::this_thread::sleep_for(50ms);
  return received >= expected;
}

static void send_notes(libremidi::midi_out& out, int count)
{
  for (int i = 0; i < count; ++i)
    (void)out.send_message(0x90, i % 128, 100);
}

int main()
{
  auto& pw = lpw::load();
  if (!pw.thread_available || !pw.filter_available)
  {
    std::printf("libpipewire thread-loop/filter not available; skipping\n");
    return 0;
  }

  auto ctx = lpw::shared_context();
  if (!ctx || !ctx->ok())
  {
    std::printf("cannot connect to pipewire daemon; skipping\n");
    return 0;
  }

  arm_watchdog(60);

  std::atomic<int> received{0};
  libremidi::midi_in in{
      libremidi::input_configuration{.on_message = [&](const libremidi::message&) { ++received; }},
      api::midi_in_configuration{}};
  const auto name = "unreadable-in-" + std::to_string(::getpid());
  if (in.open_virtual_port(name) != stdx::error{})
  {
    std::printf("FAIL: cannot open the input\n");
    return EXIT_FAILURE;
  }

  const auto port = find_port(name);
  if (!port)
  {
    std::printf("FAIL: the input is not listed\n");
    return EXIT_FAILURE;
  }

  api::midi_out_configuration out_conf;
  out_conf.output_buffer_size = 1 << 20;
  libremidi::midi_out out{libremidi::output_configuration{}, out_conf};
  if (out.open_port(*port, "out") != stdx::error{})
  {
    std::printf("FAIL: cannot open the output\n");
    return EXIT_FAILURE;
  }

  // The link is up once a first note arrives.
  for (int i = 0; i < 40 && received == 0; ++i)
  {
    send_notes(out, 1);
    std::this_thread::sleep_for(50ms);
  }
  if (received == 0)
  {
    std::printf("FAIL: the ports are not connected\n");
    return EXIT_FAILURE;
  }
  std::this_thread::sleep_for(200ms);

  // 24 bytes per note: about 240 kB, whole in one buffer of the output.
  static constexpr int oversized = 10000;
  int lost = 0;
  for (int i = 0; i < 40; ++i)
  {
    received = 0;
    send_notes(out, oversized);
    std::this_thread::sleep_for(60ms);
    if (received < oversized)
      ++lost;
  }
  std::printf("%d of 40 bursts not received whole\n", lost);
  if (lost == 0)
    std::printf("no unreadable buffer was made: nothing is tested\n");

  std::this_thread::sleep_for(500ms);
  received = 0;
  send_notes(out, 1);
  if (!wait_for(received, 1))
  {
    std::printf("FAIL: the input receives nothing after unreadable buffers\n");
    return EXIT_FAILURE;
  }

  std::printf("PASS: pipewire_midi_unreadable_buffer\n");
  return 0;
}
