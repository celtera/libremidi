#pragma once
#include <libremidi/config.hpp>

#include <chrono>
#include <functional>

NAMESPACE_LIBREMIDI
{

struct winmm_input_configuration
{
  int sysex_buffer_size = 1024;
  int sysex_buffer_count = 4;
};

struct winmm_output_configuration
{
};

struct poll_parameters
{
  std::function<void()> callback;
};

struct winmm_observer_configuration
{
  std::chrono::milliseconds poll_period{100};

  //! If set, the observer starts no thread: it passes the function that looks
  //! for port changes, to be called by the application.
  //! Not called for an observer that has no changes to report (no port-added or
  //! port-removed callback, or hardware ports not tracked): do not assume that
  //! a function was received.
  std::function<void(const poll_parameters&)> manual_poll;
};

}
