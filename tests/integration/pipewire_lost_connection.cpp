// SPDX-License-Identifier: BSL-1.0
//
// Regression test: when the PipeWire daemon goes away, observers must say that
// their ports are removed and stop listing them, and on_state_changed() must
// report `broken`. Objects made afterwards use the daemon which replaced it.
//
// Runs daemons of its own, in a temporary directory: it never connects to the
// one of the session. Skips (exit 0) if `pipewire` cannot be started.

#include <libremidi/backends/linux/pipewire/context.hpp>
#include <libremidi/backends/pipewire/config.hpp>
#include <libremidi/libremidi.hpp>

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <fcntl.h>
#if defined(__linux__)
  #include <sys/prctl.h>
#endif
#include <sys/wait.h>
#include <unistd.h>

namespace lpw = libremidi::pipewire;
namespace fs = std::filesystem;
using namespace std::chrono_literals;

static constexpr const char* daemon_config = R"_(
context.properties = { core.daemon = true core.name = pipewire-0 }
context.spa-libs = { support.* = support/libspa-support }
context.modules = [
  { name = libpipewire-module-protocol-native }
  { name = libpipewire-module-spa-node-factory }
  { name = libpipewire-module-client-node }
  { name = libpipewire-module-access args = { } }
  { name = libpipewire-module-adapter }
  { name = libpipewire-module-link-factory }
  { name = libpipewire-module-metadata }
]
context.objects = [
  DEFAULTS
  { factory = spa-node-factory
    args = { factory.name = support.node.driver node.name = Dummy-Driver
             node.group = pipewire.dummy priority.driver = 20000 } }
]
)_";

// The metadata that a session manager publishes
static constexpr const char* default_devices = R"_(
  { factory = metadata
    args = { metadata.name = default
             metadata.values = [
               { key = default.audio.sink value = "{ \"name\": \"old-sink\" }" }
               { key = default.audio.source value = "{ \"name\": \"old-source\" }" } ] } }
)_";

static bool eventually(const std::function<bool()>& f, std::chrono::milliseconds limit = 5s)
{
  const auto end = std::chrono::steady_clock::now() + limit;
  while (!f())
  {
    if (std::chrono::steady_clock::now() > end)
      return false;
    std::this_thread::sleep_for(10ms);
  }
  return true;
}

struct private_daemon
{
  fs::path dir;
  pid_t pid{-1};

  private_daemon()
  {
    std::string name = (fs::temp_directory_path() / "libremidi-pw-XXXXXX").string();
    if (!mkdtemp(name.data()))
      return;
    dir = name;
    setenv("PIPEWIRE_RUNTIME_DIR", dir.c_str(), 1);
    setenv("XDG_RUNTIME_DIR", dir.c_str(), 1);
    unsetenv("PIPEWIRE_REMOTE");
  }

  ~private_daemon()
  {
    kill();
    std::error_code ec;
    if (!dir.empty())
      fs::remove_all(dir, ec);
  }

  bool start(bool with_defaults = false)
  {
    if (dir.empty())
      return false;

    std::string text = daemon_config;
    const std::string placeholder = "DEFAULTS";
    text.replace(text.find(placeholder), placeholder.size(), with_defaults ? default_devices : "");
    std::ofstream{dir / "daemon.conf"} << text;

    const auto socket = dir / "pipewire-0";
    std::error_code ec;
    fs::remove(socket, ec);

    const std::string conf = (dir / "daemon.conf").string();
    [[maybe_unused]] const pid_t parent = getpid();
    pid = fork();
    if (pid == 0)
    {
      // No daemon is left behind, however the test ends
#if defined(__linux__)
      prctl(PR_SET_PDEATHSIG, SIGKILL);
      if (getppid() != parent)
        _exit(127);
#endif
      if (int null = open("/dev/null", O_RDWR); null >= 0)
      {
        dup2(null, 1);
        dup2(null, 2);
      }
      execlp("pipewire", "pipewire", "-c", conf.c_str(), static_cast<char*>(nullptr));
      _exit(127);
    }
    if (pid < 0)
      return false;

    return eventually([&] {
      if (waitpid(pid, nullptr, WNOHANG) == pid)
      {
        pid = -1;
        return true;
      }
      return fs::exists(socket);
    }) && pid > 0;
  }

  void kill()
  {
    if (pid <= 0)
      return;
    ::kill(pid, SIGKILL);
    waitpid(pid, nullptr, 0);
    pid = -1;
  }
};

struct counting_observer
{
  std::atomic_int added{}, removed{};
  libremidi::observer obs;

  counting_observer()
      : obs{
            libremidi::observer_configuration{
                .input_added = [this](const libremidi::input_port&) { ++added; },
                .input_removed = [this](const libremidi::input_port&) { ++removed; },
                .track_hardware = true,
                .track_virtual = true,
                .notify_in_constructor = true},
            libremidi::pipewire_observer_configuration{}}
  {
  }
};

static int failures = 0;
static void check(bool ok, const char* what)
{
  std::printf("%s: %s\n", ok ? "ok" : "FAIL", what);
  std::fflush(stdout);
  if (!ok)
    ++failures;
}

int main()
{
  auto& pw = lpw::load();
  if (!pw.thread_available || !pw.filter_available)
  {
    std::printf("libpipewire not available; skipping\n");
    return 0;
  }

  private_daemon daemon;
  if (!daemon.start())
  {
    std::printf("cannot run a private pipewire daemon; skipping\n");
    return 0;
  }

  std::thread([] {
    std::this_thread::sleep_for(60s);
    std::fprintf(stderr, "FAIL: watchdog timeout - likely deadlock\n");
    std::_Exit(EXIT_FAILURE);
  }).detach();

  const auto make_port = [] {
    auto out = std::make_unique<libremidi::midi_out>(
        libremidi::output_configuration{}, libremidi::pipewire_output_configuration{});
    (void)out->open_virtual_port("lost-connection");
    return out;
  };

  // 0. A single old port, still open when a new object is made: the connection
  //    that it was made on must outlive it. This crashed when it was closed.
  {
    auto old_output = make_port();
    daemon.kill();
    if (!daemon.start())
    {
      std::fprintf(stderr, "FAIL: the daemon did not start again\n");
      return EXIT_FAILURE;
    }
    counting_observer fresh;
    auto new_output = make_port();
    check(eventually([&] { return fresh.added == 1; }), "a new port next to a single old one");
    old_output.reset();

    libremidi::midi_in old_input{
        libremidi::input_configuration{.on_message = [](const libremidi::message&) {}},
        libremidi::pipewire_input_configuration{}};
    (void)old_input.open_virtual_port("lost-connection-in");
    new_output.reset();
    daemon.kill();
    if (!daemon.start())
      return EXIT_FAILURE;
    new_output = make_port();
    (void)old_input.close_port();
    check(true, "single old ports can be closed");
  }

  counting_observer before; // sees the port appear
  auto port = make_port();
  if (!eventually([&] { return before.added == 1; }))
  {
    std::fprintf(stderr, "FAIL: the port was not seen by the observer\n");
    return EXIT_FAILURE;
  }
  counting_observer after; // made when the port exists already
  check(after.obs.get_input_ports().size() == 1, "an existing port is listed");

  // 1. A port which goes away while the daemon lives
  port.reset();
  check(eventually([&] { return before.removed == 1; }), "removal of a port seen appearing");
  check(
      eventually([&] { return after.removed == 1; }, 2s),
      "removal of a port older than the observer");

  // 2. The daemon goes away
  port = make_port();
  check(eventually([&] { return before.added == 2 && after.added >= 2; }), "a second port");
  counting_observer late;
  std::atomic_int broken{};
  auto ctx = lpw::shared_context();
  auto sub = ctx->on_state_changed([&](lpw::connection_state s) {
    if (s == lpw::connection_state::broken)
      ++broken;
  });

  daemon.kill();
  check(eventually([&] { return broken == 1; }, 2s), "the state change is reported");
  check(
      eventually([&] { return before.removed == 2 && after.removed == 2; }, 2s),
      "the ports are reported as removed");
  check(eventually([&] { return late.removed == 1; }, 2s), "also those older than the observer");
  check(
      before.obs.get_input_ports().empty() && late.obs.get_input_ports().empty(),
      "the ports are not listed any more");

  // 3. New objects use the new daemon, while the old ones still exist
  if (!daemon.start())
  {
    std::fprintf(stderr, "FAIL: the second daemon did not start\n");
    return EXIT_FAILURE;
  }
  {
    counting_observer fresh;
    auto port2 = make_port();
    check(eventually([&] { return fresh.added == 1; }), "new objects work with a new daemon");
    std::this_thread::sleep_for(100ms);
    check(broken == 1 && before.removed == 2 && late.removed == 1, "nothing is reported twice");
  }

  // 4. A loss after a synchronisation which timed out: the state is `broken`
  //    already, the subscribers still have to know.
  {
    auto ctx2 = lpw::context::make(lpw::shared_instance());
    std::atomic_int broken2{};
    auto sub2 = ctx2->on_state_changed([&](lpw::connection_state s) {
      if (s == lpw::connection_state::broken)
        ++broken2;
    });
    ::kill(daemon.pid, SIGSTOP);
    check(!ctx2->synchronize(100ms), "a stopped daemon does not answer");
    daemon.kill();
    check(eventually([&] { return broken2 == 1; }, 2s), "a loss after a timeout is reported");
    check(ctx2->snapshot().nodes.empty(), "its graph is empty");
  }

  using states = std::vector<lpw::connection_state>;
  const auto restart = [&](bool with_defaults = false) {
    daemon.kill();
    // The socket exists before the daemon answers
    if (daemon.start(with_defaults)
        && eventually([] { return lpw::context::make(lpw::shared_instance())->ok(); }))
      return;
    std::fprintf(stderr, "FAIL: the daemon did not start again\n");
    std::_Exit(EXIT_FAILURE);
  };

  // 5. A subscription which ends while another callback keeps the loop busy, for
  //    longer than the deadline of the synchronisations
  {
    restart();
    auto ctx3 = lpw::context::make(lpw::shared_instance(), {.sync_deadline = 200ms});
    std::atomic_bool busy{}, release{}, finished{};
    std::atomic_int calls{};
    auto blocker = ctx3->on_node_removed([&](std::uint32_t) {
      busy = true;
      while (!release)
        std::this_thread::sleep_for(1ms);
      std::this_thread::sleep_for(300ms);
      finished = true;
    });
    auto state = ctx3->on_state_changed([&](lpw::connection_state) { ++calls; });
    std::atomic_int still_there{};
    auto other = ctx3->on_state_changed([&](lpw::connection_state) { ++still_there; });

    daemon.kill();
    check(eventually([&] { return busy.load(); }), "a node is reported as removed");
    state.reset(); // does not have to wait for the other callback
    check(!finished, "a subscription ends while another callback runs");
    release = true;
    blocker.reset(); // has to wait for its own
    check(finished, "a subscription which ends waits for its callback");
    check(eventually([&] { return still_there == 1; }), "the loss is reported afterwards");
    check(calls == 0, "a callback is not called after its subscription ended");
  }

  // 6. Subscriptions which end from a callback
  {
    restart();
    auto ctx3 = lpw::context::make(lpw::shared_instance());
    std::atomic_int first{}, second{}, third{}, last{};
    lpw::subscription state1, state2, state3, state4, node1, node2;
    state1 = ctx3->on_state_changed([&](lpw::connection_state) {
      state1.reset();
      state3.reset();
      ++first;
    });
    state2 = ctx3->on_state_changed([&](lpw::connection_state) { ++second; });
    state3 = ctx3->on_state_changed([&](lpw::connection_state) { ++third; });
    state4 = ctx3->on_state_changed([&](lpw::connection_state) { ++last; });
    std::atomic_int node1_calls{}, node2_calls{};
    node1 = ctx3->on_node_removed([&](std::uint32_t) {
      node1.reset();
      ++node1_calls;
    });
    node2 = ctx3->on_node_removed([&](std::uint32_t) { ++node2_calls; });
    const int nodes = static_cast<int>(ctx3->snapshot().nodes.size());

    daemon.kill();
    check(eventually([&] { return last == 1; }, 2s), "the last subscriber is told of the loss");
    check(first == 1 && second == 1, "so are the ones around a subscription which ended");
    check(third == 0, "a subscription ended by another callback is not called");
    check(nodes > 0 && node1_calls == 1 && node2_calls == nodes, "the same for the nodes");
  }

  // 7. A reconnection is reported once, and a loss during the report is not hidden
  {
    restart();
    auto ctx3 = lpw::context::make(lpw::shared_instance());
    std::mutex mtx;
    states seen, seen_after;
    std::uint32_t generation{};
    bool lose = false;
    auto sub1 = ctx3->on_state_changed([&](lpw::connection_state s) {
      {
        std::lock_guard _{mtx};
        seen.push_back(s);
        generation = ctx3->generation();
      }
      if (lose && s == lpw::connection_state::connected)
      {
        daemon.kill();
        while (ctx3->synchronize(200ms))
          std::this_thread::sleep_for(1ms);
      }
    });
    auto sub2 = ctx3->on_state_changed([&](lpw::connection_state s) {
      std::lock_guard _{mtx};
      seen_after.push_back(s);
    });

    const auto before_reconnect = ctx3->generation();
    check(ctx3->reconnect() && ctx3->ok(), "reconnection");
    {
      std::lock_guard _{mtx};
      check(seen == states{lpw::connection_state::connected}, "a reconnection is reported once");
      check(generation == before_reconnect + 1, "with its generation");
      seen.clear();
      seen_after.clear();
    }

    lose = true;
    check(!ctx3->reconnect(), "a reconnection which is lost at once fails");
    check(!ctx3->ok(), "and does not look connected");
    const auto reported = [&](const states& got, const states& expected) {
      return eventually([&] {
        std::lock_guard _{mtx};
        return got == expected;
      }, 2s);
    };
    check(
        reported(seen, {lpw::connection_state::connected, lpw::connection_state::broken}),
        "the loss is the last state");
    check(
        reported(seen_after, {lpw::connection_state::broken}), "also for the next subscriber");
  }

  // 8. The default devices of a daemon are forgotten with it
  {
    restart(true);
    auto ctx3 = lpw::context::make(lpw::shared_instance());
    if (eventually([&] {
          return ctx3->default_audio_sink_name() == "old-sink"
                 && ctx3->default_audio_source_name() == "old-source";
        }, 2s))
    {
      daemon.kill();
      check(
          eventually([&] {
            return ctx3->default_audio_sink_name().empty()
                   && ctx3->default_audio_source_name().empty();
          }, 2s),
          "the default devices are forgotten after a loss");
      restart(true);
      check(ctx3->reconnect(), "reconnection to a daemon with default devices");
      check(
          eventually([&] { return ctx3->default_audio_sink_name() == "old-sink"; }, 2s),
          "the default devices are read again");
      restart();
      check(ctx3->reconnect() && ctx3->synchronize(), "reconnection to one without");
      check(ctx3->default_audio_sink_name().empty(), "which does not have default devices");
    }
    else
    {
      std::printf("this pipewire cannot publish default devices; skipping\n");
    }
  }

  // 9. Reconnections while there is no daemon yet
  {
    restart();
    auto ctx3 = lpw::context::make(lpw::shared_instance());
    auto ctx4 = lpw::context::make(lpw::shared_instance());
    check(ctx3->ok() && ctx4->ok(), "two connections");
    daemon.kill();
    check(!ctx3->reconnect() && !ctx3->reconnect(), "no reconnection without a daemon");
    check(!ctx4->reconnect(), "nor for the other one");
    ctx4.reset();
    restart();
    check(ctx3->reconnect() && ctx3->synchronize(), "reconnection once the daemon is back");
    check(!ctx3->snapshot().nodes.empty(), "with its graph");
  }

  std::printf("%s: pipewire_lost_connection\n", failures ? "FAIL" : "PASS");
  return failures ? EXIT_FAILURE : 0;
}
