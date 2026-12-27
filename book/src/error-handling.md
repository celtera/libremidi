# Error handling

The default error handling in the real-time API is done with an error type inspired from the proposed [std::error](https://github.com/charles-salvia/std_error). It has the advantage of working correctly in a header-only library unlike standard `std::error_code` and easily allows turning the error into an exception if needed, as well as getting back the original host API error code if any, for instance an ALSA or WinMM error code.

Example: 
```cpp
if (auto err = midiin.open_port(pi[0]); err != stdx::error{}) {
  std::print("{}", err.message());
  if(err == std::errc::bad_argument)
    err.throw_exception();
  // etc.
}
```

On WinMM, if the driver still has queued output when `midi_out::close_port()`
is called, the pending buffers are cancelled with `midiOutReset` and the close
is attempted once more. If the driver still refuses, the error (e.g.
`MIDIERR_STILLPLAYING` in the WinMM error domain) is returned and a warning is
emitted. The `midi_out` object gives the port up in any case, and can open
another one. The driver may however keep the device open: opening the same port
again can then fail with `MMSYSERR_ALLOCATED` until the process exits.

`midi_in::close_port()` does the same when the driver still refuses to close
after 50 ms: the error is returned with a warning, the `midi_in` can open
another port, and nothing more is received from the device. The few buffers that
the driver may still be using are leaked on purpose.

Sending a sysex on WinMM waits until the driver has sent it. If the driver keeps
it for much longer than a MIDI cable would need (twice that time, plus two
seconds), `send_message` returns `std::errc::timed_out`. Further sysex messages
are refused with `std::errc::device_or_resource_busy` until the driver has
finished with that one; other messages are still sent.

## Error callbacks

It is also possible to set a callback function which will be invoked upon error, for the `midi_in`, `observer` `midi_out` classes.

(Some classes may still throw, such as when creating invalid MIDI messages with the `libremidi::message` helpers, or the `observer` classes).

```cpp
// Create the configuration
libremidi::input_configuration conf{
    .on_message = /* usual message callback */
  , .on_error = [] (libremidi::midi_error code, std::string_view info) {
      // ... log error however you want
    }
  , .on_warning = [] (libremidi::midi_error code, std::string_view info) {
      // ... log warning however you want
    }
};

// Create the midi object
libremidi::midi_in midi{conf};
```

Ditto for `midi_out` and `observer`.

## Error handling in the MIDI file API

In this case, due to the non-realtime nature of the code, and to make the implementation legible, error handling is done with exceptions.