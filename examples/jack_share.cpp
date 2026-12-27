#include "utils.hpp"

#include <libremidi/backends/jack/libjack.hpp>
#include <libremidi/configurations.hpp>
#include <libremidi/detail/memory.hpp>
#include <libremidi/libremidi.hpp>

#include <jack/jack.h>

#if defined(_WIN32) && __has_include(<winrt/base.h>)
  #include <winrt/base.h>
#endif

#include <chrono>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

struct my_app
{
  const libremidi::libjack& jack = libremidi::libjack::instance();
  libremidi::unique_handle<
      jack_client_t,
      [](void* handle) { libremidi::libjack::instance().client_close((jack_client_t*)handle); }>
      handle;

  std::optional<libremidi::observer> observer;

  std::vector<libremidi::midi_in> midiin;
  std::vector<libremidi::midi_out> midiout;

  std::vector<libremidi::jack_callback> midiin_callbacks;
  std::vector<libremidi::jack_callback> midiout_callbacks;

  my_app()
  {
    auto callback = [&](int port, const libremidi::message& message) {
      std::cout << message << std::endl;

      midiout[port].send_message(message);
    };

    // Create a JACK client which will be shared across objects
    jack_status_t status{};
    handle.reset(jack.client_open("My MIDI app", JackNoStartServer, &status));

    if (!handle)
      throw std::runtime_error("Could not start JACK client");

    // Create an observer
    observer = libremidi::observer{
        libremidi::observer_configuration{},
        libremidi::jack_observer_configuration{.context = handle.get()}};
    jack.set_process_callback(handle.get(), jack_callback, this);

    // Create our configuration
    auto api_input_config = libremidi::jack_input_configuration{
        .context = handle.get(), .set_process_func = [this](libremidi::jack_callback cb) {
      midiin_callbacks.push_back(std::move(cb));
    }};
    auto api_output_config = libremidi::jack_output_configuration{
        .context = handle.get(), .set_process_func = [this](libremidi::jack_callback cb) {
      midiout_callbacks.push_back(std::move(cb));
    }};

    // Create 16 inputs and 16 outputs
    for (int i = 0; i < 16; i++)
    {
      midiin.emplace_back(
          libremidi::input_configuration{
              .on_message = [=](const libremidi::message& msg) { callback(i, msg); }},
          api_input_config);
      if (auto err = midiin[i].open_virtual_port("Input: " + std::to_string(i)); err != stdx::error{})
        err.throw_exception();

      midiout.emplace_back(libremidi::output_configuration{}, api_output_config);
      if (auto err = midiout[i].open_virtual_port("Output: " + std::to_string(i)); err != stdx::error{})
        err.throw_exception();
    }

    // Start processing only now: jack_callback reads the lists filled above
    jack.activate(handle.get());
  }

  static int jack_callback(jack_nframes_t cnt, void* ctx)
  {
    auto& self = *(my_app*)ctx;

    // Process the midi inputs
    for (auto& cb : self.midiin_callbacks)
      cb.callback(cnt);

    // Do some other things

    // Process the midi outputs
    for (auto& cb : self.midiout_callbacks)
      cb.callback(cnt);

    return 0;
  }
};

int main()
try
{
#if defined(_WIN32) && __has_include(<winrt/base.h>)
  // Necessary for using WinUWP and WinMIDI, must be done as early as possible in your main()
  winrt::init_apartment();
#endif

  my_app app{};

  for (;;)
    std::this_thread::sleep_for(std::chrono::seconds(1));
}
catch (const std::exception& error)
{
  std::cerr << error.what() << std::endl;
  return EXIT_FAILURE;
}
