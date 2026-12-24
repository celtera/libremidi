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
#include <optional>
#include <string>
#include <thread>

#include <fcntl.h>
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
  { factory = spa-node-factory
    args = { factory.name = support.node.driver node.name = Dummy-Driver
             node.group = pipewire.dummy priority.driver = 20000 } }
]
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
    std::ofstream{dir / "daemon.conf"} << daemon_config;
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

  bool start()
  {
    if (dir.empty())
      return false;
    const auto socket = dir / "pipewire-0";
    std::error_code ec;
    fs::remove(socket, ec);

    const std::string conf = (dir / "daemon.conf").string();
    pid = fork();
    if (pid == 0)
    {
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

  std::thread([dir = daemon.dir, pid = daemon.pid] {
    std::this_thread::sleep_for(60s);
    std::fprintf(stderr, "FAIL: watchdog timeout - likely deadlock\n");
    ::kill(pid, SIGKILL);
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

  std::printf("%s: pipewire_lost_connection\n", failures ? "FAIL" : "PASS");
  return failures ? EXIT_FAILURE : 0;
}
