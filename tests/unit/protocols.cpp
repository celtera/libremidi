#include "../include_catch.hpp"

#include <libremidi/protocols/mmc.hpp>
#include <libremidi/protocols/mpe.hpp>
#include <libremidi/protocols/msc.hpp>
#include <libremidi/protocols/mvc.hpp>
#include <libremidi/protocols/remote_control.hpp>

// MMC Tests

TEST_CASE("MMC message building", "[mmc]")
{
  libremidi::mmc_protocol mmc;
  mmc.device_id = 0x7F;

  SECTION("simple transport commands")
  {
    auto msg = mmc.make_command(libremidi::mmc_protocol::command_id::play);
    REQUIRE(msg.size() == 6);
    REQUIRE(msg[0] == 0xF0);
    REQUIRE(msg[1] == 0x7F);
    REQUIRE(msg[2] == 0x7F);
    REQUIRE(msg[3] == 0x06);
    REQUIRE(msg[4] == 0x02); // play
    REQUIRE(msg[5] == 0xF7);

    auto stop_msg = mmc.make_command(libremidi::mmc_protocol::command_id::stop);
    REQUIRE(stop_msg[4] == 0x01);

    auto pause_msg = mmc.make_command(libremidi::mmc_protocol::command_id::pause);
    REQUIRE(pause_msg[4] == 0x09);

    auto ff_msg = mmc.make_command(libremidi::mmc_protocol::command_id::fast_forward);
    REQUIRE(ff_msg[4] == 0x04);

    auto rw_msg = mmc.make_command(libremidi::mmc_protocol::command_id::rewind);
    REQUIRE(rw_msg[4] == 0x05);
  }

  SECTION("locate with SMPTE timecode")
  {
    auto msg = mmc.make_locate(1, 30, 45, 24, 0);
    REQUIRE(msg.size() == 13);
    REQUIRE(msg[0] == 0xF0);
    REQUIRE(msg[4] == 0x44); // locate
    REQUIRE(msg[5] == 0x06); // info field byte count
    REQUIRE(msg[6] == 0x01); // standard sub-command
    REQUIRE(msg[7] == 1);    // hr
    REQUIRE(msg[8] == 30);   // min
    REQUIRE(msg[9] == 45);   // sec
    REQUIRE(msg[10] == 24);  // frames
    REQUIRE(msg[11] == 0);   // subframes
    REQUIRE(msg[12] == 0xF7);
  }

  SECTION("specific device ID")
  {
    mmc.device_id = 0x05;
    auto msg = mmc.make_command(libremidi::mmc_protocol::command_id::play);
    REQUIRE(msg[2] == 0x05);
  }
}

TEST_CASE("MMC input parsing", "[mmc]")
{
  libremidi::mmc_protocol::command_variant received;
  bool called = false;
  libremidi::mmc_processor proc{{
      .midi_out = [](libremidi::message&&) {},
      .on_command = [&](const auto& v) { received = v; called = true; },
  }};

  SECTION("parse transport commands")
  {
    libremidi::message msg{0xF0, 0x7F, 0x7F, 0x06, 0x02, 0xF7};
    proc.on_midi(msg);
    REQUIRE(called);
    auto* play = libremidi::get_if<libremidi::mmc_protocol::play>(&received);
    REQUIRE(play != nullptr);
    REQUIRE(play->target_device == 0x7F);
  }

  SECTION("parse stop")
  {
    proc.on_midi(libremidi::message{0xF0, 0x7F, 0x7F, 0x06, 0x01, 0xF7});
    REQUIRE(libremidi::get_if<libremidi::mmc_protocol::stop>(&received) != nullptr);
  }

  SECTION("parse record strobe and exit")
  {
    proc.on_midi(libremidi::message{0xF0, 0x7F, 0x7F, 0x06, 0x06, 0xF7});
    REQUIRE(libremidi::get_if<libremidi::mmc_protocol::record_strobe>(&received) != nullptr);

    proc.on_midi(libremidi::message{0xF0, 0x7F, 0x7F, 0x06, 0x07, 0xF7});
    REQUIRE(libremidi::get_if<libremidi::mmc_protocol::record_exit>(&received) != nullptr);
  }

  SECTION("parse locate with SMPTE")
  {
    libremidi::message msg{0xF0, 0x7F, 0x7F, 0x06, 0x44, 0x06, 0x01, 10, 20, 30, 15, 0, 0xF7};
    proc.on_midi(msg);
    auto* loc = libremidi::get_if<libremidi::mmc_protocol::locate>(&received);
    REQUIRE(loc != nullptr);
    REQUIRE(loc->hr == 10);
    REQUIRE(loc->min == 20);
    REQUIRE(loc->sec == 30);
    REQUIRE(loc->frames == 15);
    REQUIRE(loc->subframes == 0);
  }

  SECTION("device ID filtering")
  {
    proc.impl.device_id = 0x05;

    // Message to device 0x05 should be accepted
    proc.on_midi(libremidi::message{0xF0, 0x7F, 0x05, 0x06, 0x02, 0xF7});
    REQUIRE(called);

    // Broadcast 0x7F should also be accepted
    called = false;
    proc.on_midi(libremidi::message{0xF0, 0x7F, 0x7F, 0x06, 0x02, 0xF7});
    REQUIRE(called);

    // Message to device 0x03 should be ignored
    called = false;
    proc.on_midi(libremidi::message{0xF0, 0x7F, 0x03, 0x06, 0x02, 0xF7});
    REQUIRE_FALSE(called);
  }

  SECTION("non-SysEx messages are ignored")
  {
    proc.on_midi(libremidi::message{0x90, 0x3C, 0x7F}); // Note On
    REQUIRE_FALSE(called);
  }

  SECTION("roundtrip: build then parse")
  {
    libremidi::mmc_protocol builder;
    builder.device_id = 0x7F;

    auto msg = builder.make_locate(2, 15, 30, 12, 3);
    proc.on_midi(msg);
    auto* loc = libremidi::get_if<libremidi::mmc_protocol::locate>(&received);
    REQUIRE(loc != nullptr);
    REQUIRE(loc->hr == 2);
    REQUIRE(loc->min == 15);
    REQUIRE(loc->sec == 30);
    REQUIRE(loc->frames == 12);
    REQUIRE(loc->subframes == 3);
  }
}

// MSC Tests

TEST_CASE("MSC command_format values match RP-002 spec", "[msc]")
{
  using cf = libremidi::msc_protocol::command_format;
  // Verify critical hex values from RP-002 spec table
  REQUIRE(static_cast<uint8_t>(cf::lighting) == 0x01);
  REQUIRE(static_cast<uint8_t>(cf::chasers) == 0x06);
  REQUIRE(static_cast<uint8_t>(cf::sound) == 0x10);
  REQUIRE(static_cast<uint8_t>(cf::machinery) == 0x20);
  REQUIRE(static_cast<uint8_t>(cf::rigging) == 0x21);
  REQUIRE(static_cast<uint8_t>(cf::video) == 0x30);
  REQUIRE(static_cast<uint8_t>(cf::projection) == 0x40);
  REQUIRE(static_cast<uint8_t>(cf::process_control) == 0x50);
  REQUIRE(static_cast<uint8_t>(cf::pyro) == 0x60);
  REQUIRE(static_cast<uint8_t>(cf::all_types) == 0x7F);
}

TEST_CASE("MSC message building", "[msc]")
{
  libremidi::msc_protocol msc;
  msc.format = libremidi::msc_protocol::command_format::lighting;

  SECTION("GO with cue number")
  {
    auto msg = msc.make_command(libremidi::msc_protocol::command_id::go, "1");
    // F0 7F 7F 02 01 01 31 F7
    REQUIRE(msg.size() == 8);
    REQUIRE(msg[3] == 0x02); // MSC sub-ID
    REQUIRE(msg[4] == 0x01); // lighting
    REQUIRE(msg[5] == 0x01); // go
    REQUIRE(msg[6] == 0x31); // ASCII '1'
    REQUIRE(msg[7] == 0xF7);
  }

  SECTION("GO with cue number and list")
  {
    auto msg = msc.make_command(libremidi::msc_protocol::command_id::go, "1.5", "2");
    // F0 7F 7F 02 01 01 31 2E 35 00 32 F7
    REQUIRE(msg.size() == 12);
    REQUIRE(msg[6] == 0x31);  // '1'
    REQUIRE(msg[7] == 0x2E);  // '.'
    REQUIRE(msg[8] == 0x35);  // '5'
    REQUIRE(msg[9] == 0x00);  // delimiter
    REQUIRE(msg[10] == 0x32); // '2'
    REQUIRE(msg[11] == 0xF7);
  }

  SECTION("command without cue data")
  {
    auto msg = msc.make_command(libremidi::msc_protocol::command_id::reset);
    REQUIRE(msg.size() == 7);
    REQUIRE(msg[5] == 0x0A); // reset
    REQUIRE(msg[6] == 0xF7);
  }

  SECTION("timed GO with time and cue")
  {
    auto msg = msc.make_timed_go(1, 2, 3, 4, 5, "10");
    // F0 7F 7F 02 01 04 01 02 03 04 05 31 30 F7
    REQUIRE(msg.size() == 14);
    REQUIRE(msg[5] == 0x04);  // timed_go
    REQUIRE(msg[6] == 1);     // hh
    REQUIRE(msg[7] == 2);     // mm
    REQUIRE(msg[8] == 3);     // ss
    REQUIRE(msg[9] == 4);     // fr
    REQUIRE(msg[10] == 5);    // ff
    REQUIRE(msg[11] == 0x31); // '1'
    REQUIRE(msg[12] == 0x30); // '0'
    REQUIRE(msg[13] == 0xF7);
  }

  SECTION("different command formats use correct hex values")
  {
    msc.format = libremidi::msc_protocol::command_format::video;
    auto msg = msc.make_command(libremidi::msc_protocol::command_id::go, "1");
    REQUIRE(msg[4] == 0x30); // video = 0x30

    msc.format = libremidi::msc_protocol::command_format::pyro;
    msg = msc.make_command(libremidi::msc_protocol::command_id::fire, "1");
    REQUIRE(msg[4] == 0x60); // pyro = 0x60
    REQUIRE(msg[5] == 0x07); // fire

    msc.format = libremidi::msc_protocol::command_format::machinery;
    msg = msc.make_command(libremidi::msc_protocol::command_id::go, "1");
    REQUIRE(msg[4] == 0x20); // machinery = 0x20

    msc.format = libremidi::msc_protocol::command_format::projection;
    msg = msc.make_command(libremidi::msc_protocol::command_id::go, "1");
    REQUIRE(msg[4] == 0x40); // projection = 0x40

    msc.format = libremidi::msc_protocol::command_format::process_control;
    msg = msc.make_command(libremidi::msc_protocol::command_id::go, "1");
    REQUIRE(msg[4] == 0x50); // process_control = 0x50
  }

  SECTION("sound commands")
  {
    msc.format = libremidi::msc_protocol::command_format::sound;
    auto msg = msc.make_command(libremidi::msc_protocol::command_id::start_clock, "1");
    REQUIRE(msg[4] == 0x10); // sound
    REQUIRE(msg[5] == 0x15); // start_clock
  }
}

TEST_CASE("MSC input parsing", "[msc]")
{
  libremidi::msc_protocol::command_variant received;
  bool called = false;
  libremidi::msc_processor proc{{
      .midi_out = [](libremidi::message&&) {},
      .on_command = [&](const auto& v) { received = v; called = true; },
  }};

  SECTION("parse GO with cue number")
  {
    // GO "1" for lighting
    proc.on_midi(libremidi::message{0xF0, 0x7F, 0x7F, 0x02, 0x01, 0x01, 0x31, 0xF7});
    auto* go = libremidi::get_if<libremidi::msc_protocol::go>(&received);
    REQUIRE(go != nullptr);
    REQUIRE(go->cue_number == "1");
    REQUIRE(go->format == libremidi::msc_protocol::command_format::lighting);
    REQUIRE(go->cue_list.empty());
    REQUIRE(go->cue_path.empty());
  }

  SECTION("parse GO with cue number and list")
  {
    proc.on_midi(libremidi::message{
        0xF0, 0x7F, 0x7F, 0x02, 0x01, 0x01, 0x31, 0x2E, 0x35, 0x00, 0x32, 0xF7});
    auto* go = libremidi::get_if<libremidi::msc_protocol::go>(&received);
    REQUIRE(go != nullptr);
    REQUIRE(go->cue_number == "1.5");
    REQUIRE(go->cue_list == "2");
  }

  SECTION("parse all general command types")
  {
    proc.on_midi(libremidi::message{0xF0, 0x7F, 0x7F, 0x02, 0x7F, 0x02, 0xF7});
    REQUIRE(libremidi::get_if<libremidi::msc_protocol::stop>(&received) != nullptr);

    proc.on_midi(libremidi::message{0xF0, 0x7F, 0x7F, 0x02, 0x7F, 0x03, 0xF7});
    REQUIRE(libremidi::get_if<libremidi::msc_protocol::resume>(&received) != nullptr);

    proc.on_midi(libremidi::message{0xF0, 0x7F, 0x7F, 0x02, 0x7F, 0x05, 0xF7});
    REQUIRE(libremidi::get_if<libremidi::msc_protocol::load>(&received) != nullptr);

    proc.on_midi(libremidi::message{0xF0, 0x7F, 0x7F, 0x02, 0x7F, 0x07, 0xF7});
    REQUIRE(libremidi::get_if<libremidi::msc_protocol::fire>(&received) != nullptr);

    proc.on_midi(libremidi::message{0xF0, 0x7F, 0x7F, 0x02, 0x7F, 0x08, 0xF7});
    REQUIRE(libremidi::get_if<libremidi::msc_protocol::all_off>(&received) != nullptr);

    proc.on_midi(libremidi::message{0xF0, 0x7F, 0x7F, 0x02, 0x7F, 0x0A, 0xF7});
    REQUIRE(libremidi::get_if<libremidi::msc_protocol::reset>(&received) != nullptr);

    proc.on_midi(libremidi::message{0xF0, 0x7F, 0x7F, 0x02, 0x7F, 0x0B, 0xF7});
    REQUIRE(libremidi::get_if<libremidi::msc_protocol::go_off>(&received) != nullptr);
  }

  SECTION("parse sound commands")
  {
    proc.on_midi(libremidi::message{0xF0, 0x7F, 0x7F, 0x02, 0x10, 0x15, 0x31, 0xF7});
    auto* sc = libremidi::get_if<libremidi::msc_protocol::start_clock>(&received);
    REQUIRE(sc != nullptr);
    REQUIRE(sc->cue_number == "1");
    REQUIRE(sc->format == libremidi::msc_protocol::command_format::sound);

    proc.on_midi(libremidi::message{0xF0, 0x7F, 0x7F, 0x02, 0x10, 0x16, 0xF7});
    REQUIRE(libremidi::get_if<libremidi::msc_protocol::stop_clock>(&received) != nullptr);

    proc.on_midi(libremidi::message{0xF0, 0x7F, 0x7F, 0x02, 0x10, 0x10, 0xF7});
    REQUIRE(libremidi::get_if<libremidi::msc_protocol::go_jam_clock>(&received) != nullptr);

    proc.on_midi(libremidi::message{0xF0, 0x7F, 0x7F, 0x02, 0x10, 0x1B, 0xF7});
    REQUIRE(libremidi::get_if<libremidi::msc_protocol::open_cue_list>(&received) != nullptr);
  }

  SECTION("parse TIMED_GO")
  {
    // TIMED_GO with time (10:20:30:15.0) and cue "1"
    proc.on_midi(
        libremidi::message{0xF0, 0x7F, 0x7F, 0x02, 0x7F, 0x04, 10, 20, 30, 15, 0, 0x31, 0xF7});
    auto* tg = libremidi::get_if<libremidi::msc_protocol::timed_go>(&received);
    REQUIRE(tg != nullptr);
    REQUIRE(tg->hours == 10);
    REQUIRE(tg->minutes == 20);
    REQUIRE(tg->seconds == 30);
    REQUIRE(tg->frames == 15);
    REQUIRE(tg->fractional_frames == 0);
    REQUIRE(tg->cue_number == "1");
  }

  SECTION("parse TIMED_GO without cue data")
  {
    proc.on_midi(
        libremidi::message{0xF0, 0x7F, 0x7F, 0x02, 0x7F, 0x04, 1, 2, 3, 4, 5, 0xF7});
    auto* tg = libremidi::get_if<libremidi::msc_protocol::timed_go>(&received);
    REQUIRE(tg != nullptr);
    REQUIRE(tg->hours == 1);
    REQUIRE(tg->cue_number.empty());
  }

  SECTION("device ID filtering")
  {
    proc.impl.device_id = 0x05;

    proc.on_midi(libremidi::message{0xF0, 0x7F, 0x05, 0x02, 0x7F, 0x01, 0xF7});
    REQUIRE(called);

    called = false;
    proc.on_midi(libremidi::message{0xF0, 0x7F, 0x03, 0x02, 0x7F, 0x01, 0xF7});
    REQUIRE_FALSE(called);
  }

  SECTION("roundtrip: build then parse")
  {
    libremidi::msc_protocol builder;
    builder.format = libremidi::msc_protocol::command_format::video;

    auto msg = builder.make_command(libremidi::msc_protocol::command_id::go, "42.5", "3");
    proc.on_midi(msg);
    auto* go = libremidi::get_if<libremidi::msc_protocol::go>(&received);
    REQUIRE(go != nullptr);
    REQUIRE(go->cue_number == "42.5");
    REQUIRE(go->cue_list == "3");
    REQUIRE(go->format == libremidi::msc_protocol::command_format::video);
  }

  SECTION("roundtrip: timed_go build then parse")
  {
    libremidi::msc_protocol builder;
    builder.format = libremidi::msc_protocol::command_format::all_types;

    auto msg = builder.make_timed_go(1, 30, 45, 24, 12, "100", "5");
    proc.on_midi(msg);
    auto* tg = libremidi::get_if<libremidi::msc_protocol::timed_go>(&received);
    REQUIRE(tg != nullptr);
    REQUIRE(tg->hours == 1);
    REQUIRE(tg->minutes == 30);
    REQUIRE(tg->seconds == 45);
    REQUIRE(tg->frames == 24);
    REQUIRE(tg->fractional_frames == 12);
    REQUIRE(tg->cue_number == "100");
    REQUIRE(tg->cue_list == "5");
  }
}

// MVC Tests

TEST_CASE("MVC control enum matches RP-050 defaults", "[mvc]")
{
  using c = libremidi::mvc_protocol::control;
  // RP-050 Section 2.2.1 default CC assignments
  REQUIRE(static_cast<uint8_t>(c::bank_select_msb) == 0);
  REQUIRE(static_cast<uint8_t>(c::dissolve_time_msb) == 5);
  REQUIRE(static_cast<uint8_t>(c::bank_select_lsb) == 32);
  REQUIRE(static_cast<uint8_t>(c::dissolve_time_lsb) == 37);
  REQUIRE(static_cast<uint8_t>(c::effect_control_1) == 71);
  REQUIRE(static_cast<uint8_t>(c::effect_control_2) == 73);
  REQUIRE(static_cast<uint8_t>(c::effect_control_3) == 74);
  REQUIRE(static_cast<uint8_t>(c::reset) == 121);
}

TEST_CASE("MVC SysEx checksum", "[mvc]")
{
  // Enable: address 10 00 00, data 01
  // Sum = 0x10 + 0x00 + 0x00 + 0x01 = 0x11
  // Checksum = (128 - 0x11) % 128 = 0x6F
  const uint8_t enable_payload[] = {0x10, 0x00, 0x00, 0x01};
  REQUIRE(libremidi::mvc_protocol::compute_checksum(enable_payload) == 0x6F);

  // Disable: address 10 00 00, data 00
  // Sum = 0x10
  // Checksum = (128 - 0x10) % 128 = 0x70
  const uint8_t disable_payload[] = {0x10, 0x00, 0x00, 0x00};
  REQUIRE(libremidi::mvc_protocol::compute_checksum(disable_payload) == 0x70);
}

TEST_CASE("MVC message building", "[mvc]")
{
  libremidi::mvc_protocol mvc;
  mvc.device_id = 0x00;

  SECTION("enable SysEx with Data Set format")
  {
    auto msg = mvc.make_enable();
    // F0 7E 00 0C 01 10 00 00 01 6F F7
    REQUIRE(msg.size() == 11);
    REQUIRE(msg[0] == 0xF0);
    REQUIRE(msg[1] == 0x7E);  // Non-Real-Time
    REQUIRE(msg[2] == 0x00);  // device ID
    REQUIRE(msg[3] == 0x0C);  // MVC sub-ID
    REQUIRE(msg[4] == 0x01);  // version 1.0
    REQUIRE(msg[5] == 0x10);  // address hi
    REQUIRE(msg[6] == 0x00);  // address mid
    REQUIRE(msg[7] == 0x00);  // address lo
    REQUIRE(msg[8] == 0x01);  // data: enable
    REQUIRE(msg[9] == 0x6F);  // checksum
    REQUIRE(msg[10] == 0xF7);
  }

  SECTION("disable SysEx with Data Set format")
  {
    auto msg = mvc.make_disable();
    REQUIRE(msg.size() == 11);
    REQUIRE(msg[8] == 0x00);  // data: disable
    REQUIRE(msg[9] == 0x70);  // checksum
  }

  SECTION("specific device ID")
  {
    mvc.device_id = 0x10;
    auto msg = mvc.make_enable();
    REQUIRE(msg[2] == 0x10);
  }
}

TEST_CASE("MVC input parsing", "[mvc]")
{
  libremidi::mvc_protocol::event_variant received;
  bool called = false;
  libremidi::mvc_processor proc{{
      .midi_out = [](libremidi::message&&) {},
      .on_event = [&](const auto& v) { received = v; called = true; },
  }};

  SECTION("parse enable SysEx with checksum")
  {
    // F0 7E 00 0C 01 10 00 00 01 6F F7
    proc.on_midi(
        libremidi::message{0xF0, 0x7E, 0x00, 0x0C, 0x01, 0x10, 0x00, 0x00, 0x01, 0x6F, 0xF7});
    auto* en = libremidi::get_if<libremidi::mvc_protocol::enable_mvc>(&received);
    REQUIRE(en != nullptr);
    REQUIRE(en->target_device == 0x00);
  }

  SECTION("parse disable SysEx")
  {
    proc.on_midi(
        libremidi::message{0xF0, 0x7E, 0x00, 0x0C, 0x01, 0x10, 0x00, 0x00, 0x00, 0x70, 0xF7});
    REQUIRE(libremidi::get_if<libremidi::mvc_protocol::disable_mvc>(&received) != nullptr);
  }

  SECTION("reject SysEx with bad checksum")
  {
    proc.on_midi(
        libremidi::message{0xF0, 0x7E, 0x00, 0x0C, 0x01, 0x10, 0x00, 0x00, 0x01, 0x00, 0xF7});
    REQUIRE_FALSE(called);
  }

  SECTION("accept SysEx without checksum (10 bytes, interop with tschiemer/midimessage)")
  {
    // F0 7E 00 0C 01 10 00 00 01 F7 (no checksum byte)
    proc.on_midi(
        libremidi::message{0xF0, 0x7E, 0x00, 0x0C, 0x01, 0x10, 0x00, 0x00, 0x01, 0xF7});
    auto* en = libremidi::get_if<libremidi::mvc_protocol::enable_mvc>(&received);
    REQUIRE(en != nullptr);
  }

  SECTION("parse Note On as clip trigger")
  {
    proc.on_midi(libremidi::message{0x90, 0x3C, 0x7F}); // ch1, note 60, vel 127
    auto* clip = libremidi::get_if<libremidi::mvc_protocol::clip_trigger>(&received);
    REQUIRE(clip != nullptr);
    REQUIRE(clip->channel == 1);
    REQUIRE(clip->note == 0x3C);
    REQUIRE(clip->pressed == true);
  }

  SECTION("parse Note On with velocity 0 as release")
  {
    proc.on_midi(libremidi::message{0x90, 0x3C, 0x00});
    auto* clip = libremidi::get_if<libremidi::mvc_protocol::clip_trigger>(&received);
    REQUIRE(clip != nullptr);
    REQUIRE(clip->pressed == false);
  }

  SECTION("parse Note Off as clip release")
  {
    proc.on_midi(libremidi::message{0x80, 0x3C, 0x40});
    auto* clip = libremidi::get_if<libremidi::mvc_protocol::clip_trigger>(&received);
    REQUIRE(clip != nullptr);
    REQUIRE(clip->pressed == false);
  }

  SECTION("parse CC as control change with raw cc number")
  {
    // CC 71 (Effect Control 1), value 100
    proc.on_midi(libremidi::message{0xB0, 71, 100});
    auto* cc = libremidi::get_if<libremidi::mvc_protocol::control_change>(&received);
    REQUIRE(cc != nullptr);
    REQUIRE(cc->channel == 1);
    REQUIRE(cc->cc == 71);
    REQUIRE(cc->value == 100);

    // CC 5 (Dissolve Time MSB)
    proc.on_midi(libremidi::message{0xB0, 5, 64});
    cc = libremidi::get_if<libremidi::mvc_protocol::control_change>(&received);
    REQUIRE(cc != nullptr);
    REQUIRE(cc->cc == static_cast<uint8_t>(libremidi::mvc_protocol::control::dissolve_time_msb));
  }

  SECTION("parse CC 121 as reset")
  {
    proc.on_midi(libremidi::message{0xB0, 121, 0});
    auto* cc = libremidi::get_if<libremidi::mvc_protocol::control_change>(&received);
    REQUIRE(cc != nullptr);
    REQUIRE(cc->cc == static_cast<uint8_t>(libremidi::mvc_protocol::control::reset));
    REQUIRE(cc->value == 0);
  }

  SECTION("parse Program Change as clip select")
  {
    proc.on_midi(libremidi::message{0xC0, 0x05});
    auto* pc = libremidi::get_if<libremidi::mvc_protocol::clip_select>(&received);
    REQUIRE(pc != nullptr);
    REQUIRE(pc->channel == 1);
    REQUIRE(pc->program == 5);
  }

  SECTION("parse Pitch Bend as playback speed")
  {
    // Center value (8192) = normal speed
    proc.on_midi(libremidi::message{0xE0, 0x00, 0x40});
    auto* pb = libremidi::get_if<libremidi::mvc_protocol::playback_speed>(&received);
    REQUIRE(pb != nullptr);
    REQUIRE(pb->channel == 1);
    REQUIRE(pb->value == 8192);
  }

  SECTION("parse Pitch Bend extremes")
  {
    proc.on_midi(libremidi::message{0xE0, 0x00, 0x00});
    auto* pb = libremidi::get_if<libremidi::mvc_protocol::playback_speed>(&received);
    REQUIRE(pb != nullptr);
    REQUIRE(pb->value == 0);

    proc.on_midi(libremidi::message{0xE0, 0x7F, 0x7F});
    pb = libremidi::get_if<libremidi::mvc_protocol::playback_speed>(&received);
    REQUIRE(pb != nullptr);
    REQUIRE(pb->value == 16383);
  }

  SECTION("SysEx device ID filtering")
  {
    proc.impl.device_id = 0x05;

    // Correct device ID
    proc.on_midi(libremidi::message{
        0xF0, 0x7E, 0x05, 0x0C, 0x01, 0x10, 0x00, 0x00, 0x01, 0x6F, 0xF7});
    REQUIRE(called);

    // Wrong device ID
    called = false;
    proc.on_midi(libremidi::message{
        0xF0, 0x7E, 0x03, 0x0C, 0x01, 0x10, 0x00, 0x00, 0x01, 0x6F, 0xF7});
    REQUIRE_FALSE(called);

    // Broadcast 0x7F should be accepted
    called = false;
    proc.on_midi(libremidi::message{
        0xF0, 0x7E, 0x7F, 0x0C, 0x01, 0x10, 0x00, 0x00, 0x01, 0x6F, 0xF7});
    REQUIRE(called);
  }

  SECTION("roundtrip: build enable then parse")
  {
    libremidi::mvc_protocol builder;
    builder.device_id = 0x00;
    auto msg = builder.make_enable();
    proc.impl.device_id = 0x00;
    proc.on_midi(msg);
    REQUIRE(libremidi::get_if<libremidi::mvc_protocol::enable_mvc>(&received) != nullptr);
  }
}

TEST_CASE("MVC processor output", "[mvc]")
{
  std::vector<libremidi::message> sent;
  libremidi::mvc_processor proc{{
      .midi_out = [&](libremidi::message&& m) { sent.push_back(std::move(m)); },
      .on_event = [](auto&&) {},
  }};

  SECTION("enable sends correct SysEx")
  {
    proc.enable();
    REQUIRE(sent.size() == 1);
    REQUIRE(sent[0].size() == 11);
    REQUIRE(sent[0][1] == 0x7E);
    REQUIRE(sent[0][4] == 0x01); // version
    REQUIRE(sent[0][8] == 0x01); // enable
  }

  SECTION("trigger_clip sends Note On")
  {
    proc.trigger_clip(1, 60, 100);
    REQUIRE(sent.size() == 1);
    REQUIRE(sent[0].get_message_type() == libremidi::message_type::NOTE_ON);
    REQUIRE(sent[0].get_channel() == 1);
    REQUIRE(sent[0][1] == 60);
    REQUIRE(sent[0][2] == 100);
  }

  SECTION("stop_clip sends Note Off")
  {
    proc.stop_clip(1, 60);
    REQUIRE(sent.size() == 1);
    REQUIRE(sent[0].get_message_type() == libremidi::message_type::NOTE_OFF);
  }

  SECTION("set_control sends CC")
  {
    proc.set_control(
        1, static_cast<uint8_t>(libremidi::mvc_protocol::control::effect_control_1), 100);
    REQUIRE(sent.size() == 1);
    REQUIRE(sent[0].get_message_type() == libremidi::message_type::CONTROL_CHANGE);
    REQUIRE(sent[0][1] == 71); // CC 71
    REQUIRE(sent[0][2] == 100);
  }

  SECTION("select_clip sends Program Change")
  {
    proc.select_clip(1, 5);
    REQUIRE(sent.size() == 1);
    REQUIRE(sent[0].get_message_type() == libremidi::message_type::PROGRAM_CHANGE);
    REQUIRE(sent[0][1] == 5);
  }

  SECTION("set_playback_speed sends Pitch Bend")
  {
    proc.set_playback_speed(1, 8192);
    REQUIRE(sent.size() == 1);
    REQUIRE(sent[0].get_message_type() == libremidi::message_type::PITCH_BEND);
  }
}

TEST_CASE("MCU client validates frames and owns its version", "[mcu]")
{
  std::vector<libremidi::message> sent;
  int versions{}, errors{};
  libremidi::rcp_configuration config;
  config.midi_out = [&](auto&& msg) { sent.push_back(std::move(msg)); };
  config.on_version = [&](auto, auto) { ++versions; };
  config.on_error = [&](auto&&...) { ++errors; };
  libremidi::remote_control_client_processor client{std::move(config)};
  {
    libremidi::message reply{0xf0, 0, 0, 0x66, 0x14, 0x14, 1, 2, 3, 4, 5, 0xf7};
    client.on_midi(reply);
    reply.bytes[6] = 0;
  }
  const std::array<uint8_t, 5> version{1, 2, 3, 4, 5};
  CHECK(std::ranges::equal(client.get_version(), version));
  client.on_midi({0xf0, 0, 0, 0x66, 0x14, 0x14, 6, 7, 0xf7});
  client.on_midi({0xf0, 0, 0, 0x66, 0x14, 0x14, 1, 2, 3, 4, 5, 6, 0xf7});
  client.on_midi({0xf0, 0, 0, 0x66, 0x14, 0x14, 1, 2, 3, 4, 5, 0});
  client.on_midi({0xf0, 0, 0, 0x66, 0x7f, 0x14, 1, 2, 3, 4, 5, 0xf7});
  client.on_midi({0xf0, 0, 0, 0x66, 0x14, 0xf7});
  CHECK(errors >= 2);
  CHECK(versions == 1);
  CHECK(std::ranges::equal(client.get_version(), version));
  client.on_midi({0xf0, 0, 0, 0x66, 0x10, 1, 1, 2, 3, 4, 5, 6, 7, 0, 0, 0, 0, 0xf7});
  REQUIRE(sent.size() == 1);
  REQUIRE(sent.front().size() > 5);
  CHECK(sent.front()[4] == 0x10);
  CHECK(sent.front()[5] == 2);
  sent.clear();
  client.update_lcd_ch_line("last", 7, 1);
  client.update_lcd_ch_line("bad row", 7, 2);
  client.update_lcd_ch_line("bad col", 8, 0);
  REQUIRE(sent.size() == 1);
  REQUIRE(sent[0].size() > 6);
  CHECK(sent[0][6] == 105);
}

TEST_CASE("MCU channel events and 14-bit fader round trip", "[mcu]")
{
  libremidi::message wire;
  int controls{}, faders{};
  std::vector<bool> commands;
  int channel{}, position{};
  libremidi::rcp_configuration config;
  config.midi_out = [&](auto&& msg) { wire = std::move(msg); };
  config.on_command = [&](auto, bool pressed) { commands.push_back(pressed); };
  config.on_control = [&](auto, int) { ++controls; };
  config.on_fader = [&](uint8_t index, uint16_t value) {
    ++faders;
    channel = index;
    position = value;
  };
  libremidi::remote_control_client_processor client{std::move(config)};
  client.on_midi({});
  client.on_midi({0x90, 0x68});
  client.on_midi({0xb0, 0x10});
  client.on_midi({0xe0, 0x7f});
  CHECK(commands.empty());
  CHECK(controls == 0);
  CHECK(faders == 0);
  client.on_midi({0x90, 0x68, 127});
  client.on_midi({0x80, 0x68, 0});
  client.on_midi({0x90, 0x68, 0});
  CHECK(commands == std::vector<bool>{true, false});
  for(int index : {0, 7, 8})
  {
    for(int value : {0, 1, 127, 128, 8192, 16383})
    {
      client.fader(index, value);
      REQUIRE(wire.size() == 3);
      CHECK(wire[0] == 0xe0 + index);
      client.on_midi(wire);
      CHECK(channel == index);
      CHECK(position == value);
    }
  }
  CHECK(faders == 18);
}

TEST_CASE("MCU protocol object has a valid device type by default", "[mcu]")
{
  // The storage is filled first, so that an uninitialized field is seen
  using rcp = libremidi::remote_control_protocol;
  alignas(rcp) unsigned char storage[sizeof(rcp)];
  std::memset(storage, 0xAB, sizeof(storage));
  auto* protocol = new (storage) rcp;
  const auto query = protocol->device_query();
  REQUIRE(query.size() == 7);
  CHECK(query[4] == 0x14);
  protocol->~rcp();
}

TEST_CASE("MCU relative values survive a round trip", "[mcu]")
{
  using rcp = libremidi::remote_control_protocol;
  for (int value = -63; value <= 63; value++)
  {
    const int midi = rcp::relative_value_to_midi(value);
    CHECK(midi >= 0);
    CHECK(midi <= 127);
    CHECK(rcp::relative_midi_to_value(midi) == value);
  }
}

TEST_CASE("MCU led rings only get valid values", "[mcu]")
{
  using rcp = libremidi::remote_control_protocol;
  std::vector<libremidi::message> sent;
  libremidi::rcp_configuration config;
  config.midi_out = [&](auto&& msg) { sent.push_back(std::move(msg)); };
  libremidi::remote_control_client_processor client{std::move(config)};

  client.vpot(7, true, rcp::led_ring_mode::mode_2, 5);
  REQUIRE(sent.size() == 1);
  CHECK(sent[0][0] == 0xb0);
  CHECK(sent[0][1] == 0x37);
  CHECK(sent[0][2] == 0b01100101);
  sent.clear();

  // A value which is too large lights the last led, and does not change the mode
  for (int value : {12, 16, 200, 255})
  {
    client.vpot(0, false, rcp::led_ring_mode::mode_0, value);
    client.vpot(0, false, rcp::led_ring_mode::mode_3, value);
    REQUIRE(sent.size() == 2);
    CHECK(sent[0][2] == 11);
    CHECK(sent[1][2] == (0b00110000 | 6));
    sent.clear();
  }

  // There is no ninth ring and no fifth mode
  client.vpot(8, false, rcp::led_ring_mode::mode_0, 1);
  client.vpot(0, false, static_cast<rcp::led_ring_mode>(4), 1);
  CHECK(sent.empty());
}

TEST_CASE("MCU LCD cells are always written in full", "[mcu]")
{
  using namespace std::literals;
  std::vector<libremidi::message> sent;
  libremidi::rcp_configuration config;
  config.midi_out = [&](auto&& msg) { sent.push_back(std::move(msg)); };
  libremidi::remote_control_client_processor client{std::move(config)};

  client.update_lcd_ch_line({}, 1, 0);
  client.update_lcd_ch_line("ab\0cd"sv, 1, 0);
  client.update_lcd_ch_line("longer than a cell", 1, 0);
  REQUIRE(sent.size() == 3);
  const std::string_view expected[]{"       "sv, "ab\0cd  "sv, "longer "sv};
  for (int i = 0; i < 3; i++)
  {
    // Header, position, 7 characters, end
    REQUIRE(sent[i].size() == 15);
    CHECK(sent[i][6] == 7);
    CHECK(std::equal(expected[i].begin(), expected[i].end(), sent[i].bytes.begin() + 7));
  }
}

// MPE Tests

TEST_CASE("MPE MCM message building", "[mpe]")
{
  SECTION("lower zone MCM")
  {
    auto msgs = libremidi::mpe_protocol::make_mcm(libremidi::mpe_protocol::zone_type::lower, 7);
    REQUIRE(msgs.size() == 4);
    // CC101=0 on ch1: B0 65 00
    REQUIRE(msgs[0][0] == 0xB0);
    REQUIRE(msgs[0][1] == 101);
    REQUIRE(msgs[0][2] == 0x00);
    // CC100=6 on ch1: B0 64 06
    REQUIRE(msgs[1][0] == 0xB0);
    REQUIRE(msgs[1][1] == 100);
    REQUIRE(msgs[1][2] == 0x06);
    // CC6=7 on ch1: B0 06 07
    REQUIRE(msgs[2][0] == 0xB0);
    REQUIRE(msgs[2][1] == 6);
    REQUIRE(msgs[2][2] == 7);
    // CC38=0 on ch1: B0 26 00
    REQUIRE(msgs[3][0] == 0xB0);
    REQUIRE(msgs[3][1] == 38);
    REQUIRE(msgs[3][2] == 0x00);
  }

  SECTION("upper zone MCM")
  {
    auto msgs = libremidi::mpe_protocol::make_mcm(libremidi::mpe_protocol::zone_type::upper, 5);
    REQUIRE(msgs.size() == 4);
    // All on ch16: status byte = 0xBF
    REQUIRE(msgs[0][0] == 0xBF);
    REQUIRE(msgs[0][1] == 101);
    REQUIRE(msgs[0][2] == 0x00);
    REQUIRE(msgs[1][0] == 0xBF);
    REQUIRE(msgs[1][1] == 100);
    REQUIRE(msgs[1][2] == 0x06);
    REQUIRE(msgs[2][2] == 5); // 5 member channels
  }

  SECTION("deactivate zone MCM")
  {
    auto msgs = libremidi::mpe_protocol::make_mcm(libremidi::mpe_protocol::zone_type::lower, 0);
    REQUIRE(msgs[2][2] == 0); // 0 member channels = deactivate
  }
}

TEST_CASE("MPE pitch bend sensitivity message building", "[mpe]")
{
  auto msgs = libremidi::mpe_protocol::make_pitch_bend_sensitivity(2, 48);
  REQUIRE(msgs.size() == 4);
  // CC101=0 on ch2: B1 65 00
  REQUIRE(msgs[0][0] == 0xB1);
  REQUIRE(msgs[0][1] == 101);
  REQUIRE(msgs[0][2] == 0x00);
  // CC100=0 on ch2: B1 64 00
  REQUIRE(msgs[1][0] == 0xB1);
  REQUIRE(msgs[1][1] == 100);
  REQUIRE(msgs[1][2] == 0x00);
  // CC6=48 on ch2: B1 06 30
  REQUIRE(msgs[2][1] == 6);
  REQUIRE(msgs[2][2] == 48);
  // CC38=0 (cents)
  REQUIRE(msgs[3][1] == 38);
  REQUIRE(msgs[3][2] == 0);
}

TEST_CASE("MPE zone helpers", "[mpe]")
{
  using mpe = libremidi::mpe_protocol;

  mpe::zone_config lower{mpe::zone_type::lower, 1, 7, 2, 48};
  mpe::zone_config upper{mpe::zone_type::upper, 16, 5, 2, 48};

  SECTION("member channel range")
  {
    auto [lo_first, lo_last] = mpe::member_channel_range(lower);
    REQUIRE(lo_first == 2);
    REQUIRE(lo_last == 8);

    auto [up_first, up_last] = mpe::member_channel_range(upper);
    REQUIRE(up_first == 11);
    REQUIRE(up_last == 15);
  }

  SECTION("is_manager_channel")
  {
    REQUIRE(mpe::is_manager_channel(lower, 1));
    REQUIRE_FALSE(mpe::is_manager_channel(lower, 2));
    REQUIRE(mpe::is_manager_channel(upper, 16));
    REQUIRE_FALSE(mpe::is_manager_channel(upper, 15));
  }

  SECTION("is_member_channel")
  {
    REQUIRE_FALSE(mpe::is_member_channel(lower, 1));
    REQUIRE(mpe::is_member_channel(lower, 2));
    REQUIRE(mpe::is_member_channel(lower, 8));
    REQUIRE_FALSE(mpe::is_member_channel(lower, 9));

    REQUIRE_FALSE(mpe::is_member_channel(upper, 16));
    REQUIRE(mpe::is_member_channel(upper, 15));
    REQUIRE(mpe::is_member_channel(upper, 11));
    REQUIRE_FALSE(mpe::is_member_channel(upper, 10));
  }

  SECTION("inactive zone")
  {
    mpe::zone_config inactive{mpe::zone_type::lower, 1, 0, 2, 48};
    REQUIRE_FALSE(mpe::is_manager_channel(inactive, 1));
    REQUIRE_FALSE(mpe::is_member_channel(inactive, 2));
  }
}

TEST_CASE("MPE MCM input parsing", "[mpe]")
{
  using mpe = libremidi::mpe_protocol;

  mpe::event_variant received;
  bool called = false;
  libremidi::mpe_processor proc{{
      .midi_out = [](libremidi::message&&) {},
      .on_event = [&](const auto& v) { received = v; called = true; },
      // Start with lower zone active so Ch1 is recognized as manager
      .lower_zone = {mpe::zone_type::lower, 1, 0, 2, 48},
      .upper_zone = {mpe::zone_type::upper, 16, 0, 2, 48},
  }};

  SECTION("configure lower zone via MCM")
  {
    // Feed the 4-message RPN sequence for MCM on Ch1
    // But first we need Ch1 to be recognized -- MCM on Ch1 is always valid
    // for lower zone regardless of current zone state.
    // Actually, on_midi classifies the channel first. With no active zones,
    // Ch1 won't be classified. The MCM parsing must handle Ch1/Ch16 specially.

    // Let's simulate receiving MCM by sending raw CCs on Ch1:
    proc.on_midi(libremidi::message{0xB0, 101, 0x00}); // CC101=0 on ch1
    proc.on_midi(libremidi::message{0xB0, 100, 0x06}); // CC100=6 on ch1
    REQUIRE_FALSE(called);
    proc.on_midi(libremidi::message{0xB0, 6, 7}); // CC6=7 -> 7 member channels
    REQUIRE(called);

    auto* zc = libremidi::get_if<mpe::zone_configured>(&received);
    REQUIRE(zc != nullptr);
    REQUIRE(zc->zone == mpe::zone_type::lower);
    REQUIRE(zc->num_member_channels == 7);

    // Zone should now be active
    REQUIRE(proc.lower_zone.num_member_channels == 7);
  }
}

TEST_CASE("MPE note on/off routing", "[mpe]")
{
  using mpe = libremidi::mpe_protocol;

  std::vector<mpe::event_variant> events;
  libremidi::mpe_processor proc{{
      .midi_out = [](libremidi::message&&) {},
      .on_event = [&](const auto& v) { events.push_back(v); },
      .lower_zone = {mpe::zone_type::lower, 1, 14, 2, 48}, // Ch2-15 as members
  }};

  SECTION("note on member channel emits note_on")
  {
    proc.on_midi(libremidi::message{0x91, 60, 100}); // Note On ch2
    REQUIRE(events.size() == 1);
    auto* ev = libremidi::get_if<mpe::note_on>(&events[0]);
    REQUIRE(ev != nullptr);
    REQUIRE(ev->zone == mpe::zone_type::lower);
    REQUIRE(ev->channel == 2);
    REQUIRE(ev->note == 60);
    REQUIRE(ev->velocity == 100);
  }

  SECTION("note off member channel emits note_off")
  {
    proc.on_midi(libremidi::message{0x91, 60, 100}); // Note On
    proc.on_midi(libremidi::message{0x81, 60, 64});   // Note Off ch2
    REQUIRE(events.size() == 2);
    auto* ev = libremidi::get_if<mpe::note_off>(&events[1]);
    REQUIRE(ev != nullptr);
    REQUIRE(ev->channel == 2);
    REQUIRE(ev->note == 60);
    REQUIRE(ev->velocity == 64);
  }

  SECTION("note on velocity 0 treated as note off velocity 64")
  {
    proc.on_midi(libremidi::message{0x91, 60, 100}); // Note On
    proc.on_midi(libremidi::message{0x91, 60, 0});    // Note On vel=0 -> Note Off
    REQUIRE(events.size() == 2);
    auto* ev = libremidi::get_if<mpe::note_off>(&events[1]);
    REQUIRE(ev != nullptr);
    REQUIRE(ev->velocity == 64);
  }

  SECTION("notes on manager channel are ignored")
  {
    proc.on_midi(libremidi::message{0x90, 60, 100}); // Note On ch1 (manager)
    REQUIRE(events.empty());
  }

  SECTION("messages on unassigned channels are ignored")
  {
    // With lower zone Ch1-15, Ch16 is not in any zone
    // (upper zone is inactive)
    proc.on_midi(libremidi::message{0x9F, 60, 100}); // Note On ch16
    REQUIRE(events.empty());
  }
}

TEST_CASE("MPE per-note expression", "[mpe]")
{
  using mpe = libremidi::mpe_protocol;

  std::vector<mpe::event_variant> events;
  libremidi::mpe_processor proc{{
      .midi_out = [](libremidi::message&&) {},
      .on_event = [&](const auto& v) { events.push_back(v); },
      .lower_zone = {mpe::zone_type::lower, 1, 14, 2, 48},
  }};

  // Start a note on ch2
  proc.on_midi(libremidi::message{0x91, 60, 100});
  events.clear();

  SECTION("pitch bend on member channel emits note_pitch_bend")
  {
    proc.on_midi(libremidi::message{0xE1, 0x00, 0x60}); // Pitch Bend ch2
    REQUIRE(events.size() == 1);
    auto* ev = libremidi::get_if<mpe::note_pitch_bend>(&events[0]);
    REQUIRE(ev != nullptr);
    REQUIRE(ev->channel == 2);
    REQUIRE(ev->value == (0x60 * 128 + 0x00));
  }

  SECTION("CC74 on member channel emits note_timbre")
  {
    proc.on_midi(libremidi::message{0xB1, 74, 100}); // CC74 on ch2
    REQUIRE(events.size() == 1);
    auto* ev = libremidi::get_if<mpe::note_timbre>(&events[0]);
    REQUIRE(ev != nullptr);
    REQUIRE(ev->channel == 2);
    REQUIRE(ev->value == 100);
  }

  SECTION("channel pressure on member channel emits note_pressure")
  {
    proc.on_midi(libremidi::message{0xD1, 80}); // Aftertouch ch2
    REQUIRE(events.size() == 1);
    auto* ev = libremidi::get_if<mpe::note_pressure>(&events[0]);
    REQUIRE(ev != nullptr);
    REQUIRE(ev->channel == 2);
    REQUIRE(ev->value == 80);
  }

  SECTION("note state is updated with expression values")
  {
    proc.on_midi(libremidi::message{0xE1, 0x00, 0x60}); // PB
    proc.on_midi(libremidi::message{0xB1, 74, 100});      // CC74
    proc.on_midi(libremidi::message{0xD1, 80});            // AT

    REQUIRE(proc.note_count == 1);
    REQUIRE(proc.notes[0].pitch_bend == (0x60 * 128));
    REQUIRE(proc.notes[0].timbre == 100);
    REQUIRE(proc.notes[0].pressure == 80);
  }
}

TEST_CASE("MPE zone-wide expression", "[mpe]")
{
  using mpe = libremidi::mpe_protocol;

  std::vector<mpe::event_variant> events;
  libremidi::mpe_processor proc{{
      .midi_out = [](libremidi::message&&) {},
      .on_event = [&](const auto& v) { events.push_back(v); },
      .lower_zone = {mpe::zone_type::lower, 1, 14, 2, 48},
  }};

  SECTION("pitch bend on manager channel emits zone_pitch_bend")
  {
    proc.on_midi(libremidi::message{0xE0, 0x00, 0x40}); // PB ch1, center
    REQUIRE(events.size() == 1);
    auto* ev = libremidi::get_if<mpe::zone_pitch_bend>(&events[0]);
    REQUIRE(ev != nullptr);
    REQUIRE(ev->zone == mpe::zone_type::lower);
    REQUIRE(ev->value == 8192);
  }

  SECTION("CC74 on manager channel emits zone_timbre")
  {
    proc.on_midi(libremidi::message{0xB0, 74, 64}); // CC74 ch1
    REQUIRE(events.size() == 1);
    auto* ev = libremidi::get_if<mpe::zone_timbre>(&events[0]);
    REQUIRE(ev != nullptr);
    REQUIRE(ev->value == 64);
  }

  SECTION("channel pressure on manager emits zone_pressure")
  {
    proc.on_midi(libremidi::message{0xD0, 90}); // AT ch1
    REQUIRE(events.size() == 1);
    auto* ev = libremidi::get_if<mpe::zone_pressure>(&events[0]);
    REQUIRE(ev != nullptr);
    REQUIRE(ev->value == 90);
  }

  SECTION("sustain pedal CC64 on manager emits zone_control_change")
  {
    proc.on_midi(libremidi::message{0xB0, 64, 127}); // CC64 ch1
    REQUIRE(events.size() == 1);
    auto* ev = libremidi::get_if<mpe::zone_control_change>(&events[0]);
    REQUIRE(ev != nullptr);
    REQUIRE(ev->cc == 64);
    REQUIRE(ev->value == 127);
  }

  SECTION("program change on manager emits zone_program_change")
  {
    proc.on_midi(libremidi::message{0xC0, 5}); // PC ch1
    REQUIRE(events.size() == 1);
    auto* ev = libremidi::get_if<mpe::zone_program_change>(&events[0]);
    REQUIRE(ev != nullptr);
    REQUIRE(ev->program == 5);
  }
}

TEST_CASE("MPE channel allocation", "[mpe]")
{
  using mpe = libremidi::mpe_protocol;

  std::vector<libremidi::message> sent;
  libremidi::mpe_processor proc{{
      .midi_out = [&](libremidi::message&& m) { sent.push_back(std::move(m)); },
      .on_event = [](auto&&) {},
      .lower_zone = {mpe::zone_type::lower, 1, 3, 2, 48}, // Ch2-4 as members
  }};

  SECTION("allocates different channels for different notes")
  {
    uint8_t ch1 = proc.send_note_on(mpe::zone_type::lower, 60, 100);
    uint8_t ch2 = proc.send_note_on(mpe::zone_type::lower, 64, 100);
    uint8_t ch3 = proc.send_note_on(mpe::zone_type::lower, 67, 100);
    REQUIRE(ch1 >= 2);
    REQUIRE(ch1 <= 4);
    REQUIRE(ch2 >= 2);
    REQUIRE(ch2 <= 4);
    REQUIRE(ch3 >= 2);
    REQUIRE(ch3 <= 4);
    // All three should be different
    REQUIRE(ch1 != ch2);
    REQUIRE(ch2 != ch3);
    REQUIRE(ch1 != ch3);
  }

  SECTION("reuses channel after note off")
  {
    uint8_t ch1 = proc.send_note_on(mpe::zone_type::lower, 60, 100);
    proc.send_note_on(mpe::zone_type::lower, 64, 100);
    proc.send_note_on(mpe::zone_type::lower, 67, 100);

    // Release note on ch1
    proc.send_note_off(ch1, 60, 64);

    // Next note should get ch1 back (only free channel)
    uint8_t ch4 = proc.send_note_on(mpe::zone_type::lower, 72, 100);
    REQUIRE(ch4 == ch1);
  }

  SECTION("prefers channel that had same note number")
  {
    uint8_t ch1 = proc.send_note_on(mpe::zone_type::lower, 60, 100);
    uint8_t ch2 = proc.send_note_on(mpe::zone_type::lower, 64, 100);

    // Release both
    proc.send_note_off(ch1, 60, 64);
    proc.send_note_off(ch2, 64, 64);

    // Play note 60 again - should prefer ch1 since it last had note 60
    uint8_t ch3 = proc.send_note_on(mpe::zone_type::lower, 60, 100);
    REQUIRE(ch3 == ch1);
  }

  SECTION("returns 0 for inactive zone")
  {
    uint8_t ch = proc.send_note_on(mpe::zone_type::upper, 60, 100);
    REQUIRE(ch == 0);
  }
}

TEST_CASE("MPE zone overlap", "[mpe]")
{
  using mpe = libremidi::mpe_protocol;

  std::vector<mpe::event_variant> events;
  libremidi::mpe_processor proc{{
      .midi_out = [](libremidi::message&&) {},
      .on_event = [&](const auto& v) { events.push_back(v); },
      .lower_zone = {mpe::zone_type::lower, 1, 7, 2, 48},  // Ch2-8
      .upper_zone = {mpe::zone_type::upper, 16, 5, 2, 48},  // Ch11-15
  }};

  SECTION("MCM causing overlap deactivates other zone")
  {
    // Configure lower zone with 14 members (Ch2-15) - overlaps with upper
    proc.on_midi(libremidi::message{0xB0, 101, 0x00}); // RPN MSB
    proc.on_midi(libremidi::message{0xB0, 100, 0x06}); // RPN LSB
    proc.on_midi(libremidi::message{0xB0, 6, 14});      // Data Entry = 14 members

    // Should have two events: upper zone deactivated, lower zone configured
    REQUIRE(events.size() == 2);

    auto* upper_deact = libremidi::get_if<mpe::zone_configured>(&events[0]);
    REQUIRE(upper_deact != nullptr);
    REQUIRE(upper_deact->zone == mpe::zone_type::upper);
    REQUIRE(upper_deact->num_member_channels == 0);

    auto* lower_conf = libremidi::get_if<mpe::zone_configured>(&events[1]);
    REQUIRE(lower_conf != nullptr);
    REQUIRE(lower_conf->zone == mpe::zone_type::lower);
    REQUIRE(lower_conf->num_member_channels == 14);

    REQUIRE(proc.upper_zone.num_member_channels == 0);
    REQUIRE(proc.lower_zone.num_member_channels == 14);
  }
}

TEST_CASE("MPE PB sensitivity parsing", "[mpe]")
{
  using mpe = libremidi::mpe_protocol;

  std::vector<mpe::event_variant> events;
  libremidi::mpe_processor proc{{
      .midi_out = [](libremidi::message&&) {},
      .on_event = [&](const auto& v) { events.push_back(v); },
      .lower_zone = {mpe::zone_type::lower, 1, 7, 2, 48}, // Ch2-8
  }};

  SECTION("PB sensitivity on member channel")
  {
    proc.on_midi(libremidi::message{0xB1, 101, 0x00}); // RPN MSB on ch2
    proc.on_midi(libremidi::message{0xB1, 100, 0x00}); // RPN LSB (PB sensitivity)
    proc.on_midi(libremidi::message{0xB1, 6, 24});      // Data Entry = 24 semitones
    REQUIRE(events.size() == 1);

    auto* ev = libremidi::get_if<mpe::pb_sensitivity_changed>(&events[0]);
    REQUIRE(ev != nullptr);
    REQUIRE(ev->zone == mpe::zone_type::lower);
    REQUIRE(ev->channel == 2);
    REQUIRE(ev->semitones == 24);
    REQUIRE_FALSE(ev->is_manager);
    REQUIRE(proc.lower_zone.member_pb_sensitivity == 24);
  }

  SECTION("PB sensitivity on manager channel")
  {
    proc.on_midi(libremidi::message{0xB0, 101, 0x00}); // RPN MSB on ch1
    proc.on_midi(libremidi::message{0xB0, 100, 0x00}); // RPN LSB
    proc.on_midi(libremidi::message{0xB0, 6, 12});      // Data Entry = 12 semitones
    REQUIRE(events.size() == 1);

    auto* ev = libremidi::get_if<mpe::pb_sensitivity_changed>(&events[0]);
    REQUIRE(ev != nullptr);
    REQUIRE(ev->is_manager);
    REQUIRE(ev->semitones == 12);
    REQUIRE(proc.lower_zone.manager_pb_sensitivity == 12);
  }
}

TEST_CASE("MPE processor output", "[mpe]")
{
  using mpe = libremidi::mpe_protocol;

  std::vector<libremidi::message> sent;
  libremidi::mpe_processor proc{{
      .midi_out = [&](libremidi::message&& m) { sent.push_back(std::move(m)); },
      .on_event = [](auto&&) {},
      .lower_zone = {mpe::zone_type::lower, 1, 7, 2, 48},
  }};

  SECTION("send_note_on sends Note On on allocated channel")
  {
    uint8_t ch = proc.send_note_on(mpe::zone_type::lower, 60, 100);
    REQUIRE(ch >= 2);
    REQUIRE(ch <= 8);
    REQUIRE(sent.size() == 1);
    REQUIRE(sent[0].get_message_type() == libremidi::message_type::NOTE_ON);
    REQUIRE(sent[0].get_channel() == ch);
    REQUIRE(sent[0][1] == 60);
    REQUIRE(sent[0][2] == 100);
  }

  SECTION("send_zone_pitch_bend sends on manager channel")
  {
    proc.send_zone_pitch_bend(mpe::zone_type::lower, 8192);
    REQUIRE(sent.size() == 1);
    REQUIRE(sent[0].get_message_type() == libremidi::message_type::PITCH_BEND);
    REQUIRE(sent[0].get_channel() == 1);
  }

  SECTION("send_zone_control sends CC on manager channel")
  {
    proc.send_zone_control(mpe::zone_type::lower, 64, 127); // Sustain
    REQUIRE(sent.size() == 1);
    REQUIRE(sent[0].get_message_type() == libremidi::message_type::CONTROL_CHANGE);
    REQUIRE(sent[0].get_channel() == 1);
    REQUIRE(sent[0][1] == 64);
    REQUIRE(sent[0][2] == 127);
  }

  SECTION("send_zone_program sends Program Change on manager")
  {
    proc.send_zone_program(mpe::zone_type::lower, 5);
    REQUIRE(sent.size() == 1);
    REQUIRE(sent[0].get_message_type() == libremidi::message_type::PROGRAM_CHANGE);
    REQUIRE(sent[0].get_channel() == 1);
    REQUIRE(sent[0][1] == 5);
  }
}

TEST_CASE("MPE roundtrip: build MCM then parse", "[mpe]")
{
  using mpe = libremidi::mpe_protocol;

  std::vector<mpe::event_variant> events;
  libremidi::mpe_processor proc{{
      .midi_out = [](libremidi::message&&) {},
      .on_event = [&](const auto& v) { events.push_back(v); },
  }};

  // Build MCM for lower zone with 10 members
  auto msgs = mpe::make_mcm(mpe::zone_type::lower, 10);
  for (auto& m : msgs)
    proc.on_midi(m);

  // Should detect MCM and configure zone
  auto* zc = libremidi::get_if<mpe::zone_configured>(&events.back());
  REQUIRE(zc != nullptr);
  REQUIRE(zc->zone == mpe::zone_type::lower);
  REQUIRE(zc->num_member_channels == 10);
  REQUIRE(proc.lower_zone.num_member_channels == 10);

  // Now send a note on a member channel and parse it
  events.clear();
  auto note_msg = mpe::make_note_on(2, 60, 100);
  proc.on_midi(note_msg);

  auto* no = libremidi::get_if<mpe::note_on>(&events.back());
  REQUIRE(no != nullptr);
  REQUIRE(no->note == 60);
  REQUIRE(no->velocity == 100);
}

TEST_CASE("MPE invalid member channel counts", "[mpe]")
{
  using mpe = libremidi::mpe_protocol;

  std::vector<mpe::event_variant> events;
  std::vector<libremidi::message> sent;
  libremidi::mpe_processor proc{{
      .midi_out = [&](libremidi::message&& m) { sent.push_back(std::move(m)); },
      .on_event = [&](const auto& v) { events.push_back(v); },
      .lower_zone = {mpe::zone_type::lower, 1, 7, 2, 48},
  }};

  SECTION("received counts above 15 are ignored")
  {
    for (int channel : {0, 15})
    {
      for (int count : {16, 100, 127})
      {
        const auto status = static_cast<unsigned char>(0xB0 | channel);
        proc.on_midi(libremidi::message{status, 101, 0});
        proc.on_midi(libremidi::message{status, 100, 6});
        proc.on_midi(libremidi::message{status, 6, static_cast<unsigned char>(count)});
      }
    }
    REQUIRE(events.empty());
    REQUIRE(proc.lower_zone.num_member_channels == 7);
    REQUIRE(proc.upper_zone.num_member_channels == 0);
  }

  SECTION("requested counts are limited to 15")
  {
    proc.configure_zone(mpe::zone_type::lower, 200);
    REQUIRE(proc.lower_zone.num_member_channels == 15);
    REQUIRE(sent[2][2] == 15);
    proc.deactivate_zone(mpe::zone_type::lower);
    REQUIRE(proc.lower_zone.num_member_channels == 0);
  }
}

TEST_CASE("MPE expression sent before the note", "[mpe]")
{
  using mpe = libremidi::mpe_protocol;

  std::vector<libremidi::message> sent;
  libremidi::mpe_processor proc{{
      .midi_out = [&](libremidi::message&& m) { sent.push_back(std::move(m)); },
      .on_event = [](auto&&) {},
      .lower_zone = {mpe::zone_type::lower, 1, 7, 2, 48},
  }};

  SECTION("received expression applies to the next note")
  {
    proc.on_midi(libremidi::message{0xE1, 0x00, 0x60});
    proc.on_midi(libremidi::message{0xB1, 74, 100});
    proc.on_midi(libremidi::message{0xD1, 80});
    proc.on_midi(libremidi::message{0x91, 60, 100});
    proc.on_midi(libremidi::message{0x92, 64, 100});

    REQUIRE(proc.note_count == 2);
    REQUIRE(proc.notes[0].pitch_bend == 0x60 * 128);
    REQUIRE(proc.notes[0].timbre == 100);
    REQUIRE(proc.notes[0].pressure == 80);
    // Other channels are not affected
    REQUIRE(proc.notes[1].pitch_bend == 8192);
    REQUIRE(proc.notes[1].timbre == 0);
    REQUIRE(proc.notes[1].pressure == 0);
  }

  SECTION("send_note_on sends the initial expression first")
  {
    const auto ch = proc.send_note_on(
        mpe::zone_type::lower, 60, 100, {.pitch_bend = 9000, .timbre = 70, .pressure = 30});
    REQUIRE(sent.size() == 4);
    REQUIRE(sent[0].get_message_type() == libremidi::message_type::PITCH_BEND);
    REQUIRE(sent[0][2] * 128 + sent[0][1] == 9000);
    REQUIRE(sent[1].get_message_type() == libremidi::message_type::CONTROL_CHANGE);
    REQUIRE(sent[1][1] == 74);
    REQUIRE(sent[1][2] == 70);
    REQUIRE(sent[2].get_message_type() == libremidi::message_type::AFTERTOUCH);
    REQUIRE(sent[2][1] == 30);
    REQUIRE(sent[3].get_message_type() == libremidi::message_type::NOTE_ON);
    for (const auto& m : sent)
      REQUIRE(m.get_channel() == ch);
  }
}

TEST_CASE("MPE NRPN data entry is not taken for an RPN", "[mpe]")
{
  using mpe = libremidi::mpe_protocol;

  std::vector<mpe::event_variant> events;
  libremidi::mpe_processor proc{{
      .midi_out = [](libremidi::message&&) {},
      .on_event = [&](const auto& v) { events.push_back(v); },
  }};
  for (const auto& m : mpe::make_mcm(mpe::zone_type::lower, 7))
    proc.on_midi(m);

  SECTION("after an MCM")
  {
    proc.on_midi(libremidi::message{0xB0, 99, 1});
    proc.on_midi(libremidi::message{0xB0, 98, 8});
    proc.on_midi(libremidi::message{0xB0, 6, 3});
    REQUIRE(proc.lower_zone.num_member_channels == 7);
  }

  SECTION("after a pitch bend sensitivity")
  {
    for (const auto& m : mpe::make_pitch_bend_sensitivity(2, 24))
      proc.on_midi(m);
    proc.on_midi(libremidi::message{0xB1, 99, 1});
    proc.on_midi(libremidi::message{0xB1, 98, 8});
    proc.on_midi(libremidi::message{0xB1, 6, 3});
    REQUIRE(proc.lower_zone.member_pb_sensitivity == 24);
  }

  SECTION("a repeated MCM only emits zone_configured")
  {
    events.clear();
    for (const auto& m : mpe::make_mcm(mpe::zone_type::lower, 7))
      proc.on_midi(m);
    REQUIRE(events.size() == 1);
    REQUIRE(libremidi::get_if<mpe::zone_configured>(&events[0]) != nullptr);
  }
}

TEST_CASE("MPE notes do not stay tracked", "[mpe]")
{
  using mpe = libremidi::mpe_protocol;

  std::vector<mpe::event_variant> events;
  libremidi::mpe_processor proc{{
      .midi_out = [](libremidi::message&&) {},
      .on_event = [&](const auto& v) { events.push_back(v); },
      .lower_zone = {mpe::zone_type::lower, 1, 7, 2, 48},
      .upper_zone = {mpe::zone_type::upper, 16, 5, 2, 48},
  }};
  proc.on_midi(libremidi::message{0x91, 60, 100}); // ch2, lower
  proc.on_midi(libremidi::message{0x97, 64, 100}); // ch8, lower
  proc.on_midi(libremidi::message{0x9E, 67, 100}); // ch15, upper
  REQUIRE(proc.note_count == 3);
  events.clear();

  SECTION("deactivating a zone")
  {
    proc.deactivate_zone(mpe::zone_type::lower);
    REQUIRE(proc.note_count == 1);
    REQUIRE(proc.notes[0].channel == 15);
  }

  SECTION("shrinking a zone")
  {
    proc.configure_zone(mpe::zone_type::lower, 3);
    REQUIRE(proc.note_count == 1);
    REQUIRE(proc.notes[0].channel == 15);
  }

  SECTION("all notes off, all sound off on the manager channel")
  {
    const auto cc = GENERATE(120, 123);
    proc.on_midi(libremidi::message{0xB0, static_cast<unsigned char>(cc), 0});
    REQUIRE(proc.note_count == 1);
    REQUIRE(proc.notes[0].channel == 15);
    REQUIRE(events.size() == 3);
    REQUIRE(libremidi::get_if<mpe::note_off>(&events[0]) != nullptr);
    REQUIRE(libremidi::get_if<mpe::note_off>(&events[1]) != nullptr);
    REQUIRE(libremidi::get_if<mpe::zone_control_change>(&events[2]) != nullptr);
  }

  SECTION("all notes off on a member channel")
  {
    proc.on_midi(libremidi::message{0xB1, 123, 0});
    REQUIRE(proc.note_count == 2);
    REQUIRE(events.size() == 1);
    auto* ev = libremidi::get_if<mpe::note_off>(&events[0]);
    REQUIRE(ev != nullptr);
    REQUIRE(ev->channel == 2);
    REQUIRE(ev->note == 60);
  }
}

TEST_CASE("MPE channel sharing", "[mpe]")
{
  using mpe = libremidi::mpe_protocol;

  libremidi::mpe_processor proc{{
      .midi_out = [](libremidi::message&&) {},
      .on_event = [](auto&&) {},
      .lower_zone = {mpe::zone_type::lower, 1, 3, 2, 48},
  }};

  SECTION("extra notes are spread over the channels")
  {
    std::array<int, 17> count{};
    for (uint8_t i = 0; i < 9; ++i)
      count[proc.send_note_on(mpe::zone_type::lower, 60 + i, 100)]++;
    REQUIRE(count[2] == 3);
    REQUIRE(count[3] == 3);
    REQUIRE(count[4] == 3);
  }

  SECTION("received note offs do not free the channels of sent notes")
  {
    const auto ch = proc.send_note_on(mpe::zone_type::lower, 60, 100);
    proc.on_midi(mpe::make_note_off(ch, 72, 0));
    proc.on_midi(mpe::make_note_on(ch, 72, 0));
    REQUIRE(proc.channels[ch - 1].active_note_count == 1);
    REQUIRE(proc.send_note_on(mpe::zone_type::lower, 60, 100) != ch);
  }
}

TEST_CASE("MPE truncated messages are ignored", "[mpe]")
{
  using mpe = libremidi::mpe_protocol;

  std::vector<mpe::event_variant> events;
  libremidi::mpe_processor proc{{
      .midi_out = [](libremidi::message&&) {},
      .on_event = [&](const auto& v) { events.push_back(v); },
      .lower_zone = {mpe::zone_type::lower, 1, 7, 2, 48},
  }};

  proc.on_midi(libremidi::message{});
  for (int type = 0x80; type < 0xF0; type += 0x10)
  {
    for (int channel : {0, 1}) // Manager, member
    {
      const auto status = static_cast<unsigned char>(type | channel);
      proc.on_midi(libremidi::message{status});
      if (type != 0xC0 && type != 0xD0)
        proc.on_midi(libremidi::message{status, 74});
    }
  }
  REQUIRE(events.empty());
  REQUIRE(proc.note_count == 0);

  // Two bytes are enough for these
  proc.on_midi(libremidi::message{0xC0, 5});
  proc.on_midi(libremidi::message{0xD1, 80});
  REQUIRE(events.size() == 2);
}

TEST_CASE("MPE RPN null", "[mpe]")
{
  using mpe = libremidi::mpe_protocol;

  const auto msgs = mpe::make_rpn_null(2);
  REQUIRE(msgs.size() == 2);
  REQUIRE(msgs[0][0] == 0xB1);
  REQUIRE(msgs[0][1] == 101);
  REQUIRE(msgs[0][2] == 0x7F);
  REQUIRE(msgs[1][0] == 0xB1);
  REQUIRE(msgs[1][1] == 100);
  REQUIRE(msgs[1][2] == 0x7F);

  std::vector<libremidi::message> sent;
  libremidi::mpe_processor proc{{
      .midi_out = [&](libremidi::message&& m) { sent.push_back(std::move(m)); },
      .on_event = [](auto&&) {},
  }};
  proc.set_pitch_bend_sensitivity(2, 24);
  REQUIRE(sent.size() == 6);
  REQUIRE(sent[4].bytes == msgs[0].bytes);
  REQUIRE(sent[5].bytes == msgs[1].bytes);
}

TEST_CASE("MPE RPN bytes can come in any order", "[mpe]")
{
  libremidi::mpe_processor proc{{.midi_out = [](libremidi::message&&) {}, .on_event = {}}};

  proc.on_midi(libremidi::message{0xB0, 100, 0x06}); // LSB first
  proc.on_midi(libremidi::message{0xB0, 6, 5});      // Not selected yet
  REQUIRE(proc.lower_zone.num_member_channels == 0);
  proc.on_midi(libremidi::message{0xB0, 101, 0x00});
  proc.on_midi(libremidi::message{0xB0, 6, 7});
  REQUIRE(proc.lower_zone.num_member_channels == 7);

  // Deselected by the null RPN, also in the other order
  proc.on_midi(libremidi::message{0xB0, 100, 0x7F});
  proc.on_midi(libremidi::message{0xB0, 101, 0x7F});
  proc.on_midi(libremidi::message{0xB0, 6, 3});
  REQUIRE(proc.lower_zone.num_member_channels == 7);
}

TEST_CASE("MPE a new zone takes channels from the other one", "[mpe]")
{
  using mpe = libremidi::mpe_protocol;

  std::vector<mpe::event_variant> events;
  std::vector<libremidi::message> sent;
  libremidi::mpe_processor proc{{
      .midi_out = [&](libremidi::message&& m) { sent.push_back(std::move(m)); },
      .on_event = [&](const auto& v) { events.push_back(v); },
      .lower_zone = {mpe::zone_type::lower, 1, 7, 2, 24}, // Ch2-8
  }};
  proc.on_midi(libremidi::message{0x91, 60, 100}); // ch2, stays
  proc.on_midi(libremidi::message{0x97, 64, 100}); // ch8, leaves
  events.clear();

  const bool received = GENERATE(true, false);
  if (received)
    for (auto& m : mpe::make_mcm(mpe::zone_type::upper, 10)) // Ch6-15
      proc.on_midi(m);
  else
    proc.configure_zone(mpe::zone_type::upper, 10);

  REQUIRE(proc.upper_zone.num_member_channels == 10);
  REQUIRE(proc.lower_zone.num_member_channels == 4); // Ch2-5
  REQUIRE(proc.lower_zone.member_pb_sensitivity == 24);

  // The note on the channel which leaves is stopped, the other one goes on
  REQUIRE(events.size() >= 2);
  auto* off = libremidi::get_if<mpe::note_off>(&events[0]);
  REQUIRE(off != nullptr);
  REQUIRE(off->channel == 8);
  REQUIRE(off->note == 64);
  auto* conf = libremidi::get_if<mpe::zone_configured>(&events[1]);
  REQUIRE(conf != nullptr);
  REQUIRE(conf->zone == mpe::zone_type::lower);
  REQUIRE(conf->num_member_channels == 4);
  REQUIRE(proc.note_count == 1);
  REQUIRE(proc.notes[0].channel == 2);

  // Nothing is sent on the manager channel of the zone which keeps channels
  for (const auto& m : sent)
    REQUIRE(m.get_channel() != 1);
}

TEST_CASE("MPE zone changes stop the notes", "[mpe]")
{
  using mpe = libremidi::mpe_protocol;

  std::vector<mpe::event_variant> events;
  libremidi::mpe_processor proc{{
      .midi_out = [](libremidi::message&&) {},
      .on_event = [&](const auto& v) { events.push_back(v); },
      .lower_zone = {mpe::zone_type::lower, 1, 7, 2, 48},
  }};
  proc.on_midi(libremidi::message{0x91, 60, 100});
  events.clear();

  for (auto& m : mpe::make_mcm(mpe::zone_type::lower, 0))
    proc.on_midi(m);
  REQUIRE(events.size() == 2);
  auto* off = libremidi::get_if<mpe::note_off>(&events[0]);
  REQUIRE(off != nullptr);
  REQUIRE(off->note == 60);
  REQUIRE(libremidi::get_if<mpe::zone_configured>(&events[1]) != nullptr);
}

TEST_CASE("MPE notes of velocity 0 are not sent", "[mpe]")
{
  using mpe = libremidi::mpe_protocol;

  int sent = 0;
  libremidi::mpe_processor proc{{.midi_out = [&](libremidi::message&&) { sent++; }, .on_event = {}}};
  proc.configure_zone(mpe::zone_type::lower, 2);
  sent = 0;

  REQUIRE(proc.send_note_on(mpe::zone_type::lower, 60, 0) == 0);
  REQUIRE(proc.send_note_on(mpe::zone_type::lower, 60, 0, mpe::note_expression{}) == 0);
  REQUIRE(sent == 0);

  // They did not take a channel
  const auto ch1 = proc.send_note_on(mpe::zone_type::lower, 60, 100);
  const auto ch2 = proc.send_note_on(mpe::zone_type::lower, 64, 100);
  proc.send_note_off(ch2, 64, 64);
  REQUIRE(proc.send_note_on(mpe::zone_type::lower, 67, 100) != ch1);
}

TEST_CASE("MPE every note which is announced can be stopped", "[mpe]")
{
  using mpe = libremidi::mpe_protocol;

  int on = 0, off = 0;
  libremidi::mpe_processor proc{{
      .midi_out = [](libremidi::message&&) {},
      .on_event =
          [&](const mpe::event_variant& v) {
    on += libremidi::get_if<mpe::note_on>(&v) != nullptr;
    off += libremidi::get_if<mpe::note_off>(&v) != nullptr;
  },
      .lower_zone = {mpe::zone_type::lower, 1, 15, 2, 48},
  }};
  for (int ch = 1; ch < 16; ch++)
    for (int note = 0; note < 128; note++)
      proc.on_midi(libremidi::message{
          static_cast<unsigned char>(0x90 | ch), static_cast<unsigned char>(note), 100});
  proc.on_midi(libremidi::message{0xB0, 123, 0});
  REQUIRE(on == 15 * 128);
  REQUIRE(off == on);
  REQUIRE(proc.note_count == 0);
}

TEST_CASE("MPE stopping a zone frees the channels of the sent notes", "[mpe]")
{
  using mpe = libremidi::mpe_protocol;
  constexpr auto lower = mpe::zone_type::lower;

  libremidi::mpe_processor proc{{.midi_out = [](libremidi::message&&) {}, .on_event = {}}};
  proc.configure_zone(lower, 2);

  const auto old1 = proc.send_note_on(lower, 60, 100);
  const auto old2 = proc.send_note_on(lower, 64, 100);
  proc.send_note_on(lower, 67, 100);
  proc.send_zone_control(lower, static_cast<uint8_t>(GENERATE(120, 123)), 0);

  const auto ch1 = proc.send_note_on(lower, 70, 100);
  const auto ch2 = proc.send_note_on(lower, 71, 100);
  REQUIRE(ch1 != ch2);

  // The keys of the stopped notes are released later: the new notes keep their channel
  proc.send_note_off(old1, 60, 64);
  proc.send_note_off(old2, 64, 64);
  proc.send_note_off(ch2, 71, 64);
  REQUIRE(proc.send_note_on(lower, 72, 100) == ch2);
}

TEST_CASE("MPE reset all controllers", "[mpe]")
{
  using mpe = libremidi::mpe_protocol;

  std::vector<mpe::event_variant> events;
  libremidi::mpe_processor proc{{
      .midi_out = [](libremidi::message&&) {},
      .on_event = [&](const auto& v) { events.push_back(v); },
  }};
  for (auto& m : mpe::make_mcm(mpe::zone_type::lower, 7))
    proc.on_midi(m);

  SECTION("deselects the RPN")
  {
    proc.on_midi(libremidi::message{0xB0, 121, 0});
    proc.on_midi(libremidi::message{0xB0, 6, 2});
    REQUIRE(proc.lower_zone.num_member_channels == 7);
  }

  SECTION("resets the pitch bend and the pressure of a member channel, not its timbre")
  {
    proc.on_midi(libremidi::message{0xE1, 0, 100});
    proc.on_midi(libremidi::message{0xD1, 90});
    proc.on_midi(libremidi::message{0xB1, 74, 80});
    events.clear();
    proc.on_midi(libremidi::message{0xB1, 121, 0});
    REQUIRE(events.size() == 2);
    auto* bend = libremidi::get_if<mpe::note_pitch_bend>(&events[0]);
    REQUIRE(bend != nullptr);
    REQUIRE(bend->channel == 2);
    REQUIRE(bend->value == 8192);
    auto* pressure = libremidi::get_if<mpe::note_pressure>(&events[1]);
    REQUIRE(pressure != nullptr);
    REQUIRE(pressure->value == 0);

    proc.on_midi(libremidi::message{0x91, 60, 100});
    REQUIRE(proc.notes[0].pitch_bend == 8192);
    REQUIRE(proc.notes[0].pressure == 0);
    REQUIRE(proc.notes[0].timbre == 80);
  }

  SECTION("resets those of the zone on the manager channel")
  {
    events.clear();
    proc.on_midi(libremidi::message{0xB0, 121, 0});
    REQUIRE(events.size() == 3);
    REQUIRE(libremidi::get_if<mpe::zone_pitch_bend>(&events[0]) != nullptr);
    REQUIRE(libremidi::get_if<mpe::zone_pressure>(&events[1]) != nullptr);
    REQUIRE(libremidi::get_if<mpe::zone_control_change>(&events[2]) != nullptr);
  }
}

TEST_CASE("MPE the same note played several times", "[mpe]")
{
  using mpe = libremidi::mpe_protocol;
  constexpr auto lower = mpe::zone_type::lower;

  libremidi::mpe_processor proc{{.midi_out = [](libremidi::message&&) {}, .on_event = {}}};
  proc.configure_zone(lower, 2);
  const auto ch1 = proc.send_note_on(lower, 60, 100);
  const auto ch2 = proc.send_note_on(lower, 64, 100);

  // Not on the channel which plays it already, even with more notes on the other
  proc.send_note_on(lower, 65, 100); // On ch1, the oldest
  proc.send_note_off(ch1, 65, 64);
  proc.send_note_on(lower, 60, 100);
  REQUIRE(proc.channels[ch1 - 1].active_note_count == 1);
  REQUIRE(proc.channels[ch2 - 1].active_note_count == 2);

  // Both play it: the channel is free when each of them is released
  const auto third = proc.send_note_on(lower, 60, 100);
  REQUIRE(third == ch1);
  REQUIRE(proc.channels[ch1 - 1].active_note_count == 2);
  proc.send_note_off(ch1, 60, 64);
  REQUIRE(proc.channels[ch1 - 1].active_note_count == 1);
  proc.send_note_off(ch1, 60, 64);
  proc.send_note_off(ch1, 60, 64); // One too many
  REQUIRE(proc.channels[ch1 - 1].active_note_count == 0);
  REQUIRE(proc.send_note_on(lower, 72, 100) == ch1);
}

namespace
{
struct mpe_event_count
{
  int on{}, off{};
  void operator()(const libremidi::mpe_protocol::event_variant& v)
  {
    on += libremidi::get_if<libremidi::mpe_protocol::note_on>(&v) != nullptr;
    off += libremidi::get_if<libremidi::mpe_protocol::note_off>(&v) != nullptr;
  }
};
}

TEST_CASE("MPE a note struck twice on a channel is released twice", "[mpe]")
{
  using mpe = libremidi::mpe_protocol;

  mpe_event_count count;
  libremidi::mpe_processor proc{{
      .midi_out = [](libremidi::message&&) {},
      .on_event = std::ref(count),
      .lower_zone = {mpe::zone_type::lower, 1, 1, 2, 48},
  }};
  proc.on_midi(libremidi::message{0x91, 60, 100});
  proc.on_midi(libremidi::message{0x91, 60, 90});
  REQUIRE(proc.note_count == 1);

  SECTION("by the instrument")
  {
    proc.on_midi(libremidi::message{0x81, 60, 64});
    REQUIRE(proc.note_count == 1);
    proc.on_midi(libremidi::message{0x81, 60, 64});
  }
  SECTION("once by the instrument, then by the end of the zone")
  {
    proc.on_midi(libremidi::message{0x81, 60, 64});
    proc.deactivate_zone(mpe::zone_type::lower);
  }
  SECTION("by All Notes Off")
  {
    proc.on_midi(libremidi::message{0xB0, 123, 0});
  }
  REQUIRE(proc.note_count == 0);
  REQUIRE(count.on == 2);
  REQUIRE(count.off == 2);
}

TEST_CASE("MPE a received configuration does not forget the notes that are sent", "[mpe]")
{
  using mpe = libremidi::mpe_protocol;
  constexpr auto lower = mpe::zone_type::lower;

  libremidi::mpe_processor proc{{.midi_out = [](libremidi::message&&) {}, .on_event = {}}};
  proc.configure_zone(lower, 5);
  const auto ch = proc.send_note_on(lower, 60, 100);

  for (const auto& m : mpe::make_mcm(lower, static_cast<uint8_t>(GENERATE(5, 7))))
    proc.on_midi(m);
  REQUIRE(proc.send_note_on(lower, 64, 100) != ch);

  // It can still be released
  proc.send_note_off(ch, 60, 64);
  REQUIRE(proc.channels[ch - 1].active_note_count == 0);
}

TEST_CASE("MPE a note played again after All Notes Off survives its late release", "[mpe]")
{
  using mpe = libremidi::mpe_protocol;
  constexpr auto lower = mpe::zone_type::lower;

  libremidi::mpe_processor proc{{.midi_out = [](libremidi::message&&) {}, .on_event = {}}};
  proc.configure_zone(lower, 5);
  const auto old = proc.send_note_on(lower, 60, 100);
  proc.send_zone_control(lower, 123, 0);

  const auto ch = proc.send_note_on(lower, 60, 100);
  REQUIRE(ch != old);
  proc.send_note_off(old, 60, 64);
  REQUIRE(proc.channels[ch - 1].active_note_count == 1);

  // Without All Notes Off, the same note goes back to its channel
  proc.send_note_off(ch, 60, 64);
  REQUIRE(proc.send_note_on(lower, 60, 100) == ch);
}

TEST_CASE("MPE nothing is sent for an inactive zone", "[mpe]")
{
  using mpe = libremidi::mpe_protocol;
  constexpr auto upper = mpe::zone_type::upper;

  int sent = 0;
  libremidi::mpe_processor proc{{.midi_out = [&](libremidi::message&&) { sent++; }, .on_event = {}}};
  proc.configure_zone(mpe::zone_type::lower, 15); // Ch16 is a member
  sent = 0;

  proc.send_zone_pitch_bend(upper, 8192);
  proc.send_zone_timbre(upper, 64);
  proc.send_zone_pressure(upper, 64);
  proc.send_zone_control(upper, 123, 0);
  proc.send_zone_program(upper, 1);
  REQUIRE(sent == 0);

  proc.send_zone_program(mpe::zone_type::lower, 1);
  REQUIRE(sent == 1);
}

TEST_CASE("MPE the initial zones are made valid", "[mpe]")
{
  using mpe = libremidi::mpe_protocol;

  SECTION("type and manager channel")
  {
    libremidi::mpe_processor proc{{
        .midi_out = [](libremidi::message&&) {},
        .on_event = {},
        .upper_zone = {.num_member_channels = 3},
    }};
    REQUIRE(proc.upper_zone.type == mpe::zone_type::upper);
    REQUIRE(proc.upper_zone.manager_channel == 16);
    REQUIRE(proc.send_note_on(mpe::zone_type::upper, 60, 100) >= 13);
  }

  SECTION("no overlap: the lower zone comes first")
  {
    const auto [lower, upper, expected] = GENERATE(
        std::array{7, 7, 7}, std::array{7, 8, 7}, std::array{15, 3, 0}, std::array{14, 1, 0},
        std::array{0, 15, 15});
    libremidi::mpe_processor proc{{
        .midi_out = [](libremidi::message&&) {},
        .on_event = {},
        .lower_zone = {.num_member_channels = static_cast<uint8_t>(lower)},
        .upper_zone = {.num_member_channels = static_cast<uint8_t>(upper)},
    }};
    REQUIRE(proc.lower_zone.num_member_channels == lower);
    REQUIRE(proc.upper_zone.num_member_channels == expected);
  }
}

TEST_CASE("MPE no parameter stays selected after a configuration", "[mpe]")
{
  using mpe = libremidi::mpe_protocol;
  constexpr auto lower = mpe::zone_type::lower;
  constexpr auto upper = mpe::zone_type::upper;

  libremidi::mpe_processor receiver{{.midi_out = [](libremidi::message&&) {}, .on_event = {}}};
  libremidi::mpe_processor sender{{
      .midi_out = [&](libremidi::message&& m) { receiver.on_midi(m); }, .on_event = {}}};
  sender.configure_zone(upper, 7);

  SECTION("which ends a zone")
  {
    sender.deactivate_zone(upper);
  }
  SECTION("which takes all the channels of the other zone")
  {
    sender.configure_zone(lower, 14);
    REQUIRE(receiver.lower_zone.num_member_channels == 14);
  }
  REQUIRE(receiver.upper_zone.num_member_channels == 0);
  receiver.on_midi(libremidi::message{0xBF, 6, 5}); // An ordinary Data Entry
  REQUIRE(receiver.upper_zone.num_member_channels == 0);
}
