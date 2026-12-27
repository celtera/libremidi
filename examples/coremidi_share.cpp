#include "utils.hpp"

#include <libremidi/configurations.hpp>
#include <libremidi/libremidi.hpp>

#include <CoreMIDI/CoreMIDI.h>

#include <chrono>
#include <iostream>
#include <thread>

struct my_app
{
  MIDIClientRef handle;

  // The inputs send to the outputs: they are destroyed first
  std::vector<libremidi::midi_out> midiout;
  std::vector<libremidi::midi_in> midiin;

  my_app()
  {
    auto callback = [&](int port, const libremidi::message& msg) {
      std::cout << msg << std::endl;
      midiout[port].send_message(msg);
    };

    auto res = MIDIClientCreate(CFSTR("My App"), 0, 0, &handle);
    if (res != noErr)
      throw std::runtime_error("Could not start CoreMIDI");

    // Create our configuration
    auto api_input_config = libremidi::coremidi_input_configuration{.context = handle};
    auto api_output_config = libremidi::coremidi_output_configuration{.context = handle};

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
  }

  ~my_app() { MIDIClientDispose(handle); }
};

int main()
try
{
  my_app app{};

  for (;;)
    std::this_thread::sleep_for(std::chrono::seconds(1));
}
catch (const std::exception& error)
{
  std::cerr << error.what() << std::endl;
  return EXIT_FAILURE;
}
