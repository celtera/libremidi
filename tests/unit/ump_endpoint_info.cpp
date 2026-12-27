#include "../include_catch.hpp"

#include <libremidi/libremidi.hpp>

#include <stdexcept>
#include <utility>
#include <vector>

using namespace libremidi;
using direction = function_block_direction;

namespace
{
function_block_info
block(uint8_t id, direction dir, uint8_t first_group, uint8_t num_groups, bool active = true)
{
  function_block_info fb;
  fb.block_id = id;
  fb.direction = dir;
  fb.groups = {first_group, num_groups};
  fb.active = active;
  return fb;
}

using ids = std::vector<int>;
ids inputs(const ump_endpoint_info& ep)
{
  ids ret;
  ep.input_blocks([&](const function_block_info& fb) { ret.push_back(fb.block_id); });
  return ret;
}
ids outputs(const ump_endpoint_info& ep)
{
  ids ret;
  ep.output_blocks([&](const function_block_info& fb) { ret.push_back(fb.block_id); });
  return ret;
}
ids bidirectionals(const ump_endpoint_info& ep)
{
  ids ret;
  ep.bidirectional_blocks([&](const function_block_info& fb) { ret.push_back(fb.block_id); });
  return ret;
}
}

TEST_CASE("a group range contains its groups only", "[ump_endpoint_info]")
{
  constexpr group_range r{4, 3};
  CHECK_FALSE(r.contains(3));
  CHECK(r.contains(4));
  CHECK(r.contains(6));
  CHECK_FALSE(r.contains(7));
  CHECK(r.last_group() == 6);
  CHECK_FALSE(r.empty());

  constexpr group_range all{0, 16};
  CHECK(all.contains(0));
  CHECK(all.contains(15));
  CHECK(all.last_group() == 15);
}

TEST_CASE("a group range never has a group which does not exist", "[ump_endpoint_info]")
{
  for (const group_range r : {group_range{0, 0}, group_range{5, 0}, group_range{16, 1}})
  {
    CHECK(r.empty());
    CHECK_FALSE(r.last_group().has_value());
    for (int g = 0; g < 256; g++)
      CHECK_FALSE(r.contains(static_cast<uint8_t>(g)));
  }

  // Too long: stops at the last group
  for (const group_range r : {group_range{15, 2}, group_range{15, 255}})
  {
    CHECK_FALSE(r.empty());
    CHECK(r.last_group() == 15);
    CHECK_FALSE(r.contains(14));
    CHECK(r.contains(15));
    CHECK_FALSE(r.contains(16));
  }
}

TEST_CASE("the direction of a block is the one of the endpoint", "[ump_endpoint_info]")
{
  CHECK(block(0, direction::input, 0, 1).can_receive());
  CHECK_FALSE(block(0, direction::input, 0, 1).can_send());
  CHECK(block(0, direction::output, 0, 1).can_send());
  CHECK_FALSE(block(0, direction::output, 0, 1).can_receive());
  CHECK(block(0, direction::bidirectional, 0, 1).can_send());
  CHECK(block(0, direction::bidirectional, 0, 1).can_receive());
}

TEST_CASE("inactive blocks are only found by identifier", "[ump_endpoint_info]")
{
  ump_endpoint_info ep;
  CHECK_FALSE(ep.has_input());
  CHECK_FALSE(ep.has_output());

  ep.function_blocks
      = {block(0, direction::input, 0, 2), block(1, direction::output, 2, 1, false)};
  CHECK(ep.has_input());
  CHECK_FALSE(ep.has_output());
  CHECK_FALSE(ep.is_bidirectional());
  REQUIRE(ep.find_block(1));
  CHECK(ep.find_block(1)->groups.first_group == 2);
  CHECK(ep.find_block(2) == nullptr);
  REQUIRE(ep.find_block_for_group(1));
  CHECK(ep.find_block_for_group(1)->block_id == 0);
  CHECK(ep.find_block_for_group(2) == nullptr);

  CHECK(inputs(ep) == ids{0});
  CHECK(outputs(ep) == ids{});

  ep.function_blocks[1].active = true;
  CHECK(ep.is_bidirectional());
  CHECK(ep.find_block_for_group(2) == &ep.function_blocks[1]);
  CHECK(outputs(ep) == ids{1});
}

TEST_CASE("the blocks of an endpoint are visited by direction", "[ump_endpoint_info]")
{
  ump_endpoint_info ep;
  ep.function_blocks
      = {block(3, direction::input, 0, 1), block(5, direction::output, 0, 1),
         block(7, direction::bidirectional, 1, 1), block(9, direction::bidirectional, 2, 1, false)};
  CHECK(inputs(ep) == ids{3, 7});
  CHECK(outputs(ep) == ids{5, 7});
  CHECK(bidirectionals(ep) == ids{7});

  // The callback is not copied
  struct
  {
    int count{};
    void operator()(const function_block_info&) { count++; }
  } counter;
  ep.input_blocks(counter);
  ep.output_blocks(counter);
  ep.bidirectional_blocks(counter);
  CHECK(counter.count == 5);
}

TEST_CASE("an exception goes through the visitors", "[ump_endpoint_info]")
{
  ump_endpoint_info ep;
  ep.function_blocks = {block(0, direction::bidirectional, 0, 1)};
  const auto fail = [](const function_block_info&) { throw std::runtime_error("visitor"); };
  CHECK_THROWS_AS(ep.input_blocks(fail), std::runtime_error);
  CHECK_THROWS_AS(ep.output_blocks(fail), std::runtime_error);
  CHECK_THROWS_AS(ep.bidirectional_blocks(fail), std::runtime_error);
}

TEST_CASE("blocks which share a group are told apart by direction", "[ump_endpoint_info]")
{
  ump_endpoint_info ep;
  ep.function_blocks
      = {block(0, direction::input, 0, 1), block(1, direction::output, 0, 1),
         block(2, direction::bidirectional, 1, 1), block(3, direction::output, 2, 1, false)};
  const auto find = [&](uint8_t group, direction dir) {
    const auto* fb = ep.find_block_for_group(group, dir);
    return fb ? int(fb->block_id) : -1;
  };

  for (int i = 0; i < 2; i++)
  {
    CHECK(find(0, direction::input) == 0);
    CHECK(find(0, direction::output) == 1);
    CHECK(find(0, direction::bidirectional) == -1);
    CHECK(find(1, direction::input) == 2);
    CHECK(find(1, direction::output) == 2);
    CHECK(find(1, direction::bidirectional) == 2);
    CHECK(find(2, direction::output) == -1);

    // Without a direction, the first one
    CHECK(ep.find_block_for_group(0) == &ep.function_blocks[0]);
    std::swap(ep.function_blocks[0], ep.function_blocks[1]);
  }
}

TEST_CASE("the supported protocols of an endpoint", "[ump_endpoint_info]")
{
  ump_endpoint_info ep;
  ep.supported_protocols = midi_protocol::both;
  CHECK(ep.supports_midi1());
  CHECK(ep.supports_midi2());
  ep.supported_protocols = midi_protocol::midi1;
  CHECK(ep.supports_midi1());
  CHECK_FALSE(ep.supports_midi2());
  ep.supported_protocols = midi_protocol::midi2;
  CHECK_FALSE(ep.supports_midi1());
  CHECK(ep.supports_midi2());
  ep.supported_protocols = midi_protocol::none;
  CHECK_FALSE(ep.supports_midi1());
  CHECK_FALSE(ep.supports_midi2());

  const auto same = ep;
  CHECK(same == ep);
  ep.function_blocks.push_back({});
  CHECK_FALSE(same == ep);
}
